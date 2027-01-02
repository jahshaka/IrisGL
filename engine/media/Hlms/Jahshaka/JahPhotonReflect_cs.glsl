// Jahshaka - THE TRACED REFLECTION's FILTER (photon/gather/PhotonGather.cpp), at every pixel: the traced texels about it
// by a tent (jah_reflect_texels.glsl) as wide as its lobe allows, each weighted by how much it is the same surface (its distance off the pixel's
// plane, its normal, its lobe) and by the frames it holds; a mirror is its own texel, as it was traced. NOTHING OF A TEXEL's LIGHT
// ENTERS ITS WEIGHT: a filter that read it would move the mean. Its answer is shown and never kept.
// Out: jahTracedSpec, the lobe's two parts in a word each; kJahRgbNone where no ray answers: the probes' lobe is then whole.
// No Hlms directive mark appears in any comment here.
@insertpiece( SetCrossPlatformSettings )
#define JAH_PHOTON_JOB 1
@insertpiece( JahPhotonGather )
@insertpiece( JahRgbShared )
@insertpiece( JahReflectKept )
@insertpiece( JahPhotonScreen )
@property( texture0_texture_type == TextureTypes_Type2DArray )
	vulkan_layout( ogre_t2 ) uniform texture2DArray shadowRough;
	vulkan_layout( ogre_t3 ) uniform utexture2DArray traced;
	vulkan_layout( ogre_t4 ) uniform utexture2DArray tracedState;
	layout( ogre_u2, rg32ui ) uniform restrict writeonly uimage2DArray filteredOut;
	#define jahPhotonAt( q, e ) ivec3( ( q ), ( e ) )
	#define jahPhotonFetch( t, q, e ) texelFetch( t, ivec3( ( q ), ( e ) ), 0 )
@else
	vulkan_layout( ogre_t2 ) uniform texture2D shadowRough;
	vulkan_layout( ogre_t3 ) uniform utexture2D traced;
	vulkan_layout( ogre_t4 ) uniform utexture2D tracedState;
	layout( ogre_u2, rg32ui ) uniform restrict writeonly uimage2D filteredOut;
	#define jahPhotonAt( q, e ) ( q )
	#define jahPhotonFetch( t, q, e ) texelFetch( t, ( q ), 0 )
@end
/// The frame's counts (JahPhotonIntegrate_cs.glsl); this pass's two: the squared relative error of what it shows (1/1024ths) and how many.
layout( std430, ogre_U1 ) restrict buffer Counts { uint others[7]; uint reflectSum; uint reflectCount; };
layout( local_size_x = @value( threads_per_group_x ),
		local_size_y = @value( threads_per_group_y ),
		local_size_z = @value( threads_per_group_z ) ) in;

/// A traced pixel each way.
const int kSide = @value( jah_reflect_side );

void main()
{
	const ivec2 px = ivec2( gl_GlobalInvocationID.xy );
	const int eye = int( gl_GlobalInvocationID.z );
	const ivec2 res = ivec2( pv.size.xy );
	if( px.x >= res.x || px.y >= res.y )
		return;
	gnEye = eye;
	const PhotonEye e = photonEye( eye );
	const float raw = JAH_GN_RAW( px ), alpha = jahPhotonFetch( shadowRough, px, eye ).y * 0.999 + 0.001;
	const vec3 N = photonWorldNormal( jahPhotonNormals( px, eye ) );
	mat2x3 light = mat2x3( 0.0 );
	float W = 0.0, err = 0.0;
	bool known = true;	// (every frame's mean under the filter has an error of its own)
	const uint s = photonHash( uint( px.y * res.x + px.x ) * 2u + uint( eye ) + photonHash( uint( pv.grid.z ) + 0x1b873593u ) );
	if( raw > 0.0 && raw < 1.0 && dot( N, N ) > 0.5 )
	{
		const float dist = photonViewDistance( e, raw );
		const vec3 P = JAH_GN_WORLD( px, raw );
		const vec3 G = jahGeometricNormal( px, res, raw, P, N, e.pos.w > 0.5 ? normalize( e.pos.xyz - P ) : -e.fwd.xyz );
		const ivec2 at = px / kSide, count = ( res + kSide - 1 ) / kSide;
		const vec2 off = vec2( px - at * kSide ) / float( kSide );
		// (the lobe's width over the thing it shows, in pixels: 4 alpha of a ray's length, seen from the eye's whole way)
		const uint own = jahPhotonFetch( tracedState, at * kSide, eye ).x;
		const float past = jahReflectPastOf( own ), pixel = length( e.rayDown.xyz ) / pv.size.y,
					wide = 4.0 * alpha * ( e.pos.w > 0.5 ? past : jahReflectThrow( past, dist ) ) / max( pixel, 1e-9 ),
					reach = 1.0 + jahReflectReachOf( sqrt( alpha ), wide, ( jahReflectCap( own ) - 1.0 ) / ( kReflectFrames - 1.0 ) ) / float( kSide );
		const int stride = jahReflectStride( reach );
		const bool counts = ( px.x & 7 ) == int( uint( pv.grid.z ) & 7u ) && ( px.y & 7 ) == int( uint( pv.grid.z ) >> 3u & 7u );
		for( int j = kReflectTapFirst; j <= kReflectTapLast; ++j )
			for( int i = kReflectTapFirst; i <= kReflectTapLast; ++i )
			{
				const ivec2 t = ivec2( jahReflectTap( at.x, i, stride ), jahReflectTap( at.y, j, stride ) ), q = t * kSide;
				float w = jahReflectTent( float( i * stride ) - off.x, reach ) * jahReflectTent( float( j * stride ) - off.y, reach );
				if( !( w > 0.0 ) || !jahReflectInside( t.x, count.x ) || !jahReflectInside( t.y, count.y ) )
					continue;
				const uvec2 words = jahPhotonFetch( traced, q, eye ).xy;
				const float there = JAH_GN_RAW( q );
				if( words.x == kJahRgbNone || !( there > 0.0 ) )
					continue;
				const uint state = jahPhotonFetch( tracedState, q, eye ).x;
				// (a normal is the same within half the lobe's width, and the packing's step)
				const float turn = 0.5 * alpha + 0.004, beside = jahPhotonFetch( shadowRough, q, eye ).y * 0.999 + 0.001;
				w *= photonPlaneWeight( dot( G, JAH_GN_WORLD( q, there ) - P ), dist ) *
					 max( 1.0 - 2.0 * ( 1.0 - dot( photonWorldNormal( jahPhotonNormals( q, eye ) ), N ) ) / ( turn * turn ), 0.0 ) *
					 max( 1.0 - abs( beside - alpha ) / ( 0.25 * alpha + 0.004 ), 0.0 ) * max( jahReflectHeld( state ), 0.25 );
				light += mat2x3( jahRgbSharedOf( words.x ), jahRgbSharedOf( words.y ) ) * w;
				W += w;
				if( counts )
				{
					const float spread = jahReflectSpread( state );
					err += w * w * jahReflectSe2( spread * spread, jahReflectHeld( state ), jahReflectCap( state ) );
					known = known && jahReflectSeKnown( jahReflectHeld( state ), jahReflectCap( state ) );
				}
			}
		if( W > 0.0 )
		{
			light /= W;
			if( counts && known )
			{
				atomicAdd( reflectSum, uint( jahErrorWord( err / ( W * W ), float( photonHash( photonHash( s ) ) >> 8u ) / 16777216.0 ) ) );
				atomicAdd( reflectCount, 1u );
			}
		}
	}
	imageStore( filteredOut, jahPhotonAt( px, eye ), W > 0.0 ? uvec4( jahRgbShared( light[0], float( s >> 8u ) / 16777216.0 ),
																	  jahRgbShared( light[1], float( photonHash( s ) >> 8u ) / 16777216.0 ), 0u, 0u )
															 : uvec4( kJahRgbNone, kJahRgbNone, 0u, 0u ) );
}
