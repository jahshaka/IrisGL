#pragma once
// THE LEVEL's BOUND OF A CASCADE's CACHE RAYS (GATHER-TRUTH-1 stage 6) - a pure host function, no device, no Ogre
// (its CPU row: engine.cascade_level_bound, tests/engine/test_cascade_level_bound.cpp).
//
// A voxel side's stored point averages the surface its CASCADE VOXELISED: with the cascade voxel LOD on, each instance at
// the coarsest baked level whose stored bound is under allowedWorldError( kCascadeLodCellFraction, cell, scale ) (the
// level rule, PhotonComponent::cascadeGatherInputs) - a world deviation under kCascadeLodCellFraction x cell. Its rays
// trace every mesh's LEVEL 0 (the near copies: jah_ray_origin.glsl's head; Mesh.h's ray mask), so the drawn level may lie
// off the traced one by that bound grown by the bake's drift law (rayOriginLevelLift: kLevelDriftOverBound x the stored
// error). With the LOD off the cascade voxelises level 0 itself: the bound is 0. Never the cell: the lift beyond this
// bound is the point's own (its position quantum and its distance behind its own surface, rq_voxel_sides.comp).
#include "jahshaka/engine/Mesh.h"

namespace jahshaka::engine::detail {

/// The level rule's tolerance for a cascade, in its cells (1/256: PhotonGi.cpp's account of what the proxy may move).
constexpr float kCascadeLodCellFraction = 1.0f / 256.0f;

/// The bound, metres, of the voxelised level against level 0 for a cascade of cell `cellMetres`.
inline float cascadeLevelBound(float cellMetres, bool voxelLod) {
    if (!voxelLod || !(cellMetres > 0.0f)) return 0.0f;
    return rayOriginLevelLift(kCascadeLodCellFraction * cellMetres);
}

}   // namespace jahshaka::engine::detail
