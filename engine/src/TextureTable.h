#pragma once
// THE SCENE TEXTURE TABLE's LOGICAL IDS (PHOTON-S1 b; SPECS/PHOTON_S1_DESIGN.md ruling 1). A ray reads a material's maps
// from OGRE's OWN POOLS: Ogre packs textures of one size, format and mip count into one Type2DArray (a pool; its master
// texture) and gives each texture a slice of it (TextureGpu::getInternalSliceStart). A table row names a map by the pair
// (LOGICAL array id, slice) - never by a Vulkan descriptor index: the id -> descriptor map is the backend's (the ray
// tier's bindless set today; WebGPU's packer later, behind the same ids).
//
// THE LAWS (tests/engine/test_texture_table.cpp, engine.texture_table):
//   (1) ONE ID A POOL: every texture of one pool answers the pool's id, each with its own slice (Ogre's).
//   (2) THE HOLD: a pool's destruction frees its id, but the id is NOT handed to another pool while a frame in flight can
//       still read it - a frame recorded before the release may bind a set or a row that names it. Freed at frame F, it is
//       reusable at frame G when G - F >= framesInFlight: the pin's own law for what a frame freed
//       (OgreVulkanVaoManager.cpp flushGpuDelayedBlocks, `( frameCount - frameIdx ) >= mDynamicBufferMultiplier`).
//       Unsigned arithmetic: the frame counter wraps, the elapsed count is right while the gap is small.
//   (3) REUSE: a new pool takes the SMALLEST id whose hold has passed (the set stays dense), else the next new id.
//   (4) THE SET's BOUND: the backend's set holds ids [0, bound) (the ray tier's, the lead's ruling for PHOTON-S1 b: a
//       variable-count binding's layout has a fixed upper bound); an id at or past it is NOT IN THE SET - a reader treats
//       it as not resident - and the live ids out of the set are COUNTED (RayQueryStatus::textureArraysOutOfSet).
//   (5) THE GENERATION moves on every create and destroy: the backend rebuilds its set when it moved.
// Ogre's pools never grow at this pin (OgreTextureGpuManager.cpp `TODO_grow_pool`): a full pool means a new pool, so a
// growth is a create. No Ogre or Vulkan type here: a pool is its master's address (TextureTable, OgreTextureTable.cpp,
// feeds it from Ogre's TextureGpuManagerListener). Not thread-safe: Ogre's texture manager and the ray tier run on the
// thread that records the frame.

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace jahshaka::engine::detail {

/// No array: a map with no pool (not resident, not pooled) or a pool the table does not hold.
constexpr uint32_t kNoTextureArray = 0xFFFFFFFFu;

/// A material map's place: its pool's LOGICAL array id and its slice in that pool.
struct TextureRef {
    uint32_t arrayId = kNoTextureArray;
    uint32_t slice = 0u;
};

class TextureTableIds {
public:
    explicit TextureTableIds(uint32_t framesInFlight) : mFramesInFlight(framesInFlight) {}

    /// A pool appeared at `frame`: its id (law 3). A pool already held keeps its id.
    uint32_t poolCreated(const void *pool, uint32_t frame) {
        const auto known = mIdOf.find(pool);
        if (known != mIdOf.end()) return known->second;
        uint32_t id = kNoTextureArray;
        for (uint32_t i = 0; i < uint32_t(mPoolAt.size()); ++i)
            if (!mPoolAt[i] && uint32_t(frame - mFreedAt[i]) >= mFramesInFlight) { id = i; break; }
        if (id == kNoTextureArray) {
            id = uint32_t(mPoolAt.size());
            mPoolAt.push_back(nullptr);
            mFreedAt.push_back(0u);
        }
        mPoolAt[id] = pool;
        mIdOf.emplace(pool, id);
        ++mGeneration;
        return id;
    }

    /// A pool went at `frame`: its id is held (law 2). A pool the table does not hold changes nothing.
    void poolDestroyed(const void *pool, uint32_t frame) {
        const auto it = mIdOf.find(pool);
        if (it == mIdOf.end()) return;
        const uint32_t id = it->second;
        mIdOf.erase(it);
        mPoolAt[id] = nullptr;
        mFreedAt[id] = frame;
        ++mGeneration;
    }

    /// The pool's id, kNoTextureArray when the table does not hold it.
    uint32_t idOf(const void *pool) const {
        const auto it = mIdOf.find(pool);
        return it == mIdOf.end() ? kNoTextureArray : it->second;
    }
    /// A map's pair: its pool's id and Ogre's slice (law 1); no array when the pool is not held.
    TextureRef refOf(const void *pool, uint32_t slice) const {
        TextureRef r;
        r.arrayId = idOf(pool);
        if (r.arrayId != kNoTextureArray) r.slice = slice;
        return r;
    }
    /// The pool holding `id` now (null: free, or held after its pool went).
    const void *poolAt(uint32_t id) const { return id < mPoolAt.size() ? mPoolAt[id] : nullptr; }
    /// Every id handed out so far: the ids [0, slotCount) a set can name.
    uint32_t slotCount() const { return uint32_t(mPoolAt.size()); }
    /// The pools the table holds now.
    uint32_t liveCount() const { return uint32_t(mIdOf.size()); }

    /// Law 4: the backend's set holds ids [0, bound).
    void setSetBound(uint32_t bound) { mBound = bound; }
    uint32_t setBound() const { return mBound; }
    bool inSet(uint32_t id) const { return id < mBound; }
    /// The live ids the set cannot hold (law 4's count).
    uint32_t outOfSetCount() const {
        uint32_t n = 0u;
        for (const auto &kv : mIdOf) n += inSet(kv.second) ? 0u : 1u;
        return n;
    }

    /// Law 5: moves on every create and destroy.
    uint64_t generation() const { return mGeneration; }

private:
    uint32_t mFramesInFlight;
    uint32_t mBound = kNoTextureArray;   // (no backend yet: every id is in)
    uint64_t mGeneration = 0u;
    std::vector<const void *> mPoolAt;   // per id: its pool; null once its pool went (held, then free)
    std::vector<uint32_t> mFreedAt;      // per id: the frame its pool went
    std::unordered_map<const void *, uint32_t> mIdOf;
};

}   // namespace jahshaka::engine::detail
