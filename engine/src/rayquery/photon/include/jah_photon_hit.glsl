// JAH_ESTIMATE( hit.radiance, photon_card ) the card alone, the lights' lobe toward the ray
// jah_photon_hit.glsl - ONE HIT SHADING (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 2): what a ray of the new
// module returns at a hit. A GATHER RAY at a carded hit returns the CARD's RADIANCE ALONE: what the card emits, reflects of
// its direct light, each light's lobe evaluated toward the ray, and of its stored bounce. Nothing is added beside the card.
//
// THE LOBE's FLOOR: a ray stands for a cone of half angle `cone`, and a lobe narrower than the cone is found by a rare ray
// that then carries it all (a lamp's glint in a polished pane, thousands of times the mean pixel). Its GGX alpha is at least
// the width the lamp's own size would give it at that angle, kJahSphereLobeK x cone; more rays make a smaller cone and a
// lower floor, so the picture still converges to the true lobe. A NAMED LIMIT: an area light's lobe takes it too, and
// the light of a smoother surface is spread wider than it is (at its true width the gather's noise breaks its step law). The view of the card's diffuse light keeps the true one.
//
// AN AREA LIGHT's LOBE is one point drawn uniformly on its rectangle, SEEN BY A SHADOW RAY from the hit (photonAreaLobe): unbiased.
// (The card's stored byte is an average over the light, weighted for diffuse light: a lobe looks at one side of it.) The two
// strongest lights there are traced each, the others by one drawn among them over its probability: at most kAreaRaysAHit rays
// a hit (CardSchedule.h) whatever the lights.
//
// A LOBE NARROWER THAN THAT FLOOR SENDS ON ITS IMAGE (PhotonNext): the stored bounce is the light arriving from every side, and a
// polished surface returns what stands in one direction. The hit asks for the ray to be CONTINUED ONCE: one draw of the true lobe
// (the centre ray on a mirror), whose light comes back by the lobe's directional albedo; the bounce then keeps the diffuse share
// alone. The second hit reads its bounce by the directional albedo whatever its lobe, as every rougher one does: no recursion.
//
// ITS OWN VALIDITY: a card answers when it was captured and its direct light relit under the module (kPhotonCardDirect),
// never by the old bit, which asks for a marched bounce the new cards do not hold.
//
// Included after jah_rq_card.glsl, whose pick and lights' lobe it reads through the caller's bindings, and jah_rq_alpha.glsl.
#ifndef JAH_PHOTON_HIT_GLSL
#define JAH_PHOTON_HIT_GLSL
#include "jah_reflect_draw.glsl"
#include "jah_area_strata.glsl"

const uint kPhotonCardBounce = 8u;	///< ...kGpuCardBounce: the Indirect layer holds the card's bounce
const uint kPhotonCardDirect = 4u;	///< SurfaceCache's kGpuCardDirect: the radiance is the direct half alone

/// The half angle of the cap that holds the share `share` of the sphere: the cone one ray of 1 / share stands for.
float photonRayCone( float share ) { return acos( 1.0 - 2.0 * share ); }

/// THE BACK FACE LAW: a ray that meets the back of a one-sided surface is inside a solid and carries no light. `wound` the
/// hit triangle's wound normal, `twoSided` its instance's (jahHitFlags).
bool photonIsBack( vec3 wound, vec3 dir, bool twoSided ) { return !twoSided && dot( wound, dir ) > 0.0; }

/// The area lights' lobe toward V: Le x lobe x cos x cos' x area / d^2 at each light's one drawn point, Le = v1 / pi the
/// rectangle's radiance (v1 its irradiance scale, jah_rq_hit_direct.glsl), in its range window, seen along a ray from `from`
/// (P lifted off its surface). `u` the hit's two uniforms, turned by a fixed step for each light.
vec3 photonAreaLobe( vec3 P, vec3 from, vec3 N, vec3 V, float r, vec3 F0, float w, vec2 u )
{
	const uvec2 a = JAH_HIT_TABLE;
	if( ( a.x | a.y ) == 0u )
		return vec3( 0.0 );
	JahHitTableRef T = JahHitTableRef( a );
	const uint base = T.u[2];
	// (the count by the table's own section and its buffer's capacity, as jahHitLightCount's)
	const float held = JAH_HIT_PARAMS.worldMax.w;
	const uint most = min( T.u[3] > base ? ( T.u[3] - base ) / kJahHitLightWords : 0u,
						   finite1( held ) ? uint( clamp( held, 0.0, 16777216.0 ) ) : 0u );
	const uint count = min( T.u[0], most );
	// the two strongest and the one drawn among the rest: a point (w: its unshadowed luminance, 0 none) and its light
	vec4 first = vec4( 0.0 ), second = vec4( 0.0 ), drawn = vec4( 0.0 );
	vec3 firstL = vec3( 0.0 ), secondL = vec3( 0.0 ), drawnL = vec3( 0.0 );
	float rest = 0.0;
	uint seed = photonHash( floatBitsToUint( u.x ) ^ photonHash( floatBitsToUint( u.y ) ) );
	for( uint i = 0u; i < count; ++i )
	{
		const uint o = base + i * kJahHitLightWords;
		if( int( uintBitsToFloat( T.u[o + 3u] ) + 0.5 ) != 5 )
			continue;
		const vec3 centre = uintBitsToFloat( uvec3( T.u[o], T.u[o + 1u], T.u[o + 2u] ) );
		const vec4 v1 = uintBitsToFloat( uvec4( T.u[o + 4u], T.u[o + 5u], T.u[o + 6u], T.u[o + 7u] ) );
		const vec3 faces = uintBitsToFloat( uvec3( T.u[o + 8u], T.u[o + 9u], T.u[o + 10u] ) );
		const bool twoSided = uintBitsToFloat( T.u[o + 15u] ) > 0.5;
		const vec3 c0 = uintBitsToFloat( uvec3( T.u[o + 16u], T.u[o + 17u], T.u[o + 18u] ) );
		const vec3 eu = uintBitsToFloat( uvec3( T.u[o + 20u], T.u[o + 21u], T.u[o + 22u] ) ) - c0;
		const vec3 ev = uintBitsToFloat( uvec3( T.u[o + 28u], T.u[o + 29u], T.u[o + 30u] ) ) - c0;
		const vec2 at = fract( u + float( i ) * vec2( 0.7548776662, 0.5698402910 ) );
		vec4 q = vec4( c0 + eu * at.x + ev * at.y, 0.0 );
		const vec3 d = q.xyz - P;
		const float d2 = dot( d, d );
		if( !( d2 > 1e-12 ) )
			continue;
		const vec3 L = d / sqrt( d2 );
		const float mu = dot( N, L );
		const float leaves = twoSided ? abs( dot( L, faces ) ) : -dot( L, faces );
		if( !( mu > 0.0 ) || !( leaves > 0.0 ) )
			continue;
		const float window = v1.w > 0.0 ? jahLightWindow( length( centre - P ), v1.w ) : 1.0;
		vec3 l = v1.xyz * ( 0.318309886 * window * mu * leaves * length( cross( eu, ev ) ) / d2 ) *
				 jahSpecularLobe( N, L, V, r, F0, w );
		q.w = dot( l, vec3( 0.2126, 0.7152, 0.0722 ) );
		if( !( q.w > 0.0 ) )
			continue;
		if( q.w > first.w )
		{
			const vec4 p = first;
			const vec3 pl = firstL;
			first = q;
			firstL = l;
			q = p;
			l = pl;
		}
		if( q.w > second.w )
		{
			const vec4 p = second;
			const vec3 pl = secondL;
			second = q;
			secondL = l;
			q = p;
			l = pl;
		}
		if( q.w > 0.0 )
		{
			// (kept with the probability q.w / rest: over the whole list each stands with its share of the rest)
			rest += q.w;
			seed = photonHash( seed + 0x9e3779b9u );
			if( float( seed ) * 2.3283064e-10 * rest < q.w || !( drawn.w > 0.0 ) )
			{
				drawn = q;
				drawnL = l;
			}
		}
	}
	if( drawn.w > 0.0 )
		drawnL *= rest / drawn.w;
	vec3 sum = vec3( 0.0 );
	for( int k = 0; k < 3; ++k )
	{
		const vec4 q = k == 0 ? first : k == 1 ? second : drawn;
		if( !( q.w > 0.0 ) )
			continue;
		// (every shadow caster, short of the light by the strata's own end: its emitter is not its shadow)
		const vec3 to = q.xyz - from;
		const float far = length( to ), reach = far - kAreaLampEnd;
		float seen = 1.0;
		if( reach > 0.0 )
		{
			JahRq rq;
			JAH_RQ_INIT( rq, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_FIRST_HIT ), 0x01u, from, 0.0, to / far, reach );
			JAH_RQ_PROCEED_TRANSMIT( rq, seen )
			seen = jahRqType( rq, true ) == JAH_RQ_HIT_TRIANGLE ? 0.0 : seen;
		}
		sum += ( k == 0 ? firstL : k == 1 ? secondL : drawnL ) * seen;
	}
	return sum;
}

/// The ray a narrow lobe is continued by: its direction, and what the light it brings is multiplied by (0: none).
struct PhotonNext { vec3 dir; vec3 weight; };

/// One draw of the lobe about N toward V, `g` the surface's plane: a draw under it folds about it (jah_reflect_draw.glsl), one
/// that left N's side brings nothing. `es` the lobe's directional albedo, `ab` its table's A + B: the draws' mean is es x the
/// lobe's normalised mean of the light.
PhotonNext photonLobeDraw( vec3 N, vec3 g, vec3 V, float alpha, vec3 es, float ab, vec2 u )
{
	PhotonNext next = PhotonNext( reflect( -V, N ), es );
	const bool centre = alpha <= kMirrorPackAlpha;
	if( !centre )
	{
		vec3 T, B;
		jahReflectFrame( N, T, B );
		const vec3 h = jahGgxVndf( vec3( dot( V, T ), dot( V, B ), dot( V, N ) ), alpha, u );
		next.dir = reflect( -V, normalize( h.x * T + h.y * B + h.z * N ) );
	}
	const bool left = !( dot( next.dir, N ) > 0.0 );
	next.dir -= 2.0 * min( dot( next.dir, g ), 0.0 ) * g;
	if( !centre )
		next.weight *= left ? 0.0 : jahReflectGain( N, g, V, next.dir, alpha, ab );
	return next;
}

/// `from`: the hit lifted off its surface, where a ray that leaves it starts. `last`: the ray was continued already. `next` the ray
/// to continue it by.
vec3 photonCardRadiance( uint slot, vec3 hitPos, vec3 from, vec3 facing, vec3 toViewer, float cone, vec2 u, bool last, out PhotonNext next,
						 out bool ok )
{
	next = PhotonNext( vec3( 0.0 ), vec3( 0.0 ) );
	const JahCardPick pick = jahCardPick( slot, hitPos, facing );
#ifdef JAH_CARD_DEMAND
	jahCardDemand( slot, pick, facing );
#endif
	ok = pick.ok && ( jahCards[pick.card].atlas.w & kPhotonCardDirect ) != 0u;
	if( !ok )
		return vec3( 0.0 );
	const vec3 axis = jahCards[pick.card].axis.xyz;
	const vec4 albedo = JAH_CARD_ALBEDO( pick.texel );
	const vec3 n = JAH_CARD_NORMAL( pick.texel ).xyz * 2.0 - 1.0;
	const vec3 stored = normalize( normalize( jahCards[pick.card].rowU.xyz ) * n.x +
								   normalize( jahCards[pick.card].rowV.xyz ) * n.y + axis * n.z );
	// within the 8-bit format's quantum of the card's axis the normal IS the plane (the relight's rule)
	const vec3 N = dot( stored, axis ) > 0.99985 ? axis : stored;
	const float alpha = JAH_CARD_SHADOW_ROUGH( pick.texel ).y / 1.001001 + 0.001;
	const float r = sqrt( max( alpha, 0.0 ) );
	const vec4 spec = JAH_CARD_SPECULAR( pick.texel );
	const vec3 V = normalize( toViewer );
	vec3 lobe = vec3( 0.0 );
	if( spec.w > 0.0 )
	{
		const float floored = max( r, sqrt( kJahSphereLobeK * cone ) );
		const vec3 F0 = spec.www * 0.04 + spec.xyz * 0.96;
		const uvec4 lampBits = JAH_CARD_LAMP_BITS( pick.texel );
		lobe = jahCardLightsLobe( hitPos, N, V, floored, F0, spec.w, JAH_CARD_SUN_VIS( pick.texel ), lampBits, pick.card ) +
			   photonAreaLobe( hitPos, from, N, V, floored, F0, spec.w, u );
	}
	const vec4 lobes = jahCardLobe( clamp( dot( N, V ), 0.0, 1.0 ), r );
	vec3 cut;
	vec3 light = lobe + jahCardReadView( JAH_CARD_RADIANCE( pick.texel ), vec3( 0.0 ), JAH_CARD_FLAT( pick.texel ), albedo.xyz,
										 spec, alpha, lobes, false, kJahCardNearMirrorAlpha, cut );
	// THE BOUNCE: the layer holds the light arriving, the mean radiance over the hemisphere; the surface sends it on by its
	// albedo and its lobe's directional albedo, each by this view's share (jah_card_view.glsl's coupled lobe)
	if( ( jahCards[pick.card].atlas.w & kPhotonCardBounce ) != 0u )
	{
		const vec3 es = jahCardEs( lobes.xy, spec.www * 0.04 + spec.xyz * 0.96, spec.w );
		const bool narrow = !last && spec.w > 0.0 && alpha < kJahSphereLobeK * cone && dot( N, V ) > 0.0;
		if( narrow )
			next = photonLobeDraw( N, facing, V, alpha, es, lobes.x + lobes.y, fract( u.yx + vec2( 0.5545497, 0.3085170 ) ) );
		light += JAH_CARD_INDIRECT( pick.texel ) * ( albedo.xyz * 3.141592654 * ( vec3( 1.0 ) - es ) + ( narrow ? vec3( 0.0 ) : es ) );
	}
	return light;
}

#endif   // JAH_PHOTON_HIT_GLSL
