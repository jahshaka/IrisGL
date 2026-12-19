#pragma once
// THE FRAME RING's SLOT LAW (decision 14.7; PHOTON-S1 d, the lead's rulings of 2026-12-19): a table the host writes in
// place (the ray tier's hit table, its material table) keeps a ring of buffers, one PUBLISHED - the slot a job binds
// when it records. A frame in flight reads the slot that was published when its job RECORDED, so the host may rewrite a
// slot only when no frame still in flight bound it: its LAST BINDER u retired, now - u >= framesInFlight (the pin's own
// law for what a frame freed, OgreVulkanVaoManager.cpp flushGpuDelayedBlocks).
// THE LAW (tests/engine/test_frame_ring.cpp, engine.frame_ring):
//   (1) A BIND STAMPS, THROUGH ONE DOOR: a job gets the published slot's ADDRESS only from bind(now), which stamps the
//       slot with the frame it binds in - no bind without the stamp (the ring holds the addresses; a reader never takes
//       one any other way). A job recorded EARLY in a frame (before that frame's publish: the GI step's voxel-side
//       gathers, OgreEngine.cpp's updateGi and applyPendingGiDeferrable before updateRayQuery) binds the slot the
//       publish is about to leave. A sync that finds nothing to write stamps nothing: it binds nothing.
//   (2) A PUBLISH NEVER LOWERS A STAMP: the leaving slot keeps its own (the last frame that bound it, this one when an
//       early job did) - the stamp "this frame - 1" a publish used to give it let the host rewrite, framesInFlight - 1
//       frames later, a slot a frame still in flight read.
//   (3) A WRITE TAKES A SLOT no frame in flight can read (pick), else none (-1: the caller takes a fresh buffer and
//       retires the old one behind the fence).
// THE SLOTS: framesInFlight + 1 (the lead's ruling for (d) piece 3; OgreRayQuery.cpp kTableRingSlots): with
// framesInFlight slots, a table turning every frame while an early job binds every frame finds every slot held (frames
// w-2..w bound three) and takes a fresh buffer and a whole-table copy mid-frame each frame - a stutter in a headset; the
// slot one more is free (its last bind, frame w-3, retired).
// Pure: the frame counter is Ogre's VaoManager frame count, unsigned (the gap is right across a wrap while it is small).

#include <cstdint>

namespace jahshaka::engine::detail {

template <unsigned N> class FrameRingSlots {
public:
    /// Law 1, THE ONE DOOR: a job binds the published slot in frame `now` - stamped - and gets its address (0: no
    /// table published).
    uint64_t bind(uint32_t now) {
        if (mPublished < 0) return 0u;
        mUntil[mPublished] = now;
        mStamped[mPublished] = true;
        return mAddress[mPublished];
    }
    /// Law 3: a slot the host may write at `now` (never the published one), -1 when every other is still read.
    int pick(uint32_t now, uint32_t framesInFlight) const {
        for (unsigned r = 0; r < N; ++r)
            if (int(r) != mPublished && (!mStamped[r] || now - mUntil[r] >= framesInFlight)) return int(r);
        return -1;
    }
    /// Law 2: `slot` (its buffer at `address`) is published from `now` on - this frame's jobs after the publish bind
    /// it; the leaving slot keeps its stamp.
    void publish(int slot, uint32_t now, uint64_t address) {
        mPublished = slot;
        mUntil[slot] = now;
        mStamped[slot] = true;
        mAddress[slot] = address;
    }
    /// No table from now on (a make failed): nothing is published; every stamp stays (a frame in flight may still read
    /// the slot it bound).
    void withdraw() { mPublished = -1; }
    /// The published slot for the HOST's own read of its mapped copy (never a bind: the GPU's address is bind()'s).
    int published() const { return mPublished; }
    /// Slot r's last bind (the row's oracle reads it; meaningful when stamped(r)).
    uint32_t until(unsigned r) const { return mUntil[r]; }
    bool stamped(unsigned r) const { return mStamped[r]; }
    void reset() {
        for (unsigned r = 0; r < N; ++r) {
            mUntil[r] = 0u;
            mStamped[r] = false;
            mAddress[r] = 0u;
        }
        mPublished = -1;
    }

private:
    uint32_t mUntil[N] = {};     ///< per slot: the last frame that bound it
    bool mStamped[N] = {};       ///< per slot: bound or published at least once (a frame-0 stamp is a stamp)
    uint64_t mAddress[N] = {};   ///< per slot: its buffer's device address at its publish
    int mPublished = -1;         ///< the slot a job binds now (-1: none)
};

}   // namespace jahshaka::engine::detail
