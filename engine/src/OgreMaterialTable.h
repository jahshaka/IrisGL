#pragma once
// THE MATERIAL TABLE on Ogre (PHOTON-S1 c; the row: MaterialTable.h). Every PBS datablock the engine's HlmsPbs
// (ScenePbs) makes is a TablePbsDatablock: its upload calls PBS's own, then hands the bytes PBS just wrote to the table -
// PBS's upload IS the datablock's change door (ConstBufferPool::uploadDirtyDatablocks: a setter schedules it, the next
// pass uploads it), so the row is rewritten exactly when the record moves and never per frame. The table is the
// engine's (one HlmsPbs, one word space for every scene), made beside the texture table and read by the ray tier, which
// copies it to the buffer its jobs read by device address when its serial moved (RayQueryTier::syncMaterialTable).

#include "MaterialTable.h"

#include <OgreHlmsPbsDatablock.h>

#include <cstdint>
#include <vector>

namespace jahshaka::engine::detail {

class TextureTable;

/// The address mode map `map` of `db` is sampled in, as PbrParams::AddressMode's value (a slot's U, V and W are one mode: materialSamplerblock);
/// 0 (wrap) where the slot has no sampler.
uint32_t mapAddressOf(const Ogre::HlmsPbsDatablock *db, uint32_t map);

class MaterialTable {
public:
    /// `textures` names each map's array (it outlives the table: OgreEngine's teardown order); a map outside Ogre's
    /// pools is entered there at its first upload (TextureTable::enter).
    explicit MaterialTable(TextureTable *textures) : mTextures(textures) {}
    MaterialTable(const MaterialTable &) = delete;
    MaterialTable &operator=(const MaterialTable &) = delete;

    /// PBS uploaded `db`'s record (`record`, HlmsPbsDatablock::MaterialSizeInGpu bytes): its row rewritten - the record, its maps'
    /// array ids, its permutation block. `slotsPerPool` is PBS's (ConstBufferPool::mSlotsPerPool) now.
    /// A released slot's row keeps its last record until the slot's next datablock uploads (requestSlot schedules that
    /// upload): no live instance's word names a released slot (composeGpuInstance re-composes at a material change).
    void uploaded(const Ogre::HlmsPbsDatablock *db, const char *record, uint32_t slotsPerPool);

    /// AN UNLIT MATERIAL as the table keeps it: its colour, its map (null: none; unbound before it dies), its alpha test.
    struct Unlit {
        float colour[3] = {};
        Ogre::TextureGpu *map = nullptr;
        uint32_t address = 0u;   ///< its map's PbrParams::AddressMode
        bool cutout = false;
        float alphaCutoff = 0.0f;
        bool held = false;   ///< (the table's: a material holds the word)
    };
    /// A new Unlit material's word (GpuInstance::raster.x), the lowest free one, its material's until unlitReleased.
    uint32_t unlitWord();
    void unlitChanged(uint32_t word, const Unlit &u);
    void unlitReleased(uint32_t word);
    /// THE FRAME's UNLIT ROWS, before the ray tier's syncs: each written where it says something new (its map's place too:
    /// a streamed map lands with no edit). `slotsPerPool` is PBS's.
    void syncUnlit(uint32_t slotsPerPool);

    const std::vector<MaterialTableRow> &rows() const { return mRows; }
    /// Whether row `row` holds an uploaded material.
    bool live(uint32_t row) const { return row < mLive.size() && mLive[row] != 0u; }
    uint32_t slotsPerPool() const { return mSlotsPerPool; }
    /// Moves on every row written (a row is never emptied: a released slot keeps its last record).
    uint64_t serial() const { return mSerial; }
    /// The serial row `row` was last written at (0 never): a copy taken at serial S lacks exactly the rows written
    /// after S (RayQueryTier::syncMaterialTable copies those alone - a scrolling material re-uploads its own row).
    uint64_t rowSerial(uint32_t row) const { return row < mRowSerial.size() ? mRowSerial[row] : 0u; }

private:
    /// Row `row` is `r` from now on.
    void write(uint32_t row, const MaterialTableRow &r);

    TextureTable *mTextures;
    std::vector<Unlit> mUnlit;   ///< every Unlit word handed out so far
    std::vector<MaterialTableRow> mRows;
    std::vector<uint64_t> mRowSerial;
    std::vector<uint8_t> mLive;
    uint32_t mSlotsPerPool = 0u;
    uint64_t mSerial = 0u;
};

/// A PBS datablock whose upload also writes its row (OgreMaterialTable.h's top). Made by ScenePbs::createDatablockImpl.
class TablePbsDatablock final : public Ogre::HlmsPbsDatablock {
public:
    TablePbsDatablock(Ogre::IdString name, Ogre::HlmsPbs *creator, const Ogre::HlmsMacroblock *macroblock,
                      const Ogre::HlmsBlendblock *blendblock, const Ogre::HlmsParamVec &params)
        : Ogre::HlmsPbsDatablock(name, creator, macroblock, blendblock, params) {}

protected:
    void uploadToConstBuffer(char *dstPtr, Ogre::uint8 dirtyFlags) override;
};

class RayQueryTier;
/// Row `row` of the material table as the ray tier PUBLISHED it (the buffer its jobs read by device address; read back
/// from its mapping): false when nothing is published or the row is past it. OgreRayQuery.cpp (the tier's class).
bool rayMaterialRow(const RayQueryTier *tier, uint32_t row, MaterialTableRow &out);

}   // namespace jahshaka::engine::detail
