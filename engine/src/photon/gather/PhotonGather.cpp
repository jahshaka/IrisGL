// PhotonGather.cpp - the new Photon's screen gather (PhotonGather.h).
// JAH_ESTIMATE( pixel.diffuse, photon_probes ) covers Hlms/Jahshaka/JahPhotonFilter_cs.glsl, Hlms/Jahshaka/JahPhotonIntegrate_cs.glsl - the probes filtered, projected and read by the pixel
// JAH_ESTIMATE( pixel.specular, photon_probes ) covers Hlms/Jahshaka/JahPhotonIntegrate_cs.glsl - the rough lobe: four draws of it, each read from the probes' directional light
// JAH_ESTIMATE( pixel.specular, photon_reflect ) covers Hlms/Jahshaka/JahPhotonReflect_cs.glsl - the traced reflection's spatial filter
// JAH_ESTIMATE( card.indirect, photon_cards ) covers Hlms/Jahshaka/JahPhotonCardFold_cs.glsl - the cards' visits folded into their mean
// JAH_ESTIMATE( far.radiance, photon_far ) covers Hlms/Jahshaka/JahPhotonFarFold_cs.glsl, Hlms/Jahshaka/JahPhotonFar_piece_all.any, src/rayquery/photon/include/jah_photon_far.glsl - the far cache's visits folded into their means and their irradiance
// JAH_NOT_ESTIMATE( not an estimator of light: arithmetic: the interpolation's weights, a probe's published error, an fp16 store, the lobe's share and its draw ) covers src/rayquery/photon/include/jah_photon_interp.glsl, src/rayquery/photon/include/jah_photon_sh.glsl, src/rayquery/photon/include/jah_rgb_shared.glsl, src/rayquery/photon/include/jah_reflect_share.glsl, src/rayquery/photon/include/jah_reflect_lobe.glsl, src/rayquery/photon/include/jah_reflect_memory.glsl, src/rayquery/include/jah_reflect_ema.glsl, src/rayquery/photon/include/jah_reflect_texels.glsl, Hlms/Jahshaka/JahReflectKept_piece_all.any, Hlms/Jahshaka/JahReflectShare_piece_all.any, Hlms/Jahshaka/JahPhotonLobe_piece_all.any, Hlms/Jahshaka/JahRgbShared_piece_all.any, src/rayquery/include/jah_probe_error.glsl, src/rayquery/include/jah_half_stochastic.glsl, Hlms/Jahshaka/JahPhotonProbes_piece_all.any
// JAH_NOT_ESTIMATE( not an estimator of light: the parameters, the probes' placement and the prepass surface: geometry ) covers src/rayquery/photon/include/jah_photon_eye.glsl, src/rayquery/photon/include/jah_photon_gather.glsl, src/rayquery/photon/include/jah_photon_cards.glsl, src/rayquery/include/jah_geometric_normal.glsl, Hlms/Jahshaka/JahPhotonPlace_cs.glsl, Hlms/Jahshaka/JahPhotonScreen_piece_all.any, Hlms/Jahshaka/JahPhotonGather_piece_all.any, Hlms/Jahshaka/JahPhotonSurface_piece_all.any
#include "photon/gather/PhotonGather.h"

#include "AtomVulkan.h"
#include "EnginePrivate.h"
#include "GpuCheckpoints.h"
#include "VkDescriptorPools.h"
#include "photon/voxel/PhotonPassBinding.h"
#include "photon/PhotonDispatch.h"
#include "photon/far/FarPool.h"
#include "SpecularAlbedoBuffer.h"

#include <OgreHlmsCompute.h>
#include <OgreHlmsComputeJob.h>
#include <OgreHlmsManager.h>
#include <OgreLogManager.h>
#include <OgreRenderSystem.h>
#include <OgreResourceTransition.h>
#include <OgreRoot.h>
#include <OgreTextureGpuManager.h>
#include <OgreVulkanTextureGpu.h>
#include <Vao/OgreUavBufferPacked.h>
#include <Vao/OgreVaoManager.h>

#include "rayquery/rq_photon_cards_spv.h"
#include "rayquery/rq_photon_far_spv.h"
#include "rayquery/rq_photon_glass_spv.h"
#include "rayquery/rq_photon_reflect_spv.h"
#include "rayquery/rq_photon_trace_spv.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace jahshaka {
namespace engine {

namespace {

constexpr unsigned kProbeSide = 8u;   // jah_photon_gather.glsl's
constexpr unsigned kProbeBytes = 48u;   // ...PhotonProbe's
constexpr unsigned kShBytes = 9u * 16u;   // ...nine coefficients of E / pi and the sky's share
/// THE MEAN's CAP in frames: the old gather's floor (OgreScreenProbeGather.cpp kHistoryFrames), Lumen's own.
constexpr unsigned kCapFrames = 10u;
/// ...ONCE THE VIEW HAS CONVERGED (GatherInputs::converged): nothing it averages changes any more, and a mean that forgets a
/// tenth a frame steps by a tenth of each sample's error for ever. The longest the half float's store carries (its rounding walks
/// 0.35 % at 512: jah_half_stochastic.glsl). Any change, or a camera's move, is the first cap again on its own frame.
constexpr unsigned kRestFrames = 512u;
constexpr unsigned kReflectFrames = 12u;   ///< jah_reflect_memory.glsl
constexpr unsigned kViewCounts = 9u;   ///< JahPhotonIntegrate_cs.glsl's Counts, then JahPhotonReflect_cs.glsl's two
/// THE ONE SET the ray pass binds: the hit set, then the gather's own.
constexpr HitSetSlots kHitSlots = { 0u, { 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u }, 4u,
                                    { 5u, 6u, 7u, 8u }, 9u, { 16u, 17u }, { 18u, 19u, 20u, 21u }, 22u, 23u };
constexpr unsigned kParams = 1u, kProbes = 2u, kAtlas = 3u, kCounts = 36u, kInstances = 37u, kSamples = 38u, kMarks = 39u, kFarIndex = 40u, kFarAtlas = 41u, kGlass = 42u, kAir = 43u, kNormals = 44u, kDepth = 45u, kRough = 46u, kTraced = 47u, kTracedState = 48u, kLastTraced = 49u, kLastState = 50u, kLastSurface = 51u, kLastPicture = 52u, kLastDepth = 53u, kBindings = 54u;
static_assert(kBindings == kHitSetBindings + 21u, "the hit set and the five jobs' twenty-one");
constexpr uint32_t kRgbNone = 0xF8000000u;   ///< jah_rgb_shared.glsl kJahRgbNone
constexpr unsigned kMaxScenes = 4u;   ///< scenes whose cards bounce at once
constexpr unsigned kFarAcross = 128u;   ///< the far cache's atlas, probes a row (jah_photon_far.glsl kFarAcross)
constexpr unsigned kFarVisits = far::visitsAFrame(0, true);   ///< its most visits a frame
constexpr unsigned kFarRecords = kFarVisits + far::kPoolProbes;   ///< ...and every entry a frame can have to clear

/// jah_photon_far.glsl's PhotonFarVisit.
struct FarVisit {
    float at[4] = {}, job[4] = {};
};

/// jah_photon_gather.glsl's PhotonView.
struct ViewParams {
    float eye[2][5][4] = {};
    float viewAxis[3][4] = {};
    float proj[4] = {}, size[4] = {}, grid[4] = {}, reach[4] = {}, material[4] = {};
    float last[2][5][4] = {};
    float history[4] = {}, farHead[4] = {};
};
static_assert(sizeof(ViewParams) == (10u + 3u + 5u + 10u + 2u) * 16u, "PhotonView is thirty vec4s");
/// ...and its PhotonParams, the ray pass's uniform block.
struct Params {
    HitSetParams hit;
    ViewParams view;
};

void materialsInto(const GatherHost::MaterialTableAt &at, ViewParams &p) {
    std::memcpy(p.material, &at.rows, sizeof(at.rows));
    p.material[2] = float(at.slots);
    p.material[3] = at.refuse;
    p.reach[3] = at.arms;
}

void bindInto(VkWriteDescriptorSet *w, VkDescriptorSet set, unsigned at, VkDescriptorType type, const VkDescriptorBufferInfo *b,
              const VkDescriptorImageInfo *i) {
    w[at].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w[at].dstSet = set;
    w[at].dstBinding = at;
    w[at].descriptorCount = 1u;
    w[at].descriptorType = type;
    w[at].pBufferInfo = b;
    w[at].pImageInfo = i;
}
/// The bindings a job wrote, and no other: a job names only its own of the one set.
void updateSet(VkDevice dev, const VkWriteDescriptorSet (&w)[kBindings]) {
    VkWriteDescriptorSet made[kBindings];
    unsigned n = 0u;
    for (const VkWriteDescriptorSet &x : w)
        if (x.descriptorCount) made[n++] = x;
    vkUpdateDescriptorSets(dev, n, made, 0u, nullptr);
}
VkDescriptorBufferInfo wholeOf(Ogre::UavBufferPacked *b) {
    VkDescriptorBufferInfo i = { VK_NULL_HANDLE, 0u, b->getTotalSizeBytes() };
    detail::atomBufferOf(b, i.buffer, i.offset);
    return i;
}

Ogre::DescriptorSetUav::BufferSlot slotOf(Ogre::UavBufferPacked *b, Ogre::ResourceAccess::ResourceAccess access) {
    Ogre::DescriptorSetUav::BufferSlot s = Ogre::DescriptorSetUav::BufferSlot::makeEmpty();
    s.buffer = b;
    s.access = access;
    return s;
}

/// Every word of `t` (an integer image the solver left a job's to write) to `word`, by a transfer, never by a clearing job: a job still
/// building is put off.
void clearWords(VkCommandBuffer cmd, Ogre::TextureGpu *t, uint32_t word) {
    const VkPipelineStageFlags job = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, copy = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    b.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, job, copy, 0, 1u, &b, 0, nullptr, 0, nullptr);
    VkClearColorValue to{};
    for (uint32_t &x : to.uint32) x = word;
    const VkImageSubresourceRange all = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, t->getNumSlices() };
    vkCmdClearColorImage(cmd, static_cast<Ogre::VulkanTextureGpu *>(t)->getFinalTextureName(), VK_IMAGE_LAYOUT_GENERAL, &to, 1u, &all);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, copy, job, 0, 1u, &b, 0, nullptr, 0, nullptr);
}

/// One dispatch of an Ogre job of this module through the one door, its bindings taken off again (the job outlives a view).
/// With `ready` it is only ASKED FOR, bound as it will run (the permutation is the bindings'): `ready` ends false while one
/// asked for still builds in the background.
struct JobRun {
    Ogre::HlmsCompute *hc = nullptr;
    Ogre::RenderSystem *rs = nullptr;
    const void *key = nullptr;
    unsigned units = 0u;
    bool *ready = nullptr;
    Ogre::ResourceAccess::ResourceAccess imageAccess = Ogre::ResourceAccess::Write;
    Ogre::ConstBufferPacked *table = nullptr;   ///< the lobe's albedo (SpecularAlbedoBuffer.h), for the job that reads it
    void operator()(Ogre::HlmsComputeJob *job, const char *name, std::initializer_list<Ogre::TextureGpu *> textures,
                    std::initializer_list<Ogre::DescriptorSetUav::BufferSlot> buffers,
                    std::initializer_list<Ogre::TextureGpu *> images, unsigned x, unsigned y, unsigned z) const {
        Ogre::uint8 at = 0u;
        for (Ogre::TextureGpu *t : textures) {
            Ogre::DescriptorSetTexture2::TextureSlot s = Ogre::DescriptorSetTexture2::TextureSlot::makeEmpty();
            s.texture = t;
            job->setTexture(at++, s);
        }
        Ogre::uint8 uav = 0u;
        for (const Ogre::DescriptorSetUav::BufferSlot &s : buffers) job->_setUavBuffer(uav++, s);
        for (Ogre::TextureGpu *t : images) {
            Ogre::DescriptorSetUav::TextureSlot s = Ogre::DescriptorSetUav::TextureSlot::makeEmpty();
            s.texture = t;
            s.access = imageAccess;
            job->_setUavTexture(uav++, s);
        }
        if (table) job->setConstBuffer(0u, table);
        job->setNumThreadGroups((x + 7u) / 8u, (y + 7u) / 8u, z);
        if (ready)
            *ready = hc->requestAsync(job) != Ogre::HlmsCompute::AsyncPending && *ready;
        else {
            detail::monitor::CacheScope work(CacheKind::Gi, WorkReason::Camera, 0, name, rs, key);
            work.setUnits(units);
            detail::photonDispatch(hc, job, rs);
        }
        while (at) job->setTexture(--at, Ogre::DescriptorSetTexture2::TextureSlot::makeEmpty());
        job->clearUavBuffers();
        if (table) job->setConstBuffer(0u, nullptr);
        while (uav > buffers.size()) job->_setUavTexture(--uav, Ogre::DescriptorSetUav::TextureSlot::makeEmpty());
    }
};

}   // namespace

bool PhotonGather::makeShared(std::string &err) {
    if (mShared) return true;
    VkDevice dev = mHost.gatherDevice();
    VkDescriptorSetLayoutBinding b[kBindings] = {};
    hitSetLayout(kHitSlots, b);
    const auto own = [&](unsigned at, VkDescriptorType type) {
        b[at].descriptorType = type;
        b[at].descriptorCount = 1u;
    };
    own(kParams, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    own(kProbes, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    own(kAtlas, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
    own(kCounts, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    own(kInstances, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    own(kSamples, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);   // (the cards' and the far cache's: the screen's job names no such binding)
    own(kMarks, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    own(kFarIndex, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    own(kFarAtlas, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    own(kGlass, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    own(kAir, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    for (const unsigned at : { kNormals, kDepth, kRough, kLastTraced, kLastState, kLastSurface, kLastPicture, kLastDepth }) own(at, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    own(kTraced, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
    own(kTracedState, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
    for (unsigned i = 0; i < kBindings; ++i) {
        b[i].binding = i;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    detail::DescriptorPoolPlan plan;
    if (!plan.makeLayout(dev, b, kBindings, (5u * kMaxViews + kMaxScenes) * kRing, mLayout, err, "photon gather") ||
        !plan.create(dev, "photon gather", VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, mPool, err))
        return false;
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    const VkDescriptorSetLayout sets[2] = { mLayout, mHost.gatherMaterialsLayout() };   // (the second: a hit's maps)
    pli.setLayoutCount = 2u;
    pli.pSetLayouts = sets;
    if (vkCreatePipelineLayout(dev, &pli, nullptr, &mPipeLayout) != VK_SUCCESS) {
        err = "photon gather: vkCreatePipelineLayout failed";
        return false;
    }
    return mShared = true;
}

bool PhotonGather::makePipeline(Job job, std::string &err) {
    VkDevice dev = mHost.gatherDevice();
    const unsigned k = unsigned(job);
    const struct { const char *name; const uint32_t *code; size_t bytes; } of[5] = {
        { "photon trace", krq_photonTraceSpv, sizeof(krq_photonTraceSpv) },
        { "photon cards", krq_photonCardsSpv, sizeof(krq_photonCardsSpv) },
        { "photon far", krq_photonFarSpv, sizeof(krq_photonFarSpv) },
        { "photon glass", krq_photonGlassSpv, sizeof(krq_photonGlassSpv) },
        { "photon reflect", krq_photonReflectSpv, sizeof(krq_photonReflectSpv) } };
    const char *name = of[k].name;
    VkShaderModuleCreateInfo smi{};
    smi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smi.codeSize = of[k].bytes;
    smi.pCode = of[k].code;
    VkComputePipelineCreateInfo cpi{};
    cpi.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.pName = "main";
    cpi.layout = mPipeLayout;
    if (vkCreateShaderModule(dev, &smi, nullptr, &mModule[k]) != VK_SUCCESS ||
        (cpi.stage.module = mModule[k], mHost.gatherCreatePipeline(cpi, &mPipeline[k], name) != VK_SUCCESS)) {
        err = std::string(name) + ": the pipeline could not be made";
        return false;
    }
    return true;
}

void PhotonGather::notePipelineFailed(const std::string &why) {
    if (mFailed) return;
    mFailed = true;
    Ogre::LogManager::getSingleton().logMessage("Jahshaka: the new gather is off: " + why);
}

bool PhotonGather::fit(Buffer &b, VkDeviceSize bytes, VkBufferUsageFlags usage, bool host, std::string &err) {
    if (b.buffer && b.bytes >= bytes) return true;
    if (b.buffer) mHost.gatherRetireBuffer(b.buffer, b.memory);
    b = Buffer();
    if (!mHost.gatherMakeBuffer(bytes, usage, host, b.buffer, b.memory, host ? &b.mapped : nullptr, err)) return false;
    b.bytes = bytes;
    return true;
}

// The far cache as every ray job reads it: its marks written, its index and atlas read.
bool PhotonGather::bindFar(FarWrite &out, VkWriteDescriptorSet *w, VkDescriptorSet set, const Far &f) {
    const VkImageView index = mHost.gatherView(f.index, detail::RayViewKind::Sampled), atlas = mHost.gatherView(f.atlas, detail::RayViewKind::Sampled);
    if (!mHost.gatherInputsMade("photon far cache", { index, atlas })) return false;
    out.marks = wholeOf(f.marks);
    out.index = { mHost.gatherPointSampler(), index, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    out.atlas = { mHost.gatherLinearSampler(), atlas, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    bindInto(w, set, kMarks, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &out.marks, nullptr);
    bindInto(w, set, kFarIndex, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, &out.index);
    bindInto(w, set, kFarAtlas, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, &out.atlas);
    return true;
}
void PhotonGather::farTransitions(Ogre::BarrierSolver &solver, Ogre::ResourceTransitionArray &trans, const Far &f) {
    const Ogre::uint8 stage = 1u << Ogre::GPT_COMPUTE_PROGRAM;
    solver.resolveTransition(trans, f.marks, Ogre::ResourceAccess::ReadWrite, stage);
    for (Ogre::TextureGpu *t : { f.index, f.atlas })
        solver.resolveTransition(trans, t, Ogre::ResourceLayout::Texture, Ogre::ResourceAccess::Read, stage);
}

bool PhotonGather::makeSet(VkDescriptorSet &set, std::string &err) {
    VkDescriptorSetAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    ai.descriptorPool = mPool;
    ai.descriptorSetCount = 1u;
    ai.pSetLayouts = &mLayout;
    if (vkAllocateDescriptorSets(mHost.gatherDevice(), &ai, &set) == VK_SUCCESS) return true;
    err = "photon gather: no descriptor set";
    return false;
}

bool PhotonGather::ensure(View &v, const GatherInputs &in, unsigned stride, std::string &err) {
    const unsigned layers = in.stereo ? 2u : 1u;
    const bool same = v.probes && v.sceneId == in.scene->historyId() && v.w == in.width && v.h == in.height && v.layers == layers;
    if (same && v.stride == stride) return true;
    // ANOTHER DENSITY (a live change of the tier) IS ANOTHER GRID, NOT ANOTHER PICTURE: the pixels' light and its mean stay, and are what is
    // drawn until the new grid's first
    if (same) {
        dropGrid(v);
        v.still = 0u;
        v.rests = false;
    } else
        drop(v);
    v.sceneId = in.scene->historyId();
    v.w = in.width;
    v.h = in.height;
    v.layers = layers;
    v.stride = stride;
    v.gridW = (v.w + stride - 1u) / stride;
    v.gridH = (v.h + stride - 1u) / stride;
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    static unsigned sSerial = 0u;
    const std::string serial = std::to_string(++sSerial);
    const auto texture = [&](const char *name, Ogre::PixelFormatGpu format, unsigned w, unsigned h, bool screen) {
        Ogre::TextureGpu *x = rs->getTextureGpuManager()->createTexture(
            name + serial, Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::Uav,
            screen && in.stereo ? Ogre::TextureTypes::Type2DArray : Ogre::TextureTypes::Type2D);
        x->setResolution(w, h, screen ? layers : 1u);
        x->setPixelFormat(format);
        x->setNumMipmaps(1u);
        x->_transitionTo(Ogre::GpuResidency::Resident, nullptr);
        return x;
    };
    v.atlas = texture("JahPhotonProbes/", Ogre::PFG_RGBA16_FLOAT, v.gridW * kProbeSide, v.gridH * kProbeSide * layers, false);
    v.directional = texture("JahPhotonDirectional/", Ogre::PFG_RGBA16_FLOAT, v.gridW * kProbeSide, v.gridH * kProbeSide * layers, false);
    Ogre::VaoManager *vao = rs->getVaoManager();
    v.probes = vao->createUavBuffer(v.gridW * v.gridH * layers, kProbeBytes, 0, nullptr, false);
    v.sh = vao->createUavBuffer(v.gridW * v.gridH * layers, kShBytes, 0, nullptr, false);
    if (same) return true;
    v.irradiance = texture("JahPhotonIrradiance/", Ogre::PFG_RGBA16_FLOAT, v.w, v.h, true);
    v.skyVis = texture("JahPhotonSkyVis/", Ogre::PFG_R8_UNORM, v.w, v.h, true);
    for (unsigned k = 0; k < 2u; ++k) {
        const std::string half = std::to_string(k) + "/";
        v.mean[k] = texture(("JahPhotonMean" + half).c_str(), Ogre::PFG_RGBA16_FLOAT, v.w, v.h, true);
        v.surface[k] = texture(("JahPhotonSurface" + half).c_str(), Ogre::PFG_RG16_FLOAT, v.w, v.h, true);
        v.rough[k] = texture(("JahPhotonRough" + half).c_str(), Ogre::PFG_RG32_UINT, v.w, v.h, true);
    }
    for (unsigned i = 0; i < kRing; ++i) {
        if (!fit(v.params[i], sizeof(Params), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, err) ||
            !fit(v.counts[i], sizeof(Rays), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, err))
            return false;
        std::memset(v.counts[i].mapped, 0, sizeof(Rays));
        if (!makeSet(v.sets[i], err)) return false;
    }
    v.view = vao->createUavBuffer(1u, sizeof(ViewParams), 0, nullptr, false);
    v.errors = vao->createUavBuffer(kViewCounts, sizeof(uint32_t), 0, nullptr, false);
    return true;
}

void PhotonGather::dropGrid(View &v) {
    for (Ogre::UavBufferPacked **b : { &v.probes, &v.sh }) {
        if (*b) mHost.gatherRenderSystem()->getVaoManager()->destroyUavBuffer(*b);   // (Ogre's own delayed destruction)
        *b = nullptr;
    }
    for (Ogre::TextureGpu **t : { &v.atlas, &v.directional }) {
        if (*t) mHost.gatherRetireTexture(*t);
        *t = nullptr;
    }
}

void PhotonGather::drop(View &v) {
    unbind(v);   // (the listener holds the textures this view is about to retire)
    const auto retire = [this](Buffer &b) {
        if (b.buffer) mHost.gatherRetireBuffer(b.buffer, b.memory);
    };
    for (unsigned i = 0; i < kRing; ++i) {
        retire(v.params[i]);
        retire(v.counts[i]);
        retire(v.rowOfSlot[i]);
        if (v.sets[i]) mHost.gatherRetireSet(v.sets[i], mPool);
    }
    for (Ogre::UavBufferPacked *b : { v.view, v.errors })
        if (b) mHost.gatherRenderSystem()->getVaoManager()->destroyUavBuffer(b);
    dropGrid(v);
    dropReflect(v);
    for (Ogre::TextureGpu *t : { v.irradiance, v.skyVis, v.mean[0], v.mean[1], v.surface[0], v.surface[1], v.rough[0], v.rough[1] })
        if (t) mHost.gatherRetireTexture(t);
    v = View();
}

void PhotonGather::dropReflect(View &v) {
    for (unsigned i = 0; i < kRing; ++i) {
        for (Buffer *b : { &v.reflectCounts[i], &v.reflectMedia[i] }) {
            if (b->buffer) mHost.gatherRetireBuffer(b->buffer, b->memory);
            *b = Buffer();
        }
        if (v.reflectSets[i]) mHost.gatherRetireSet(v.reflectSets[i], mPool);
        v.reflectSets[i] = VK_NULL_HANDLE;
    }
    for (Ogre::TextureGpu **t : { &v.traced, &v.tracedMean[0], &v.tracedMean[1], &v.tracedState[0], &v.tracedState[1] }) {
        if (*t) mHost.gatherRetireTexture(*t);
        *t = nullptr;
    }
    v.tracedAt = 0u;
    v.reflectSe = -1.0f;
    v.lastReflect = Rays();
}

void PhotonGather::drop(Glass &g) {
    for (unsigned i = 0; i < kRing; ++i) {
        for (Buffer *b : { &g.params[i], &g.block[i], &g.rowOfSlot[i] })
            if (b->buffer) mHost.gatherRetireBuffer(b->buffer, b->memory);
        if (g.sets[i]) mHost.gatherRetireSet(g.sets[i], mPool);
    }
    g = Glass();
}

void PhotonGather::chainGone(const void *key) {
    for (unsigned which = 0; which < 2u; ++which)
        if (const auto g = mGlass.find({ key, which }); g != mGlass.end()) {
            drop(g->second);
            mGlass.erase(g);
        }
    const auto it = mViews.find(key);
    if (it == mViews.end()) return;
    unbind(it->second);
    dropReflect(it->second);
    it->second.lastPicture = false;
}

void PhotonGather::forget(const void *key) {
    chainGone(key);
    auto it = mViews.find(key);
    if (it == mViews.end()) return;
    drop(it->second);
    mViews.erase(it);
}

void PhotonGather::forgetScene(const detail::OgreScene *scene) {
    for (auto it = mViews.begin(); it != mViews.end();) {
        if (it->second.sceneId != scene->historyId()) { ++it; continue; }
        drop(it->second);
        it = mViews.erase(it);
    }
    for (auto g = mGlass.begin(); g != mGlass.end();) {
        if (g->second.sceneId != scene->historyId()) { ++g; continue; }
        drop(g->second);
        g = mGlass.erase(g);
    }
    if (const auto c = mCards.find(scene->historyId()); c != mCards.end()) {
        drop(c->second);
        mCards.erase(c);
    }
    if (const auto f = mFar.find(scene->historyId()); f != mFar.end()) {
        drop(f->second);
        mFar.erase(f);
    }
}

void PhotonGather::drop(Cards &c) {
    for (unsigned i = 0; i < kRing; ++i) {
        for (Buffer *b : { &c.params[i], &c.counts[i], &c.rowOfSlot[i] })
            if (b->buffer) mHost.gatherRetireBuffer(b->buffer, b->memory);
        if (c.sets[i]) mHost.gatherRetireSet(c.sets[i], mPool);
    }
    for (Ogre::UavBufferPacked *b : { c.view, c.visits, c.samples, c.errors })
        if (b) mHost.gatherRenderSystem()->getVaoManager()->destroyUavBuffer(b);
    c = Cards();
}

void PhotonGather::cardCounts(const detail::OgreScene *scene, CardCacheStatus::BounceCounts &out) const {
    const auto c = mCards.find(scene->historyId());
    if (c != mCards.end()) out = c->second.sum;
}

void PhotonGather::close() {
    for (auto &kv : mViews) drop(kv.second);
    mViews.clear();
    for (auto &kv : mCards) drop(kv.second);
    mCards.clear();
    for (auto &kv : mFar) drop(kv.second);
    mFar.clear();
    for (auto &kv : mGlass) drop(kv.second);
    mGlass.clear();
    VkDevice dev = mHost.gatherDevice();
    for (VkPipeline &p : mPipeline) {
        if (p) vkDestroyPipeline(dev, p, nullptr);
        p = VK_NULL_HANDLE;
    }
    for (VkShaderModule &m : mModule) {
        if (m) vkDestroyShaderModule(dev, m, nullptr);
        m = VK_NULL_HANDLE;
    }
    if (mPipeLayout) vkDestroyPipelineLayout(dev, mPipeLayout, nullptr);
    if (mPool) vkDestroyDescriptorPool(dev, mPool, nullptr);
    if (mLayout) vkDestroyDescriptorSetLayout(dev, mLayout, nullptr);
    mPipeLayout = VK_NULL_HANDLE;
    mPool = VK_NULL_HANDLE;
    mLayout = VK_NULL_HANDLE;
    mShared = false;
}

PhotonGather::Status PhotonGather::status(const detail::OgreScene *scene) const {
    Status s;
    bool any = false;
    for (const auto &kv : mViews) {
        const View &v = kv.second;
        if (v.sceneId != scene->historyId()) continue;
        s.rays.traced += v.last.traced;
        s.rays.hits += v.last.hits;
        s.rays.noCard += v.last.noCard;
        s.rays.sky += v.last.sky;
        s.rays.back += v.last.back;
        s.rays.far += v.last.far;
        s.rays.calls += v.last.calls;
        s.rays.refused += v.last.refused;
        s.reflect.texels += v.lastReflect.texels;
        s.reflect.calls += v.lastReflect.calls;
        const unsigned at = v.still > v.cap ? v.still - v.cap : 0u;
        s.framesAtCap = any ? std::min(s.framesAtCap, at) : at;
        const unsigned reflectAt = v.still > kReflectFrames ? v.still - kReflectFrames : 0u;
        s.reflectAtCap = any ? std::min(s.reflectAtCap, reflectAt) : reflectAt;
        s.se = std::max(s.se, v.se);
        s.meanFrames = any ? std::min(s.meanFrames, v.meanFrames) : v.meanFrames;
        s.restarts = std::max(s.restarts, v.restarts);
        s.unlit = std::max(s.unlit, v.unlit);
        s.cuts = std::max(s.cuts, v.cuts);
        s.farPixels += v.farPixels;
        s.roughSe = std::max(s.roughSe, v.roughSe);
        s.reflectSe = std::max(s.reflectSe, v.reflectSe);
        s.ran = s.ran || v.frame;
        any = true;
    }
    return s;
}

bool PhotonGather::stillOf(const void *key, unsigned &still, unsigned &gatherCap, unsigned &reflectCap) const {
    const auto it = mViews.find(key);
    if (it == mViews.end() || !it->second.frame) return false;
    still = it->second.still;
    gatherCap = it->second.cap;
    reflectCap = it->second.tracedAt ? kReflectFrames : 0u;
    return true;
}

void PhotonGather::bind(const void *key, unsigned w, unsigned h) {
    const auto it = mViews.find(key);
    if (it == mViews.end() || !it->second.irradiance || it->second.w != w || it->second.h != h) return;
    it->second.boundFrame = mHost.gatherFrameNow();
    bindAgain(key);
}

void PhotonGather::bindAgain(const void *key) const {
    const auto it = mViews.find(key);
    if (it == mViews.end() || !it->second.irradiance || it->second.boundFrame != mHost.gatherFrameNow()) return;
    const View &v = it->second;
    detail::FogHlmsListener::ProbeGatherBind b;
    b.irradiance = v.irradiance;
    b.skyVis = v.skyVis;
    b.roughSpec = v.rough[(v.frame & 1u) ^ 1u];   // (the half the last frame wrote)
    b.traced = v.traced;
    detail::FogHlmsListener::setProbeGather(v.sceneMgr, b);
}

void PhotonGather::release(const void *key) const {
    const auto it = mViews.find(key);
    if (it != mViews.end()) unbind(it->second);
}

void PhotonGather::unbind(const View &v) {
    if (v.sceneMgr && v.irradiance && detail::FogHlmsListener::probeGather(v.sceneMgr).irradiance == v.irradiance)
        detail::FogHlmsListener::setProbeGather(v.sceneMgr, detail::FogHlmsListener::ProbeGatherBind());
}

bool PhotonGather::inputMoved(const View &v, const GatherInputs &in, unsigned long long key, unsigned long long close) {
    const detail::PhotonComponent &ph = in.scene->photon();
    bool moved = v.restartKey != key || close > v.inputClose + 1u;
    if (close == v.inputClose + 1u) {
        const GiChangedRegions &list = ph.changedRegions();
        moved = moved || list.overflow || list.restart;
        for (const GiChangedRegion &r : list.regions)
            moved = moved || (r.kind != GiRegionKind::Slab && r.kind != GiRegionKind::Card);
    }
    return moved;
}

PhotonGather::View *PhotonGather::viewOf(const void *key, const GatherInputs &in, std::string &err) {
    if (mViews.find(key) == mViews.end() && mViews.size() >= kMaxViews) return nullptr;
    View &v = mViews[key];
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    const Ogre::TextureGpu *had = v.irradiance;
    const unsigned stride = in.tuning.probeStride ? in.tuning.probeStride : in.facts.stride;
    if (!ensure(v, in, std::max(stride, 1u), err)) { drop(v); return nullptr; }
    v.sceneMgr = in.sceneMgr;
    // WHAT A PASS READS OF A NEW IMAGE: no light, the whole sky seen
    std::vector<std::pair<Ogre::TextureGpu *, uint32_t>> made;
    if (v.irradiance != had) {
        const float whole = 1.0f;
        uint32_t sky;
        std::memcpy(&sky, &whole, sizeof(sky));
        made = { { v.irradiance, 0u }, { v.skyVis, sky }, { v.rough[0], kRgbNone }, { v.rough[1], kRgbNone } };
    }
    // THE TRACED REFLECTION's OWN, held while the view traces one
    if (!in.reflect && v.traced) dropReflect(v);
    if (in.reflect && !v.traced) {
        static unsigned sSerial = 0u;
        for (unsigned i = 0; i < kRing; ++i) {
            if (!fit(v.reflectCounts[i], sizeof(Rays), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, err) ||
                !fit(v.reflectMedia[i], sizeof(GlassJob::Block), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, err) || !makeSet(v.reflectSets[i], err)) {
                drop(v);
                return nullptr;
            }
            std::memset(v.reflectCounts[i].mapped, 0, sizeof(Rays));
        }
        for (Ogre::TextureGpu **t : { &v.traced, &v.tracedMean[0], &v.tracedMean[1], &v.tracedState[0], &v.tracedState[1] }) {
            *t = rs->getTextureGpuManager()->createTexture("JahPhotonTraced/" + std::to_string(++sSerial), Ogre::GpuPageOutStrategy::Discard,
                                                           Ogre::TextureFlags::Uav,
                                                           in.stereo ? Ogre::TextureTypes::Type2DArray : Ogre::TextureTypes::Type2D);
            (*t)->setResolution(v.w, v.h, v.layers);
            (*t)->setPixelFormat(t == &v.tracedState[0] || t == &v.tracedState[1] ? Ogre::PFG_R32_UINT : Ogre::PFG_RG32_UINT);
            (*t)->setNumMipmaps(1u);
            (*t)->_transitionTo(Ogre::GpuResidency::Resident, nullptr);
        }
        made.push_back({ v.traced, kRgbNone });
    }
    VkCommandBuffer cmd = made.empty() ? VK_NULL_HANDLE : mHost.gatherFrameCmd();
    if (!cmd) return &v;
    rs->endRenderPassDescriptor();
    const auto all = [&](Ogre::ResourceLayout::Layout layout, Ogre::ResourceAccess::ResourceAccess access, Ogre::GpuProgramType stage) {
        Ogre::ResourceTransitionArray trans;
        for (const auto &t : made) rs->getBarrierSolver().resolveTransition(trans, t.first, layout, access, 1u << stage);
        rs->executeResourceTransition(trans);
    };
    all(Ogre::ResourceLayout::Uav, Ogre::ResourceAccess::Write, Ogre::GPT_COMPUTE_PROGRAM);
    cmd = mHost.gatherFrameCmd();
    for (const auto &t : made) clearWords(cmd, t.first, t.second);
    all(Ogre::ResourceLayout::Texture, Ogre::ResourceAccess::Read, Ogre::GPT_FRAGMENT_PROGRAM);
    return &v;
}

void PhotonGather::hold(const void *key, const GatherInputs &in) {
    std::string err;
    if (mFailed) return;
    detail::PhotonComponent::GiRegion region(detail::PhotonComponent::RegionKind::Graphics);
    if (!makeShared(err) || !viewOf(key, in, err))
        if (!err.empty()) notePipelineFailed(err);
}

Ogre::TextureGpu *PhotonGather::skyVisOf(const void *key) const {
    const auto it = mViews.find(key);
    return it == mViews.end() ? nullptr : it->second.skyVis;
}

bool PhotonGather::record(const void *key, const GatherInputs &in, bool unweighted) {
    std::string err;
    if (mFailed) return true;
    const auto fail = [&](const std::string &why) {
        notePipelineFailed(why);
        return true;
    };
    if (!mPipeline[0] && !(makeShared(err) && makePipeline(Job::Trace, err))) return fail(err);
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    Ogre::HlmsCompute *hc = Ogre::Root::getSingleton().getHlmsManager()->getComputeHlms();
    Ogre::HlmsComputeJob *place = hc->findComputeJobNoThrow("Jahshaka/PhotonPlace");
    Ogre::HlmsComputeJob *filter = hc->findComputeJobNoThrow("Jahshaka/PhotonFilter");
    Ogre::HlmsComputeJob *integrate = hc->findComputeJobNoThrow("Jahshaka/PhotonIntegrate");
    Ogre::HlmsComputeJob *smooth = hc->findComputeJobNoThrow("Jahshaka/PhotonReflect");
    if (!place || !filter || !integrate || !smooth) return fail("a Jahshaka/Photon* job is missing");
    if (!hitSetInputsMade(mHost, "photon gather", in.hits)) return true;
    const detail::GpuScene &gs = in.scene->gpuScene();
    Ogre::UavBufferPacked *instances = gs.live() ? gs.instanceBuffer() : nullptr;
    GatherHost::MaterialTableAt materials;
    if (!in.normals || !in.depth || !in.shadowRough || !instances || !mHost.gatherMaterials(materials)) return true;
    View *held = viewOf(key, in, err);
    if (!held) return err.empty() ? true : fail(err);
    View &v = *held;
    detail::PhotonComponent::GiRegion region(detail::PhotonComponent::RegionKind::Graphics);
    Far *far = farOf(in.scene);
    if (!far) return true;
    if (in.reflect && in.reflectReady && !mPipeline[4] && !makePipeline(Job::Reflect, err)) return fail(err);
    const bool reflect = in.reflect && in.reflectReady;
    integrate->setProperty("jah_traced", in.reflect ? 1 : 0);
    smooth->setProperty("jah_reflect_side", std::max(in.reflect, 1u));

    // THE OGRE JOBS, their bindings said once: asked for first, dispatched below
    using Access = Ogre::ResourceAccess::ResourceAccess;
    const unsigned ring = v.frame % kRing, half = v.frame & 1u, probes = v.gridW * v.gridH * v.layers;
    const auto runPlace = [&](const JobRun &run) {
        run(place, "photon.place", { in.normals, in.depth },
            { slotOf(v.view, Access::Read), slotOf(v.probes, Access::Write) }, {}, v.gridW, v.gridH, v.layers);
    };
    const auto runFilter = [&](const JobRun &run) {
        run(filter, "photon.filter", { v.atlas },
            { slotOf(v.view, Access::Read), slotOf(v.probes, Access::Read), slotOf(v.sh, Access::Write),
              slotOf(v.errors, Access::ReadWrite) },
            { v.directional }, v.gridW, v.gridH, v.layers);
    };
    const auto runSmooth = [&](const JobRun &run) {
        run(smooth, "photon.reflect.filter", { in.normals, in.depth, in.shadowRough, v.tracedMean[half], v.tracedState[half] },
            { slotOf(v.view, Access::Read), slotOf(v.errors, Access::ReadWrite) }, { v.traced }, v.w, v.h, v.layers);
    };
    const auto runIntegrate = [&](JobRun run) {
        run.table = Ogre::SpecularAlbedo::constBuffer(rs->getVaoManager());
        run(integrate, "photon.integrate",
            { in.normals, in.depth, v.mean[half ^ 1u], v.surface[half ^ 1u], far->index, far->atlas, v.directional, in.shadowRough, v.rough[half ^ 1u],
              in.reflect ? v.traced : v.rough[half ^ 1u] },
            { slotOf(v.view, Access::Read), slotOf(v.probes, Access::Read), slotOf(v.sh, Access::Read),
              slotOf(v.errors, Access::ReadWrite) },
            { v.irradiance, v.skyVis, v.mean[half], v.surface[half], v.rough[half] }, v.w, v.h, v.layers);
    };
    // A FRAME ONE OF THEM STILL BUILDS ON MAKES NO LIGHT: nothing is dispatched and the view keeps its last frame whole. Asked
    // where the fork would put a dispatch off (HlmsCompute::dispatch's own condition); elsewhere it builds in the frame.
    if (hc->getDeferredDispatch() || Ogre::HlmsCompute::_getInAsyncWorkspace()) {
        bool ready = true;
        const JobRun ask = { hc, rs, key, probes, &ready };
        runPlace(ask);
        runFilter(ask);
        if (in.reflect) runSmooth(ask);
        runIntegrate(ask);
        if (!ready) return false;
    }

    // THE VIEW's STATE MOVES AT THE END ALONE (below the integrate): a return before it leaves the last frame's
    unsigned geomSlots = 0u;
    if (in.hits.geomRows && in.hits.geomRowOfSlot && !in.hits.geomRowOfSlot->empty()) {
        const VkDeviceSize bytes = VkDeviceSize(in.hits.geomRowOfSlot->size()) * sizeof(uint32_t);
        if (!fit(v.rowOfSlot[ring], bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, err)) return fail(err);
        std::memcpy(v.rowOfSlot[ring].mapped, in.hits.geomRowOfSlot->data(), size_t(bytes));
        geomSlots = unsigned(in.hits.geomRowOfSlot->size());
    }
    Params all{};
    hitSetParams(in.hits, geomSlots, all.hit, HitReader::View);
    all.hit.hitList[2] = float(gs.slotCount());   // (the instance table is bound whether a hit list is or not)
    ViewParams &p = all.view;
    std::memcpy(p.eye[0][0], in.camPos, sizeof(in.camPos));
    std::memcpy(p.eye[1][0], in.camPos2, sizeof(in.camPos2));
    const float *axes[2][4] = { { in.rayTL, in.rayRight, in.rayDown, in.fwd },
                                { in.rayTL2, in.rayRight2, in.rayDown2, in.fwd2 } };
    for (int e = 0; e < 2; ++e)
        for (int k = 0; k < 4; ++k) std::memcpy(p.eye[e][k + 1], axes[e][k], 3u * sizeof(float));
    std::memcpy(p.viewAxis[0], in.viewAxisX, sizeof(in.viewAxisX));
    std::memcpy(p.viewAxis[1], in.viewAxisY, sizeof(in.viewAxisY));
    std::memcpy(p.viewAxis[2], in.viewAxisZ, sizeof(in.viewAxisZ));
    p.proj[0] = in.projA;
    p.proj[1] = in.projB;
    p.proj[2] = in.pointSnapPx;
    p.proj[3] = std::max(0.0f, in.drawnCutFootprints);
    p.size[0] = float(v.w);
    p.size[1] = float(v.h);
    p.size[2] = float(v.layers);
    p.size[3] = float(v.stride);
    p.grid[0] = float(v.gridW);
    p.grid[1] = float(v.gridH);
    p.grid[2] = float(v.moving.index(v.frame, v.sceneId, v.w, v.h));
    // THE MEAN: a camera cut restarts it; every other move is followed pixel by pixel
    const unsigned long long close = in.scene->photon().regionCloseSerial();
    const unsigned long long restartKey = in.scene->photon().gatherRestartKey(/*voxels=*/false);
    const bool moved = inputMoved(v, in, restartKey, close) || !v.frame || std::memcmp(v.eyes, p.eye, sizeof(v.eyes)) != 0;
    const auto &was = v.eyes[0], &now = p.eye[0];
    const bool follows = v.frame && !isCameraCut(was[0], was[2], was[3], was[4], now[0], now[2], now[3], now[4]);
    if (v.frame && !follows) ++v.cuts;
    std::memcpy(p.last, v.eyes, sizeof(p.last));
    // THE MEAN's VARIANCE over one frame's, as if no pixel had lost its history since the last cut: 1 at its first frame, 1 / n
    // up to the cap, then to the cap's own 1 / ( 2N - 1 ). Published as the count h that jahProbeRelSe reads it from.
    // THE CAP, one for the view's two eyes. (`still` past the first cap: the word read is a frame late, and a change clears it at once)
    const unsigned cap = in.tuning.historyFrames ? in.tuning.historyFrames : kCapFrames;
    const bool rests = !moved && follows && !in.tuning.historyFrames && (v.rests || (in.converged && v.still >= cap));
    const unsigned meanCap = rests ? kRestFrames : cap, meanFrames = follows ? std::min(v.meanFrames + 1u, meanCap) : 1u;
    const float blend = 1.0f / float(meanFrames), meanVar = (1.0f - blend) * (1.0f - blend) * v.meanVar + blend * blend;
    p.grid[3] = 0.5f * (1.0f / meanVar + 1.0f);
    p.history[0] = float(meanCap);
    p.history[1] = follows ? 1.0f : 0.0f;
    p.history[2] = unweighted ? 1.0f : 0.0f;
    p.history[3] = in.tuning.filterOff ? 0.0f : 1.0f;
    {   // the near ray ends where the far cache does (FarLattice.h nearRay); past it the far copies, to the far plane
        const float farPlane = in.farClip > 0.0f ? in.farClip : 1000.0f;
        p.reach[0] = float(far::nearRay(in.scene->photon().giParams().quality == GiQuality::Low ? far::kLevelsLow : far::kLevels, farPlane));
        p.reach[1] = std::max(0.001f, p.reach[0] - std::max(0.0f, in.farOverlap));
        p.reach[2] = farPlane > p.reach[0] ? farPlane : 0.0f;
    }
    far->marksInto(p.farHead);
    materialsInto(materials, p);
    std::memcpy(v.params[ring].mapped, &all, sizeof(all));

    // THE RAYS' BINDINGS
    const VkImageView atlas = mHost.gatherView(v.atlas, detail::RayViewKind::Storage);
    if (!mHost.gatherInputsMade("photon gather", { atlas })) return true;
    VkWriteDescriptorSet w[kBindings] = {};
    HitSetWrite hitWrite;
    if (!hitWrite.write(mHost, v.sets[ring], kHitSlots, in.hits, geomSlots ? v.rowOfSlot[ring].buffer : VK_NULL_HANDLE, w,
                        err))
        return true;
    VkDescriptorBufferInfo bufs[4] = { { v.params[ring].buffer, 0u, VK_WHOLE_SIZE },
                                       { VK_NULL_HANDLE, 0u, v.probes->getTotalSizeBytes() },
                                       { v.counts[ring].buffer, 0u, VK_WHOLE_SIZE },
                                       { VK_NULL_HANDLE, 0u, instances->getTotalSizeBytes() } };
    detail::atomBufferOf(instances, bufs[3].buffer, bufs[3].offset);
    detail::atomBufferOf(v.probes, bufs[1].buffer, bufs[1].offset);
    const VkDescriptorImageInfo img = { VK_NULL_HANDLE, atlas, VK_IMAGE_LAYOUT_GENERAL };
    FarWrite farWrite;
    const auto put = [&](unsigned at, VkDescriptorType type, const VkDescriptorBufferInfo *b, const VkDescriptorImageInfo *i) {
        bindInto(w, v.sets[ring], at, type, b, i);
    };
    put(kParams, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &bufs[0], nullptr);
    put(kProbes, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[1], nullptr);
    put(kCounts, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[2], nullptr);
    put(kInstances, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[3], nullptr);
    put(kAtlas, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &img);
    if (!bindFar(farWrite, w, v.sets[ring], *far)) return true;
    updateSet(mHost.gatherDevice(), w);
    if (reflect) {   // (the same rays' world, the screen's surface in the probes' place, its own counts)
        const VkImageView normals = mHost.gatherView(in.normals, detail::RayViewKind::LayerSampled), depth = mHost.gatherView(in.depth, detail::RayViewKind::LayerSampled),
                          rough = mHost.gatherView(in.shadowRough, detail::RayViewKind::LayerSampled), mean = mHost.gatherView(v.tracedMean[half], detail::RayViewKind::LayerStorage),
                          state = mHost.gatherView(v.tracedState[half], detail::RayViewKind::LayerStorage),
                          lastMean = mHost.gatherView(v.tracedMean[half ^ 1u], detail::RayViewKind::LayerSampled),
                          lastState = mHost.gatherView(v.tracedState[half ^ 1u], detail::RayViewKind::LayerSampled),
                          lastSurface = mHost.gatherView(v.surface[half ^ 1u], detail::RayViewKind::LayerSampled),
                          lastPicture = in.lastPicture ? mHost.gatherView(in.lastPicture, detail::RayViewKind::LayerSampled) : lastSurface,
                          lastDepth = in.lastPicture ? mHost.gatherView(in.lastDepth, detail::RayViewKind::LayerSampled) : lastSurface;
        if (!mHost.gatherInputsMade("photon reflect", { normals, depth, rough, mean, state, lastMean, lastState, lastSurface, lastPicture, lastDepth, in.reflectAirView })) return true;
        GlassJob::Block media;
        media.list[0] = float(in.reflect);
        media.list[1] = v.tracedAt && v.tracedAt == v.frame && v.tracedSide == in.reflect ? 1.0f : 0.0f;   // (the last frame traced too)
        media.list[2] = in.lastPicture && v.lastPicture ? in.reflectScreen : 0.0f;
        media.list[3] = in.reflectStill ? 1.0f : 0.0f;
        std::memcpy(media.fog, in.reflectFog, sizeof(media.fog));
        std::memcpy(v.reflectMedia[ring].mapped, &media, sizeof(media));
        w[kProbes].descriptorCount = w[kAtlas].descriptorCount = 0u;
        for (VkWriteDescriptorSet &x : w) x.dstSet = v.reflectSets[ring];
        const VkDescriptorBufferInfo counts = { v.reflectCounts[ring].buffer, 0u, VK_WHOLE_SIZE }, block = { v.reflectMedia[ring].buffer, 0u, VK_WHOLE_SIZE };
        const VkSampler point = mHost.gatherPointSampler();
        const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        const VkDescriptorImageInfo images[11] = { { mHost.gatherLinearSampler(), in.reflectAirView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                                  { point, normals, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                                  { point, depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                                  { point, rough, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
                                                  { VK_NULL_HANDLE, mean, VK_IMAGE_LAYOUT_GENERAL },
                                                  { VK_NULL_HANDLE, state, VK_IMAGE_LAYOUT_GENERAL },
                                                  { point, lastMean, read }, { point, lastState, read }, { point, lastSurface, read },
                                                  { point, lastPicture, read }, { point, lastDepth, read } };
        bindInto(w, v.reflectSets[ring], kCounts, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &counts, nullptr);
        bindInto(w, v.reflectSets[ring], kGlass, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &block, nullptr);
        for (unsigned k = 0; k < 11u; ++k)
            bindInto(w, v.reflectSets[ring], kAir + k, kAir + k == kTraced || kAir + k == kTracedState ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, &images[k]);
        updateSet(mHost.gatherDevice(), w);
    }

    // THE PLACEMENT: an eye a slice, both in the one dispatch
    rs->endRenderPassDescriptor();
    v.view->upload(&p, 0u, 1u);
    const JobRun run = { hc, rs, key, probes };
    runPlace(run);

    // THE RAYS. THE LAYOUTS, before the command buffer is taken (a transition may roll the queue over to a new one)
    {
        Ogre::BarrierSolver &solver = rs->getBarrierSolver();
        Ogre::ResourceTransitionArray trans;
        solver.resolveTransition(trans, v.probes, Ogre::ResourceAccess::Read, 1u << Ogre::GPT_COMPUTE_PROGRAM);
        farTransitions(solver, trans, *far);
        solver.resolveTransition(trans, instances, Ogre::ResourceAccess::Read, 1u << Ogre::GPT_COMPUTE_PROGRAM);
        solver.resolveTransition(trans, v.atlas, Ogre::ResourceLayout::Uav, Ogre::ResourceAccess::Write,
                                 1u << Ogre::GPT_COMPUTE_PROGRAM);
        hitSetTransitions(solver, trans, in.hits);
        if (in.reflect)
            for (Ogre::TextureGpu *t : { v.tracedMean[half], v.tracedState[half] })
                solver.resolveTransition(trans, t, Ogre::ResourceLayout::Uav, Ogre::ResourceAccess::Write, 1u << Ogre::GPT_COMPUTE_PROGRAM);
        for (Ogre::TextureGpu *t : { in.normals, in.depth, in.shadowRough, in.reflectAir, v.tracedMean[half ^ 1u], v.tracedState[half ^ 1u], v.surface[half ^ 1u], in.lastPicture, in.lastDepth })
            if (reflect && t) solver.resolveTransition(trans, t, Ogre::ResourceLayout::Texture, Ogre::ResourceAccess::Read, 1u << Ogre::GPT_COMPUTE_PROGRAM);
        rs->executeResourceTransition(trans);
    }
    VkCommandBuffer cmd = mHost.gatherFrameCmd();
    if (!cmd) return true;
    mHost.gatherClearDummies(cmd);
    std::memcpy(&v.last, v.counts[ring].mapped, sizeof(Rays));   // (the frame kRing ago: the card has finished it)
    std::memset(v.counts[ring].mapped, 0, sizeof(Rays));
    {
        detail::monitor::CacheScope work(CacheKind::Gi, WorkReason::Camera, 0, "photon.trace", rs, key);
        work.setUnits(probes);
        const VkDescriptorSet sets[2] = { v.sets[ring], materials.set };
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeline[0]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeLayout, 0, 2, sets, 0, nullptr);
        JAH_GPU_CHECKPOINT(cmd);
        vkCmdDispatch(cmd, v.gridW, v.gridH, v.layers);
    }
    if (reflect) {
        std::memcpy(&v.lastReflect, v.reflectCounts[ring].mapped, sizeof(Rays));
        std::memset(v.reflectCounts[ring].mapped, 0, sizeof(Rays));
        const unsigned x = (v.w + in.reflect - 1u) / in.reflect, y = (v.h + in.reflect - 1u) / in.reflect;
        detail::monitor::CacheScope work(CacheKind::Gi, WorkReason::Camera, 0, "photon.reflect", rs, key);
        work.setUnits(x * y * v.layers);
        const VkDescriptorSet sets[2] = { v.reflectSets[ring], materials.set };
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeline[4]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeLayout, 0, 2, sets, 0, nullptr);
        JAH_GPU_CHECKPOINT(cmd);
        vkCmdDispatch(cmd, (x + 7u) / 8u, (y + 7u) / 8u, v.layers);
    } else if (in.reflect) {   // (its pipeline still builds: no pixel has a ray's answer, and the probes' lobe is whole)
        clearWords(cmd, v.tracedMean[half], kRgbNone);
    }
    VkMemoryBarrier toHost{};   // (the counts are the module's own buffer: the solver does not know it)
    toHost.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    toHost.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0,
                         nullptr);

    // THE FILTER AND THE INTEGRATE. Their counts are read back every frame, kRing frames late (as the rays' counts).
    if (v.errorTickets[ring]) {
        const uint32_t *e = static_cast<const uint32_t *>(v.errorTickets[ring]->map());
        v.se = e[1] ? float(e[0]) / 4096.0f / float(e[1]) : -1.0f;
        v.restarts += e[2];
        v.unlit = e[3];
        v.farPixels = e[4];
        v.roughSe = e[6] ? std::sqrt(float(e[5]) / 1024.0f / float(e[6])) : -1.0f;
        v.reflectSe = e[8] ? std::sqrt(float(e[7]) / 1024.0f / float(e[8])) : -1.0f;
        v.errorTickets[ring]->unmap();
    }
    detail::photonFillBuffer(v.errors, 0u);
    runFilter(run);
    if (in.reflect) runSmooth(run);
    runIntegrate(run);
    v.errorTickets[ring] = v.errors->readRequest(0u, kViewCounts, /*accurateTracking=*/false);
    {
        Ogre::BarrierSolver &solver = rs->getBarrierSolver();
        Ogre::ResourceTransitionArray trans;
        for (Ogre::TextureGpu *t : { v.irradiance, v.skyVis, v.rough[half], v.traced })
            if (t) solver.resolveTransition(trans, t, Ogre::ResourceLayout::Texture, Ogre::ResourceAccess::Read,
                                     1u << Ogre::GPT_FRAGMENT_PROGRAM);
        rs->executeResourceTransition(trans);
    }
    // THE FRAME STANDS
    v.sceneMgr = in.sceneMgr;
    std::memcpy(v.reach, p.reach, sizeof(v.reach));
    v.restartKey = restartKey;
    v.inputClose = close;
    v.cap = cap;
    v.rests = rests;
    v.meanFrames = meanFrames;
    v.meanVar = meanVar;
    v.still = moved ? 0u : v.still + 1u;
    std::memcpy(v.eyes, p.eye, sizeof(v.eyes));
    ++v.frame;
    v.tracedAt = reflect ? v.frame : 0u;
    v.tracedSide = in.reflect;
    v.lastPicture = true;
    return true;
}

// One dispatch's counts, read after the card has finished it.
void PhotonGather::land(Cards &c, unsigned ring) {
    Rays r;
    std::memcpy(&r, c.counts[ring].mapped, sizeof(r));
    c.sum.traced += r.traced;
    c.sum.hits += r.hits;
    c.sum.noCard += r.noCard;
    c.sum.sky += r.sky;
    c.sum.back += r.back;
    c.sum.farRays += r.far;
    c.sum.calls += r.calls;
    c.sum.texels += r.texels;
    c.sum.covered += r.covered;
    c.sum.refused += r.refused;
    ++c.sum.dispatches;
    const uint32_t *e = static_cast<const uint32_t *>(c.errorTickets[ring]->map());
    c.sum.se = e[1] ? float(e[0]) / 1024.0f / float(e[1]) : -1.0f;
    // THE REFLECTANCE OF A ROUND: every resident card is visited once in it, so the sum over as many visits is theirs
    const double scale = double(c.areas[ring]) / double(1u << 24);
    c.reflectSum += double(e[2]) * scale;
    c.reflectArea += double(e[3]) * scale;
    c.reflectVisits += c.visitsOf[ring];
    c.errorTickets[ring]->unmap();
    if (c.reflectVisits >= c.cards && c.reflectArea > 0.0) {
        c.sum.reflectance = float(c.reflectSum / c.reflectArea);
        c.reflectSum = c.reflectArea = 0.0;
        c.reflectVisits = 0u;
    }
    c.landed.push_back(CardCallCount{ c.countOf[ring], r.calls });
    c.pending[ring] = false;
}

void PhotonGather::cardCalls(const detail::OgreScene *scene, std::vector<CardCallCount> &out) {
    const auto at = mCards.find(scene->historyId());
    if (at == mCards.end()) return;
    Cards &c = at->second;
    for (unsigned i = 0; i < kRing; ++i)
        if (c.pending[i] && ++c.age[i] > kRing) land(c, i);
    out.insert(out.end(), c.landed.begin(), c.landed.end());
    c.landed.clear();
}

// THE RAYS' ENDS ARE A VIEW's (its far plane), for a job no view records.
const float *PhotonGather::farthestReach(const detail::OgreScene *scene) const {
    const float *reach = nullptr;
    for (const auto &kv : mViews)
        if (kv.second.sceneId == scene->historyId() && kv.second.frame &&
            (!reach || std::max(kv.second.reach[0], kv.second.reach[2]) > std::max(reach[0], reach[2])))
            reach = kv.second.reach;
    return reach;
}

bool PhotonGather::recordCards(detail::OgreScene *scene, const HitSetSources &hits, const CardBounceTrace &job) {
    const float *reach = farthestReach(scene);
    GatherHost::MaterialTableAt materials;
    if (mFailed || !reach || !hits.cardsBound() || !mHost.gatherMaterials(materials)) return false;
    std::string err;
    if (!mPipeline[1] && !(makeShared(err) && makePipeline(Job::Cards, err))) {
        notePipelineFailed(err);
        return false;
    }
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    Ogre::VaoManager *vao = rs->getVaoManager();
    Ogre::HlmsCompute *hc = Ogre::Root::getSingleton().getHlmsManager()->getComputeHlms();
    Ogre::HlmsComputeJob *fold = hc->findComputeJobNoThrow("Jahshaka/PhotonCardFold");
    const detail::GpuScene &gs = scene->gpuScene();
    Ogre::UavBufferPacked *instances = gs.live() ? gs.instanceBuffer() : nullptr;
    const VkImageView open = mHost.gatherView(job.open, detail::RayViewKind::Storage);
    if (!fold || !instances || !hitSetInputsMade(mHost, "photon cards", hits) ||
        !mHost.gatherInputsMade("photon cards", { open }))
        return false;
    if (mCards.find(scene->historyId()) == mCards.end() && mCards.size() >= kMaxScenes) return false;
    Far *far = farOf(scene);
    if (!far) return false;
    Cards &c = mCards[scene->historyId()];
    const unsigned ring = c.frame % kRing;
    if (!c.visits) {
        c.view = vao->createUavBuffer(1u, sizeof(ViewParams), 0, nullptr, false);
        c.samples = vao->createUavBuffer(job.maxSamples, 16u, 0, nullptr, false);
        c.errors = vao->createUavBuffer(4u, sizeof(uint32_t), 0, nullptr, false);
        c.visits = vao->createUavBuffer(job.maxCount * 6u, 16u, 0, nullptr, false);
    }
    if (!fit(c.params[ring], sizeof(Params), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, err) ||
        !fit(c.counts[ring], sizeof(Rays), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, err))
        return false;
    if (!c.sets[ring] && !makeSet(c.sets[ring], err)) return false;
    using Access = Ogre::ResourceAccess::ResourceAccess;
    const auto runFold = [&](const JobRun &run) {
        run(fold, "photon.cards.fold", { job.albedo },
            { slotOf(c.view, Access::Read), slotOf(c.visits, Access::Read), slotOf(c.samples, Access::Read),
              slotOf(c.errors, Access::ReadWrite) },
            { job.indirect, job.moments }, job.side, job.side, job.count);
    };
    if (scene->computeOnService()) {   // (the cards' work runs outside the fork's deferring region: asked by the scene)
        bool ready = true;
        runFold(JobRun{ hc, rs, scene, job.count, &ready, Access::ReadWrite });
        if (!job.count) return ready;
        if (!ready) {
            scene->photonModule().noteDeferred();
            return false;
        }
    }
    if (!job.count) return false;
    unsigned geomSlots = 0u;
    if (hits.geomRows && hits.geomRowOfSlot && !hits.geomRowOfSlot->empty()) {
        const VkDeviceSize bytes = VkDeviceSize(hits.geomRowOfSlot->size()) * sizeof(uint32_t);
        if (!fit(c.rowOfSlot[ring], bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, err)) return false;
        std::memcpy(c.rowOfSlot[ring].mapped, hits.geomRowOfSlot->data(), size_t(bytes));
        geomSlots = unsigned(hits.geomRowOfSlot->size());
    }
    Params all{};
    hitSetParams(hits, geomSlots, all.hit, HitReader::Cache);
    all.hit.hitList[2] = float(gs.slotCount());
    std::memcpy(all.view.reach, reach, sizeof(all.view.reach));
    far->marksInto(all.view.farHead);
    materialsInto(materials, all.view);
    std::memcpy(c.params[ring].mapped, &all, sizeof(all));
    VkWriteDescriptorSet w[kBindings] = {};
    HitSetWrite hitWrite;
    if (!hitWrite.write(mHost, c.sets[ring], kHitSlots, hits, geomSlots ? c.rowOfSlot[ring].buffer : VK_NULL_HANDLE, w, err))
        return false;
    VkDescriptorBufferInfo bufs[5] = { { c.params[ring].buffer, 0u, VK_WHOLE_SIZE },
                                       { VK_NULL_HANDLE, 0u, c.visits->getTotalSizeBytes() },
                                       { c.counts[ring].buffer, 0u, VK_WHOLE_SIZE },
                                       { VK_NULL_HANDLE, 0u, instances->getTotalSizeBytes() },
                                       { VK_NULL_HANDLE, 0u, c.samples->getTotalSizeBytes() } };
    detail::atomBufferOf(c.visits, bufs[1].buffer, bufs[1].offset);
    detail::atomBufferOf(instances, bufs[3].buffer, bufs[3].offset);
    detail::atomBufferOf(c.samples, bufs[4].buffer, bufs[4].offset);
    const VkDescriptorImageInfo img = { VK_NULL_HANDLE, open, VK_IMAGE_LAYOUT_GENERAL };
    FarWrite farWrite;
    if (!bindFar(farWrite, w, c.sets[ring], *far)) return false;
    const VkDescriptorType store = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindInto(w, c.sets[ring], kParams, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &bufs[0], nullptr);
    bindInto(w, c.sets[ring], kProbes, store, &bufs[1], nullptr);
    bindInto(w, c.sets[ring], kCounts, store, &bufs[2], nullptr);
    bindInto(w, c.sets[ring], kInstances, store, &bufs[3], nullptr);
    bindInto(w, c.sets[ring], kSamples, store, &bufs[4], nullptr);
    bindInto(w, c.sets[ring], kAtlas, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &img);
    updateSet(mHost.gatherDevice(), w);

    rs->endRenderPassDescriptor();
    c.view->upload(&all.view, 0u, 1u);
    c.visits->upload(job.visits, 0u, job.count * 6u);
    {
        Ogre::BarrierSolver &solver = rs->getBarrierSolver();
        Ogre::ResourceTransitionArray trans;
        const Ogre::uint8 stage = 1u << Ogre::GPT_COMPUTE_PROGRAM;
        solver.resolveTransition(trans, c.visits, Ogre::ResourceAccess::Read, stage);
        solver.resolveTransition(trans, instances, Ogre::ResourceAccess::Read, stage);
        solver.resolveTransition(trans, c.samples, Ogre::ResourceAccess::Write, stage);
        farTransitions(solver, trans, *far);
        solver.resolveTransition(trans, job.open, Ogre::ResourceLayout::Uav, Ogre::ResourceAccess::Read, stage);
        hitSetTransitions(solver, trans, hits);
        rs->executeResourceTransition(trans);
    }
    VkCommandBuffer cmd = mHost.gatherFrameCmd();
    if (!cmd) return false;
    mHost.gatherClearDummies(cmd);
    if (c.pending[ring]) land(c, ring);   // (the frame kRing ago: the card has finished it)
    std::memset(c.counts[ring].mapped, 0, sizeof(Rays));
    {
        detail::monitor::CacheScope work(CacheKind::Gi, WorkReason::Light, 0, "photon.cards.trace", rs, scene);
        work.setUnits(job.count);
        const VkDescriptorSet sets[2] = { c.sets[ring], materials.set };
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeline[1]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeLayout, 0, 2, sets, 0, nullptr);
        JAH_GPU_CHECKPOINT(cmd);
        vkCmdDispatch(cmd, (job.side + 7u) / 8u, (job.side + 7u) / 8u, job.count);
    }
    VkMemoryBarrier toHost{};
    toHost.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    toHost.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0,
                         nullptr);
    c.cards = job.cards;
    c.pending[ring] = true;
    c.countOf[ring] = job.frame;
    c.age[ring] = 0u;
    ++c.frame;
    detail::photonFillBuffer(c.errors, 0u);
    runFold(JobRun{ hc, rs, scene, job.count, nullptr, Access::ReadWrite });
    c.areas[ring] = job.area;
    c.visitsOf[ring] = job.count;
    c.errorTickets[ring] = c.errors->readRequest(0u, 4u, /*accurateTracking=*/false);
    return true;
}

// THE BLENDED PASSES' REFLECTIONS: the records of one pass, traced on the scene as the pass left it.
bool PhotonGather::recordGlass(const void *key, detail::OgreScene *scene, const HitSetSources &hits, const GlassJob &job) {
    const float *reach = farthestReach(scene);
    GatherHost::MaterialTableAt materials;
    const detail::GpuScene &gs = scene->gpuScene();
    Ogre::UavBufferPacked *instances = gs.live() ? gs.instanceBuffer() : nullptr;
    std::string err;
    if (mFailed || !reach || !instances || !mHost.gatherMaterials(materials) || !hitSetInputsMade(mHost, "photon glass", hits)) return false;
    if (!mPipeline[3] && !(makeShared(err) && makePipeline(Job::Glass, err))) {
        notePipelineFailed(err);
        return false;
    }
    Far *far = farOf(scene);
    const auto at = std::make_pair(key, job.which);
    if (!far || (mGlass.find(at) == mGlass.end() && mGlass.size() >= 2u * kMaxViews)) return false;
    Glass &g = mGlass[at];
    g.sceneId = scene->historyId();
    const unsigned ring = g.frame % kRing;
    const unsigned geomSlots = hits.geomRows && hits.geomRowOfSlot ? unsigned(hits.geomRowOfSlot->size()) : 0u;
    if (!fit(g.params[ring], sizeof(Params), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, err) ||
        !fit(g.block[ring], sizeof(job.block), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, err) ||
        (geomSlots && !fit(g.rowOfSlot[ring], VkDeviceSize(geomSlots) * sizeof(uint32_t), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, err)) ||
        (!g.sets[ring] && !makeSet(g.sets[ring], err)))
        return false;
    if (geomSlots) std::memcpy(g.rowOfSlot[ring].mapped, hits.geomRowOfSlot->data(), size_t(geomSlots) * sizeof(uint32_t));
    std::memcpy(g.block[ring].mapped, &job.block, sizeof(job.block));
    Params all{};
    hitSetParams(hits, geomSlots, all.hit, HitReader::View);
    all.hit.hitList[2] = float(gs.slotCount());
    std::memcpy(all.view.reach, reach, sizeof(all.view.reach));
    far->marksInto(all.view.farHead);
    materialsInto(materials, all.view);
    std::memcpy(g.params[ring].mapped, &all, sizeof(all));
    VkWriteDescriptorSet w[kBindings] = {};
    HitSetWrite hitWrite;
    FarWrite farWrite;
    if (!hitWrite.write(mHost, g.sets[ring], kHitSlots, hits, geomSlots ? g.rowOfSlot[ring].buffer : VK_NULL_HANDLE, w, err) ||
        !bindFar(farWrite, w, g.sets[ring], *far))
        return false;
    const VkDescriptorBufferInfo params = { g.params[ring].buffer, 0u, VK_WHOLE_SIZE }, block = { g.block[ring].buffer, 0u, VK_WHOLE_SIZE },
                                 list = { job.list, 0u, VK_WHOLE_SIZE }, sums = { job.sums, 0u, VK_WHOLE_SIZE },
                                 counts = { job.counts, 0u, VK_WHOLE_SIZE }, slots = wholeOf(instances);
    const VkDescriptorImageInfo air = { mHost.gatherLinearSampler(), job.air, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    const VkDescriptorType store = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindInto(w, g.sets[ring], kParams, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &params, nullptr);
    bindInto(w, g.sets[ring], kProbes, store, &list, nullptr);
    bindInto(w, g.sets[ring], kCounts, store, &counts, nullptr);
    bindInto(w, g.sets[ring], kInstances, store, &slots, nullptr);
    bindInto(w, g.sets[ring], kSamples, store, &sums, nullptr);
    bindInto(w, g.sets[ring], kGlass, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &block, nullptr);
    bindInto(w, g.sets[ring], kAir, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, nullptr, &air);
    updateSet(mHost.gatherDevice(), w);
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    {
        Ogre::BarrierSolver &solver = rs->getBarrierSolver();
        Ogre::ResourceTransitionArray trans;
        solver.resolveTransition(trans, instances, Ogre::ResourceAccess::Read, 1u << Ogre::GPT_COMPUTE_PROGRAM);
        farTransitions(solver, trans, *far);
        hitSetTransitions(solver, trans, hits);
        rs->executeResourceTransition(trans);
    }
    VkCommandBuffer cmd = mHost.gatherFrameCmd();
    if (!cmd) return false;
    const VkDescriptorSet sets[2] = { g.sets[ring], materials.set };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeline[3]);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeLayout, 0, 2, sets, 0, nullptr);
    JAH_GPU_CHECKPOINT(cmd);
    vkCmdDispatchIndirect(cmd, job.list, 4u);
    ++g.frame;
    return true;
}

// THE FAR CACHE's STORE, one for a scene and for both eyes: made at the first of its writers and markers.
PhotonGather::Far *PhotonGather::farOf(const detail::OgreScene *scene) {
    if (mFar.find(scene->historyId()) == mFar.end() && mFar.size() >= kMaxViews) return nullptr;
    const int levels = scene->photon().giParams().quality == GiQuality::Low ? far::kLevelsLow : far::kLevels;
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    Ogre::VaoManager *vao = rs->getVaoManager();
    Far &f = mFar[scene->historyId()];
    if (f.pool && f.pool->levels() != levels) drop(f);
    if (!f.pool) {
        rs->endRenderPassDescriptor();
        static unsigned sSerial = 0u;
        const std::string serial = std::to_string(++sSerial);
        const auto texture = [&](const char *name, Ogre::PixelFormatGpu format, unsigned w, unsigned h) {
            Ogre::TextureGpu *x = rs->getTextureGpuManager()->createTexture(name + serial, Ogre::GpuPageOutStrategy::Discard,
                                                                            Ogre::TextureFlags::Uav, Ogre::TextureTypes::Type2D);
            x->setResolution(w, h, 1u);
            x->setPixelFormat(format);
            x->setNumMipmaps(1u);
            x->_transitionTo(Ogre::GpuResidency::Resident, nullptr);
            return x;
        };
        f.atlas = texture("JahPhotonFar/", Ogre::PFG_RGBA16_FLOAT, kFarAcross * 24u, far::kPoolProbes / kFarAcross * 8u);
        f.index = texture("JahPhotonFarIndex/", Ogre::PFG_R32_UINT, unsigned(far::kSide * far::kSide), unsigned(far::kSide * far::kLevels));
        f.view = vao->createUavBuffer(1u, sizeof(ViewParams), 0, nullptr, false);
        f.visits = vao->createUavBuffer(kFarRecords, sizeof(FarVisit), 0, nullptr, false);
        f.samples = vao->createUavBuffer(kFarVisits * far::kRaysAVisit * 2u, 16u, 0, nullptr, false);
        f.errors = vao->createUavBuffer(2u, sizeof(uint32_t), 0, nullptr, false);
        f.marks = vao->createUavBuffer(far::kIndexCells / 32u * unsigned(far::kLevels), sizeof(uint32_t), 0, nullptr, false);
        f.pool.reset(new far::Pool(levels));
        detail::photonFillBuffer(f.marks, 0u);
        // THE INDEX STARTS AT 0: a clear asked for once
        Ogre::ResourceTransitionArray trans;
        rs->getBarrierSolver().resolveTransition(trans, f.index, Ogre::ResourceLayout::Uav, Ogre::ResourceAccess::Write, 1u << Ogre::GPT_COMPUTE_PROGRAM);
        rs->executeResourceTransition(trans);
        VkCommandBuffer cmd = mHost.gatherFrameCmd();
        if (!cmd) {
            drop(f);
            return nullptr;
        }
        clearWords(cmd, f.index, 0u);
    }
    return &f;
}

void PhotonGather::drop(Far &f) {
    if (f.scene) f.scene->bindGiFar(detail::FarCacheBinding());
    detail::PhotonPassBinding::forget(f.atlas);
    for (unsigned i = 0; i < kRing; ++i) {
        for (Buffer *b : { &f.params[i], &f.counts[i], &f.rowOfSlot[i] })
            if (b->buffer) mHost.gatherRetireBuffer(b->buffer, b->memory);
        if (f.sets[i]) mHost.gatherRetireSet(f.sets[i], mPool);
    }
    for (Ogre::UavBufferPacked *b : { f.view, f.visits, f.samples, f.errors, f.marks })
        if (b) mHost.gatherRenderSystem()->getVaoManager()->destroyUavBuffer(b);
    for (Ogre::TextureGpu *t : { f.atlas, f.index })
        if (t) mHost.gatherRetireTexture(t);
    f = Far();
}

PhotonGather::FarStatus PhotonGather::farStatus(const detail::OgreScene *scene) const {
    const auto f = mFar.find(scene->historyId());
    return f == mFar.end() ? FarStatus() : f->second.sum;
}

void PhotonGather::bindFarCache(detail::OgreScene *scene) {
    Far *f = mFailed ? nullptr : farOf(scene);
    if (!f || scene->giBinding().far.atlas == f->atlas) return;
    f->scene = scene;
    detail::FarCacheBinding bound{ f->atlas, f->index };
    f->marksInto(bound.head);
    bound.head[3] = float(f->pool->levels());
    scene->bindGiFar(bound);
}

// ---- THE FAR CACHE -------------------------------------------------------------------------------------------------------------
// Once a frame for the scene, before any ray of the frame: last frame's marks into the pool, the frame's visits, their rays, their
// fold. A frame an input is missing visits no probe; the marks and the pool move all the same.
void PhotonGather::recordFar(detail::OgreScene *scene, const HitSetSources &hits, const FarTrace &job) {
    std::string err;
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    Ogre::HlmsCompute *hc = Ogre::Root::getSingleton().getHlmsManager()->getComputeHlms();
    if (mFailed || !job.eyeCount) return;
    Far *made = farOf(scene);
    if (!made) return;
    Far &f = *made;
    const unsigned ring = f.frame % kRing;
    // THE MARKS of the frame before go to the CPU, and those of kRing frames ago are taken
    far::Point eyes[2];
    far::Point head;
    for (unsigned e = 0; e < job.eyeCount; ++e) {
        eyes[e] = { job.eyes[e].x, job.eyes[e].y, job.eyes[e].z };
        head.x += eyes[e].x / job.eyeCount;
        head.y += eyes[e].y / job.eyeCount;
        head.z += eyes[e].z / job.eyeCount;
    }
    f.pool->follow(head, f.cleared);
    if (job.restartAll) f.pool->restartAll();
    for (const Ogre::Aabb &b : *job.restart) {
        const Ogre::Vector3 lo = b.getMinimum(), hi = b.getMaximum();
        f.pool->restart({ lo.x, lo.y, lo.z }, { hi.x, hi.y, hi.z });
    }
    if (f.changes != job.changes) f.pool->lightChanged();
    f.changes = job.changes;
    if (f.markTickets[ring]) {
        f.pool->take(static_cast<const uint32_t *>(f.markTickets[ring]->map()), f.markedAbout[ring], f.frame, f.cleared);
        f.markTickets[ring]->unmap();
        f.markTickets[ring].reset();
    }
    if (f.frame) {
        f.markTickets[ring] = f.marks->readRequest(0u, f.marks->getNumElements(), /*accurateTracking=*/false);
        f.markedAbout[ring] = f.head;
        detail::photonFillBuffer(f.marks, 0u);
    }
    f.head = head;
    ++f.frame;
    f.sum.probes = f.pool->held();
    f.sum.unplaced = f.pool->unplaced();

    const float *reach = farthestReach(scene);
    GatherHost::MaterialTableAt materials;
    const detail::GpuScene &gs = scene->gpuScene();
    Ogre::UavBufferPacked *instances = gs.live() ? gs.instanceBuffer() : nullptr;
    Ogre::HlmsComputeJob *fold = hc->findComputeJobNoThrow("Jahshaka/PhotonFarFold");
    if (!fold || !reach || !instances || !hits.cardsBound() || !mHost.gatherMaterials(materials) || !hitSetInputsMade(mHost, "photon far", hits))
        return;
    if (!mPipeline[2] && !(makeShared(err) && makePipeline(Job::Far, err))) return notePipelineFailed(err);
    using Access = Ogre::ResourceAccess::ResourceAccess;
    const auto runFold = [&](const JobRun &run, unsigned count) {
        run(fold, "photon.far.fold", {},
            { slotOf(f.view, Access::Read), slotOf(f.visits, Access::Read), slotOf(f.samples, Access::Read), slotOf(f.errors, Access::ReadWrite) },
            { f.atlas, f.index }, 8u, 8u, count);
    };
    if (scene->computeOnService()) {
        bool ready = true;
        runFold(JobRun{ hc, rs, scene, 1u, &ready, Access::ReadWrite }, 1u);
        if (!ready) return scene->photonModule().noteDeferred();
    }
    // THE FRAME's RECORDS: the visits first, then the entries to clear, what does not fit the next frame's
    const std::vector<uint32_t> places = f.pool->visit(eyes, int(job.eyeCount), job.visits, f.frame);
    f.sum.inUse = f.pool->inUse();
    f.sum.over = f.pool->over();
    f.sum.round = job.visits ? (f.sum.inUse + job.visits - 1u) / job.visits : 0u;
    f.sum.least = f.pool->leastSince(f.frame);
    f.sum.atCap = f.sum.least >= far::kCapVisits ? f.sum.atCap + 1u : 0u;
    std::vector<FarVisit> records;   // (a restart's first visit: kFirstRays of them in a row, a set of 64 rays each)
    for (uint32_t p : places) {
        const far::Probe &q = f.pool->probes()[p];
        FarVisit r;
        r.at[0] = float(far::probeAt(q.cell.x, q.level));
        r.at[1] = float(far::probeAt(q.cell.y, q.level));
        r.at[2] = float(far::probeAt(q.cell.z, q.level));
        r.at[3] = float(q.draw);
        r.job[0] = float(p);
        r.job[1] = float(far::indexOf(q.cell, q.level));
        r.job[2] = q.visits ? 0.0f : q.seen ? 1.0f : 2.0f;
        r.job[3] = float(std::min(q.seen + 1u, far::kFadeVisits));
        records.push_back(r);
        for (uint32_t k = 1u; k < f.pool->raysOf(p); ++k) {
            r.at[3] = float(q.draw + k);
            r.job[2] = 3.0f;
            records.push_back(r);
        }
    }
    const uint32_t raySets = uint32_t(records.size());
    // (an entry whose cell was taken again and visited, now or before, is its new probe's: that visit writes it)
    std::vector<uint32_t> &old = f.cleared;
    std::sort(old.begin(), old.end());
    old.erase(std::unique(old.begin(), old.end()), old.end());
    old.erase(std::remove_if(old.begin(), old.end(), [&](uint32_t entry) {
        const int p = f.pool->placeOf(entry);
        return p >= 0 && (f.pool->probes()[size_t(p)].seen || std::find(places.begin(), places.end(), uint32_t(p)) != places.end());
    }), old.end());
    const size_t clears = std::min<size_t>(f.cleared.size(), kFarRecords - records.size());
    for (size_t i = 0; i < clears; ++i) {
        FarVisit r;
        r.job[0] = -1.0f;
        r.job[1] = float(f.cleared[i]);
        records.push_back(r);
    }
    if (records.empty()) return;
    if (!fit(f.params[ring], sizeof(Params), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, err) ||
        !fit(f.counts[ring], sizeof(Rays), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, err))
        return;
    if (!f.sets[ring] && !makeSet(f.sets[ring], err)) return;
    unsigned geomSlots = 0u;
    if (hits.geomRows && hits.geomRowOfSlot && !hits.geomRowOfSlot->empty()) {
        const VkDeviceSize bytes = VkDeviceSize(hits.geomRowOfSlot->size()) * sizeof(uint32_t);
        if (!fit(f.rowOfSlot[ring], bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, err)) return;
        std::memcpy(f.rowOfSlot[ring].mapped, hits.geomRowOfSlot->data(), size_t(bytes));
        geomSlots = unsigned(hits.geomRowOfSlot->size());
    }
    Params all{};
    hitSetParams(hits, geomSlots, all.hit, HitReader::Cache);
    all.hit.hitList[2] = float(gs.slotCount());
    std::memcpy(all.view.reach, reach, sizeof(all.view.reach));
    f.marksInto(all.view.farHead);
    f.scene = scene;
    detail::FarCacheBinding bound{ f.atlas, f.index };
    f.marksInto(bound.head);
    bound.arms = all.view.reach[3];
    scene->bindGiFar(bound);
    materialsInto(materials, all.view);
    std::memcpy(f.params[ring].mapped, &all, sizeof(all));
    VkWriteDescriptorSet w[kBindings] = {};
    HitSetWrite hitWrite;
    if (!hitWrite.write(mHost, f.sets[ring], kHitSlots, hits, geomSlots ? f.rowOfSlot[ring].buffer : VK_NULL_HANDLE, w, err)) return;
    const VkDescriptorBufferInfo params = { f.params[ring].buffer, 0u, VK_WHOLE_SIZE }, counts = { f.counts[ring].buffer, 0u, VK_WHOLE_SIZE },
                                 visits = wholeOf(f.visits), slots = wholeOf(instances), samples = wholeOf(f.samples);
    FarWrite farWrite;
    if (!bindFar(farWrite, w, f.sets[ring], f)) return;
    const VkDescriptorType store = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindInto(w, f.sets[ring], kParams, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &params, nullptr);
    bindInto(w, f.sets[ring], kProbes, store, &visits, nullptr);
    bindInto(w, f.sets[ring], kCounts, store, &counts, nullptr);
    bindInto(w, f.sets[ring], kInstances, store, &slots, nullptr);
    bindInto(w, f.sets[ring], kSamples, store, &samples, nullptr);
    updateSet(mHost.gatherDevice(), w);

    rs->endRenderPassDescriptor();
    f.view->upload(&all.view, 0u, 1u);
    f.visits->upload(records.data(), 0u, records.size());
    {
        Ogre::BarrierSolver &solver = rs->getBarrierSolver();
        Ogre::ResourceTransitionArray trans;
        const Ogre::uint8 stage = 1u << Ogre::GPT_COMPUTE_PROGRAM;
        solver.resolveTransition(trans, f.visits, Access::Read, stage);
        solver.resolveTransition(trans, instances, Access::Read, stage);
        solver.resolveTransition(trans, f.samples, Access::Write, stage);
        farTransitions(solver, trans, f);
        hitSetTransitions(solver, trans, hits);
        rs->executeResourceTransition(trans);
    }
    VkCommandBuffer cmd = mHost.gatherFrameCmd();
    if (!cmd) return;
    mHost.gatherClearDummies(cmd);
    if (f.pending[ring]) {   // (the frame kRing ago: the card has finished it)
        Rays r;
        std::memcpy(&r, f.counts[ring].mapped, sizeof(r));
        f.sum.rays = r.traced;
        f.sum.calls = r.calls;
        f.sum.refused = r.refused;
        const uint32_t *e = static_cast<const uint32_t *>(f.errorTickets[ring]->map());
        f.sum.se = e[1] ? float(e[0]) / 1024.0f / float(e[1]) : -1.0f;
        f.errorTickets[ring]->unmap();
    }
    std::memset(f.counts[ring].mapped, 0, sizeof(Rays));
    if (!places.empty()) {
        detail::monitor::CacheScope work(CacheKind::Gi, WorkReason::Camera, 0, "photon.far.trace", rs, scene);
        work.setUnits(raySets);
        const VkDescriptorSet sets[2] = { f.sets[ring], materials.set };
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeline[2]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeLayout, 0, 2, sets, 0, nullptr);
        JAH_GPU_CHECKPOINT(cmd);
        vkCmdDispatch(cmd, 1u, 1u, raySets);
    }
    VkMemoryBarrier toHost{};
    toHost.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    toHost.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0,
                         nullptr);
    f.pending[ring] = true;
    detail::photonFillBuffer(f.errors, 0u);
    runFold(JobRun{ hc, rs, scene, unsigned(records.size()), nullptr, Access::ReadWrite }, unsigned(records.size()));
    f.errorTickets[ring] = f.errors->readRequest(0u, 2u, /*accurateTracking=*/false);
    for (uint32_t p : places) f.pool->visited(p, f.frame);
    f.cleared.erase(f.cleared.begin(), f.cleared.begin() + long(clears));
    f.sum.visits += places.size();
}

}   // namespace engine
}   // namespace jahshaka
