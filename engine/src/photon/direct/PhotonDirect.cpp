// PhotonDirect.cpp - the new Photon's direct light on the screen (PhotonDirect.h).
// JAH_ESTIMATE( pixel.sun_visibility, sun_contact ) one fixed ray a pixel toward the sun
// JAH_ESTIMATE( pixel.area_visibility, area_bits ) the area lights' strata, a bit each
#include "photon/direct/PhotonDirect.h"

#include "AtomVulkan.h"
#include "EnginePrivate.h"
#include "GpuCheckpoints.h"
#include "VkDescriptorPools.h"
#include "photon/PhotonComponent.h"

#include <OgreLight.h>
#include <OgreRenderSystem.h>
#include <OgreResourceTransition.h>
#include <OgreTextureGpuManager.h>
#include <Vao/OgreUavBufferPacked.h>

#include <algorithm>
#include <cstring>

#include "rayquery/rq_photon_area_bits_spv.h"
#include "rayquery/rq_photon_area_resolve_spv.h"
#include "rayquery/rq_photon_sun_contact_spv.h"

namespace jahshaka { namespace engine {

namespace {
/// jah_photon_direct.glsl's DirectParams.
struct Params {
    float eye[2][5][4] = {}, last[2][5][4] = {}, viewAxis[3][4] = {};
    float proj[4] = {}, size[4] = {}, tables[4] = {}, sun[4] = {}, knobs[4] = {};
};
static_assert(sizeof(Params) == 28u * 16u, "DirectParams is twenty-eight vec4s");
/// jah_photon_area.glsl's AreaParams.
constexpr unsigned kLights = 4u, kBoxes = 32u, kAreaSide = 2u;   // kAreaSide: pixels across a trace texel
struct AreaParams {
    float light[kLights][4][4] = {}, info[4] = {}, boxes[4] = {}, box[2u * kBoxes][4] = {};
};
static_assert(sizeof(AreaParams) == (kLights * 4u + 2u + 2u * kBoxes) * 16u, "AreaParams is eighty-two vec4s");
/// The set of the three jobs: the block, the prepass, the geometry a ray's start reads; 7 the job's answer; 8 on, the area visibility's.
constexpr VkDescriptorType kTypes[] = {
    VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
    VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
    VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  VK_DESCRIPTOR_TYPE_STORAGE_IMAGE };
VkWriteDescriptorSet entry(unsigned binding, const VkDescriptorBufferInfo *buffer, const VkDescriptorImageInfo *image) {
    VkWriteDescriptorSet s{};
    s.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    s.dstBinding = binding;
    s.descriptorCount = 1u;
    s.descriptorType = kTypes[binding];
    s.pBufferInfo = buffer;
    s.pImageInfo = image;
    return s;
}
}   // namespace

bool PhotonDirect::make(Job job, std::string &err) {
    if (mPipeline[job]) return true;
    if (!mFailed.empty()) { err = mFailed; return false; }
    struct Source { const char *name = nullptr; const uint32_t *code = nullptr; size_t bytes = 0u; };
    static const Source kSource[kJobs] = {
        { "sun contact", krq_photonSunContactSpv, sizeof(krq_photonSunContactSpv) },
        { "area bits", krq_photonAreaBitsSpv, sizeof(krq_photonAreaBitsSpv) },
        { "area resolve", krq_photonAreaResolveSpv, sizeof(krq_photonAreaResolveSpv) },
    };
    const VkDevice dev = mHost.gatherDevice();
    bool ok = true;
    if (!mPipeLayout) {
        VkDescriptorSetLayoutBinding b[kBindings] = {};
        for (unsigned i = 0; i < kBindings; ++i) b[i] = { i, kTypes[i], 1u, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
        detail::DescriptorPoolPlan plan;
        VkPipelineLayoutCreateInfo pli{};
        pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pli.setLayoutCount = 1u;
        pli.pSetLayouts = &mLayout;
        ok = plan.makeLayout(dev, b, kBindings, 2u * kMaxViews * kRing, mLayout, err, "photon direct") &&
             plan.create(dev, "photon direct", VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, mPool, err) &&
             vkCreatePipelineLayout(dev, &pli, nullptr, &mPipeLayout) == VK_SUCCESS;
    }
    VkShaderModuleCreateInfo smi{};
    smi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smi.codeSize = kSource[job].bytes;
    smi.pCode = kSource[job].code;
    VkComputePipelineCreateInfo cpi{};
    cpi.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.pName = "main";
    cpi.layout = mPipeLayout;
    ok = ok && vkCreateShaderModule(dev, &smi, nullptr, &mModule[job]) == VK_SUCCESS;
    cpi.stage.module = mModule[job];
    if (!ok || mHost.gatherCreatePipeline(cpi, &mPipeline[job], kSource[job].name) != VK_SUCCESS) {
        mFailed = std::string("the pipeline could not be made: ") + kSource[job].name + (err.empty() ? "" : ": " + err);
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
        for (Buffer *b : { &w.params[i], &w.rowOfSlot[i], &w.area[i] }) {
            if (b->buffer) mHost.gatherRetireBuffer(b->buffer, b->memory);
            *b = Buffer();
        }
        if (w.sets[i]) mHost.gatherRetireSet(w.sets[i], mPool);
        w.sets[i] = VK_NULL_HANDLE;
    }
    w.frame = 0u;
}

void PhotonDirect::dropImages(AreaWork &w) {
    for (Ogre::TextureGpu **t : { &w.bits[0], &w.bits[1], &w.surface[0], &w.surface[1], &w.share }) {
        if (*t) mHost.gatherRetireTexture(*t);
        *t = nullptr;
    }
    w.holds = false;
}

void PhotonDirect::forget(const void *key) {
    const auto it = mSun.find(key);
    if (it == mSun.end()) return;
    drop(it->second);
    mSun.erase(it);
}

void PhotonDirect::forgetArea(const void *key) {
    const auto it = mArea.find(key);
    if (it == mArea.end()) return;
    dropImages(it->second);
    drop(it->second);
    mArea.erase(it);
}

void PhotonDirect::close() {
    for (auto &kv : mSun) drop(kv.second);
    mSun.clear();
    for (auto &kv : mArea) {
        dropImages(kv.second);
        drop(kv.second);
    }
    mArea.clear();
    const VkDevice dev = mHost.gatherDevice();
    for (unsigned j = 0; j < kJobs; ++j) {
        if (mPipeline[j]) vkDestroyPipeline(dev, mPipeline[j], nullptr);
        if (mModule[j]) vkDestroyShaderModule(dev, mModule[j], nullptr);
        mPipeline[j] = VK_NULL_HANDLE;
        mModule[j] = VK_NULL_HANDLE;
    }
    if (mPipeLayout) vkDestroyPipelineLayout(dev, mPipeLayout, nullptr);
    if (mPool) vkDestroyDescriptorPool(dev, mPool, nullptr);
    if (mLayout) vkDestroyDescriptorSetLayout(dev, mLayout, nullptr);
    mPipeLayout = VK_NULL_HANDLE;
    mPool = VK_NULL_HANDLE;
    mLayout = VK_NULL_HANDLE;
}

bool PhotonDirect::bind(Work &w, const Screen &in, const Sun &sun, const float (*last)[5][4], std::vector<VkWriteDescriptorSet> sets,
                        const std::vector<Ogre::TextureGpu *> &written, const std::vector<Ogre::TextureGpu *> &read, std::string &why) {
    const auto refuse = [&why](const char *text) { why = text; return false; };
    const detail::GpuScene &gs = in.scene->gpuScene();
    Ogre::UavBufferPacked *const rows = gs.live() ? gs.geomBuffer() : nullptr, *const instances = gs.live() ? gs.instanceBuffer() : nullptr;
    if (!rows || !instances || !in.geomRowOfSlot || in.geomRowOfSlot->empty()) return refuse("the scene's geometry is on no table yet");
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
    std::memcpy(p.last, last, sizeof(p.last));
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
    VkDescriptorBufferInfo params{ w.params[ring].buffer, 0u, VK_WHOLE_SIZE }, slots{ w.rowOfSlot[ring].buffer, 0u, VK_WHOLE_SIZE },
        geometry{ VK_NULL_HANDLE, 0u, rows->getTotalSizeBytes() }, placed{ VK_NULL_HANDLE, 0u, instances->getTotalSizeBytes() };
    detail::atomBufferOf(rows, geometry.buffer, geometry.offset);
    detail::atomBufferOf(instances, placed.buffer, placed.offset);
    const VkDescriptorImageInfo normals{ mHost.gatherPointSampler(), mHost.gatherView(in.normals, detail::RayViewKind::LayerSampled), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        depth{ mHost.gatherPointSampler(), mHost.gatherView(in.depth, detail::RayViewKind::LayerSampled), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    sets.push_back(entry(0u, nullptr, nullptr));
    sets.back().pNext = &as;
    sets.push_back(entry(1u, &params, nullptr));
    sets.push_back(entry(2u, nullptr, &normals));
    sets.push_back(entry(3u, nullptr, &depth));
    sets.push_back(entry(4u, &slots, nullptr));
    sets.push_back(entry(5u, &geometry, nullptr));
    sets.push_back(entry(6u, &placed, nullptr));
    for (VkWriteDescriptorSet &s : sets) s.dstSet = w.sets[ring];
    vkUpdateDescriptorSets(mHost.gatherDevice(), uint32_t(sets.size()), sets.data(), 0u, nullptr);

    // (through Ogre's solver, before the command buffer is taken: a transition closes every encoder)
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    const Ogre::uint8 stage = 1u << Ogre::GPT_COMPUTE_PROGRAM;
    Ogre::BarrierSolver &solver = rs->getBarrierSolver();
    Ogre::ResourceTransitionArray trans;
    for (Ogre::TextureGpu *t : written) solver.resolveTransition(trans, t, Ogre::ResourceLayout::Uav, Ogre::ResourceAccess::ReadWrite, stage);
    for (Ogre::TextureGpu *t : read) solver.resolveTransition(trans, t, Ogre::ResourceLayout::Texture, Ogre::ResourceAccess::Read, stage);
    for (Ogre::TextureGpu *t : { in.normals, in.depth }) solver.resolveTransition(trans, t, Ogre::ResourceLayout::Texture, Ogre::ResourceAccess::Read, stage);
    for (Ogre::UavBufferPacked *b : { rows, instances }) solver.resolveTransition(trans, b, Ogre::ResourceAccess::Read, stage);
    rs->executeResourceTransition(trans);
    return true;
}

void PhotonDirect::dispatch(VkCommandBuffer cmd, const Work &w, Job job, unsigned x, unsigned y, unsigned layers) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeline[job]);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, mPipeLayout, 0, 1, &w.sets[w.frame % kRing], 0, nullptr);
    JAH_GPU_CHECKPOINT(cmd);
    vkCmdDispatch(cmd, (x + 7u) / 8u, (y + 7u) / 8u, layers);
}

bool PhotonDirect::recordSun(const void *key, const Screen &in, const Sun &sun, Ogre::TextureGpu *out, std::string &why) {
    if (!make(kSunJob, why)) return false;
    const VkDescriptorImageInfo store{ VK_NULL_HANDLE, mHost.gatherView(out, detail::RayViewKind::LayerStorage), VK_IMAGE_LAYOUT_GENERAL };
    const VkImageView normals = mHost.gatherView(in.normals, detail::RayViewKind::LayerSampled), depth = mHost.gatherView(in.depth, detail::RayViewKind::LayerSampled);
    if (!mHost.gatherInputsMade("the sun contact", { normals, depth, store.imageView })) {
        why = "an image view could not be made";
        return false;
    }
    if (mSun.find(key) == mSun.end() && mSun.size() >= kMaxViews) { why = "too many views cast sun contacts at once"; return false; }
    Work &w = mSun[key];
    if (!bind(w, in, sun, in.eye, { entry(7u, nullptr, &store) }, { out }, {}, why)) return false;
    const VkCommandBuffer cmd = mHost.gatherFrameCmd();
    if (!cmd) { why = "no command buffer"; return false; }
    detail::monitor::CacheScope work(CacheKind::Gi, WorkReason::Camera, 0, "sun.contact", mHost.gatherRenderSystem(), key);
    work.setUnits(out->getWidth() * out->getHeight() * in.eyes / 1000u);
    dispatch(cmd, w, kSunJob, out->getWidth(), out->getHeight(), in.eyes);
    ++w.frame;
    return true;
}

unsigned long long PhotonDirect::areaBytes(const void *key) const {
    const auto it = mArea.find(key);
    if (it == mArea.end()) return 0ull;
    unsigned long long bytes = 0ull;
    for (const Ogre::TextureGpu *t : { it->second.bits[0], it->second.bits[1], it->second.surface[0], it->second.surface[1], it->second.share })
        if (t) bytes += 8ull * t->getWidth() * t->getHeight() * t->getDepthOrSlices();
    return bytes;
}

bool PhotonDirect::recordArea(const void *key, const Screen &in, const Area &area, Ogre::TextureGpu *out, std::string &why) {
    if (!make(kAreaBitsJob, why) || !make(kAreaResolveJob, why)) return false;
    if (mArea.find(key) == mArea.end() && mArea.size() >= kMaxViews) { why = "too many views with area lights at once"; return false; }
    AreaWork &w = mArea[key];
    const unsigned x = (in.width + kAreaSide - 1u) / kAreaSide, y = (in.height + kAreaSide - 1u) / kAreaSide;
    const unsigned lights = unsigned(std::min<size_t>(area.lights->size(), kLights));
    Ogre::RenderSystem *rs = mHost.gatherRenderSystem();
    if (!w.share || w.share->getWidth() != x || w.share->getHeight() != y || w.share->getDepthOrSlices() != in.eyes ||
        w.bits[0]->getDepthOrSlices() != in.eyes * lights) {
        dropImages(w);
        static unsigned sSerial = 0u;
        const auto texture = [&](unsigned layers) {
            Ogre::TextureGpu *t = rs->getTextureGpuManager()->createTexture("JahPhotonArea/" + std::to_string(++sSerial), Ogre::GpuPageOutStrategy::Discard,
                                                                            Ogre::TextureFlags::Uav, Ogre::TextureTypes::Type2DArray);
            t->setResolution(x, y, layers);
            t->setPixelFormat(Ogre::PFG_RG32_UINT);
            t->setNumMipmaps(1u);
            t->_transitionTo(Ogre::GpuResidency::Resident, nullptr);
            return t;
        };
        for (unsigned k = 0; k < 2u; ++k) {
            w.bits[k] = texture(in.eyes * lights);
            w.surface[k] = texture(in.eyes);
        }
        w.share = texture(in.eyes);
    }
    const auto storage = [this](Ogre::TextureGpu *t) {
        return VkDescriptorImageInfo{ VK_NULL_HANDLE, mHost.gatherView(t, detail::RayViewKind::LayerStorage), VK_IMAGE_LAYOUT_GENERAL };
    };
    const VkDescriptorImageInfo product = storage(out), bitsLast = storage(w.bits[w.now ^ 1u]), surfaceLast = storage(w.surface[w.now ^ 1u]),
                                bitsNow = storage(w.bits[w.now]), surfaceNow = storage(w.surface[w.now]), share = storage(w.share),
                                rough{ mHost.gatherPointSampler(), mHost.gatherView(area.roughness, detail::RayViewKind::LayerSampled), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    const VkImageView normals = mHost.gatherView(in.normals, detail::RayViewKind::LayerSampled), depth = mHost.gatherView(in.depth, detail::RayViewKind::LayerSampled);
    if (!mHost.gatherInputsMade("the area visibility", { normals, depth, rough.imageView,
                                                         product.imageView, bitsLast.imageView, surfaceLast.imageView, bitsNow.imageView,
                                                         surfaceNow.imageView, share.imageView })) {
        why = "an image view could not be made";
        return false;
    }

    // ---- THE LIGHTS, AND WHAT CHANGED: another set of lights starts every texel again; a light that moved, an edited material (a caster's
    // alpha) or a list of changes this view missed asks every stratum again; a listed mover's box, the texels whose rays it crosses
    AreaParams p{};
    std::vector<float> placed;
    for (unsigned i = 0; i < lights; ++i) {
        const Ogre::Light *l = (*area.lights)[i];
        Ogre::Vector3 corner[4];
        detail::lightextras::areaLightCorners(l, corner);
        const Ogre::Vector3 v[4] = { corner[0], corner[1] - corner[0], corner[3] - corner[0], l->getDerivedDirection() };
        const float fourth[4] = { l->getDoubleSided() ? 1.0f : 0.0f, l->getAttenuationRange(), 0.0f, 0.0f };
        for (unsigned k = 0; k < 4u; ++k) {
            const float lane[4] = { float(v[k].x), float(v[k].y), float(v[k].z), fourth[k] };
            std::memcpy(p.light[i][k], lane, sizeof(lane));
            placed.insert(placed.end(), lane, lane + 4);
        }
    }
    const detail::PhotonComponent &photon = in.scene->photon();
    const unsigned long long edits = photon.materialEditSerial(), close = photon.regionCloseSerial(), lastInput = photon.lastInputCloseSerial();
    placed.push_back(float(edits & 0xFFFFFFull));
    placed.push_back(float((edits >> 24u) & 0xFFFFFFull));
    if (w.scene != in.scene || w.lights != *area.lights) w.holds = false;
    const GiChangedRegions &changed = photon.changedRegions();
    const bool fresh = close != w.closeSeen;
    bool all = placed != w.placed || (w.closeSeen && lastInput > w.closeSeen && lastInput < close) ||
               (fresh && changed.available && (changed.overflow != 0u || changed.restart));
    unsigned boxes = 0u;
    if (fresh && changed.available)
        for (const GiChangedRegion &r : changed.regions) {
            if (r.kind != GiRegionKind::Mover) continue;
            // (merged to fit, never one dropped)
            float *lo = p.box[2u * (boxes % kBoxes)], *hi = p.box[2u * (boxes % kBoxes) + 1u];
            const float l[3] = { r.lo.x, r.lo.y, r.lo.z }, u[3] = { r.hi.x, r.hi.y, r.hi.z };
            for (unsigned c = 0; c < 3u; ++c) {
                lo[c] = boxes < kBoxes ? l[c] : std::min(lo[c], l[c]);
                hi[c] = boxes < kBoxes ? u[c] : std::max(hi[c], u[c]);
            }
            ++boxes;
        }
    p.info[0] = float(lights);
    p.info[1] = float(area.strata);
    p.info[2] = w.holds ? 1.0f : 0.0f;
    p.info[3] = all ? 1.0f : 0.0f;
    p.boxes[0] = float(std::min(boxes, kBoxes));
    Buffer &block = w.area[w.frame % kRing];
    if (!fit(block, sizeof(AreaParams), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, why)) return false;
    std::memcpy(block.mapped, &p, sizeof(p));
    const VkDescriptorBufferInfo params{ block.buffer, 0u, VK_WHOLE_SIZE };
    Sun sun;
    sun.mask = area.mask;
    sun.side = kAreaSide;
    if (!bind(w, in, sun, w.holds ? w.last : in.eye,
              { entry(7u, nullptr, &product), entry(8u, &params, nullptr), entry(9u, nullptr, &rough), entry(10u, nullptr, &bitsLast),
                entry(11u, nullptr, &surfaceLast), entry(12u, nullptr, &bitsNow), entry(13u, nullptr, &surfaceNow), entry(14u, nullptr, &share) },
              { out, w.bits[0], w.bits[1], w.surface[0], w.surface[1], w.share }, { area.roughness }, why))
        return false;
    const VkCommandBuffer cmd = mHost.gatherFrameCmd();
    if (!cmd) { why = "no command buffer"; return false; }
    {
        detail::monitor::CacheScope work(CacheKind::Gi, WorkReason::Camera, 0, "area.vis", rs, key);
        work.setUnits(x * y * in.eyes * lights / 1000u);
        dispatch(cmd, w, kAreaBitsJob, x, y, in.eyes);
    }
    VkMemoryBarrier m{};
    m.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    m.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    m.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &m, 0, nullptr, 0, nullptr);
    {
        detail::monitor::CacheScope work(CacheKind::Gi, WorkReason::Camera, 0, "area.resolve", rs, key);
        work.setUnits(in.width * in.height * in.eyes / 1000u);
        dispatch(cmd, w, kAreaResolveJob, in.width, in.height, in.eyes);
    }
    w.now ^= 1u;
    w.holds = true;
    w.scene = in.scene;
    w.lights = *area.lights;
    w.placed = placed;
    w.closeSeen = close;
    std::memcpy(w.last, in.eye, sizeof(w.last));
    ++w.frame;
    return true;
}

}}   // namespace jahshaka::engine
