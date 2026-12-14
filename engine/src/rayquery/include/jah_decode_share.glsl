// THE STORE's DENSITY AT A HIT, ITS ARITHMETIC (FLAT-MIRROR-1 stage 5, carried by MIRROR-M2: SPECS/team/architect/
// DECISION-flat-mirror-decode.md ADDENDUM 3 point 2 - a hit whose footprint is under its card's texel is SHADED AT THE HIT,
// inside the trace, a resolution rule, never a material switch; THE RAMP IS A WEIGHT, never a coin: the architect's
// decision of 2026-12-08). Below, "the decode" is that shading at the hit (jah_rq_hit_radiance.glsl jahHitStoreRead).
// Pure: no binding, no buffer (jah_rq_hit_radiance.glsl includes it; jahHitStoreRead hands it the ray's footprint and
// the card's texel, jah_rq_card.glsl jahCardPickTexel), so a CPU row compiles THIS text (engine.hit_decode_share,
// tests/support/glsl_as_cpp.h). No Hlms directive mark in this file.
#ifndef JAH_DECODE_SHARE_GLSL
#define JAH_DECODE_SHARE_GLSL

/// THE DECODE's SHARE OF A HIT's ANSWER. The store is read TEXEL-EXACT (a card has no mips, jah_rq_card.glsl; a cascade's
/// hit reads its level 0): it is a picture of the surface at ONE resolution, its texel T. A ray whose footprint at the hit
/// is F reads that picture at the right resolution while T <= F - the texel no wider than the footprint, the store
/// resolves what the pixel resolves - and the decode (the surface shaded at the hit itself: every resolution) adds
/// nothing: share 0. ONE OCTAVE finer (F = T / 2) the pixel resolves detail the store's texel has averaged away: the
/// store is a whole level too coarse and the decode answers: share 1. Between the two the answer is THE TWO LEVELS'
/// BLEND, as a mip chain's trilinear read blends its two levels: the decode's share is the fractional level,
/// log2( T / F ), in [0, 1] - continuous (no step at either end: the owner's no-pop), the same at every caller, and taken
/// as a WEIGHT in the one sample (share x the decode + ( 1 - share ) x the store: never a coin, whose noise
/// share ( 1 - share ) ( D - S )^2 a sample the rest would pay as if it were the scene's - the architect's decision).
/// A store that did not answer (`texel` 0: the caller's record already) or a NaN or non-positive input: share 0.
float jahHitDecodeShare( float footprint, float texel )
{
	if( !( texel > 0.0 ) || !( footprint > 0.0 ) )
		return 0.0;
	return clamp( log2( texel / footprint ), 0.0, 1.0 );
}

#endif   // JAH_DECODE_SHARE_GLSL
