// Jahshaka - THE SPATIAL UPSCALE (UPSCALER-U1; SPECS/team/architect/DESIGN-upscaler.md section 2). Ours: written from
// the published description of a two-step spatial upscaler (an upsample, then a contrast-adaptive sharpen); no source
// of anyone's is in this file.
//
// WHERE IT RUNS. The 3D frame is drawn at the INTERNAL size (PostFxDesc::renderScale, a side); this kernel takes the
// chain's last linear picture (the scene result, HDR, internal size) to the DISPLAY size, before bloom, the tonemap and
// everything after. Absent at scale 1 (the chain builds no pass and no target).
//
// TWO DISPATCHES, ONE FILE (the property upscale_sharpen picks the step):
//   step 1, the UPSAMPLE: internal -> display (texture 0 the scene result, uav 0 the intermediate);
//   step 2, the SHARPEN: display -> display (texture 0 the intermediate, uav 0 the display picture).
// BOTH EYES IN ONE DISPATCH: a stereo chain's pictures are two-layer arrays, the dispatch's z is the layer (thread groups
// are based on the output UAV, whose depth is its layer count) and each eye is a whole picture of its own.
//
// THE RANGE. The sharpen's limit reasons about values in [0, 1); the picture here is linear HDR (before the tonemap). So
// the sharpen takes its taps into a REVERSIBLE compressed range, c' = c / (1 + max(r, g, b)), works there and expands
// its result back by c = c' / (1 - max(r', g', b')): an exact pair of inverses (max(c') = m / (1 + m) when max(c) = m,
// so 1 - max(c') = 1 / (1 + m)). The upsample (a blend of non-negative weights) works in linear radiance (its note).
// Both stored pictures are LINEAR radiance (RGBA16F): the intermediate is never held in the compressed range, whose
// expansion would multiply a half float's rounding by 1 / (1 - max c')^2 (20 at a radiance of 3.5) - the compress,
// work and expand run in 32-bit floats between two half-float pictures, and the sharpen's result is clamped to its
// five taps' LINEAR hull (step 2's law), so a uniform field is a fixed point of both steps, exactly (the law L1).
// ALPHA is carried, never invented: step 1 blends it with the colour's weights, step 2 keeps the centre's.
// BOTH STORES ROUND TO NEAREST FIRST (jahRoundHalf, the piece JahHalfRound): a half-float image store truncates on this
// driver (DOCS/traps/engine/gi-feedback-cards-fp16.md), which would take half a step off every upscaled value.
//
// INPUT HYGIENE (the law L2: the output is finite and never negative). A texel whose bits say NaN reads 0; a negative
// channel reads 0; +Inf and anything above the half float's largest value read that largest value (65504), so the
// compressed range never meets Inf / Inf.

@insertpiece( SetCrossPlatformSettings )
@insertpiece( DeclUavCrossPlatform )
@insertpiece( JahHalfRound )

@property( syntax == glsl )
	#define ogre_t0 binding = 0
	#define ogre_u0 binding = 0
@end

@property( texture0_texture_type == TextureTypes_Type2DArray )
	vulkan_layout( ogre_t0 ) uniform texture2DArray srcTexture;
	#define jahSrcFetch( p ) texelFetch( srcTexture, ivec3( p, int( gl_GlobalInvocationID.z ) ), 0 )
	#define jahSrcSize() textureSize( srcTexture, 0 ).xy
@else
	vulkan_layout( ogre_t0 ) uniform texture2D srcTexture;
	#define jahSrcFetch( p ) texelFetch( srcTexture, p, 0 )
	#define jahSrcSize() textureSize( srcTexture, 0 )
@end

@property( uav0_texture_type == TextureTypes_Type2DArray )
	layout( vulkan( ogre_u0 ) vk_comma @insertpiece( uav0_pf_type ) ) uniform restrict writeonly image2DArray dstImage;
	#define jahDstStore( p, v ) imageStore( dstImage, ivec3( p, int( gl_GlobalInvocationID.z ) ), v )
	#define jahDstSize() imageSize( dstImage ).xy
@else
	layout( vulkan( ogre_u0 ) vk_comma @insertpiece( uav0_pf_type ) ) uniform restrict writeonly image2D dstImage;
	#define jahDstStore( p, v ) imageStore( dstImage, p, v )
	#define jahDstSize() imageSize( dstImage )
@end

layout( local_size_x = @value( threads_per_group_x ),
		local_size_y = @value( threads_per_group_y ),
		local_size_z = @value( threads_per_group_z ) ) in;

const float c_halfMax = 65504.0;

// One channel made safe (INPUT HYGIENE above): NaN by its bits (an exponent of all ones with a mantissa), never x == x.
float jahSafe( float x )
{
	const uint b = floatBitsToUint( x );
	if( ( b & 0x7F800000u ) == 0x7F800000u && ( b & 0x007FFFFFu ) != 0u )
		return 0.0;
	return clamp( x, 0.0, c_halfMax );
}

// A texel of the source, clamped to its edge, made safe: linear rgb, a in [0, 1].
vec4 jahLinearTap( ivec2 p, ivec2 size )
{
	const ivec2 q = clamp( p, ivec2( 0 ), size - 1 );
	const vec4 c = jahSrcFetch( q );
	return vec4( jahSafe( c.x ), jahSafe( c.y ), jahSafe( c.z ), min( jahSafe( c.w ), 1.0 ) );
}

// Linear rgb taken into the compressed range.
vec3 jahCompress( vec3 c )
{
	return c / ( 1.0 + max( c.x, max( c.y, c.z ) ) );
}

// Back from the compressed range. max(c') < 1 by construction (c <= 65504 gives max(c') <= 65504 / 65505; in float32
// that bound expands to 65535, finite: step 2's hull clamp brings it back inside [0, 65504]).
vec3 jahExpand( vec3 c )
{
	return c / ( 1.0 - max( c.x, max( c.y, c.z ) ) );
}

@property( !upscale_sharpen )
// ---- STEP 1: THE UPSAMPLE -------------------------------------------------------------------------------------------
// The output pixel's centre in input texels: the two grids share their edges, so a centre at (x + 0.5) / outSize of the
// picture sits at (x + 0.5) * inSize / outSize - 0.5 in texel-centre units of the input.
void main()
{
	const ivec2 dstSize = jahDstSize();
	const ivec2 p = ivec2( gl_GlobalInvocationID.xy );
	if( p.x >= dstSize.x || p.y >= dstSize.y )
		return;
	const ivec2 srcSize = jahSrcSize();
	const vec2 pos = ( vec2( p ) + 0.5 ) * ( vec2( srcSize ) / vec2( dstSize ) ) - 0.5;
	const vec2 base = floor( pos );
	const vec2 f = pos - base;
	const ivec2 b = ivec2( base );

	// BILINEAR (the first landing; the design's U1-c): the four nearest texels with weights that sum to one exactly
	// (the law L1: a uniform field upsamples to itself), IN LINEAR RADIANCE. A blend of non-negative weights needs no
	// range (it never leaves the hull of its four texels, channel by channel) and a blend in the compressed range would
	// leave it: two texels (100, 1, 0) and (0, 1, 0) halfway read green 0.505 there, 1 here - the light of an HDR edge
	// moved by the sampling (DESIGN-upscaler.md's "the sampling rate, never the light").
	const vec4 c00 = jahLinearTap( b, srcSize );
	const vec4 c10 = jahLinearTap( b + ivec2( 1, 0 ), srcSize );
	const vec4 c01 = jahLinearTap( b + ivec2( 0, 1 ), srcSize );
	const vec4 c11 = jahLinearTap( b + ivec2( 1, 1 ), srcSize );
	jahDstStore( p, jahRoundHalf( mix( mix( c00, c10, f.x ), mix( c01, c11, f.x ), f.y ) ) );
}
@else
// ---- STEP 2: THE CONTRAST-ADAPTIVE SHARPEN ----------------------------------------------------------------------------
// A five-tap cross (the centre e and its four neighbours b, d, f, h) and ONE negative weight w on the four:
//   out = ( e + w ( b + d + f + h ) ) / ( 1 + 4 w ),  w <= 0.
// THE LIMIT. Per channel, with mn and mx the cross's minimum and maximum, the most negative w that keeps the output
// inside [0, 1) on the worst arrangement of the four is the larger of
//   -mn / ( 4 mx )             (no output below 0: the centre at mn, the four at mx)
//   ( 1 - mx ) / ( 4 mn - 4 )  (no output at or above 1: the centre at mx, the four at mn)
// (1 + 4 w > 0 at every w the floor below allows, so both are the plain rearrangements of out >= 0 and out < 1.)
// and the weight used is the largest of the three channels' limits (the least sharpening any channel allows), floored
// at -3/16 (beyond it the cross's own noise is amplified more than the edge), times the SHARPNESS: 2^-0.2, the
// method's published default strength.
// THE SHARPEN's LAW (DESIGN-upscaler.md's ADDENDUM, 2026-12-17): each output channel lies within the least and the
// greatest of its five taps IN LINEAR RADIANCE - one clamp after the expansion. The limit above keeps the result inside
// [0, 1) of the COMPRESSED range only, and c' -> 1 is radiance -> infinity: before the tonemap that bounds nothing, and a
// plateau's bright edge rose 145 -> 201 (light added on the bright side, none taken on the dark). A negative lobe at a
// pixel that is its cross's extreme always leaves the hull (e = mx, the four's sum < 4 mx, w < 0: out > mx), so the clamp
// makes the sharpen a no-op at extremes and steepens only the ramp's pixels - the de-blurring of an upsampled edge.
// THE CONSTANT LAW, EXACT: a uniform field's hull is [e, e], so the output is e bit for bit whatever the float32 path
// did (the compress / expand pair drifts more than a half step above ~11750 and can round to +Inf from ~65184 on).
// THE RANGE LAW, EXACT: every tap is in [0, 65504] (INPUT HYGIENE), so the output is.
const float c_sharpness = 0.87055056;   // 2^-0.2
const float c_lobeFloor = -0.1875;      // -3 / 16

void main()
{
	const ivec2 dstSize = jahDstSize();
	const ivec2 p = ivec2( gl_GlobalInvocationID.xy );
	if( p.x >= dstSize.x || p.y >= dstSize.y )
		return;
	const ivec2 size = jahSrcSize();   // (the intermediate: the display's size)
	const vec3 lb = jahLinearTap( p + ivec2( 0, -1 ), size ).xyz;
	const vec3 ld = jahLinearTap( p + ivec2( -1, 0 ), size ).xyz;
	const vec4 e4 = jahLinearTap( p, size );
	const vec3 lf = jahLinearTap( p + ivec2( 1, 0 ), size ).xyz;
	const vec3 lh = jahLinearTap( p + ivec2( 0, 1 ), size ).xyz;
	// THE HULL (the law above): the five taps' least and greatest, channel by channel, in LINEAR radiance.
	const vec3 hullMin = min( min( min( lb, ld ), min( lf, lh ) ), e4.xyz );
	const vec3 hullMax = max( max( max( lb, ld ), max( lf, lh ) ), e4.xyz );
	const vec3 b = jahCompress( lb );
	const vec3 d = jahCompress( ld );
	const vec3 e = jahCompress( e4.xyz );
	const vec3 f = jahCompress( lf );
	const vec3 h = jahCompress( lh );

	const vec3 mn = min( min( min( b, d ), min( f, h ) ), e );
	const vec3 mx = max( max( max( b, d ), max( f, h ) ), e );
	// (a black cross gives mn = mx = 0: the first limit's 0 / 0 is kept out by the floor on its denominator and reads 0,
	// the larger of the two, so w = 0 and out = e = 0.)
	const vec3 limLow = -mn / max( 4.0 * mx, vec3( 1.0e-6 ) );
	const vec3 limHigh = ( 1.0 - mx ) / min( 4.0 * mn - 4.0, vec3( -1.0e-6 ) );
	const vec3 lim = max( limLow, limHigh );
	const float w = clamp( max( lim.x, max( lim.y, lim.z ) ), c_lobeFloor, 0.0 ) * c_sharpness;

	const vec3 s = ( e + w * ( b + d + f + h ) ) / ( 1.0 + 4.0 * w );
	// (s lies inside [0, 1) by the limit; this clamp keeps a rounding step from reaching 1, so the expansion is finite)
	const vec3 sc = clamp( s, vec3( 0.0 ), vec3( c_halfMax / ( 1.0 + c_halfMax ) ) );
	jahDstStore( p, vec4( jahRoundHalf( clamp( jahExpand( sc ), hullMin, hullMax ) ), e4.w ) );
}
@end
