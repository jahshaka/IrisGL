// PhotonModule.cpp - the new Photon's scene side (PhotonModule.h).
#include "photon/PhotonModule.h"

#include "EnginePrivate.h"

namespace jahshaka {
namespace engine {
namespace detail {

void PhotonModule::latch(const OgreEngine *engine) { mOn = engine && engine->armRegistry().pending(ArmId::PhotonModule) != 0.0; }

}   // namespace detail
}   // namespace engine
}   // namespace jahshaka
