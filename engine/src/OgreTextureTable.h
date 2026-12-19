#pragma once
// THE SCENE TEXTURE TABLE on Ogre (PHOTON-S1 b; the ids' laws: TextureTable.h). Ogre's texture manager has ONE listener;
// this one IS Ogre's default (its base class: the same slices a pool, the same filters) and also sees every texture
// notification the manager forwards (TextureGpuManager::notifyTextureChanged): a POOL MASTER's GainedResidency is the
// pool's creation (_reserveSlotForTexture, reservePoolId), its Deleted the pool's end (the fork sends it before every
// master's delete since PHOTON-S1 b). The frame is the VaoManager's counter, the hold its frames in flight - the pin's
// own clock for what a frame freed. Installed on the manager before any texture is pooled (OgreEngine's boot, beside the
// multiload pool) and taken off before Root dies.

#include "TextureTable.h"

#include <OgreTextureGpuManagerListener.h>

namespace Ogre {
class TextureGpu;
class TextureGpuManager;
}   // namespace Ogre

namespace jahshaka::engine::detail {

class TextureTable final : public Ogre::DefaultTextureGpuManagerListener {
public:
    /// Installs itself as `tm`'s listener.
    explicit TextureTable(Ogre::TextureGpuManager *tm);
    /// Takes itself off (Ogre's static default listener back).
    ~TextureTable() override;
    TextureTable(const TextureTable &) = delete;
    TextureTable &operator=(const TextureTable &) = delete;

    void notifyTextureChanged(Ogre::TextureGpu *texture, Ogre::TextureGpuListener::Reason reason,
                              void *extraData) override;

    /// A material map's (logical array id, slice): its pool's id and Ogre's getInternalSliceStart; no array when the
    /// map has no pool (not resident, or not pooled).
    TextureRef refOf(const Ogre::TextureGpu *map) const;
    /// ...and a map OUTSIDE Ogre's pools (a Type2DArray that is not automatically batched: Scene::createTexture's) is
    /// ENTERED as its own array, slice 0, and held until its Deleted (TextureTable.h "EVERY MATERIAL MAP HAS AN ID"). A
    /// pooled map not resident yet, or a map of another type (the cube reflection), has no array.
    TextureRef enter(Ogre::TextureGpu *map);
    /// The pool master holding `id` now (null: free, or held after its pool went).
    Ogre::TextureGpu *masterAt(uint32_t id) const;

    TextureTableIds &ids() { return mIds; }
    const TextureTableIds &ids() const { return mIds; }

private:
    uint32_t frameNow() const;

    Ogre::TextureGpuManager *mManager;
    TextureTableIds mIds;
};

}   // namespace jahshaka::engine::detail
