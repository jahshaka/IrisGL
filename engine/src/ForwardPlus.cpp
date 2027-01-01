// ForwardPlus.cpp - see ForwardPlus.h.
#include "EnginePrivate.h"

#include "ForwardPlus.h"

#include <OgreCamera.h>
#include <OgreItem.h>
#include <OgreLight.h>
#include <OgreSceneManager.h>

namespace jahshaka {
namespace engine {
namespace detail {

void setForwardClusters(Ogre::SceneManager *sm, float nearEnd, float farEnd) {
    sm->setForwardClustered(true, 16, 8, 24, kForwardPlusLightsPerCell, kDecalsPerCell, kCubemapProbeSlotsDefault, nearEnd, farEnd);
}

// FORWARD+ DEPTH SLICES (LIGHTING_FIX fix 8 / F-F1).
//
// `setForwardClustered`'s last two arguments are the near and far ends of the
// LOGARITHMIC depth-slice distribution the clustered grid uses: 24 slices are
// spread between them, and lights are binned into the slice their depth falls
// in. They were hardcoded at 2 and 50 — numbers from the sample this engine's
// scene setup was written against. In a scene 8 units across, 22 of the 24
// slices sit behind everything that exists and the whole scene shares two
// cells' worth of depth resolution; in a scene 400 units across, everything
// past 50 shares the last slice. Either way the per-cell light list is far
// longer than it needs to be, which is what makes the 96-light budget bite.
//
// So it is derived from the camera and the scene's own extent instead. Two
// things keep it honest:
//   * RATE LIMIT. The call recreates the grid buffers (and, on a light-slot
//     change, would recompile shaders), so it is considered once every
//     kFwdPlusEveryNFrames frames, never per frame.
//   * HYSTERESIS. Even then it only re-applies when the wanted range is at
//     least 2x away from the one in force. A camera dollying smoothly must not
//     rebuild anything; a camera that has actually changed scale must.
void OgreScene::updateForwardPlusRanges(const Ogre::Camera *cam) {
    static const unsigned kFwdPlusEveryNFrames = 30u;
    // The default 2..50 ratio, kept: 24 log slices over 25x is the shape
    // upstream's sample tuned, and only its ABSOLUTE placement was wrong.
    static const float kRangeRatio = 25.0f;
    if (!cam || !mSceneMgr) return;
    if (++mForwardPlus.tick < kFwdPlusEveryNFrames) return;
    mForwardPlus.tick = 0;
    JAH_TRY {
        // THE SCENE'S EXTENT IS CACHED AGAINST THE MOVEMENT EPOCH (clean-2
        // lane): the walk below is a root-recursive getWorldAabbUpdated per
        // drawn item, and a still scene's answer cannot have changed. Only the
        // CAMERA half below is recomputed on every tick.
        const unsigned long long epoch = transformEpoch();
        if (!mForwardPlus.boundsValid || mForwardPlus.boundsEpoch != epoch) {
            Ogre::Vector3 bmn(1e30f), bmx(-1e30f);
            size_t found = 0;
            for (const auto &kv : nodeRecords()) {
                Ogre::Item *item = kv.second.item;
                // Everything the VIEW draws — the still world and the movers
                // (kMovableBit) — because this is the camera's clustered grid,
                // not a capture's.
                if (!item || !(item->getVisibilityFlags() & (kVisibleBit | kMovableBit))) continue;
                const Ogre::Aabb a = boxesCurrent() ? item->getWorldAabb() : item->getWorldAabbUpdated();
                bmn.makeFloor(a.getMinimum()); bmx.makeCeil(a.getMaximum());
                ++found;
            }
            mForwardPlus.boundsValid = found != 0;
            if (mForwardPlus.boundsValid) mForwardPlus.bounds = Ogre::Aabb::newFromExtents(bmn, bmx);
            mForwardPlus.boundsEpoch = epoch;
        }
        if (!mForwardPlus.boundsValid) return;   // an empty scene keeps whatever it has
        const Ogre::Vector3 mn = mForwardPlus.bounds.getMinimum(), mx = mForwardPlus.bounds.getMaximum();
        const Ogre::Vector3 camPos = cam->getDerivedPosition();
        // The far end: the distance to the furthest corner of what exists.
        float far2 = 0.0f;
        for (int c = 0; c < 8; ++c) {
            const Ogre::Vector3 corner((c & 1) ? mx.x : mn.x,
                                       (c & 2) ? mx.y : mn.y,
                                       (c & 4) ? mx.z : mn.z);
            far2 = std::max(far2, (corner - camPos).squaredLength());
        }
        const float wantMax = std::min(std::max(std::sqrt(far2), 1.0f),
                                       float(cam->getFarClipDistance()));
        const float wantMin = std::max(wantMax / kRangeRatio,
                                       float(cam->getNearClipDistance()) * 2.0f);
        if (!(wantMax > wantMin)) return;
        const bool maxMoved = wantMax > mForwardPlus.farEnd * 2.0f || wantMax < mForwardPlus.farEnd * 0.5f;
        const bool minMoved = wantMin > mForwardPlus.nearEnd * 2.0f || wantMin < mForwardPlus.nearEnd * 0.5f;
        if (!maxMoved && !minMoved) return;
        // (Only the range moves, so no shader property - and therefore no shader - changes.)
        setForwardClusters(mSceneMgr, wantMin, wantMax);
        mForwardPlus.nearEnd = wantMin; mForwardPlus.farEnd = wantMax;
    } JAH_CATCH(mError, );
}

// THE FORWARD+ LIGHT CENSUS (fix 8 / F-F2) — and an honest statement of what it
// can and cannot see.
//
// What Forward+ actually does when a cell fills up is drop the light silently:
// `if( numLightsInCell->lightCount[0] < mLightsPerCell )` with no else branch,
// three times over in OgreForwardClustered.cpp (lines 479, 618, 759). There is
// no counter behind it and no accessor for the per-cell counts, so an EXACT
// "lights dropped this frame" number cannot be produced without patching
// upstream — which is a whole-tree engine rebuild for a diagnostic, and was
// left out of this lane deliberately.
//
// What CAN be said exactly is the necessary condition: a cell can only overflow
// if the scene holds more Forward+ lights than the per-cell budget in the first
// place. So this reports the scene's count of lights that go through the
// clustered list at all (everything except directionals, which ride the pass
// buffer) and the budget they compete for. `lights > budget` means drops are
// possible and the scene should be looked at; `lights <= budget` is a proof
// that nothing was dropped.
void OgreScene::forwardPlusLightCensus(unsigned &lights, unsigned &budget) const {
    lights = 0u;
    budget = kForwardPlusLightsPerCell;
    for (const auto &kv : nodeRecords()) {
        const Ogre::Light *l = kv.second.light;
        if (!l) continue;
        if (l->getType() == Ogre::Light::LT_DIRECTIONAL) continue;
        ++lights;
    }
}

}  // namespace detail
}  // namespace engine
}  // namespace jahshaka
