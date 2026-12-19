#pragma once
// THE FRAME RING's SLOT LAW (decision 14.7; PHOTON-S1 d, the lead's ruling of 2026-12-19): a table the host writes in
// place (the ray tier's hit table, its material table) keeps a ring of buffers, one PUBLISHED - the slot a job binds
// when it records. A frame in flight reads the slot that was published when its job RECORDED, so the host may rewrite a
// slot only when no frame still in flight bound it: its LAST BINDER u retired, now - u >= framesInFlight (the pin's own
// law for what a frame freed, OgreVulkanVaoManager.cpp flushGpuDelayedBlocks).
// THE LAW (tests/engine/test_frame_ring.cpp, engine.frame_ring):
//   (1) A BIND STAMPS: every job that binds the published slot stamps it with the frame it binds in (bound(now)) - a
//       job recorded EARLY in a frame (before that frame's publish: the GI step's voxel-side gathers, OgreEngine.cpp's
//       updateGi and applyPendingGiDeferrable before updateRayQuery) binds the slot the publish is about to leave.
//   (2) A PUBLISH NEVER LOWERS A STAMP: the leaving slot keeps its own (the last frame that bound it, this one when an
//       early job did) - the stamp "this frame - 1" a publish used to give it let the host rewrite, framesInFlight - 1
//       frames later, a slot a frame still in flight read.
//   (3) A WRITE TAKES A SLOT no frame in flight can read (pick), else none (-1: the caller takes a fresh buffer and
//       retires the old one behind the fence).
// Pure: the frame counter is Ogre's VaoManager frame count, unsigned (the gap is right across a wrap while it is small);
// a stamp of 0 is "never bound".

#include <cstdint>

namespace jahshaka::engine::detail {

template <unsigned N> struct FrameRingSlots {
    uint32_t until[N] = {};   ///< per slot: the last frame that bound it (0: never)
    int published = -1;       ///< the slot a job binds now (-1: none yet)

    /// Law 1: a job bound the published slot in frame `now`.
    void bound(uint32_t now) {
        if (published >= 0) until[published] = now;
    }
    /// Law 3: a slot the host may write at `now` (never the published one), -1 when every other is still read.
    int pick(uint32_t now, uint32_t framesInFlight) const {
        for (unsigned r = 0; r < N; ++r)
            if (int(r) != published && (until[r] == 0u || now - until[r] >= framesInFlight)) return int(r);
        return -1;
    }
    /// Law 2: `slot` is published from `now` on (this frame's jobs after the publish bind it); the leaving slot keeps
    /// its stamp.
    void publish(int slot, uint32_t now) {
        published = slot;
        until[slot] = now;
    }
    void reset() {
        for (unsigned r = 0; r < N; ++r) until[r] = 0u;
        published = -1;
    }
};

}   // namespace jahshaka::engine::detail
