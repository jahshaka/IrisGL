// PhotonGather.cpp - the new Photon's screen gather (PhotonGather.h).
// JAH_NOT_ESTIMATE( not an estimator of light: the parameters, the probes' placement and the prepass surface: geometry ) covers src/rayquery/photon/include/jah_photon_gather.glsl, src/rayquery/include/jah_geometric_normal.glsl, Hlms/Jahshaka/JahPhotonPlace_cs.glsl, Hlms/Jahshaka/JahPhotonScreen_piece_all.any, Hlms/Jahshaka/JahPhotonGather_piece_all.any, Hlms/Jahshaka/JahPhotonSurface_piece_all.any
#include "photon/gather/PhotonGather.h"

#include "AtomVulkan.h"
#include "EnginePrivate.h"
#include "GpuCheckpoints.h"
#include "VkDescriptorPools.h"
#include "photon/PhotonDispatch.h"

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

#include "rayquery/rq_photon_trace_spv.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace jahshaka {
namespace engine {

namespace {

constexpr unsigned kProbeSide = 8u;   // jah_photon_gather.glsl's
constexpr unsigned kProbeBytes = 48u;   // ...PhotonProbe's
/// THE ONE SET the ray pass binds: the hit set, then the gather's own.
constexpr HitSetSlots kHitSlots = { 0u, { 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u }, 4u,
                                    { 5u, 6u, 7u, 8u }, 9u, { 16u, 17u }, { 18u, 19u, 20u, 21u }, 22u, 23u };
constexpr unsigned kParams = 1u, kProbes = 2u, kAtlas = 3u, kCounts = 36u, kBindings = 37u;
static_assert(kBindings == kHitSetBindings + 4u, "the hit set and the gather's four");

/// jah_photon_gather.glsl's PhotonView.
struct ViewParams {
    float eye[2][5][4] = {};
    float viewAxis[3][4] = {};
    float proj[4] = {}, size[4] = {}, grid[4] = {}, reach[4] = {};
};
static_assert(sizeof(ViewParams) == (10u + 3u + 4u) * 16u, "PhotonView is seventeen vec4s");
/// ...and its PhotonParams, the ray pass's uniform block.
struct Params {
    HitSetParams hit;
    ViewParams view;
};

Ogre::DescriptorSetUav::BufferSlot slotOf(Ogre::UavBufferPacked *b, Ogre::ResourceAccess::ResourceAccess access) {
    Ogre::DescriptorSetUav::BufferSlot s = Ogre::DescriptorSetUav::BufferSlot::makeEmpty();
    s.buffer = b;
    s.access = access;
    return s;
}

}   // namespace

bool PhotonGather::makePipeline(std::string &err) {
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
    for (unsigned i = 0; i < kBindings; ++i) {
        b[i].binding = i;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    detail::DescriptorPoolPlan plan;
    if (!plan.makeLayout(dev, b, kBindings, kMaxViews * kRing, mLayout, err, "photon gather") ||
        !plan.create(dev, "photon gather", VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, mPool, err))
        return false;
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1u;
    pli.pSetLayouts = &mLayout;
    if (vkCreatePipelineLayout(dev, &pli, nullptr, &mPipeLayout) != VK_SUCCESS) {
        err = "photon gather: vkCreatePipelineLayout failed";
        return false;
    }
    VkShaderModuleCreateInfo smi{};
    smi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smi.codeSize = sizeof(krq_photonTraceSpv);
    smi.pCode = krq_photonTraceSpv;
    VkComputePipelineCreateInfo cpi{};
    cpi.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.pName = "main";
    cpi.layout = mPipeLayout;
    if (vkCreateShaderModule(dev, &smi, nullptr, &mModule) != VK_SUCCESS ||
        (cpi.stage.module = mModule, mHost.gatherCreatePipeline(cpi, &mTrace, "photon trace") != VK_SUCCESS)) {
        err = "the photon trace's pipeline could not be made";
        return false;
    }
    return true;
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
    if (v.probes && v.scene == in.scene && v.w == in.width && v.h == in.height && v.layers == layers &&
        v.stride == stride)
        return true;
    drop(v);
    v.scene = in.scene;
    v.w = in.width;
    v.h = in.height;
    v.layers = layers;
    v.stride = stride;
    v.gridW = (v.w + stride - 1u) / stride;
    v.gridH = (v.h + stride - 1u) / stride;
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    static unsigned sSerial = 0u;
    v.atlas = rs->getTextureGpuManager()->createTexture("JahPhotonProbes/" + std::to_string(++sSerial),
                                                        Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::Uav,
                                                        Ogre::TextureTypes::Type2D);
    v.atlas->setResolution(v.gridW * kProbeSide, v.gridH * kProbeSide * layers);
    v.atlas->setPixelFormat(Ogre::PFG_RGBA16_FLOAT);
    v.atlas->setNumMipmaps(1u);
    v.atlas->_transitionTo(Ogre::GpuResidency::Resident, nullptr);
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
    for (Ogre::UavBufferPacked *b : { v.view, v.probes })
        if (b) mHost.gatherRenderSystem()->getVaoManager()->destroyUavBuffer(b);   // (Ogre's own delayed destruction)
    if (v.atlas) mHost.gatherRetireTexture(v.atlas);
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
        if (it->second.scene != scene) { ++it; continue; }
        drop(it->second);
        it = mViews.erase(it);
    }
}

void PhotonGather::close() {
    for (auto &kv : mViews) drop(kv.second);
    mViews.clear();
    VkDevice dev = mHost.gatherDevice();
    if (mTrace) vkDestroyPipeline(dev, mTrace, nullptr);
    if (mModule) vkDestroyShaderModule(dev, mModule, nullptr);
    mTrace = VK_NULL_HANDLE;
    mModule = VK_NULL_HANDLE;
    if (mPipeLayout) vkDestroyPipelineLayout(dev, mPipeLayout, nullptr);
    if (mPool) vkDestroyDescriptorPool(dev, mPool, nullptr);
    if (mLayout) vkDestroyDescriptorSetLayout(dev, mLayout, nullptr);
    mPipeLayout = VK_NULL_HANDLE;
    mPool = VK_NULL_HANDLE;
    mLayout = VK_NULL_HANDLE;
}

PhotonGather::Rays PhotonGather::rays(const detail::OgreScene *scene) const {
    Rays sum;
    for (const auto &kv : mViews) {
        if (kv.second.scene != scene) continue;
        sum.traced += kv.second.last.traced;
        sum.hits += kv.second.last.hits;
        sum.noCard += kv.second.last.noCard;
        sum.sky += kv.second.last.sky;
    }
    return sum;
}

void PhotonGather::record(const void *key, const GatherInputs &in) {
    std::string err;
    if (mFailed) return;
    const auto fail = [&](const std::string &why) {
        mFailed = true;
        Ogre::LogManager::getSingleton().logMessage("Jahshaka: the new gather is off: " + why);
    };
    if (!mTrace && !makePipeline(err)) return fail(err);
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    Ogre::HlmsCompute *hc = Ogre::Root::getSingleton().getHlmsManager()->getComputeHlms();
    Ogre::HlmsComputeJob *place = hc->findComputeJobNoThrow("Jahshaka/PhotonPlace");
    if (!place) return fail("the job Jahshaka/PhotonPlace is missing");
    if (!hitSetInputsMade(mHost, "photon gather", in.hits)) return;
    if (!in.normals || !in.depth) return;
    if (mViews.find(key) == mViews.end() && mViews.size() >= kMaxViews) return;
    View &v = mViews[key];
    const unsigned stride = in.tuning.probeStride ? in.tuning.probeStride : in.facts.stride;
    if (!ensure(v, in, std::max(stride, 1u), err)) { drop(v); return fail(err); }

    const unsigned ring = v.frame % kRing;
    std::memcpy(&v.last, v.counts[ring].mapped, sizeof(Rays));   // (the frame kRing ago: the card has finished it)
    std::memset(v.counts[ring].mapped, 0, sizeof(Rays));

    unsigned geomSlots = 0u;
    if (in.hits.geomRows && in.hits.geomRowOfSlot && !in.hits.geomRowOfSlot->empty()) {
        const VkDeviceSize bytes = VkDeviceSize(in.hits.geomRowOfSlot->size()) * sizeof(uint32_t);
        if (!fit(v.rowOfSlot[ring], bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true, err)) return fail(err);
        std::memcpy(v.rowOfSlot[ring].mapped, in.hits.geomRowOfSlot->data(), size_t(bytes));
        geomSlots = unsigned(in.hits.geomRowOfSlot->size());
    }
    Params all{};
    hitSetParams(in.hits, geomSlots, all.hit, HitReader::View);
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
    p.grid[2] = float(v.frame & 0xFFFFFu);   // (a float holds it exactly)
    {   // the ray's end is the one reach rule (photonRayReach); past it the far copies, to the far plane
        float diagonal = 0.0f;
        if (in.hits.cascadeCount) {
            const float *s = in.hits.voxelSize[in.hits.cascadeCount - 1u];
            diagonal = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
        }
        const float farPlane = in.farClip > 0.0f ? in.farClip : 1000.0f;
        p.reach[0] = detail::photonRayReach(diagonal, in.farClip);
        p.reach[1] = std::max(0.001f, p.reach[0] - std::max(0.0f, in.farOverlap));
        p.reach[2] = farPlane > p.reach[0] ? farPlane : 0.0f;
    }
    std::memcpy(v.params[ring].mapped, &all, sizeof(all));

    // THE PLACEMENT, an Ogre compute job: an eye a slice, both in the one dispatch
    detail::PhotonComponent::GiRegion region(detail::PhotonComponent::RegionKind::Graphics);
    rs->endRenderPassDescriptor();
    v.view->upload(&p, 0u, 1u);
    {
        detail::monitor::CacheScope work(CacheKind::Gi, WorkReason::Camera, 0, "photon.place", rs, key);
        work.setUnits(v.gridW * v.gridH * v.layers);
        const Ogre::DescriptorSetTexture2::TextureSlot none = Ogre::DescriptorSetTexture2::TextureSlot::makeEmpty();
        Ogre::DescriptorSetTexture2::TextureSlot ts = none;
        ts.texture = in.normals;
        place->setTexture(0u, ts);
        ts.texture = in.depth;
        place->setTexture(1u, ts);
        place->_setUavBuffer(0u, slotOf(v.view, Ogre::ResourceAccess::Read));
        place->_setUavBuffer(1u, slotOf(v.probes, Ogre::ResourceAccess::Write));
        place->setNumThreadGroups((v.gridW + 7u) / 8u, (v.gridH + 7u) / 8u, v.layers);
        detail::photonDispatch(hc, place, rs);
        place->clearUavBuffers();   // (the job outlives the view: no raw pointer stays bound)
        place->setTexture(0u, none);
        place->setTexture(1u, none);
    }

    // THE RAYS
    const VkImageView atlas = mHost.gatherView(v.atlas, detail::RayViewKind::Storage);
    if (!mHost.gatherInputsMade("photon gather", { atlas })) return;
    VkWriteDescriptorSet w[kBindings] = {};
    HitSetWrite hitWrite;
    if (!hitWrite.write(mHost, v.sets[ring], kHitSlots, in.hits, geomSlots ? v.rowOfSlot[ring].buffer : VK_NULL_HANDLE, w,
                        err))
        return;
    VkDescriptorBufferInfo bufs[3] = { { v.params[ring].buffer, 0u, VK_WHOLE_SIZE },
                                       { VK_NULL_HANDLE, 0u, v.probes->getTotalSizeBytes() },
                                       { v.counts[ring].buffer, 0u, VK_WHOLE_SIZE } };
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
    put(kAtlas, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, nullptr, &img);
    vkUpdateDescriptorSets(mHost.gatherDevice(), kBindings, w, 0u, nullptr);

    // THE LAYOUTS, before the command buffer is taken (a transition may roll the queue over to a new one)
    {
        Ogre::BarrierSolver &solver = rs->getBarrierSolver();
        Ogre::ResourceTransitionArray trans;
        solver.resolveTransition(trans, v.probes, Ogre::ResourceAccess::Read, 1u << Ogre::GPT_COMPUTE_PROGRAM);
        solver.resolveTransition(trans, v.atlas, Ogre::ResourceLayout::Uav, Ogre::ResourceAccess::Write,
                                 1u << Ogre::GPT_COMPUTE_PROGRAM);
        hitSetTransitions(solver, trans, in.hits);
        rs->executeResourceTransition(trans);
    }
    VkCommandBuffer cmd = mHost.gatherFrameCmd();
    if (!cmd) return;
    mHost.gatherClearDummies(cmd);
    {
        detail::monitor::CacheScope work(CacheKind::Gi, WorkReason::Camera, 0, "photon.trace", rs, key);
        work.setUnits(v.gridW * v.gridH * v.layers);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mTrace);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeLayout, 0, 1, &v.sets[ring], 0, nullptr);
        JAH_GPU_CHECKPOINT(cmd);
        vkCmdDispatch(cmd, v.gridW, v.gridH, v.layers);
    }
    VkMemoryBarrier toHost{};   // (the counts are the module's own buffer: the solver does not know it)
    toHost.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    toHost.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0,
                         nullptr);
    ++v.frame;
}

}   // namespace engine
}   // namespace jahshaka
