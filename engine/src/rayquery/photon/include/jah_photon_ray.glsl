// JAH_NOT_ESTIMATE( not an estimator of its own: the ray both jobs send, its light jah_photon_hit.glsl's )
// jah_photon_ray.glsl - ONE GATHER RAY of the new module, the screen probes' and the cards' (one text, one call site a job):
// the near query, past its end the far copies, and what comes back - the hit card's light, none from the back of a one-sided
// surface, the sky's on a miss. A HIT NO CARD ANSWERS is shaded from its material (photonUncardedRadiance) and counted; one that
// cannot be is NO SAMPLE. Its bindings are the ray set's (PhotonGather.cpp) and the texture table's; a job binds its own at 2, 3, 38, 42 and 43.
// EVERY HIT ASKS FOR THE FAR CACHE at its point (jah_photon_far.glsl photonFarMark).
#ifndef JAH_PHOTON_RAY_GLSL
#define JAH_PHOTON_RAY_GLSL
#define JAH_RQ_COUNT_TRACES
#include "jah_ray_origin.glsl"	// (the arm rays.originNew at 0, and nothing else of this module)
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
layout( set = 0, binding = 23 ) uniform sampler2D jahHitCloud;
#include "jah_fork_brdf.glsl"
#define JAH_CLOUD_TAU( uv ) textureLod( jahHitCloud, uv, 0.0 ).x
#include "jah_cloud_shadow.glsl"
#define JAH_CARD_CLOUD( P ) ( JAH_HIT_CLOUD_ON ? jahCloudTransmittance( P, JAH_HIT_CLOUD_MAP, JAH_HIT_CLOUD_SUN ) : 1.0 )
#include "jah_rq_card_lights.glsl"
#include "jah_rq_card.glsl"
layout( std430, set = 0, binding = 16 ) readonly buffer JahGeomRowOfSlot { uint jahGeomRowOfSlot[]; };
layout( std430, set = 0, binding = 17 ) readonly buffer JahGeomRows { uvec4 jahGeomRows[]; };
#define JAH_GEOM_ROW_OF( slot ) jahGeomRowOfSlot[slot]
#define JAH_GEOM_LANE( row, k ) jahGeomRows[( row ) * 3u + ( k )]
#include "jah_rq_geom.glsl"
#include "jah_rq_alpha.glsl"
/// The job's rays (a continued one again): traced, that hit (an area light's own emitter too), that hit no valid card, that left to the sky, that hit a one-sided surface's back, that
/// asked the far copies; its trace calls as the seam counts them (JAH_RQ_INIT); the cards' texels gathered and covered; the rays
/// that are no sample. (The glass job's `texels` and `covered`: its records traced, those whose sum passed its pixel's top.)
layout( std430, set = 0, binding = 36 ) buffer Count
{ uint traced; uint hits; uint noCard; uint sky; uint back; uint far; uint calls; uint texels; uint covered; uint refused; } count;
/// The GPU scene's instances, ten lanes a slot (its flags: a two-sided surface has no back).
layout( std430, set = 0, binding = 37 ) readonly buffer JahHitInstances { uvec4 jahHitInstances[]; };
#define JAH_HIT_INSTANCE( s, k ) jahHitInstances[( s ) * 10u + ( k )]
#include "jah_rq_hit_flags.glsl"
#define JAH_MATERIAL_SET 1
#define JAH_MATERIAL_ROWS floatBitsToUint( pv.material.xy )
#define JAH_MATERIAL_SLOTS uint( pv.material.z )
#include "photon/include/jah_photon_material.glsl"
/// The far cache's index and atlas, as the frame's fold left them.
layout( set = 0, binding = 40 ) uniform usampler2D farIndexTex;
layout( set = 0, binding = 41 ) uniform sampler2D farAtlasTex;
#define JAH_FAR_INDEX( q ) texelFetch( farIndexTex, q, 0 ).x
#define JAH_FAR_ATLAS( q ) texelFetch( farAtlasTex, q, 0 )
#define JAH_FAR_ATLAS_AT( p ) textureLod( farAtlasTex, ( p ) / vec2( textureSize( farAtlasTex, 0 ) ), 0.0 )
#define JAH_PHOTON_FAR_MARKS
#define JAH_PHOTON_FAR_READ
#include "photon/include/jah_photon_far.glsl"
#include "jah_rq_panes.glsl"
#include "photon/include/jah_ray_origin_line.glsl"
#include "photon/include/jah_photon_hit.glsl"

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

/// What `at` holds, less the distance it reached, where the ray is NO SAMPLE: its hit named a map the bound set does not hold (jah_photon_material.glsl), or a
/// traversal was cut short. The caller's mean leaves the ray out; it is no black light. (-1 is the caller's own: no ray.)
const float kPhotonNoSample = -2.0;

/// The arm photon.refuseHits: this ray's hit is taken for one that cannot be read, whatever it met.
bool refusedByArm( vec3 dir, vec2 u )
{
	if( !( pv.material.w > 0.0 ) )
		return false;
	uint k = photonHash( floatBitsToUint( dir.x ) );
	k = photonHash( k ^ floatBitsToUint( dir.y ) );
	k = photonHash( k ^ floatBitsToUint( u.x ) );
	return float( photonHash( k ^ floatBitsToUint( u.y ) ) >> 8u ) / 16777216.0 < pv.material.w;
}

/// WHAT THE LAST RAY MET FIRST: the surface's normal turned toward the ray and its distance; 0 in w a miss, under 0 a one-sided
/// surface's back.
vec4 photonMet = vec4( 0.0 );

/// THE ARM rays.originNew AT 0 (pv.reach.w): a ray leaves a surface from a start lifted along its normal.
const uint kArmOriginLifted = 8u;

/// THE ARM hit.legsShared: a continued ray's second leg draws with the first's numbers.
const uint kArmLegsShared = 32u;

/// Where a ray along `dir` leaves the surface point P of the geometric normal N and the shading normal Ns (jah_ray_origin_line.glsl).
JahRayStart photonStart( vec3 P, vec3 N, vec3 Ns, vec3 dir, float carried, float pointError, float drawn )
{
	if( ( uint( pv.reach.w ) & kArmOriginLifted ) != 0u )
		return jahRayStartAt( jahRayOrigin( P, N, carried, pointError + drawn ) );
	return jahRayLineStart( P, N, Ns, dir, carried, pointError, drawn, 0x0Fu );
}

/// The radiance arriving along `dir`, `at` its distance, or kPhotonNoSample less it. `share` the ray's share of the sphere: the cone its
/// hit's lobe is read at; `u` the hit's two uniforms. THE SKY IS READ AT THE RAY's OWN DIRECTION, no wider: the rays are spread
/// over their share by their draws, and a wider read would bring the sky through a wall beside an opening. HELD AT WHAT A HALF
/// FLOAT HOLDS and no lower: the answer feeds a mean, and a bound on a bright ray would be a bias of it.
/// CONTINUED ONCE at a card's hit whose lobe is narrower than the ray's own floor (jah_photon_hit.glsl PhotonNext); past the near
/// query's end either leg asks the far copies. So a ray's trace calls are at most FarLattice.h's callsARay.
/// A PANE IS CROSSED, never hit (photonPanes): what stands behind it comes weighted by what it passes, its own light beside.
/// AN AREA LIGHT IS MET by the continued ray alone (photonAreaAlong): the surface it left asked none from the light's side.
/// Each leg draws its own numbers: a product of two draws made of one number is biased where they move together.
/// A flat mirror keeps the ray's cone: the second hit's lobe is read at the first's.
/// THE REFLECTION's JOB (JAH_PHOTON_REFLECT): `share` is its lobe's, alpha^2 / ( 1 + alpha^2 ); the first hit is photonReflectedRadiance's and
/// the ray is continued for the share of that hit's lobe a ray answers. ITS WORST CASE (W) is 14 trace calls: two legs of a near and a far
/// query, five shadow rays at the first hit and three at the second, and the near and far query toward an emitter.
#ifdef JAH_PHOTON_REFLECT
vec4 photonScreen( uint slot, uint geometry, uint primitive, vec2 bary, vec3 P, vec3 facing, bool far, float stays );	// (jah_reflect_screen.glsl)
#endif
vec3 photonRay( JahRayStart start, vec3 dir, float share, vec2 u, out float at )
{
	vec3 origin = start.origin;
	float cone = photonRayCone( share );
	vec3 light = vec3( 0.0 ), carried = vec3( 1.0 );
	at = -1.0;
	photonMet = vec4( 0.0 );
	for( int leg = 0; leg < 2; ++leg )
	{
		bool cut = false, hit = false, far = false, emitter = false;
		uint slot = 0u, geometry = 0u, primitive = 0u;
		vec2 bary = vec2( 0.0 );
		mat4x3 o2w = mat4x3( 0.0 );
		float reached = photonSkyDistance();
		PhotonNext next = PhotonNext( vec3( 0.0 ), vec3( 0.0 ) );
		vec3 got = vec3( 0.0 ), from = origin;
		atomicAdd( count.traced, 1u );
		// the near copies; then, past their query's end, the far ones that stand in for them: geometry with no card of its own
		for( int part = 0; part < 2 && !hit && !cut; ++part )
		{
			if( part == 1 && !( pv.reach.z > pv.reach.x ) )
				break;
			const float end = part == 0 ? pv.reach.x : pv.reach.z;
			JahRq rq;
			JahPanes panes = jahPanesNone();
			// (held at the query's end: a grazing ray of a far point may leave its own surface past the near query's end, and a query
			// that starts past its end is undefined)
			const float leaves = leg == 0 ? start.tMin : 0.0;
			JAH_RQ_INIT( rq, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_NONE ), part == 0 ? 0x0Fu : 0x10u, origin,
						 min( part == 1 ? max( pv.reach.y, leaves ) : leaves, end ), dir, end );
			JAH_RQ_PROCEED_PANES( rq, panes, cut )
			if( part == 1 )
				atomicAdd( count.far, 1u );
			hit = !cut && jahRqType( rq, true ) == JAH_RQ_HIT_TRIANGLE;
			if( hit )
			{
				far = part == 1;
				reached = min( jahRqT( rq, true ), 0.999 * photonSkyDistance() );
				slot = uint( jahRqCustomIndex( rq, true ) );
				geometry = uint( jahRqGeometry( rq, true ) );
				primitive = uint( jahRqPrimitive( rq, true ) );
				bary = jahRqBary( rq, true );
				o2w = jahRqObjectToWorld( rq, true );
			}
			if( !cut && leg == 1 && ( uint( pv.reach.w ) & kArmAreaFloored ) == 0u )
			{
				light += carried * photonAreaAlong( origin, dir, part == 0 ? 0.0 : pv.reach.x, hit ? reached : end, panes, emitter );
				emitter = emitter && hit;
			}
			// (a pane the near query crossed is not crossed again: the far copies' past its end)
			if( !cut && panes.n > 0 )
			{
				float through;
				jahPanesBetween( panes, part == 0 ? 0.0 : pv.reach.x, hit ? reached : end );
				const vec3 shown = photonPanes( panes, origin, dir, cone, through );
#ifdef JAH_PHOTON_REFLECT
				if( !photonEmitAlone )
#endif
				light += carried * shown;
				carried *= through;
			}
		}
		bool sampled = !cut;
		if( hit && leg == 0 && refusedByArm( dir, u ) )
		{
			atomicAdd( count.hits, 1u );
			sampled = false;
		}
		else if( emitter )
			atomicAdd( count.hits, 1u );
		else if( hit )
		{
			vec3 wound;
			if( !jahHitWoundNormal( slot, geometry, primitive, o2w, wound ) )
				wound = -dir;
			atomicAdd( count.hits, 1u );
			if( photonIsBack( wound, dir, ( jahHitFlags( slot ) & kJahHitGpuTwoSided ) != 0u ) )
			{
				atomicAdd( count.back, 1u );
				if( leg == 0 )
					photonMet = vec4( -dir, -1.0 );
			}
			else
			{
				bool ok = false;
				const vec3 P = origin + dir * reached, facing = dot( wound, dir ) > 0.0 ? -wound : wound;
				if( leg == 0 )
					photonMet = vec4( facing, max( reached - start.back, 1e-6 ) );
				photonFarMark( P );
				from = jahHitOrigin( P, facing, reached, far ? JAH_HIT_FAR_LIFT : 0.0 );
#ifdef JAH_PHOTON_REFLECT
				if( leg == 0 )
				{
					// (the second hit's lobe is read at the two lobes' own width: alphas add as variances)
					float alpha;
					const float passed = share / max( 1.0 - share, 1e-6 );
					sampled = photonReflectedRadiance( slot, geometry, primitive, bary, o2w, dir, reached, P, from, facing, far, passed, u, next, ok, alpha, got );
					const float a2 = alpha * alpha + passed;
					cone = photonRayCone( a2 / ( 1.0 + a2 ) );
					if( sampled && !photonEmitAlone )
					{
						const vec4 shown = photonScreen( slot, geometry, primitive, bary, P, facing, far, photonScreenStays );
						got = mix( got, shown.xyz, shown.w );
						next.weight *= 1.0 - shown.w;
						photonHitExact = mix( photonHitExact, 1.0, shown.w );
					}
					if( !ok )
						atomicAdd( count.noCard, 1u );
					ok = true;
				}
				else
#endif
				if( !far )
					got = photonCardRadiance( slot, P, from, facing, -dir, cone, u, leg == 1, false, next, ok );
				if( !ok )
				{
					atomicAdd( count.noCard, 1u );
					sampled = photonUncardedRadiance( slot, geometry, primitive, bary, o2w, dir, reached, P, from, facing, cone, u, got );
				}
			}
		}
		else if( !cut )
		{
#ifdef JAH_PHOTON_REFLECT
			if( !photonEmitAlone )
#endif
			got = jahEnvCone( dir, 0.0 );
			atomicAdd( count.sky, 1u );
		}
		// (the distance from the surface point; what is past the near query keeps the sky's own)
		const float away = hit ? max( reached - start.back, 0.0 ) : reached;
		if( !sampled )
		{
			atomicAdd( count.refused, 1u );
			at = kPhotonNoSample - ( leg == 0 ? away : at );
			return vec3( 0.0 );
		}
		light += carried * got;
		at = leg == 0 ? away : at;
		if( !any( greaterThan( next.weight, vec3( 0.0 ) ) ) )
			break;
		carried *= next.weight;
		photonPixel.y += reached;
		origin = from;
		dir = next.dir;
		if( ( uint( pv.reach.w ) & kArmLegsShared ) == 0u )
		{
			const uint k = photonHash( floatBitsToUint( u.x ) ^ photonHash( floatBitsToUint( u.y ) ^ 0x6a09e667u ) );
			u = vec2( k >> 8u, photonHash( k ) >> 8u ) / 16777216.0;
		}
	}
	return finite3( light ) ? clamp( light, vec3( 0.0 ), vec3( kMaxStoreRadiance ) ) : vec3( 0.0 );
}

#endif   // JAH_PHOTON_RAY_GLSL
