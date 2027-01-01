// PhotonDirect.cpp - the new Photon's direct light on the screen (PhotonDirect.h).
// JAH_ESTIMATE( pixel.sun_visibility, sun_contact ) one fixed ray a pixel toward the sun
#include "photon/direct/PhotonDirect.h"

#include "AtomVulkan.h"
#include "EnginePrivate.h"
#include "GpuCheckpoints.h"
#include "VkDescriptorPools.h"

#include <OgreRenderSystem.h>
#include <OgreResourceTransition.h>
#include <Vao/OgreUavBufferPacked.h>

#include <cstring>

#include "rayquery/rq_photon_sun_contact_spv.h"

namespace jahshaka { namespace engine {

namespace {
/// jah_photon_direct.glsl's DirectParams.
struct Params {
    float eye[2][5][4] = {}, last[2][5][4] = {}, viewAxis[3][4] = {};
    float proj[4] = {}, size[4] = {}, tables[4] = {}, sun[4] = {}, knobs[4] = {};
};
static_assert(sizeof(Params) == 28u * 16u, "DirectParams is twenty-eight vec4s");
/// The set: the block, the prepass, the geometry a ray's start reads, the job's own.
constexpr VkDescriptorType kTypes[] = {
    VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_STORAGE_IMAGE };
}   // namespace

bool PhotonDirect::make(std::string &err) {
    if (mPipeline) return true;
    if (!mFailed.empty()) { err = mFailed; return false; }
    const VkDevice dev = mHost.gatherDevice();
    VkDescriptorSetLayoutBinding b[kBindings] = {};
    for (unsigned i = 0; i < kBindings; ++i) b[i] = { i, kTypes[i], 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
    detail::DescriptorPoolPlan plan;
    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1u;
    pli.pSetLayouts = &mLayout;
    VkShaderModuleCreateInfo smi{};
    smi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smi.codeSize = sizeof(krq_photonSunContactSpv);
    smi.pCode = krq_photonSunContactSpv;
    VkComputePipelineCreateInfo cpi{};
    cpi.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.pName = "main";
    const bool shared = plan.makeLayout(dev, b, kBindings, kMaxViews * kRing, mLayout, err, "photon direct") &&
                        plan.create(dev, "photon direct", VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, mPool, err);
    if (!shared || vkCreatePipelineLayout(dev, &pli, nullptr, &mPipeLayout) != VK_SUCCESS ||
        vkCreateShaderModule(dev, &smi, nullptr, &mModule) != VK_SUCCESS ||
        (cpi.stage.module = mModule, cpi.layout = mPipeLayout, mHost.gatherCreatePipeline(cpi, &mPipeline, "sun contact") != VK_SUCCESS)) {
        mFailed = err.empty() ? "the sun contact's pipeline could not be made" : err;
        err = mFailed;
        return false;
    }
    return true;
}

bool PhotonDirect::fit(Buffer &b, VkDeviceSize bytes, VkBufferUsageFlags usage, std::string &err) {
    if (b.buffer && b.bytes >= bytes) return true;
    if (b.buffer) mHost.gatherRetireBuffer(b.buffer, b.memory);
    b = Buffer();
    if (!mHost.gatherMakeBuffer(bytes, usage, true, b.buffer, b.memory, &b.mapped, err)) return false;
    b.bytes = bytes;
    return true;
}

void PhotonDirect::drop(Work &w) {
    for (unsigned i = 0; i < kRing; ++i) {
        for (Buffer *b : { &w.params[i], &w.rowOfSlot[i] })
            if (b->buffer) mHost.gatherRetireBuffer(b->buffer, b->memory);
        if (w.sets[i]) mHost.gatherRetireSet(w.sets[i], mPool);
    }
    w = Work();
}

void PhotonDirect::forget(const void *key) {
    const auto it = mSun.find(key);
    if (it == mSun.end()) return;
    drop(it->second);
    mSun.erase(it);
}

void PhotonDirect::close() {
    for (auto &kv : mSun) drop(kv.second);
    mSun.clear();
    const VkDevice dev = mHost.gatherDevice();
    if (mPipeline) vkDestroyPipeline(dev, mPipeline, nullptr);
    if (mModule) vkDestroyShaderModule(dev, mModule, nullptr);
    if (mPipeLayout) vkDestroyPipelineLayout(dev, mPipeLayout, nullptr);
    if (mPool) vkDestroyDescriptorPool(dev, mPool, nullptr);
    if (mLayout) vkDestroyDescriptorSetLayout(dev, mLayout, nullptr);
    mPipeline = VK_NULL_HANDLE;
    mModule = VK_NULL_HANDLE;
    mPipeLayout = VK_NULL_HANDLE;
    mPool = VK_NULL_HANDLE;
    mLayout = VK_NULL_HANDLE;
}

bool PhotonDirect::recordSun(const void *key, const Screen &in, const Sun &sun, Ogre::TextureGpu *out, std::string &why) {
    if (!make(why)) return false;
    const auto refuse = [&why](const char *text) { why = text; return false; };
    const detail::GpuScene &gs = in.scene->gpuScene();
    Ogre::UavBufferPacked *const rows = gs.live() ? gs.geomBuffer() : nullptr, *const instances = gs.live() ? gs.instanceBuffer() : nullptr;
    if (!rows || !instances || !in.geomRowOfSlot || in.geomRowOfSlot->empty()) return refuse("the scene's geometry is on no table yet");
    const VkImageView normals = mHost.gatherView(in.normals, detail::RayViewKind::LayerSampled),
                      depth = mHost.gatherView(in.depth, detail::RayViewKind::LayerSampled),
                      store = mHost.gatherView(out, detail::RayViewKind::LayerStorage);
    if (!mHost.gatherInputsMade("the sun contact", { normals, depth, store })) return refuse("an image view could not be made");
    if (mSun.find(key) == mSun.end() && mSun.size() >= kMaxViews) return refuse("too many views cast sun contacts at once");
    Work &w = mSun[key];
    const unsigned ring = w.frame % kRing;
    const VkDeviceSize rowBytes = VkDeviceSize(in.geomRowOfSlot->size()) * sizeof(uint32_t);
    if (!fit(w.params[ring], sizeof(Params), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, why) ||
        !fit(w.rowOfSlot[ring], rowBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, why))
        return false;
    if (!w.sets[ring]) {
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = mPool;
        ai.descriptorSetCount = 1u;
        ai.pSetLayouts = &mLayout;
        if (vkAllocateDescriptorSets(mHost.gatherDevice(), &ai, &w.sets[ring]) != VK_SUCCESS) {
            w.sets[ring] = VK_NULL_HANDLE;
            return refuse("no descriptor set");
        }
    }
    std::memcpy(w.rowOfSlot[ring].mapped, in.geomRowOfSlot->data(), size_t(rowBytes));
    Params p{};
    std::memcpy(p.eye, in.eye, sizeof(p.eye));
    std::memcpy(p.viewAxis, in.viewAxis, sizeof(p.viewAxis));
    std::memcpy(p.proj, in.proj, sizeof(p.proj));
    const float size[4] = { float(in.width), float(in.height), float(in.eyes), float(sun.side) };
    std::memcpy(p.size, size, sizeof(p.size));
    p.tables[0] = float(in.geomRowOfSlot->size());
    p.tables[1] = float(gs.slotCount());
    std::memcpy(&p.tables[2], &in.alphaTable, sizeof(in.alphaTable));
    std::memcpy(p.sun, sun.toward, sizeof(p.sun));
    p.knobs[0] = sun.fade;
    p.knobs[1] = float(sun.mask);
    std::memcpy(w.params[ring].mapped, &p, sizeof(p));

    VkWriteDescriptorSetAccelerationStructureKHR as{};
    as.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
    as.accelerationStructureCount = 1u;
    as.pAccelerationStructures = &in.tlas;
    VkDescriptorBufferInfo buffers[kBindings] = {};
    buffers[1] = { w.params[ring].buffer, 0u, VK_WHOLE_SIZE };
    buffers[4] = { w.rowOfSlot[ring].buffer, 0u, VK_WHOLE_SIZE };
    buffers[5].range = rows->getTotalSizeBytes();
    detail::atomBufferOf(rows, buffers[5].buffer, buffers[5].offset);
    buffers[6].range = instances->getTotalSizeBytes();
    detail::atomBufferOf(instances, buffers[6].buffer, buffers[6].offset);
    const VkImageLayout read = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkDescriptorImageInfo images[kBindings] = {};
    images[2] = { mHost.gatherPointSampler(), normals, read };
    images[3] = { mHost.gatherPointSampler(), depth, read };
    images[7] = { VK_NULL_HANDLE, store, VK_IMAGE_LAYOUT_GENERAL };
    VkWriteDescriptorSet sets[kBindings] = {};
    for (unsigned i = 0; i < kBindings; ++i) {
        sets[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        sets[i].dstSet = w.sets[ring];
        sets[i].dstBinding = i;
        sets[i].descriptorCount = 1u;
        sets[i].descriptorType = kTypes[i];
        sets[i].pNext = i == 0u ? &as : nullptr;
        sets[i].pBufferInfo = buffers[i].buffer ? &buffers[i] : nullptr;
        sets[i].pImageInfo = images[i].imageView ? &images[i] : nullptr;
    }
    vkUpdateDescriptorSets(mHost.gatherDevice(), kBindings, sets, 0u, nullptr);

    // (through Ogre's solver, before the command buffer is taken: a transition closes every encoder)
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    {
        const Ogre::uint8 stage = 1u << Ogre::GPT_COMPUTE_PROGRAM;
        Ogre::BarrierSolver &solver = rs->getBarrierSolver();
        Ogre::ResourceTransitionArray trans;
        solver.resolveTransition(trans, out, Ogre::ResourceLayout::Uav, Ogre::ResourceAccess::Write, stage);
        for (Ogre::TextureGpu *t : { in.normals, in.depth })
            solver.resolveTransition(trans, t, Ogre::ResourceLayout::Texture, Ogre::ResourceAccess::Read, stage);
        for (Ogre::UavBufferPacked *b : { rows, instances }) solver.resolveTransition(trans, b, Ogre::ResourceAccess::Read, stage);
        rs->executeResourceTransition(trans);
    }
    const VkCommandBuffer cmd = mHost.gatherFrameCmd();
    if (!cmd) return refuse("no command buffer");
    const unsigned x = out->getWidth(), y = out->getHeight();
    detail::monitor::CacheScope work(CacheKind::Gi, WorkReason::Camera, 0, "sun.contact", rs, key);
    work.setUnits(x * y * in.eyes / 1000u);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeLayout, 0, 1, &w.sets[ring], 0, nullptr);
    JAH_GPU_CHECKPOINT(cmd);
    vkCmdDispatch(cmd, (x + 7u) / 8u, (y + 7u) / 8u, in.eyes);
    ++w.frame;
    return true;
}

}}   // namespace jahshaka::engine
