// jah_ray_origin_line.glsl - WHERE A RAY OF THE NEW MODULE STARTS: on its own true line, never beside it. A start lifted along the
// normal (jah_ray_origin.glsl) moves the whole line: the picture in a mirror is off by the lift, and a sheet nearer than the lift
// is passed unseen.
//
// THE RULE: the line through the surface point P along the ray L is walked from BEHIND the surface, by the most the traced surface
// may lie from P; the ray begins where that line crosses P's OWN surface, and every face past it counts, front or back.
//   P's OWN SURFACE is the crossing nearest to P among the faces that are P's by their plane: their normal nearer to N than to a
//     square crease's other wall (45 degrees), and, one-sided, left from the back. NEAREST, never the first met: a sheet a few
//     millimetres under or over P's lies on the same walk (two two-sided sheets nearer than the drawn surface's bound). NAMED LIMIT:
//     a level drawn off level 0 by more than half the gap to such a sheet takes the sheet for its own.
//   A CREASE: P is only known to its own error, so it may lie behind the OTHER wall's face by as much. A one-sided face whose plane
//     passes P within that error, left from the back, is passed too: P was seen, so it stands in front of it. (A two-sided one has
//     no back to tell by.)
//   THE WAY OUT: a level drawn off level 0 may lie INSIDE the traced body, under a face that is none of P's by its plane (a corner cut
//     off a box stands 54.7 degrees from its three faces). If the first face ahead of P is a one-sided one's back, P stood inside what
//     that face closes, and the ray begins past it, whatever its angle; a front, or a two-sided face, met first ends the walk. It
//     stands in the place of P's own surface. HOW FAR AHEAD: a point buried d under a face of normal n is out after d / ( L.n ), and a
//     drawn facet a few errors high may turn by any angle inside its error, so its own cosine says nothing of n; the shading normal Ns
//     stands in for it: the drawn bound over min( L.N, L.Ns ). NAMED LIMITS: two-sided sheets have no back to tell by; a rise lower
//     than the drawn bound that the drawn level has lost is as far to cross as it is wide.
// Nothing of these on the walk (P past the edge of level 0): the ray begins at P.
// THE WALK is one query over a segment of both lengths, every triangle a candidate. It is NO trace call of the charge
// (JAH_RQ_COUNT_TRACES): it goes with the ray it starts, and its price with that ray's (a fifth more of the screen's trace, a
// sixth of the cards').
// No at-sign anywhere in this file (the house rule for every shared include).
#ifndef JAH_RAY_ORIGIN_LINE_GLSL
#define JAH_RAY_ORIGIN_LINE_GLSL

/// A ray's start: the query's origin on the true line, where along it the ray begins, and how far behind the surface point the
/// origin stands (what the reached distance is less by).
struct JahRayStart { vec3 origin; float tMin; float back; };

/// A ray that starts in free space.
JahRayStart jahRayStartAt( vec3 origin ) { return JahRayStart( origin, 0.0, 0.0 ); }

/// Which instances hold the point's own surface, by the instance's pane word: every one but a pane (a pass that draws panes says its own).
#ifndef JAH_RQ_LINE_OWN
#define JAH_RQ_LINE_OWN( word ) ( ( ( word ) & kJahPaneOn ) == 0u )
#define JAH_RQ_LINE_ONE_SIDED( slot ) ( ( jahHitFlags( slot ) & kJahHitGpuTwoSided ) == 0u )
#endif

/// THE WALK's LOOP over a query of JAH_RQ_FLAGS_NO_OPAQUE along `L`: in the floats `mine` the crossing of P's own surface (P stands at
/// `back`; within as much of it), or the way out of the body P lies in; in `crease` the last of the one-sided faces P is known to stand
/// in front of (`own`: P's error); each under 0 for none. `cut` as every loop's.
#define JAH_RQ_PROCEED_LINE( q, N, L, back, own, mine, crease, cut )                                                            \
	{                                                                                                                           \
	float jahLNearest_ = 3.0e38, jahLOut_ = 3.0e38, jahLIn_ = 3.0e38;                                                           \
	( mine ) = -1.0;                                                                                                            \
	( crease ) = -1.0;                                                                                                          \
	JAH_RQ_LOOP_BEGIN_( q, cut )                                                                                                \
		const uint jahLSlot_ = uint( jahRqCustomIndex( q, false ) );                                                            \
		vec3 jahLWound_;                                                                                                        \
		if( jahRqType( q, false ) != JAH_RQ_CANDIDATE_TRIANGLE || !JAH_RQ_LINE_OWN( uint( jahRqPaneWord( q, false ) ) ) ||      \
			!jahAlphaSolid( jahLSlot_, uint( jahRqInstanceId( q, false ) ), uint( jahRqGeometry( q, false ) ),                  \
							uint( jahRqPrimitive( q, false ) ), jahRqBary( q, false ) ) ||                                      \
			!jahHitWoundNormal( jahLSlot_, uint( jahRqGeometry( q, false ) ), uint( jahRqPrimitive( q, false ) ),               \
								jahRqObjectToWorld( q, false ), jahLWound_ ) )                                                  \
			continue;                                                                                                           \
		const float jahLT_ = jahRqT( q, false ), jahLLeaves_ = dot( jahLWound_, L ), jahLOff_ = abs( jahLT_ - ( back ) );       \
		const float jahLSame_ = dot( jahLWound_, N );                                                                           \
		const bool jahLOneSided_ = JAH_RQ_LINE_ONE_SIDED( jahLSlot_ );                                                          \
		const bool jahLBack_ = jahLOneSided_ && jahLLeaves_ > 0.0;                                                              \
		if( jahLT_ > ( back ) )                                                                                                 \
		{                                                                                                                       \
			jahLOut_ = jahLBack_ ? min( jahLOut_, jahLT_ ) : jahLOut_;                                                          \
			jahLIn_ = jahLBack_ ? jahLIn_ : min( jahLIn_, jahLT_ );                                                             \
		}                                                                                                                       \
		if( ( jahLOneSided_ && !jahLBack_ ) || jahLOff_ > ( back ) )                                                            \
			continue;                                                                                                           \
		if( ( jahLOneSided_ ? jahLSame_ : abs( jahLSame_ ) ) > 0.70710678 && jahLOff_ < jahLNearest_ )                          \
		{                                                                                                                       \
			jahLNearest_ = jahLOff_;                                                                                            \
			( mine ) = jahLT_;                                                                                                  \
		}                                                                                                                       \
		if( jahLOneSided_ && jahLOff_ * jahLLeaves_ <= ( own ) )                                                                \
			( crease ) = max( crease, jahLT_ );                                                                                 \
	JAH_RQ_LOOP_END_                                                                                                            \
	( mine ) = jahLOut_ < jahLIn_ ? jahLOut_ : ( mine );                                                                        \
	}

/// `P` the surface point, carried `carried` metres; `N` its surface's geometric normal, unit, on the side `L` leaves into;
/// `Ns` its shading normal (N itself where no other is known); `pointError` the point's own error beyond its float's;
/// `drawn` how far the drawn surface may lie from level 0.
JahRayStart jahRayLineStart( vec3 P, vec3 N, vec3 Ns, vec3 L, float carried, float pointError, float drawn, uint mask )
{
	const float rounding = jahRayFloatBound( P, carried ), own = rounding + max( pointError, 0.0 );
	const float mu = max( dot( L, N ), 1e-3 ), turned = dot( L, Ns ), bound = own + max( drawn, 0.0 ), back = bound / mu;
	// (under the shading normal's own horizon no light is asked for: the walk is the facet's)
	const float ahead = turned > 0.0 ? bound / min( mu, max( turned, 1e-3 ) ) : back;
	JahRayStart s = JahRayStart( P - L * back, back, back );
	JahRq q;
	bool cut;
	JAH_RQ_INIT( q, tlas, JAH_RQ_FLAGS_NO_OPAQUE, mask, s.origin, 0.0, L, back + ahead )
#ifdef JAH_RQ_COUNT_TRACES
	--jahRqTraces;
#endif
	float mine, crease;
	JAH_RQ_PROCEED_LINE( q, N, L, back, own, mine, crease, cut )
	const float at = max( mine, crease );
	if( !cut && at >= 0.0 )
		s.tMin = at + rounding / mu;
	return s;
}

/// The point a ray that leaves a HIT starts from: a hit lies on level 0 to its rounding, and that (`bound` more on a far copy) is all it
/// is lifted by.
vec3 jahHitOrigin( vec3 P, vec3 facing, float reached, float bound ) { return P + facing * ( jahRayFloatBound( P, reached ) + bound ); }

#endif   // JAH_RAY_ORIGIN_LINE_GLSL
