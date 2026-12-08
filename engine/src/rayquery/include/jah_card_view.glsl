// A CARD READ FROM A DIRECTION — THE VIEW TERM OF THE DIFFUSE LOBE, RESTORED AT
// THE READ (PHOTON-CARDS-5). One file, two consumers: the surface cache's relight
// job (JahCardLight_cs.glsl, the piece `JahCardView` this file is wrapped into)
// writes what the read needs, and every ray job's card read (jah_rq_card.glsl,
// through glslang) applies it.
//
// WHY. HlmsPbs's diffuse is the COUPLED lobe (the fork's JahBrdf jahCoupledDiffuse, MATERIAL-ENERGY-1: the
// owner's Form B), per channel relative to kD
//   g( mu_l, mu_v ) = ( 1 - Es( mu_l ) ) ( 1 - Es( mu_v ) ) / ( 1 - Es-bar ),
// Es the specular lobe's directional albedo (JahSpecularAlbedo's table: Es = F0 kS A + kS B in the store's
// encoding) and Es-bar its hemispherical mean. It is VIEW-DEPENDENT, and it is SEPARABLE: the light's factor and
// the view's multiply. A card texel is read from every direction, so it STORES the lobe at THE MEAN VIEW - the
// cosine-weighted mean of the view factor ( 1 - Es( mu_v ) ) / ( 1 - Es-bar ) is exactly 1 (the table's
// hemispherical rows are the moment of its own read) - the direct half as kD E mu_l ( 1 - Es( mu_l ) ) summed over
// the lights, the environment half as envColourD kD pi ( 1 - Es-bar ) (the lobe's integral over a uniform field at
// the mean view); and THE READ multiplies both halves by ONE FACTOR, ( 1 - Es( N.V ) ) / ( 1 - Es-bar ) at its own
// ray. Exact for every light and every mix of them: no light direction is stored (the Albedo and Normal layers'
// alpha keep the capture's 1).
//
// WHAT THE READ NEEDS, per texel: the Radiance layer (direct + indirect + flat) and the FLAT layer (the emissive plus
// the specular lobe's re-emission of the GATHERED light at the mean view, Es-bar times the field - ENGINE-POLISH-PHOTON-1
// stage 3; the lights' lobe is evaluated toward the ray beside it, PHOTON-3: jah_rq_card_lights.glsl): the lit part
// is their difference; the Indirect layer for the lobe's share - cut by a reader that traces the lobe (C2), else sent
// toward V by Es( N.V ) / Es-bar (GATHER-TRUTH-1 stage 3: a view-independent store assumes its field isotropic, and an
// isotropic field returns toward V the WHOLE lobe's directional albedo, A( mu ) = rho ( 1 - Es( mu ) ) + Es( mu ) -
// the specular part Es( N.V ) times the field, the quantity C2's traced lobe estimates; jah_hit_bounce.glsl states the
// same law for the voxel answer); the stored normal, the
// roughness and the specular texel (F0 kS, kS) for the table's read at N.V. THE NORMAL both sides take is the
// plane-snapped one (the relight's and the read's alike).
//
// No Hlms directive mark anywhere in this file (it is wrapped into a piece).
// Needs jahCoupledDiffuse (JahBrdf) defined first: the fork's text, inserted as a piece by the relight and
// unwrapped for glslang by the build (jah_fork_brdf.glsl).

#ifndef JAH_CARD_VIEW_GLSL
#define JAH_CARD_VIEW_GLSL

/// THE LOBE'S ALBEDO PER CHANNEL FROM A CARD's SPECULAR TEXEL: Es = F0 kS A + kS B at the table's `ab` = ( A, B ) - the
/// directional read at a cosine, or ( A-bar, B-bar ) the hemispherical - `specF0` = F0 kS (the store's 0.04 w + 0.96
/// rgb), `specW` = kS. 0 where the texel has no specular lobe (kS 0: Lambert exactly).
vec3 jahCardEs( vec2 ab, vec3 specF0, float specW )
{
	return specF0 * ab.x + specW * ab.y;
}

/// THE RADIANCE A CARD TEXEL SENDS TOWARDS ITS READER: the lit part of the stored radiance (`radiance` less the flat
/// term `flatTerm`: the direct and indirect halves, stored at the mean view) times the coupled lobe's ONE view factor
/// ( 1 - Es( N.V ) ) / ( 1 - Es-bar ) per channel (JahBrdf's jahCoupledDiffuse with the light's factor 1: the same
/// floor), plus the flat term as stored.
vec3 jahCardViewRadiance( vec3 radiance, vec3 flatTerm, vec3 oneMinusEsV, vec3 oneMinusEsBar )
{
	const vec3 lit = max( radiance - flatTerm, vec3( 0.0 ) );
	return lit * jahCoupledDiffuse( vec3( 1.0 ), oneMinusEsV, oneMinusEsBar ) + flatTerm;
}

/// THE LOBE SHARE OF A CACHED INDIRECT TEXEL (BISTRO-REST-1): the specular lobe's re-emission of the gathered light,
/// recovered from the Indirect layer's texel `cached` - where the channel has a diffuse albedo the layer holds the diffuse
/// half and the share is it times the lobes' ratio specLobe / diffuseLobe ( F0 A-bar + w B-bar ) / ( kD pi ( 1 - Es-bar ) ),
/// where it has none the layer IS the share. ONE TEXT for the relight (its flat term) and the read (its cut).
vec3 jahCardLobeShare( vec3 cached, vec3 diffuseLobe, vec3 specLobe, bvec3 hasDiffuse )
{
	return mix( cached, cached * specLobe / max( diffuseLobe, vec3( 1e-12 ) ), hasDiffuse );
}

/// THE RELIGHT'S STORED TERMS (JahCardLight_cs.glsl; gi.card_law drives the same text): from the texel's direct half
/// `direct` (the lights' E x diffuse, before kD) and its indirect - MARCHED (mode bit 1: `irradiance`, the gather's
/// envColourD), CACHED (neither bit: `cachedIn`, the Indirect layer's texel) or none yet (mode bit 2) - the Indirect
/// layer's value `cached`, the FLAT term (the emissive and the lobe's re-emission) and the RADIANCE of the texel's OPEN
/// PART, L PER OPEN AREA (GATHER-TRUTH-1 stage 9f item 2, law 1): a ray lands only on the open part, so every reader of a
/// texel at its point wants L there - the old area mean, f x L (PHOTON-7 11-2 (5)), read a hit beside every contact edge
/// f x too dark (spikes/gather-truth-1/corner/READ.md). The open fraction f stays in the open word (jah_card_open.glsl):
/// a reader that sums flux over texels multiplies by f itself (the engine has none: the stage's readers' list).
/// `nearMirror`: the lobe stores nothing.
/// ONE DEFINITION FOR BOTH PATHS (BISTRO-REST-1): the march's indirect is the value the Indirect layer WILL HOLD
/// (jahHalfStored), and the diffuse half and the lobe share are taken from it as a cached relight and the read take
/// them - so the flat term's lobe part is exactly jahCardLobeShare( the layer ), the cut the read takes
/// (jahCardReadView). (The march once took the share from the unrounded irradiance and the read cut a share with
/// another factor than the flat term carried: F - cut went negative at a part-open specular texel in shade, and a card
/// gathering it stored negative radiance - spikes/bistro-rest-1/stage1/cards-census.)
void jahCardStoreTerms( uint mode, vec3 irradiance, vec3 cachedIn, vec3 direct, vec3 kD, vec3 diffuseLobe,
						vec3 specLobe, bool nearMirror, vec3 emissive, out vec3 cached, out vec3 flatTerm, out vec3 radiance )
{
	const bvec3 hasDiffuse = greaterThan( kD, vec3( 0.0, 0.0, 0.0 ) );
	cached = vec3( 0.0, 0.0, 0.0 );
	if( ( mode & 1u ) != 0u )   // THE CACHE: the diffuse half where the channel has one, the lobe's share where not
		cached = jahHalfStored( irradiance * mix( specLobe, diffuseLobe, hasDiffuse ) );
	else if( ( mode & 2u ) == 0u )
		cached = cachedIn;
	const vec3 indirect = mix( vec3( 0.0, 0.0, 0.0 ), cached, hasDiffuse );
	// the lobe's share, recovered from the layer (kD > 0) or the layer itself; a near-mirror's is 0 by the rule above
	const vec3 specIndirect = nearMirror ? vec3( 0.0, 0.0, 0.0 ) : jahCardLobeShare( cached, diffuseLobe, specLobe, hasDiffuse );
	// (the open part's light: L per open area, never times f - law 1, the head)
	flatTerm = emissive + specIndirect;
	radiance = direct * kD + indirect + flatTerm;
}

/// THE READ OF A CARD TEXEL TOWARD V (jah_rq_card.glsl jahCardRadiance; gi.card_law drives the same text): the stored
/// RADIANCE `R`, INDIRECT `stored` and FLAT `F` layers (the open part's L: jahCardStoreTerms), the albedo, the specular
/// texel `spec` (F0's encoding, w), the GGX alpha and THE TABLE's
/// `lobe` = ( A( N.V ), B( N.V ), A-bar, B-bar ) at the texel's roughness (the caller reads it: every read takes it).
/// The lit part takes the coupled lobe's view factor (jahCardViewRadiance). THE LOBE's INDIRECT SHARE L_s =
/// jahCardLobeShare( the layer ), THE FLAT TERM'S OWN LOBE PART (the same layer, the same function), is
/// taken out of the radiance and the flat term alike - so the direct half is untouched and F - L_s = E plus F's one
/// rounding - and then: `traced` (the reader traces the hit's lobe itself: jahHitTracedLobe, C2) it is left out (`cutLobe`,
/// handed back); else it is sent toward V by Es( N.V ) / Es-bar - the whole lobe's return of the isotropic field the store
/// assumes (the head: A( mu ) = rho ( 1 - Es( mu ) ) + Es( mu ); GATHER-TRUTH-1 stage 3; gi.card_law (iv) holds it); a
/// near-mirror's store holds none (0 either way). THE CLAMP BELOW TAKES ONLY THAT ROUNDING: F's store is to nearest, so
/// F - L_s >= -1/2 a half-float step of F (a whole 2^-24 among the denormals, where the store truncates) - gi.card_law (i)
/// measures the residual before it. The lights' lobe toward V is the caller's (not a cache).
vec3 jahCardReadView( vec3 R, vec3 stored, vec3 F, vec3 albedo, vec4 spec, float alpha, vec4 lobe, bool traced,
					  float nearMirrorAlpha, out vec3 cutLobe )
{
	const bvec3 hasDiffuse = greaterThan( albedo, vec3( 0.0 ) );
	const vec3 specF0 = spec.www * 0.04 + spec.xyz * 0.96;
	const vec3 esBar = jahCardEs( lobe.zw, specF0, spec.w );
	const vec3 esV = jahCardEs( lobe.xy, specF0, spec.w );
	vec3 lobeShare = vec3( 0.0 );
	if( alpha > nearMirrorAlpha && spec.w > 0.0 )
	{
		const vec3 diffuseLobe = albedo * 3.141592654 * ( vec3( 1.0 ) - esBar );
		lobeShare = jahCardLobeShare( stored, diffuseLobe, esBar, hasDiffuse );
	}
	cutLobe = traced ? lobeShare : vec3( 0.0 );
	// (the flat term less its lobe part: E, the clamp F's one rounding's - above)
	const vec3 flatLeft = max( F - lobeShare, vec3( 0.0 ) );
	const vec3 lobeToward = traced ? vec3( 0.0 ) : lobeShare * esV / max( esBar, vec3( 1e-12 ) );
	return jahCardViewRadiance( R - lobeShare, flatLeft, vec3( 1.0 ) - esV, vec3( 1.0 ) - esBar ) + lobeToward;
}

/// THE RELIGHT'S MOVE (JahCardLight_cs.glsl, 10-2c; gi.card_law drives the same text): the texel's stored radiance's
/// largest channel `S` against the value it last REPORTED `ref` (the Gather layer's a) - reported when they differ by
/// more than ONE CODE (1 % of the larger of the two, over the store's floor), or whole when there is NO REFERENCE: the
/// card captured this frame (`fresh`, the capture's own flag - the capture's report sets the reference), or a reference
/// whose BITS are not a finite float (trap 5: the reserved class, which no stored radiance takes - a non-finite S raises
/// the frame's flag word and reports). EVERY FINITE VALUE IS A REFERENCE (BISTRO-REST-1: a negative one read as "none"
/// reported a 3e38 move at every march - spikes/bistro-rest-1/stage1/cards-census). `move` the reported move (the slot
/// word's), `codes` the move in codes (the frame's word). True: report.
bool jahCardMoveReport( float S, float ref, bool fresh, out float move, out float codes )
{
	const bool refOk = !fresh && ( floatBitsToUint( ref ) & 0x7F800000u ) != 0x7F800000u;
	const float d = refOk ? abs( S - ref ) : 3.0e38;
	const float code = 0.01 * max( max( S, refOk ? ref : 0.0 ), 5.9604645e-6 );   // one code, the floor's as the laws
	// (no reference: the whole value moved, as a capture's)
	codes = ( refOk ? d : S ) / code;
	move = refOk ? d : S;
	return !refOk || d > code;
}

#endif   // JAH_CARD_VIEW_GLSL
