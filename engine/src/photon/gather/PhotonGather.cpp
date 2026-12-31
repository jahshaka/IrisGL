// PhotonGather.cpp - the new Photon's screen gather (PhotonGather.h).
// JAH_ESTIMATE( pixel.diffuse, photon_probes ) covers Hlms/Jahshaka/JahPhotonFilter_cs.glsl, Hlms/Jahshaka/JahPhotonIntegrate_cs.glsl - the probes filtered, projected and read by the pixel
// JAH_ESTIMATE( card.indirect, photon_cards ) covers Hlms/Jahshaka/JahPhotonCardFold_cs.glsl - the cards' visits folded into their mean
// JAH_NOT_ESTIMATE( not an estimator of light: arithmetic: the interpolation's weights, a probe's published error, an fp16 store ) covers src/rayquery/photon/include/jah_photon_interp.glsl, src/rayquery/photon/include/jah_photon_sh.glsl, src/rayquery/include/jah_probe_error.glsl, src/rayquery/include/jah_half_stochastic.glsl, Hlms/Jahshaka/JahPhotonProbes_piece_all.any
// JAH_NOT_ESTIMATE( not an estimator of light: the parameters, the probes' placement and the prepass surface: geometry ) covers src/rayquery/photon/include/jah_photon_gather.glsl, src/rayquery/photon/include/jah_photon_cards.glsl, src/rayquery/include/jah_geometric_normal.glsl, Hlms/Jahshaka/JahPhotonPlace_cs.glsl, Hlms/Jahshaka/JahPhotonScreen_piece_all.any, Hlms/Jahshaka/JahPhotonGather_piece_all.any, Hlms/Jahshaka/JahPhotonSurface_piece_all.any
#include "photon/gather/PhotonGather.h"

#include "AtomVulkan.h"
#include "EnginePrivate.h"
#include "GpuCheckpoints.h"
#include "VkDescriptorPools.h"
#include "photon/PhotonDispatch.h"
#include "photon/far/FarLattice.h"

#include <OgreHlmsCompute.h>
#include <OgreHlmsComputeJob.h>
#include <OgreHlmsManager.h>
#include <OgreLogManager.h>
#include <OgreRenderSystem.h>
#include <OgreResourceTransition.h>
#include <OgreRoot.h>
#include <OgreTextureGpuManager.h>
#include <Vao/OgreUavBufferPacked.h>
#include <Vao/OgreVaoManager.h>

#include "rayquery/rq_photon_cards_spv.h"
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
/// THE ONE SET the ray pass binds: the hit set, then the gather's own.
constexpr HitSetSlots kHitSlots = { 0u, { 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u }, 4u,
                                    { 5u, 6u, 7u, 8u }, 9u, { 16u, 17u }, { 18u, 19u, 20u, 21u }, 22u, 23u };
constexpr unsigned kParams = 1u, kProbes = 2u, kAtlas = 3u, kCounts = 36u, kInstances = 37u, kSamples = 38u, kBindings = 39u;
static_assert(kBindings == kHitSetBindings + 6u, "the hit set and the two jobs' six");
constexpr unsigned kMaxScenes = 4u;   ///< scenes whose cards bounce at once

/// jah_photon_gather.glsl's PhotonView.
struct ViewParams {
    float eye[2][5][4] = {};
    float viewAxis[3][4] = {};
    float proj[4] = {}, size[4] = {}, grid[4] = {}, reach[4] = {}, material[4] = {};
    float last[2][5][4] = {};
    float history[4] = {};
};
static_assert(sizeof(ViewParams) == (10u + 3u + 5u + 10u + 1u) * 16u, "PhotonView is twenty-nine vec4s");
/// ...and its PhotonParams, the ray pass's uniform block.
struct Params {
    HitSetParams hit;
    ViewParams view;
};

void materialsInto(const GatherHost::MaterialTableAt &at, ViewParams &p) {
    std::memcpy(p.material, &at.rows, sizeof(at.rows));
    p.material[2] = float(at.slots);
    p.material[3] = at.refuse;
}

Ogre::DescriptorSetUav::BufferSlot slotOf(Ogre::UavBufferPacked *b, Ogre::ResourceAccess::ResourceAccess access) {
    Ogre::DescriptorSetUav::BufferSlot s = Ogre::DescriptorSetUav::BufferSlot::makeEmpty();
    s.buffer = b;
    s.access = access;
    return s;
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
    own(kSamples, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);   // (the cards' alone: the screen's job names no such binding)
    for (unsigned i = 0; i < kBindings; ++i) {
        b[i].binding = i;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    detail::DescriptorPoolPlan plan;
    if (!plan.makeLayout(dev, b, kBindings, (kMaxViews + kMaxScenes) * kRing, mLayout, err, "photon gather") ||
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
    const char *name = job == Job::Trace ? "photon trace" : "photon cards";
    VkShaderModuleCreateInfo smi{};
    smi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smi.codeSize = job == Job::Trace ? sizeof(krq_photonTraceSpv) : sizeof(krq_photonCardsSpv);
    smi.pCode = job == Job::Trace ? krq_photonTraceSpv : krq_photonCardsSpv;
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

bool PhotonGather::ensure(View &v, const GatherInputs &in, unsigned stride, std::string &err) {
    const unsigned layers = in.stereo ? 2u : 1u;
    if (v.probes && v.sceneId == in.scene->historyId() && v.w == in.width && v.h == in.height && v.layers == layers &&
        v.stride == stride)
        return true;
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
    v.irradiance = texture("JahPhotonIrradiance/", Ogre::PFG_RGBA16_FLOAT, v.w, v.h, true);
    v.skyVis = texture("JahPhotonSkyVis/", Ogre::PFG_R8_UNORM, v.w, v.h, true);
    for (unsigned k = 0; k < 2u; ++k) {
        const std::string half = std::to_string(k) + "/";
        v.mean[k] = texture(("JahPhotonMean" + half).c_str(), Ogre::PFG_RGBA16_FLOAT, v.w, v.h, true);
        v.surface[k] = texture(("JahPhotonSurface" + half).c_str(), Ogre::PFG_RG16_FLOAT, v.w, v.h, true);
    }
    for (unsigned i = 0; i < kRing; ++i) {
        if (!fit(v.params[i], sizeof(Params), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, err) ||
            !fit(v.counts[i], sizeof(Rays), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, err))
            return false;
        std::memset(v.counts[i].mapped, 0, sizeof(Rays));
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = mPool;
        ai.descriptorSetCount = 1u;
        ai.pSetLayouts = &mLayout;
        if (vkAllocateDescriptorSets(mHost.gatherDevice(), &ai, &v.sets[i]) != VK_SUCCESS) {
            err = "photon gather: no descriptor set";
            return false;
        }
    }
    // (last: what says the view is whole)
    Ogre::VaoManager *vao = rs->getVaoManager();
    v.view = vao->createUavBuffer(1u, sizeof(ViewParams), 0, nullptr, false);
    v.probes = vao->createUavBuffer(v.gridW * v.gridH * layers, kProbeBytes, 0, nullptr, false);
    v.sh = vao->createUavBuffer(v.gridW * v.gridH * layers, kShBytes, 0, nullptr, false);
    v.errors = vao->createUavBuffer(4u, sizeof(uint32_t), 0, nullptr, false);
    return true;
}

void PhotonGather::drop(View &v) {
    const auto retire = [this](Buffer &b) {
        if (b.buffer) mHost.gatherRetireBuffer(b.buffer, b.memory);
    };
    for (unsigned i = 0; i < kRing; ++i) {
        retire(v.params[i]);
        retire(v.counts[i]);
        retire(v.rowOfSlot[i]);
        if (v.sets[i]) mHost.gatherRetireSet(v.sets[i], mPool);
    }
    for (Ogre::UavBufferPacked *b : { v.view, v.probes, v.sh, v.errors })
        if (b) mHost.gatherRenderSystem()->getVaoManager()->destroyUavBuffer(b);   // (Ogre's own delayed destruction)
    for (Ogre::TextureGpu *t : { v.atlas, v.irradiance, v.skyVis, v.mean[0], v.mean[1], v.surface[0], v.surface[1] })
        if (t) mHost.gatherRetireTexture(t);
    v = View();
}

void PhotonGather::forget(const void *key) {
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
    const auto c = mCards.find(scene->historyId());
    if (c == mCards.end()) return;
    drop(c->second);
    mCards.erase(c);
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
        const unsigned at = v.still > kCapFrames ? v.still - kCapFrames : 0u;
        s.framesAtCap = any ? std::min(s.framesAtCap, at) : at;
        s.se = std::max(s.se, v.se);
        s.restarts = std::max(s.restarts, v.restarts);
        s.unlit = std::max(s.unlit, v.unlit);
        any = true;
    }
    return s;
}

void PhotonGather::bind(const void *key) const {
    const auto it = mViews.find(key);
    if (it == mViews.end() || !it->second.frame) return;
    const View &v = it->second;
    detail::FogHlmsListener::ProbeGatherBind b = detail::FogHlmsListener::probeGather(v.sceneMgr);
    if (b.irradiance && (b.irradiance->getWidth() != v.w || b.irradiance->getHeight() != v.h)) return;
    b.irradiance = v.irradiance;
    b.skyVis = v.skyVis;
    detail::FogHlmsListener::setProbeGather(v.sceneMgr, b);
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
    if (!place || !filter || !integrate) return fail("a Jahshaka/Photon* job is missing");
    if (!hitSetInputsMade(mHost, "photon gather", in.hits)) return true;
    const detail::GpuScene &gs = in.scene->gpuScene();
    Ogre::UavBufferPacked *instances = gs.live() ? gs.instanceBuffer() : nullptr;
    GatherHost::MaterialTableAt materials;
    if (!in.normals || !in.depth || !instances || !mHost.gatherMaterials(materials)) return true;
    if (mViews.find(key) == mViews.end() && mViews.size() >= kMaxViews) return true;
    View &v = mViews[key];
    const unsigned stride = in.tuning.probeStride ? in.tuning.probeStride : in.facts.stride;
    if (!ensure(v, in, std::max(stride, 1u), err)) { drop(v); return fail(err); }

    // THE THREE OGRE JOBS, their bindings said once: asked for first, dispatched below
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
            {}, v.gridW, v.gridH, v.layers);
    };
    const auto runIntegrate = [&](const JobRun &run) {
        run(integrate, "photon.integrate", { in.normals, in.depth, v.mean[half ^ 1u], v.surface[half ^ 1u] },
            { slotOf(v.view, Access::Read), slotOf(v.probes, Access::Read), slotOf(v.sh, Access::Read),
              slotOf(v.errors, Access::ReadWrite) },
            { v.irradiance, v.skyVis, v.mean[half], v.surface[half] }, v.w, v.h, v.layers);
    };
    // A FRAME ONE OF THEM STILL BUILDS ON MAKES NO LIGHT: nothing is dispatched and the view keeps its last frame whole. Asked
    // where the fork would put a dispatch off (HlmsCompute::dispatch's own condition); elsewhere it builds in the frame.
    if (hc->getDeferredDispatch() || Ogre::HlmsCompute::_getInAsyncWorkspace()) {
        bool ready = true;
        const JobRun ask = { hc, rs, key, probes, &ready };
        runPlace(ask);
        runFilter(ask);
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
    std::memcpy(p.last, v.eyes, sizeof(p.last));
    // THE MEAN's VARIANCE over one frame's, as if no pixel had lost its history since the last cut: 1 at its first frame, 1 / n
    // up to the cap, then down to the cap's own 1 / ( 2N - 1 ). Published as the count h that jahProbeRelSe reads it from.
    const unsigned meanFrames = follows ? std::min(v.meanFrames + 1u, kCapFrames) : 1u;
    const float blend = 1.0f / float(meanFrames), meanVar = (1.0f - blend) * (1.0f - blend) * v.meanVar + blend * blend;
    p.grid[3] = 0.5f * (1.0f / meanVar + 1.0f);
    p.history[0] = float(kCapFrames);
    p.history[1] = follows ? 1.0f : 0.0f;
    p.history[2] = unweighted ? 1.0f : 0.0f;
    p.history[3] = in.tuning.filterOff ? 0.0f : 1.0f;
    {   // the near ray ends where the far cache does (FarLattice.h nearRay); past it the far copies, to the far plane
        const float farPlane = in.farClip > 0.0f ? in.farClip : 1000.0f;
        p.reach[0] = float(far::nearRay(in.scene->photon().giParams().quality == GiQuality::Low ? far::kLevelsLow : far::kLevels, farPlane));
        p.reach[1] = std::max(0.001f, p.reach[0] - std::max(0.0f, in.farOverlap));
        p.reach[2] = farPlane > p.reach[0] ? farPlane : 0.0f;
    }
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
    const auto put = [&](unsigned at, VkDescriptorType type, const VkDescriptorBufferInfo *b,
                         const VkDescriptorImageInfo *i) {
        w[at].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[at].dstSet = v.sets[ring];
        w[at].dstBinding = at;
        w[at].descriptorCount = 1u;
        w[at].descriptorType = type;
        w[at].pBufferInfo = b;
        w[at].pImageInfo = i;
    };
    put(kParams, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &bufs[0], nullptr);
    put(kProbes, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[1], nullptr);
    put(kCounts, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[2], nullptr);
    put(kInstances, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[3], nullptr);
    put(kAtlas, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &img);
    static_assert(kSamples == kBindings - 1u, "the cards' own binding is the last: this job names none there");
    vkUpdateDescriptorSets(mHost.gatherDevice(), kSamples, w, 0u, nullptr);

    // THE PLACEMENT: an eye a slice, both in the one dispatch
    detail::PhotonComponent::GiRegion region(detail::PhotonComponent::RegionKind::Graphics);
    rs->endRenderPassDescriptor();
    v.view->upload(&p, 0u, 1u);
    const JobRun run = { hc, rs, key, probes };
    runPlace(run);

    // THE RAYS. THE LAYOUTS, before the command buffer is taken (a transition may roll the queue over to a new one)
    {
        Ogre::BarrierSolver &solver = rs->getBarrierSolver();
        Ogre::ResourceTransitionArray trans;
        solver.resolveTransition(trans, v.probes, Ogre::ResourceAccess::Read, 1u << Ogre::GPT_COMPUTE_PROGRAM);
        solver.resolveTransition(trans, instances, Ogre::ResourceAccess::Read, 1u << Ogre::GPT_COMPUTE_PROGRAM);
        solver.resolveTransition(trans, v.atlas, Ogre::ResourceLayout::Uav, Ogre::ResourceAccess::Write,
                                 1u << Ogre::GPT_COMPUTE_PROGRAM);
        hitSetTransitions(solver, trans, in.hits);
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
        v.errorTickets[ring]->unmap();
    }
    detail::photonFillBuffer(v.errors, 0u);
    runFilter(run);
    runIntegrate(run);
    v.errorTickets[ring] = v.errors->readRequest(0u, 4u, /*accurateTracking=*/false);
    {
        Ogre::BarrierSolver &solver = rs->getBarrierSolver();
        Ogre::ResourceTransitionArray trans;
        for (Ogre::TextureGpu *t : { v.irradiance, v.skyVis })
            solver.resolveTransition(trans, t, Ogre::ResourceLayout::Texture, Ogre::ResourceAccess::Read,
                                     1u << Ogre::GPT_FRAGMENT_PROGRAM);
        rs->executeResourceTransition(trans);
    }
    // THE FRAME STANDS
    v.sceneMgr = in.sceneMgr;
    std::memcpy(v.reach, p.reach, sizeof(v.reach));
    v.restartKey = restartKey;
    v.inputClose = close;
    v.meanFrames = meanFrames;
    v.meanVar = meanVar;
    v.still = moved ? 0u : v.still + 1u;
    std::memcpy(v.eyes, p.eye, sizeof(v.eyes));
    ++v.frame;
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
    c.errorTickets[ring]->unmap();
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

bool PhotonGather::recordCards(detail::OgreScene *scene, const HitSetSources &hits, const CardBounceTrace &job) {
    // THE RAYS' ENDS ARE A VIEW's (its far plane): the scene's farthest-reaching view's, as it last recorded
    const float *reach = nullptr;
    for (const auto &kv : mViews)
        if (kv.second.sceneId == scene->historyId() && kv.second.frame &&
            (!reach || std::max(kv.second.reach[0], kv.second.reach[2]) > std::max(reach[0], reach[2])))
            reach = kv.second.reach;
    GatherHost::MaterialTableAt materials;
    if (mFailed || !reach || !job.count || !hits.cardsBound() || !mHost.gatherMaterials(materials)) return false;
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
    Cards &c = mCards[scene->historyId()];
    const unsigned ring = c.frame % kRing;
    if (!c.visits) {
        c.view = vao->createUavBuffer(1u, sizeof(ViewParams), 0, nullptr, false);
        c.samples = vao->createUavBuffer(job.maxSamples, 16u, 0, nullptr, false);
        c.errors = vao->createUavBuffer(2u, sizeof(uint32_t), 0, nullptr, false);
        c.visits = vao->createUavBuffer(job.maxCount * 6u, 16u, 0, nullptr, false);
    }
    if (!fit(c.params[ring], sizeof(Params), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, true, err) ||
        !fit(c.counts[ring], sizeof(Rays), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, err))
        return false;
    if (!c.sets[ring]) {
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = mPool;
        ai.descriptorSetCount = 1u;
        ai.pSetLayouts = &mLayout;
        if (vkAllocateDescriptorSets(mHost.gatherDevice(), &ai, &c.sets[ring]) != VK_SUCCESS) return false;
    }
    using Access = Ogre::ResourceAccess::ResourceAccess;
    const auto runFold = [&](const JobRun &run) {
        run(fold, "photon.cards.fold", {},
            { slotOf(c.view, Access::Read), slotOf(c.visits, Access::Read), slotOf(c.samples, Access::Read),
              slotOf(c.errors, Access::ReadWrite) },
            { job.indirect, job.moments }, job.side, job.side, job.count);
    };
    if (scene->computeOnService()) {   // (the cards' work runs outside the fork's deferring region: asked by the scene)
        bool ready = true;
        runFold(JobRun{ hc, rs, scene, job.count, &ready, Access::ReadWrite });
        if (!ready) {
            scene->photonModule().noteDeferred();
            return false;
        }
    }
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
    const struct { unsigned at; VkDescriptorType type; const VkDescriptorBufferInfo *b; const VkDescriptorImageInfo *i; } own[6] = {
        { kParams, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, &bufs[0], nullptr },
        { kProbes, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[1], nullptr },
        { kCounts, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[2], nullptr },
        { kInstances, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[3], nullptr },
        { kSamples, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, &bufs[4], nullptr },
        { kAtlas, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &img } };
    for (const auto &o : own) {
        w[o.at].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[o.at].dstSet = c.sets[ring];
        w[o.at].dstBinding = o.at;
        w[o.at].descriptorCount = 1u;
        w[o.at].descriptorType = o.type;
        w[o.at].pBufferInfo = o.b;
        w[o.at].pImageInfo = o.i;
    }
    vkUpdateDescriptorSets(mHost.gatherDevice(), kBindings, w, 0u, nullptr);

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
    c.pending[ring] = true;
    c.countOf[ring] = job.frame;
    c.age[ring] = 0u;
    ++c.frame;
    detail::photonFillBuffer(c.errors, 0u);
    runFold(JobRun{ hc, rs, scene, job.count, nullptr, Access::ReadWrite });
    c.errorTickets[ring] = c.errors->readRequest(0u, 2u, /*accurateTracking=*/false);
    return true;
}

}   // namespace engine
}   // namespace jahshaka
