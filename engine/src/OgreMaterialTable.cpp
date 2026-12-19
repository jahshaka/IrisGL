// THE MATERIAL TABLE on Ogre (PHOTON-S1 c): OgreMaterialTable.h says where a row is written, MaterialTable.h the row.
#include "OgreMaterialTable.h"

#include "EnginePrivate.h"
#include "HlmsAtom.h"
#include "OgreTextureTable.h"
#include "ReferenceTables.h"

#include <OgreCommon.h>
#include <OgreHlmsManager.h>
#include <OgreRoot.h>

#include <cstring>

namespace jahshaka::engine::detail {

// The permutation block's values ARE Ogre's (MaterialTable.h): a moved enum fails here, never in a reader.
static_assert(kWorkflowSpecular == Ogre::HlmsPbsDatablock::SpecularWorkflow &&
              kWorkflowSpecularAsFresnel == Ogre::HlmsPbsDatablock::SpecularAsFresnelWorkflow &&
              kWorkflowMetallic == Ogre::HlmsPbsDatablock::MetallicWorkflow, "Workflows");
static_assert(kCmpAlwaysPass == Ogre::CMPF_ALWAYS_PASS && Ogre::NUM_COMPARE_FUNCTIONS <= kPermAlphaCmpMask + 1u,
              "CompareFunction");
static_assert(kTransparencyNone == Ogre::HlmsPbsDatablock::None &&
              kTransparencyTransparent == Ogre::HlmsPbsDatablock::Transparent &&
              kTransparencyFade == Ogre::HlmsPbsDatablock::Fade &&
              kTransparencyRefractive == Ogre::HlmsPbsDatablock::Refractive, "TransparencyModes");
static_assert(kMaterialMaps == Ogre::NUM_PBSM_TEXTURE_TYPES && kMaterialUvMaps == Ogre::NUM_PBSM_SOURCES &&
              kMaterialMaps <= kMaterialIdWords, "maps");
static_assert(kMaterialBaseMaps[0] == Ogre::PBSM_DIFFUSE && kMaterialBaseMaps[1] == Ogre::PBSM_EMISSIVE &&
              kMaterialBaseMaps[2] == Ogre::PBSM_ROUGHNESS && kMaterialBaseMaps[3] == Ogre::PBSM_METALLIC &&
              kMaterialBaseMaps[4] == Ogre::PBSM_NORMAL, "the base maps");
// (the record's size, HlmsPbsDatablock::MaterialSizeInGpu, is a constant defined in Ogre's .cpp: checked at the copy)

void MaterialTable::uploaded(const Ogre::HlmsPbsDatablock *db, const char *record, uint32_t slotsPerPool) {
    const uint32_t word = HlmsAtom::materialWordOf(db);   // GpuInstance::raster.x's one source
    // (PBS writes MaterialSizeInGpu bytes, 270 at this pin, into its 272-byte slot: the rest of the row's record is 0)
    const size_t recordBytes = Ogre::HlmsPbsDatablock::MaterialSizeInGpu;
    if (word == HlmsAtom::kNoMaterialWord || recordBytes > sizeof(MaterialTableRow::record)) return;
    mSlotsPerPool = slotsPerPool;
    const uint32_t row = materialRowOf(word, slotsPerPool);
    if (row >= mRows.size()) {
        mRows.resize(size_t(row) + 1u);
        mRowSerial.resize(size_t(row) + 1u, 0u);
        mLive.resize(size_t(row) + 1u, 0u);
    }
    MaterialTableRow &r = mRows[row];
    std::memset(r.record, 0, sizeof r.record);
    std::memcpy(r.record, record, recordBytes);
    for (uint32_t i = 0; i < kMaterialMaps; ++i) {
        Ogre::TextureGpu *map = db->getTexture(Ogre::uint8(i));
        r.arrayIds[i] = map && mTextures ? mTextures->enter(map).arrayId : kMaterialNoArray;
    }
    for (uint32_t i = kMaterialMaps; i < kMaterialIdWords; ++i) r.arrayIds[i] = kMaterialNoArray;
    r.permutation[0] = (uint32_t(db->getWorkflow()) & kPermWorkflowMask) |
                       (db->hasSeparateFresnel() ? kPermSeparateF0 : 0u) |
                       ((uint32_t(db->getAlphaTest()) & kPermAlphaCmpMask) << kPermAlphaCmpShift) |
                       ((uint32_t(db->getTransparencyMode()) & kPermTransparencyMask) << kPermTransparencyShift) |
                       (db->getUseAlphaFromTextures() ? kPermAlphaFromTextures : 0u) |
                       (db->getUseDiffuseMapAsGrayscale() ? kPermDiffuseGrayscale : 0u) |
                       (db->getUseEmissiveAsLightmap() ? kPermEmissiveAsLightmap : 0u);
    r.permutation[1] = r.permutation[2] = r.permutation[3] = 0u;
    for (uint32_t i = 0; i < kMaterialUvMaps; ++i)
        r.permutation[1u + i / 8u] |=
            (uint32_t(db->getTextureUvSource(Ogre::PbsTextureTypes(i))) & 15u) << (4u * (i % 8u));
    mLive[row] = 1u;
    mRowSerial[row] = ++mSerial;
}

void TablePbsDatablock::uploadToConstBuffer(char *dstPtr, Ogre::uint8 dirtyFlags) {
    Ogre::HlmsPbsDatablock::uploadToConstBuffer(dstPtr, dirtyFlags);
    const auto *pbs = static_cast<const ScenePbs *>(mCreator);   // (only ScenePbs makes one)
    if (MaterialTable *table = pbs->materialTable()) table->uploaded(this, dstPtr, pbs->slotsPerPool());
}

Ogre::HlmsDatablock *ScenePbs::createDatablockImpl(Ogre::IdString datablockName, const Ogre::HlmsMacroblock *macroblock,
                                                   const Ogre::HlmsBlendblock *blendblock,
                                                   const Ogre::HlmsParamVec &paramVec) {
    return OGRE_NEW TablePbsDatablock(datablockName, this, macroblock, blendblock, paramVec);
}

bool OgreScene::materialTableParity(MaterialId material, MaterialRowFields &table, MaterialRowFields &reference) {
    if (hostPosts()) { bool r = false; requestOnEngine([&] { r = materialTableParity(material, table, reference); }); return r; }
    JAH_HOST_CALL("Scene::materialTableParity");
    table = MaterialRowFields();
    reference = MaterialRowFields();
    const auto mit = mMaterials.find(material);
    if (mit == mMaterials.end()) { mError = "Scene::materialTableParity: no such material"; return false; }
    if (!mEngine || !mEngine->mRayTier || !mEngine->mMaterialTable || !mRoot) {
        mError = "Scene::materialTableParity: the ray tier is not open";
        return false;
    }
    auto *pbs = static_cast<ScenePbs *>(mRoot->getHlmsManager()->getHlms(Ogre::HLMS_PBS));
    const auto *db = mit->second.unlit ? nullptr
                                       : dynamic_cast<const Ogre::HlmsPbsDatablock *>(
                                             pbs->getDatablock(Ogre::IdString(mit->second.datablockName)));
    const uint32_t word = db ? HlmsAtom::materialWordOf(db) : HlmsAtom::kNoMaterialWord;
    if (word == HlmsAtom::kNoMaterialWord) { mError = "Scene::materialTableParity: not a PBS material"; return false; }
    // ---- THE TABLE's DERIVATION: the row as the ray tier published it, decoded alone (MaterialTable.h) ----------------
    const MaterialTable &mt = *mEngine->mMaterialTable;
    const uint32_t row = materialRowOf(word, mt.slotsPerPool());
    MaterialTableRow r;
    if (!mt.live(row) || !rayMaterialRow(mEngine->mRayTier, row, r) ||
        std::memcmp(&r, &mt.rows()[row], sizeof r) != 0) {
        mError = "Scene::materialTableParity: the row is not published yet (render a frame first)";
        return false;
    }
    table = decodeMaterialRow(r);
    if (const TextureTable *tt = mEngine->mTextureTable)
        for (uint32_t k = 0; k < 5u; ++k) {
            const uint32_t id = r.arrayIds[kMaterialBaseMaps[k]];
            if (id != kMaterialNoArray && tt->ids().inSet(id)) table.baseMapsInSet |= 1u << k;
        }
    // ---- THE REFERENCE's OWN: ReferenceTables from the material's PbrParams, as Scene::reference walks it ---------------
    ReferenceSceneIn in;
    ReferenceMaterialIn m;
    m.params = mit->second.params;
    for (size_t s = 0; s < kPbrTextureSlotCount; ++s) m.texture[s] = mit->second.boundTextures[s];
    in.materials.push_back(m);
    const ReferenceTables t = buildReferenceTables(in);
    const ReferenceMaterialRow &q = t.materials[0];
    for (int c = 0; c < 3; ++c) {
        reference.albedo[c] = q.albedo[c];
        reference.f0[c] = q.f0[c];
        reference.specular[c] = q.specular[c];
        reference.emissive[c] = q.emissive[c];
    }
    reference.metalness = q.metalness;
    reference.roughness = q.roughness;
    reference.normalMapWeight = q.normalMapWeight;
    reference.alphaCutoff = q.alphaCutoff;
    reference.cutout = (q.bits & (1u << 8)) != 0u;
    reference.uvScale[0] = q.uvScale[0]; reference.uvScale[1] = q.uvScale[1];
    reference.uvBias[0] = q.uvBias[0]; reference.uvBias[1] = q.uvBias[1];
    reference.uvCos = q.uvCos; reference.uvSin = q.uvSin;
    const uint32_t binding[5] = {q.textures & 0xFFu, (q.textures >> 8) & 0xFFu, (q.textures >> 16) & 0xFFu,
                                 (q.textures >> 24) & 0xFFu, q.bits & 0xFFu};
    for (uint32_t k = 0; k < 5u; ++k)
        if (binding[k] != kReferenceNoTexture) reference.baseMaps |= 1u << k;
    return true;
}

bool OgreScene::materialSetterSchedules(MaterialId material, unsigned setter, bool &scheduled) {
    if (hostPosts()) { bool r = false; requestOnEngine([&] { r = materialSetterSchedules(material, setter, scheduled); }); return r; }
    JAH_HOST_CALL("Scene::materialSetterSchedules");
    scheduled = false;
    const auto mit = mMaterials.find(material);
    if (mit == mMaterials.end() || mit->second.unlit || !mRoot || setter > 4u) {
        mError = "Scene::materialSetterSchedules: no such PBS material, or a setter past 4";
        return false;
    }
    auto *pbs = static_cast<ScenePbs *>(mRoot->getHlmsManager()->getHlms(Ogre::HLMS_PBS));
    auto *db = dynamic_cast<Ogre::HlmsPbsDatablock *>(pbs->getDatablock(Ogre::IdString(mit->second.datablockName)));
    if (!db) { mError = "Scene::materialSetterSchedules: not a PBS material"; return false; }
    if (pbs->uploadScheduled(db)) {
        mError = "Scene::materialSetterSchedules: the datablock already waits for an upload (render a frame first)";
        return false;
    }
    switch (setter) {
    case 0:
        db->setWorkflow(db->getWorkflow() == Ogre::HlmsPbsDatablock::MetallicWorkflow
                            ? Ogre::HlmsPbsDatablock::SpecularWorkflow
                            : Ogre::HlmsPbsDatablock::MetallicWorkflow);
        break;
    case 1:
        db->setAlphaTest(db->getAlphaTest() == Ogre::CMPF_LESS ? Ogre::CMPF_GREATER : Ogre::CMPF_LESS,
                         db->getAlphaTestShadowCasterOnly(), db->getUseAlphaFromTextures());
        break;
    case 2:
        db->setTextureUvSource(Ogre::PBSM_DIFFUSE, db->getTextureUvSource(Ogre::PBSM_DIFFUSE) == 1u ? 0u : 1u);
        break;
    case 3:
        db->setUseDiffuseMapAsGrayscale(!db->getUseDiffuseMapAsGrayscale());
        break;
    default:
        db->setUseEmissiveAsLightmap(!db->getUseEmissiveAsLightmap());
        break;
    }
    scheduled = pbs->uploadScheduled(db);
    return true;
}

}   // namespace jahshaka::engine::detail
