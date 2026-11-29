// THE PIXEL'S AREA LIGHT VISIBILITY - the host's text (PHOTON-7 stage 7, 7-A; SPECS/PHOTON_7_SPEC.md "AREA LIGHTS,
// ONE LAW ON EVERY PATH").
//
// Ogre-Next draws an LTC area light with no shadow. The pixel takes the cards' law - the ratio over n x n strata of the
// light's rectangle, its two sums averaged over time (jah_area_vis_law.glsl) - into the screen product `jahAreaVis` the
// fork's hook in DoAreaLtcLights multiplies light i's LTC terms by. THE RAY TIER (OgreRayQuery.cpp's recordAreaVis)
// sees a stratum by one ray; what it takes from here: the forward LTC set in HlmsPbs's order, the parameter block, the
// view's history and rest state, one frame's numbers and the camera's image. MONO ONLY (a stereo view declines: stage
// 9's stereo item).
#include "EnginePrivate.h"

#include "photon/voxel/PhotonVoxelLighting.h"
#include "photon/voxel/PhotonVoxelizer.h"

#include <Compositor/OgreCompositorNode.h>
#include <Compositor/Pass/OgreCompositorPass.h>
#include <Compositor/Pass/PassCompute/OgreCompositorPassCompute.h>
#include <OgreCamera.h>
#include <OgreHlmsCompute.h>
#include <OgreHlmsComputeJob.h>
#include <OgreHlmsManager.h>
#include <OgreRoot.h>
#include <OgreSceneManager.h>
#include <OgreTextureGpu.h>
#include <OgreTextureGpuManager.h>
#include <Vao/OgreUavBufferPacked.h>
#include <Vao/OgreVaoManager.h>

#include <algorithm>
#include <cstring>
#include "jahshaka/engine/GiGather.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Math.h"

namespace jahshaka { namespace engine { namespace detail {

namespace {
void put3(float out[4], const Ogre::Vector3 &v, float w) {
    out[0] = float(v.x);
    out[1] = float(v.y);
    out[2] = float(v.z);
    out[3] = w;
}
}   // namespace

CameraImageF cameraImage(bool ortho, const Ogre::Vector3 &pos, const Ogre::Quaternion &rot, float el, float er,
                         float et, float eb) {
    CameraImageF e;
    const Ogre::Vector3 f = rot * Ogre::Vector3::NEGATIVE_UNIT_Z;
    const Ogre::Vector3 r = rot * Ogre::Vector3::UNIT_X;
    const Ogre::Vector3 u = rot * Ogre::Vector3::UNIT_Y;
    put3(e.camPos, pos, ortho ? 0.0f : 1.0f);
    put3(e.rayTL, r * el + u * et + (ortho ? Ogre::Vector3::ZERO : f), 0.0f);
    put3(e.rayRight, r * (er - el), 0.0f);
    put3(e.rayDown, u * (eb - et), 0.0f);
    put3(e.fwd, f, 0.0f);
    return e;
}

// A target uv t is the shot's (t - x0) / w, hence rayTL' = rayTL - rayRight x0/w
// - rayDown y0/h, rayRight' = rayRight / w, rayDown' = rayDown / h. The bars
// hold cleared depth and every job declines them before any ray.
void expandCameraImageToTarget(CameraImageF &e, const ChainDesc &cd, unsigned fullW, unsigned fullH) {
    if (!cd.letterbox || !fullH) return;
    float shot[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
    chain::letterboxRect(cd.letterboxAspect, float(fullW) / float(fullH), shot);
    for (int k = 0; k < 3; ++k) {
        e.rayTL[k] -= e.rayRight[k] * shot[0] / shot[2] + e.rayDown[k] * shot[1] / shot[3];
        e.rayRight[k] /= shot[2];
        e.rayDown[k] /= shot[3];
    }
}

// ---------------------------------------------------------------------------
// THE HOST'S TEXT
// ---------------------------------------------------------------------------
std::vector<const Ogre::Light *> forwardLtcLights(const Ogre::SceneManager *sm) {
    std::vector<const Ogre::Light *> out;
    if (!sm) return out;
    for (const Ogre::Light *l : sm->getGlobalLightList().lights) {
        if (!l || l->getType() != Ogre::Light::LT_AREA_LTC) continue;
        out.push_back(l);
        if (out.size() >= size_t(lightextras::kAreaLtcLimit)) break;
    }
    return out;
}

bool areaVisFrame(AreaVisState &st, AreaVisParams &pp, const std::vector<const Ogre::Light *> &lights,
                  const Ogre::Camera *cam, const ChainDesc &cd, unsigned w, unsigned h, unsigned fullW, unsigned fullH,
                  unsigned strata, const PhotonComponent &photon, unsigned long long sceneId, bool freshImages,
                  float liftA, float liftB, float mask, CameraImageF &eye) {
    // ---- THE LIGHTS, in HlmsPbs's order, and the rest's test ----------------
    std::vector<float> lightKey;
    for (size_t i = 0; i < lights.size() && i < 4u; ++i) {
        const Ogre::Light *l = lights[i];
        Ogre::Vector3 corner[4];
        lightextras::areaLightCorners(l, corner);
        const Ogre::Vector3 eu = corner[1] - corner[0], ev = corner[3] - corner[0];
        const Ogre::Vector3 emit = l->getDerivedDirection();
        put3(pp.light[i].c0, corner[0], l->getDoubleSided() ? 1.0f : 0.0f);
        put3(pp.light[i].eu, eu, l->getAttenuationRange());
        put3(pp.light[i].ev, ev, 0.0f);
        put3(pp.light[i].emit, emit, 0.0f);
        for (const float *v : { pp.light[i].c0, pp.light[i].eu, pp.light[i].ev, pp.light[i].emit })
            lightKey.insert(lightKey.end(), v, v + 4);
    }
    st.lights = unsigned(std::min<size_t>(lights.size(), 4u));
    pp.lights[0] = float(st.lights);

    // ---- THE CAMERA, and whether the view is at rest -----------------------
    const bool ortho = cam->getProjectionType() == Ogre::PT_ORTHOGRAPHIC;
    const Ogre::Quaternion q = cam->getDerivedOrientation();
    Ogre::Real fl = 0, fr = 0, ft = 0, fb = 0;
    cam->getFrustumExtents(fl, fr, ft, fb, ortho ? Ogre::FET_PROJ_PLANE_POS : Ogre::FET_TAN_HALF_ANGLES);
    eye = cameraImage(ortho, cam->getDerivedPosition(), q, float(fl), float(fr), float(ft), float(fb));
    expandCameraImageToTarget(eye, cd, fullW, fullH);
    const float *now[5] = { eye.camPos, eye.rayTL, eye.rayRight, eye.rayDown, eye.fwd };
    bool sameCamera = st.age > 0u;
    for (int k = 0; k < 5 && sameCamera; ++k) sameCamera = std::memcmp(st.prev[k], now[k], sizeof(st.prev[k])) == 0;
    // (a material edit: the casters' alpha - the light set's key, a restart of the sums)
    const unsigned long long edits = photon.materialEditSerial();
    lightKey.push_back(float(edits & 0xFFFFFFull));
    lightKey.push_back(float((edits >> 24u) & 0xFFFFFFull));
    const bool still = sameCamera && lightKey == st.lightKey;
    // THE TRACED GEOMETRY THAT CHANGED (PHOTON-7 8B, B2): the list's movers' swept boxes - every transform write, flags
    // change and birth of a traced slot is one (an EDIT is the store's geometry or a material, which no visibility ray
    // reads; a material edit restarts the light set below, its alpha being the casters') - an overflow or a restart:
    // every texel. Each resting texel whose light rays one meets rests again from the next frame (jah_area_vis_law.glsl)
    // EACH CLOSE IS READ ONCE (two frames reading one close would restart its texels twice), and a close the view missed
    // that carried an input restarts every texel (the gather's missed-draw rule, without its held exception: the
    // visibility's history is cheap to re-rest)
    const GiChangedRegions &regions = photon.changedRegions();
    const unsigned long long serial = photon.regionCloseSerial(), lastInput = photon.lastInputCloseSerial();
    const bool fresh = serial != st.listSerialSeen;
    const bool missed = st.listSerialSeen != 0ull && lastInput > st.listSerialSeen && lastInput < serial;
    st.listSerialSeen = serial;
    std::vector<const GiChangedRegion *> boxes;
    const bool all = missed || (fresh && regions.available && (regions.overflow != 0u || regions.restart));
    if (fresh && regions.available)
        for (const GiChangedRegion &r : regions.regions)
            if (r.kind == GiRegionKind::Mover) boxes.push_back(&r);
    const bool listed = all || !boxes.empty();
    if (lightKey != st.lightKey) st.age = 0u;   // a light added, removed or moved: the sums are another set's
    st.lightKey = lightKey;
    const unsigned n = std::max(strata, 1u);
    st.strata = n;
    st.restFrames = still ? std::min(st.restFrames + 1u, 1u << 20) : 0u;
    if (st.restFrames == 0u) st.restListAt = 0u;
    if (st.restFrames > 0u && listed) st.restListAt = st.restFrames;
    // THE HOLD: past n^2 rest frames the rest mean is every stratum once - nothing is dispatched
    st.held = still && !listed && st.restFrames > st.restListAt + n * n && !freshImages;
    if (st.held) return true;

    std::memcpy(pp.camPos, eye.camPos, sizeof(pp.camPos));
    std::memcpy(pp.rayTL, eye.rayTL, sizeof(pp.rayTL));
    std::memcpy(pp.rayRight, eye.rayRight, sizeof(pp.rayRight));
    std::memcpy(pp.rayDown, eye.rayDown, sizeof(pp.rayDown));
    std::memcpy(pp.fwd, eye.fwd, sizeof(pp.fwd));
    std::memcpy(pp.prevCamPos, st.age ? st.prev[0] : eye.camPos, sizeof(pp.prevCamPos));
    std::memcpy(pp.prevRayTL, st.age ? st.prev[1] : eye.rayTL, sizeof(pp.prevRayTL));
    std::memcpy(pp.prevRayRight, st.age ? st.prev[2] : eye.rayRight, sizeof(pp.prevRayRight));
    std::memcpy(pp.prevRayDown, st.age ? st.prev[3] : eye.rayDown, sizeof(pp.prevRayDown));
    std::memcpy(pp.prevFwd, st.age ? st.prev[4] : eye.fwd, sizeof(pp.prevFwd));
    const Ogre::Vector2 projAB = cam->getProjectionParamsAB();
    pp.projParams[0] = projAB.x;
    pp.projParams[1] = projAB.y;
    pp.projParams[2] = cam->getFarClipDistance();
    put3(pp.viewAxisX, q * Ogre::Vector3::UNIT_X, 0.0f);
    put3(pp.viewAxisY, q * Ogre::Vector3::UNIT_Y, 0.0f);
    put3(pp.viewAxisZ, -(q * Ogre::Vector3::NEGATIVE_UNIT_Z), 0.0f);
    pp.resolution[0] = float(w);
    pp.resolution[1] = float(h);
    pp.resolution[2] = float(fullW);
    pp.resolution[3] = float(fullH);
    // THE CLEARANCE'S TERMS, the producer's (jah_area_vis_law.glsl's JAH_AREA_LIFT): the ray tier's drawn footprints and
    // the depth-rebuilt point's sub-pixel snap (the ray origin's one law, jah_ray_origin.glsl); the no-ray route's 0 and
    // the voxel march's cell
    pp.knobs[0] = liftA;
    pp.knobs[1] = liftB;
    pp.knobs[2] = mask;
    pp.knobs[3] = float(kAreaVisDivisor);
    pp.strata[0] = float(n);
    // the stratum sequence: the view's frame, and at rest the rest frame's own index (every stratum once by n^2)
    // (moving: the frames since the scene's bind or the grid's size change - MovingSample.h, the one rule, URGENT #157)
    pp.strata[1] = float(st.restFrames ? st.restFrames - 1u : st.moving.index(st.frame, sceneId, w, h));
    pp.strata[2] = 1.0f / float(n * n);
    pp.strata[3] = float(std::min(st.age, 65535u));
    pp.rest[0] = float(st.restFrames);
    pp.rest[1] = float(n * n);
    // (the boxes, merged to fit: box i takes every listed box j = i mod kAreaVisRegions - never one dropped)
    const unsigned nb = unsigned(std::min<size_t>(boxes.size(), kAreaVisRegions));
    for (size_t j = 0; j < boxes.size(); ++j) {
        const unsigned i = unsigned(j % kAreaVisRegions);
        const Vec3 &lo = boxes[j]->lo, &hi = boxes[j]->hi;
        const float l[3] = { lo.x, lo.y, lo.z }, u[3] = { hi.x, hi.y, hi.z };
        for (int c = 0; c < 3; ++c) {
            pp.regionBox[2 * i][c] = j < kAreaVisRegions ? l[c] : std::min(pp.regionBox[2 * i][c], l[c]);
            pp.regionBox[2 * i + 1][c] = j < kAreaVisRegions ? u[c] : std::max(pp.regionBox[2 * i + 1][c], u[c]);
        }
    }
    pp.regions[0] = float(nb);
    pp.regions[1] = all ? 1.0f : 0.0f;
    return false;
}

void areaVisAdvance(AreaVisState &st, const CameraImageF &eye) {
    const float *now[5] = { eye.camPos, eye.rayTL, eye.rayRight, eye.rayDown, eye.fwd };
    for (int k = 0; k < 5; ++k) std::memcpy(st.prev[k], now[k], sizeof(st.prev[k]));
    st.flip ^= 1u;
    ++st.age;
    ++st.frame;
}

// THE SCENE'S ONE STATUS (ScenePublished::areaVis): the ray tier's views'.
AreaVisStatus OgreScene::areaVisStatus() const {
    AreaVisStatus st;
    if (!mEngine) return st;
    rayTierAreaVisStatsInto(mEngine, this, st);
    return st;
}

}}}   // namespace jahshaka::engine::detail
