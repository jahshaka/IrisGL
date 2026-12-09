// THE RAY ORIGIN - ONE LAW FOR EVERY RAY THAT LEAVES A SURFACE (PHOTON-7 stage 6, READ_B finding 3). The C++ half is
// jahshaka/engine/Types.h (rayOriginDrawnFootprints, rayOriginLevelLift, kLevelDriftOverBound): the host turns the
// surface's LOD rule into the numbers this file spends, so no shader carries a constant of the law.
//
// Every ray traces each mesh's LEVEL 0 (Types.h, ONE RAY LEVEL PER MESH) while the surface it starts on is the one the
// VIEW DREW (Atom's cut, a stock item's level - the reflection, the gather's probes, the sun contact) or the one a CARD
// CAPTURED (the bake's level for its texel - the card sun). With tMin 0 and no back-face cull, a start inside level 0
// hits it at t ~ 0, so the origin is lifted along the drawn surface's GEOMETRIC normal (jah_geometric_normal.glsl:
// never a normal map's tilt, which shrinks the lift's geometric component) by
//     the POINT'S OWN ERROR   - its float bound (jahRayFloatBound: the unprojection's, or a ray-query hit's own
//                               position with the distance it was carried) plus what its reconstruction adds: a card
//                               texel's average and its depth layer's quantum; for a DEPTH-BUFFER point the depth's
//                               quantum through the inverse projection and the rasteriser's sub-pixel snap
//                               (jahDepthPointError, below)
//   + the SURFACE'S BOUND     - how far the drawn surface may lie from level 0, measured as the LOD rule measures it
//                               (0 for a ray leaving a hit ON level 0: it starts on the surface it traces).
// THE VIEW'S BOUND (jahViewDrawnBound) is the rule's own arithmetic: the host's footprint count (the tolerance x the
// LOD bias over one minus the view's switch band, times the bake's drift ratio) x one sample's footprint per metre of
// THIS EYE (|rayDown| / the full target's height: 2 / (proj11 x H), the strategy's sampleFootprintPerspective) x the
// point's EUCLIDEAN distance from the eye - the stock strategy and Atom's cut both judge an object at its bounding
// sphere's nearest distance, and no point of the object is nearer the eye than that. The FORWARD depth the old lift
// used is that distance x cos(off-axis angle): 1.31x short at a 16:9 45-degree frame's corner. Orthographic: no
// distance term (the rule's own ortho case); |rayDown| is the ortho window's height.
// No at-sign anywhere in this file (the house rule for every shared include).
#ifndef JAH_RAY_ORIGIN_GLSL
#define JAH_RAY_ORIGIN_GLSL

#include "jah_rq.glsl"
#include "jah_rq_finite.glsl"

/// The drawn surface's bound against level 0 at a VIEW's point: `drawnFootprints` (the host's
/// rayOriginDrawnFootprints, 0 under the rays.originCut control) at the point `world` the eye at `eyePos` drew, through
/// that eye's `rayDown` over a full target `height` pixels tall; `perspective` false = orthographic.
float jahViewDrawnBound( float drawnFootprints, vec3 world, vec3 eyePos, vec3 rayDown, float height, bool perspective )
{
	const float footprint = length( rayDown ) / max( height, 1.0 );
	return drawnFootprints * footprint * ( perspective ? length( world - eyePos ) : 1.0 );
}

/// THE DEPTH-REBUILT POINT'S OWN ERROR along its surface's normal (READ_B F5 finding (b); the lead's round-7 derivation):
/// a point rebuilt at pixel p from its stored depth `raw` (a 32-bit float, reverse or forward) at view distance `dist`
/// is off its surface by
///   (1) THE DEPTH'S QUANTUM. The stored value lies within kRayDepthUlps of the rasterised plane's (the quantum
///       jah_geometric_normal.glsl accepts as one plane's rounding); through the inverse projection that is
///       e = q x |d dist / d raw| of FORWARD distance - perspective dist = B / (raw - A), so dist^2 / |B|; orthographic
///       dist = |(raw - A) / B|, so 1 / |B| - which moves the point along its view ray `ray` (forward component 1,
///       perspective; the eye's forward, orthographic): e x |N . ray| off the surface.
///   (2) THE RASTERISER'S SUB-PIXEL SNAP. A vertex's framebuffer position is rounded to the device's
///       subPixelPrecisionBits, so the drawn triangle is the true one with each corner moved by up to `snapPx` pixels
///       (sqrt 2 x 2^-(bits + 1)); the depth a covered pixel stores is the true surface's at a screen point within snapPx
///       of the pixel (a convex combination of the corners' moves), and the rebuild puts it on the pixel's own ray at
///       that depth: a move IN THE IMAGE PLANE of snapPx x one pixel's world size there (`footprint`), whose normal
///       component is at most that x sqrt(1 - (N . fwd)^2).
/// The unprojection's own float bound is the caller's jahRayFloatBound. `snapPx` <= 0 = the term off (the arm
/// rays.originPoint 0: the float-only control).
const float kRayDepthUlps = 8.0;
float jahDepthPointError( float raw, float dist, float projB, bool perspective, vec3 ray, vec3 fwd, vec3 geomN,
						  float footprint, float snapPx )
{
	if( !( snapPx > 0.0 ) )
		return 0.0;
	const float ulp = exp2( floor( log2( max( abs( raw ), 1e-30 ) ) ) - 23.0 );
	const float b = max( abs( projB ), 1e-30 );
	const float e = kRayDepthUlps * ulp * ( perspective ? dist * dist / b : 1.0 / b );
	const float nf = dot( geomN, fwd );
	return e * abs( dot( geomN, ray ) ) + snapPx * footprint * sqrt( max( 1.0 - nf * nf, 0.0 ) );
}

/// THE ORIGIN: the point `surface` lifted along `geomN` (its surface's geometric normal, on the side the ray leaves
/// into) by its float bound (`carried` = the distance it was reconstructed along) plus `surfaceBound` (the point's
/// reconstruction beyond float + the surface's bound against level 0, metres). The caller traces from it with tMin 0.
/// ONE FORM, AT EVERY RAY (decided at the photon-7r merge on rtreflect.contact, gi.sun_contact_acne and
/// gi.card_lamp_shadow under both forms; spikes/photon-7/merge): the lift is ALONG THE NORMAL, never along the ray's own
/// segment (lift / cos: unbounded at grazing - a start past an occluder, an L9 path; measured worse on the contact's
/// edges and crease and the area light's card penumbra, and red on gi.area_contact). Its cases:
///   a DIRECTION (the sun, a reflection, a gather or a hit's ray): traced from the origin along it;
///   a POINT (a lamp, an area light's stratum - a finite distance): the ray AIMED FROM THE ORIGIN at the point, so the
///     segment tested ends on the light and the lift's parallax vanishes there (jah_area_strata.glsl's
///     jahAreaRayOrigin writes this case once more: that include is also an Hlms piece, which cannot include this file);
///   (stage 10 adds a VOXEL SIDE's rays as a third case of this function, never a second law).
vec3 jahRayOrigin( vec3 surface, vec3 geomN, float carried, float surfaceBound )
{
	return surface + geomN * ( jahRayFloatBound( surface, carried ) + surfaceBound );
}

/// THE VIEW's DRAWN-SURFACE TERM's inputs (jahViewDrawnBound's): the host's footprint count, the eye that drew the
/// point (per eye: a multiview pass's fragment takes its own eye), that eye's rayDown over the full target's height in
/// pixels, and the projection's kind.
struct JahViewDrawn
{
	float footprints;
	vec3 eyePos;
	vec3 rayDown;
	float height;
	bool perspective;
};

/// THE ORIGIN OF A VIEW RAY - EVERY RAY THAT STARTS ON A POINT THE VIEW DREW (GATHER-HANG-1 stage 3; the sun contact,
/// the reflection, the gather's probes and its integrate, the Forward+ lamp's ray and the glass escape's record): the
/// point lifted by its float bound, its own error beyond it (`pointError`: a depth-rebuilt point's jahDepthPointError, a
/// probe's placement error; 0 for a RASTERISED point, which lies on its drawn triangle to its float bound) and the drawn
/// surface's bound against level 0 (jahViewDrawnBound). Without the drawn term a ray from a large triangle hit that same
/// triangle at t ~ 1e-6: the ray-triangle test rounds at the triangle's scale, not the point's (the black specks in a
/// lamp's highlight: spikes/black-specks/DIAGNOSIS.md, lights.lamp_ray_origin). source.view_ray_origin holds that no view
/// ray's origin is built any other way.
vec3 jahViewRayOrigin( vec3 world, vec3 geomN, float carried, float pointError, JahViewDrawn d )
{
	return jahRayOrigin( world, geomN, carried,
						 pointError + jahViewDrawnBound( d.footprints, world, d.eyePos, d.rayDown, d.height, d.perspective ) );
}

/// THE START SEGMENT OF A VIEW's DIRECTION RAY (FLAT-MIRROR-1 stage 5b's form, MEASURED FIRST under the arm
/// rays.originSegment): the ray starts on its TRUE line - the point lifted by its float bound alone (jahRayOrigin with no
/// surface term) - and over its first (`bound` = the point's own error + the drawn surface's bound) / ( d . geomN ) only
/// FRONT faces are hits (jah_rq_alpha.glsl JAH_RQ_VIEW_START), ended by the ray's own length `tMax` (a ray along or under
/// the geometric plane: the whole ray). 0 = no segment.
float jahViewStartSegment( float bound, vec3 geomN, vec3 d, float tMax )
{
	const float c = dot( geomN, d );
	return bound < c * tMax ? bound / c : tMax;
}

#endif   // JAH_RAY_ORIGIN_GLSL

// THE BURIED ORIGIN (PHOTON-7 stage 10-3, the lead's ruling; L9: a surface with solid on its normal side receives no
// light) - defined where the includer asks for it (JAH_RAY_ORIGIN_BURIED) after its ray query, its hit table's wound
// normal (jahHitWoundNormal) and flags (jahHitFlags) are declared: this file is included before them, so the includer
// includes it once more for this part.
#if defined( JAH_RAY_ORIGIN_BURIED ) && !defined( JAH_RAY_ORIGIN_BURIED_DONE )
#define JAH_RAY_ORIGIN_BURIED_DONE
/// A CACHE's ORIGIN IS BURIED when the lift from its surface point `surface` to its origin `origin` (jahRayOrigin's,
/// along the unit `geomN`) CROSSES A FRONT FACE: the origin then lies behind a surface - inside a solid (a two-sided
/// cell's back side at a wall's corner, a contact face between two solids: the sealed box's corner cells read the
/// walls' sky-lit outside through their buried faces, gi.sealed_sky (3)) or past an occluder nearer than the lift
/// (the refresh's path 17). Its rays would start in the wrong place: the caller takes NO SAMPLE (it gathers nothing).
/// One ray over the segment (`mask` the caller's).
///   THE BACK-FACE RULE: the segment starts BEHIND the surface by the point's own error - its float bound plus
///     `pointError`, what its reconstruction adds (the caller's: a voxel side's stored position quantum, a card
///     texel's whole error - its captured level's drift from level 0 plus its depth quantum, the same r.rect.w its
///     origin takes) - so a face lying ON the point (within its error) is crossed; the point's OWN face is
///     crossed from behind, a back face, and is ignored: the segment goes on past it (every triangle on the segment is
///     looked at, JAH_RQ_PROCEED_FRONT - a closest-hit query stopped at the own face and never saw a front face a
///     fraction of a millimetre beyond it: rtreflect.contact (d), spikes/gt1/GT1-LAUNCH37.md (M2)). (Never a constant
///     length: the error is the point's.)
///   THIN GAPS: a surface facing this one across a gap WIDER than the lift is not crossed, so the origin samples; a
///     gap THINNER than the lift is crossed, so no sample - its rays would start beyond the facing surface.
///   WHO CALLS IT: every CACHE consumer - the voxel sides (rq_voxel_sides.comp) and the card gather
///     (rq_card_gather.comp), whose points are the store's (a voxel side's mean position at its cell's centre across,
///     a card texel's captured point). A VIEW reader never does: the surface it starts on is the one the view drew,
///     visible by definition, so never buried.
///   THE POINT's OWN SOLID (`own`, rule W's input: jahRayOriginInside): the instance slot of the back face on the
///     segment nearest the point - the face the point lies on; kJahRqNoSlot when the segment holds none.
bool jahRayOriginBuried( vec3 surface, vec3 geomN, vec3 origin, float pointError, uint mask, out uint own )
{
	const float behind = jahRayFloatBound( surface, 0.0 ) + max( pointError, 0.0 );
	const float lift = length( origin - surface );
	JahRq q;
	JAH_RQ_INIT( q, tlas, JAH_RQ_FLAGS_NO_OPAQUE, mask, surface - geomN * behind, 0.0, geomN, behind + lift );
	bool front = false, cut;
	JAH_RQ_PROCEED_FRONT( q, geomN, behind, own, front, cut )
	// a front face crossed; a cut ray answers as occluded (jah_rq_alpha.glsl THE BOUND): buried, no sample
	return front || cut;
}

/// A CACHE POINT's DISTANCE BEHIND ITS OWN SURFACE (s_h; GATHER-TRUTH-1 stage 6, the lead's ruling on
/// spikes/gt1/SH-DESIGN.md: design (A)): a voxel side's point is the COVERAGE-WEIGHTED MEAN of the surface its cell holds,
/// not a point on it - on a convex patch it lies behind the surface by the sag (about w^2 / ( 8 R )), at a corner or a
/// buried seam inside the solid. One ray from the point along its own normal over `reach` (the cell: the surface the
/// point averages lies in it): the FIRST face met, when it is a ONE-SIDED face seen from behind (its wound normal along
/// the ray - the face the point sits behind, or the solid's boundary it leaves by), is that distance; anything else is
/// 0 - a front face (free space in front of the point), a two-sided sheet (it bounds no solid: its far side is shaded,
/// never black, and the winding test counts it 0), nothing within the reach, or a cut traversal (the seam's bound: the
/// winding test judges the origin). Exact for the real triangles, no constant, never past the reach. Defined where the
/// includer asks (JAH_RAY_ORIGIN_BEHIND: it reads the hit record's two-sided flag).
#if defined( JAH_RAY_ORIGIN_BEHIND )
float jahRayOriginBehind( vec3 surface, vec3 geomN, float reach, uint mask )
{
	if( !( reach > 0.0 ) )
		return 0.0;
	JahRq q;
	JAH_RQ_INIT( q, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_NONE ), mask, surface, 0.0, geomN, reach );
	bool cut;
	JAH_RQ_PROCEED( q, cut )
	if( cut || jahRqType( q, true ) != JAH_RQ_HIT_TRIANGLE )
		return 0.0;
	const uint slot = uint( jahRqCustomIndex( q, true ) );
	if( ( jahHitFlags( slot ) & kJahHitGpuTwoSided ) != 0u )
		return 0.0;
	vec3 wound;
	const bool known = jahHitWoundNormal( slot, uint( jahRqGeometry( q, true ) ), uint( jahRqPrimitive( q, true ) ),
										  jahRqObjectToWorld( q, true ), wound );
	return known && dot( wound, geomN ) > 0.0 ? jahRqT( q, true ) : 0.0;
}
#endif

/// RULE W - A CACHE POINT INSIDE CLOSED GEOMETRY (GATHER-TRUTH-1 stage 1, the voxel sides' hidden half; stage 8 (f), the
/// lead's ruling on spikes/gt1/GT1-LAUNCH37.md: ONE rule for every store): no light reaches a point inside a solid. THE
/// TEST IS THE WINDING NUMBER along the line through the point `surface` on its own unit normal `geomN`: on each half-line
/// (+n, then -n) to the includer's reach (JAH_RAY_ORIGIN_INSIDE_REACH( o, d ): past every triangle of the world), every
/// triangle it crosses counted by its wound facing - a back face +1 (the ray leaves a solid), a front face -1 (it enters
/// one), a two-sided sheet 0 (it bounds none) - each candidate once (JAH_RQ_PROCEED_CROSSINGS). Through a union of closed
/// solids the count is the number of them the point lies in, however they overlap (the box's slabs: a point inside a
/// wall below the ceiling slab's overlap crosses that slab's underside, a front face, first - the closest hit's facing
/// alone misses it). INSIDE where BOTH half-lines count > 0: an open one-sided surface counts on one side of it only (the
/// floor under an open quad sees its back: +1 up, 0 down - visible, gi.feedback_closed_box.open). A cut traversal (the
/// seam's bound) judges nothing: not inside.
///   A POINT IS NEVER INSIDE THE SOLID ITS OWN FACE BOUNDS (the lead's ruling on spikes/gt1/GT1-LAUNCH38.md, option
///     one): "inside" is judged against the OTHER solids only - every crossing of the point's own instance slot `own`
///     (jahRayOriginBuried's: the slot of the face the point lies on), whichever face of it, counts nothing. A point a
///     fraction of a millimetre inside another solid it touches (a floor rising into a block's base: GT1-LAUNCH37.md
///     (M1)) counts the block alone: inside; a point on a closed slab under an open quad (gi.feedback_closed_box.open)
///     counts the quad alone, +1 up and 0 down: visible. With no own face (kJahRqNoSlot) every slot counts.
/// The caller's buried test runs first (its `own`): the lift's form and the winding's form of one law. Defined where the
/// includer asks (JAH_RAY_ORIGIN_INSIDE: it reads the instance flags, jah_rq_hit_flags.glsl, and names the reach).
#if defined( JAH_RAY_ORIGIN_INSIDE )
bool jahRayOriginInside( vec3 surface, vec3 geomN, uint own, uint mask )
{
	bool inside = true;
	for( int s = 0; s < 2 && inside; ++s )
	{
		const vec3 d = s == 0 ? geomN : -geomN;
		JahRq q;
		JAH_RQ_INIT( q, tlas, JAH_RQ_FLAGS_NO_OPAQUE, mask, surface, 0.0, d, JAH_RAY_ORIGIN_INSIDE_REACH( surface, d ) );
		int w = 0;
		bool cut;
		JAH_RQ_PROCEED_CROSSINGS( q, d, own, w, cut )
		inside = !cut && w > 0;
	}
	return inside;
}
#endif
#endif
