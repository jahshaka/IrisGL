// PhotonModule.h - THE NEW PHOTON, a scene's side of it (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 2). While both
// modules exist it answers only where the arm photon.module is 1: each part it has built replaces the old one there.
#pragma once

namespace jahshaka {
namespace engine {
namespace detail {

class OgreEngine;

class PhotonModule {
public:
    /// Takes the arm's value: where the scene's light is built or refreshed, never in a per-frame path.
    void latch(const OgreEngine *engine);
    bool on() const { return mOn; }

private:
    bool mOn = false;
};

}   // namespace detail
}   // namespace engine
}   // namespace jahshaka
