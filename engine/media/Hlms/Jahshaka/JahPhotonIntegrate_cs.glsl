// Jahshaka - THE NEW GATHER's INTEGRATE (photon/gather/PhotonGather.cpp), at every pixel: the four probes around it by the
// weights of jah_photon_interp.glsl over the pixel's own geometric plane (in place of one that is not on it, the straight
// line through the two inward of it, by row, by column, then by the diagonal: the picture's border has no probe past it), their E / pi at the pixel's shaded normal, folded into THE CAPPED RUNNING MEAN (blend
// 1 / n up to the cap): the history is found through last frame's camera of the same eye and accepted by its distance off the
// pixel's plane, its light tested by its bits as the sample is. A PIXEL NONE OF ITS PROBES ANSWERS takes the far cache's light at its own point
// (jah_photon_far.glsl) as its sample; where that has no answer either it keeps its history as it stands.
// Out: jahProbeIrradiance (E / pi, w = 1 where there is any), jahSkyVis (the sky's cosine-weighted share).
// The history is 12 bytes a pixel an eye, twice: rgba16f (the mean, its count), rg16f (the sky's mean, the view distance).
// No Hlms directive mark appears in any comment here.
@insertpiece( SetCrossPlatformSettings )
#define JAH_PHOTON_JOB 1
@insertpiece( JahPhotonGather )
@insertpiece( JahPhotonProbes )
#define JAH_FAR_INDEX( q ) texelFetch( farIndexTex, q, 0 ).x
#define JAH_FAR_ATLAS( q ) texelFetch( farAtlasTex, q, 0 )
#define JAH_FAR_ATLAS_AT( p ) farAtlasAt( p )
#define JAH_PHOTON_FAR_READ
vulkan_layout( ogre_t4 ) uniform utexture2D farIndexTex;
vulkan_layout( ogre_t5 ) uniform texture2D farAtlasTex;
vec4 farAtlasAt( vec2 p )
{
	const vec2 q = p - 0.5, f = fract( q );
	const ivec2 c = ivec2( floor( q ) );
	return mix( mix( JAH_FAR_ATLAS( c ), JAH_FAR_ATLAS( c + ivec2( 1, 0 ) ), f.x ),
				mix( JAH_FAR_ATLAS( c + ivec2( 0, 1 ) ), JAH_FAR_ATLAS( c + ivec2( 1, 1 ) ), f.x ), f.y );
}
@insertpiece( JahPhotonFar )

layout( std430, ogre_U1 ) readonly restrict buffer Probes { PhotonProbe probes[]; };
layout( std430, ogre_U2 ) readonly restrict buffer ProbeSh { vec4 probeSh[]; };
@insertpiece( JahPhotonScreen )
@property( texture0_texture_type == TextureTypes_Type2DArray )
	#define jahPhotonImage image2DArray
	#define jahPhotonAt( q, e ) ivec3( ( q ), ( e ) )
	vulkan_layout( ogre_t2 ) uniform texture2DArray lastMean;
	vulkan_layout( ogre_t3 ) uniform texture2DArray lastSurface;
	#define jahPhotonFetch( t, q, e ) texelFetch( t, ivec3( ( q ), ( e ) ), 0 )
@else
	#define jahPhotonImage image2D
	#define jahPhotonAt( q, e ) ( q )
	vulkan_layout( ogre_t2 ) uniform texture2D lastMean;
	vulkan_layout( ogre_t3 ) uniform texture2D lastSurface;
	#define jahPhotonFetch( t, q, e ) texelFetch( t, ( q ), 0 )
@end
/// The frame's counts: the filter's two (JahPhotonFilter_cs), the surface pixels whose history was refused, those stored
/// with no light: no history, no probe on their surface and no answer of the far cache's; those the far cache answered.
layout( std430, ogre_U3 ) restrict buffer Counts { uint errorSum; uint errorCount; uint restarts; uint unlit; uint far; };
layout( ogre_u4, rgba16f ) uniform restrict writeonly jahPhotonImage irradianceOut;
layout( ogre_u5, r8 ) uniform restrict writeonly jahPhotonImage skyVisOut;
layout( ogre_u6, rgba16f ) uniform restrict writeonly jahPhotonImage meanOut;
layout( ogre_u7, rg16f ) uniform restrict writeonly jahPhotonImage surfaceOut;
layout( local_size_x = @value( threads_per_group_x ),
		local_size_y = @value( threads_per_group_y ),
		local_size_z = @value( threads_per_group_z ) ) in;

/// How much a cell's probe stands on the pixel's surface (point P, plane G, seen at `dist`): 0 not at all, or no such cell.
float onSurface( ivec2 cell, int eye, vec3 P, vec3 G, float dist )
{
	if( photonCellInside( cell.x, cell.y, int( pv.grid.x ), int( pv.grid.y ) ) < 0.5 )
		return 0.0;
	const PhotonProbe q = probes[photonProbeIndex( cell, eye )];
	if( q.posW.w < 0.5 )
		return 0.0;
	return pv.history.z < 0.5 ? photonPlaneWeight( dot( G, q.posW.xyz - P ), dist ) * photonNormalWeight( dot( G, q.geomW.xyz ) )
							  : 1.0;
}

void main()
{
	const ivec2 px = ivec2( gl_GlobalInvocationID.xy );
	const int eye = int( gl_GlobalInvocationID.z );
	const ivec2 res = ivec2( pv.size.xy );
	if( px.x >= res.x || px.y >= res.y )
		return;
	gnEye = eye;
	const PhotonEye e = photonEye( eye );
	const float raw = JAH_GN_RAW( px );
	const vec3 N = photonWorldNormal( jahPhotonNormals( px, eye ) );
	vec4 mean = vec4( 0.0 );	// E / pi, the sky's share
	float n = 0.0, dist = 0.0;
	if( raw > 0.0 && raw < 1.0 && dot( N, N ) > 0.5 )
	{
		dist = photonViewDistance( e, raw );
		const vec3 P = JAH_GN_WORLD( px, raw );
		const vec3 V = e.pos.w > 0.5 ? normalize( e.pos.xyz - P ) : -e.fwd.xyz;
		const vec3 G = jahGeometricNormal( px, res, raw, P, N, V );

		// THE FRAME's SAMPLE
		const vec2 at = ( vec2( px ) + 0.5 ) / pv.size.w - 0.5;
		const ivec2 base = ivec2( floor( at ) );
		const vec2 f = at - vec2( base );
		@foreach( 9, n )
		vec4 sh@n = vec4( 0.0 );@end
		float W = 0.0;
		for( int k = 0; k < 4; ++k )
		{
			const ivec2 corner = ivec2( k & 1, k >> 1 );
			const float c = photonCellWeight( f.x, f.y, corner.x, corner.y );
			ivec2 near = base + corner, far = near;
			float w = c * onSurface( near, eye, P, G, dist ), wFar = 0.0;
			W += w;
			for( int axis = 0; axis < 3 && w <= 0.0; ++axis )
			{
				const ivec2 in1 = ivec2( axis == 1 ? 0 : 1 - 2 * corner.x, axis == 0 ? 0 : 1 - 2 * corner.y );
				near = base + corner + in1;
				far = near + in1;
				const float line = c * onSurface( near, eye, P, G, dist ) * onSurface( far, eye, P, G, dist );
				W += line;
				w = line * kPhotonEdgeNear;
				wFar = line * kPhotonEdgeFar;
			}
			for( int read = 0; read < ( wFar < 0.0 ? 2 : 1 ) && w > 0.0; ++read )
			{
				const uint at9 = photonProbeIndex( read == 0 ? near : far, eye ) * 9u;
				const float wr = read == 0 ? w : wFar;
				@foreach( 9, n )
				sh@n += probeSh[at9 + @nu] * wr;@end
			}
		}
		vec4 sampled = vec4( 0.0 );
		bool answered = W > 1e-4;
		if( answered )
		{
			const mat3 y = photonSh9( N );
			@foreach( 9, n )
			sampled += sh@n * photonY@n( y );@end
			sampled /= W;
		}
		else
		{
			sampled = photonFarRead( P, P + G * ( 0.001 * dist ), G, N, answered );
			if( answered )
				atomicAdd( far, 1u );
		}

		// THE HISTORY: the pixel's point through last frame's camera of this eye, four texels, each tested on the plane
		vec4 was = vec4( 0.0 );
		float wasN = 0.0, wasW = 0.0;
		bool found = false;	// (a texel of last frame on this pixel's plane, whatever light it holds: geometry alone)
		if( pv.history.y > 0.5 )
		{
			const PhotonEye b = photonLastEye( eye );
			vec2 uv;
			if( photonProject( b, P, uv ) )
			{
				const vec2 h = uv * pv.size.xy - 0.5;
				const ivec2 h0 = ivec2( floor( h ) );
				const vec2 hf = h - vec2( h0 );
				for( int k = 0; k < 4; ++k )
				{
					const ivec2 corner = ivec2( k & 1, k >> 1 );
					const ivec2 q = h0 + corner;
					if( any( lessThan( q, ivec2( 0 ) ) ) || any( greaterThanEqual( q, res ) ) )
						continue;
					const vec4 m = jahPhotonFetch( lastMean, q, eye );
					const vec2 s = jahPhotonFetch( lastSurface, q, eye ).xy;
					const vec3 then = photonWorldAt( b, ( vec2( q ) + 0.5 ) / pv.size.xy, s.y );
					const float w = photonCellWeight( hf.x, hf.y, corner.x, corner.y ) *
									( photonPlaneWeight( dot( G, then - P ), dist ) > 0.0 ? 1.0 : 0.0 );
					found = found || w > 0.0;
					if( m.w < 0.5 || !finite3( m.xyz ) || !finite1( m.w ) || !finite1( s.x ) )
						continue;
					was += vec4( m.xyz, s.x ) * w;
					wasN += m.w * w;
					wasW += w;
				}
			}
		}
		if( wasW > 1e-3 )
		{
			mean = was / wasW;
			n = wasN / wasW;
		}
		if( !found )
			atomicAdd( restarts, 1u );
		if( answered && finite3( sampled.xyz ) && finite1( sampled.w ) )
		{
			n = min( n + 1.0, pv.history.x );
			mean = mix( mean, sampled, 1.0 / n );
		}
		if( !answered && !( n > 0.0 ) )
			atomicAdd( unlit, 1u );
	}
	// THE MEAN IS KEPT SIGNED: nine coefficients can read under zero beside a bright direction, and a clamp inside a mean is a
	// bias. The two pictures alone are cut at zero. (The rounding is a positive value's: a negative one's by its size.)
	const vec3 stored = sign( mean.xyz ) * jahRestStoreMean( abs( mean.xyz ), px, eye, pv.grid.z );
	const uint s = jahRestHash( uint( px.x ) * 73856093u ^ uint( px.y ) * 19349663u ^ uint( pv.grid.z ) * 2654435761u );
	imageStore( meanOut, jahPhotonAt( px, eye ), vec4( stored, n ) );
	imageStore( surfaceOut, jahPhotonAt( px, eye ),
				vec4( sign( mean.w ) * jahHalfStochastic( abs( mean.w ), float( s >> 8u ) / 16777216.0 ), dist, 0.0, 0.0 ) );
	imageStore( irradianceOut, jahPhotonAt( px, eye ), vec4( max( stored, vec3( 0.0 ) ), n > 0.0 ? 1.0 : 0.0 ) );
	imageStore( skyVisOut, jahPhotonAt( px, eye ), vec4( n > 0.0 ? clamp( mean.w, 0.0, 1.0 ) : 1.0 ) );
}
