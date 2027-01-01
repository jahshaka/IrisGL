// Jahshaka - THE NEW GATHER's PROBE FILTER (photon/gather/PhotonGather.cpp): each direction of a probe's map is the weighted
// mean of the 3 x 3 probes' rays in it - a neighbour weighs by the plane and the normals (jah_photon_interp.glsl) and by the
// PARALLAX, whether its hit is seen from this probe inside the same texel - and the map is projected onto the nine spherical
// harmonics by EACH RAY's OWN direction, never the texel's centre (a centre reads the cosine 1.6 % high at 64 texels: the
// Laplacian of a cosine over a cone of 0.25 rad). What is stored is E / pi's coefficients, the sky's share in w, anchored at
// the probe's normal to the rays' own cosine sum (jah_photon_sh.glsl).
// A ray under the probe's surface brings no light and counts as the zero it is.
// The probe's error is its own rays' spread (jah_probe_error.glsl). One thread a probe, an eye a slice.
// No Hlms directive mark appears in any comment here.
@insertpiece( SetCrossPlatformSettings )
#define JAH_PHOTON_JOB 1
@insertpiece( JahPhotonGather )
@insertpiece( JahPhotonProbes )

layout( std430, ogre_U1 ) readonly restrict buffer Probes { PhotonProbe probes[]; };
layout( std430, ogre_U2 ) writeonly restrict buffer ProbeSh { vec4 probeSh[]; };
/// The frame's errors: the probes' relative errors added up (1/4096ths), the probes that have one.
layout( std430, ogre_U3 ) restrict buffer Errors { uint errorSum; uint errorCount; };
vulkan_layout( ogre_t0 ) uniform texture2D probeAtlas;
/// THE DIRECTIONAL LIGHT, a probe's 8 x 8 map as the atlas lays it: the mean radiance of the directions' rays that LEFT the surface,
/// 1 in w; 0 in w where none did. (A direction the surface cuts is the mean of its upper part: the rays under it are no light of a
/// lobe, which has none there.)
layout( ogre_u4, rgba16f ) uniform restrict writeonly image2D directionalOut;
layout( local_size_x = @value( threads_per_group_x ),
		local_size_y = @value( threads_per_group_y ),
		local_size_z = @value( threads_per_group_z ) ) in;

/// A neighbour's hit counts whole inside the texel's cone (cos a = 1 - W / 2 pi, W = 4 pi / 64) and not at twice it.
const float kConeHalf = 0.250655662;

void main()
{
	const ivec2 cell = ivec2( gl_GlobalInvocationID.xy );
	const int eye = int( gl_GlobalInvocationID.z );
	const ivec2 grid = ivec2( pv.grid.xy );
	if( cell.x >= grid.x || cell.y >= grid.y )
		return;
	const uint index = photonProbeIndex( cell, eye );
	const PhotonProbe me = probes[index];
	@foreach( 9, n )
	vec4 sh@n = vec4( 0.0 );@end
	vec4 cosineSum = vec4( 0.0 );
	float w2Var = 0.0, w2Measured = 0.0, energy = 0.0;
	if( me.posW.w > 0.5 )
	{
		const PhotonEye e = photonEye( eye );
		const float viewDistance = length( me.posW.xyz - e.pos.xyz );
		for( int lane = 0; lane < kProbeSide * kProbeSide; ++lane )
		{
			const ivec2 texel = ivec2( lane & 7, lane >> 3 );
			const vec4 own = texelFetch( probeAtlas, photonAtlasCorner( cell, eye ) + texel, 0 );
			@foreach( 9, n )
			vec4 t@n = vec4( 0.0 );@end
			vec4 tCosine = vec4( 0.0 );
			float A = 0.0, A2 = 0.0, As = 0.0, As2 = 0.0;
			vec4 above = vec4( 0.0 );
			for( int k = 0; k < 9; ++k )
			{
				const ivec2 at = cell + ivec2( k % 3 - 1, k / 3 - 1 );
				if( any( lessThan( at, ivec2( 0 ) ) ) || any( greaterThanEqual( at, grid ) ) || ( k != 4 && pv.history.w < 0.5 ) )
					continue;
				const uint nb = photonProbeIndex( at, eye );
				const PhotonProbe q = probes[nb];
				if( q.posW.w < 0.5 )
					continue;
				float a = k == 4 ? 1.0
								 : photonPlaneWeight( dot( me.geomW.xyz, q.posW.xyz - me.posW.xyz ), viewDistance ) *
									   photonNormalWeight( dot( me.geomW.xyz, q.geomW.xyz ) );
				if( a <= 0.0 )
					continue;
				const vec4 s = texelFetch( probeAtlas, photonAtlasCorner( at, eye ) + texel, 0 );
				if( s.w < -1.5 )	// (NO SAMPLE: in no sum. -1 is no ray, a real zero below the surface)
					continue;
				const vec3 dir = photonRayDir( nb, texel );
				if( k != 4 && s.w >= 0.0 )
				{
					// the hit as this probe sees it, at the nearer of the two rays' ends: both orders read one parallax
					const float t = own.w >= 0.0 ? min( own.w, s.w ) : s.w;
					const vec3 seen = q.posW.xyz + dir * t - me.posW.xyz;
					const float err = acos( clamp( dot( seen, dir ) / max( length( seen ), 1e-6 ), -1.0, 1.0 ) );
					a *= clamp( 2.0 - err / kConeHalf, 0.0, 1.0 );
				}
				const vec4 v = s.w >= 0.0 ? vec4( s.xyz, s.w >= photonSkyDistance() ? 1.0 : 0.0 ) : vec4( 0.0 );
				if( s.w >= 0.0 )
					above += vec4( s.xyz, 1.0 ) * a;
				const mat3 y = photonSh9( dir );
				@foreach( 9, n )
				t@n += v * ( a * photonY@n( y ) );@end
				const float cosine = max( dot( dir, me.normalW.xyz ), 0.0 );
				tCosine += v * ( a * cosine );
				const float lum = dot( v.xyz, vec3( 0.2126, 0.7152, 0.0722 ) ) * cosine;
				A += a;
				A2 += a * a;
				As += a * lum;
				As2 += a * lum * lum;
			}
			imageStore( directionalOut, photonAtlasCorner( cell, eye ) + texel, above.w > 0.0 ? vec4( above.xyz / above.w, 1.0 ) : vec4( 0.0 ) );
			if( A <= 0.0 )
				continue;
			@foreach( 9, n )
			sh@n += t@n / A;@end
			cosineSum += tCosine / A;
			energy += As / A;
			const float var = jahTapMeanVar( A, A2, jahTapSpread( A, As, As2 ) );
			if( var >= 0.0 )
			{
				w2Var += var;
				w2Measured += 1.0;
			}
		}
		const float se = jahProbeRelSe( w2Var, w2Measured, 64.0, 64.0, energy / 64.0, pv.grid.w );
		if( se >= 0.0 && finite1( se ) )
		{
			atomicAdd( errorSum, uint( min( se, 4.0 ) * 4096.0 ) );
			atomicAdd( errorCount, 1u );
		}
	}
	// a direction's solid angle, and the clamped cosine's share per band over pi (1, 2/3, 1/4)
	const float w = kFourPi / 64.0;
	const mat3 atNormal = photonSh9( me.normalW.xyz );
	vec4 band = vec4( 0.0 );
	@foreach( 9, n )
	sh@n *= w * photonCosineOverPi( @n );
	band += sh@n * photonY@n( atNormal );@end
	sh0 += photonAnchor( cosineSum * ( w / 3.14159265 ), band );
	@foreach( 9, n )
	probeSh[index * 9u + @nu] = sh@n;@end
}
