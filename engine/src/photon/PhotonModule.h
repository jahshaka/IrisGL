// PhotonModule.h - THE NEW PHOTON, a scene's side of it (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 2). While both
// modules exist it answers only where the arm photon.module is 1: each part it has built replaces the old one there.
#pragma once

namespace jahshaka {
namespace engine {
namespace detail {

class OgreEngine;

class PhotonModule {
public:
    /// Takes the arm's value, the one the next frame runs with: where the scene's light is built or refreshed, never in a per-frame path.
    void latch(const OgreEngine *engine);
    bool on() const { return mOn; }
    /// A frame of the module's light or of its cards' bounce was put off by a compute job still building: the frame drew
    /// without it, and the scene's published state says so (OgreScene::noteFrameCompleteness, "a compute dispatch deferred").
    void noteDeferred() { ++mDeferrals; }
    unsigned long long deferrals() const { return mDeferrals; }

private:
    bool mOn = false;
    unsigned long long mDeferrals = 0ull;
};

}   // namespace detail
}   // namespace engine
}   // namespace jahshaka
