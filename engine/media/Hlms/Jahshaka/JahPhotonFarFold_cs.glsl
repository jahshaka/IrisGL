// Jahshaka - THE FAR CACHE, ITS FOLD (photon/gather/PhotonGather.cpp recordFar): a visit's 64 rays (a restart's first visit: kFarFirstRays times 64) into the probe's three tiles
// (jah_photon_far.glsl). A direction's mean takes its sample with weight 1 / visits down to 1 / 32; the irradiance is made again
// from the means at each visit: E( n ) / pi = the sum of a direction's light times max( 0, n . d ) over the sum of those weights,
// so a constant light is itself. A direction not yet sampled is in neither sum. A sample of w -1 is NO SAMPLE: its direction
// keeps what it holds. One group a probe, one thread a texel of each tile.
// No Hlms directive mark appears in any comment here.
@insertpiece( SetCrossPlatformSettings )
#define JAH_PHOTON_JOB 1
@insertpiece( JahPhotonGather )
@insertpiece( JahPhotonCards )
@insertpiece( JahPhotonFar )
@insertpiece( JahHalfRound )

layout( std430, ogre_U1 ) readonly restrict buffer Visits { PhotonFarVisit visits[]; };
/// Two a ray: its light and whether it is a sample; the plane it met (jah_photon_far.glsl), the height in w.
layout( std430, ogre_U2 ) readonly restrict buffer Samples { vec4 samples[]; };
layout( std430, ogre_U3 ) restrict buffer Errors { uint errorSum; uint errorCount; };
layout( vulkan( ogre_u4 ) vk_comma @insertpiece( uav4_pf_type ) )
uniform restrict image2D farAtlas;
layout( vulkan( ogre_u5 ) vk_comma @insertpiece( uav5_pf_type ) )
uniform restrict writeonly uimage2D farIndex;
layout( local_size_x = @value( threads_per_group_x ),
		local_size_y = @value( threads_per_group_y ),
		local_size_z = @value( threads_per_group_z ) ) in;

shared vec4 gLight[64];	// a direction's mean, w its share of the sky (-1: never sampled)

void main()
{
	const PhotonFarVisit v = visits[gl_WorkGroupID.z];
	const ivec2 t = ivec2( gl_LocalInvocationID.xy );
	const int lane = t.y * 8 + t.x, place = int( v.job.x );
	if( place < 0 )
	{
		if( lane == 0 )
			imageStore( farIndex, photonFarEntry( int( v.job.y ) ), uvec4( 0u ) );
	}
	else if( v.job.z < 2.5 )	// (a restart's further rays are folded with its first)
	{
		const ivec2 atA = photonFarTile( place, 0 ) + t, atC = photonFarTile( place, 2 ) + t;
		const uint from = ( gl_WorkGroupID.z * 64u + uint( lane ) ) * 2u;
		vec4 mean = v.job.z < 1.5 ? imageLoad( farAtlas, atA ) : vec4( 0.0 );
		vec4 plane = v.job.z < 0.5 ? imageLoad( farAtlas, atC ) : vec4( 0.0 );
		bool holds = v.job.z < 1.5;
		const int sets = v.job.z > 0.5 && v.job.z < 1.5 ? kFarFirstRays : 1;
		float told = -1.0;
		for( int k = 0; k < sets; ++k )
		{
			const vec4 s = samples[from + uint( k ) * 128u], met = samples[from + uint( k ) * 128u + 1u];
			if( !( s.w > 0.5 && finite3( s.xyz ) ) )
				continue;
			const float n = min( plane.w + 1.0, kPhotonCardCount ), w = 1.0 / min( n, float( kPhotonCardCap ) );
			const float off = dot( s.xyz - mean.xyz, vec3( 1.0 / 3.0 ) );
			mean.w = n > 1.5 ? sqrt( ( 1.0 - w ) * ( mean.w * mean.w + w * off * off ) ) : 0.0;
			mean.xyz += ( s.xyz - mean.xyz ) * w;
			if( n < 1.5 || met.w < plane.z )
				plane.xyz = vec3( photonOctOf( met.xyz ), met.w );
			plane.w = n;
			holds = true;
			const float light = dot( mean.xyz, vec3( 1.0 / 3.0 ) );
			told = n > 1.5 && light > 0.0 ? mean.w / ( sqrt( photonCardHeld( n ) - 1.0 ) * light ) : -1.0;
		}
		if( told >= 0.0 )
		{
			atomicAdd( errorSum, uint( min( told, 4.0 ) * 1024.0 ) );
			atomicAdd( errorCount, 1u );
		}
		// (keyed to the probe's own place in the world and its visit)
		mean.xyz = jahRestStoreMean( mean.xyz, t + ivec2( v.at.xy * 1024.0 ), int( v.at.z * 1024.0 ), v.at.w );
		mean.w = jahHalfStochastic( min( mean.w, 65504.0 ), fract( mean.x * 977.0 + v.at.w * 0.618034 ) );
		imageStore( farAtlas, atA, mean );
		imageStore( farAtlas, atC, jahRoundHalf( plane ) );
		gLight[lane] = holds ? vec4( mean.xyz, plane.z > 0.5 * kFarOpen ? 1.0 : 0.0 ) : vec4( 0.0, 0.0, 0.0, -1.0 );
		memoryBarrierShared();
		barrier();

		// THE IRRADIANCE at the map's 7 x 7 nodes
		const vec3 normal = photonDirOf( min( vec2( t ) / 6.0, vec2( 1.0 ) ) );
		vec4 sum = vec4( 0.0 );
		float weight = 0.0;
		for( int k = 0; k < 64; ++k )
		{
			const float c = max( dot( normal, photonDirOf( ( vec2( k % 8, k / 8 ) + 0.5 ) / 8.0 ) ), 0.0 );
			if( gLight[k].w < -0.5 )
				continue;
			sum += gLight[k] * c;
			weight += c;
		}
		imageStore( farAtlas, photonFarTile( place, 1 ) + t, jahRoundHalf( weight > 0.0 ? sum / weight : vec4( 0.0 ) ) );
		if( lane == 0 )
			imageStore( farIndex, photonFarEntry( int( v.job.y ) ), uvec4( uint( place + 1 ) | uint( v.job.w ) << 16u ) );
	}
}
