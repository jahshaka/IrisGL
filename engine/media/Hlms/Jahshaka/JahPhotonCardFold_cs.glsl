// Jahshaka - THE CARDS' BOUNCE, ITS FOLD (photon/gather/PhotonGather.cpp): a visit's samples into each texel's running mean,
// weight 1 / visits down to 1 / 32. The Indirect layer holds the mean radiance over the texel's cosine hemisphere (its
// irradiance / pi, no albedo); the moments layer the visits held (x) and the samples' standard deviation (y, the mean of the
// three channels). THE TEXEL's STANDARD ERROR is y / sqrt( x - 1 ): exact for the plain mean, and over the true one past the
// cap, where the running mean holds more than its last 32.
// A sample of w 0 is a texel with no ray: it holds no light and no visit. One of w -1 is NO SAMPLE (every ray of the visit was
// refused): the texel keeps its mean and its count, a mean that was to start again keeps its light and starts at the next sample. One thread a texel, a card a slice.
// No Hlms directive mark appears in any comment here.
@insertpiece( SetCrossPlatformSettings )
#define JAH_PHOTON_JOB 1
@insertpiece( JahPhotonGather )
@insertpiece( JahPhotonCards )

layout( std430, ogre_U1 ) readonly restrict buffer Visits { PhotonCardVisit visits[]; };
layout( std430, ogre_U2 ) readonly restrict buffer Samples { vec4 samples[]; };
/// The visit's texels of two visits or more: their relative standard errors added up (1/1024ths), and how many.
layout( std430, ogre_U3 ) restrict buffer Errors { uint errorSum; uint errorCount; };
layout( vulkan( ogre_u4 ) vk_comma @insertpiece( uav4_pf_type ) )
uniform restrict image2D cardIndirect;
layout( vulkan( ogre_u5 ) vk_comma @insertpiece( uav5_pf_type ) )
uniform restrict image2D cardMoments;
layout( local_size_x = @value( threads_per_group_x ),
		local_size_y = @value( threads_per_group_y ),
		local_size_z = @value( threads_per_group_z ) ) in;

void main()
{
	const PhotonCardVisit v = visits[gl_WorkGroupID.z];
	const ivec2 t = ivec2( gl_GlobalInvocationID.xy );
	const int size = int( v.rect.z );
	if( t.x >= size || t.y >= size )
		return;
	const ivec2 at = ivec2( v.rect.xy ) + t;
	const vec4 s = samples[uint( v.visit.x ) + uint( t.y * size + t.x )];
	if( s.w < -0.5 && v.visit.z < 1.5 )
	{
		if( v.visit.z > 0.5 )
			imageStore( cardMoments, at, vec4( 0.0 ) );
		return;
	}
	vec3 mean = vec3( 0.0 );
	float n = 0.0, spread = 0.0;
	if( s.w > 0.5 && finite3( s.xyz ) )
	{
		if( v.visit.z < 0.5 )
		{
			const vec4 was = imageLoad( cardIndirect, at );
			const vec2 held = imageLoad( cardMoments, at ).xy;
			if( finite3( was.xyz ) && finite1( held.x ) && finite1( held.y ) )
			{
				mean = was.xyz;
				n = held.x;
				spread = held.y;
			}
		}
		n = min( n + 1.0, float( kPhotonCardCap ) );
		const float w = 1.0 / n;
		const float off = dot( s.xyz - mean, vec3( 1.0 / 3.0 ) );
		spread = n > 1.5 ? sqrt( ( 1.0 - w ) * ( spread * spread + w * off * off ) ) : 0.0;
		mean += ( s.xyz - mean ) * w;
		const float light = dot( mean, vec3( 1.0 / 3.0 ) );
		if( n > 1.5 && light > 0.0 )
		{
			atomicAdd( errorSum, uint( min( spread / ( sqrt( n - 1.0 ) * light ), 4.0 ) * 1024.0 ) );
			atomicAdd( errorCount, 1u );
		}
	}
	// (keyed to the card's own texel and its visit: never to the atlas place)
	const float draw = v.visit.y;
	const vec3 stored = jahRestStoreMean( mean, t + ivec2( v.camPos.xy * 1024.0 ), int( v.camPos.z * 1024.0 ), draw );
	imageStore( cardIndirect, at, vec4( stored, 1.0 ) );
	imageStore( cardMoments, at, vec4( n, jahHalfStochastic( min( spread, 65504.0 ), fract( stored.x * 977.0 + draw * 0.618034 ) ), 0.0, 0.0 ) );
}
