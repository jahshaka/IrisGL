#pragma once
// THE REST LAW OF THE VOXEL STORE (MATERIAL-SWAP-1 stage 0, ruling 1: THE BAND LAW (A)) — the stop, the resume and the
// write hold the shaders run, and the band they give, as pure functions (the HitListLaw.h pattern). No Ogre here.
//
// Units: q = a code, 1 % of a voxel half's own radiance (LightVctBounceInject_piece_cs.any's `code = 0.01 * ...`); a store
// step s = 2^(floor(log2 v) - 10) of the value v (that file's `step`), at most 2^-10 / 0.01 = 0.0977 q; r = a brick's
// contraction (measured, else its operator bound: the scene's largest lobe a').
//   THE STOP (PhotonBrickFeedback_cs.glsl, POST):     100 d r < 1 - r   - the series' tail d r / (1 - r) under 1 q.
//   THE RESUME (the same file):                       accum >= 1 - r    - the sources' moves' bound reaches (1 - r) q.
//   THE WRITE HOLD (LightVctBounceInject_piece_cs.any): h = max( 1, min( 0.5 / (1 - r), 0.8 code / step ) ) steps; the
//                                                      held map's fixed points lie within h / (1 - r) of x*.
// LAW: at rest every surface half x satisfies |x - x*(inputs)| <= B = 2 q + h / (1 - r); two histories that end at equal
// inputs differ by at most 2B per half. A picture's bar is derived from 2B through its reader, never an exact code.
// The constants below are the shaders' own: engine.feedback_rest_law (tests/engine/test_feedback_rest_law.cpp) reads
// both shader files and is red when an expression there differs from the one these constants spell.

namespace jahshaka::engine::detail::restlaw {

inline constexpr double kCodeOfValue = 0.01;        // a code: 1 % of the value (`code = 0.01 * ...`)
inline constexpr int    kStepLog2 = -10;            // a store step: 2^(floor(log2 v) - 10)
inline constexpr double kStopScale = 100.0;       // the stop: kStopScale d r < 1 - r (d in units of the value)
inline constexpr double kOrbitHalf = 0.5;           // the hold's orbit term: kOrbitHalf / (1 - r) steps
inline constexpr double kHoldCapCodes = 0.8;        // the hold's cap: kHoldCapCodes codes
inline constexpr double kStepCodes = 0.0009765625 / kCodeOfValue;   // the largest step in codes: 2^-10 / 0.01

/// The hold in store steps, without the code cap (it only lowers the hold): max(1, 0.5 / (1 - r)).
inline double holdSteps(double r) { const double o = kOrbitHalf / (1.0 - r); return o > 1.0 ? o : 1.0; }

/// The hold in codes, at the largest step a code holds (the bound): max(1 step, min(0.5 / (1 - r) steps, 0.8 q)).
inline double holdCodes(double r)
{
    const double o = kOrbitHalf / (1.0 - r) * kStepCodes;
    const double capped = o < kHoldCapCodes ? o : kHoldCapCodes;
    return capped > kStepCodes ? capped : kStepCodes;
}

/// B in codes: the stop's 1 q + the resume's 1 q + the hold's fixed-point reach h / (1 - r).
inline double bandCodes(double r) { return 2.0 + holdCodes(r) / (1.0 - r); }

}   // namespace jahshaka::engine::detail::restlaw
