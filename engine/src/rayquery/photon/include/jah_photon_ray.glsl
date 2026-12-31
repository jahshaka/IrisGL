// JAH_NOT_ESTIMATE( not an estimator of its own: the ray both jobs send, its light jah_photon_hit.glsl's )
// jah_photon_ray.glsl - ONE GATHER RAY of the new module, the screen probes' and the cards' (one text, one call site a job):
// the near query, past its end the far copies, and what comes back - the hit card's light, none from the back of a one-sided
// surface, the sky's on a miss. A HIT WITH NO VALID CARD RETURNS NO LIGHT AND IS COUNTED. Its bindings are the ray set's
// (PhotonGather.cpp); a job binds its own at 2, 3 and 38.
#ifndef JAH_PHOTON_RAY_GLSL
#define JAH_PHOTON_RAY_GLSL
#define JAH_RQ_COUNT_TRACES
#include "jah_ray_origin.glsl"
#include "jah_half_round.glsl"

layout( set = 0, binding = 0 ) uniform JahTlas tlas;
layout( set = 0, binding = 4 ) uniform samplerCube skyCube;
#define JAH_ENV_CUBE_ON JAH_SKY_ON
#define JAH_ENV_SAMPLE( d, l ) textureLod( skyCube, d, l ).xyz
#define JAH_ENV_MIPS float( textureQueryLevels( skyCube ) )
#define JAH_ENV_SH_C0 JAH_SKY_COLOUR
#define JAH_ENV_SH_C1 vec3( 0.0 )
#define JAH_ENV_SH_C2 vec3( 0.0 )
#define JAH_ENV_SH_C3 vec3( 0.0 )
#define JAH_ENV_SH_C4 vec3( 0.0 )
#define JAH_ENV_SH_C5 vec3( 0.0 )
#define JAH_ENV_SH_C6 vec3( 0.0 )
#define JAH_ENV_SH_C7 vec3( 0.0 )
#define JAH_ENV_SH_C8 vec3( 0.0 )
#include "jah_environment.glsl"
#define JAH_CARD_BINDING_BASE 5
#define JAH_CARD_VIEW_BINDING_BASE 9
#include "jah_rq_card_bindings.glsl"
#include "jah_rq_card_lights.glsl"
#include "jah_rq_card.glsl"
layout( std430, set = 0, binding = 16 ) readonly buffer JahGeomRowOfSlot { uint jahGeomRowOfSlot[]; };
layout( std430, set = 0, binding = 17 ) readonly buffer JahGeomRows { uvec4 jahGeomRows[]; };
#define JAH_GEOM_ROW_OF( slot ) jahGeomRowOfSlot[slot]
#define JAH_GEOM_LANE( row, k ) jahGeomRows[( row ) * 3u + ( k )]
#include "jah_rq_geom.glsl"
#include "jah_rq_alpha.glsl"
#include "photon/include/jah_photon_hit.glsl"
/// The job's rays (a continued one again): traced, that hit, that hit no valid card, that left to the sky, that hit a one-sided surface's back, that
/// asked the far copies; its trace calls as the seam counts them (JAH_RQ_INIT); the cards' texels gathered and covered.
layout( std430, set = 0, binding = 36 ) buffer Count
{ uint traced; uint hits; uint noCard; uint sky; uint back; uint far; uint calls; uint texels; uint covered; } count;
/// The GPU scene's instances, ten lanes a slot (its flags: a two-sided surface has no back).
layout( std430, set = 0, binding = 37 ) readonly buffer JahHitInstances { uvec4 jahHitInstances[]; };
#define JAH_HIT_INSTANCE( s, k ) jahHitInstances[( s ) * 10u + ( k )]
#include "jah_rq_hit_flags.glsl"

vec4 jahCardLobe( float v, float r )
{
	vec4 ab = vec4( 0.0 );
	const uvec2 t = JAH_HIT_TABLE;
	if( ( t.x | t.y ) != 0u )
	{
		jahSpecularAlbedo( v, r, ab.x, ab.y );
		jahSpecularAlbedoHemi( r, ab.z, ab.w );
	}
	return ab;
}

/// The radiance arriving along `dir`, `at` its distance. `share` the ray's share of the sphere: the cone its hit's lobe is
/// read at; `skySpread` the sky read's footprint; `u` the hit's two uniforms. HELD AT WHAT A HALF FLOAT HOLDS and no lower: the
/// answer feeds a mean, and a bound on a bright ray would be a bias of it.
/// CONTINUED ONCE at a hit whose lobe is narrower than the ray's own floor (jah_photon_hit.glsl PhotonNext), and then never past
/// the near query's end: a ray is at most two trace calls and each hit's shadow rays (CardSchedule.h callsARay), so a mirror does
/// not show the far copies.
/// A flat mirror keeps the ray's cone: the second hit's lobe and the sky are read at the first's.
vec3 photonRay( vec3 origin, vec3 dir, float share, float skySpread, vec2 u, out float at )
{
	const float cone = photonRayCone( share );
	vec3 light = vec3( 0.0 ), carried = vec3( 1.0 );
	at = -1.0;
	for( int leg = 0; leg < 2; ++leg )
	{
		bool cut = false;
		PhotonNext next = PhotonNext( vec3( 0.0 ), vec3( 0.0 ) );
		vec3 got = vec3( 0.0 ), from = origin;
		float reached;
		JahRq rq;
		JAH_RQ_INIT( rq, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_NONE ), 0x0Fu, origin, 0.0, dir, pv.reach.x );
		JAH_RQ_PROCEED( rq, cut )
		atomicAdd( count.traced, 1u );
		if( !cut && jahRqType( rq, true ) == JAH_RQ_HIT_TRIANGLE )
		{
			reached = min( jahRqT( rq, true ), 0.999 * photonSkyDistance() );
			const uint slot = uint( jahRqCustomIndex( rq, true ) );
			vec3 wound;
			if( !jahHitWoundNormal( slot, uint( jahRqGeometry( rq, true ) ), uint( jahRqPrimitive( rq, true ) ),
									jahRqObjectToWorld( rq, true ), wound ) )
				wound = -dir;
			atomicAdd( count.hits, 1u );
			if( photonIsBack( wound, dir, ( jahHitFlags( slot ) & kJahHitGpuTwoSided ) != 0u ) )
				atomicAdd( count.back, 1u );
			else
			{
				bool ok;
				const vec3 P = origin + dir * reached, facing = dot( wound, dir ) > 0.0 ? -wound : wound;
				from = jahRayOrigin( P, facing, reached, 0.0 );
				got = photonCardRadiance( slot, P, from, facing, -dir, cone, u, leg == 1, next, ok );
				if( !ok )
					atomicAdd( count.noCard, 1u );
			}
		}
		else
		{
			// past the near query's end the far copies stand in: geometry with no card of its own
			bool far = false;
			if( leg == 0 && !cut && pv.reach.z > pv.reach.x )
			{
				JahRq rf;
				JAH_RQ_INIT( rf, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_NONE ), 0x10u, origin, pv.reach.y, dir, pv.reach.z );
				JAH_RQ_PROCEED( rf, cut )
				atomicAdd( count.far, 1u );
				far = !cut && jahRqType( rf, true ) == JAH_RQ_HIT_TRIANGLE;
				if( far )
					reached = min( jahRqT( rf, true ), 0.999 * photonSkyDistance() );
			}
			if( far || cut )
			{
				reached = far ? reached : pv.reach.x;
				atomicAdd( count.hits, 1u );
				atomicAdd( count.noCard, 1u );
			}
			else
			{
				got = jahEnvCone( dir, skySpread );
				reached = photonSkyDistance();
				atomicAdd( count.sky, 1u );
			}
		}
		light += carried * got;
		at = leg == 0 ? reached : at;
		if( !any( greaterThan( next.weight, vec3( 0.0 ) ) ) )
			break;
		carried = next.weight;
		origin = from;
		dir = next.dir;
	}
	return finite3( light ) ? clamp( light, vec3( 0.0 ), vec3( kMaxStoreRadiance ) ) : vec3( 0.0 );
}

#endif   // JAH_PHOTON_RAY_GLSL
