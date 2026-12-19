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
//   (4) THE SET's BOUND: the backend's set can hold ids [0, bound) (the ray tier's, the lead's ruling for PHOTON-S1 b: a
//       variable-count binding's layout has a fixed upper bound); the live ids at or past it are COUNTED
//       (RayQueryStatus::textureArraysOutOfSet).
//   (4') IN THE SET = WRITTEN IN THE SET THE READER BINDS (the lead's ruling for PHOTON-S1 c, from (b)'s final read): an
//       id is in the set only when the backend's LAST BUILT set wrote its descriptor (below that set's variable count, its
//       master given a view) and its pool still lives - never by `id < bound` alone. A pool created after the build (its
//       id past the built count, or a free id the build left unwritten), a master with no view and a destroyed pool are
//       NOT in the set; a reader's input guard refuses them (treats the map as not resident).
//   (5) THE GENERATION moves on every create and destroy: the backend rebuilds its set when it moved.
//   (6) A RESIDENCY MOVE of a held array (its images re-made or dropped) moves the generation too, and a lost one
//       leaves the set at once (the view the last build wrote is retired with its image): the next build writes the
//       array's new view, or leaves it unwritten while it has none (PHOTON-S1 d; (b)'s final read: a master with no
//       view at a build stayed out until another pool event).
// EVERY MATERIAL MAP HAS AN ID (the lead's ruling for PHOTON-S1 d): a texture outside Ogre's pools (Scene::createTexture's
// one-slice Type2DArray, a ManualTexture) is entered as its OWN array, slice 0, at its first material upload
// (TextureTable::enter) and leaves at its Deleted - the same id laws, its own address the key.
// A POOL NEVER GROWS IN PLACE at this pin: `TODO_grow_pool` (OgreTextureGpuManager.cpp) is an empty macro, and a master's
// resolution, slices, format and mips are set only before its first residency (_reserveSlotForTexture, reservePoolId) -
// a full pool means a new pool, so a growth is a create; an image re-made in place is (6). No Ogre or Vulkan type here:
// an array is its master's (or entered texture's) address (TextureTable, OgreTextureTable.cpp, feeds it from Ogre's
// TextureGpuManagerListener). Not thread-safe: Ogre's texture manager and the ray tier run on the thread that records
// the frame.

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
        if (id < mWritten.size()) mWritten[id] = 0u;   // law 4': a destroyed pool is no longer in the set
        ++mGeneration;
    }

    /// Law 6: a held pool's images were re-made (`resident`) or dropped; a pool the table does not hold changes nothing.
    void residencyMoved(const void *pool, bool resident) {
        const auto it = mIdOf.find(pool);
        if (it == mIdOf.end()) return;
        if (!resident && it->second < mWritten.size()) mWritten[it->second] = 0u;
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

    /// Law 4: the backend's set can hold ids [0, bound).
    void setSetBound(uint32_t bound) { mBound = bound; }
    uint32_t setBound() const { return mBound; }
    bool inBound(uint32_t id) const { return id < mBound; }
    /// The live ids the set cannot hold (law 4's count).
    uint32_t outOfSetCount() const {
        uint32_t n = 0u;
        for (const auto &kv : mIdOf) n += inBound(kv.second) ? 0u : 1u;
        return n;
    }
    /// Law 4': the backend built its set and wrote exactly the descriptors of `written` (each an id); the set before it
    /// is forgotten.
    void setBuilt(const std::vector<uint32_t> &written) {
        mWritten.assign(mPoolAt.size(), 0u);
        for (const uint32_t id : written)
            if (id < mWritten.size()) mWritten[id] = 1u;
    }
    /// Law 4': written in the set the reader binds (the last build) and its pool alive.
    bool inSet(uint32_t id) const { return id < mWritten.size() && mWritten[id] != 0u; }

    /// Law 5: moves on every create and destroy (and law 6: a residency move).
    uint64_t generation() const { return mGeneration; }

private:
    uint32_t mFramesInFlight;
    uint32_t mBound = kNoTextureArray;   // (no backend yet: every id is in)
    uint64_t mGeneration = 0u;
    std::vector<const void *> mPoolAt;   // per id: its pool; null once its pool went (held, then free)
    std::vector<uint32_t> mFreedAt;      // per id: the frame its pool went
    std::vector<uint8_t> mWritten;       // per id: 1 when the last built set wrote it and its pool lives (law 4')
    std::unordered_map<const void *, uint32_t> mIdOf;
};

}   // namespace jahshaka::engine::detail
