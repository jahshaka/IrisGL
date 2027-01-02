// ATOM P3's SUBSTRATE — THE GENERIC CULL: test, compact, and write the draw
// commands, all three on the device (SPECS/atom/A4_SUBSTRATE_CULL_DESIGN.md
// section 1; PHOTON_ATOM_CONTRACT.md section 3's cull row).
//
// WHAT IT IS. One entry point, `OgreScene::runGpuCull`, that takes a consumer's
// request and leaves the answer in device buffers. Three compute jobs:
//
//   1. Jahshaka/CullTest    — one thread per instance of the GPU scene's table:
//                             predicates, frustum, the optional depth pyramid,
//                             and the level rule. Writes a visibility word and a
//                             per-slot level.
//   2. Jahshaka/CullCompact — a shared-memory prefix sum per workgroup plus one
//                             global atomic for its base: the bitmap becomes a
//                             LIST and the count is written by the GPU.
//   3. Jahshaka/CullDraws   — one VkDrawIndexedIndirectCommand per survivor,
//                             DISPATCHED INDIRECTLY off job 2's count
//                             (fork 1bccc3f93+a98e2b0af (was 0032)). After job 1 is dispatched no
//                             host learns how much work there is.
//
// THE HOST'S WHOLE SHARE is the request: 224 bytes and a zeroed 32-byte counter,
// uploaded, and three dispatches recorded. `GpuCullResult::requestMs` measures
// it rather than claiming it.
//
// ITS CONSUMERS are the id pass and the caster cut (OgreAtomIdPass.cpp,
// OgreAtomCasterPass.cpp), every frame; engine.lod_rule_parity drives it through
// the public `gpuCull` door, and atom.hidden_cut / atom.cluster_occlusion read
// what its lists draw.
//
// THE BARRIERS. Every hand-off between the jobs goes through Ogre's
// BarrierSolver (`analyzeBarriers` + `executeResourceTransition`), which is
// exactly right for compute-write -> compute-read. The ONE edge it cannot
// express is compute-write -> indirect-read, and fork 1bccc3f93+a98e2b0af (was 0032) issues that by hand
// inside `_dispatchIndirect`; the stage-0 spike measured the same edge with
// synchronization validation clean on both devices (FINDINGS 7.2), and
// NANITE_SPEC's N-3 stays closed.
#include "EnginePrivate.h"
#include "GpuCull.h"
#include "GpuScene.h"

#include <OgreHlmsCompute.h>
#include <OgreHlmsComputeJob.h>
#include <OgreHlmsManager.h>
#include <OgreMesh2.h>
#include <OgreRenderSystem.h>
#include <OgreResourceTransition.h>
#include <OgreRoot.h>
#include <OgreTextureGpu.h>
#include <Vao/OgreAsyncTicket.h>
#include <Vao/OgreUavBufferPacked.h>
#include <Vao/OgreVaoManager.h>

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstring>
#include <vector>
#include "jahshaka/engine/Culling.h"
#include "jahshaka/engine/Monitor.h"

namespace jahshaka {
namespace engine {
namespace detail {

GpuCull::~GpuCull() { destroy(); }

void GpuCull::destroy() {
    if (mVao) {
        if (mCutStream) mVao->destroyUavBuffer(mCutStream);
        if (mCutTriWords) mVao->destroyUavBuffer(mCutTriWords);
        if (mCutRecords) mVao->destroyUavBuffer(mCutRecords);
        if (mCutSlotBase) mVao->destroyUavBuffer(mCutSlotBase);
        if (mDraws) mVao->destroyUavBuffer(mDraws);
        if (mHeld) mVao->destroyUavBuffer(mHeld);
        if (mCount) mVao->destroyUavBuffer(mCount);
        if (mSurvivors) mVao->destroyUavBuffer(mSurvivors);
        if (mLevels) mVao->destroyUavBuffer(mLevels);
        if (mVisible) mVao->destroyUavBuffer(mVisible);
        if (mParams) mVao->destroyUavBuffer(mParams);
        if (mGroups) mVao->destroyUavBuffer(mGroups);
    }
    mDraws = mCount = mSurvivors = mLevels = mVisible = mParams = mHeld = mGroups = nullptr;
    mCutStream = mCutTriWords = mCutRecords = mCutSlotBase = nullptr;
    if (mVao) {
        if (mRejected) mVao->destroyUavBuffer(mRejected);
        if (mClusterDraws) mVao->destroyUavBuffer(mClusterDraws);
        if (mClusterIds) mVao->destroyUavBuffer(mClusterIds);
    }
    mRejected = mClusterDraws = mClusterIds = nullptr;
    mRejectedBudget = 0u;
    mCutIndexBudget = mCutRecordBudget = mCutSlotCapacity = 0u;
    mVao = nullptr;
    mCapacity = 0u;
}

/// THE CUT'S BUFFERS. The stream, its triangle words and the records are sized by
/// the BUDGET (never per frame: re-created only when an overflow raised it), the
/// per-slot base by the list's slot capacity. Nothing in them is state between
/// requests — every word a reader reads is written by the request it reads.
bool GpuCull::ensureCut(Ogre::VaoManager *vao, std::string &err, uint32_t sceneNeed, uint32_t rootCutReserve) {
    if (!mParams || vao != mVao) {
        err = "gpucull: the cut's buffers need the list's (ensure first)";
        return false;
    }
    if (!mCutSlotBase || mCutSlotCapacity < mCapacity) {
        if (mCutSlotBase) vao->destroyUavBuffer(mCutSlotBase);
        mCutSlotBase = vao->createUavBuffer(mCapacity, sizeof(uint32_t), 0, nullptr, false);
        mCutSlotCapacity = mCapacity;
    }
    mRootCutReserve = rootCutReserve;   // the reserve stands under the test door too (reserveFor caps it at half the forced budget; ATOM-8 merge read F1)
    if (!mCutIgnoreScene) {
        // The main region must hold the scene's need beside the reserve, and the reserve be whole (<= half a budget).
        uint32_t want = mCutWantBudget;
        while (want < kCutIndexBudgetCeiling &&
               (want - reserveFor(want) < sceneNeed || reserveFor(want) < mRootCutReserve))
            want *= 2u;
        mCutWantBudget = std::min(want, kCutIndexBudgetCeiling);
    }
    if (mCutStream && mCutIndexBudget >= mCutWantBudget && !mCutForceCreate) return true;
    mCutForceCreate = false;
    if (atomTraceOn())
        atomTrace("cut buffers re-created: budget " + std::to_string(mCutIndexBudget) + " -> " +
                  std::to_string(mCutWantBudget) + " indices (scene need " + std::to_string(sceneNeed) + ")");
    if (mCutStream) vao->destroyUavBuffer(mCutStream);
    if (mCutTriWords) vao->destroyUavBuffer(mCutTriWords);
    if (mCutRecords) vao->destroyUavBuffer(mCutRecords);
    mCutIndexBudget = mCutWantBudget;
    mCutRecordBudget = mCutIndexBudget / kCutIndicesPerRecord;
    mCutStream = vao->createUavBuffer(mCutIndexBudget, sizeof(uint32_t), 0, nullptr, false);
    mCutTriWords = vao->createUavBuffer(size_t(mCutIndexBudget / 3u) * 2u, sizeof(uint32_t), 0, nullptr, false);
    mCutRecords = vao->createUavBuffer(mCutRecordBudget, 4u * sizeof(uint32_t), 0, nullptr, false);
    return mCutStream && mCutTriWords && mCutRecords;
}

/// THE OCCLUSION'S BUFFERS (ATOM-8 stage 1), at the wanted budget: re-created only when it grew.
bool GpuCull::ensureOcclusion(Ogre::VaoManager *vao, bool late, std::string &err) {
    if (!mParams || vao != mVao) {
        err = "gpucull: the occlusion's buffers need the list's (ensure first)";
        return false;
    }
    const bool have = late ? (mClusterDraws && mClusterIds) : mRejected != nullptr;
    if (have && mRejectedBudget >= mRejectedWant) return true;
    if (mRejected) vao->destroyUavBuffer(mRejected);
    if (mClusterDraws) vao->destroyUavBuffer(mClusterDraws);
    if (mClusterIds) vao->destroyUavBuffer(mClusterIds);
    mRejected = mClusterDraws = mClusterIds = nullptr;
    mRejectedBudget = mRejectedWant;
    if (!late) {
        mRejected = vao->createUavBuffer(mRejectedBudget, 4u * sizeof(uint32_t), 0, nullptr, false);
        return mRejected != nullptr;
    }
    mClusterDraws = vao->createUavBuffer(size_t(mRejectedBudget) * kRanges * kDrawWords, sizeof(uint32_t), 0, nullptr,
                                         false);
    mClusterIds = vao->createUavBuffer(mRejectedBudget, 2u * sizeof(uint32_t), 0, nullptr, false);
    return mClusterDraws && mClusterIds;
}

void GpuCull::noteRejectedOverflow(uint32_t overflowed, uint32_t asked) {
    if (!overflowed) return;
    uint32_t want = mRejectedWant;
    while (want < kRejectedBudgetCeiling && want < asked) want *= 2u;
    mRejectedWant = std::min(want, kRejectedBudgetCeiling);
}

void GpuCull::noteCutOverflow(uint32_t overflowedInstances, uint32_t indicesAsked, uint32_t recordsAsked) {
    if (!overflowedInstances) return;
    // SIZED FROM WHAT WAS ASKED, never a blind doubling: the ring reports the same
    // overflow for every frame in flight (4-5 of them), and a doubling per report
    // overshot a 209 k need to 4.4 M (measured by the archived atom.cluster_crack's part E).
    uint32_t want = mCutWantBudget;
    while (want < kCutIndexBudgetCeiling &&
           (want - reserveFor(want) < indicesAsked || want / kCutIndicesPerRecord < recordsAsked))
        want *= 2u;
    if (atomTraceOn())
        atomTrace("cut overflow read back: " + std::to_string(overflowedInstances) + " instances, " +
                  std::to_string(indicesAsked) + " indices asked, the next budget " + std::to_string(mCutWantBudget) +
                  " -> " + std::to_string(std::min(want, kCutIndexBudgetCeiling)));
    mCutWantBudget = std::min(want, kCutIndexBudgetCeiling);
}

/// `slotCapacity` IS THE TABLE'S CAPACITY AND NOT ITS COUNT, and the difference
/// is a re-create per request: the GPU scene's capacity doubles (64, 128, 256...)
/// and stands still between grows, while its COUNT moves every time an item is
/// attached — sizing to the count would destroy and rebuild all six buffers on
/// the first request after any attach, which is exactly the per-frame allocation
/// the header promises never happens.
bool GpuCull::ensure(Ogre::VaoManager *vao, uint32_t slotCapacity, std::string &err) {
    if (!vao) {
        err = "gpucull: no VaoManager (the NULL render system) — the cull is unsupported";
        return false;
    }
    if (mParams && mVao == vao && slotCapacity <= mCapacity) return true;
    // A GROW IS A RE-CREATE: the buffers hold no state between requests (every
    // one of them is written before it is read), so there is nothing to carry
    // over — which is what makes the grow a free operation rather than a copy.
    const uint32_t want = std::max(slotCapacity, 64u);
    destroy();
    mVao = vao;
    std::vector<uint32_t> zeros(size_t(want) * kDrawWords, 0u);
    GpuCullParams p;
    mParams = vao->createUavBuffer(1u, sizeof(GpuCullParams), 0, &p, false);
    mVisible = vao->createUavBuffer(want, sizeof(uint32_t), 0, zeros.data(), false);
    mLevels = vao->createUavBuffer(want, sizeof(uint32_t), 0, zeros.data(), false);
    mSurvivors = vao->createUavBuffer(want, sizeof(uint32_t), 0, zeros.data(), false);
    mCount = vao->createUavBuffer(kCountElements, sizeof(uint32_t), 0, zeros.data(), false);
    {
        const uint32_t one[3] = { 1u, 1u, 1u };
        mGroups = vao->createUavBuffer(3u, sizeof(uint32_t), 0, const_cast<uint32_t *>(one), false);
    }
    // Four ranges of commands (rangeFirst): the survivors', the two-sided, the masked and the masked two-sided.
    zeros.resize(size_t(want) * kDrawWords * kRanges, 0u);
    mDraws = vao->createUavBuffer(size_t(want) * kDrawWords * kRanges, sizeof(uint32_t), 0, zeros.data(),
                                  false);
    {
        // Three words a slot: the held level, and the node id and mesh it was held for.
        const std::vector<uint32_t> none(size_t(want) * 3u, 0xFFFFFFFFu);
        mHeld = vao->createUavBuffer(want * 3u, sizeof(uint32_t), 0, const_cast<uint32_t *>(none.data()),
                                     false);
    }
    mCapacity = want;
    return mParams != nullptr;
}

namespace {

Ogre::DescriptorSetUav::BufferSlot cullSlot(Ogre::UavBufferPacked *buffer,
                                            Ogre::ResourceAccess::ResourceAccess access) {
    Ogre::DescriptorSetUav::BufferSlot slot = Ogre::DescriptorSetUav::BufferSlot::makeEmpty();
    slot.buffer = buffer;
    slot.offset = 0;
    slot.sizeBytes = 0;   // to the end
    slot.access = access;
    return slot;
}

/// Reads `count` uints out of a UAV buffer. `readRequest` records the download
/// and the ticket's map() waits on Ogre's own fence for it — the documented
/// route, and it covers the compute writes (VulkanQueue::prepareForDownload
/// charges a UAV source with SHADER_WRITE from every stage before the copy).
void readUints(Ogre::UavBufferPacked *buffer, uint32_t first, uint32_t count,
               std::vector<unsigned> &out) {
    out.assign(count, 0u);
    if (!count) return;
    Ogre::AsyncTicketPtr ticket = buffer->readRequest(first, count);
    std::memcpy(out.data(), ticket->map(), size_t(count) * sizeof(uint32_t));
    ticket->unmap();
}

/// Clears every binding of the three jobs. Safe on a job that was never bound,
/// and it must stay that way: the failure path calls it at any point in the
/// sequence. THE JOBS OUTLIVE A REQUEST (they live in HlmsCompute) and their
/// descriptor sets hold RAW pointers, so leaving a slot pointing at a buffer a
/// later grow destroyed is a dangling read in whoever dispatches next.
void unbindCullJobs(Ogre::HlmsComputeJob *test, Ogre::HlmsComputeJob *compact,
                    Ogre::HlmsComputeJob *draws) {
    const Ogre::DescriptorSetUav::BufferSlot empty =
        Ogre::DescriptorSetUav::BufferSlot::makeEmpty();
    if (test) {
        for (uint8_t i = 0; i < test->getNumUavUnits(); ++i) test->_setUavBuffer(i, empty);
        test->setIndirectDispatchBuffer(0);
    }
    if (compact) {
        for (uint8_t i = 0; i < 4u; ++i) compact->_setUavBuffer(i, empty);
        compact->setIndirectDispatchBuffer(0);
    }
    if (draws) {
        for (uint8_t i = 0; i < 6u; ++i) draws->_setUavBuffer(i, empty);
        draws->setIndirectDispatchBuffer(0);
    }
}

/// The cut's jobs, cleared the same way - THEIR PYRAMID TOO (ATOM-8: the texture units hold raw pointers like the
/// buffers; recordPyramid clears its own the same way).
void unbindCutJobs(Ogre::HlmsComputeJob *cut, Ogre::HlmsComputeJob *emit, Ogre::HlmsComputeJob *late = nullptr) {
    const Ogre::DescriptorSetUav::BufferSlot empty =
        Ogre::DescriptorSetUav::BufferSlot::makeEmpty();
    if (cut) {
        for (uint8_t i = 0; i < uint8_t(cut->getNumUavUnits()); ++i) cut->_setUavBuffer(i, empty);
        if (cut->getNumTexUnits()) cut->setTexture(0u, Ogre::DescriptorSetTexture2::TextureSlot::makeEmpty());
        cut->setIndirectDispatchBuffer(0);
    }
    if (late) {
        for (uint8_t i = 0; i < 10u; ++i) late->_setUavBuffer(i, empty);
        late->setTexture(0u, Ogre::DescriptorSetTexture2::TextureSlot::makeEmpty());
        late->setIndirectDispatchBuffer(0);
    }
    if (emit) {
        for (uint8_t i = 0; i < 9u; ++i) emit->_setUavBuffer(i, empty);
        emit->setIndirectDispatchBuffer(0);
    }
}

/// One dispatch with the barriers its bindings imply — and ITS OWN MONITOR ROW
/// (lane TEST-1, the perf audit's F3): the cull's jobs used to report a wall-clock
/// "slope" through a measuring door (GpuCullRequest::measureIterations, deleted —
/// it measured the CPU's recording and submission, not the GPU). In a capture each
/// job is a CacheScope row now, nested in the pass that records it (the Atom id
/// pass, a caster pass) or adopted by the next frame when a tool records it.
void dispatchWithBarriers(Ogre::RenderSystem *rs, Ogre::HlmsCompute *hc,
                          Ogre::HlmsComputeJob *job, const char *row) {
    Ogre::ResourceTransitionArray &rt = rs->getBarrierSolver().getNewResourceTransitionsArrayTmp();
    job->analyzeBarriers(rt);
    rs->executeResourceTransition(rt);
    if (!row) { hc->dispatch(job, 0, 0); return; }
    monitor::CacheScope scope(CacheKind::Cull, WorkReason::Camera, 0, row, rs);
    hc->dispatch(job, 0, 0);
}

}  // namespace

// ---------------------------------------------------------------------------
// THE RECORDING HALF — the request uploaded and the three jobs dispatched, NOTHING
// read back: what a frame's own consumer (the visibility buffer's id pass,
// OgreAtomIdPass.cpp) calls from inside a pass, where a readback would stall the
// frame. The answer stays in the cull's buffers (count, survivors, levels, draws).
bool OgreScene::recordGpuCull(GpuCull &cull, const GpuCullRequest &req, Ogre::TextureGpu *hzb,
                              std::string &err, double *requestMs, const GpuCull *prior,
                              CullRows rows, const CullReceivers *receivers, Ogre::UavBufferPacked *probe,
                              Ogre::UavBufferPacked *hzbProbe) {
    // The rows' names, static (a CacheScope keeps the pointer for its sample). A CASTER's
    // cull files NO rows: it runs once per shadow map re-rendered, inside the caster pass
    // whose own row already holds its time: five scopes (ten timestamps) a map would be a
    // capture's cost per shadow map for a detail no reading needs, and nested rows add
    // nothing to the frame's coverage.
    static const char *const kRows[3][5] = {
        { "cull.test", "cull.compact", "cull.draws", "cull.cut", "cull.emit" },
        { "id.cull.test", "id.cull.compact", "id.cull.draws", "id.cull.cut", "id.cull.emit" },
        { nullptr, nullptr, nullptr, nullptr, nullptr } };
    const char *const *row = kRows[unsigned(rows)];
    ensureGpuTables();
    Ogre::RenderSystem *rs = mRoot ? mRoot->getRenderSystem() : nullptr;
    Ogre::HlmsCompute *hc =
        mRoot && mRoot->getHlmsManager() ? mRoot->getHlmsManager()->getComputeHlms() : nullptr;
    if (!rs || !hc || !mGpuScene.live() || !rs->supportsIndirectDispatch()) {
        err = "the GPU cull has no device here (no compute, no GPU scene or no indirect dispatch)";
        return false;
    }
    Ogre::HlmsComputeJob *test = hc->findComputeJobNoThrow("Jahshaka/CullTest");
    Ogre::HlmsComputeJob *compact = hc->findComputeJobNoThrow("Jahshaka/CullCompact");
    Ogre::HlmsComputeJob *draws = hc->findComputeJobNoThrow("Jahshaka/CullDraws");
    if (!test || !compact || !draws) {
        err = "engine: the cull compute jobs are missing — "
              "media/Hlms/Jahshaka/JahshakaCompute.material.json is not staged";
        return false;
    }
    const uint32_t instances = mGpuScene.slotCount();
    // THE TABLE'S CAPACITY, not this request's instance count (see `ensure`).
    if (!cull.ensure(rs->getVaoManager(), std::max(mGpuScene.slotCapacity(), 1u), err))
        return false;
    // THE DISOCCLUSION PASS reads the first pass's visibility words by slot: its list
    // must cover the table this request tests.
    if (prior && (!prior->visible() || prior->capacity() < instances)) {
        err = "the disocclusion pass's first list does not cover the table";
        return false;
    }
    // THE CUT (mode 3): its two jobs and its per-frame buffers at the current budget,
    // and the DAG tables on the device before anything binds them.
    const bool cutMode = req.mode >= 3u;
    Ogre::HlmsComputeJob *cutJob = cutMode ? hc->findComputeJobNoThrow("Jahshaka/CullCut") : nullptr;
    Ogre::HlmsComputeJob *emitJob = cutMode ? hc->findComputeJobNoThrow("Jahshaka/CullEmit") : nullptr;
    // THE PER-CLUSTER OCCLUSION (ATOM-8 stage 1): a first list with a pyramid appends to its rejected list; the late
    // list (`prior` = the first) with one re-tests the first's rejected list (the late cut job) and drops its own
    // re-tested objects' hidden clusters. No pyramid = no depth test (the pixel-centre cull still runs).
    const bool occlusion = cutMode && req.clusterOcclusion;
    const bool appendRejected = occlusion && hzb && !prior;
    const bool lateClusters = occlusion && hzb && prior && prior->rejected() && mGpuScene.clusterBoxBuffer();
    Ogre::HlmsComputeJob *lateJob = lateClusters ? hc->findComputeJobNoThrow("Jahshaka/CullCutLate") : nullptr;
    if (lateClusters && !lateJob) {
        err = "engine: the late cut's compute job is missing — "
              "media/Hlms/Jahshaka/JahshakaCompute.material.json is not staged";
        return false;
    }
    if (cutMode) {
        if (!cutJob || !emitJob) {
            err = "engine: the cut's compute jobs are missing — "
                  "media/Hlms/Jahshaka/JahshakaCompute.material.json is not staged";
            return false;
        }
        mGpuScene.flushClusterTables();
        mGpuScene.flushGeomRows();
        if (!cull.ensureCut(rs->getVaoManager(), err, mCutIndexNeed, mGpuScene.rootCutIndices())) return false;
        if (prior) cull.followRejectedBudget(*prior);
        if (appendRejected && !cull.ensureOcclusion(rs->getVaoManager(), false, err)) return false;
        if (lateClusters && !cull.ensureOcclusion(rs->getVaoManager(), true, err)) return false;
        cull.setClusterStride(lateClusters ? prior->rejectedBudget() : 0u);
        if (!mGpuScene.clusterBuffer() || !mGpuScene.groupBuffer()) {
            err = "the cut's cluster tables could not be created";
            return false;
        }
    }

    // THE HOST'S SHARE (GpuCullResult::requestMs): the request's write and the three
    // dispatches' recording — never the tables' or the list's (re)allocation above.
    const auto tRequest = std::chrono::steady_clock::now();
    JAH_TRY {
        // ---- the request, and the counter it has to start from -------------
        GpuCullParams p;
        std::memcpy(p.planes, req.planes, sizeof(p.planes));
        std::memcpy(p.viewProjRow, req.viewProj, sizeof(p.viewProjRow));
        for (int i = 0; i < 3; ++i) p.eye[i] = req.eye[i];
        p.eye[3] = req.lodHysteresis;
        p.lod[0] = req.pixelTolerance;
        p.lod[1] = req.projScaleY;
        p.lod[2] = req.viewportHeight;
        p.lod[3] = req.orthographic ? 1.0f : 0.0f;
        p.counts[0] = instances;
        p.counts[1] = req.flagsRequired;
        p.counts[2] = req.flagsForbidden;
        p.counts[3] = req.mode;
        p.hzb[0] = hzb ? req.hzbLevels : 0u;
        p.hzb[1] = hzb ? uint32_t(hzb->getWidth()) : 0u;
        p.hzb[2] = hzb ? uint32_t(hzb->getHeight()) : 0u;
        p.hzb[3] = rs->isReverseDepth() ? 1u : 0u;
        p.cut[0] = cutMode ? cull.cutIndexBudget() : 0u;
        p.cut[1] = cutMode ? cull.cutRecordBudget() : 0u;
        p.cut[2] = cutMode ? cull.cutMainBudget() : 0u;
        p.cut[3] = cutMode ? cull.rangeFirst(1u) : 0u;   // the ranges' stride (JahCullCut_cs)
        for (int i = 0; i < 4; ++i) p.hzbRect[i] = hzb ? req.hzbRect[i] : 0u;
        std::memcpy(p.viewProjNowRow, req.viewProjNow, sizeof(p.viewProjNowRow));
        for (int i = 0; i < 4; ++i) p.viewRect[i] = req.pixelCentreCull ? req.viewRect[i] : 0u;
        p.occl[0] = occlusion ? std::max(req.clusterFootprint, 1u) : 0u;
        p.occl[1] = occlusion && req.pixelCentreCull ? 1u : 0u;
        p.occl[2] = prior ? prior->rejectedBudget() : cull.rejectedBudget();
        p.occl[3] = appendRejected ? 1u : 0u;
        for (int i = 0; i < 3; ++i) p.axis[i] = req.axis[i];
        p.axis[3] = req.outputScale;
        cull.params()->upload(&p, 0, 1u);
        // [20..22] and [26..28] are dispatch triples (the late cut's, the drawn reduce's): x counted, y z preset 1.
        const uint32_t reset[GpuCull::kCountElements] = { 0u, 0u, 1u, 1u, 0u, 0u, 1u, 1u, 0u, 1u,
                                                          1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u,
                                                          0u, 1u, 1u, 0u, 0u, 0u, 0u, 1u, 1u, 0u,
                                                          0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
        cull.count()->upload(reset, 0, GpuCull::kCountElements);

        // ---- job 1: test ---------------------------------------------------
        // THE PYRAMID IS A PERMUTATION (`cull_hzb`), and it has to be: a compute
        // job that declares a texture unit with nothing in it segfaults inside
        // Ogre's own DescriptorSetTexture2::checkValidity when it dispatches
        // (measured 2026-09-22), and binding a dummy to satisfy the check would
        // put a texture in the root layout that the shader never reads. Both
        // permutations keep FIXED-SIZE bindings, which is what the microcode
        // cache needs (fork 5bfe24cd9 (was 0063) skips a shader that reflects array bindings).
        test->setProperty("cull_hzb", hzb ? 1 : 0);
        test->setNumTexUnits(hzb ? 1u : 0u);
        // THE DISOCCLUSION PASS's permutation: one more buffer, the first list's words.
        test->setProperty("cull_retest", prior ? 1 : 0);
        // THE HZB PROBE (ATOM-6 stage 3): the probe's frame records what the depth test read, at the next free unit.
        const bool hzbProbing = hzb && hzbProbe;
        test->setProperty("cull_probe", hzbProbing ? 1 : 0);
        // The table strides (the walk's and the draw writer's index), from their one home.
        GpuScene::setTableStrideProperties(test);
        GpuScene::setTableStrideProperties(draws);
        test->setNumUavUnits((prior ? 8u : 7u) + (hzbProbing ? 1u : 0u));
        if (hzb) {
            Ogre::DescriptorSetTexture2::TextureSlot ts =
                Ogre::DescriptorSetTexture2::TextureSlot::makeEmpty();
            ts.texture = hzb;
            test->setTexture(0u, ts);
        }
        test->_setUavBuffer(0u, cullSlot(cull.params(), Ogre::ResourceAccess::Read));
        test->_setUavBuffer(1u, cullSlot(mGpuScene.instanceBuffer(), Ogre::ResourceAccess::Read));
        test->_setUavBuffer(2u, cullSlot(mGpuScene.meshBuffer(), Ogre::ResourceAccess::Read));
        test->_setUavBuffer(3u, cullSlot(mGpuScene.levelBuffer(), Ogre::ResourceAccess::Read));
        test->_setUavBuffer(4u, cullSlot(cull.visible(), Ogre::ResourceAccess::Write));
        test->_setUavBuffer(5u, cullSlot(cull.levels(), Ogre::ResourceAccess::Write));
        test->_setUavBuffer(6u, cullSlot(cull.held(), Ogre::ResourceAccess::ReadWrite));
        if (prior) test->_setUavBuffer(7u, cullSlot(prior->visible(), Ogre::ResourceAccess::Read));
        if (hzbProbing)
            test->_setUavBuffer(prior ? 8u : 7u, cullSlot(hzbProbe, Ogre::ResourceAccess::Write));
        // THE GROUP COUNT IS DATA, NEVER A PERMUTATION (BUGS-7; GpuCull::groups): an indirect dispatch
        // of the count uploaded here, so one built test and one built compact serve every scene size.
        const uint32_t groups =
            std::max((instances + GpuCull::kThreadsPerGroup - 1u) / GpuCull::kThreadsPerGroup, 1u);
        {
            const uint32_t words[3] = { groups, 1u, 1u };
            cull.groups()->upload(words, 0, 3u);
        }
        test->setIndirectDispatchBuffer(cull.groups(), 0);

        // ---- job 2: compact ------------------------------------------------
        compact->_setUavBuffer(0u, cullSlot(cull.params(), Ogre::ResourceAccess::Read));
        compact->_setUavBuffer(1u, cullSlot(cull.visible(), Ogre::ResourceAccess::Read));
        compact->_setUavBuffer(2u, cullSlot(cull.survivors(), Ogre::ResourceAccess::Write));
        compact->_setUavBuffer(3u, cullSlot(cull.count(), Ogre::ResourceAccess::ReadWrite));
        compact->setIndirectDispatchBuffer(cull.groups(), 0);

        // ---- job 3: the draw commands, sized by the GPU --------------------
        draws->_setUavBuffer(0u, cullSlot(mGpuScene.instanceBuffer(), Ogre::ResourceAccess::Read));
        draws->_setUavBuffer(1u, cullSlot(mGpuScene.levelBuffer(), Ogre::ResourceAccess::Read));
        draws->_setUavBuffer(2u, cullSlot(cull.survivors(), Ogre::ResourceAccess::Read));
        draws->_setUavBuffer(3u, cullSlot(cull.levels(), Ogre::ResourceAccess::Read));
        draws->_setUavBuffer(4u, cullSlot(cull.draws(), Ogre::ResourceAccess::Write));
        // ReadWrite: the job adds up the triangles its commands draw (count[4], the
        // id pass's share of the frame's stats — OgreAtomIdPass.cpp's stats ring).
        draws->_setUavBuffer(5u, cullSlot(cull.count(), Ogre::ResourceAccess::ReadWrite));
        draws->setIndirectDispatchBuffer(cull.count(), GpuCull::kIndirectOffsetBytes);

        // ---- the cut (mode 3): job 3' per survivor, job 4' per drawn cluster ----
        if (cutMode) {
            cutJob->_setUavBuffer(0u, cullSlot(cull.params(), Ogre::ResourceAccess::Read));
            cutJob->_setUavBuffer(1u, cullSlot(mGpuScene.instanceBuffer(), Ogre::ResourceAccess::Read));
            cutJob->_setUavBuffer(2u, cullSlot(mGpuScene.meshBuffer(), Ogre::ResourceAccess::Read));
            cutJob->_setUavBuffer(3u, cullSlot(mGpuScene.clusterBuffer(), Ogre::ResourceAccess::Read));
            cutJob->_setUavBuffer(4u, cullSlot(mGpuScene.groupBuffer(), Ogre::ResourceAccess::Read));
            cutJob->_setUavBuffer(5u, cullSlot(cull.survivors(), Ogre::ResourceAccess::Read));
            cutJob->_setUavBuffer(6u, cullSlot(cull.count(), Ogre::ResourceAccess::ReadWrite));
            cutJob->_setUavBuffer(7u, cullSlot(cull.draws(), Ogre::ResourceAccess::Write));
            cutJob->_setUavBuffer(8u, cullSlot(cull.cutRecords(), Ogre::ResourceAccess::Write));
            cutJob->_setUavBuffer(9u, cullSlot(cull.cutSlotBase(), Ogre::ResourceAccess::Write));
            // THE RECEIVER TEST (stage 4b): a sun map's caster cut with its receiver grid - a permutation, two
            // buffers more (a job never declares a slot it does not fill).
            const bool recv = receivers && receivers->params && receivers->grid;
            // THE CUT PROBE (ATOM-2 stage 1): a view's list in the probe's frame - a permutation, one buffer more at
            // the slot the receivers' first would hold (a caster cut never carries the probe).
            const bool probing = probe && !recv;
            cutJob->setProperty("cut_receivers", recv ? 1 : 0);
            cutJob->setProperty("cut_probe", probing ? 1 : 0);
            // THE PYRAMID (ATOM-8 stage 1): a texture permutation, the test job's pattern (an empty texture unit
            // segfaults Ogre's validity check); THE REJECTED LIST at the next free unit (after the probe's).
            const bool cutHzb = occlusion && hzb;
            cutJob->setProperty("cull_hzb", cutHzb ? 1 : 0);
            cutJob->setNumTexUnits(cutHzb ? 1u : 0u);
            cutJob->setProperty("cut_rejected", appendRejected ? 1 : 0);
            // THE CLUSTERS' OWN BOXES (ATOM-8 stage 2): the depth test's bound, at the next free unit after those.
            // ...never beside the receivers (their units are U10 / U11; a caster cut asks no occlusion).
            const bool boxes = occlusion && !recv && mGpuScene.clusterBoxBuffer();
            assert(!(occlusion && recv) && "a cut with the receiver test never runs the cluster occlusion");
            cutJob->setProperty("cut_boxes", boxes ? 1 : 0);
            const uint8_t boxUnit = uint8_t((probing ? 11u : 10u) + (appendRejected ? 1u : 0u));
            cutJob->setNumUavUnits(recv ? 12u : boxUnit + (boxes ? 1u : 0u));
            if (boxes) cutJob->_setUavBuffer(boxUnit, cullSlot(mGpuScene.clusterBoxBuffer(), Ogre::ResourceAccess::Read));
            if (cutHzb) {
                Ogre::DescriptorSetTexture2::TextureSlot ts = Ogre::DescriptorSetTexture2::TextureSlot::makeEmpty();
                ts.texture = hzb;
                cutJob->setTexture(0u, ts);
            }
            if (appendRejected)
                cutJob->_setUavBuffer(probing ? 11u : 10u, cullSlot(cull.rejected(), Ogre::ResourceAccess::Write));
            if (recv) {
                cutJob->_setUavBuffer(10u, cullSlot(receivers->params, Ogre::ResourceAccess::Read));
                cutJob->_setUavBuffer(11u, cullSlot(receivers->grid, Ogre::ResourceAccess::Read));
            }
            if (probing) cutJob->_setUavBuffer(10u, cullSlot(probe, Ogre::ResourceAccess::ReadWrite));
            cutJob->setIndirectDispatchBuffer(cull.count(), GpuCull::kCutIndirectOffsetBytes);
            emitJob->_setUavBuffer(0u, cullSlot(cull.params(), Ogre::ResourceAccess::Read));
            emitJob->_setUavBuffer(1u, cullSlot(cull.cutRecords(), Ogre::ResourceAccess::Read));
            emitJob->_setUavBuffer(2u, cullSlot(mGpuScene.instanceBuffer(), Ogre::ResourceAccess::Read));
            emitJob->_setUavBuffer(3u, cullSlot(mGpuScene.meshBuffer(), Ogre::ResourceAccess::Read));
            emitJob->_setUavBuffer(4u, cullSlot(mGpuScene.clusterBuffer(), Ogre::ResourceAccess::Read));
            emitJob->_setUavBuffer(5u, cullSlot(mGpuScene.geomBuffer(), Ogre::ResourceAccess::Read));
            emitJob->_setUavBuffer(6u, cullSlot(cull.cutStream(), Ogre::ResourceAccess::Write));
            emitJob->_setUavBuffer(7u, cullSlot(cull.cutTriWords(), Ogre::ResourceAccess::Write));
            emitJob->_setUavBuffer(8u, cullSlot(cull.count(), Ogre::ResourceAccess::Read));
            emitJob->setIndirectDispatchBuffer(cull.count(), GpuCull::kEmitIndirectOffsetBytes);
            if (lateClusters) {
                lateJob->_setUavBuffer(0u, cullSlot(cull.params(), Ogre::ResourceAccess::Read));
                lateJob->_setUavBuffer(1u, cullSlot(mGpuScene.instanceBuffer(), Ogre::ResourceAccess::Read));
                lateJob->_setUavBuffer(2u, cullSlot(mGpuScene.clusterBuffer(), Ogre::ResourceAccess::Read));
                lateJob->_setUavBuffer(3u, cullSlot(prior->count(), Ogre::ResourceAccess::Read));
                lateJob->_setUavBuffer(4u, cullSlot(prior->rejected(), Ogre::ResourceAccess::Read));
                lateJob->_setUavBuffer(5u, cullSlot(cull.count(), Ogre::ResourceAccess::ReadWrite));
                lateJob->_setUavBuffer(6u, cullSlot(cull.cutRecords(), Ogre::ResourceAccess::Write));
                lateJob->_setUavBuffer(7u, cullSlot(cull.clusterDraws(), Ogre::ResourceAccess::Write));
                lateJob->_setUavBuffer(8u, cullSlot(cull.clusterIds(), Ogre::ResourceAccess::Write));
                lateJob->_setUavBuffer(9u, cullSlot(mGpuScene.clusterBoxBuffer(), Ogre::ResourceAccess::Read));
                Ogre::DescriptorSetTexture2::TextureSlot ts = Ogre::DescriptorSetTexture2::TextureSlot::makeEmpty();
                ts.texture = hzb;
                lateJob->setTexture(0u, ts);
                lateJob->setIndirectDispatchBuffer(prior->count(), GpuCull::kLateCutIndirectOffsetBytes);
            }
        }
        if (requestMs)
            *requestMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tRequest)
                             .count();

        dispatchWithBarriers(rs, hc, test, row[0]);
        dispatchWithBarriers(rs, hc, compact, row[1]);
        if (req.mode == 2u) dispatchWithBarriers(rs, hc, draws, row[2]);
        if (cutMode) {
            dispatchWithBarriers(rs, hc, cutJob, row[3]);
            if (lateClusters) dispatchWithBarriers(rs, hc, lateJob, nullptr);   // before the emit: its records too
            dispatchWithBarriers(rs, hc, emitJob, row[4]);
        }
        // The descriptor sets the dispatches bound were built at dispatch time;
        // the jobs' CPU-side bindings go now (a later grow must not find them).
        unbindCullJobs(test, compact, draws);
        unbindCutJobs(cutJob, emitJob, lateJob);
        cull.noteRecorded(rs->getVaoManager()->getFrameCount());
        return true;
    }
    catch (Ogre::Exception &e) {
        err = e.getFullDescription();
        unbindCullJobs(test, compact, draws);
        unbindCutJobs(cutJob, emitJob, lateJob);
        return false;
    }
}

bool OgreScene::runGpuCull(const GpuCullRequest &req, Ogre::TextureGpu *hzb, bool readBack,
                           GpuCullResult &out) {
    out = GpuCullResult();
    ensureGpuTables();
    Ogre::RenderSystem *rs = mRoot ? mRoot->getRenderSystem() : nullptr;
    Ogre::HlmsCompute *hc =
        mRoot && mRoot->getHlmsManager() ? mRoot->getHlmsManager()->getComputeHlms() : nullptr;
    if (!rs || !hc || !mGpuScene.live()) return false;
    out.supported = rs->supportsIndirectDispatch();
    if (!out.supported) return false;
    const uint32_t instances = mGpuScene.slotCount();
    out.instances = instances;

    std::string err;
    if (!recordGpuCull(mGpuCull, req, hzb, err, &out.requestMs)) {
        mError = err;
        out.supported = false;
        return false;
    }

    JAH_TRY {
        // ---- what the GPU decided ------------------------------------------
        std::vector<unsigned> counter;
        readUints(mGpuCull.count(), 0u, GpuCull::kCountElements, counter);
        out.survivors = counter.size() > 0 ? counter[0] : 0u;
        out.indirectGroups = counter.size() > 1 ? counter[1] : 0u;
        out.occluded = counter.size() > 16 ? counter[16] : 0u;
        if (out.survivors > instances) out.survivors = instances;

        if (req.mode >= 1u || readBack)
            readUints(mGpuCull.levels(), 0u, instances, out.levels);
        if (readBack && out.survivors)
            readUints(mGpuCull.survivors(), 0u, out.survivors, out.survivorSlots);
        if (req.mode >= 3u) {
            out.draws = out.survivors;
            out.cutClusters = std::min(counter[8], mGpuCull.cutRecordBudget());
            out.cutIndices = counter[11];
            out.cutTriangles = counter[4];
            out.cutOverflow = counter[12];
            out.cutMissing = counter[13];
            out.cutOverflowIndices = counter[11];
            out.cutEvaluated = counter[14];
            out.cutIndexBudget = mGpuCull.cutIndexBudget();
            // THE FIRST RANGE ONLY: a kGpuTwoSided survivor's command lives in the two-sided
            // range (GpuCull::rangeFirst, count[17..19]) and reads here as indexCount 0.
            if (readBack && out.survivors)
                readUints(mGpuCull.draws(), 0u, out.survivors * GpuCull::kDrawWords, out.drawCommands);
            if (readBack && out.cutClusters) {
                std::vector<unsigned> rec;
                readUints(mGpuCull.cutRecords(), 0u, out.cutClusters * 4u, rec);
                out.cutDrawn.reserve(size_t(out.cutClusters) * 3u);
                for (unsigned r = 0; r < out.cutClusters; ++r) {
                    const unsigned slot = rec[r * 4u], global = rec[r * 4u + 1u];
                    if (slot >= mGpuScene.slotCapacity()) continue;   // a skipped (overflow) record
                    uint32_t meshIndex = 0u;
                    std::memcpy(&meshIndex, &mGpuScene.entry(slot).boundsMin[3], sizeof(uint32_t));
                    const unsigned base = meshIndex < mGpuScene.meshEntryCount()
                                              ? mGpuScene.meshEntry(meshIndex).dag[0] : 0u;
                    out.cutDrawn.push_back(slot);
                    out.cutDrawn.push_back(global - base);
                    out.cutDrawn.push_back(rec[r * 4u + 3u]);
                }
            }
        }
        if (req.mode == 2u) {
            out.draws = out.survivors;
            if (readBack && out.survivors)
                readUints(mGpuCull.draws(), 0u, out.survivors * GpuCull::kDrawWords,
                          out.drawCommands);
            // THE SUBMESH FINDING, counted rather than glossed: the level table
            // holds submesh 0's ranges only, so a survivor whose mesh has more
            // needs commands this table cannot describe.
            std::vector<unsigned> slots = out.survivorSlots;
            if (slots.empty() && out.survivors)
                readUints(mGpuCull.survivors(), 0u, out.survivors, slots);
            for (unsigned slot : slots) {
                if (slot >= mGpuScene.slotCapacity()) continue;
                uint32_t meshIndex = 0u;
                std::memcpy(&meshIndex, &mGpuScene.entry(slot).boundsMin[3], sizeof(uint32_t));
                const Ogre::MeshPtr &mesh = meshIndex == GpuScene::kNoMesh
                                                ? Ogre::MeshPtr()
                                                : mGpuScene.meshAt(meshIndex);
                if (mesh && mesh->getNumSubMeshes() > 1u) ++out.multiSubmeshSurvivors;
            }
        }
        return true;
    }
    catch (Ogre::Exception &e) {
        mError = e.getFullDescription();
        return false;
    }
}

}  // namespace detail
}  // namespace engine
}  // namespace jahshaka

// THE ESTIMATOR CENSUS (scripts/census.py; the lead repo's SPECS/PHOTON_REBUILD_SPEC.md E1): the staged shaders this file runs, marked here because their own bytes are staged (a comment there would move the warm-up's key).
// JAH_NOT_ESTIMATE( not an estimator of light: culling and the level choice: geometry ) covers Hlms/Jahshaka/JahClusterCut.glsl, Hlms/Jahshaka/JahCullCompact_cs.glsl, Hlms/Jahshaka/JahCullCutLate_cs.glsl
// JAH_NOT_ESTIMATE( not an estimator of light: culling and the level choice: geometry ) covers Hlms/Jahshaka/JahCullCut_cs.glsl, Hlms/Jahshaka/JahCullDraws_cs.glsl, Hlms/Jahshaka/JahCullEmit_cs.glsl
// JAH_NOT_ESTIMATE( not an estimator of light: culling and the level choice: geometry ) covers Hlms/Jahshaka/JahCullTest_cs.glsl, Hlms/Jahshaka/JahHzbBuild_cs.glsl, Hlms/Jahshaka/JahHzbTest.glsl
// JAH_NOT_ESTIMATE( not an estimator of light: culling and the level choice: geometry ) covers Hlms/Jahshaka/JahLevelRule_piece_cs.any, Hlms/Jahshaka/JahReceiverGrid_cs.glsl
