// PhotonModule.cpp - the new Photon's scene side (PhotonModule.h).
#include "photon/PhotonModule.h"

#include "EnginePrivate.h"

namespace jahshaka {
namespace engine {
namespace detail {

void PhotonModule::latch(const OgreEngine *engine) { mOn = engine && engine->armRegistry().on(ArmId::PhotonModule); }

}   // namespace detail
}   // namespace engine
}   // namespace jahshaka
