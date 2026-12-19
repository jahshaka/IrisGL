// THE SCENE TEXTURE TABLE on Ogre (PHOTON-S1 b): OgreTextureTable.h says what it listens to, TextureTable.h the ids'
// laws.
#include "OgreTextureTable.h"

#include <OgreTextureGpu.h>
#include <OgreTextureGpuManager.h>
#include <Vao/OgreVaoManager.h>

namespace jahshaka::engine::detail {

namespace {
/// The pin's frames in flight (its dynamic-buffer multiplier): the hold of a freed id.
uint32_t framesInFlightOf(const Ogre::TextureGpuManager *tm) {
    const Ogre::VaoManager *vao = tm ? tm->getVaoManager() : nullptr;
    return vao ? uint32_t(vao->getDynamicBufferMultiplier()) : 1u;
}
}   // namespace

TextureTable::TextureTable(Ogre::TextureGpuManager *tm) : mManager(tm), mIds(framesInFlightOf(tm)) {
    if (mManager) mManager->setTextureGpuManagerListener(this);
}

TextureTable::~TextureTable() {
    if (mManager) mManager->setTextureGpuManagerListener(nullptr);
}

uint32_t TextureTable::frameNow() const {
    Ogre::VaoManager *vao = mManager ? mManager->getVaoManager() : nullptr;
    return vao ? vao->getFrameCount() : 0u;
}

void TextureTable::notifyTextureChanged(Ogre::TextureGpu *texture, Ogre::TextureGpuListener::Reason reason,
                                        void *extraData) {
    Ogre::DefaultTextureGpuManagerListener::notifyTextureChanged(texture, reason, extraData);
    if (!texture) return;
    const bool held = mIds.idOf(texture) != kNoTextureArray;   // (a pool master, or a texture entered by enter())
    switch (reason) {
    case Ogre::TextureGpuListener::GainedResidency:
        // a pool master's first residency is its pool's creation; any later one (and an entered texture's) a re-make
        if (held) mIds.residencyMoved(texture, true);
        else if (texture->isPoolOwner()) mIds.poolCreated(texture, frameNow());
        break;
    case Ogre::TextureGpuListener::LostResidency:
        if (held) mIds.residencyMoved(texture, false);
        break;
    case Ogre::TextureGpuListener::Deleted:
        if (held) mIds.poolDestroyed(texture, frameNow());
        break;
    default:
        break;
    }
}

TextureRef TextureTable::refOf(const Ogre::TextureGpu *map) const {
    const Ogre::TexturePool *pool = map ? map->getTexturePool() : nullptr;
    if (!pool || !pool->masterTexture) return TextureRef{};
    return mIds.refOf(pool->masterTexture, map->getInternalSliceStart());
}

TextureRef TextureTable::enter(Ogre::TextureGpu *map) {
    if (!map || map->hasAutomaticBatching() || map->isPoolOwner()) return refOf(map);
    if (map->getTextureType() != Ogre::TextureTypes::Type2DArray) return TextureRef{};
    TextureRef r;
    r.arrayId = mIds.idOf(map);
    if (r.arrayId == kNoTextureArray) r.arrayId = mIds.poolCreated(map, frameNow());
    return r;
}

Ogre::TextureGpu *TextureTable::masterAt(uint32_t id) const {
    return static_cast<Ogre::TextureGpu *>(const_cast<void *>(mIds.poolAt(id)));
}

}   // namespace jahshaka::engine::detail
