// CameraImage.cpp - a view's camera as every screen job reads it, and the area lights the lit pass takes (EnginePrivate.h).
#include "EnginePrivate.h"

#include <OgreSceneManager.h>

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

}}}   // namespace jahshaka::engine::detail
