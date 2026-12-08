// THE STORE's DENSITY AT A HIT, ITS ARITHMETIC (FLAT-MIRROR-1 stage 5; the lead's ruling 2 (i): a hit whose footprint is
// under the store's texel is shaded by the DECODE - a resolution rule, never a material switch; spikes/flat-mirror-1/
// RULINGS.md 5: ONE rule for every caller, each with its OWN ray's footprint; the architect's decision of 2026-12-08,
// spikes/peers/architect/DECISION-decode-chance.md: THE RAMP IS A WEIGHT, never a coin).
// Pure: no binding, no buffer (jah_rq_hit_record.glsl includes it; its callers, rq_reflect.comp and rq_probe_gather.comp,
// hand it the footprint and the store's texel), so a CPU row compiles THIS text (engine.hit_decode_share,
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
