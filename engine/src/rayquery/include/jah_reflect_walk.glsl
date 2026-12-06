// THE SHOWN PIXEL's STEP (REDS-C8, the lead's rulings 17 and 19): the walk's one text - rq_reflect_walk.comp (the walk)
// and rq_slew_law.comp (rtreflect.slew_law's GPU half) include it.
// THE LAW: what is SHOWN moves by at most ONE DISPLAY CODE a frame in every channel, judged on the DISPLAYED COLOUR - the
// tonemap pass's own colour path (JahToneColour.glsl, the one text the display runs) and its encode (JahSrgb.glsl) at
// the exposure: a coloured pixel's channels are coupled there (the AP0/AP1 matrices, the red modifier, the
// desaturations), so a bound per channel on a grey's curve let a displayed channel move two codes (spikes/reds-c8/
// walk17/NOTES.md: (876,481) red 70 -> 72).
// THE STEP: the whole colour moves along the segment from the shown D toward the live T by the largest fraction s that
// the search (in log s) finds whose every displayed channel moves at most 1 - kWalkMargin codes from D's; the colour path is
// evaluated a FIXED kWalkEvaluations times (D, then T - the arrival - then a bisection of s), ONE call site, the loop's
// body. The result is a half rounded TOWARD D per channel (what the rgba16f store keeps, and never past the segment's
// point); a frame that would not move at all moves one half toward T in each channel that differs (never a stall).
// The requirements, the includer's: JAH_DENOISE_EXPOSURE (the exposure), JAH_TONE( i ) (vec4 i of the tonemap block:
// 0..6 the quad's jahImage0, jahImage1, jahFilm0, jahFilm1, jahWhite0..2 - OgreChain.cpp tonemapImageBlock - and 7.x =
// 1 where the chain tonemaps), jahHalfStored (jah_half_round.glsl), jahSrgbEncode (JahSrgb.glsl), jahToneColour
// (JahToneColour.glsl).
// NOT IN THE MEASURE (named): the bloom (its light is the neighbours' and it adds before the curve: the pixel's own
// operating point moves by it) and the dither (a fixed pattern that rounds the encoded value: a move of at most one
// code stays at most one 8-bit code); the exposure is last frame's measured one (the walk runs before this frame's).
#ifndef JAH_REFLECT_WALK_GLSL
#define JAH_REFLECT_WALK_GLSL

/// THE EVALUATIONS of the colour path a step takes: D, T, then 12 halvings of the fraction's LOG (s = 2^( -kWalkSpan (1 -
/// u) ), u bisected in [0, 1]): a far target (the white from a dark pixel, T / D ~ 1e5) needs an s of 1e-5, which a
/// linear bisection never reaches (measured: walks to 100 x stalled at one half a frame) - in log2 the 12 halvings
/// resolve s to 2^( 24 / 4096 ) = 0.4 % of itself.
const int kWalkEvaluations = 14;
const float kWalkSpan = 24.0;
/// THE MARGIN, derived: the search judges the UNROUNDED point; the store keeps it rounded toward D, by at most one half's
/// unit a channel (2^-11 of its value), and the colour path couples the channels - so a rounding can move a displayed
/// channel the other way by at most (the encode's and the film's steepest code slope against ln x, under 100 codes at
/// the default grade: rtreflect.slew_law's note) x (the largest absolute row sum of the AP1 -> sRGB matrix, 2.41; the
/// sRGB -> AP1 rows sum to 1 and the desaturations are convex) x 2^-11 = 0.118 codes. The step aims at 1 - 0.125.
const float kWalkMargin = 0.125;

/// THE HALF LATTICE the shown value is stored on (rgba16f: the composite and the held pixel), for 0 <= v <= 65504: the
/// largest half at or under v, the smallest at or over it, and a half's neighbours (+-one mantissa unit; 2^-24 among the
/// denormals).
float jahHalfUnder( float v )
{
	return v >= 6.1035156e-5 ? uintBitsToFloat( floatBitsToUint( v ) & 0xFFFFE000u ) : floor( v * 16777216.0 ) / 16777216.0;
}
float jahHalfNext( float h )
{
	return h >= 6.1035156e-5 ? uintBitsToFloat( floatBitsToUint( h ) + 0x2000u ) : h + 1.0 / 16777216.0;
}
float jahHalfPrev( float h )
{
	return h > 6.1035156e-5 ? uintBitsToFloat( floatBitsToUint( h ) - 0x2000u ) : max( h - 1.0 / 16777216.0, 0.0 );
}
float jahHalfOver( float v )
{
	const float h = jahHalfUnder( v );
	return h < v ? jahHalfNext( h ) : h;
}

/// THE DISPLAYED CODES (0..255, continuous) of a linear composite colour x at the picture's uv: the tonemap pass's colour
/// path at the exposure, then the encode; a chain with no tonemap encodes the clamped linear value.
vec3 jahWalkCodes( vec3 x, vec2 uv )
{
	const vec3 c = max( x, vec3( 0.0 ) ) * JAH_DENOISE_EXPOSURE;
	const vec3 graded = JAH_TONE( 7 ).x > 0.5
							? jahToneColour( c, uv, JAH_TONE( 0 ), JAH_TONE( 1 ), JAH_TONE( 2 ), JAH_TONE( 3 ), JAH_TONE( 4 ),
											 JAH_TONE( 5 ), JAH_TONE( 6 ) )
							: c;
	return 255.0 * jahSrgbEncode( graded );
}

/// ONE FRAME's STEP of the shown value D (a half: what the last frame stored) toward the live T (both >= 0 and finite).
vec3 jahWalkStep( vec3 D, vec3 Tin, vec2 uv )
{
	const vec3 T = clamp( Tin, vec3( 0.0 ), vec3( 65504.0 ) );
	const vec3 h = jahHalfStored( T );
	vec3 c0 = vec3( 0.0 );
	float lo = 0.0, hi = 1.0;
	bool arrives = false;
	for( int i = 0; i < kWalkEvaluations; ++i )
	{
		const float u = i == 0 ? 0.0 : ( i == 1 ? 1.0 : 0.5 * ( lo + hi ) );
		const float s = i == 0 ? 0.0 : exp2( kWalkSpan * ( u - 1.0 ) );
		const vec3 c = jahWalkCodes( i == 1 ? h : D + ( T - D ) * s, uv );   // (the colour path's one call site)
		const bool within = all( lessThanEqual( abs( c - c0 ), vec3( 1.0 - kWalkMargin ) ) );
		if( i == 0 )
			c0 = c;
		else if( i == 1 )
			arrives = within;
		else if( within )
			lo = u;
		else
			hi = u;
		if( arrives )
			break;
	}
	if( arrives )
		return h;
	const vec3 x = D + ( T - D ) * ( lo > 0.0 ? exp2( kWalkSpan * ( lo - 1.0 ) ) : 0.0 );
	vec3 r = D;
	for( int ch = 0; ch < 3; ++ch )
	{
		// (by constant selects: no local vector indexed by a non-constant)
		const float d = ch == 0 ? D.x : ( ch == 1 ? D.y : D.z );
		const float t = ch == 0 ? T.x : ( ch == 1 ? T.y : T.z );
		const float p = ch == 0 ? x.x : ( ch == 1 ? x.y : x.z );
		float e = t > d ? jahHalfUnder( p ) : ( t < d ? jahHalfOver( p ) : d );
		// (rounded toward D, never past it; a frame that would not move moves one half toward T)
		e = t > d ? max( e, d ) : min( e, d );
		r = vec3( ch == 0 ? e : r.x, ch == 1 ? e : r.y, ch == 2 ? e : r.z );
	}
	if( all( equal( r, D ) ) )
		for( int ch = 0; ch < 3; ++ch )
		{
			const float d = ch == 0 ? D.x : ( ch == 1 ? D.y : D.z );
			const float hh = ch == 0 ? h.x : ( ch == 1 ? h.y : h.z );
			const float e = hh > d ? min( jahHalfNext( d ), hh ) : ( hh < d ? max( jahHalfPrev( d ), hh ) : d );
			r = vec3( ch == 0 ? e : r.x, ch == 1 ? e : r.y, ch == 2 ? e : r.z );
		}
	return r;
}

#endif   // JAH_REFLECT_WALK_GLSL
