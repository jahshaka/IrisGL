// JAH_ESTIMATE( hit.radiance, photon_card ) the card alone, the lights' lobe toward the ray
// jah_photon_hit.glsl - ONE HIT SHADING (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 2): what a ray of the new
// module returns at a hit. A GATHER RAY at a carded hit returns the CARD's RADIANCE ALONE: what the card emits, reflects of
// its direct light, each light's lobe evaluated toward the ray, and of its stored bounce. Nothing is added beside the card.
//
// THE LOBE's FLOOR: a ray stands for a cone of half angle `cone`, and a lobe narrower than the cone is found by a rare ray
// that then carries it all (a lamp's glint in a polished pane, thousands of times the mean pixel). Its GGX alpha is at least
// the width the lamp's own size would give it at that angle, kJahSphereLobeK x cone; more rays make a smaller cone and a
// lower floor, so the picture still converges to the true lobe. The view of the card's diffuse light keeps the true one.
//
// AN AREA LIGHT's LOBE is one point drawn uniformly on its rectangle, SEEN BY A SHADOW RAY from the hit (photonAreaLobe): unbiased.
// (The card's stored byte is an average over the light, weighted for diffuse light: a lobe looks at one side of it.) The two
// strongest lights there are traced each, the others by one drawn among them over its probability: at most kAreaRaysAHit rays
// a hit (FarLattice.h, this text's JAH_AREA_RAYS_A_HIT) whatever the lights. A LOBE NARROWER THAN THE FLOOR IS NOT ASKED FROM THE
// LIGHT's SIDE: there a point's answer is rarely very large. The ray it is continued by (below), a draw of the true lobe, meets the
// rectangle or not (photonAreaAlong): its answer is never above the lobe's albedo x the light's radiance, and no floor widens it.
// A NAMED LIMIT: the second hit of a continued ray, and a card before its first visit, are not continued: there a lobe narrower
// than the floor is read from the light's side at the floor.
//
// A LOBE NARROWER THAN THAT FLOOR SENDS ON ITS IMAGE (PhotonNext): the stored bounce is the light arriving from every side, and a
// polished surface returns what stands in one direction. The hit asks for the ray to be CONTINUED ONCE: one draw of the true lobe
// (the centre ray on a mirror), whose light comes back by the lobe's directional albedo; the bounce then keeps the diffuse share
// alone. The second hit reads its bounce by the directional albedo whatever its lobe, as every rougher one does: no recursion.
//
// A HIT NO CARD ANSWERS (photonUncardedRadiance: a mover, a skinned mesh, a far copy, a sheet's back, a card not yet lit) is
// shaded from its material: what it emits, the light every surface sends it (THE FAR CACHE's, jah_photon_far.glsl) and ONE LAMP's DIRECT LIGHT. Every light's unshadowed light toward the ray is worked
// out with no ray, one light is drawn with the probability its luminance is of their sum, one shadow ray asks for it, and its
// light is divided by that probability: unbiased, and never above the unshadowed sum. Its noise is the reader's mean's to carry.
//
// A REFLECTION RAY's HIT (photonReflectedRadiance) has no long mean behind it, and is looked at: it is shaded from its material and its REAL
// normal, never a card's texels, which are blocks in a sharp mirror. THE FOUR STRONGEST LAMPS THERE ARE EXACT, a shadow ray each; the
// others are one drawn among them over its probability. A LAMP's LOBE THERE CARRIES THE PATH's. A lamp is
// a direction no draw finds: a polished hit answers it only within its own lobe of the exact way back, and where the pixel's lobe is the
// wider one a rare draw carries the whole glint, as many times the mean as the one lobe holds the other. So the glint is never narrower
// than the lobe that looks for it. THE WIDTH: a draw of the pixel's lobe (alpha) leaves the lobe's axis by 2 alpha. At the hit, t away, that turns
// the way back by 2 alpha and, on a surface of curvature k met at the cosine c, its normal by 2 alpha k t / c: its half vector's slope about
// that normal by alpha ( 1 + 2 k t / c ). Slopes one after another add as variances: the hit's alpha^2 + alpha^2 ( 1 + 2 k t / c )^2.
// ITS BIAS: the glint is spread over its neighbours once more by the pixel's lobe; its energy is kept (PhotonLit::keep). A mirror's pixel
// passes 0: exact. The card gives its stored bounce alone; where it has none the far
// cache answers. Its own lobe is w traced (jah_reflect_share.glsl), by the ray continued once, and 1 - w the directional albedo x the bounce;
// an area light's lobe is split the same way, the continued ray meeting its rectangle for w and the drawn point asking for 1 - w.
//
// ITS OWN VALIDITY: a card answers when it was captured and its direct light relit under the module (kPhotonCardDirect),
// never by the old bit, which asks for a marched bounce the new cards do not hold.
//
// Included after jah_rq_card.glsl, whose pick and lights' lobe it reads through the caller's bindings, jah_rq_alpha.glsl and
// jah_photon_material.glsl.
#ifndef JAH_PHOTON_HIT_GLSL
#define JAH_PHOTON_HIT_GLSL
#include "jah_reflect_draw.glsl"
#include "jah_area_strata.glsl"

const uint kPhotonCardBounce = 8u;	///< ...kGpuCardBounce: the Indirect layer holds the card's bounce
const uint kPhotonCardDirect = 4u;	///< SurfaceCache's kGpuCardDirect: the radiance is the direct half alone

/// THE ARM cards.refuse (pv.reach.w): no hit is answered by a card.
const uint kArmNoCard = 4u;
/// THE ARM hit.areaFloored: a narrow lobe is asked from an area light's side too, at the floor, and the continued ray meets no light.
const uint kArmAreaFloored = 16u;

/// The half angle of the cap that holds the share `share` of the sphere: the cone one ray of 1 / share stands for.
float photonRayCone( float share ) { return acos( 1.0 - 2.0 * share ); }

/// THE BACK FACE LAW: a ray that meets the back of a one-sided surface is inside a solid and carries no light. `wound` the
/// hit triangle's wound normal, `twoSided` its instance's (jahHitFlags).
bool photonIsBack( vec3 wound, vec3 dir, bool twoSided ) { return !twoSided && dot( wound, dir ) > 0.0; }

/// What is left of a light `reach` metres along `dir` from `from`, every shadow caster in the way (the near copies').
float photonSeen( vec3 from, vec3 dir, float reach )
{
	float seen = 1.0;
	if( reach > 0.0 )
	{
		JahRq rq;
		JAH_RQ_INIT( rq, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_FIRST_HIT ), 0x01u, from, 0.0, dir, reach );
		JAH_RQ_PROCEED_TRANSMIT( rq, seen )
		seen = jahRqType( rq, true ) == JAH_RQ_HIT_TRIANGLE ? 0.0 : seen;
	}
	return seen;
}

/// The lights the hit table holds, by its own section and its buffer's capacity (as jahHitLightCount's).
uint photonLightCount( JahHitTableRef T )
{
	const float held = JAH_HIT_PARAMS.worldMax.w;
	const uint most = T.u[3] > T.u[2] ? ( T.u[3] - T.u[2] ) / kJahHitLightWords : 0u;
	return min( T.u[0], min( most, finite1( held ) ? uint( clamp( held, 0.0, 16777216.0 ) ) : 0u ) );
}

/// THE ONE POINT DRAWN on area light `i` (its record at `o`), and the light it sends to P: the irradiance on a surface of normal N,
/// L toward it. False: none reaches the front of N.
bool photonAreaPoint( JahHitTableRef T, uint o, uint i, vec3 P, vec3 N, vec2 u, out vec3 q, out vec3 L, out vec3 E )
{
	const vec3 centre = uintBitsToFloat( uvec3( T.u[o], T.u[o + 1u], T.u[o + 2u] ) );
	const vec4 v1 = uintBitsToFloat( uvec4( T.u[o + 4u], T.u[o + 5u], T.u[o + 6u], T.u[o + 7u] ) );
	const vec3 faces = uintBitsToFloat( uvec3( T.u[o + 8u], T.u[o + 9u], T.u[o + 10u] ) );
	const bool twoSided = uintBitsToFloat( T.u[o + 15u] ) > 0.5;
	const vec3 c0 = uintBitsToFloat( uvec3( T.u[o + 16u], T.u[o + 17u], T.u[o + 18u] ) );
	const vec3 eu = uintBitsToFloat( uvec3( T.u[o + 20u], T.u[o + 21u], T.u[o + 22u] ) ) - c0;
	const vec3 ev = uintBitsToFloat( uvec3( T.u[o + 28u], T.u[o + 29u], T.u[o + 30u] ) ) - c0;
	const vec2 at = fract( u + float( i ) * vec2( 0.7548776662, 0.5698402910 ) );
	q = c0 + eu * at.x + ev * at.y;
	const vec3 d = q - P;
	const float d2 = dot( d, d );
	L = N;
	E = vec3( 0.0 );
	if( !( d2 > 1e-12 ) )
		return false;
	L = d / sqrt( d2 );
	const float mu = dot( N, L );
	const float leaves = twoSided ? abs( dot( L, faces ) ) : -dot( L, faces );
	if( !( mu > 0.0 ) || !( leaves > 0.0 ) )
		return false;
	const float window = v1.w > 0.0 ? jahLightWindow( length( centre - P ), v1.w ) : 1.0;
	E = v1.xyz * ( 0.318309886 * window * mu * leaves * length( cross( eu, ev ) ) / d2 );
	return true;
}

/// The light of the area lights' rectangles a ray along `dir` crosses past `near` and before `far` (and no shadow short of a light by the
/// strata's own end: its emitter is not its shadow), each behind the panes before it. A light's shape is no geometry, so the ray goes on
/// past it. `emitter`: what stands at `far` is such a light's own emitter, whose light is counted here.
vec3 photonAreaAlong( vec3 from, vec3 dir, float near, float far, JahPanes panes, out bool emitter )
{
	emitter = false;
	const uvec2 a = JAH_HIT_TABLE;
	vec3 sum = vec3( 0.0 );
	if( ( a.x | a.y ) == 0u )
		return sum;
	JahHitTableRef T = JahHitTableRef( a );
	const uint base = T.u[2], count = photonLightCount( T );
	for( uint i = 0u; i < count; ++i )
	{
		const uint o = base + i * kJahHitLightWords;
		if( int( uintBitsToFloat( T.u[o + 3u] ) + 0.5 ) != 5 )
			continue;
		const vec3 centre = uintBitsToFloat( uvec3( T.u[o], T.u[o + 1u], T.u[o + 2u] ) );
		const vec4 v1 = uintBitsToFloat( uvec4( T.u[o + 4u], T.u[o + 5u], T.u[o + 6u], T.u[o + 7u] ) );
		const vec3 faces = uintBitsToFloat( uvec3( T.u[o + 8u], T.u[o + 9u], T.u[o + 10u] ) );
		const vec3 c0 = uintBitsToFloat( uvec3( T.u[o + 16u], T.u[o + 17u], T.u[o + 18u] ) );
		const vec3 eu = uintBitsToFloat( uvec3( T.u[o + 20u], T.u[o + 21u], T.u[o + 22u] ) ) - c0;
		const vec3 ev = uintBitsToFloat( uvec3( T.u[o + 28u], T.u[o + 29u], T.u[o + 30u] ) ) - c0;
		if( !( uintBitsToFloat( T.u[o + 15u] ) > 0.5 ) && !( dot( dir, faces ) < 0.0 ) )
			continue;
		const vec3 n = cross( eu, ev );
		const float nn = dot( n, n ), falls = dot( n, dir );
		if( !( nn > 0.0 ) || falls == 0.0 )
			continue;
		const float t = dot( n, c0 - from ) / falls;
		const vec3 q = from + dir * t - c0;
		const float s = dot( cross( q, ev ), n ) / nn, r = dot( cross( eu, q ), n ) / nn;
		if( !( t > near ) || t - kAreaLampEnd > far || !( s >= 0.0 && s <= 1.0 && r >= 0.0 && r <= 1.0 ) )
			continue;
		const float window = v1.w > 0.0 ? jahLightWindow( length( centre - from ), v1.w ) : 1.0;
		sum += v1.xyz * ( 0.318309886 * window * jahPanesTransmit( panes, t ) );
		emitter = emitter || abs( far - t ) <= kAreaLampEnd;
	}
	return sum;
}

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
	const uint count = photonLightCount( T );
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
		vec4 q = vec4( 0.0 );
		vec3 at, L, E;
		if( !photonAreaPoint( T, o, i, P, N, u, at, L, E ) )
			continue;
		q.xyz = at;
		vec3 l = E * jahSpecularLobe( N, L, V, r, F0, w );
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
	for( int k = 0; k < JAH_AREA_RAYS_A_HIT; ++k )
	{
		const vec4 q = k == 0 ? first : k == 1 ? second : drawn;
		if( !( q.w > 0.0 ) )
			continue;
		// (every shadow caster, short of the light by the strata's own end: its emitter is not its shadow)
		const vec3 to = q.xyz - from;
		const float far = length( to ), reach = far - kAreaLampEnd;
		sum += ( k == 0 ? firstL : k == 1 ? secondL : drawnL ) * photonSeen( from, to / max( far, 1e-6 ), reach );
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
/// to continue it by. `plain`: without the lights' lobe, so with no ray (a pane the ray crosses).
vec3 photonCardRadiance( uint slot, vec3 hitPos, vec3 from, vec3 facing, vec3 toViewer, float cone, vec2 u, bool last, const bool plain, out PhotonNext next,
						 out bool ok )
{
	next = PhotonNext( vec3( 0.0 ), vec3( 0.0 ) );
	const JahCardPick pick = jahCardPick( slot, hitPos, facing );
#ifdef JAH_CARD_DEMAND
	jahCardDemand( slot, pick, facing );
#endif
	ok = pick.ok && ( jahCards[pick.card].atlas.w & kPhotonCardDirect ) != 0u && ( uint( pv.reach.w ) & kArmNoCard ) == 0u;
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
	const bool bounced = ( jahCards[pick.card].atlas.w & kPhotonCardBounce ) != 0u;
	const bool narrow = bounced && !last && spec.w > 0.0 && alpha < kJahSphereLobeK * cone && dot( N, V ) > 0.0;
	vec3 lobe = vec3( 0.0 );
	if( !plain && spec.w > 0.0 )
	{
		const float floored = max( r, sqrt( kJahSphereLobeK * cone ) );
		const vec3 F0 = spec.www * 0.04 + spec.xyz * 0.96;
		const uvec4 lampBits = JAH_CARD_LAMP_BITS( pick.texel );
		lobe = jahCardLightsLobe( hitPos, N, V, floored, F0, spec.w, JAH_CARD_SUN_VIS( pick.texel ), lampBits, pick.card );
		if( !narrow || ( uint( pv.reach.w ) & kArmAreaFloored ) != 0u )
			lobe += photonAreaLobe( hitPos, from, N, V, floored, F0, spec.w, u );
	}
	const vec4 lobes = jahCardLobe( clamp( dot( N, V ), 0.0, 1.0 ), r );
	vec3 cut;
	vec3 light = lobe + jahCardReadView( JAH_CARD_RADIANCE( pick.texel ), vec3( 0.0 ), JAH_CARD_FLAT( pick.texel ), albedo.xyz,
										 spec, alpha, lobes, false, kJahCardNearMirrorAlpha, cut );
	// THE BOUNCE: the layer holds the light arriving, the mean radiance over the hemisphere; the surface sends it on by its
	// albedo and its lobe's directional albedo, each by this view's share (jah_card_view.glsl's coupled lobe)
	if( bounced )
	{
		const vec3 es = jahCardEs( lobes.xy, spec.www * 0.04 + spec.xyz * 0.96, spec.w );
		if( narrow )
			next = photonLobeDraw( N, facing, V, alpha, es, lobes.x + lobes.y, fract( u.yx + vec2( 0.5545497, 0.3085170 ) ) );
		light += JAH_CARD_INDIRECT( pick.texel ) * ( albedo.xyz * 3.141592654 * ( vec3( 1.0 ) - es ) + ( narrow ? vec3( 0.0 ) : es ) );
	}
	return light;
}

/// THE PANES A RAY CROSSED before its end (`p` reduced to them, in crossing order: jah_rq_alpha.glsl jahPanesBetween): their own
/// light, each one's share of its card's behind the panes before it, and in `through` the product of what they pass (T, 1 less the
/// coverage). By weight, not by a draw: no noise and no ray. LIMITS: a pane with no card passes its T and adds nothing of its own; past
/// the eight nearest a pane gives its T alone.
vec3 photonPanes( JahPanes p, vec3 origin, vec3 dir, float cone, out float through )
{
	vec3 own = vec3( 0.0 );
	through = 1.0;
	[[dont_unroll]] for( int i = 0; i < p.n; ++i )
	{
		const JahPane s = jahPaneGet( p, i );
		const uint slot = s.slotFar & 0xFFFFFFu;
		vec3 wound;
		if( jahPaneOwn( s.word ) > 0.0 && ( s.slotFar >> 31u ) == 0u &&
			jahHitWoundNormal( slot, ( s.slotFar >> 24u ) & 127u, s.prim, jahPaneToWorld( slot ), wound ) )
		{
			const vec3 P = origin + dir * s.t, facing = dot( wound, dir ) > 0.0 ? -wound : wound;
			PhotonNext none;
			bool ok;
			const vec3 light = photonCardRadiance( slot, P, P, facing, -dir, cone, vec2( 0.5 ), true, true, none, ok );
			if( ok && finite3( light ) )
				own += light * ( through * jahPaneOwn( s.word ) );
		}
		through *= jahPaneT( s.word );
	}
	through *= p.overApplied;
	return own;
}

/// A HIT SHADED FROM ITS MATERIAL, as its lamps read it: where it is (`from` lifted off it), its two normals, V toward the ray, its roughness
/// and the floor its lobe is read at, its parts as HlmsPbs takes them, what it does not send into its lobe toward V and over the hemisphere,
/// the share of an area light's lobe asked from the light's side, and what a lobe read wider than it is gives back of its energy.
struct PhotonLit { vec3 P, from, facing, N, V; float r, floored; vec3 kD, f, F0, w, es, sentV, sentBar; float area; vec3 keep; };
PhotonLit photonLit( PhotonSurface s, vec3 P, vec3 from, vec3 facing, vec3 V, float floorOf )
{
	PhotonLit l;
	l.P = P;
	l.from = from;
	l.facing = facing;
	l.N = s.N;
	l.V = V;
	l.r = max( s.m.roughness, 0.0316228 );   // (alpha 0.001, the raster's floor)
	l.floored = max( l.r, floorOf );
	l.kD = s.m.albedo * ( 1.0 - s.m.metalness );
	l.f = mix( s.m.f0, s.m.albedo, s.m.metalness );
	l.F0 = l.f * s.m.specular;
	l.w = s.m.specular;
	float vA, vB, hA, hB;
	jahSpecularAlbedo( clamp( dot( l.N, V ), 0.0, 1.0 ), l.r, vA, vB );
	jahSpecularAlbedoHemi( l.r, hA, hB );
	l.es = l.F0 * vA + l.w * vB;
	l.sentV = vec3( 1.0 ) - l.es;
	l.sentBar = vec3( 1.0 ) - ( l.F0 * hA + l.w * hB );
	l.area = 1.0;
	l.keep = vec3( 1.0 );
	return l;
}

/// LAMP `i` (its record at `o`) AT SUCH A HIT, unshadowed: the light it sends toward the ray, and the shadow ray that asks for it (its
/// direction, its length). False: none.
bool photonLamp( JahHitTableRef T, uint o, uint i, PhotonLit s, vec2 u, out vec3 c, out vec4 to )
{
	c = vec3( 0.0 );
	to = vec4( 0.0 );
	const vec4 v0 = uintBitsToFloat( uvec4( T.u[o], T.u[o + 1u], T.u[o + 2u], T.u[o + 3u] ) );
	const vec4 v1 = uintBitsToFloat( uvec4( T.u[o + 4u], T.u[o + 5u], T.u[o + 6u], T.u[o + 7u] ) );
	const vec4 v2 = uintBitsToFloat( uvec4( T.u[o + 8u], T.u[o + 9u], T.u[o + 10u], T.u[o + 11u] ) );
	const vec4 v3 = uintBitsToFloat( uvec4( T.u[o + 12u], T.u[o + 13u], T.u[o + 14u], T.u[o + 15u] ) );
	const int type = int( v0.w + 0.5 );
	vec3 L, E;   // the way to the light, its irradiance on the surface
	if( type == 5 )
	{
		vec3 q;
		if( !photonAreaPoint( T, o, i, s.P, s.N, u, q, L, E ) )
			return false;
		// (short of the light by the strata's own end: its emitter is not its shadow)
		const vec3 d = q - s.from;
		const float far = length( d );
		to = vec4( d / max( far, 1e-6 ), far - kAreaLampEnd );
	}
	else
	{
		float atten = 1.0, dist = 0.0;
		if( type == 0 )
		{
			L = normalize( v0.xyz );
			atten = JAH_CARD_CLOUD( s.P );
			to = vec4( L, max( pv.reach.x, pv.reach.z ) );
		}
		else
		{
			const vec3 d = v0.xyz - s.P, e = v0.xyz - s.from;
			dist = length( d );
			L = d / max( dist, 1e-6 );
			atten = jahLightAttenuation( dist, v1.w, v2.w );
			if( type == 2 )
				atten *= jahSpotAttenuation( dot( -L, v2.xyz ), v3.xyz );
			to = vec4( e / max( length( e ), 1e-6 ), length( e ) );
		}
		E = v1.xyz * ( atten * max( dot( s.N, L ), 0.0 ) );
	}
	const float mu = clamp( dot( s.N, L ), 0.0, 1.0 );
	if( !( mu > 0.0 ) || !( max( E.x, max( E.y, E.z ) ) > 0.0 ) || dot( L, s.facing ) <= 0.0 )
		return false;
	float lA, lB;
	jahSpecularAlbedo( mu, s.r, lA, lB );
	vec3 back = s.kD * 0.318309886 * jahCoupledDiffuse( vec3( 1.0 ) - ( s.F0 * lA + s.w * lB ), s.sentV, s.sentBar );
	if( max( s.w.x, max( s.w.y, s.w.z ) ) > 0.0 && dot( s.N, s.V ) > 0.0 )
	{
		// (a point or spot light's glint widened by its sphere's angular size, as the raster's)
		float rS = s.floored;
		vec3 flux = vec3( 1.0 );
		if( type == 1 || type == 2 )
		{
			float aW;
			flux = jahSphereLightWiden( max( s.floored * s.floored, 0.001 ), v2.w, length( v0.xyz - s.P ), mu, s.F0, 1.0, aW );
			rS = sqrt( aW );
		}
		back += flux * ( ( type == 5 ? s.area : 1.0 ) * s.keep * s.w * jahSpecularLobe( s.N, L, s.V, rS, s.f, 1.0 ) );
	}
	c = E * back;
	return true;
}

/// THE LIGHT AT A HIT NO CARD ANSWERS, toward the ray (`dir` its direction, `t` its length, `from` the hit lifted off its surface):
/// its emission, the far cache's light and one drawn lamp's direct light. False: NO SAMPLE.
bool photonUncardedRadiance( uint slot, uint geometry, uint primitive, vec2 bary, mat4x3 o2w, vec3 dir, float t, vec3 P, vec3 from,
							 vec3 facing, float cone, vec2 u, out vec3 light )
{
	light = vec3( 0.0 );
	PhotonSurface hit;
	if( !photonSurface( slot, geometry, primitive, bary, o2w, dir, t, cone, facing, hit ) )
		return false;
	light = hit.m.emissive;
	const uvec2 a = JAH_HIT_TABLE;
	// (MaterialTable.h kUnlitWordBit: an Unlit material is its colour, emitted, and nothing else)
	if( ( JAH_HIT_INSTANCE( slot, 9u ).x >> 31u ) != 0u )
		return true;
	bool answered;
	const vec3 around = photonFarRead( P, from, facing, hit.N, answered ).xyz;
	if( ( a.x | a.y ) == 0u )
	{
		light += around * hit.m.albedo * ( 1.0 - hit.m.metalness );
		return true;
	}
	const PhotonLit s = photonLit( hit, P, from, facing, -dir, sqrt( kJahSphereLobeK * cone ) );
	// (as a card sends on its stored bounce: the light about the hit by the diffuse share and the lobe's directional albedo)
	light += around * ( s.kD * s.sentV + s.es );
	JahHitTableRef T = JahHitTableRef( a );
	const uint base = T.u[2], count = photonLightCount( T );
	// the one kept: its light, its luminance (0: none), the way to it and how far
	vec3 kept = vec3( 0.0 );
	float keptY = 0.0, sum = 0.0;
	vec4 way = vec4( 0.0 );
	uint seed = photonHash( floatBitsToUint( u.x ) ^ photonHash( floatBitsToUint( u.y ) ^ 0x3c6ef372u ) );
	for( uint i = 0u; i < count; ++i )
	{
		const uint o = base + i * kJahHitLightWords;
		vec3 c;
		vec4 to;
		if( !photonLamp( T, o, i, s, u, c, to ) )
			continue;
		const float y = dot( c, vec3( 0.2126, 0.7152, 0.0722 ) );
		if( !( y > 0.0 ) )
			continue;
		sum += y;
		seed = photonHash( seed + 0x9e3779b9u );
		if( float( seed ) * 2.3283064e-10 * sum < y || !( keptY > 0.0 ) )
		{
			kept = c;
			keptY = y;
			way = to;
		}
	}
	if( keptY > 0.0 )
		light += kept * ( sum / keptY * photonSeen( from, way.xyz, way.w ) );
	return true;
}

#ifdef JAH_PHOTON_REFLECT
#include "photon/include/jah_reflect_share.glsl"
#include "photon/include/jah_reflect_lobe.glsl"
#include "photon/include/jah_reflect_memory.glsl"

/// The share of a first hit's emission this ray answers for (the light sampling's has the rest), and whether that is all it is asked.
float photonEmitShare = 1.0;
bool photonEmitAlone = false;
/// The part of its reflectance that sends light alike toward every side and that no lobe has traced: what the eye's last picture is good for
/// (jah_reflect_screen.glsl).
float photonScreenStays = 0.0;
/// What of the last reflection's hit was worked out and not drawn (jah_reflect_memory.glsl).
float photonHitExact = 1.0;
/// The lamps of a reflection's hit that are shaded whole, beside the one drawn among the others.
struct PhotonKept { vec3 c; float y; vec4 way; };
/// The stronger of the two stays in `held`, the other goes on.
void photonKeep( inout PhotonKept held, inout PhotonKept next )
{
	if( !( next.y > held.y ) )
		return;
	const PhotonKept was = held;
	held = next;
	next = was;
}
vec3 photonKeptSeen( PhotonKept k, vec3 from )
{
	return k.y > 0.0 ? k.c * photonSeen( from, k.way.xyz, k.way.w ) : vec3( 0.0 );
}

/// The surface's curvature over the hit's triangle (1 / m): the most its vertex normals turn along an edge, over the edge. 0: it has none.
float photonCurvature( uint slot, uint geometry, uint primitive, mat4x3 o2w )
{
	GeometryRow g;
	if( !jahHitGeomRow( slot, geometry, g ) || ( g.layout1.x & GeomNormalMask ) == GeomNormalNone )
		return 0.0;
	const uint i0 = geomIndex( g, primitive * 3u ), i1 = geomIndex( g, primitive * 3u + 1u ), i2 = geomIndex( g, primitive * 3u + 2u );
	const mat3 m = mat3( o2w ), turn = mat3( cross( m[1], m[2] ), cross( m[2], m[0] ), cross( m[0], m[1] ) );
	const vec3 p0 = m * geomPosition( g, i0 ), p1 = m * geomPosition( g, i1 ), p2 = m * geomPosition( g, i2 ), n0 = normalize( turn * geomNormal( g, i0 ) ),
			   n1 = normalize( turn * geomNormal( g, i1 ) ), n2 = normalize( turn * geomNormal( g, i2 ) );
	const float k = max( distance( n0, n1 ) / max( distance( p0, p1 ), 1e-6 ),
						 max( distance( n1, n2 ) / max( distance( p1, p2 ), 1e-6 ), distance( n2, n0 ) / max( distance( p2, p0 ), 1e-6 ) ) );
	return k < 3.0e38 ? k : 0.0;
}

/// THE LIGHT A REFLECTION RAY's HIT SENDS BACK ALONG IT (the head of this file); `next` the ray its own lobe is continued by, `bounced`
/// whether a card gave the light about it, `alpha` its lobe's width. `far`: a far copy, which no card describes. `passed`: the squared width
/// of the lobe the ray is a draw of. False: NO SAMPLE.
bool photonReflectedRadiance( uint slot, uint geometry, uint primitive, vec2 bary, mat4x3 o2w, vec3 dir, float t, vec3 P, vec3 from, vec3 facing,
							  bool far, float passed, vec2 u, out PhotonNext next, out bool bounced, out float alpha, out vec3 light )
{
	next = PhotonNext( vec3( 0.0 ), vec3( 0.0 ) );
	light = vec3( 0.0 );
	bounced = false;
	alpha = 1.0;
	photonScreenStays = 0.0;
	const uvec2 a = JAH_HIT_TABLE;
	PhotonSurface hit;
	// (its maps at the eye's own footprint: the lobe is spread by its draws, and a wider read would spread it twice)
	if( ( a.x | a.y ) == 0u || !photonSurface( slot, geometry, primitive, bary, o2w, dir, t, 0.0, facing, hit ) )
		return false;
	light = hit.m.emissive * photonEmitShare;
	if( photonEmitAlone || ( JAH_HIT_INSTANCE( slot, 9u ).x >> 31u ) != 0u )
	{
		bounced = true;
		photonScreenStays = photonEmitAlone || photonEmitShare < 1.0 ? 0.0 : 1.0;
		return true;
	}
	PhotonLit s = photonLit( hit, P, from, facing, -dir, 0.0 );
	alpha = s.r * s.r;
	if( passed > 0.0 )
	{
		const float turned = 1.0 + 2.0 * photonCurvature( slot, geometry, primitive, o2w ) * t / max( abs( dot( dir, s.N ) ), 1e-3 );
		float A, B;
		s.floored = min( sqrt( sqrt( alpha * alpha + passed * turned * turned ) ), 1.0 );
		jahSpecularAlbedo( clamp( dot( s.N, s.V ), 0.0, 1.0 ), s.floored, A, B );
		s.keep = s.es / max( s.F0 * A + s.w * B, vec3( 1e-4 ) );
	}
	vec3 around;
	if( !far )
	{
		const JahCardPick pick = jahCardPick( slot, P, facing );
#ifdef JAH_CARD_DEMAND
		jahCardDemand( slot, pick, facing );
#endif
		bounced = pick.ok && ( jahCards[pick.card].atlas.w & kPhotonCardBounce ) != 0u && ( uint( pv.reach.w ) & kArmNoCard ) == 0u;
		if( bounced )
			around = JAH_CARD_INDIRECT( pick.texel );
	}
	if( !bounced )
	{
		bool answered;
		around = photonFarRead( P, from, facing, s.N, answered ).xyz;
	}
	const float traced = dot( s.N, s.V ) > 0.0 ? jahReflectShare( s.r ) : 0.0;
	light += around * ( s.kD * s.sentV + s.es * ( 1.0 - traced ) );
	s.area = 1.0 - traced;
	const vec3 lum = vec3( 0.2126, 0.7152, 0.0722 );
	const float seen = dot( lum, s.es ), alike = dot( lum, s.kD * s.sentV );
	// (an emitter the light sampling shares is whole in a picture: it would count twice)
	photonScreenStays = photonEmitShare < 1.0 && dot( lum, hit.m.emissive ) > 0.0 ? 0.0 : ( 1.0 - traced ) * ( 1.0 - seen / max( seen + alike, 1e-4 ) );
	if( traced > 0.0 )
	{
		// (the gain in the lobe's two parts, over A and B of 1: F0 x the first + its weight x the second is the draw's reflected light)
		vec2 gain;
		next.dir = jahReflectLobeDraw( s.N, facing, s.V, alpha, vec2( 1.0 ), fract( u.yx + vec2( 0.5545497, 0.3085170 ) ), gain );
		next.weight = traced * ( alpha > kMirrorPackAlpha ? s.F0 * gain.x + s.w * gain.y : s.es );
	}
	JahHitTableRef T = JahHitTableRef( a );
	const uint base = T.u[2], count = photonLightCount( T );
	const PhotonKept none = PhotonKept( vec3( 0.0 ), 0.0, vec4( 0.0 ) );
	PhotonKept first = none, second = none, third = none, fourth = none, drawn = none;
	float rest = 0.0, lamps = 0.0, byDraw = 0.0;
	uint seed = photonHash( floatBitsToUint( u.x ) ^ photonHash( floatBitsToUint( u.y ) ^ 0x3c6ef372u ) );
	for( uint i = 0u; i < count; ++i )
	{
		PhotonKept q = none;
		if( !photonLamp( T, base + i * kJahHitLightWords, i, s, u, q.c, q.way ) )
			continue;
		q.y = dot( q.c, vec3( 0.2126, 0.7152, 0.0722 ) );
		lamps += q.y;
		byDraw += int( uintBitsToFloat( T.u[base + i * kJahHitLightWords + 3u] ) + 0.5 ) == 5 ? q.y : 0.0;	// (an area light's point is drawn)
		photonKeep( first, q );
		photonKeep( second, q );
		photonKeep( third, q );
		photonKeep( fourth, q );
		if( !( q.y > 0.0 ) )
			continue;
		rest += q.y;
		seed = photonHash( seed + 0x9e3779b9u );
		if( float( seed ) * 2.3283064e-10 * rest < q.y || !( drawn.y > 0.0 ) )
			drawn = q;
	}
	light += photonKeptSeen( first, from ) + photonKeptSeen( second, from ) + photonKeptSeen( third, from ) + photonKeptSeen( fourth, from );
	const float ray = alpha > kMirrorPackAlpha ? traced * dot( lum, s.es ) : 0.0;
	photonHitExact = jahReflectHitExact( ray, dot( lum, s.es + s.kD ) - ray, min( byDraw + rest, lamps ), lamps );
	if( drawn.y > 0.0 )
		light += photonKeptSeen( drawn, from ) * ( rest / drawn.y );
	return true;
}
#endif   // JAH_PHOTON_REFLECT

#endif   // JAH_PHOTON_HIT_GLSL
