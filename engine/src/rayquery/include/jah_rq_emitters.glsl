// JAH_ESTIMATE( pixel.specular, reflection ) its NEE toward emissive geometry
// THE EMITTER TABLE'S SAMPLING (PHOTON-7 stage 11, 11-1b; the lead's ruling: bounding-sphere CONE sampling, one closest-hit
// ray, the balance heuristic) - the reflection's next-event estimation toward emissive geometry.
//
// THE TABLE is the hit table's section at u[5] (its first word) / u[6] (its targets), RayQueryTier::updateEmitterTable:
// twelve words a target - the reflection's world bounding sphere's centre and radius, the row's emissive radiance (rgb)
// and the slot, then the gather's tight sphere (GATHER-TRUTH-1 stage 4: the mesh's true radius); brightest first.
//
// THE STRATEGY. From a shading point x with geometric normal g a target e is the CONE of its bounding sphere (inside the
// sphere: the hemisphere above g), solid angle Omega_e; a direction is drawn uniformly in it. The pick takes e with
// probability P( e ) = w_e / W, w_e = Lmax_e Omega_e G_e (Lmax the radiance's largest channel; G_e the GATE: 1 where the
// cone reaches above g, else 0), W = sum w_e. So the light density of ANY direction is
//     p_l( L ) = sum_e P( e ) [ L in S_e ] / Omega_e = ( 1 / W ) sum_e Lmax_e G_e [ L in S_e ]
// from the table alone - a BRDF draw's balance weight needs no triangle. The ray takes E of WHATEVER surface it meets
// first (the row's emissive at the hit, jahHitMaterial: one function on both strategies; the sky is never counted), so the
// two strategies estimate the same quantity, the first hit's emission, for any emitter shape: unbiased; a cone ray that
// misses the emitter is a wasted ray, never a bias (the lead's condition: the hit rate printed; under ~25 % the cone is
// tightened to the instance's oriented box, a later step). The gate is any deterministic function of the texel (x, g, the
// lobe): both strategies read the same one.
//
// HOW A CALLER BINDS IT: JahHitTableRef and JAH_HIT_TABLE (jah_rq_card_lights.glsl / the hit params) declared first.
// No Hlms directive mark anywhere in this file.
#ifndef JAH_RQ_EMITTERS_GLSL
#define JAH_RQ_EMITTERS_GLSL

#include "jah_gather_nee.glsl"   // (the cone's draw, jahConeDraw)

/// The words a target (OgreRayQuery.cpp kEmitterWords) and the most a shader walks (the tier's cap is at most this:
/// GiQualityFacts::emitterTargets; a corrupt count is clamped here, the bounded-loop law).
const uint kJahEmitterWords = 12u;
const uint kJahEmitterMax = 96u;   // (the tier cap 64 emitters + kMaxPortals 16 portals + 16 lamp images, 11-2 (8))
/// A PORTAL (PHOTON-7 11-2 (6), RayQueryTier::updatePortals): an opening to the sky in the table's emitter form, slot
/// this word - C2's sky NEE (jah_rq_hit_radiance.glsl) takes portals alone, the reflection's pick (jahReflectNeePick) every
/// kind; each strategy's density p_l is its own kind's (`portals` below)
const uint kJahPortalSlot = 0xFFFFFFFFu;
/// A LAMP's IMAGE IN A PLANAR NEAR-MIRROR (PHOTON-7 11-2 (8); RayQueryTier::updateHitTable): the lamp reflected through
/// the mirror's plane, its sphere the lamp's own (REFLECT-ESTIMATOR-1 ruling 9 (b')) - C2's image draw takes these alone, the
/// reflection's pick (jahReflectNeePick) every kind; its words
/// 5 / 6 hold the mirror's instance slot and the lamp's index in the light table (uint bits), word 4 its weight (the
/// lamp's radiance as a sphere); words 8 / 9 what THE GLINT's LOBE needs (jahImageLobeAt, REFLECT-ESTIMATOR-1 stage 3):
/// the mirror's GGX alpha at the lobe read's floor and the lamp widening's constant (JahSpecularAlbedo's kJahSphereLobeK,
/// written by the host from its one copy); word 10 THE LOBE's CUT, the radius K r of the sphere about the image the lobe
/// is truncated to (jahImageLobeAt: K derived there; the host's kImageCutK); word 11 zero
const uint kJahImageSlot = 0xFFFFFFFEu;
/// THE KINDS a strategy draws (jahNeePick's `kind`): the emitters, the sky's portals (C2's sky NEE);
/// kJahNeeKindGather the emitters BY THE GATHER's TIGHT SPHERE (GATHER-TRUTH-1 stage 4: words 8-11, the mesh's true
/// radius; the world caches' gathers, jah_gather_trip.glsl)
const uint kJahNeeKindEmitters = 0u, kJahNeeKindPortals = 1u, kJahNeeKindImages = 2u, kJahNeeKindGather = 3u;
uint jahEmitterKindOf( uint slot )
{
	return slot == kJahPortalSlot ? kJahNeeKindPortals : ( slot == kJahImageSlot ? kJahNeeKindImages : kJahNeeKindEmitters );
}
/// A target of `slot` is one strategy `kind` draws.
bool jahNeeKindTakes( uint kind, uint slot )
{
	return jahEmitterKindOf( slot ) == ( kind == kJahNeeKindGather ? kJahNeeKindEmitters : kind );
}

uint jahEmitterCount()
{
	const uvec2 a = JAH_HIT_TABLE;
	if( ( a.x | a.y ) == 0u )
		return 0u;
	JahHitTableRef T = JahHitTableRef( a );
	return min( T.u[6], kJahEmitterMax );
}

/// ONE TARGET: its sphere (the reflection's, or the gather's tight one), its radiance's largest channel, its slot.
struct JahEmitter
{
	vec3 c;
	float r;
	float lmax;
	uint slot;
};
JahEmitter jahEmitterAt( uint i, bool gatherSphere )
{
	JahHitTableRef T = JahHitTableRef( JAH_HIT_TABLE );
	const uint b = T.u[5] + i * kJahEmitterWords;
	const uint s = b + ( gatherSphere ? 8u : 0u );
	JahEmitter e;
	e.c = uintBitsToFloat( uvec3( T.u[s], T.u[s + 1u], T.u[s + 2u] ) );
	e.r = uintBitsToFloat( T.u[s + 3u] );
	const vec3 L = uintBitsToFloat( uvec3( T.u[b + 4u], T.u[b + 5u], T.u[b + 6u] ) );
	e.lmax = max( max( L.x, L.y ), L.z );
	e.slot = T.u[b + 7u];
	return e;
}

/// THE TARGET's SET S_e FROM x: the cone of its sphere (axis, cos of its half-angle), or - x inside the sphere - the
/// hemisphere above g (inside = true). Omega its solid angle; 0 for a target that cannot be drawn (no finite size).
struct JahEmitterCone
{
	vec3 axis;
	float cosMax;
	float omega;
	bool inside;
};
JahEmitterCone jahEmitterConeFrom( JahEmitter e, vec3 x )
{
	JahEmitterCone k;
	k.axis = vec3( 0.0, 0.0, 1.0 );
	k.cosMax = 1.0;
	k.omega = 0.0;
	k.inside = false;
	const vec3 d = e.c - x;
	const float d2 = dot( d, d );
	const float r2 = e.r * e.r;
	if( !( r2 > 0.0 ) || !( d2 >= 0.0 ) )
		return k;
	if( d2 <= r2 )
	{
		k.inside = true;
		k.cosMax = 0.0;
		k.omega = 6.2831853;
		return k;
	}
	const float dist = sqrt( d2 );
	k.axis = d / dist;
	const float sin2 = r2 / d2;
	k.cosMax = sqrt( max( 1.0 - sin2, 0.0 ) );
	// 2 pi ( 1 - cos ) without the cancellation: 2 pi sin^2 / ( 1 + cos )
	k.omega = 6.2831853 * sin2 / ( 1.0 + k.cosMax );
	return k;
}
/// L in S_e (L unit).
bool jahEmitterConeHolds( JahEmitterCone k, vec3 g, vec3 L )
{
	return k.inside ? dot( L, g ) > 0.0 : dot( L, k.axis ) >= k.cosMax;
}
/// THE GATE G_e: the set reaches above the geometric plane (a target wholly below it can send nothing the surface
/// reflects). NO LOBE GATE HERE (C2's portals, the gathers' NEE), measured: a GGX lobe's tail is heavy - the mass of its
/// normals past a half-angle theta is alpha^2 / ( alpha^2 + tan^2 theta ), 3.8 % past 2 atan( 5 alpha ) - and a gate there
/// drew a SEAM on photon-firefly's plate while the rest converged (inside it the NEE's mean, outside the BRDF's alone, whose
/// typical texel sits far under its mean until a firefly lands): unbiased both sides, a visible circle for hundreds of
/// frames. THE REFLECTION's PICK IS GATED (jahLobeMeets, the lead's ruling 9: the ray only where it can answer) at a
/// WIDER cone (1 % of the normals outside, 2 atan( 9.95 alpha )): unbiased because the gate zeroes the NEE's density AND
/// gives the BRDF draw its weight 1 outside the cone - one gate read by both strategies; its seam is the variance step
/// rtreflect.nee_firefly reads. `R` and `alpha` are unread here.
bool jahEmitterGate( JahEmitterCone k, vec3 g, vec3 R, float alpha )
{
	if( !( k.omega > 0.0 ) )
		return false;
	if( k.inside )
		return true;
	const float sinMax = sqrt( max( 1.0 - k.cosMax * k.cosMax, 0.0 ) );
	return dot( k.axis, g ) >= -sinMax;   // (wholly below the surface: nothing)
}

/// THE PICK at x: W, the light density of the BRDF draw's direction Lb (p_l( Lb ) - its balance weight's), the chosen
/// target and its draw's direction L (uniform in its set: u.x the pick, u.yz the direction), and p_l( L ) - over every
/// target whose set holds L, not the chosen one's alone. ok false: no target reaches (W 0) - the texel takes the BRDF's
/// draw alone (its weight 1). `kind`: this strategy's kind - the emitters, or the sky's portals (never the images: theirs
/// is jahImagePick's component-wise draw).
struct JahNeePick
{
	bool ok;
	float W;
	float pdfB;   // p_l( Lb )
	vec3 L;
	float pdfL;   // p_l( L )
	uint slot;    // the chosen target's (the hit-rate counter's)
	float pdfBSky;   // (jahReflectNeePick alone: the portals' density at Lb; pdfB is then the emitters')
	uint index;      // (jahReflectNeePick alone: the chosen target's table index - an image's mirror and lamp)
};
/// THE TARGETS' WALK (the pick's (1) and (3), and the gather's cosine rays' density, jah_gather_trip.glsl): W, the sum of
/// Lmax_e Omega_e over the kind's gated targets, and - returned - the sum of Lmax_e over those whose set holds L (haveL):
/// p_l( L ) = that sum / W.
float jahNeeWalk( vec3 x, vec3 g, vec3 R, float alpha, vec3 L, bool haveL, uint kind, out float W )
{
	W = 0.0;
	float sum = 0.0;
	const uint n = jahEmitterCount();
	const bool gatherSphere = kind == kJahNeeKindGather;
	for( uint i = 0u; i < n; ++i )
	{
		const JahEmitter e = jahEmitterAt( i, gatherSphere );
		const JahEmitterCone k = jahEmitterConeFrom( e, x );
		if( !jahNeeKindTakes( kind, e.slot ) || !( e.lmax > 0.0 ) || !jahEmitterGate( k, g, R, alpha ) )
			continue;
		W += e.lmax * k.omega;
		if( haveL && jahEmitterConeHolds( k, g, L ) )
			sum += e.lmax;
	}
	return sum;
}
JahNeePick jahNeePick( vec3 x, vec3 g, vec3 R, float alpha, vec3 Lb, bool haveLb, vec3 u, uint kind )
{
	JahNeePick o;
	o.ok = false;
	o.W = 0.0;
	o.pdfB = 0.0;
	o.L = g;
	o.pdfL = 0.0;
	o.slot = 0xFFFFFFFFu;
	o.pdfBSky = 0.0;
	o.index = 0u;
	const uint n = jahEmitterCount();
	if( n == 0u )
		return o;
	const bool gatherSphere = kind == kJahNeeKindGather;
	// (1) W and the BRDF direction's sum
	const float sumB = jahNeeWalk( x, g, R, alpha, Lb, haveLb, kind, o.W );
	if( !( o.W > 0.0 ) || !( o.W < 3.0e38 ) )
		return o;
	o.pdfB = sumB / o.W;
	// (2) THE PICK, and its draw
	// (the last gated target takes the remainder: a sum's rounding never leaves the pick empty)
	const float target = u.x * o.W;
	float acc = 0.0;
	bool picked = false, any = false;
	JahEmitterCone chosen;
	for( uint i = 0u; i < n && !picked; ++i )
	{
		const JahEmitter e = jahEmitterAt( i, gatherSphere );
		const JahEmitterCone k = jahEmitterConeFrom( e, x );
		if( !jahNeeKindTakes( kind, e.slot ) || !( e.lmax > 0.0 ) || !jahEmitterGate( k, g, R, alpha ) )
			continue;
		acc += e.lmax * k.omega;
		chosen = k;
		o.slot = e.slot;
		any = true;
		picked = target < acc;
	}
	if( !any )
		return o;
	{
		// uniform in the cone around its axis (cos theta uniform on [cosMax, 1]), or in the hemisphere above g
		const vec3 axis = chosen.inside ? g : chosen.axis;
		const float cosMax = chosen.inside ? 0.0 : chosen.cosMax;
		vec3 T, B;
		jahReflectFrame( axis, T, B );
		o.L = jahConeDraw( axis, T, B, cosMax, u.y, u.z );
	}
	// (3) p_l( L ) over every set holding it
	float Wl;
	const float sumL = jahNeeWalk( x, g, R, alpha, o.L, true, kind, Wl );
	o.pdfL = sumL / o.W;
	o.ok = o.pdfL > 0.0;
	return o;
}

/// THE IMAGE DRAW (PHOTON-7 11-2 (8), the lead's ruling): C2's second strategy toward a lamp's image in a planar
/// near-mirror. Its component is ONE pair's - that lamp's lobe at that mirror (jahCardLampLobe) - so its density for a
/// direction L of image k is P( k ) p_k( L ), P( k ) = lmax_k Omega_k / W, p_k THE GLINT's OWN LOBE (jahImageLobePdf),
/// never a sum over the other images (each estimates its own component). An image counts at x where its cone reaches
/// above g and x lies on the mirror's front (the plane through the lamp and its image's midpoint, its normal toward the
/// lamp); its pick weight lmax Omega is the irradiance the image sends, the glint's own integral to first order (below).
/// `u` the pick and the lobe's two.
struct JahImage
{
	vec3 c;
	float r;
	float lmax;
	uint mirror;
	uint lamp;
	float alphaM;   // word 8: the mirror's GGX alpha (the lobe read's floor applied)
	float lobeK;    // word 9: the lamp widening's constant (kJahSphereLobeK)
	float cut;      // word 10: the lobe's cut, K r (jahImageLobeAt)
};
JahImage jahImageAt( uint i )
{
	JahHitTableRef T = JahHitTableRef( JAH_HIT_TABLE );
	const uint b = T.u[5] + i * kJahEmitterWords;
	JahImage m;
	m.c = uintBitsToFloat( uvec3( T.u[b], T.u[b + 1u], T.u[b + 2u] ) );
	m.r = uintBitsToFloat( T.u[b + 3u] );
	m.lmax = uintBitsToFloat( T.u[b + 4u] );
	m.mirror = T.u[b + 5u];
	m.lamp = T.u[b + 6u];
	m.alphaM = uintBitsToFloat( T.u[b + 8u] );
	m.lobeK = uintBitsToFloat( T.u[b + 9u] );
	m.cut = uintBitsToFloat( T.u[b + 10u] );
	return m;
}
/// ...the image's lamp's position (the light table's first vec4)
vec3 jahImageLampPos( JahImage m )
{
	JahHitTableRef T = JahHitTableRef( JAH_HIT_TABLE );
	const uint o = T.u[2] + m.lamp * kJahHitLightWords;
	return uintBitsToFloat( uvec3( T.u[o], T.u[o + 1u], T.u[o + 2u] ) );
}
bool jahImageCounts( JahImage m, JahEmitterCone k, vec3 x, vec3 g )
{
	if( !( m.lmax > 0.0 ) || !( k.omega > 0.0 ) || k.inside )
		return false;
	const vec3 lp = jahImageLampPos( m );
	const vec3 n = lp - m.c;
	if( !( dot( x - 0.5 * ( lp + m.c ), n ) > 0.0 ) )
		return false;
	const float sinMax = sqrt( max( 1.0 - k.cosMax * k.cosMax, 0.0 ) );
	return dot( k.axis, g ) >= -sinMax;
}

/// THE GLINT's OWN LOBE (REFLECT-ESTIMATOR-1 stage 3, the architect's decision on RE1-TAIL-lamp's verdict (G)): the image's
/// draw and its density p_k, ONE pair of functions for C2's pick (jahImagePick / jahImagePdfAt) and the reflection's
/// (jahReflectNeePick / jahReflectImagePdfAt). WHY: the component both strategies evaluate is the lamp's WIDENED GGX glint
/// (jahCardLampLobe: alpha'^2 = alpha_m^2 + ( k s )^2, s = asin( r / d ), JahSpecularAlbedo's jahSphereLightLobe), whose
/// half-maximum sits on the lamp disc's edge - about 71 % of it outside the disc; a draw over the disc alone had density 0
/// there and left it to the BRDF draw at weight 1 (the crease's rest tail: spikes/reflect-estimator-1/tail/LAMP.md).
/// THE DERIVATION. The pair's plane holds the mirror: its normal n = ( lamp - image ) / | lamp - image |, its point the
/// midpoint; x stands h_x above it, the lamp h_l. The exact mirror point y0 is where the line from x to the image crosses
/// the plane: d1 = | y0 - x | = D h_x / ( h_x + h_l ), d2 = | lamp - y0 | = D h_l / ( h_x + h_l ), D = | image - x |, and
/// cos t = ( h_x + h_l ) / D the incidence's cosine. At a point y = y0 + delta1 T + delta2 B of the plane (T the incidence's
/// tangent, B = n x T) the half vector of the path x -> y -> lamp tilts from n, to first order in delta, by the slope
///     m1 = K cos t delta1,   m2 = ( K / cos t ) delta2,   K = ( 1 / d1 + 1 / d2 ) / 2
/// (each leg turns by its offset across its length: the views' perpendicular parts dv = -delta_perp / d1, dl = -delta_perp
/// / d2 over the normal's 2 cos t; delta1 foreshortened by cos t across the incidence, delta2 not). THE DRAW: the slope m
/// from GGX's slope density at alpha' (the glint's own width, s from d2), P22( m ) = 1 / ( pi alpha'^2 ( 1 + | m |^2 /
/// alpha'^2 )^2 ) - | m |^2 = alpha'^2 u / ( 1 - u ), its angle uniform - mapped LINEARLY to y (the map above inverted)
/// and L = normalize( y - x ). THE DENSITY of any L that meets the plane (L.n < 0): y the ray's crossing at t = h_x /
/// ( -L.n ), m from y by the same map, and
///     p_k( L ) = P22( m ) | dm / dy | t^2 / ( -L.n ),   | dm / dy | = K^2
/// (the plane's area to the solid angle at x: t^2 / cos) - a PURE FUNCTION of ( x, L, the pair's record): the same value
/// for a direction either strategy drew, non-zero over every direction that meets the plane (wherever the glint is). At
/// y0 the glint over p_k is F sNorm I / D^2 exactly (D( n ) = P22( 0 ), the visibility 1 / ( 4 mu_l mu_v ), K^2 d1^2 d2^2 =
/// D^2 / 4): the lamp's irradiance from its image - the density is the glint's own shape, the linear map its only
/// approximation (second order in the slope; the far tail falls faster than the glint's, so its weight stays bounded:
/// engine.reflect_mis_expectation (g)). ok false: x not above the plane, or no width or no cut.
/// THE CUT (the engine architect's DECISION-stage3-cost.md: the lobe's density gated the card read at EVERY lobe hit on
/// the mirror, +0.59 ms of the reflection's trace): the lobe is TRUNCATED to the slope disc | m | <= m_c, m_c = R_c /
/// ( 2 d2 ), R_c = K r the record's word 10 - the disc inscribed, to first order, in the cone of the sphere of radius K r
/// about the image (a direction theta off the image's axis tilts the slope by theta D / ( 2 d2 ) across T and by that over
/// cos t along B: the disc meets the cone's edge along T and lies inside it along B) - and to that cone itself
/// (jahImageCutHolds: THE FIRST TEST on every BRDF side, so a hit outside it costs what it cost at the base - density 0,
/// the card read skipped). The draw is the truncated inverse (u scaled by the mass kept, keep = m_c^2 / ( alpha'^2 +
/// m_c^2 )), the density p_k / keep inside both and 0 elsewhere; a draw inside the disc but outside the cone (second
/// order, at its rim) is dropped, so the density is the kept draws' own (a sub-density) - the same value for a direction
/// either strategy drew. THE MEAN DOES NOT MOVE: the balance heuristic needs only that one strategy covers each
/// direction, and outside the cut the BRDF draw keeps the glint at weight 1, as the base did outside the disc.
/// K IS DERIVED: in slope units t = | m | / alpha' the glint is GGX's ( 1 + t^2 )^-2 and the BRDF draw's density about
/// constant across it, so the BRDF draw's second moment of the glint past t is ( 1 + t^2 )^-3 of its whole. A cut at K r
/// sits at t = K t_d, t_d = r / ( 2 d2 alpha' ) = 1 / ( 2 x 0.777 ) = 0.6435 at a mirror (alpha_m at the read's floor:
/// both of the crease's pairs). The base's cut at the disc (K = 1, 0.354 of it left) raised the crease's NeedMax from
/// 1,154 to 8,278 (+7,124; the stop's v_need is linear in the variance): 20,100 samples per unit of the share left. THE
/// LAW: the share left adds to the need no more than the crease's own spread between its two tail-free arms (the lamp off
/// 1,185, the uncut lobe 1,154: 31 samples) - ( 1 + t^2 )^-3 <= 1.54e-3, t >= 2.77, K >= 4.31; K = 5, the first whole K
/// past it (the host's kImageCutK): t 3.22, 6.9e-4 left (+14 samples), the gated solid angle 25 x the disc's. (At a
/// rough mirror on the pair's entry edge, alpha_m = the widening, t_d is 0.455 and 4.3e-3 is left.)
/// (spikes/reflect-estimator-1/S3-IMAGE-REPORT.md: the crease's arms; s3/image-lobe/cut/: the share left in case (g).)
struct JahImageLobe
{
	bool ok;
	vec3 n;        // the plane's normal (toward the lamp)
	float hx;      // x's height over the plane
	vec3 y0;       // the exact mirror point
	vec3 T, B;     // the plane's frame: T the incidence's tangent, B = n x T
	float kc;      // K cos t: the slope per metre along T
	float kOverC;  // K / cos t: ... along B
	float a2;      // alpha'^2
	float c2;      // the cut's slope radius m_c, squared
	float keep;    // the lobe's mass inside it: c2 / ( a2 + c2 )
};
JahImageLobe jahImageLobeAt( JahImage m, vec3 x )
{
	JahImageLobe b;
	b.ok = false;
	b.n = vec3( 0.0, 0.0, 1.0 );
	b.hx = 0.0;
	b.y0 = x;
	b.T = vec3( 1.0, 0.0, 0.0 );
	b.B = vec3( 0.0, 1.0, 0.0 );
	b.kc = 1.0;
	b.kOverC = 1.0;
	b.a2 = 1.0;
	b.c2 = 0.0;
	b.keep = 1.0;
	const vec3 lp = jahImageLampPos( m );
	const vec3 nl = lp - m.c;
	const float twoH = sqrt( dot( nl, nl ) );
	if( !( twoH > 0.0 ) )
		return b;
	b.n = nl / twoH;
	const float hl = 0.5 * twoH;
	b.hx = dot( x - 0.5 * ( lp + m.c ), b.n );
	const vec3 toImage = m.c - x;
	const float D = sqrt( dot( toImage, toImage ) );
	if( !( b.hx > 0.0 ) || !( D > 0.0 ) )
		return b;
	const vec3 w0 = toImage / D;
	const float cosT = min( ( b.hx + hl ) / D, 1.0 );
	const float d1 = D * b.hx / ( b.hx + hl ), d2 = D * hl / ( b.hx + hl );
	b.y0 = x + w0 * d1;
	const float K = 0.5 * ( 1.0 / d1 + 1.0 / d2 );
	// the incidence's tangent (at normal incidence any frame: the map is isotropic there, cos t = 1)
	const vec3 tg = w0 + cosT * b.n;
	vec3 T0, B0;
	jahReflectFrame( b.n, T0, B0 );
	b.T = dot( tg, tg ) > 1e-8 ? tg * inversesqrt( dot( tg, tg ) ) : T0;
	b.B = cross( b.n, b.T );
	b.kc = K * cosT;
	b.kOverC = K / cosT;
	const float ks = m.lobeK * asin( min( m.r / d2, 1.0 ) );
	b.a2 = min( m.alphaM * m.alphaM + ks * ks, 1.0 );
	const float mc = 0.5 * m.cut / d2;
	b.c2 = mc * mc;
	b.keep = b.c2 / ( b.a2 + b.c2 );
	b.ok = b.a2 > 0.0 && b.c2 > 0.0 && b.keep > 0.0 && b.kc > 0.0 && b.kOverC < 3.0e38;
	return b;
}
/// ...the cut's cone: L from x within the sphere of radius K r about image i (its centre words 0-2, K r word 10)
bool jahImageCutHolds( uint i, vec3 x, vec3 L )
{
	JahHitTableRef T = JahHitTableRef( JAH_HIT_TABLE );
	const uint b = T.u[5] + i * kJahEmitterWords;
	const vec3 toC = uintBitsToFloat( uvec3( T.u[b], T.u[b + 1u], T.u[b + 2u] ) ) - x;
	const float rc = uintBitsToFloat( T.u[b + 10u] );
	const float d = dot( L, toC );
	return d > 0.0 && d * d >= dot( toC, toC ) - rc * rc;
}
/// ...its draw from x (u the slope's two uniforms, [0, 1)): the truncated inverse, u.x over the mass kept
vec3 jahImageLobeDraw( JahImageLobe b, vec3 x, vec2 u )
{
	const float ux = u.x * b.keep;
	const float rho = sqrt( b.a2 * ux / max( 1.0 - ux, 1e-7 ) );
	const float phi = 6.2831853 * u.y;
	const vec3 y = b.y0 + ( rho * cos( phi ) / b.kc ) * b.T + ( rho * sin( phi ) / b.kOverC ) * b.B;
	return normalize( y - x );
}
/// ...and its density at L (solid angle at x) inside the cut's disc, renormalised by the mass kept; 0 where L does not
/// meet the plane or leaves the disc (the cut's cone is jahImageCutHolds', read beside it at every call)
float jahImageLobePdf( JahImageLobe b, vec3 x, vec3 L )
{
	const float den = -dot( L, b.n );
	if( !b.ok || !( den > 0.0 ) )
		return 0.0;
	const float t = b.hx / den;
	if( !( t < 3.0e38 ) )
		return 0.0;
	const vec3 dy = x + L * t - b.y0;
	const float m1 = dot( dy, b.T ) * b.kc, m2 = dot( dy, b.B ) * b.kOverC;
	const float s2 = m1 * m1 + m2 * m2;
	if( !( s2 <= b.c2 ) )
		return 0.0;
	const float q = 1.0 + s2 / b.a2;
	const float tq = t / q;   // (t / q, never t^2 / q^2: the grazing tail overflows neither)
	return b.kc * b.kOverC * tq * tq / ( 3.14159265 * b.a2 * b.keep * den );
}
/// (Image k's component density at L is P( k ) p_k( L ), P( k ) = lmax_k Omega_k / W its pick's share: every pick and
/// every BRDF side reads it as share x jahImageLobePdf where jahImageCutHolds (the cut: the cone first), the lobe built
/// once per pick for its draw and its density and LOCAL to it - a lobe kept in the pick across C2's trace measured
/// +2.09 ms of the reflection's trace against +0.59 (live state, not arithmetic: spikes/reflect-estimator-1/
/// S3-IMAGE-REPORT.md).)
struct JahImagePick
{
	bool ok;
	float W;      // sum over the counting images of lmax Omega
	uint index;   // the chosen image's table index
	vec3 L;
	float pdf;    // its component's density at L: P( k ) p_k( L )
};
JahImagePick jahImagePick( vec3 x, vec3 g, vec3 u )
{
	JahImagePick o;
	o.ok = false;
	o.W = 0.0;
	o.index = 0u;
	o.L = g;
	o.pdf = 0.0;
	const uint n = jahEmitterCount();
	for( uint i = 0u; i < n; ++i )
	{
		JahHitTableRef T = JahHitTableRef( JAH_HIT_TABLE );
		if( T.u[T.u[5] + i * kJahEmitterWords + 7u] != kJahImageSlot )
			continue;
		const JahImage m = jahImageAt( i );
		JahEmitter e;
		e.c = m.c;
		e.r = m.r;
		const JahEmitterCone k = jahEmitterConeFrom( e, x );
		if( jahImageCounts( m, k, x, g ) )
			o.W += m.lmax * k.omega;
	}
	if( !( o.W > 0.0 ) || !( o.W < 3.0e38 ) )
		return o;
	const float target = u.x * o.W;
	float acc = 0.0;
	bool picked = false, any = false;
	float share = 0.0;
	for( uint i = 0u; i < n && !picked; ++i )
	{
		JahHitTableRef T = JahHitTableRef( JAH_HIT_TABLE );
		if( T.u[T.u[5] + i * kJahEmitterWords + 7u] != kJahImageSlot )
			continue;
		const JahImage m = jahImageAt( i );
		JahEmitter e;
		e.c = m.c;
		e.r = m.r;
		const JahEmitterCone k = jahEmitterConeFrom( e, x );
		if( !jahImageCounts( m, k, x, g ) )
			continue;
		acc += m.lmax * k.omega;
		share = m.lmax * k.omega / o.W;
		o.index = i;
		any = true;
		picked = target < acc;
	}
	if( !any )
		return o;
	const JahImageLobe b = jahImageLobeAt( jahImageAt( o.index ), x );
	o.L = jahImageLobeDraw( b, x, vec2( u.y, u.z ) );
	o.pdf = jahImageCutHolds( o.index, x, o.L ) ? share * jahImageLobePdf( b, x, o.L ) : 0.0;
	o.ok = o.pdf > 0.0;
	return o;
}
/// ...image i's component density at a BRDF draw's direction Lb from x (P( i ) p_i( Lb ) where it counts and the cut
/// holds - the cut's cone tested FIRST - else 0); `W`
/// jahImagePick's at the same x.
float jahImagePdfAt( uint i, vec3 x, vec3 g, vec3 Lb, float W )
{
	if( !( W > 0.0 ) || !jahImageCutHolds( i, x, Lb ) )
		return 0.0;
	const JahImage m = jahImageAt( i );
	JahEmitter e;
	e.c = m.c;
	e.r = m.r;
	const JahEmitterCone k = jahEmitterConeFrom( e, x );
	return jahImageCounts( m, k, x, g ) ? ( m.lmax * k.omega / W ) * jahImageLobePdf( jahImageLobeAt( m, x ), x, Lb ) : 0.0;
}

/// THE REFLECTION's PICK OVER EVERY KIND (REFLECT-ESTIMATOR-1 stage 3: stage 1 named a LAMP's IMAGE in a mirror, found by
/// the reflection's own BRDF draws, as worldB's walk noise and photon-glass's highlight). ONE draw among ALL the table's
/// targets - the emitters, the sky's portals and the lamps' images - with probability w / W, w = lmax Omega (an image's
/// lmax its weight word 4: the lamp's radiance, Omega its sphere's - the lamp's own mirrored, ruling 9 (b') - so w is the
/// irradiance it sends),
/// W the sum over every kind; one ray. A target COUNTS at x where its kind's gate says (an image by jahImageCounts - x on
/// the lamp's side of its mirror - every other by jahEmitterGate) AND ITS CONE MEETS THE PIXEL's LOBE CONE
/// (jahLobeMeets: ruling 9, the ray only where it can answer - a pixel whose lobe meets no target draws nothing and traces
/// nothing, W 0). EACH KIND ESTIMATES ITS OWN COMPONENT of the light along a direction by the balance heuristic against
/// the BRDF draw:
///   the emitters  the first surface's emission (jahNeeEmission),  p_E( L ) = the sum of lmax over the counting emitters
///                 whose set holds L, over W;
///   the portals   the sky an escaped ray reads,                    p_P( L ) = the same sum over the portals, over W;
///   image k       its lamp's lobe at its mirror's hit (jahCardLampLobe), P( k ) p_k( L ) where it counts - drawn by the
///                 glint's own lobe (jahImageLobeAt), its own component's alone (jahReflectImagePdfAt), as C2's image draw.
/// Each component's density is P( its kind's targets ) x their sets' (an image's its lobe's), so each pair - the BRDF
/// draw and the pick's draws of that kind - is the balance heuristic of that component alone; the shared W is the pick's
/// only coupling. A target
/// the gate leaves out has density 0 on BOTH strategies (one gate, read by both): the BRDF draw keeps its light whole.
/// pdfB / pdfBSky: the BRDF direction Lb's emitter and portal densities (an image's is read at the BRDF draw's hit, which
/// names the mirror: jahReflectImagePdfAt with this W); pdfL: the chosen target's own component's density at L; slot its
/// slot word, index its table index. R the pixel's mirror direction, alpha its lobe's GGX alpha.
/// THE LOBE CONE: about R, holding all but kJahLobeTail of the lobe's normals - GGX's normal mass past a half-vector angle
/// theta is alpha^2 / ( alpha^2 + tan^2 theta ) (the gate's note above), so tan theta = alpha sqrt( 1 / tail - 1 ), and the
/// reflected direction turns twice the half-vector's angle; a target's cone meets it where the angle between R and its
/// axis is at most the two half-angles' sum. UNBIASED because ONE gate is read by both strategies: outside it the NEE's
/// density is 0 and the BRDF draw keeps its weight 1. (The tail outside is the BRDF draw's alone: a variance step at the cone's
/// edge, never a bias.)
const float kJahLobeTail = 0.01;
bool jahLobeMeets( JahEmitterCone k, vec3 R, float alpha )
{
	if( k.inside )
		return true;
	const float lobe = 2.0 * atan( max( alpha, 1e-6 ) * sqrt( 1.0 / kJahLobeTail - 1.0 ) );
	const float target = acos( clamp( k.cosMax, -1.0, 1.0 ) );
	return acos( clamp( dot( R, k.axis ), -1.0, 1.0 ) ) <= lobe + target;
}
struct JahTarget
{
	bool counts;
	float lmax;
	JahEmitterCone k;
	uint slot;
};
JahTarget jahTargetAt( uint i, vec3 x, vec3 g, vec3 R, float alpha )
{
	const JahEmitter e = jahEmitterAt( i, false );
	JahTarget t;
	t.k = jahEmitterConeFrom( e, x );
	t.slot = e.slot;
	t.lmax = e.lmax;
	t.counts = e.lmax > 0.0 && jahEmitterGate( t.k, g, g, 0.0 );
	if( e.slot == kJahImageSlot )
	{
		const JahImage m = jahImageAt( i );
		t.lmax = m.lmax;
		t.counts = jahImageCounts( m, t.k, x, g );
	}
	t.counts = t.counts && jahLobeMeets( t.k, R, alpha );
	return t;
}
/// ...the sum of lmax over the counting targets of `slot`'s kind (an emitter's or a portal's) whose set holds L
float jahReflectKindSum( vec3 x, vec3 g, vec3 R, float alpha, vec3 L, uint slot )
{
	float sum = 0.0;
	const uint n = jahEmitterCount();
	for( uint i = 0u; i < n; ++i )
	{
		const JahTarget t = jahTargetAt( i, x, g, R, alpha );
		if( t.counts && t.slot != kJahImageSlot && ( t.slot == kJahPortalSlot ) == ( slot == kJahPortalSlot ) &&
			jahEmitterConeHolds( t.k, g, L ) )
			sum += t.lmax;
	}
	return sum;
}
/// ...image i's component density at a BRDF draw's direction Lb (P( i ) p_i( Lb ), P( i ) = lmax_i Omega_i / W, where it
/// counts - the lobe gate and the cut included - else 0: the pick's own density); `W` jahReflectNeePick's at the same x
float jahReflectImagePdfAt( uint i, vec3 x, vec3 g, vec3 R, float alpha, vec3 Lb, float W )
{
	if( !( W > 0.0 ) || !jahImageCutHolds( i, x, Lb ) )
		return 0.0;
	const JahTarget t = jahTargetAt( i, x, g, R, alpha );
	return t.counts ? ( t.lmax * t.k.omega / W ) * jahImageLobePdf( jahImageLobeAt( jahImageAt( i ), x ), x, Lb ) : 0.0;
}
JahNeePick jahReflectNeePick( vec3 x, vec3 g, vec3 R, float alpha, vec3 Lb, vec3 u )
{
	JahNeePick o;
	o.ok = false;
	o.W = 0.0;
	o.pdfB = 0.0;
	o.pdfBSky = 0.0;
	o.L = g;
	o.pdfL = 0.0;
	o.slot = 0xFFFFFFFFu;
	o.index = 0u;
	const uint n = jahEmitterCount();
	// (1) W over every kind, and the BRDF direction's emitter and portal sums
	float sumE = 0.0, sumP = 0.0;
	for( uint i = 0u; i < n; ++i )
	{
		const JahTarget t = jahTargetAt( i, x, g, R, alpha );
		if( !t.counts )
			continue;
		o.W += t.lmax * t.k.omega;
		if( t.slot != kJahImageSlot && jahEmitterConeHolds( t.k, g, Lb ) )
		{
			if( t.slot == kJahPortalSlot )
				sumP += t.lmax;
			else
				sumE += t.lmax;
		}
	}
	if( !( o.W > 0.0 ) || !( o.W < 3.0e38 ) )
		return o;
	o.pdfB = sumE / o.W;
	o.pdfBSky = sumP / o.W;
	// (2) THE PICK, and its draw (the last counting target takes the remainder: a sum's rounding never leaves it empty)
	const float target = u.x * o.W;
	float acc = 0.0, chosenLmax = 0.0;
	bool picked = false, any = false;
	JahEmitterCone chosen;
	for( uint i = 0u; i < n && !picked; ++i )
	{
		const JahTarget t = jahTargetAt( i, x, g, R, alpha );
		if( !t.counts )
			continue;
		acc += t.lmax * t.k.omega;
		chosen = t.k;
		chosenLmax = t.lmax;
		o.slot = t.slot;
		o.index = i;
		any = true;
		picked = target < acc;
	}
	if( !any )
		return o;
	// (3) THE DRAW AND THE CHOSEN KIND's OWN DENSITY at L: an image's by the glint's own lobe (built once for both), an
	// emitter's or a portal's uniform in its cone around its axis (by solid angle: the light's own shape) or in the
	// hemisphere above g, its density over every counting target of its kind whose set holds L
	if( o.slot == kJahImageSlot )
	{
		const JahImageLobe b = jahImageLobeAt( jahImageAt( o.index ), x );
		o.L = jahImageLobeDraw( b, x, vec2( u.y, u.z ) );
		o.pdfL = jahImageCutHolds( o.index, x, o.L ) ? ( chosenLmax * chosen.omega / o.W ) * jahImageLobePdf( b, x, o.L )
													 : 0.0;
	}
	else
	{
		const vec3 axis = chosen.inside ? g : chosen.axis;
		const float cosMax = chosen.inside ? 0.0 : chosen.cosMax;
		vec3 T, B;
		jahReflectFrame( axis, T, B );
		o.L = jahConeDraw( axis, T, B, cosMax, u.y, u.z );
		o.pdfL = jahReflectKindSum( x, g, R, alpha, o.L, o.slot ) / o.W;
	}
	o.ok = o.pdfL > 0.0;
	return o;
}

/// THE NEE's THREE DRAWS (the pick, the direction's two), keyed on the sample's seed pixel and index like the lobe's draw
/// (jah_reflect_draw.glsl): the rest stays deterministic (its sample index is the sequence's only input).
vec3 jahNeeSample3( ivec2 pix, uint frame )
{
	const uint h0 = jahReflectPcg( uint( pix.x ) * 2246822519u + uint( pix.y ) * 3266489917u + frame * 668265263u +
								   0x3C6EF372u );
	const uint h1 = jahReflectPcg( h0 ^ 0xA54FF53Au );
	return vec3( float( h0 & 0xFFFFFFu ) * ( 1.0 / 16777216.0 ), float( h1 & 0xFFFFu ) / 65536.0,
				 float( h1 >> 16u ) / 65536.0 );
}

#endif   // JAH_RQ_EMITTERS_GLSL
