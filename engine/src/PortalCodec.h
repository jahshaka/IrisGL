#pragma once
// THE SIDE-SHARE WORD's FACING (REFLECT-ESTIMATOR-1 stage 0a) - the one decode of the half the voxel sides' gather wrote.
//
// rq_voxel_sides.comp writes one word a cascade-0 voxel (GiVoxelSideShares): bits 0-7 the largest half's escape share,
// 8-15 the halves' coverage-weighted mean, bit 16 written, and bits 17-19 THE HALF q whose share is the largest (0-5; a
// tie takes the first). A half q = h x 3 + a looks along axis a = q % 3, +a for h = q / 3 = 0 and -a for h 1
// (jah_voxel_halves.glsl). scanPortals (OgreRayQuery.cpp) walks from a rim voxel along that facing to the rim across the
// opening. engine.portal_codec reads the writer's shift and mask and the halves' convention from the shader text BY
// EXPRESSION (the FeedbackRestLaw.h pattern), so a moved writer reds the row. No Ogre here: pure functions.
#include <cstdint>

namespace jahshaka::engine::detail::portalcodec {

constexpr uint32_t kHalfShift = 17u;   // the half's bits: 17-19
constexpr uint32_t kHalfMask = 7u;

/// A half's facing: its axis (0 x, 1 y, 2 z) and its sign along it (+1 or -1).
struct Facing {
    int axis = 0;
    int sign = 1;
};

/// The half q a word carries (the writer's 0-5).
inline uint32_t halfOf(uint32_t word) { return (word >> kHalfShift) & kHalfMask; }

/// The facing of the half a word carries: axis q % 3, +1 for q / 3 == 0, else -1.
inline Facing facingOf(uint32_t word)
{
    const uint32_t q = halfOf(word);
    return Facing{ int(q % 3u), q / 3u == 0u ? 1 : -1 };
}

}   // namespace jahshaka::engine::detail::portalcodec
