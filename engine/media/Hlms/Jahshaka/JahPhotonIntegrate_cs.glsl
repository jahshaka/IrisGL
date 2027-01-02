// Jahshaka - THE NEW GATHER's INTEGRATE (photon/gather/PhotonGather.cpp), at every pixel: the four probes around it by the
// weights of jah_photon_interp.glsl over the pixel's own geometric plane (in place of one that is not on it, the straight
// line through the two inward of it, by row, by column, then by the diagonal: the picture's border has no probe past it), their E / pi at the pixel's shaded normal, folded into THE CAPPED RUNNING MEAN (blend
// 1 / n up to the cap, longer once the view has converged: PhotonGather.cpp kRestFrames): the history is found through last frame's camera of the same eye and accepted by its distance off the
// pixel's plane, its light tested by its bits as the sample is. A PIXEL NONE OF ITS PROBES ANSWERS takes the far cache's light at its own point
// (jah_photon_far.glsl) as its sample. WHERE THAT HAS NO ANSWER EITHER (a floor 2 cm under the plane of the plate beside it, which is
// what every far probe met that way: a direction holds one plane) the probes of its four cells answer, those that face as it does
// first, on its plane or not: each sent its own rays from within two cells, so a dark box stays dark. With none of them it keeps its
// history as it stands.
// THE ROUGH LOBE, jahRoughSpec: the lobe's mean light in HlmsPbs's TWO PARTS, L D G2 ( 1 - Fc ) / ( 4 N.V ) over A and L D G2 Fc / ( 4 N.V )
// over B (Fc = ( 1 - V.H )^5), so that F0 A x the first + B x the second is the lobe's reflected light for any F0: one mean for both reads
// the sky 10 % over on a dielectric seen at grazing. By FOUR DRAWS of the visible lobe a pixel, each reading the directional light of the
// same probes by the same weights; a draw none of them has a ray for is no sample. Its mean rides the diffuse's: one count, one test.
// LIMIT: a pixel no probe answers takes its E / pi for the lobe.
// A PIXEL THE TRACED REFLECTION ANSWERS WHOLE (jah_reflect_share.glsl, the traced image's word) draws no lobe and holds kJahRgbNone: no
// light read there, no history for what comes after.
// Out: jahProbeIrradiance (E / pi, w = 1 where there is any), jahSkyVis (the sky's cosine-weighted share), jahRoughSpec.
// The history is 20 bytes a pixel an eye, twice: rgba16f (the mean, its count), rg16f (the sky's mean, the view distance), the lobe's two
// means, a shared-exponent word each (jah_rgb_shared.glsl): the pass reads that last image itself.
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
@insertpiece( JahPhotonLobe )
@insertpiece( JahRgbShared )
layout_constbuffer( ogre_B0 ) uniform JahSpecularAlbedoBuf { vec4 jahSpecularAlbedoTable[528]; };
#define JAH_SPEC_ALBEDO( k ) jahSpecularAlbedoTable[( k ) >> 2][( k ) & 3]
@insertpiece( JahSpecularAlbedo )
@insertpiece( JahReflectShare )

layout( std430, ogre_U1 ) readonly restrict buffer Probes { PhotonProbe probes[]; };
layout( std430, ogre_U2 ) readonly restrict buffer ProbeSh { vec4 probeSh[]; };
@insertpiece( JahPhotonScreen )
@property( texture0_texture_type == TextureTypes_Type2DArray )
	#define jahPhotonImage image2DArray
	#define jahPhotonWords uimage2DArray
	#define jahPhotonAt( q, e ) ivec3( ( q ), ( e ) )
	vulkan_layout( ogre_t2 ) uniform texture2DArray lastMean;
	vulkan_layout( ogre_t3 ) uniform texture2DArray lastSurface;
	vulkan_layout( ogre_t7 ) uniform texture2DArray shadowRough;
	vulkan_layout( ogre_t8 ) uniform utexture2DArray lastRough;
	@property( jah_traced )
	vulkan_layout( ogre_t9 ) uniform utexture2DArray traced;
	@end
	#define jahPhotonFetch( t, q, e ) texelFetch( t, ivec3( ( q ), ( e ) ), 0 )
@else
	#define jahPhotonImage image2D
	#define jahPhotonWords uimage2D
	#define jahPhotonAt( q, e ) ( q )
	vulkan_layout( ogre_t2 ) uniform texture2D lastMean;
	vulkan_layout( ogre_t3 ) uniform texture2D lastSurface;
	vulkan_layout( ogre_t7 ) uniform texture2D shadowRough;
	vulkan_layout( ogre_t8 ) uniform utexture2D lastRough;
	@property( jah_traced )
	vulkan_layout( ogre_t9 ) uniform utexture2D traced;
	@end
	#define jahPhotonFetch( t, q, e ) texelFetch( t, ( q ), 0 )
@end
vulkan_layout( ogre_t6 ) uniform texture2D directional;
/// The frame's counts: the filter's two (JahPhotonFilter_cs), the surface pixels whose history was refused, those stored
/// with no light: no history, no probe in their four cells and no answer of the far cache's; those the far cache answered;
/// the lobe's squared relative error added up (1/1024ths) over the pixels that have one, one a cell a frame.
layout( std430, ogre_U3 ) restrict buffer Counts { uint errorSum; uint errorCount; uint restarts; uint unlit; uint far; uint roughSum; uint roughCount; };
layout( ogre_u4, rgba16f ) uniform restrict writeonly jahPhotonImage irradianceOut;
layout( ogre_u5, r8 ) uniform restrict writeonly jahPhotonImage skyVisOut;
layout( ogre_u6, rgba16f ) uniform restrict writeonly jahPhotonImage meanOut;
layout( ogre_u7, rg16f ) uniform restrict writeonly jahPhotonImage surfaceOut;
layout( ogre_u8, rg32ui ) uniform restrict writeonly jahPhotonWords roughMeanOut;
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

/// The share of a probe that faces another way, in a pixel nothing else answers: one that faces as the pixel does outweighs it.
const float kOtherFacing = 1e-3;
/// THE ARM lobe.mainDirection (pv.reach.w): every draw is the lobe's main direction, whole: a judge row's defect.
const uint kArmLobeMain = 64u;
/// A direction of a probe's map one step over its edge or not: the map folds about its edges' middles.
ivec2 mapTexel( ivec2 t )
{
	t = t.x < 0 || t.x > 7 ? ivec2( clamp( t.x, 0, 7 ), 7 - t.y ) : t;
	return t.y < 0 || t.y > 7 ? ivec2( 7 - t.x, clamp( t.y, 0, 7 ) ) : t;
}
/// A draw: its texel in a probe's map, the two beside it each way, its place from the texel's middle, and what its light is multiplied by
/// in the lobe's two parts (A's and B's).
struct LobeDraw { ivec2 at, right, left, up, down; vec2 off; vec2 gain; };
LobeDraw lobeDraw( vec3 N, vec3 G, vec3 V, float alpha, vec2 lobe, vec2 u )
{
	vec2 gain;
	const vec3 L = jahReflectLobeDraw( N, G, V, ( uint( pv.reach.w ) & kArmLobeMain ) != 0u ? 0.0 : alpha, lobe, u, gain );
	const vec2 q = photonUvOf( L ) * 8.0;
	const ivec2 t = clamp( ivec2( q ), ivec2( 0 ), ivec2( 7 ) );
	return LobeDraw( t, mapTexel( t + ivec2( 1, 0 ) ), mapTexel( t - ivec2( 1, 0 ) ), mapTexel( t + ivec2( 0, 1 ) ),
					 mapTexel( t - ivec2( 0, 1 ) ), q - vec2( t ) - 0.5, gain );
}
/// Half the rise over the two texels beside one that holds c; over one where the other has no ray, none where neither has.
vec3 riseOf( vec4 c, vec4 after, vec4 before )
{
	return ( after.w * ( after.xyz - c.xyz ) + before.w * ( c.xyz - before.xyz ) ) * ( after.w * before.w > 0.5 ? 0.5 : 1.0 );
}
/// A PROBE's LIGHT ALONG A DRAW: its texel's mean, carried to the draw's own place in it by the rise of the texels about it (a texel is
/// 0.45 rad wide: read as one light, a lobe over a bright patch reads 2 % low). A TEXEL THE SURFACE CUTS can have no ray of the frame
/// above it: the texels beside it answer (a draw left out there is a grazing one replaced by the lobe's others: the sky 2 % over on a
/// floor). 1 in w, 0 where none has a ray.
vec4 lobeLight( ivec2 tile, LobeDraw d )
{
	const vec4 c = texelFetch( directional, tile + d.at, 0 ), r = texelFetch( directional, tile + d.right, 0 ),
			   l = texelFetch( directional, tile + d.left, 0 ), u = texelFetch( directional, tile + d.up, 0 ),
			   b = texelFetch( directional, tile + d.down, 0 );
	if( c.w < 0.5 )
	{
		const vec4 beside = r + l + u + b;	// (a texel with no ray is zero, its w too)
		return beside.w > 0.5 ? vec4( beside.xyz / beside.w, 1.0 ) : vec4( 0.0 );
	}
	return vec4( c.xyz + riseOf( c, r, l ) * d.off.x + riseOf( c, u, b ) * d.off.y, 1.0 );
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
	mat2x3 rough = mat2x3( 0.0 );	// the lobe's light: A's mean, B's
	bool lobeIs = false;	// (...and whether it has one)
	vec2 share = vec2( 1.0, 0.0 );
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
		const float alpha = jahPhotonFetch( shadowRough, px, eye ).y * 0.999 + 0.001;
		const float NdotV = dot( N, V );
		const vec3 Vn = NdotV > 0.01 ? V : normalize( V + N * ( 0.01 - NdotV ) );	// (a bent normal past the edge)
		bool lobes = true;
		@property( jah_traced )
			lobes = jahReflectShare( sqrt( alpha ) ) < 1.0 || jahPhotonFetch( traced, px, eye ).x == kJahRgbNone;
		@end
		float lobeA, lobeB;
		jahSpecularAlbedo( dot( N, Vn ), sqrt( alpha ), lobeA, lobeB );
		const uint key = photonHash( uint( px.y * res.x + px.x ) * 2u + uint( eye ) + 0x3c6ef372u );
		@foreach( 4, n )
		const LobeDraw draw@n = lobeDraw( N, G, Vn, alpha, vec2( lobeA, lobeB ), photonSample( key, uint( pv.grid.z ) * 4u + @nu ) );
		vec4 light@n = vec4( 0.0 );@end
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
				const ivec2 tile = photonAtlasCorner( read == 0 ? near : far, eye );
				if( lobes )
				{
					@foreach( 4, n )
					light@n += lobeLight( tile, draw@n ) * wr;@end
				}
			}
		}
		vec4 sampled = vec4( 0.0 );
		share = vec2( lobeA, lobeB ) / max( lobeA + lobeB, 1e-6 );
		mat2x3 roughSampled = mat2x3( 0.0 );
		bool answered = W > 1e-4;
		if( answered )
		{
			const mat3 y = photonSh9( N );
			@foreach( 9, n )
			sampled += sh@n * photonY@n( y );@end
			sampled /= W;
			// (the lobe's: the mean of the draws some probe had a ray for; a weight under the noise of its line's two reads is none)
			float drawn = 0.0;
			@foreach( 4, n )
			if( light@n.w > 1e-3 * W )
			{
				roughSampled += outerProduct( max( light@n.xyz, vec3( 0.0 ) ) / light@n.w, draw@n.gain );
				drawn += 1.0;
			}@end
			roughSampled = drawn > 0.0 ? roughSampled / drawn : mat2x3( sampled.xyz, sampled.xyz );
		}
		else
		{
			sampled = photonFarRead( P, P + G * ( 0.001 * dist ), G, N, answered );
			if( answered )
				atomicAdd( far, 1u );
			else
			{
				const mat3 y = photonSh9( N );
				float near = 0.0;
				for( int k = 0; k < 4; ++k )
				{
					const ivec2 corner = ivec2( k & 1, k >> 1 ), cell = base + corner;
					if( photonCellInside( cell.x, cell.y, int( pv.grid.x ), int( pv.grid.y ) ) < 0.5 )
						continue;
					const uint at = photonProbeIndex( cell, eye );
					if( probes[at].posW.w < 0.5 )
						continue;
					const float w = photonCellWeight( f.x, f.y, corner.x, corner.y ) * max( photonNormalWeight( dot( G, probes[at].geomW.xyz ) ), kOtherFacing );
					@foreach( 9, n )
					sampled += probeSh[at * 9u + @nu] * photonY@n( y ) * w;@end
					near += w;
				}
				answered = near > 0.0;
				sampled /= max( near, 1e-9 );
			}
			roughSampled = mat2x3( sampled.xyz, sampled.xyz );
		}

		// THE HISTORY: the pixel's point through last frame's camera of this eye, four texels, each tested on the plane
		vec4 was = vec4( 0.0 );
		mat2x3 wasRough = mat2x3( 0.0 );
		float wasN = 0.0, wasW = 0.0, wasRoughW = 0.0;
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
					const uvec2 words = jahPhotonFetch( lastRough, q, eye ).xy;
					wasRough += mat2x3( jahRgbSharedOf( words.x ), jahRgbSharedOf( words.y ) ) * w;
					wasRoughW += words.x == kJahRgbNone ? 0.0 : w;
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
		lobeIs = lobes && wasRoughW > 1e-3;
		if( lobeIs )
			rough = wasRough / wasRoughW;
		if( !found )
			atomicAdd( restarts, 1u );
		if( answered && finite3( sampled.xyz ) && finite1( sampled.w ) )
		{
			if( lobeIs && n > 0.5 && ( px.x & 7 ) == int( uint( pv.grid.z ) & 7u ) && ( px.y & 7 ) == int( uint( pv.grid.z ) >> 3u & 7u ) )
			{
				// THE LOBE's ERROR from what the frame differs by: of a mean of m frames it is s^2 ( 1 + 1 / m ), and the new mean's is
				// s^2 / ( m + 1 ); once the mean forgets, s^2 ( 1 + V ) against s^2 V, V the view's mean's variance over a frame's
				// ( 1 / ( 2N - 1 ) at the cap N: pv.grid.w holds it as the count h of 1 / ( 2h - 1 ) )
				const vec3 lum = vec3( 0.2126, 0.7152, 0.0722 );
				const float held = dot( lum * rough, share ), off = dot( lum * roughSampled, share ) - held;
				if( held > 1e-6 )
				{
					const float m = min( n, pv.history.x ), of = min( m / ( ( m + 1.0 ) * ( m + 1.0 ) ), 1.0 / ( 2.0 * pv.grid.w ) );
					const uint d = jahRestHash( uint( px.x ) * 83492791u ^ uint( px.y ) * 73856093u ^ ( uint( pv.grid.z ) * 2u + uint( eye ) ) * 2654435761u );
					atomicAdd( roughSum, uint( jahErrorWord( off * off / ( held * held ) * of, float( d >> 8u ) / 16777216.0 ) ) );
					atomicAdd( roughCount, 1u );
				}
			}
			n = min( n + 1.0, pv.history.x );
			mean = mix( mean, sampled, 1.0 / n );
			// (a lobe with no history of its own, its roughness moved into the probes' share, starts at the frame's)
			rough += ( mat2x3( max( roughSampled[0], vec3( 0.0 ) ), max( roughSampled[1], vec3( 0.0 ) ) ) - rough ) * ( lobeIs ? 1.0 / n : 1.0 );
			lobeIs = lobes;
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
	// (a word a lobe; black where no light was ever found)
	const uint t = jahRestHash( s );
	imageStore( roughMeanOut, jahPhotonAt( px, eye ), lobeIs ? uvec4( jahRgbShared( rough[0], float( t >> 8u ) / 16777216.0 ),
																	  jahRgbShared( rough[1], float( jahRestHash( t ) >> 8u ) / 16777216.0 ), 0u, 0u )
															 : uvec4( kJahRgbNone, kJahRgbNone, 0u, 0u ) );
	imageStore( skyVisOut, jahPhotonAt( px, eye ), vec4( n > 0.0 ? clamp( mean.w, 0.0, 1.0 ) : 1.0 ) );
}
