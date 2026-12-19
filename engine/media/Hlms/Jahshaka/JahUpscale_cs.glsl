// Jahshaka - THE SPATIAL UPSCALE (UPSCALER-U1; SPECS/team/architect/DESIGN-upscaler.md section 2): a two-step spatial
// upscaler (an upsample, then a contrast-adaptive sharpen).
//
// THIRD-PARTY CREDIT. Both steps follow AMD FidelityFX Super Resolution 1.0 (FSR 1, ffx_fsr1.h) closely:
//  - step 1, the edge-adaptive upsample, follows FSR 1's Edge-Adaptive Spatial Upsampling (EASU): its 12-tap
//    footprint and tap order, its tap diagram, its per-tap weight function and that function's parameters, its
//    direction and edge-strength analysis, its clamp to the four central texels;
//  - step 2, the sharpen, follows FSR 1's Robust Contrast-Adaptive Sharpening (RCAS): its five-tap cross, its two
//    limits on the negative lobe, the lobe's floor of -3/16 and the default strength 2^-0.2;
//  - the range both steps reason in follows FSR 1's Simple Reversible Tone-Mapper (SRTM, FsrSrtmF / FsrSrtmInvF):
//    jahCompress is FsrSrtmF, c / (1 + max(r, g, b)), and jahExpand is FsrSrtmInvF, c / (1 - max(r, g, b)).
// They are used under AMD's MIT licence, whose notice follows:
//
//   Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
//
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
//   documentation files (the "Software"), to deal in the Software without restriction, including without limitation
//   the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
//   to permit persons to whom the Software is furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in all copies or substantial portions of
//   the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
//   THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
//   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
//   CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
//   IN THE SOFTWARE.
//
// OURS, added to FSR 1: step 1's taps blended in LINEAR HDR radiance (its analysis on the luma of the SRTM range);
// step 2's clamp to the five taps' LINEAR hull (the ADDENDUM's law); the laws L1-L4 and the rows that hold them; the
// input hygiene; the half-float rounding of both stores; both eyes in one dispatch; the measuring arm upscale.sharpen.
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
// the sharpen takes its taps into a REVERSIBLE compressed range (FSR 1's SRTM, the credit above),
// c' = c / (1 + max(r, g, b)), works there and expands
// its result back by c = c' / (1 - max(r', g', b')): an exact pair of inverses (max(c') = m / (1 + m) when max(c) = m,
// so 1 - max(c') = 1 / (1 + m)). The upsample works in linear radiance (its note).
// Both stored pictures are LINEAR radiance (RGBA16F): the intermediate is never held in the compressed range, whose
// expansion would multiply a half float's rounding by 1 / (1 - max c')^2 (20 at a radiance of 3.5) - the compress,
// work and expand run in 32-bit floats between two half-float pictures, and the sharpen's result is clamped to its
// five taps' LINEAR hull (step 2's law), the upsample's to its four nearest texels' (step 1's), so a uniform field is
// a fixed point of both steps, exactly (the law L1).
// ALPHA is carried, never invented: step 1 blends it bilinearly from its four central texels, step 2 keeps the centre's.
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

// Back from the compressed range: FsrSrtmInvF, its denominator floored so c' = 1 (a rounding step at the top) stays
// finite. AMD's floor is 1/32768, which caps the output at 32768 c' (safe for FP16 in their use); our picture runs to the
// half float's 65504, and that floor would cut a highlight above 32768 by up to half (a 65504 pixel beside 100 read
// 32767.5: spikes/upscaler-u1f/trial/floor_trial.txt). Ours is 1 / (1 + 65504), the least 1 - max(c') a hygienic tap
// can give (max(c') <= 65504 / 65505): it binds only at the top tap's own float32 rounding (65505 c' = 65504 there)
// and caps c' = 1 at 65505, which step 2's hull clamp brings back inside [0, 65504]. The row source.upscale_srtm_inverse
// evaluates this function's text at c' = 1 and on the round trip.
const float c_srtmFloor = 1.0 / ( 1.0 + c_halfMax );
vec3 jahExpand( vec3 c )
{
	return c / max( c_srtmFloor, 1.0 - max( c.x, max( c.y, c.z ) ) );
}

@property( !upscale_sharpen )
// ---- STEP 1: THE EDGE-ADAPTIVE UPSAMPLE (UPSCALER-U1 d) ----------------------------------------------------------------
// The output pixel's centre in input texels: the two grids share their edges, so a centre at (x + 0.5) / outSize of the
// picture sits at (x + 0.5) * inSize / outSize - 0.5 in texel-centre units of the input. Around it: the 4 x 4 block of
// input texels less its corners (12 taps), the four central ones f (0, 0), g (1, 0), j (0, 1), k (1, 1) of the base.
//
// THE METHOD (the design's step 1: FSR 1's EASU, the THIRD-PARTY CREDIT at the head of this file):
//  1. At each central texel, from luma (g + (r + b) / 2 of the COMPRESSED colour: the method's analysis assumes [0, 1)),
//     the gradient by central differences in x and in y, and an EDGE STRENGTH per axis: the central difference against
//     the larger of its two one-sided differences - 1 on a clean step, 0 on a flat or a reversal (a thin line's peak is
//     no edge to follow); squared.
//  2. The four estimates blended with the output position's bilinear weights: one direction, one strength.
//  3. The kernel rotated into that direction's frame; STRETCHED along the edge (by up to sqrt 2 when the edge is
//     diagonal, the reach of the 4 x 4 footprint) and NARROWED across it, both in proportion to the strength.
//  4. Each tap weighted by a polynomial stand-in for a windowed Lanczos-2: (25/16 (2/5 d2 - 1)^2 - 9/16) (lob d2 - 1)^2,
//     d2 the tap's squared distance in the rotated, scaled frame, clipped at 1 / lob; lob from 1/2 (a flat) down to
//     1/4 - 0.04 (a clean edge). THE WEIGHTS ARE NOT ALL NON-NEGATIVE: the first factor is below 0 for 1 < d2 < 4, so
//     every tap with 1 < d2 < min(4, 1 / lob) carries a NEGATIVE weight (the lobe: shallow and short at lob 1/2, where
//     1 / lob is 2; deepest and longest at a clean edge, 1 / lob up to 4.76); at the clip, and past it (d2 is clipped), the weight is 0.
//  5. The taps' LINEAR radiance blended with those weights and normalised by their sum (the light of the picture is
//     resampled, never re-weighted by a tonemap: a blend in the compressed range moves an HDR edge's light - U1-c's
//     premise, its bilinear's note). THE SUM IS ABOVE 0.82 at every position, direction and strength
//     (spikes/upscaler-u1c/scripts/easu_weight_sweep.py), so the division is safe. The negative lobe can ring the
//     blend past its taps; so the result is CLAMPED to the least and greatest of the four central texels, channel by
//     channel, which takes that ringing back (the law L3: no ringing, no new extreme). The clamp is also what makes the
//     law L1 EXACT: a uniform field's four-texel hull is one value, so the output is that value bit for bit whatever
//     float32 did to aC / aW (the normalisation alone holds it only up to rounding).
// No local array: the 12 taps are written out (CODING_RULES 2).

float jahLuma( vec3 c ) { return c.y + 0.5 * ( c.x + c.z ); }

// One central texel's direction and strength, added with its bilinear weight w: l the texel, its left / right / up /
// down neighbours' luma.
void jahEdgeAdd( inout vec2 dir, inout float len, float w, float l, float lL, float lR, float lU, float lD )
{
	const float dx = lR - lL;
	const float sx = clamp( abs( dx ) / max( max( abs( lR - l ), abs( l - lL ) ), 1.0e-6 ), 0.0, 1.0 );
	const float dy = lD - lU;
	const float sy = clamp( abs( dy ) / max( max( abs( lD - l ), abs( l - lU ) ), 1.0e-6 ), 0.0, 1.0 );
	dir += vec2( dx, dy ) * w;
	len += 0.5 * ( sx * sx + sy * sy ) * w;
}

// One tap: its offset o from the output position (input texels), its linear colour c.
void jahEdgeTap( inout vec3 aC, inout float aW, vec2 o, vec2 dir, vec2 len2, float lob, float clp, vec3 c )
{
	const vec2 v = vec2( o.x * dir.x + o.y * dir.y, o.y * dir.x - o.x * dir.y ) * len2;
	const float d2 = min( dot( v, v ), clp );
	float wB = 0.4 * d2 - 1.0;
	float wA = lob * d2 - 1.0;
	wB *= wB;
	wA *= wA;
	wB = 1.5625 * wB - 0.5625;
	const float w = wB * wA;
	aC += c * w;
	aW += w;
}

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
	const ivec2 q = ivec2( base );

	//      b c
	//    e f g h
	//    i j k l
	//      n o
	const vec3 cb = jahLinearTap( q + ivec2( 0, -1 ), srcSize ).xyz, cc = jahLinearTap( q + ivec2( 1, -1 ), srcSize ).xyz;
	const vec3 ce = jahLinearTap( q + ivec2( -1, 0 ), srcSize ).xyz, ch = jahLinearTap( q + ivec2( 2, 0 ), srcSize ).xyz;
	const vec3 ci = jahLinearTap( q + ivec2( -1, 1 ), srcSize ).xyz, cl = jahLinearTap( q + ivec2( 2, 1 ), srcSize ).xyz;
	const vec3 cn = jahLinearTap( q + ivec2( 0, 2 ), srcSize ).xyz, co = jahLinearTap( q + ivec2( 1, 2 ), srcSize ).xyz;
	const vec4 lf = jahLinearTap( q, srcSize ), lg = jahLinearTap( q + ivec2( 1, 0 ), srcSize );
	const vec4 lj = jahLinearTap( q + ivec2( 0, 1 ), srcSize ), lk = jahLinearTap( q + ivec2( 1, 1 ), srcSize );
	const float yb = jahLuma( jahCompress( cb ) ), yc = jahLuma( jahCompress( cc ) ), ye = jahLuma( jahCompress( ce ) );
	const float yf = jahLuma( jahCompress( lf.xyz ) ), yg = jahLuma( jahCompress( lg.xyz ) );
	const float yh = jahLuma( jahCompress( ch ) ), yi = jahLuma( jahCompress( ci ) );
	const float yj = jahLuma( jahCompress( lj.xyz ) ), yk = jahLuma( jahCompress( lk.xyz ) );
	const float yl = jahLuma( jahCompress( cl ) ), yn = jahLuma( jahCompress( cn ) ), yo = jahLuma( jahCompress( co ) );

	// 1-2. the direction and the strength at f, g, j, k, blended bilinearly
	vec2 dir = vec2( 0.0 );
	float len = 0.0;
	jahEdgeAdd( dir, len, ( 1.0 - f.x ) * ( 1.0 - f.y ), yf, ye, yg, yb, yj );
	jahEdgeAdd( dir, len, f.x * ( 1.0 - f.y ),           yg, yf, yh, yc, yk );
	jahEdgeAdd( dir, len, ( 1.0 - f.x ) * f.y,           yj, yi, yk, yf, yn );
	jahEdgeAdd( dir, len, f.x * f.y,                     yk, yj, yl, yg, yo );

	// 3. the frame: a unit direction (none measured: the x axis, where the strength is 0 anyway), the stretch along it
	const float dir2 = dot( dir, dir );
	dir = dir2 < 1.0 / 32768.0 ? vec2( 1.0, 0.0 ) : dir * inversesqrt( dir2 );
	len *= len;
	const float stretch = 1.0 / max( abs( dir.x ), abs( dir.y ) );   // (|dir| = 1: 1 on an axis, sqrt 2 on a diagonal)
	const vec2 len2 = vec2( 1.0 + ( stretch - 1.0 ) * len, 1.0 - 0.5 * len );
	const float lob = 0.5 - 0.29 * len;   // 1/2 .. 1/4 - 0.04
	const float clp = 1.0 / lob;

	// 4-5. the 12 taps, normalised, clamped to the four central texels' range
	vec3 aC = vec3( 0.0 );
	float aW = 0.0;
	jahEdgeTap( aC, aW, vec2( 0.0, -1.0 ) - f, dir, len2, lob, clp, cb );
	jahEdgeTap( aC, aW, vec2( 1.0, -1.0 ) - f, dir, len2, lob, clp, cc );
	jahEdgeTap( aC, aW, vec2( -1.0, 1.0 ) - f, dir, len2, lob, clp, ci );
	jahEdgeTap( aC, aW, vec2( 0.0, 1.0 ) - f, dir, len2, lob, clp, lj.xyz );
	jahEdgeTap( aC, aW, vec2( 0.0, 0.0 ) - f, dir, len2, lob, clp, lf.xyz );
	jahEdgeTap( aC, aW, vec2( -1.0, 0.0 ) - f, dir, len2, lob, clp, ce );
	jahEdgeTap( aC, aW, vec2( 1.0, 1.0 ) - f, dir, len2, lob, clp, lk.xyz );
	jahEdgeTap( aC, aW, vec2( 2.0, 1.0 ) - f, dir, len2, lob, clp, cl );
	jahEdgeTap( aC, aW, vec2( 2.0, 0.0 ) - f, dir, len2, lob, clp, ch );
	jahEdgeTap( aC, aW, vec2( 1.0, 0.0 ) - f, dir, len2, lob, clp, lg.xyz );
	jahEdgeTap( aC, aW, vec2( 1.0, 2.0 ) - f, dir, len2, lob, clp, co );
	jahEdgeTap( aC, aW, vec2( 0.0, 2.0 ) - f, dir, len2, lob, clp, cn );
	const vec3 lo4 = min( min( lf.xyz, lg.xyz ), min( lj.xyz, lk.xyz ) );
	const vec3 hi4 = max( max( lf.xyz, lg.xyz ), max( lj.xyz, lk.xyz ) );
	const float a = mix( mix( lf.w, lg.w, f.x ), mix( lj.w, lk.w, f.x ), f.y );
	jahDstStore( p, jahRoundHalf( vec4( clamp( aC / aW, lo4, hi4 ), a ) ) );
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
// method's published default strength - and times the parameter `sharpness`, the measuring arm upscale.sharpen (1
// shipped; 0 makes this step the identity, out = e, so a row reads step 1's own picture: the laws L3 and L4).
// THE SHARPEN's LAW (DESIGN-upscaler.md's ADDENDUM, 2026-12-17): each output channel lies within the least and the
// greatest of its five taps IN LINEAR RADIANCE - one clamp after the expansion. The limit above keeps the result inside
// [0, 1) of the COMPRESSED range only, and c' -> 1 is radiance -> infinity: before the tonemap that bounds nothing, and a
// plateau's bright edge rose 145 -> 201 (light added on the bright side, none taken on the dark). A negative lobe at a
// pixel that is its cross's extreme always leaves the hull (e = mx, the four's sum < 4 mx, w < 0: out > mx), so the clamp
// makes the sharpen a no-op at extremes and steepens only the ramp's pixels - the de-blurring of an upsampled edge.
// THE CONSTANT LAW, EXACT: a uniform field's hull is [e, e], so the output is e bit for bit whatever the float32 path
// did (the compress / expand pair drifts more than a half step above ~11750).
// THE RANGE LAW, EXACT: every tap is in [0, 65504] (INPUT HYGIENE), so the output is.
const float c_sharpness = 0.87055056;   // 2^-0.2
const float c_lobeFloor = -0.1875;      // -3 / 16

vulkan( layout( ogre_P0 ) uniform Params { )
	// the arm upscale.sharpen's scale on the lobe (1 shipped), pushed at each frame's latch
	uniform float sharpness;
vulkan( }; )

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
	const float w = clamp( max( lim.x, max( lim.y, lim.z ) ), c_lobeFloor, 0.0 ) * c_sharpness * sharpness;

	const vec3 s = ( e + w * ( b + d + f + h ) ) / ( 1.0 + 4.0 * w );
	// (s lies inside [0, 1) by the limit; a rounding step that reaches 1 is jahExpand's floor's, so the expansion is finite)
	jahDstStore( p, vec4( jahRoundHalf( clamp( jahExpand( max( s, vec3( 0.0 ) ) ), hullMin, hullMax ) ), e4.w ) );
}
@end
