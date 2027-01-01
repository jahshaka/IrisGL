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
// Nothing of P's own on the walk (P past the edge of level 0): the ray begins at P.
// THE WALK is one query over a segment of twice that length, every triangle a candidate. It is NO trace call of the charge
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
/// `back`), in `crease` the last of the one-sided faces P is known to stand in front of (`own`: P's error), each under 0 for none. `cut`
/// as every loop's.
#define JAH_RQ_PROCEED_LINE( q, N, L, back, own, mine, crease, cut )                                                            \
	{                                                                                                                           \
	float jahLNearest_ = 3.0e38;                                                                                                \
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
		if( jahLOneSided_ && !( jahLLeaves_ > 0.0 ) )                                                                           \
			continue;                                                                                                           \
		if( ( jahLOneSided_ ? jahLSame_ : abs( jahLSame_ ) ) > 0.70710678 && jahLOff_ < jahLNearest_ )                          \
		{                                                                                                                       \
			jahLNearest_ = jahLOff_;                                                                                            \
			( mine ) = jahLT_;                                                                                                  \
		}                                                                                                                       \
		if( jahLOneSided_ && jahLOff_ * jahLLeaves_ <= ( own ) )                                                                \
			( crease ) = max( crease, jahLT_ );                                                                                 \
	JAH_RQ_LOOP_END_                                                                                                            \
	}

/// `P` the surface point, carried `carried` metres; `N` its surface's geometric normal, unit, on the side `L` leaves into;
/// `pointError` the point's own error beyond its float's; `drawn` how far the drawn surface may lie from level 0.
JahRayStart jahRayLineStart( vec3 P, vec3 N, vec3 L, float carried, float pointError, float drawn, uint mask )
{
	const float rounding = jahRayFloatBound( P, carried ), own = rounding + max( pointError, 0.0 );
	const float mu = max( dot( L, N ), 1e-3 ), back = ( own + max( drawn, 0.0 ) ) / mu;
	JahRayStart s = JahRayStart( P - L * back, back, back );
	JahRq q;
	bool cut;
	JAH_RQ_INIT( q, tlas, JAH_RQ_FLAGS_NO_OPAQUE, mask, s.origin, 0.0, L, 2.0 * back )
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
