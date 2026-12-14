// THE RADIANCE LEAVING A RAY'S HIT — ONE FUNCTION, TWO CALLERS (PHOTON-GATHER-1d,
// GA-1e; PHOTON-CARDS-2's `hitRadiance`, moved here out of rq_reflect.comp).
//
// THE CARD FIRST, THE VOXELS WHERE NO CARD ANSWERS. The surface cache holds, for
// every carded instance near the camera, the lit radiance of its surface at the
// atlas's texel pitch — a 2 m panel on a 128 page is 1.6 cm a texel, where the
// finest voxel a ray can read is two 7.8 cm cells (15.6 cm) wide. So a hit asks
// the card of its own instance first (`jahCardRadiance`, jah_rq_card.glsl: the
// instance by the TLAS's instanceCustomIndex = the item slot, the pick facing
// the hit's GEOMETRIC normal, the through-the-wall rule, the texel) and takes the
// card's radiance, its diffuse view term restored for the ray (PHOTON-CARDS-5,
// jah_card_view.glsl); the voxels answer where no card does (an instance with
// no cards, a point no card of it describes, a scene without a cache, a card
// whose indirect half has not been marched yet).
//
// THE CURRENCY IS THE FOOTPRINT (the lead's decision after the CARDS-2 audit): the sample's footprint at the hit, in
// world metres, decides the VOXEL read (the mip whose texel is that wide), the hit material's read (jahHitMaterial) and
// the record's footprint word. It never gates the CARD (PHOTON-7 stage 6, law L5: the reflection's footprint gate is
// deleted - every caller reads a carded surface's card at every footprint, one estimator of one radiance):
//   * the REFLECTION (rq_reflect.comp): the spacing between the samples its temporal mean holds over the lobe,
//     2 t alpha / sqrt( N ), N = 1 / knobs2.w; a mirror (its centre ray) reads the containing cascade whole at LOD 0
//     (`mirror`);
//   * the GATHER (rq_probe_gather.comp): t x sqrt( 2 / rays ) - one ray stands for one octahedral texel's solid angle.
//
// A VOXEL-ANSWERED HIT'S DIRECT LIGHT IS COMPUTED AT THE HIT (FAR-SUN-2, jah_rq_hit_direct.glsl):
// every light's direct term at the hit from its own material, its own normal and its own shadow
// rays, its emissive, and of the store only the bounce part. The caller describes the hit in
// `jahHitSurf` before asking (a hit it does not describe reads the store whole).
//
// HOW A CALLER BINDS IT: include jah_rq_hit.glsl (the voxel read),
// jah_rq_card.glsl (the card read, behind its own macros), jah_rq_geom.glsl,
// jah_rq_sun_ray.glsl and jah_rq_hit_record.glsl first, and bind
// jah_rq_hit_direct.glsl's names.
//
// No Hlms directive mark anywhere in this file.

#ifndef JAH_RQ_HIT_RADIANCE_GLSL
#define JAH_RQ_HIT_RADIANCE_GLSL

#include "jah_rq.glsl"
#include "jah_rq_hit_direct.glsl"
#include "jah_decode_share.glsl"

/// `slot` = the hit instance's item slot (0xFFFFFFFF: no instance the card
/// tables know — the voxels answer); `hitNormal` = the hit triangle's geometric
/// normal facing the ray's origin; `dir` = the ray's direction; `footprint` =
/// the caller's sample footprint at the hit in metres; `mirror` = the sample is
/// a mirror's (the voxels at LOD 0 with no crossfade). `ok` is false where neither the card
/// nor the cascades can shade the hit — and the caller then APPENDS THE HIT TO
/// THE HIT LIST (jah_rq_hit_record.glsl, PHOTON-HIT-SHADE-1), where HlmsAtom's
/// decode shades it with the scene's own lighting text. A hit on a MOVER or a
/// RIGGED item never asks this function at all: the caches cannot hold it.
/// ...and WHICH of the two answered (`source`: 1 the card, 2 the cascades, 0
/// neither, kJahHitSourceBack the back-face law below) — the photon view's Hits picture (PHOTON-VIEW-1) reads it.
/// THE BACK-FACE LAW (GATHER-TRUTH-1 stage 9b; the architect, 2026-12-08): the back of a one-sided surface is the inside
/// of a solid - a ray that meets it is BLOCKED and the hit answers NO LIGHT: no direct, no emission, no bounce, no
/// reflection - in EVERY reader (the store's own law, jah_voxel_ray.glsl's head; rule W). ONE test, every reader's: the
/// triangle's WOUND normal along the ray, on an instance its material draws one-sided (GpuScene.h kGpuTwoSided: a
/// CULL_NONE macroblock draws both faces, and both are its surface). A hit whose triangle names no near row (a far
/// copy's, a slot with no geometry row) has no wound normal: never a back.
const uint kJahHitSourceBack = 5u;   // (apart from every reader's own codes: the reflection's 3 sky, 4 screen)
bool jahHitIsBack( uint slot, uint geom, uint prim, mat4x3 objectToWorld, vec3 dir )
{
	vec3 wound;
	return ( jahHitFlags( slot ) & kJahHitGpuTwoSided ) == 0u &&
		   jahHitWoundNormal( slot, geom, prim, objectToWorld, wound ) && dot( wound, dir ) > 0.0;
}
/// ...of the hit jahHitSurf describes (a far copy's hit or one described by no geometry: never a back)
bool jahHitSurfIsBack( vec3 dir )
{
	return jahHitSurf.valid && !jahHitSurf.far &&
		   jahHitIsBack( jahHitSurf.slot, jahHitSurf.geom, jahHitSurf.prim, jahHitSurf.objectToWorld, dir );
}
// (THE MOVER HIT GATE IS DELETED, PHOTON-7 8A A3: four rays a hit against the movers alone, subtracting their occlusion from
// the store's non-direct share because the store was built without them. Since A1 the store holds every mover at its
// pose - its occlusion and its bounce are in the voxels and the cards - so the gate counted them twice, and its 4 m
// reach could not see a bus 10 m away. The hit reads the store whole.)
vec3 jahHitStoreRead( uint slot, vec3 hitPos, vec3 hitNormal, vec3 dir, float footprint,
					  bool mirror, out bool ok, out uint source )
{
	// THE BACK-FACE LAW (above): a sample of no light, ahead of every cache - the caller's hit as jahHitSurf describes it
	if( jahHitSurfIsBack( dir ) )
	{
		ok = true;
		source = kJahHitSourceBack;
		return vec3( 0.0 );
	}
	// The card read restores the diffuse lobe's view term for THIS ray
	// (PHOTON-CARDS-5): the viewer is where the ray came from.
	const vec3 card = jahCardRadiance( slot, hitPos, hitNormal, -dir, ok );
	// THE HIT SHADED AT THE HIT, A WEIGHT (MIRROR-M2; DECISION-flat-mirror-decode.md ADDENDUM 3 point 2, the 2026-12-10
	// derivation): a card holds its surface at ONE resolution, its texel; a ray whose footprint is under it resolves what
	// the texel has averaged away - the checker's kD and a lamp's shadow edge stored at the texel's size, the blocks a
	// mirror shows. There the hit is SHADED AT THE HIT by the voxel path's ONE RULE (FAR-SUN-2, below): its direct light from
	// its own material and its own shadow rays (jahHitDirect), its emissive, and of the card only THE BOUNCE - the indirect
	// layer, linear in kD (jah_card_view.glsl jahCardStoreTerms), so re-modulated by rho_hit / rho_card, both the diffuse
	// reflectance (jahHitMaterial's albedo; jahCardPickAlbedo, the layer's kD x pi) (a channel the texel
	// holds no kD in: ratio 1, nothing lit to scale), and the lobe's share toward V (jahCardPickBounceS). At WEIGHT p,
	// jahHitDecodeShare's ramp (jah_decode_share.glsl: 0 at footprint >= the texel, 1 at half a texel), times the arm
	// reflect.decodeShare's scale (1 shipped): ( 1 - p ) card + p shaded - p = 0 reads the card bit for bit. No clamp (a clamp
	// is bias); a non-finite answer keeps the card's. ONLY ON A REFLECTION's RAYS (the lead's ruling (B), 2026-12-14): a job
	// that estimates an irradiance integral (JAH_HIT_LOBE_INTEGRAL: the gathers, the voxel sides, the probes' integrate)
	// keeps the card whole, bit for bit - its near hits' footprints fall under a texel too (tHit x spread), and their cost
	// is the gathers' own budget's. A branch in the one shared hit read: both eyes in one pass, no per-view state.
	float atHit = 0.0;   // (p; never named `p`: the includers' uniform block is)
	vec3 store = card;
	if( ok )
	{
		source = 1u;
#ifndef JAH_HIT_LOBE_INTEGRAL
		atHit = JAH_HIT_DECODE_SCALE * jahHitDecodeShare( footprint, jahCardPickTexel );
#endif
		if( !( atHit > 0.0 ) )
			return card;
	}
	else
	{
		store = jahVoxelRadiance( hitPos, dir, hitNormal, mirror, ok );
		source = ok ? 2u : 0u;
		if( !ok )
			return store;
	}
	// THE ONE RULE (FAR-SUN-2): the direct light at the hit, the store's bounce part beside it, both toward
	// the ray's viewer (PHOTON-4 stage 2; GATHER-TRUTH-1 stage 3: the bounce by the whole lobe's directional albedo at
	// N.V over the store's a', jahHitBounceToward). ONE material read and ONE direct for both stores (CODING_RULES 2).
	vec3 albedo, emissive;
	float roughness;
	vec4 metal;
	if( !jahHitMaterial( footprint, albedo, emissive, roughness, metal ) )
		return store;
	// EACH ANSWER WHERE IT IS THE FINER ONE (the lead's ruling, 2026-12-14; PREMISE FALSE, the design's: a ray shader's "own
	// material" at the hit is the voxel material POOL, every map at 64 x 64 a slice - jahHitMaterialTexel - not the map the
	// raster and the card's capture read): the card's kD is a capture of the full map at the card's texel, so where the
	// pool's texel is coarser than the card's the card's kD is the truer one, and re-modulating by the pool's would blur
	// detail the card holds (an 8 m checker floor: the pool's 12.5 cm texel against the card's 1.56 cm, every line ~8 px
	// wide in a mirror). So p is the ramp of the COARSER of the ray's footprint and the pool's texel against the card's
	// texel: a constant material (texel 0) keeps the footprint's p - what the hit read resolves finer than the card is then
	// its own direct light (a lamp's shadow edge, by its own shadow ray) and a card's rim texel; a map read at its mean (no
	// UV) gives p 0. jahHitDecodeShare is non-increasing in its footprint, so this p is never above the first.
#ifndef JAH_HIT_LOBE_INTEGRAL
	if( source == 1u )
	{
		atHit = JAH_HIT_DECODE_SCALE * jahHitDecodeShare( max( footprint, jahHitMaterialTexel ), jahCardPickTexel );
		if( !( atHit > 0.0 ) )
			return card;
	}
#endif
	const vec3 N = normalize( hitNormal ), V = -normalize( dir );
	const vec3 lit = jahHitDirect( hitPos, N, V, albedo, roughness, metal ) + emissive;
	if( source == 2u )
	{
		const vec3 r = lit + jahHitBounceToward( jahVoxelBounceOut, albedo, roughness, metal, clamp( dot( N, V ), 0.0, 1.0 ) );
		return finite3( r ) ? clamp( r, vec3( 0.0 ), vec3( kMaxStoreRadiance ) ) : store;
	}
	const vec3 ratio = mix( vec3( 1.0 ), albedo / max( jahCardPickAlbedo, vec3( 1e-30 ) ), greaterThan( jahCardPickAlbedo, vec3( 0.0 ) ) );
	const vec3 r = card * ( 1.0 - atHit ) + ( lit + jahCardPickBounceD * ratio + jahCardPickBounceS ) * atHit;
	if( !finite3( r ) )
		return card;
	// (the answer's EMITTED part, what the reflection's pair swaps for the material's: jahHitStoreCardFlat, ruling 11')
	jahCardPickFlat = jahCardPickFlat * ( 1.0 - atHit ) + emissive * atHit;
	return r;
}

#ifndef JAH_HIT_LOBE_SKY
// (an escape's sky: the ONE environment (jah_rq_hit.glsl includes it) at the lobe's cone - the card gather's own; the
// reflection's includer reads its own sky; an earned exit, a TLAS miss to the world's exit, never a sky past a wall)
#define JAH_HIT_LOBE_SKY( d, alpha, centre ) jahEnvCone( d, max( alpha, 1e-3 ) )
#endif
#ifndef JAH_HIT_LOBE_MASK
#define JAH_HIT_LOBE_MASK 0x0Fu   // (the near copies, kRayMaskNearField; a cache's gather passes its still mask)
#endif
#include "jah_world_exit.glsl"
#include "jah_reflect_draw.glsl"

/// THE NEAR-MIRROR CONTINUATION (PHOTON-7 11-2 (7), the lead's rulings). A card texel is a view-independent cache, so a
/// near-mirror's store holds no specular (JahCardLight_cs.glsl; its bounce share none, jahHitBounceToward): THE LAW IS
/// ONE - a ray that meets a near-mirror, whoever shot it (a gather's first hit, the reflection trace's, C2's secondary),
/// continues by ONE ray along the mirror direction (a near-delta lobe needs no sampling), DEPTH 1: its hit read by the
/// store (jahHitStoreRead: the card, the cascades, the direct - no further continuation: a mirror-to-mirror chain stops
/// at 1 and reads the store there, the named limit), an exit the sky, weighed by the mirror's split DFG
/// ( F0 A( mu, r ) + w B( mu, r ) ) at its own N.V. A rough surface (past the bound) keeps its store answer. Taken in
/// jahHitRadianceStore, the one shared hit read; a reader that traces the hit's lobe itself (jahHitTracedLobe: C2's
/// centre ray at a mirror IS this ray) is not continued twice.
/// jahHitSurf is the mirror hit on entry (its material and its SHADING normal are read here) and on
/// exit. `P2` the mirror hit, `n2` its GEOMETRIC normal facing the ray (the origin's and the fold's), `L2` the ray that
/// met it, `footprint` the caller's at P2;
/// `answered` false where nothing was traced (not a near-mirror, a grazing hit).
/// THE HIT's SHADING NORMAL for the hit jahHitSurf describes (FLAT-MIRROR-1 stage 3): its mesh's vertex normals
/// interpolated (jah_rq_geom.glsl jahHitShadingNormal), turned to `g`'s side and over the view's floor toward `V`. `g` - the
/// GEOMETRIC normal facing the ray's origin - stays what the ray's origin, the fold and the picks' plane take. A hit
/// whose triangle names no near row (a far copy's), a rigged item's (its row is the bind pose the ray tier does not
/// trace) or a hit described by no geometry keeps `g`. Read inside the two readers below, so every caller takes it.
vec3 jahHitSurfShadingNormal( vec3 g, vec3 V )
{
	vec3 n = g;
	if( jahHitSurf.valid && !jahHitSurf.far && ( jahHitFlags( jahHitSurf.slot ) & kJahHitGpuSkinned ) == 0u )
		jahHitShadingNormal( jahHitSurf.slot, jahHitSurf.geom, jahHitSurf.prim, jahHitSurf.bary, jahHitSurf.objectToWorld, g,
							 V, n );
	return n;
}
uint jahHitMirrorSlot = 0xFFFFFFFFu;   // (THE PICK: the last continuation's hit slot, 0xFFFFFFFF none or an exit)
/// THE HIT's OWN CARD's EMITTED PART (jahCardPickFlat of jahHitRadianceStore's first read: 0 where the card did not answer -
/// the cascades' path takes the material's emission already, jahHitStoreRead): the reflection's pair swaps it for the
/// material's (REFLECT-ESTIMATOR-1 ruling 11')
vec3 jahHitStoreCardFlat = vec3( 0.0 );
vec3 jahHitMirrorPart = vec3( 0.0 );   // (...and its part, weighed)
vec3 jahHitMirrorContinue( vec3 P2, vec3 n2, vec3 L2, float footprint, out bool answered )
{
	answered = false;
	vec3 alb2, emi2;
	float rough2;
	vec4 metal2;
	if( !jahHitMaterial( footprint, alb2, emi2, rough2, metal2 ) || rough2 * rough2 > kMirrorPackAlpha ||
		!( metal2.w > 0.0 || any( greaterThan( metal2.xyz, vec3( 0.0 ) ) ) ) )
		return vec3( 0.0 );
	const float carried = jahHitSurf.t;
	const float alpha = max( rough2 * rough2, 1e-6 );
	const vec3 s2 = jahHitSurfShadingNormal( n2, -L2 );   // (the mirror's own surface: its vertex normals, stage 3)
	const float mu2 = clamp( dot( s2, -L2 ), 0.0, 1.0 );
	if( !( mu2 > 0.0 ) )
		return vec3( 0.0 );
	float sa2, sb2;
	jahSpecularAlbedo( mu2, rough2, sa2, sb2 );
	const vec3 w2 = metal2.xyz * sa2 + metal2.w * sb2;
	if( !( max( w2.x, max( w2.y, w2.z ) ) > 0.0 ) )
		return vec3( 0.0 );
	answered = true;
	vec3 L3 = reflect( L2, s2 );
	// ...UNDER THE GEOMETRIC PLANE (the shading normal tilted from the triangle's): folded about it, as the reflection's
	// own draw folds (rq_reflect.comp, READ_A W4) - the ray leaves the side the surface reflects into
	if( dot( L3, n2 ) < 0.0 )
		L3 -= 2.0 * dot( L3, n2 ) * n2;
	const vec3 o3 = jahRayOrigin( P2, n2, carried, 0.0 );
	JahRq q3;
	JAH_RQ_INIT( q3, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_NONE ), JAH_HIT_LOBE_MASK, o3, 0.0, L3,
						   jahWorldExitT( o3, L3, 1.0e4 ) );
	bool cut3;
	JAH_RQ_PROCEED( q3, cut3 )
	if( cut3 )
		return vec3( 0.0 );   // a cut ray answers as a black hit (jah_rq_alpha.glsl THE BOUND)
	if( jahRqType( q3, true ) != JAH_RQ_HIT_TRIANGLE )
		return w2 * JAH_HIT_LOBE_SKY( L3, alpha, true );   // an exit: the sky
	const float t3 = jahRqT( q3, true );
	const uint slot3 = uint( jahRqCustomIndex( q3, true ) );
	jahHitMirrorSlot = slot3;
	const uint prim3 = uint( jahRqPrimitive( q3, true ) );
	const uint geom3 = uint( jahRqGeometry( q3, true ) );
	const vec2 bary3 = jahRqBary( q3, true );
	const mat4x3 toWorld3 = jahRqObjectToWorld( q3, true );
	vec3 n3;
	const bool known3 = jahHitGeometricNormal( slot3, geom3, prim3, toWorld3, L3, n3 );
	if( ( jahHitFlags( slot3 ) & kJahHitGpuSkinned ) != 0u )
		return vec3( 0.0 );   // (the secondary's own rule: a rigged item answers none - a back face, the store read's law; a
							  // planar mirror is a mirror's hit like any - its store, no further continuation: REFLECT-ESTIMATOR-1 3b)
	const JahHitSurface mirrorHit = jahHitSurf;
	jahHitSurf = JahHitSurface( slot3, geom3, prim3, bary3, toWorld3, carried + t3, false, known3 );
	bool ok3 = false;
	uint src3 = 0u;
	// (the footprint spreads on along the mirror ray as it did to P2: a mirror widens nothing)
	const vec3 r3 = jahHitStoreRead( slot3, o3 + L3 * t3, n3, L3, footprint * ( 1.0 + t3 / max( carried, 1e-3 ) ), true,
									 ok3, src3 );
	jahHitSurf = mirrorHit;
	return ok3 && finite3( r3 ) ? w2 * r3 : vec3( 0.0 );
}

/// THE ONE SHARED HIT READ (every TLAS hit reader's): the store's answer at the hit (jahHitStoreRead), and at a
/// NEAR-MIRROR the reflection it owes, continued by one ray (jahHitMirrorContinue) - unless the reader traces the hit's
/// lobe itself (C2 sets jahHitTracedLobe: its centre ray at a mirror is the same ray). `ok` true where either answered.
vec3 jahHitRadianceStore( uint slot, vec3 hitPos, vec3 hitNormal, vec3 dir, float footprint,
						  bool mirror, out bool ok, out uint source )
{
	vec3 r = jahHitStoreRead( slot, hitPos, hitNormal, dir, footprint, mirror, ok, source );
	jahHitStoreCardFlat = ok && source == 1u ? jahCardPickFlat : vec3( 0.0 );   // (before the continuation reads its own card)
	jahHitMirrorSlot = 0xFFFFFFFFu;
	jahHitMirrorPart = vec3( 0.0 );
	if( !jahHitTracedLobe && source != kJahHitSourceBack )   // (a back reflects nothing: the law answers the hit whole)
	{
		bool answered;
		const vec3 m = jahHitMirrorContinue( hitPos, normalize( hitNormal ), normalize( dir ), footprint, answered );
		if( answered )
		{
			jahHitMirrorPart = m;
			r = ( ok && finite3( r ) ? r : vec3( 0.0 ) ) + m;
			ok = true;
		}
	}
	return r;
}

// ---- C2: THE HIT's OWN SPECULAR (PHOTON-7 11-2 (3); ONE_PICTURE C2; the lead's rulings D1-D6) ---------------------------
// The store holds a surface's INDIRECT specular only as its lobe's INTEGRAL, re-emitted alike in every direction: a
// polished hit seen in a reflection showed none of what it reflects (a glossy slab under an emitter, a lacquered mover
// against the same object still, the crease where a block meets a mirror floor). A reader that traces the hit's lobe
// itself sets jahHitTracedLobe around its store read (the store then leaves the integral out) and adds this:
// ONE SECONDARY RAY - the hit's own VNDF draw at its alpha (the centre ray at the packing floor: a sharp metal),
// weighed by the hit's split DFG ( F0 A( mu, r ) + w B( mu, r ) ) from its material row and the draw's gain (G2/G1 over
// the F-free A + B, jahReflectGain), the hit at its end read by the STORE - the card, the cascades, the direct - whose
// own specular is its lobe's integral: NO RECURSION (the store IS the environment lobe; a sky with no visibility would
// be light through a wall, L9) - save a NEAR-MIRROR's, which the store does not hold: that hit continues by ONE
// mirror ray, depth 1 (jahHitMirrorContinue, 11-2 (7)), an armed PLANAR mirror's too (REFLECT-ESTIMATOR-1 3b). An escape
// past the world's exit is the sky (JAH_HIT_LOBE_SKY, the includer's), a back face of a one-sided surface none, a hit only
// a record could shade (a rigged item) none (the store does not hold it). ALWAYS TRACED (the lead's ruling (3b)): a Russian roulette on the weight was unbiased in linear radiance but
// the reflection's denoiser averages in Lumen's compressive space, where the mean of a 1 / p-spiky sample is biased low
// (Jensen; measured: a roughness-0.12 mirror's slab 20 % dark) - REFUSED. The lights' direct lobe stays the store's (a
// light is not geometry).
// `P` the hit, `N` its GEOMETRIC normal facing the ray's origin, `V` toward that origin, `carried` the distance P was
// carried along (its float bound), `roughness` and `metal` the hit's (jahHitMaterial), `u` two uniforms (the draw). THE
// LOBE IS THE SHADING NORMAL's (FLAT-MIRROR-1 stage 3: the vertex normals at the hit, jahHitSurfShadingNormal - a
// smooth mesh's reflection showed its facets on the geometric one); N is the plane the ray leaves by (the origin's lift,
// the fold of a draw below it, the picks' hemisphere): EVERY strategy takes the same pair ( S, N ) - the BRDF draw's
// gain and density and both picks' weights - so the balance heuristic combines estimates of ONE lobe.
#include "jah_rq_emitters.glsl"
/// THE PICK's VIEW OF C2 (the reds' instrument, rq_reflect.comp jahPickSample): the last secondary ray's - its hit slot
/// (0xFFFFFFFF an exit), its distance, the BRDF draw's part and the portal draw's part (every caller may ignore them)
uint jahC2PickSlot = 0xFFFFFFFFu;
float jahC2PickT = 0.0;
vec3 jahC2PickBrdf = vec3( 0.0 ), jahC2PickPortal = vec3( 0.0 ), jahC2PickSpec = vec3( 0.0 );
/// ...and the near-mirror continuation's part (11-2 (7)) and its hit slot (0xFFFFFFFF none or an exit)
vec3 jahC2PickMirror = vec3( 0.0 );
uint jahC2PickMirrorSlot = 0xFFFFFFFFu;
vec3 jahC2PickImage = vec3( 0.0 );   // ...and the image draw's part (11-2 (8))
/// C2's SEGMENTS (PHOTON-7 8B, B2: the reflection's rest resume test, rq_reflect.comp, crosses them with the changed
/// regions): the secondary rays' one origin, and the BRDF draw's, the portals' draw's and the image draw's rays - xyz the
/// direction, w the length (to the first hit, or the world's exit for an escape; 0 = not traced) - and the BRDF draw's
/// hit read's radius (its footprint; 0 = an exit or no draw). Reset at every call.
vec3 jahC2SegO = vec3( 0.0 );
vec4 jahC2Seg[3] = vec4[3]( vec4( 0.0 ), vec4( 0.0 ), vec4( 0.0 ) );
float jahC2HitR = 0.0;
/// THE ARM reflect.c2Picks (REFLECT-ESTIMATOR-1 0c, the lead's call E; a KEPT measuring arm): false = C2's two NEE picks -
/// the sky's portals and the lamps' images - not drawn, its BRDF draw alone (the pair's reference, rtreflect.c2_pair). The
/// reflection sets it from its parameter word (screen.y) before its C2 calls; every other includer (the cards' gather)
/// leaves it on.
bool jahC2Picks = true;

vec3 jahHitSpecularLobeTraced( vec3 P, vec3 N, vec3 V, float carried, float roughness, vec4 metal, vec2 u )
{
	jahC2Seg[0] = jahC2Seg[1] = jahC2Seg[2] = vec4( 0.0 );
	jahC2HitR = 0.0;
	const vec3 S = jahHitSurfShadingNormal( N, V );
	const float mu = clamp( dot( S, V ), 0.0, 1.0 );
	if( !( mu > 0.0 ) || !( metal.w > 0.0 || any( greaterThan( metal.xyz, vec3( 0.0 ) ) ) ) )
		return vec3( 0.0 );
	float sa, sb;
	jahSpecularAlbedo( mu, roughness, sa, sb );
	const vec3 w = metal.xyz * sa + metal.w * sb;
	if( !( max( w.x, max( w.y, w.z ) ) > 0.0 ) )
		return vec3( 0.0 );
	// THE DRAW: the hit's lobe toward V about its shading normal
	const float alpha = max( roughness * roughness, 1e-6 );
	const bool centre = alpha <= kMirrorPackAlpha;
	vec3 L2;
	float gain = 1.0;
	// A DRAW THAT LEFT THE SURFACE (REFLECT-ESTIMATOR-1 0c): the BRDF strategy's sample of no light (G2 is 0 there: its
	// part 0, its ray NOT traced, qB 0 - the strategy has no density below), but BOTH PICKS ARE STILL DRAWN: each pick's
	// balance heuristic is an expectation over every lobe draw, and returning here left them short by P_below x their parts
	bool below = false;
	if( centre )
		L2 = reflect( -V, S );
	else
	{
		vec3 T, B;
		jahReflectFrame( S, T, B );
		const vec3 Ve = vec3( dot( V, T ), dot( V, B ), dot( V, S ) );
		const vec3 Ht = jahGgxVndf( Ve, alpha, u );
		L2 = reflect( -V, normalize( Ht.x * T + Ht.y * B + Ht.z * S ) );
		below = !( dot( L2, S ) > 0.0 );
	}
	// ...A DRAW UNDER THE GEOMETRIC PLANE (above the shaded one): folded about it, as the reflection's primary folds
	// (rq_reflect.comp, READ_A W4) - its density the folded one, q( L ) = pv( L ) + pv( R_N L ), the gain's and the picks'
	if( !below && dot( L2, N ) < 0.0 )
		L2 -= 2.0 * dot( L2, N ) * N;
	if( !centre )
		gain = below ? 0.0 : jahReflectGain( S, N, V, L2, alpha, sa + sb );
	// THE SKY's PORTALS (PHOTON-7 11-2 (6), the lead's ruling): the sky seen through an opening is a small emitter, so its
	// share of this lobe is estimated by BOTH strategies at the balance heuristic - the BRDF draw's escape weighs
	// q / ( q + p_l ), and one NEE draw toward the table's portals (jah_rq_emitters.glsl, kind portals) adds what it sees
	// of the sky at p_l / ( q + p_l ); a geometry hit stays the BRDF draw's at weight 1 (the NEE ray that meets geometry
	// adds 0). Unbiased for ANY portal set; no portal (W 0): the BRDF draw alone, as before.
	JahNeePick sky;
	sky.ok = false;
	sky.pdfB = 0.0;
	if( !centre && jahC2Picks )   // (the arm reflect.c2Picks 0: the BRDF draw alone)
	{
		const uint k0 = jahReflectPcg( floatBitsToUint( u.x ) ^ jahReflectPcg( floatBitsToUint( u.y ) ^ 0x5CA1AB1Eu ) );
		const uint k1 = jahReflectPcg( k0 ^ 0xA54FF53Au );
		const vec3 u3 = vec3( float( k0 & 0xFFFFFFu ) * ( 1.0 / 16777216.0 ), float( k1 & 0xFFFFu ) / 65536.0,
							  float( k1 >> 16u ) / 65536.0 );
		sky = jahNeePick( P, N, reflect( -V, S ), alpha, L2, true, u3, kJahNeeKindPortals );
	}
	// THE LAMPS' IMAGES IN PLANAR NEAR-MIRRORS (PHOTON-7 11-2 (8), the lead's ruling): a lamp's glint in a mirror whose
	// roughness the lamp's own angular size dominates (the host's gate, RayQueryTier::updateHitTable) is a near-delta
	// peak only a BRDF draw could find - one sample in hundreds at 0.6 against a texel of 0.05. A SECOND STRATEGY draws
	// toward the lamp's image by THE GLINT's OWN LOBE (the widened GGX about the exact mirror point, jahImagePick /
	// jahImageLobeAt: REFLECT-ESTIMATOR-1 stage 3 - a draw over the lamp's disc alone left 71 % of the glint to the BRDF
	// draw at weight 1, the crease's rest tail); each pair's component - that lamp's
	// lobe at that mirror, jahCardLampLobe on both sides - is estimated by both at the balance heuristic: the BRDF draw's
	// hit keeps r2 less ( 1 - q / ( q + p_k ) ) of it, the image draw adds what its ray finds of it at p_k / ( q + p_k ).
	// Unbiased for ANY image set (a draw that misses its mirror adds 0); none at x: the BRDF draw alone, as before.
	JahImagePick img;
	img.ok = false;
	img.W = 0.0;
	if( !centre && jahC2Picks )
	{
		const uint k4 = jahReflectPcg( floatBitsToUint( u.y ) ^ jahReflectPcg( floatBitsToUint( u.x ) ^ 0x1A6E5u ) );
		const uint k5 = jahReflectPcg( k4 ^ 0x6C8E9CF5u );
		img = jahImagePick( P, N, vec3( float( k4 & 0xFFFFFFu ) * ( 1.0 / 16777216.0 ), float( k5 & 0xFFFFu ) / 65536.0,
										float( k5 >> 16u ) / 65536.0 ) );
	}
	// (the BRDF strategy's density at L2: none for a draw that left the surface)
	const float qB = centre || below ? 0.0 : jahReflectFoldedPdf( S, N, V, L2, alpha );
	const float wSkyB = centre || !( sky.pdfB > 0.0 ) ? 1.0 : qB / max( qB + sky.pdfB, 1e-30 );
	// THE RAY: the one origin law off a hit on level 0 (no drawn surface's bound), to the world's exit
	const vec3 o = jahRayOrigin( P, N, carried, 0.0 );
	jahC2SegO = o;
	vec3 rad = vec3( 0.0 );
	jahC2PickSlot = 0xFFFFFFFFu;
	jahC2PickT = 0.0;
	jahC2PickPortal = vec3( 0.0 );
	jahC2PickSpec = vec3( 0.0 );
	jahC2PickMirror = vec3( 0.0 );
	jahC2PickMirrorSlot = 0xFFFFFFFFu;
	if( !below )
	{
		JahRq q;
		const float exitB = jahWorldExitT( o, L2, 1.0e4 );
		JAH_RQ_INIT( q, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_NONE ), JAH_HIT_LOBE_MASK, o, 0.0, L2, exitB );
		bool cutB;
		JAH_RQ_PROCEED( q, cutB )
		jahC2Seg[0] = vec4( L2, exitB );
		if( cutB )
			rad = vec3( 0.0 );   // a cut ray answers as a black hit (jah_rq_alpha.glsl THE BOUND)
		else if( jahRqType( q, true ) != JAH_RQ_HIT_TRIANGLE )
			rad = JAH_HIT_LOBE_SKY( L2, alpha, centre ) * wSkyB;   // an exit: the sky, at its balance weight (11-2 (6))
		else
		{
			const float t2 = jahRqT( q, true );
			const uint slot2 = uint( jahRqCustomIndex( q, true ) );
			jahC2PickSlot = slot2;
			jahC2PickT = t2;
			jahC2Seg[0].w = t2;
			jahC2HitR = max( 2.0 * t2 * sqrt( alpha ), 1e-4 );
			const uint prim2 = uint( jahRqPrimitive( q, true ) );
			const uint geom2 = uint( jahRqGeometry( q, true ) );
			const vec2 bary2 = jahRqBary( q, true );
			const mat4x3 toWorld2 = jahRqObjectToWorld( q, true );
			vec3 n2;
			const bool known = jahHitGeometricNormal( slot2, geom2, prim2, toWorld2, L2, n2 );
			// (a MOVER answers from the store like any hit since A1 - PHOTON-7 8A, A3/A4: the store holds it at its pose; a
			// rigged item, whose bind pose is what the store holds without the ray tier's skin cache, answers none; a PLANAR
			// MIRROR reflects - its store and one mirror ray, the read below, as unarmed: REFLECT-ESTIMATOR-1 3b, B2's
			// armed mirror read 28.9 % under the store's own lobe integral when it answered none; a BACK FACE answers none
			// by the store read's own law)
			if( ( jahHitFlags( slot2 ) & kJahHitGpuSkinned ) == 0u )
			{
				// (the second hit's read: its own store answer whole - its lobe's integral is the environment lobe)
				const JahHitSurface first = jahHitSurf;
				const bool tracedWas = jahHitTracedLobe;
				jahHitTracedLobe = false;
				jahHitSurf = JahHitSurface( slot2, geom2, prim2, bary2, toWorld2, t2, false, known );
				bool ok2 = false;
				uint src2 = 0u;
				jahHitDirectPickSpec = vec3( 0.0 );
				const vec3 r2 = jahHitRadianceStore( slot2, o + L2 * t2, n2, L2, max( 2.0 * t2 * sqrt( alpha ), 1e-4 ),
													 centre, ok2, src2 );
				jahC2PickSpec = jahHitDirectPickSpec;   // (THE PICK: the secondary hit's own lamps' specular, inside r2)
				// (8): each image component this hit holds - its mirror - kept at the BRDF draw's weight (a back holds none)
				vec3 imageCut = vec3( 0.0 );
				if( img.W > 0.0 && src2 != kJahHitSourceBack )
				{
					const uint nE = jahEmitterCount();
					for( uint i = 0u; i < nE; ++i )
					{
						JahHitTableRef T = JahHitTableRef( JAH_HIT_TABLE );
						if( T.u[T.u[5] + i * kJahEmitterWords + 7u] != kJahImageSlot || T.u[T.u[5] + i * kJahEmitterWords + 5u] != slot2 )
							continue;
						const float pk = jahImagePdfAt( i, P, N, L2, img.W );
						if( !( pk > 0.0 ) )
							continue;
						const vec3 gk = jahCardLampLobe( slot2, o + L2 * t2, n2, -L2, T.u[T.u[5] + i * kJahEmitterWords + 6u] );
						imageCut += gk * ( 1.0 - qB / max( qB + pk, 1e-30 ) );
					}
				}
				// (a near-mirror's reflection is continued inside the read: 11-2 (7), the one law)
				jahC2PickMirror = w * jahHitMirrorPart * gain;
				jahC2PickMirrorSlot = jahHitMirrorSlot;
				jahHitSurf = first;
				jahHitTracedLobe = tracedWas;
				rad = ok2 && finite3( r2 ) ? r2 - imageCut : vec3( 0.0 );   // (imageCut is a part of r2: no clamp)
			}
		}
	}
	vec3 c = w * rad * gain;
	jahC2PickBrdf = c;
	// ...AND THE PORTALS' DRAW: its ray to the world's exit - the sky it sees at p_l / ( q + p_l ), 0 on geometry
	if( sky.ok && dot( sky.L, N ) > 0.0 )
	{
		JahRq qn;
		const float exitN = jahWorldExitT( o, sky.L, 1.0e4 );
		JAH_RQ_INIT( qn, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_NONE ), JAH_HIT_LOBE_MASK, o, 0.0, sky.L, exitN );
		bool cutN;
		JAH_RQ_PROCEED( qn, cutN )
		jahC2Seg[1] = vec4( sky.L, jahRqType( qn, true ) == JAH_RQ_HIT_TRIANGLE
										? jahRqT( qn, true ) : exitN );
		if( !cutN && jahRqType( qn, true ) != JAH_RQ_HIT_TRIANGLE )   // (a cut ray is occluded: no sky)
		{
			const float qL = jahReflectFoldedPdf( S, N, V, sky.L, alpha );
			const float ab = sa + sb;
			if( ab > 1e-4 )
			{
				jahC2PickPortal = w * JAH_HIT_LOBE_SKY( sky.L, alpha, false ) *
								  ( jahReflectFoldedTarget( S, N, V, sky.L, alpha ) / ( ab * max( qL + sky.pdfL, 1e-30 ) ) );
				c += jahC2PickPortal;
			}
		}
	}
	// ...AND THE IMAGE DRAW (8): its ray's first hit - the chosen pair's component there at p_k / ( q + p_k ), 0 elsewhere
	jahC2PickImage = vec3( 0.0 );
	if( img.ok && dot( img.L, N ) > 0.0 && sa + sb > 1e-4 )
	{
		JahRq qi;
		const float exitI = jahWorldExitT( o, img.L, 1.0e4 );
		JAH_RQ_INIT( qi, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_NONE ), JAH_HIT_LOBE_MASK, o, 0.0, img.L, exitI );
		bool cutI;
		JAH_RQ_PROCEED( qi, cutI )
		jahC2Seg[2] = vec4( img.L, jahRqType( qi, true ) == JAH_RQ_HIT_TRIANGLE
										 ? jahRqT( qi, true ) : exitI );
		const JahImage m = jahImageAt( img.index );
		if( !cutI && jahRqType( qi, true ) == JAH_RQ_HIT_TRIANGLE &&   // (a cut ray answers as a black hit)
			uint( jahRqCustomIndex( qi, true ) ) == m.mirror )
		{
			const float ti = jahRqT( qi, true );
			const uint geomI = uint( jahRqGeometry( qi, true ) ), primI = uint( jahRqPrimitive( qi, true ) );
			const mat4x3 toWorldI = jahRqObjectToWorld( qi, true );
			if( !jahHitIsBack( m.mirror, geomI, primI, toWorldI, img.L ) )   // (THE BACK-FACE LAW: a back shows no image)
			{
				vec3 nI;
				jahHitGeometricNormal( m.mirror, geomI, primI, toWorldI, img.L, nI );
				const vec3 gk = jahCardLampLobe( m.mirror, o + img.L * ti, nI, -img.L, m.lamp );
				const float qL = jahReflectFoldedPdf( S, N, V, img.L, alpha );
				jahC2PickImage = w * gk *
								 ( jahReflectFoldedTarget( S, N, V, img.L, alpha ) / ( ( sa + sb ) * max( qL + img.pdf, 1e-30 ) ) );
				c += jahC2PickImage;
			}
		}
	}
	return finite3( c ) ? clamp( c, vec3( 0.0 ), vec3( kMaxStoreRadiance ) ) : vec3( 0.0 );
}

#endif   // JAH_RQ_HIT_RADIANCE_GLSL
