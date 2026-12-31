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
// AN AREA LIGHT's LOBE is one point drawn uniformly on its rectangle (photonAreaLobe): unbiased, no ray. Its visibility is
// the card's stored byte, ONE for all a card's area lights and weighted for diffuse light: exact where the light is wholly
// seen or wholly hidden from the texel.
//
// A LOBE NARROWER THAN THAT FLOOR SENDS ON ITS IMAGE (PhotonNext): the stored bounce is the light arriving from every side, and a
// polished surface returns what stands in one direction. The hit asks for the ray to be CONTINUED ONCE: one draw of the true lobe
// (the centre ray on a mirror), whose light comes back by the lobe's directional albedo; the bounce then keeps the diffuse share
// alone. The second hit reads its bounce by the directional albedo whatever its lobe, as every rougher one does: no recursion.
//
// ITS OWN VALIDITY: a card answers when it was captured and its direct light relit under the module (kPhotonCardDirect),
// never by the old bit, which asks for a marched bounce the new cards do not hold.
//
// Included after jah_rq_card.glsl, whose pick and lights' lobe it reads through the caller's bindings.
#ifndef JAH_PHOTON_HIT_GLSL
#define JAH_PHOTON_HIT_GLSL
#include "jah_reflect_draw.glsl"

const uint kPhotonCardBounce = 8u;	///< ...kGpuCardBounce: the Indirect layer holds the card's bounce
const uint kPhotonCardDirect = 4u;	///< SurfaceCache's kGpuCardDirect: the radiance is the direct half alone

/// The half angle of the cap that holds the share `share` of the sphere: the cone one ray of 1 / share stands for.
float photonRayCone( float share ) { return acos( 1.0 - 2.0 * share ); }

/// THE BACK FACE LAW: a ray that meets the back of a one-sided surface is inside a solid and carries no light. `wound` the
/// hit triangle's wound normal, `twoSided` its instance's (jahHitFlags).
bool photonIsBack( vec3 wound, vec3 dir, bool twoSided ) { return !twoSided && dot( wound, dir ) > 0.0; }

/// The area lights' lobe toward V: Le x lobe x cos x cos' x area / d^2 at the light's one drawn point, Le = v1 / pi the
/// rectangle's radiance (v1 its irradiance scale, jah_rq_hit_direct.glsl), in its range window. `u` the hit's two
/// uniforms, turned by a fixed step for each light.
vec3 photonAreaLobe( vec3 P, vec3 N, vec3 V, float r, vec3 F0, float w, float vis, vec2 u )
{
	const uvec2 a = JAH_HIT_TABLE;
	if( ( a.x | a.y ) == 0u || !( vis > 0.0 ) )
		return vec3( 0.0 );
	JahHitTableRef T = JahHitTableRef( a );
	const uint base = T.u[2];
	// (the count by the table's own section and its buffer's capacity, as jahHitLightCount's)
	const float held = JAH_HIT_PARAMS.worldMax.w;
	const uint most = min( T.u[3] > base ? ( T.u[3] - base ) / kJahHitLightWords : 0u,
						   finite1( held ) ? uint( clamp( held, 0.0, 16777216.0 ) ) : 0u );
	const uint count = min( T.u[0], most );
	vec3 sum = vec3( 0.0 );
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
		const vec3 d = c0 + eu * at.x + ev * at.y - P;
		const float d2 = dot( d, d );
		if( !( d2 > 1e-12 ) )
			continue;
		const vec3 L = d / sqrt( d2 );
		const float mu = dot( N, L );
		const float leaves = twoSided ? abs( dot( L, faces ) ) : -dot( L, faces );
		if( !( mu > 0.0 ) || !( leaves > 0.0 ) )
			continue;
		const float window = v1.w > 0.0 ? jahLightWindow( length( centre - P ), v1.w ) : 1.0;
		sum += v1.xyz * ( 0.318309886 * window * mu * leaves * length( cross( eu, ev ) ) / d2 ) *
			   jahSpecularLobe( N, L, V, r, F0, w );
	}
	return sum * vis;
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

/// `last`: the ray was continued already. `next` the ray to continue it by.
vec3 photonCardRadiance( uint slot, vec3 hitPos, vec3 facing, vec3 toViewer, float cone, vec2 u, bool last, out PhotonNext next,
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
			   photonAreaLobe( hitPos, N, V, floored, F0, spec.w, jahSunVisRest( lampBits ), u );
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
