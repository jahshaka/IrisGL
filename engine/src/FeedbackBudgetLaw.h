#pragma once
// THE FEEDBACK'S BUDGET LAW (MATERIAL-SWAP-1 stage 3; GiQualityFacts::lightWorkFrames) — the frame's brick-pass count, each
// cascade's FLOOR, the chain's POOL and the AGE BOUND, as pure functions (the HitListLaw.h pattern). No Ogre here.
//
// A frame passes the chain's bricks over `share` frames: COUNT = ceil( chain / share ) brick-passes. Every cascade that runs
// takes its FLOOR first, half its own share of the count, ROUNDED UP: floor = max( 1, ceil( count b / ( 2 chain ) ) ), b its
// bricks; the POOL is the count less the floors. Both are spent OLDEST FIRST (PhotonBrickFeedback_cs.glsl fbAgeBin: the
// light frames a brick waited active since its listing) - the floor over its cascade, the pool over the chain - so THE AGE
// BOUND ceil( active / floor ) is how long the floor alone takes to pass a cascade's every active brick. LAWS
// (engine.feedback_budget_law): the floors fit the count; the count passes the chain in `share` frames; a cascade's floor
// alone passes its every active brick in its age bound, and the age bound is at most 2 x share (floor >= b / ( 2 share ):
// the ROUNDING UP is what holds it - rounded down, a 512-brick cascade at share 18 had floor 14 and a bound of 37 frames);
// the age's bins (64: an age of 63 and more ties, in index order) and its 8-bit word hold every bound at the tiers' share.
#include <cstdint>

namespace jahshaka::engine::detail::budgetlaw {

/// The age word's largest value (PhotonBrickFeedback_cs.glsl FB_AGE: word 0 bits 13-20, saturating) and the largest age
/// the bins order (fbAgeBin: older ties at 63).
inline constexpr std::uint32_t kAgeMax = 255u;
inline constexpr std::uint32_t kAgeBinMax = 63u;

/// The frame's brick-passes: the chain's bricks over `share` frames, rounded up (never the all-ones Jacobi door's value).
inline std::uint32_t countOf(unsigned long long chainBricks, unsigned share)
{
    const unsigned long long s = share ? share : 1u;
    const unsigned long long c = (chainBricks + s - 1u) / s;
    return std::uint32_t(c < 0xFFFFFFFEull ? c : 0xFFFFFFFEull);
}

/// A running cascade's floor: half its share of `count`, rounded up, at least one.
inline std::uint32_t floorOf(std::uint32_t count, unsigned long long bricks, unsigned long long chainBricks)
{
    if (!chainBricks) return 1u;
    const unsigned long long den = 2ull * chainBricks;
    const unsigned long long f = ((unsigned long long)count * bricks + den - 1u) / den;
    return std::uint32_t(f > 1ull ? f : 1ull);
}

/// The chain's pool: the count less the floors (none when the floors take it all).
inline std::uint32_t poolOf(std::uint32_t count, unsigned long long floorsSum)
{
    return floorsSum < count ? std::uint32_t(count - floorsSum) : 0u;
}

/// The age bound in light frames: ceil( active / floor ), at least one (a floor of 0, the Jacobi door: no bound - it
/// passes every brick a frame) - the frames the floor alone takes to pass `active` bricks oldest first.
inline std::uint32_t ageBound(std::uint32_t active, std::uint32_t floor)
{
    if (!floor) return 0xFFFFFFFFu;
    const std::uint32_t a = (active + floor - 1u) / floor;
    return a > 1u ? a : 1u;
}

}   // namespace jahshaka::engine::detail::budgetlaw
