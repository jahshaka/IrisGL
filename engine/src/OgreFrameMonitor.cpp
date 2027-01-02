// THE RENDER-LOOP MONITOR, engine half (SPECS/RENDER_LOOP_MONITOR_SPEC.md).
//
// WHAT THIS IS, in the owner's words (2026-09-12): "the purpose of the monitor
// is to collect as much data as possible for you to be able to review the core
// engine and how it's running, to look for issues and problems." It is a DATA
// COLLECTOR, and the emphasis is on *collector*:
//
//  * IT JUDGES NOTHING. No budgets, no thresholds, no "wasted" verdicts. Work a
//    cache redid with no recorded input change is recorded as work whose reason
//    is `WorkReason::None`; whether that is a defect is the lead's reading of a
//    capture, not a computation in here (owner decision D5).
//  * IT DRAWS NOTHING. There is no on-screen display (owner, 2026-09-12: "we
//    don't need an on-screen display, it will interfere with monitoring"), so
//    the monitor cannot contaminate what it measures with passes of its own.
//  * IT REMEMBERS NOTHING UNTIL ASKED. Capture is FORWARD ONLY: nothing is
//    recorded before the host turns it on, and at Off there is no ring, no
//    listener, no clock read and no GPU query pool — four facts
//    `monitorStatus()` reports so a suite asserts them instead of trusting them.
//
// WHAT IT REPLACES: `chain::PassProfiler` (`--profile` / `app.profiling`), which
// kept ONE start time for passes that nest — every scene pass that owns a shadow
// node executes that node's passes between its own pre/post callbacks, so the
// numbers it printed were the last child's, not the pass's — and which logged
// every C++-built shadow pass as "(unnamed pass)" because those definitions
// carry no profiling id. Deleted with this file's arrival (CRUD law, D4).
//
// THREADING (ENGINE-UPGRADE-U3 stage 1): everything here is the RENDER side's, but two hand-overs: the host's stages
// arrive through the render loop's hand-over slot (RenderThread::noteHostStage — never written into the current
// record from the host's thread), and finished records leave through the ring, the one locked structure.
#include "EnginePrivate.h"
#include "jahshaka/engine/Planar.h"
#include "OwnTimeLaw.h"
#include "photon/voxel/PhotonPassBinding.h"
#include "photon/PhotonDispatch.h"
#include "OgreVulkanRenderSystem.h"
#include "OgreVulkanDevice.h"
#include "OgreVulkanQueue.h"

#include <algorithm>
#include <cstring>

#include <Compositor/OgreCompositorManager2.h>
#include <Compositor/OgreCompositorNode.h>
#include <Compositor/OgreCompositorNodeDef.h>
#include <Compositor/OgreCompositorShadowNode.h>
#include <Compositor/OgreCompositorWorkspace.h>
#include <Compositor/OgreCompositorWorkspaceDef.h>
#include <Compositor/Pass/OgreCompositorPass.h>
#include <Compositor/Pass/OgreCompositorPassDef.h>
#include <Compositor/Pass/PassScene/OgreCompositorPassSceneDef.h>
#include <OgreCamera.h>
#include <OgreGpuProgram.h>
#include <OgreLight.h>
#include <OgreRenderSystem.h>
#include <OgreRoot.h>
#include <OgreSceneManager.h>
#include <OgreTextureGpuManager.h>
#include "jahshaka/engine/Config.h"
#include "jahshaka/engine/Photon.h"
#include "jahshaka/engine/Monitor.h"
#include "jahshaka/engine/Snapshot.h"
#include "jahshaka/engine/Stats.h"

namespace jahshaka { namespace engine { namespace detail { namespace monitor {

FrameMonitor *gMonitor = nullptr;

namespace {
/// The capture's zero. Set when the monitor is switched on, so every `startMs`
/// in a bundle is capture-relative and two bundles are comparable.
std::chrono::steady_clock::time_point gEpoch = std::chrono::steady_clock::now();

/// PASS TYPE NAMES. Ogre declares `CompositorPassTypeEnumNames` but does not
/// export it from OgreMain (no _OgreExport on the extern), so it is not
/// linkable from here — recorded as a pin finding. This table is the same
/// order as the enum and is asserted against its size below.
const char *kPassTypeNames[] = { "invalid",   "scene",  "quad",      "clear",
                                 "stencil",   "resolve","depth_copy","uav",
                                 "mipmap",    "ibl_specular", "shadows",
                                 "target_barrier", "warm_up", "compute", "custom" };
static_assert(sizeof(kPassTypeNames) / sizeof(kPassTypeNames[0]) == Ogre::PASS_CUSTOM + 1u,
              "Ogre's CompositorPassType grew: extend kPassTypeNames to match");
const char *passTypeName(Ogre::CompositorPassType t) {
    const unsigned i = unsigned(t);
    return i < sizeof(kPassTypeNames) / sizeof(kPassTypeNames[0]) ? kPassTypeNames[i] : "?";
}

/// The two shadow nodes, as IdStrings — hashed once, compared per pass.
const Ogre::IdString &shadowNodeId(ShadowNodeKind k) {
    static const Ogre::IdString ids[kShadowNodeKinds] = {
        Ogre::IdString(OgreView::kShadowNodeName),
        Ogre::IdString(OgreView::kProbeShadowNodeName)
    };
    return ids[unsigned(k)];
}

/// RenderingMetrics is reset once per frame by the render system; the monitor
/// only ever READS it, so nothing here changes what any other reader sees.
/// (Recording is on for a capture — monitor start arms it, and the render-stats subscription keeps it on while
/// the monitor lives (syncMetricsRecording) — so this adds no cost of its own.)
void readMetrics(Ogre::RenderSystem *rs, unsigned &draws, unsigned &batches,
                 unsigned long long &tris, unsigned &instances) {
    draws = batches = instances = 0u;
    tris = 0ull;
    if (!rs) return;
    const Ogre::RenderingMetrics &m = rs->getMetrics();
    draws     = unsigned(m.mDrawCount);
    batches   = unsigned(m.mBatchCount);
    tris      = (unsigned long long)m.mFaceCount;
    instances = unsigned(m.mInstanceCount);
}
}   // namespace

double nowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - gEpoch)
        .count();
}
void resetEpoch() { gEpoch = std::chrono::steady_clock::now(); }

// ---------------------------------------------------------------------------
// FrameMonitor
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// HandBack — the monitor's popped queue (FRAME-MONITOR-DOOR-1; EnginePrivate.h)
// ---------------------------------------------------------------------------

bool HandBack::pushRecord(MonitorRecord &&r) {
    std::lock_guard<std::mutex> l(mLock);
    // THE TEES FIRST (a copy each; the host's queue takes the record itself), each bounded like the host's.
    for (Tee &t : mTees) {
        if (t.records.size() >= size_t(kRingCapacity)) t.records.pop_front();
        t.records.push_back(r);
    }
    // FULL: the OLDEST goes (the ring's policy — a host that stops popping keeps the most recent window), counted.
    const bool dropped = mRecords.size() >= size_t(kRingCapacity);
    if (dropped) mRecords.pop_front();
    mRecords.push_back(std::move(r));
    return dropped;
}

unsigned HandBack::openTee() {
    std::lock_guard<std::mutex> l(mLock);
    Tee t;
    t.id = mNextTee++;
    if (!mNextTee) mNextTee = 1u;   // 0 is never an id
    mTees.push_back(std::move(t));
    return mTees.back().id;
}

unsigned HandBack::popTee(unsigned id, std::vector<MonitorRecord> &out) {
    std::deque<MonitorRecord> taken;
    {
        std::lock_guard<std::mutex> l(mLock);
        for (Tee &t : mTees)
            if (t.id == id) { taken.swap(t.records); break; }
    }
    for (MonitorRecord &r : taken) out.push_back(std::move(r));
    return unsigned(taken.size());
}

void HandBack::closeTee(unsigned id) {
    std::deque<MonitorRecord> gone;   // freed outside the lock
    std::lock_guard<std::mutex> l(mLock);
    for (size_t i = 0; i < mTees.size(); ++i)
        if (mTees[i].id == id) {
            gone.swap(mTees[i].records);
            mTees.erase(mTees.begin() + std::ptrdiff_t(i));
            break;
        }
}

bool HandBack::pushEvent(MonitorEvent &&e) {
    std::lock_guard<std::mutex> l(mLock);
    if (mEvents.size() >= size_t(kEventCapacity)) return false;   // full: the NEW one is dropped, counted by the caller
    mEvents.push_back(std::move(e));
    return true;
}

// THE HOST'S POP: the queue swapped out under the lock (a pointer swap, never a copy of a record), moved into `out`
// outside it — the render side's push never waits behind the host's appends.
unsigned HandBack::popRecords(std::vector<MonitorRecord> &out) {
    std::deque<MonitorRecord> taken;
    {
        std::lock_guard<std::mutex> l(mLock);
        taken.swap(mRecords);
    }
    for (MonitorRecord &r : taken) out.push_back(std::move(r));
    return unsigned(taken.size());
}

unsigned HandBack::popEvents(std::vector<MonitorEvent> &out) {
    std::deque<MonitorEvent> taken;
    {
        std::lock_guard<std::mutex> l(mLock);
        taken.swap(mEvents);
    }
    for (MonitorEvent &e : taken) out.push_back(std::move(e));
    return unsigned(taken.size());
}

void HandBack::clear() {
    std::deque<MonitorRecord> records;
    std::deque<MonitorEvent> events;
    std::lock_guard<std::mutex> l(mLock);
    records.swap(mRecords);
    events.swap(mEvents);
}

FrameMonitor::FrameMonitor(HandBack &out) : mOut(out) {
    mPassStack.reserve(16u);
}

void FrameMonitor::beginFrame(unsigned long long frame, FrameCause cause, bool onscreen) {
    const auto t0 = std::chrono::steady_clock::now();
    mCurrent = MonitorRecord();
    mCurrent.frame = frame;
    mLastFrameNumber = frame;
    mCurrent.cause = cause;
    mCurrent.onscreen = onscreen;
    mCurrent.startMs = nowMs();
    mFrameStart = t0;
    mInFrame = true;
    mStageChild = nullptr;
    mPassStack.clear();
    mWorkspaceDepths.clear();
    mPassSampleIds.clear();
    mCacheSampleIds.clear();
    mPassTop.clear();
    mCacheTop.clear();
    // Host stages pushed before the frame opened (the driver's tick wraps the
    // engine's frame, so `tick` and the mirror's sub-stages are known first)
    // lead the stage list.
    mCurrent.stages.swap(mPendingHostStages);
    mPendingHostStages.clear();
    adoptPendingCacheWork();
    // ...and the passes a workspace executed between frames (a one-shot sky bake, F2).
    for (size_t i = 0; i < mPendingPasses.size(); ++i) {
        mCurrent.passes.push_back(std::move(mPendingPasses[i]));
        if (mGpu) {
            mPassSampleIds.push_back(i < mPendingPassSampleIds.size() ? mPendingPassSampleIds[i] : 0u);
            mPassTop.push_back(i < mPendingPassTop.size() ? mPendingPassTop[i] : char(0));
        }
    }
    mPendingPasses.clear();
    mPendingPassSampleIds.clear();
    mPendingPassTop.clear();
    mOverheadMs += std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - t0).count();
}

void FrameMonitor::endFrame(unsigned scenesUpdated) {
    if (!mInFrame) return;
    const auto t = std::chrono::steady_clock::now();
    mCurrent.totalMs = float(std::chrono::duration<double, std::milli>(t - mFrameStart).count());
    mCurrent.scenesUpdated = scenesUpdated;
    mCurrent.shaderCompileErrors = Ogre::GpuProgram::getJahCompileErrors();
    // The counters the pass records imply, summed here so nothing downstream
    // has to re-derive them and `frames.jsonl` reads on its own.
    for (const FramePass &p : mCurrent.passes) {
        mCurrent.draws     += p.draws;
        mCurrent.batches   += p.batches;
        mCurrent.instances += p.instances;
        mCurrent.triangles += p.triangles;
        switch (p.bucket) {
        case PassBucket::ShadowView:    ++mCurrent.shadowPasses; break;
        case PassBucket::ShadowProbe:   ++mCurrent.shadowPassesProbe; break;
        default: break;
        }
        if (p.orphaned) ++mCurrent.orphanedPasses;
    }
    mOverheadMs += std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - t).count();
    mCurrent.overheadMs = float(mOverheadMs);
    mLastOverheadMs = float(mOverheadMs);
    mOverheadMs = 0.0;
    // THE HOLDING QUEUE (P1c). A GPU sample comes back when the GPU has
    // finished the frame, so the record waits here until every sample it asked
    // for has answered (MONITOR-RETIRE-1); without GPU sampling the queue is
    // one deep and the record is published immediately.
    PendingFrame pf;
    pf.rec = std::move(mCurrent);
    pf.passSampleIds.swap(mPassSampleIds);
    pf.cacheSampleIds.swap(mCacheSampleIds);
    pf.passTop.swap(mPassTop);
    pf.cacheTop.swap(mCacheTop);
    // THE FRAME'S PAIR is this record's, and it is STILL OPEN: it closes at the
    // frame's close (after the VR eye copy), with the gaps it holds.
    pf.frameSampleId = mFrameSampleOpen ? mFrameSampleId : 0u;
    if (pf.frameSampleId) { mFrameOwner = pf.rec.frame; mFrameOwned = true; }
    if (mGpu) {
        const unsigned slot = unsigned(mPending.size());
        for (unsigned i = 0; i < pf.passSampleIds.size(); ++i)
            if (pf.passSampleIds[i]) {
                mGpuSampleIndex[pf.passSampleIds[i]] = { slot, i, SampleKind::Pass };
                ++pf.outstanding;
            }
        for (unsigned i = 0; i < pf.cacheSampleIds.size(); ++i)
            if (pf.cacheSampleIds[i]) {
                mGpuSampleIndex[pf.cacheSampleIds[i]] = { slot, i, SampleKind::Cache };
                ++pf.outstanding;
            }
        if (pf.frameSampleId) {
            mGpuSampleIndex[pf.frameSampleId] = { slot, 0u, SampleKind::Frame };
            ++pf.outstanding;
        }
    }
    mPending.push_back(std::move(pf));
    retirePending(false);
    mCurrent = MonitorRecord();
    mInFrame = false;
    ++mFramesRecorded;
}

void FrameMonitor::noteGpuBubble(unsigned sampleId, float ms) {
    if (!mRowParent.count(sampleId)) return;   // not a row (the frame's pair, a gap) or already forgotten
    const auto lead = mRowLead.find(sampleId);
    if (lead != mRowLead.end() && lead->second.left) { --lead->second.left; lead->second.ms += double(std::max(ms, 0.0f)); }
    double &b = mRowBubble[sampleId];
    if (ms < 0.0f || b < 0.0) b = -1.0;        // one unmeasured flush leaves the row's bubble unknowable
    else b += double(ms);
}

void FrameMonitor::forgetRow(unsigned id) {
    mRowParent.erase(id);
    mRowSubmitted.erase(id);
    mRowStaging.erase(id);
    mRowChildSubmitted.erase(id);
    mRowAggregate.erase(id);
    mRowBubble.erase(id);
    mRowLead.erase(id);
}

void FrameMonitor::noteGpuSample(unsigned sampleId, float ms, double beginMs) {
    auto it = mGpuSampleIndex.find(sampleId);
    auto key = mSampleKeys.find(sampleId);
    if (it == mGpuSampleIndex.end()) {           // its frame already aged out
        if (key != mSampleKeys.end()) mSampleKeys.erase(key);
        return;
    }
    const GpuSampleSlot where = it->second;
    if (where.frame < mPending.size()) {
        PendingFrame &pf = mPending[where.frame];
        if (pf.outstanding) --pf.outstanding;
        MonitorRecord &rec = pf.rec;
        // A NEGATIVE time is the fork's "this sample will never have one" (no
        // query room, a wrapped counter, a lost pool): it answers the sample
        // and leaves the row unmeasured.
        if (ms < 0.0f) {
            if (where.kind == SampleKind::Gap) pf.gapLost = true;
        } else if (where.kind == SampleKind::Gap) {
            const auto sp = mGapSpanned.find(sampleId);
            const bool spanned = sp != mGapSpanned.end() && sp->second;
            float &acc = spanned ? rec.gpuIdleMs : rec.unattributedGpuMs;
            if (acc < 0.0f) acc = 0.0f;
            acc += ms;
            if (!spanned && ms > rec.widestGapMs) {
                rec.widestGapMs = ms;
                const auto w = mGapWhere.find(sampleId);
                rec.widestGap = w != mGapWhere.end() ? w->second : std::string("?");
            }
        } else if (where.kind == SampleKind::Frame) {
            rec.frameGpuMs = ms;
        } else if (where.kind == SampleKind::Cache) {
            if (where.row < rec.cacheWork.size()) rec.cacheWork[where.row].gpuMs = ms;
            pf.sampleBegin[sampleId] = beginMs;
            // THE STATUS READOUT'S VALUE (lastGpuMs): one frame's rows of a key
            // summed, a later frame's replacing them.
            if (key != mSampleKeys.end()) {
                LastGpu &l = mLastGpu[key->second];
                if (l.frame == rec.frame && l.ms >= 0.0f) l.ms += ms;
                else { l.frame = rec.frame; l.ms = ms; }
            }
        } else if (where.row < rec.passes.size()) {
            rec.passes[where.row].gpuMs = ms;
            pf.sampleBegin[sampleId] = beginMs;
        }
    }
    if (key != mSampleKeys.end()) mSampleKeys.erase(key);
    mGapSpanned.erase(sampleId);
    mGpuSampleIndex.erase(it);
}

unsigned long long FrameMonitor::stagingSubmits(Ogre::RenderSystem *rs) {
    if (!mStagingAsked && rs) {
        mStagingAsked = true;
        try { rs->getCustomAttribute("JahStagingCounters", &mStaging); } catch (...) { mStaging = nullptr; }
        if (mStaging) for (int i = 0; i < 6; ++i) mStagingLast[i] = mStaging[i];
        try { rs->getCustomAttribute("JahQueueCounters", &mQueue); } catch (...) { mQueue = nullptr; }
        if (mQueue) for (int i = 0; i < 4; ++i) mQueueLast[i] = mQueue[i];
    }
    return mStaging ? (unsigned long long)(mStaging[0] + mStaging[3]) : 0ull;   // fence flushes + waits that submitted
}

void FrameMonitor::noteStaging(Ogre::RenderSystem *rs) {
    (void)stagingSubmits(rs);
    Ogre::uint64 q[4] = {};
    if (mQueue)
        for (int i = 0; i < 4; ++i) { q[i] = mQueue[i] - mQueueLast[i]; mQueueLast[i] = mQueue[i]; }
    if (!mPending.empty() && mQueue) {
        MonitorRecord &r = mPending.back().rec;
        r.queueFlushes += unsigned(q[0]);
        r.queueFencedFlushes += unsigned(q[1]);
        r.queueSelfDrains += unsigned(q[2]);
        r.queueSelfDrainMs += float(double(q[3]) * 1e-6);
    }
    if (!mStaging) return;
    Ogre::uint64 d[6];
    for (int i = 0; i < 6; ++i) { d[i] = mStaging[i] - mStagingLast[i]; mStagingLast[i] = mStaging[i]; }
    if (mPending.empty()) return;   // (no frame waiting: GPU sampling off - the counts are not the record's)
    MonitorRecord &r = mPending.back().rec;
    r.stagingFlushes += unsigned(d[0]);
    r.stagingWraps += unsigned(d[1]);
    r.stagingWaits += unsigned(d[2]);
    r.stagingWaitSubmits += unsigned(d[3]);
    r.stagingWaitMs += float(double(d[4]) * 1e-6);
    r.stagingBytes += (unsigned long long)d[5];
}

void FrameMonitor::noteGpuMarksDropped(unsigned n) {
    if (!n) return;
    mGpuMarksDropped += n;
    // The frame that issued them is the newest one waiting for its samples; a
    // frame already published (no GPU sampling, or aged out) keeps the total only.
    if (!mPending.empty()) mPending.back().rec.gpuMarksDropped += n;
}

void FrameMonitor::retirePending(bool all) {
    // IN ORDER: the oldest frame leaves first, once every sample it asked for
    // has answered — the GPU finishes frames in submission order, so a newer
    // frame never waits long behind an older one. A frame held past
    // kMaxHeldFrames is published unsampled and counted.
    while (!mPending.empty()) {
        const bool answered = mPending.front().outstanding == 0u;
        const bool aged = mPending.size() > size_t(kMaxHeldFrames);
        if (!(all || !mGpu || answered || aged)) break;
        if (!answered && !all && mGpu) ++mGpuFramesAgedOut;
        PendingFrame pf = std::move(mPending.front());
        mPending.pop_front();
        // The frame's GPU total over its passes, from whatever came back: the
        // TOP-LEVEL passes only (a pass's pair is inclusive — the scene pass's
        // encloses its shadow node's). NEGATIVE stays negative: a pass with no
        // sample is "not measured", never zero.
        const auto top = [](const std::vector<char> &v, size_t i) { return i < v.size() && v[i]; };
        for (size_t i = 0; i < pf.rec.cacheWork.size(); ++i) pf.rec.cacheWork[i].topLevel = top(pf.cacheTop, i);
        double topBubble = 0.0;   // the top-level rows' measured bubbles (urgent #64: the frame's idle inside rows)
        bool topBubbleLost = false;
        // EACH ROW'S OWN TIME (PHOTON-7's naming step): its GPU time less its direct children's, and whether its own
        // stretches crossed a submission (a bubble, not unnamed work)
        {
            std::unordered_map<unsigned, double> childBubble;
            std::unordered_map<unsigned, std::vector<OwnTimeSpan>> childSpans;   // a parent's timed children
            const auto spanOf = [&](unsigned id, float ms) {
                const auto b = pf.sampleBegin.find(id);
                const double begin = b != pf.sampleBegin.end() ? b->second : 0.0;
                return OwnTimeSpan{ begin, double(ms) };
            };
            const auto bubbleOf = [&](unsigned id) {
                const auto b = mRowBubble.find(id);
                return b != mRowBubble.end() ? b->second : 0.0;
            };
            const auto addChild = [&](unsigned id, float ms) {
                if (!id) return;
                const auto p = mRowParent.find(id);
                if (p == mRowParent.end() || !p->second) return;
                // THE BUBBLE OF EVERY CHILD (the fork credited the parent with it too); an UNTIMED child (its sample
                // lost: the fork never credits a sample with no query) leaves the parent's own bubble unknowable
                const double b = ms < 0.0f ? -1.0 : bubbleOf(id);
                double &cb = childBubble[p->second];
                cb = (b < 0.0 || cb < 0.0) ? -1.0 : cb + b;
                if (ms >= 0.0f) childSpans[p->second].push_back(spanOf(id, ms));
            };
            for (size_t i = 0; i < pf.rec.passes.size() && i < pf.passSampleIds.size(); ++i)
                addChild(pf.passSampleIds[i], pf.rec.passes[i].gpuMs);
            for (size_t i = 0; i < pf.rec.cacheWork.size() && i < pf.cacheSampleIds.size(); ++i)
                addChild(pf.cacheSampleIds[i], pf.rec.cacheWork[i].gpuMs);
            const auto own = [&](unsigned id, float ms, float &self, bool &measured, bool &submitted, bool &staging) {
                if (id) {
                    const auto sg = mRowStaging.find(id);
                    staging = sg != mRowStaging.end() && sg->second;
                }
                if (!id) return;
                if (ms >= 0.0f) {
                    // The row's span less the UNION of its children's intervals (OwnTimeLaw.h: TOP_OF_PIPE siblings
                    // overlap, so their sum may pass the span); a child outside the row beyond the rounding
                    // (kSelfEpsilonMs) - a misparented or double-counted sample - is NEGATIVE: REPORTED as it stands.
                    // An AGGREGATE's stretch before its first child is the earlier work's drain (OwnTimeLaw.h).
                    const auto c = childSpans.find(id);
                    const auto ag = mRowAggregate.find(id);
                    self = float(ownTimeMs(spanOf(id, ms), c != childSpans.end() ? c->second : std::vector<OwnTimeSpan>{},
                                           double(FramePass::kSelfEpsilonMs), ag != mRowAggregate.end() && ag->second));
                    measured = true;
                }
                const auto s = mRowSubmitted.find(id);
                submitted = s != mRowSubmitted.end() && s->second;
            };
            // ITS MEASURED BUBBLE (urgent #64): the whole row's, and its own stretches' = the whole less its direct
            // children's (exact: the same float credits summed in double) - unknowable (-1) if any part is
            const auto bubble = [&](unsigned id, bool submitted, float &whole, float &selfB, bool &inside) {
                if (!id) return;
                const double w = bubbleOf(id);
                const auto c = childBubble.find(id);
                const double cb = c != childBubble.end() ? c->second : 0.0;
                whole = float(w);
                const auto ag = mRowAggregate.find(id);
                const auto ld = mRowLead.find(id);
                const double lead = ag != mRowAggregate.end() && ag->second && ld != mRowLead.end() ? ld->second.ms : 0.0;
                selfB = (w < 0.0 || cb < 0.0) ? -1.0f : float(w - cb - lead);
                const auto cs = mRowChildSubmitted.find(id);
                inside = submitted || (cs != mRowChildSubmitted.end() && cs->second);
            };
            for (size_t i = 0; i < pf.rec.passes.size() && i < pf.passSampleIds.size(); ++i) {
                FramePass &p = pf.rec.passes[i];
                own(pf.passSampleIds[i], p.gpuMs, p.selfGpuMs, p.selfMeasured, p.selfSubmitted, p.selfStaging);
                bubble(pf.passSampleIds[i], p.selfSubmitted, p.bubbleGpuMs, p.selfBubbleGpuMs, p.insideSubmitted);
            }
            for (size_t i = 0; i < pf.rec.cacheWork.size() && i < pf.cacheSampleIds.size(); ++i) {
                CacheWork &w = pf.rec.cacheWork[i];
                own(pf.cacheSampleIds[i], w.gpuMs, w.selfGpuMs, w.selfMeasured, w.selfSubmitted, w.selfStaging);
                bubble(pf.cacheSampleIds[i], w.selfSubmitted, w.bubbleGpuMs, w.selfBubbleGpuMs, w.insideSubmitted);
            }
            const auto addTop = [&](float whole) {
                if (whole < 0.0f) topBubbleLost = true;
                else topBubble += double(whole);
            };
            for (size_t i = 0; i < pf.rec.passes.size() && i < pf.passSampleIds.size(); ++i)
                if (top(pf.passTop, i) && pf.passSampleIds[i]) addTop(pf.rec.passes[i].bubbleGpuMs);
            for (size_t i = 0; i < pf.rec.cacheWork.size() && i < pf.cacheSampleIds.size(); ++i)
                if (pf.rec.cacheWork[i].topLevel && pf.cacheSampleIds[i]) addTop(pf.rec.cacheWork[i].bubbleGpuMs);
            for (unsigned id : pf.passSampleIds) forgetRow(id);
            for (unsigned id : pf.cacheSampleIds) forgetRow(id);
        }
        for (size_t i = 0; i < pf.rec.passes.size(); ++i) {
            const FramePass &p = pf.rec.passes[i];
            if (p.gpuMs >= 0.0f && top(pf.passTop, i)) {
                if (pf.rec.gpuMs < 0.0f) pf.rec.gpuMs = 0.0f;
                pf.rec.gpuMs += p.gpuMs;
            }
        }
        // COVERAGE (F5), from the GAPS (TEST-1 fix round): what no row covers, split
        // into the GPU waiting for a submission (idle) and GPU work no row names.
        // A gap whose sample was lost leaves both unknowable (-1); a frame whose
        // rows left no gap reads 0.
        // ...and THE BUBBLES INSIDE THE TOP-LEVEL ROWS, measured (urgent #64), are idle beside the spanned gaps: the
        // busy span (frameGpuMs - gpuIdleMs) holds no wait for the CPU. One unmeasured bubble leaves the idle unknowable.
        if (pf.rec.frameGpuMs >= 0.0f) {
            if (pf.gapLost) {
                pf.rec.gpuIdleMs = pf.rec.unattributedGpuMs = -1.0f;
            } else {
                if (pf.rec.gpuIdleMs < 0.0f) pf.rec.gpuIdleMs = 0.0f;
                if (pf.rec.unattributedGpuMs < 0.0f) pf.rec.unattributedGpuMs = 0.0f;
            }
            if (topBubbleLost) {
                pf.rec.gpuIdleMs = -1.0f;
            } else {
                pf.rec.rowBubbleGpuMs = float(topBubble);
                if (pf.rec.gpuIdleMs >= 0.0f) pf.rec.gpuIdleMs += float(topBubble);
            }
        } else {
            pf.rec.gpuIdleMs = pf.rec.unattributedGpuMs = -1.0f;
        }
        for (unsigned id : pf.passSampleIds) mGpuSampleIndex.erase(id);
        for (unsigned id : pf.cacheSampleIds) { mGpuSampleIndex.erase(id); mSampleKeys.erase(id); }
        if (pf.frameSampleId) mGpuSampleIndex.erase(pf.frameSampleId);
        for (unsigned id : pf.gapIds) { mGpuSampleIndex.erase(id); mGapSpanned.erase(id); mGapWhere.erase(id); }
        push(std::move(pf.rec));
        // Every surviving frame moved down one slot.
        for (auto &kv : mGpuSampleIndex)
            if (kv.second.frame > 0u) --kv.second.frame;
    }
}

// A RETIRED RECORD GOES TO THE HAND-BACK (FRAME-MONITOR-DOOR-1): the host pops it there. The holding queue is the
// frame's (it waits on GPU samples the render system answers inside frames) — its retire runs at the frame's close
// (OgreEngine::closeRenderFrame) and at the stop's flush, never at the host's pop.
void FrameMonitor::push(MonitorRecord &&r) {
    if (mOut.pushRecord(std::move(r))) ++mFramesDropped;
}

void FrameMonitor::closeOrphanPass() {
    if (mPassStack.empty()) return;
    PassFrame f = std::move(mPassStack.back());
    mPassStack.pop_back();
    // The pass never reported a `passPosExecute`, so its numbers are unknown —
    // recorded as such (negative CPU time, no draw counts) rather than invented,
    // and its GPU sample is closed so the render system's own stack stays
    // balanced. Seeing one of these in a capture IS the finding.
    if (mGpu && f.gpuSampleId && mOrphanRs) endRowSample(mOrphanRs, f.rec.pass);
    f.rec.cpuMs = -1.0f;
    f.rec.orphaned = true;
    pass(std::move(f.rec), f.gpuSampleId, f.gpuTop);
}

/// Banks a stage that arrived between frames. Past kPendingStageCoalesce the
/// list stops growing and folds by NAME (see the constant): lossless in total
/// time, bounded in size, and never silent.
void FrameMonitor::bankPending(const std::string &name, float ms) {
    if (mPendingHostStages.size() >= kPendingStageCoalesce) {
        for (FrameStage &s : mPendingHostStages)
            if (s.name == name) { s.ms += ms; return; }
    }
    mPendingHostStages.push_back({ name, ms });
}
void FrameMonitor::stage(const char *name, double ms) {
    if (mInFrame) mCurrent.stages.push_back({ name, float(ms) });
    else          bankPending(name, float(ms));
}
void FrameMonitor::hostStage(const std::string &name, float ms) {
    if (mInFrame) mCurrent.stages.push_back({ name, ms });
    else          bankPending(name, ms);
}
void FrameMonitor::cacheWork(const CacheWork &w, unsigned gpuSampleId, bool top) {
    if (mInFrame) {
        mCurrent.cacheWork.push_back(w);
        // INDEX-PARALLEL, always — including the rows that carry no sample, or
        // a late result would be filed against the wrong row.
        if (mGpu) { mCacheSampleIds.push_back(gpuSampleId); mCacheTop.push_back(char(top)); }
    } else {
        // BETWEEN FRAMES the row is adopted by the next frame — and so is its
        // sample id: the timestamp pair was written into the command buffer
        // that frame's passes will also write into, so the result comes back
        // on the same two-frame schedule as theirs.
        mPendingCacheWork.push_back(w);
        if (mGpu) { mPendingCacheSampleIds.push_back(gpuSampleId); mPendingCacheTop.push_back(char(top)); }
    }
}
void FrameMonitor::pass(FramePass &&p, unsigned gpuSampleId, bool top) {
    p.topLevel = top;
    if (!mInFrame) {
        // BETWEEN FRAMES (a one-shot sky bake, an IBL convolution — F2): the row
        // is the next frame's, like a between-frames cache row, and so is its
        // sample. Bounded: past it the row is dropped (its sample answers nobody).
        if (mPendingPasses.size() >= 4096u) return;
        mPendingPasses.push_back(std::move(p));
        if (mGpu) { mPendingPassSampleIds.push_back(gpuSampleId); mPendingPassTop.push_back(char(top)); }
        return;
    }
    mCurrent.passes.push_back(std::move(p));
    if (mGpu) { mPassSampleIds.push_back(gpuSampleId); mPassTop.push_back(char(top)); }
}

// ---- the one GPU-timing facility (lane TEST-1) ------------------------------
unsigned FrameMonitor::beginRowSample(Ogre::RenderSystem *rs, const std::string &name, bool &top) {
    top = false;
    if (!mGpu || !rs) return 0u;
    const unsigned id = nextGpuSampleId();
    if (!id) return 0u;
    if (mOpenRowSamples == 0u) closeGap(name);   // the stretch with no row ends here
    unsigned hash = id;
    try { rs->beginGPUSampleProfile(name, &hash); } catch (...) { if (mOpenRowSamples == 0u) openGap(); return 0u; }
    top = mFrameSampleOpen && mOpenRowSamples == 0u;
    ++mOpenRowSamples;
    // THE NESTING (PHOTON-7's naming step): the parent's own stretch ends here - a submission inside it marks it
    // (and the upload staging's, by its counters: the cause)
    const std::uintptr_t tag = queueSubmissionTag(rs);
    const unsigned long long st = stagingSubmits(rs);
    if (!mRowStack.empty() && tag != mRowStack.back().tag) mRowStack.back().submitted = true;
    if (!mRowStack.empty() && st != mRowStack.back().stagingAt) mRowStack.back().staging = true;
    mRowParent[id] = mRowStack.empty() ? 0u : mRowStack.back().id;
    const unsigned long long flushes = mQueue ? (unsigned long long)mQueue[0] : 0ull;   // (JahQueueFlushes)
    if (!mRowStack.empty() && !mRowStack.back().parent) {
        mRowStack.back().parent = true;
        if (flushes > mRowStack.back().flushesAt) mRowLead[mRowStack.back().id].left = unsigned(flushes - mRowStack.back().flushesAt);
    }
    OpenRow open;
    open.flushesAt = flushes;
    open.id = id;
    open.tag = tag;
    open.stagingAt = st;
    mRowStack.push_back(open);
    return id;
}
void FrameMonitor::endRowSample(Ogre::RenderSystem *rs, const std::string &name) {
    if (!rs) return;
    try { rs->endGPUSampleProfile(name); } catch (...) {}
    if (mOpenRowSamples) --mOpenRowSamples;
    if (mOpenRowSamples == 0u) mLastRowName = name;
    if (!mRowStack.empty()) {
        OpenRow r = mRowStack.back();
        mRowStack.pop_back();
        const std::uintptr_t tag = queueSubmissionTag(rs);
        const unsigned long long st = stagingSubmits(rs);
        if (tag != r.tag) r.submitted = true;
        if (st != r.stagingAt) r.staging = true;
        mRowSubmitted[r.id] = r.submitted;
        mRowStaging[r.id] = r.staging;
        mRowChildSubmitted[r.id] = r.childSubmitted;
        mRowAggregate[r.id] = r.aggregate;
        if (!mRowStack.empty()) {
            mRowStack.back().tag = tag;   // the parent's own stretch resumes
            mRowStack.back().stagingAt = st;
            if (r.submitted || r.childSubmitted) mRowStack.back().childSubmitted = true;
        }
    }
    if (mOpenRowSamples == 0u) openGap();   // ...and the next one begins
}

/// Ogre's CURRENT command buffer, as a tag: it changes exactly when the queue
/// submits (commitAndNextCommandBuffer begins a new one), which is what tells a
/// gap that crossed a submission from one that did not. 0 = cannot tell.
std::uintptr_t queueSubmissionTag(Ogre::RenderSystem *rs) {
    auto *vk = dynamic_cast<Ogre::VulkanRenderSystem *>(rs);
    if (!vk || !vk->getVulkanDevice()) return 0u;
    try {
        // The RECORDING queue's buffer (ENGINE-UPGRADE-ASYNC-3): the one the frame's commands go to.
        return reinterpret_cast<std::uintptr_t>(vk->getVulkanDevice()->_jahRecordQueue().getCurrentCmdBuffer());
    } catch (...) {
        return 0u;
    }
}

void FrameMonitor::openGap() {
    if (!mGpu || !mFrameSampleOpen || mGapOpen || mOpenRowSamples != 0u || !mFrameRs) return;
    const unsigned id = nextGpuSampleId();
    if (!id) return;
    unsigned hash = id;
    try { mFrameRs->beginGPUSampleProfile("gap", &hash); } catch (...) { return; }
    mGapOpen = true;
    mGapId = id;
    mGapCmd = queueSubmissionTag(mFrameRs);
}
void FrameMonitor::closeGap() { closeGap("frame"); }
void FrameMonitor::closeGap(const std::string &next) {
    if (!mGapOpen) return;
    mGapOpen = false;
    try { mFrameRs->endGPUSampleProfile("gap"); } catch (...) { return; }
    const std::uintptr_t now = queueSubmissionTag(mFrameRs);
    mGapSpanned[mGapId] = now != mGapCmd || now == 0u;
    mGapWhere[mGapId] = mLastRowName + "|" + next;
    mFrameGaps.push_back(mGapId);
}
void FrameMonitor::openFrameSample(Ogre::RenderSystem *rs) {
    if (!mGpu || !rs || mFrameSampleOpen) return;
    // The fork cleared its sample stack at the turnover; ours must agree.
    mOpenRowSamples = 0u;
    mRowStack.clear();
    const unsigned id = nextGpuSampleId();
    if (!id) return;
    unsigned hash = id;
    try { rs->beginGPUSampleProfile("frame", &hash); } catch (...) { return; }
    mFrameSampleId = id;
    mFrameSampleOpen = true;
    mFrameRs = rs;
    mFrameOwned = false;
    mFrameGaps.clear();
    mGapOpen = false;
    mLastRowName = "frame";
    openGap();
}
void FrameMonitor::closeFrameSample() {
    if (!mFrameSampleOpen) return;
    closeGap();
    mFrameSampleOpen = false;
    // The record this pair belongs to (endFrame named it), still waiting for its
    // samples: the pair's own id is registered there already; its gaps join now.
    PendingFrame *owner = nullptr;
    unsigned slot = 0u;
    if (mFrameOwned)
        for (unsigned i = 0; i < mPending.size(); ++i)
            if (mPending[i].rec.frame == mFrameOwner && mPending[i].frameSampleId == mFrameSampleId) {
                owner = &mPending[i];
                slot = i;
                break;
            }
    bool ended = false;
    if (mOpenRowSamples == 0u && mFrameRs) {
        try { mFrameRs->endGPUSampleProfile("frame"); ended = true; } catch (...) {}
    }
    if (!ended) {
        // Closing now would end an open ROW's sample (the fork pops the innermost):
        // the pair is abandoned, and the record stops waiting for it.
        if (owner && mGpuSampleIndex.erase(mFrameSampleId) && owner->outstanding) --owner->outstanding;
        if (owner) owner->frameSampleId = 0u;
    }
    if (owner) {
        for (unsigned g : mFrameGaps) {
            mGpuSampleIndex[g] = { slot, unsigned(owner->gapIds.size()), SampleKind::Gap };
            owner->gapIds.push_back(g);
            ++owner->outstanding;
        }
    } else {
        for (unsigned g : mFrameGaps) { mGapSpanned.erase(g); mGapWhere.erase(g); }
    }
    mFrameGaps.clear();
    mFrameSampleId = 0u;
    mFrameOwned = false;
}
void FrameMonitor::event(MonitorEvent &&e) {
    // BETWEEN FRAMES the frame being built is a default record whose number is
    // 0, and every mark a script dropped outside a frame said "frame 0" — which
    // made a capture's marks useless for windowing (ENGINE-5 item 2). The last
    // frame that RAN is the honest answer there.
    if (e.frame == 0) e.frame = mInFrame ? mCurrent.frame : mLastFrameNumber;
    if (e.startMs == 0.0) e.startMs = nowMs();
    if (!mOut.pushEvent(std::move(e))) ++mEventsDropped;
}
void FrameMonitor::adoptPendingCacheWork() {
    for (size_t i = 0; i < mPendingCacheWork.size(); ++i) {
        mCurrent.cacheWork.push_back(std::move(mPendingCacheWork[i]));
        // Index-parallel, always: a row banked before GPU sampling started
        // carries 0 and simply reports no GPU time.
        if (mGpu) {
            mCacheSampleIds.push_back(i < mPendingCacheSampleIds.size()
                                          ? mPendingCacheSampleIds[i] : 0u);
            mCacheTop.push_back(i < mPendingCacheTop.size() ? mPendingCacheTop[i] : char(0));
        }
    }
    mPendingCacheWork.clear();
    mPendingCacheSampleIds.clear();
    mPendingCacheTop.clear();
}

bool FrameSplitListener::frameRenderingQueued(const Ogre::FrameEvent &) {
    mMark = std::chrono::steady_clock::now();
    mMarked = true;
    // (The frame's own GPU pair does NOT close here: it closes at the frame's close,
    // after the VR eye copy and anything else the close records — the fix round.)
    return true;      // never veto a frame; the monitor changes nothing
}

// ---------------------------------------------------------------------------
// Stage
// ---------------------------------------------------------------------------

Stage::Stage(const char *name) {
    if (!gMonitor) return;
    mName = name;
    mStart = std::chrono::steady_clock::now();
    mParentChild = gMonitor->mStageChild;
    gMonitor->mStageChild = &mChild;
}

Stage::~Stage() {
    if (!mName || !gMonitor) return;
    const double total = std::chrono::duration<double, std::milli>(
                             std::chrono::steady_clock::now() - mStart).count();
    gMonitor->mStageChild = mParentChild;
    if (mParentChild) *mParentChild += total;
    gMonitor->stage(mName, total - mChild);   // EXCLUSIVE of nested stages
}

// ---------------------------------------------------------------------------
// PassListener — per-pass records, exclusive by construction
// ---------------------------------------------------------------------------

// THE STACK IS TRIMMED TO A REMEMBERED DEPTH, NOT CLEARED.
//
// A workspace update can happen INSIDE an open pass — a reflection probe
// captures from `allWorkspacesBeginUpdate`, which is not nested
// inside one of our pass records today. But clearing the whole stack on any
// workspace boundary means the first nested update that IS destroys the outer
// PassFrame: its record is lost, its parent's exclusive time and draw counts
// are wrong, and — worse — its `endGPUSampleProfile` is never called, which
// leaves a sample open on the render system's own stack and mis-attributes
// every GPU time after it (the overflow-sentinel class of bug, from the other
// end). Remembering the depth on the way in and trimming back to it on the way
// out keeps an enclosing pass intact and still guarantees that a workspace
// which threw mid-update cannot leak frames into the next one.
void PassListener::workspacePreUpdate(Ogre::CompositorWorkspace *ws) {
    (void)ws;
    if (!gMonitor) return;
    gMonitor->mWorkspaceDepths.push_back(unsigned(gMonitor->mPassStack.size()));
}

void PassListener::workspacePosUpdate(Ogre::CompositorWorkspace *ws) {
    (void)ws;
    if (!gMonitor) return;
    unsigned depth = 0u;
    if (!gMonitor->mWorkspaceDepths.empty()) {
        depth = gMonitor->mWorkspaceDepths.back();
        gMonitor->mWorkspaceDepths.pop_back();
    }
    // Anything this workspace left open is closed here, in order, so the render
    // system never carries an unbalanced GPU sample into the next workspace.
    while (gMonitor->mPassStack.size() > depth) gMonitor->closeOrphanPass();
}

void PassListener::passPreExecute(Ogre::CompositorPass *pass) {
    if (!gMonitor || !pass) return;
    const auto t0 = std::chrono::steady_clock::now();
    const Ogre::CompositorNode *node = pass->getParentNode();
    Ogre::RenderSystem *rs = node ? node->getRenderSystem() : nullptr;

    gMonitor->mOrphanRs = rs;
    FrameMonitor::PassFrame f;
    f.start = t0;
    readMetrics(rs, f.drawsAt, f.batchesAt, f.trianglesAt, f.instancesAt);

    const Ogre::CompositorPassDef *def = pass->getDefinition();
    const Ogre::CompositorNodeDef *ndef = node ? node->getDefinition() : nullptr;
    f.rec.node = ndef ? ndef->getNameStr() : std::string();
    if (node && node->getWorkspace()) {
        const Ogre::CompositorWorkspaceDef *wdef =
            const_cast<Ogre::CompositorWorkspace *>(node->getWorkspace())->getDefinition();
        if (wdef) f.rec.workspace = wdef->getNameStr();
    }
    bool sceneKind = false;
    if (def) {
        const Ogre::CompositorPassType type = def->getType();
        sceneKind = type == Ogre::PASS_SCENE;
        f.rec.pass = !def->mProfilingId.empty()
                         ? def->mProfilingId
                         : std::string(passTypeName(type));
        if (def->mShadowMapIdx != ~Ogre::uint32(0)) f.rec.shadowMapIdx = def->mShadowMapIdx;
        f.rec.readsGi = PhotonPassBinding::passReadsGi(def);
    }
    // THE BUCKET is read from the parent NODE, not inferred from timings: the
    // two shadow nodes are named constants, so "this is a probe's shadow map
    // pass" is a fact and not a guess.
    f.rec.bucket = PassBucket::Other;
    if (node) {
        const Ogre::IdString id = node->getName();
        if (id == shadowNodeId(ShadowNodeKind::View))         f.rec.bucket = PassBucket::ShadowView;
        else if (id == shadowNodeId(ShadowNodeKind::Probe))   f.rec.bucket = PassBucket::ShadowProbe;
        else f.rec.bucket = sceneKind ? PassBucket::Main : PassBucket::Post;
    }
    if (sceneKind) f.rec.shadowMs = 0.0f;   // a scene pass answers the split; see below
    // THE GPU SAMPLE (P1c). Ogre's own profiler is the only upstream caller of
    // these hooks and it is compiled out here (OGRE_PROFILING = 0), so the
    // monitor calls them itself: one sample per pass, nested exactly like the
    // CPU stack. Costs two vkCmdWriteTimestamp calls; nothing is read back.
    f.gpuSampleId = gMonitor->beginRowSample(rs, f.rec.pass, f.gpuTop);
    gMonitor->mPassStack.push_back(std::move(f));
    gMonitor->addOverhead(std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - t0).count());
}

void PassListener::passSceneAfterShadowMaps(Ogre::CompositorPassScene *pass) {
    // THE SHADOW/SCENE SPLIT INSIDE ONE SCENE PASS. Ogre fires this after the
    // pass's shadow node has updated (and fires it even when there is no shadow
    // node), between passPreExecute and the scene render — so the time from the
    // pass's start to here IS the shadow half, nested pass records included.
    // Zero is the interesting value: a scene pass whose lamps are all cached
    // executes no shadow pass at all.
    (void)pass;
    if (!gMonitor || gMonitor->mPassStack.empty()) return;
    FrameMonitor::PassFrame &f = gMonitor->mPassStack.back();
    f.rec.shadowMs = float(std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - f.start).count());
}

void PassListener::passPosExecute(Ogre::CompositorPass *pass) {
    if (!gMonitor || gMonitor->mPassStack.empty() || !pass) return;
    const auto t1 = std::chrono::steady_clock::now();
    FrameMonitor::PassFrame f = std::move(gMonitor->mPassStack.back());
    gMonitor->mPassStack.pop_back();

    const Ogre::CompositorNode *node = pass->getParentNode();
    Ogre::RenderSystem *rs = node ? node->getRenderSystem() : nullptr;
    if (gMonitor->mGpu && rs && f.gpuSampleId) gMonitor->endRowSample(rs, f.rec.pass);
    unsigned draws = 0, batches = 0, instances = 0;
    unsigned long long tris = 0;
    readMetrics(rs, draws, batches, tris, instances);

    const double totalMs = std::chrono::duration<double, std::milli>(t1 - f.start).count();
    f.rec.cpuMs = float(totalMs - f.childMs);
    // EXCLUSIVE draw counts: the delta across this pass MINUS what its children
    // already reported. Summing a frame's records therefore reproduces the
    // frame's own totals exactly.
    const auto exclusive = [](unsigned long long now, unsigned long long at,
                              unsigned long long child) -> unsigned long long {
        const unsigned long long d = now >= at ? now - at : 0ull;
        return d >= child ? d - child : 0ull;
    };
    f.rec.draws     = unsigned(exclusive(draws, f.drawsAt, f.childDraws));
    f.rec.batches   = unsigned(exclusive(batches, f.batchesAt, f.childBatches));
    f.rec.instances = unsigned(exclusive(instances, f.instancesAt, f.childInstances));
    f.rec.triangles = exclusive(tris, f.trianglesAt, f.childTriangles);

    if (!gMonitor->mPassStack.empty()) {
        FrameMonitor::PassFrame &parent = gMonitor->mPassStack.back();
        parent.childMs        += totalMs;
        parent.childDraws     += f.rec.draws + f.childDraws;
        parent.childBatches   += f.rec.batches + f.childBatches;
        parent.childInstances += f.rec.instances + f.childInstances;
        parent.childTriangles += f.rec.triangles + f.childTriangles;
    }
    gMonitor->pass(std::move(f.rec), f.gpuSampleId, f.gpuTop);
    gMonitor->addOverhead(std::chrono::duration<double, std::milli>(
                              std::chrono::steady_clock::now() - t1).count());
}

// ---------------------------------------------------------------------------
// The instrumentation sites' entry points
// ---------------------------------------------------------------------------

WorkReason reasonOf(GiStaleReason why) {
    switch (why) {
    case GiStaleReason::None:     return WorkReason::None;
    case GiStaleReason::Rebuild:  return WorkReason::Rebuild;
    case GiStaleReason::Refresh:  return WorkReason::Refresh;
    case GiStaleReason::Moved:    return WorkReason::Caster;
    case GiStaleReason::Light:    return WorkReason::Light;
    case GiStaleReason::Material: return WorkReason::Material;
    case GiStaleReason::Sky:      return WorkReason::Sky;
    case GiStaleReason::Ambient:  return WorkReason::Ambient;
    case GiStaleReason::Fog:      return WorkReason::Fog;
    case GiStaleReason::Mobility: return WorkReason::Mobility;
    case GiStaleReason::Camera:   return WorkReason::Camera;
    }
    return WorkReason::None;
}

void noteCacheWork(CacheKind cache, WorkReason reason, unsigned long long id,
                   const char *detail, unsigned units, float ms) {
    if (!gMonitor) return;
    CacheWork w;
    w.cache = cache;
    w.reason = reason;
    w.id = id;
    if (detail) w.detail = detail;
    w.units = units;
    w.ms = ms;
    gMonitor->cacheWork(w);
}

void noteEvent(MonitorEventKind kind, WorkReason reason, const std::string &label,
               const std::string &detail, float ms, unsigned long long value) {
    if (!gMonitor) return;
    MonitorEvent e;
    e.kind = kind;
    e.reason = reason;
    e.label = label;
    e.detail = detail;
    e.ms = ms;
    e.value = value;
    gMonitor->event(std::move(e));
}

CacheScope::CacheScope(CacheKind cache, WorkReason reason, unsigned long long id,
                       const char *detail, Ogre::RenderSystem *rs, const void *owner)
    : mId(id), mCache(cache), mReason(reason) {
    if (!gMonitor) return;
    mArmed = true;
    mDetail = detail;
    mStart = std::chrono::steady_clock::now();
    // THE GPU PAIR (fork 1a81f866a+1bccc3f93 (was 0027)). This is the ONLY way a compute dispatch
    // can report GPU time: every other sample in the monitor rides a compositor
    // pass callback, and a GI voxelisation, a light injection or an irradiance
    // field's integration is not a pass. Work between frames samples too — the
    // pair goes into the command buffer the next frame will keep writing, and
    // the row it belongs to is adopted by that frame.
    mGpuSampleId = gMonitor->beginRowSample(rs, detail ? detail : "cache", mGpuTop);
    if (mGpuSampleId) {
        mRs = rs;
        mTurnover = gMonitor->mTurnovers;
        if (owner && detail) gMonitor->mSampleKeys[mGpuSampleId] = { std::string(detail), owner };
    }
}

CacheScope::~CacheScope() { close(); }

void CacheScope::markAggregate() {
    if (!mArmed || !gMonitor || !mGpuSampleId) return;
    for (auto it = gMonitor->mRowStack.rbegin(); it != gMonitor->mRowStack.rend(); ++it)
        if (it->id == mGpuSampleId) { it->aggregate = true; return; }
}

void markInnermostRowAggregate() {
    if (gMonitor && !gMonitor->mRowStack.empty()) gMonitor->mRowStack.back().aggregate = true;
}

bool CacheScope::submittedInside() const {
    if (!mArmed || !gMonitor || !mGpuSampleId) return false;
    for (auto it = gMonitor->mRowStack.rbegin(); it != gMonitor->mRowStack.rend(); ++it)
        if (it->id == mGpuSampleId)
            return it->submitted || it->childSubmitted || (mRs && queueSubmissionTag(mRs) != it->tag);
    return false;
}

PhaseScope::PhaseScope(const char *detail, Ogre::RenderSystem *rs)
    : mRow(CacheKind::Gi, WorkReason::None, 0ull, detail, rs),
      mDispatchesAt(photonDispatchesInRegion() + photonDispatchesOutsideRegion()) {
    mRow.markAggregate();
}
PhaseScope::~PhaseScope() {
    if (photonDispatchesInRegion() + photonDispatchesOutsideRegion() == mDispatchesAt && !mWorked &&
        !mRow.submittedInside())
        mRow.cancel();
}

bool innermostRowIsAggregate() {
    return gMonitor && !gMonitor->mRowStack.empty() && gMonitor->mRowStack.back().aggregate;
}

void CacheScope::close() {
    if (!mArmed || !gMonitor) return;
    mArmed = false;                       // idempotent: the destructor follows
    if (mRs && mTurnover != gMonitor->mTurnovers) {
        // OPENED BEFORE A TURNOVER: the fork cleared its stack there, so an end
        // now would pop a sample of this frame. Filed untimed.
        gMonitor->mSampleKeys.erase(mGpuSampleId);
        gMonitor->forgetRow(mGpuSampleId);
        mRs = nullptr;
        mGpuSampleId = 0u;
    }
    if (mRs) gMonitor->endRowSample(mRs, mDetail ? mDetail : "cache");
    if (mCancelled) {
        // The sample is written and will be answered; nobody files it.
        if (mGpuSampleId) {
            gMonitor->mSampleKeys.erase(mGpuSampleId);
            gMonitor->forgetRow(mGpuSampleId);
        }
        return;
    }
    CacheWork w;
    w.cache = mCache;
    w.reason = mReason;
    w.id = mId;
    if (mDetail) w.detail = mDetail;
    w.units = mUnits;
    w.ms = float(std::chrono::duration<double, std::milli>(
                     std::chrono::steady_clock::now() - mStart).count());
    gMonitor->cacheWork(w, mGpuSampleId, mGpuTop);
}

float lastGpuMs(const char *detail, const void *owner) {
    if (!gMonitor || !detail) return -1.0f;
    const auto it = gMonitor->mLastGpu.find({ std::string(detail), owner });
    return it == gMonitor->mLastGpu.end() ? -1.0f : it->second.ms;
}

void watchWorkspace(Ogre::CompositorWorkspace *ws) {
    if (gMonitor && ws) ws->addListener(&gMonitor->mListener);
}

void forgetGpuOwner(const void *owner) {
    if (!gMonitor || !owner) return;
    for (auto it = gMonitor->mLastGpu.begin(); it != gMonitor->mLastGpu.end();)
        it = it->first.second == owner ? gMonitor->mLastGpu.erase(it) : std::next(it);
    for (auto it = gMonitor->mSampleKeys.begin(); it != gMonitor->mSampleKeys.end();)
        it = it->second.second == owner ? gMonitor->mSampleKeys.erase(it) : std::next(it);
}

EventScope::EventScope(MonitorEventKind kind, WorkReason reason, const char *label,
                       const char *detail)
    : mKind(kind), mReason(reason) {
    if (!gMonitor) return;
    mLabel = label;
    mDetail = detail;
    mStart = std::chrono::steady_clock::now();
}

EventScope::~EventScope() {
    if (!mLabel || !gMonitor) return;
    noteEvent(mKind, mReason, mLabel, mDetail ? std::string(mDetail) : std::string(),
              float(std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - mStart).count()));
}

void noteTextureWait(float ms) {
    if (gMonitor && gMonitor->inFrame()) gMonitor->current().textureWaitMs += ms;
}
void noteShaderCompiles(unsigned n) {
    if (gMonitor && gMonitor->inFrame()) gMonitor->current().shaderCompiles += n;
}
void noteCascadeRebuild() {
    if (gMonitor && gMonitor->inFrame()) ++gMonitor->current().cascadeRebuilds;
}

}   // namespace monitor

// ---------------------------------------------------------------------------
// OgreEngine — the boundary implementation
// ---------------------------------------------------------------------------

// THE HOST'S RECORD of the level (Engine::frameMonitor, U3 stage 2) follows every exit of the setter.
void OgreEngine::setFrameMonitor(MonitorLevel level) {
    // THE HOST'S CALL IS A MESSAGE (U3 stage 4a, decision 39), applied at the drain; JAH_HOST_CALL counts a direct one.
    if (hostPosts()) mHostMonitorLevel = level;   // the host's record, at the call (the drain confirms it)
    if (postedAsMessage([=](OgreEngine &e) { e.setFrameMonitor(level); return true; })) return;
    JAH_HOST_CALL("Engine::setFrameMonitor");
    struct Record { OgreEngine *e = nullptr; ~Record() { if (!e->mHostRecords) e->mHostMonitorLevel = e->mMonitor ? e->mMonitor->mLevel : MonitorLevel::Off; } } record{ this };
    // LEVEL-SENSITIVE, not merely on/off: `Review` is the only recording level
    // today, but a future one must not be a silent no-op when a capture is
    // already running. Same level = nothing to do; a DIFFERENT level while one
    // is live stops the current capture and starts the new one.
    const MonitorLevel current = mMonitor ? mMonitor->mLevel : MonitorLevel::Off;
    if (level == current) return;
    if (level != MonitorLevel::Off && current != MonitorLevel::Off) {
        setFrameMonitor(MonitorLevel::Off);
        setFrameMonitor(level);
        return;
    }
    if (level == MonitorLevel::Off) {
        // DOWN: detach the listener from EVERY workspace this engine owns — not
        // from `mAttached`.
        //
        // WHY NOT A REMEMBERED LIST (a use-after-free, found in review): it
        // was repopulated each frame from the DRAWN scenes only. Draw scene A
        // on frame N (its private workspaces take `&mListener`),
        // switch the editor to scene B on N+1 (the list is now B's), stop the
        // capture — and A's workspaces still hold a pointer into a FrameMonitor
        // that is about to be destroyed, because it owns `mListener` by VALUE.
        // The next render of A calls into freed memory. (A workspace destroyed
        // between the last sync and this call was the second half of the same
        // bug: the list held a dangling pointer of its own.)
        //
        // Walking every scene and every view instead is free: Ogre's
        // `removeListener` is a find-and-erase, so removing from a workspace
        // that never had it costs one failed search, and what survives is a
        // COUNT (`mAttachedCount`) that is only ever reported.
        JAH_TRY {
            for (auto &v : mViews) {
                v->removeWorkspaceListener(&mMonitor->mListener);
                std::vector<Ogre::CompositorWorkspace *> vws;
                v->monitorWorkspaces(vws);
                for (Ogre::CompositorWorkspace *w : vws) w->removeListener(&mMonitor->mListener);
            }
            if (mVrSession)
                if (Ogre::CompositorWorkspace *w = vrSessionMirrorWorkspace(mVrSession))
                    w->removeListener(&mMonitor->mListener);
            for (auto &s : mScenes) {
                std::vector<Ogre::CompositorWorkspace *> ws;
                s->monitorWorkspaces(ws);
                for (Ogre::CompositorWorkspace *w : ws)
                    w->removeListener(&mMonitor->mListener);
            }
            if (mRoot) mRoot->removeFrameListener(&mMonitor->mSplit);
        } JAH_CATCH(mLastError, );
        mShaderCache.recordCompileNames(false);
        // Everything still in the holding queue is published before the
        // monitor dies, minus the GPU samples that were never going to arrive —
        // into the engine's hand-back, which outlives it, because a host that
        // stops the capture and THEN pops (the natural order, and what Ctrl+F4
        // does) must not lose the tail of what it just recorded.
        mMonitor->retirePending(true);
        if (Ogre::RenderSystem *rs = mRoot ? mRoot->getRenderSystem() : nullptr) {
            if (mMonitor->mGpu) try { rs->deinitGPUProfiling(); } catch (...) {}
            // ...and the metrics go back to what they were (renderStats arms them
            // lazily again if anybody asks).
            if (!mMetricsBeforeCapture) rs->setMetricsRecordingEnabled(false);
        }
        monitor::gMonitor = nullptr;
        mMonitor.reset();
        return;
    }
    // UP: the ring is allocated here and the clock's zero is set here, so every
    // record in a capture is relative to the moment the owner pressed the key.
    // A TAIL NOBODY DRAINED belongs to the PREVIOUS capture; carrying it into
    // the next one would put frames from before the key press into a bundle
    // that is supposed to be forward-only.
    mMonitorOut.clear();
    monitor::resetEpoch();
    mMonitor.reset(new monitor::FrameMonitor(mMonitorOut));
    mMonitor->mLevel = level;
    monitor::gMonitor = mMonitor.get();
    mShaderCache.recordCompileNames(true);
    // THE RUNTIME OFF-SWITCH, closed here and nowhere else: the query pools are
    // created when a capture starts and destroyed when it stops, so a dev build
    // with no capture running owns no pool at all (owner decision D3, lock 2).
    if (Ogre::RenderSystem *rs = mRoot ? mRoot->getRenderSystem() : nullptr) {
        // A CAPTURE ARMS OGRE'S METRICS (F6): a pass's draw and triangle counts
        // read the render system's counters, which are off until something turns
        // them on — before this, a capture with no renderStats() call before it
        // recorded zeros (`metricsRecording` false). Restored when it stops.
        mMetricsBeforeCapture = rs->getMetrics().mIsRecordingMetrics;
        rs->setMetricsRecordingEnabled(true);
        try {
            rs->initGPUProfiling();
            bool available = false;
            rs->getCustomAttribute("JahGpuTimestamps", &available);
            mMonitor->mGpu = available;
        } catch (...) {
            mMonitor->mGpu = false;   // no patch in this build: CPU only, honestly
        }
    }
    if (mRoot) mRoot->addFrameListener(&mMonitor->mSplit);
    monitor::noteEvent(MonitorEventKind::Host, WorkReason::Request, "monitor.start");
}

// ---------------------------------------------------------------------------
// THE ARM REGISTRY (lane TEST-1, the perf audit's A2) — beside the monitor because
// both are the measuring facility: the monitor reads a frame, an arm switches what
// the frame does for a paired measurement.
// ---------------------------------------------------------------------------
namespace {
struct ArmDef {
    ArmId id = ArmId::Count;
    double def = 0.0, lo = 0.0, hi = 0.0;
    const char *what = nullptr;
    /// A TEST DOOR (a fixture's, through Engine::setArm): the scripting verb engine.arm refuses it
    /// (ArmInfo::test; source.test_arms_unreachable)
    bool test = false;
};
// THE TABLE, in ArmId's order: a row names its arm by its enumerator, and EVERY enumerator is asserted below to
// own the row at its index (decision 19.3). Each row names the door it replaced.
constexpr ArmDef kArms[] = {
    { ArmId::ReflectMotion, 1.0, 0.0, 1.0,
      "The screen march's object-motion job and the reflection trace's mover branches "
      "(REFLECT-MOVERS-1). 0 = the camera path alone: the pre-lane picture. gi.reflect_mover's "
      "paired cost arm. Was the JAH_R5_NO_MOTION environment door (two per-frame reads)." },
    { ArmId::RaysOriginCut, 1.0, 0.0, 1.0,
      "THE RAY ORIGIN'S DRAWN TERM, A SCALE (PHOTON-7 stage 6, READ_A findings 2 and W1-W2, READ_B F3-F5): 1 = shipped, "
      "a ray leaving a pixel's drawn surface - the reflection's, the sun contact's, the gather's - starts off it by the "
      "point's float bound plus the drawn surface's bound against level 0 (Mesh.h rayOriginDrawnFootprints: the "
      "tolerance x the LOD bias over the view's band, x the bake's drift ratio, at the point's Euclidean distance). The "
      "origin rows' controls: 0 = the float bound alone, 0.5 = half the term - a drawn surface that lies inside level 0 "
      "by more than that starts its rays inside it, and the rows must read red." },
    { ArmId::RaysOriginPoint, 1.0, 0.0, 1.0,
      "THE DEPTH-REBUILT POINT'S OWN ERROR IN THE RAY ORIGIN (PHOTON-7 stage 6, READ_B F5 finding (b); the lead's "
      "round-7 derivation, jah_ray_origin.glsl jahDepthPointError): 1 = shipped, a ray leaving a point rebuilt from "
      "the depth buffer - the reflection's, the sun contact's, the gather's probes' - is lifted by the depth format's "
      "quantum through the inverse projection and the rasteriser's sub-pixel snap, both along the surface's normal, "
      "besides the float bound. 0 = the float bound alone: with rays.originCut 0 the float-only control on a flat "
      "level-0 floor (rtreflect.contact), which must read red there and green with this on." },
    { ArmId::ReflectSeedOffset, 0.0, 0.0, 65535.0,
      "THE LOBE DRAW'S SEED OFFSET (PHOTON-7 stage 6, the walk's noise/signal split): added to the frame index the "
      "reflection's lobe draw and its resolve's re-derivation take - two walks identical but for it carry independent "
      "ray noise and the same signal (var( rA - rB ) / 2 is the noise). 0 = shipped." },
    { ArmId::ReflectScreenOff, 0.0, 0.0, 1.0,
      "THE SCREEN SILENT (PHOTON-7-9A, the lead's ruling for rtreflect.mirror_blend; a test arm no product frame sets): 1 = "
      "the hybrid's screen half gives no answer - every sample is the ray's, its hits shaded as shipped (the stereo "
      "chain's route on a mono view) - the reference the screen's share is read against at the same pose; 0 = shipped." },
    { ArmId::ReflectShapeMismatch, 0.0, 0.0, 1.0,
      "THE SHAPE REFUSAL's NEGATIVE CONTROL (PHOTON-7-9A, the lead's ruling; a test arm no product frame sets): 1 = every "
      "STEREO view's reflection recording reads its chain as the other stereo shape, so it is refused and counted "
      "(RayQueryStatus::reflectShapeRefusals) and is its frame's error - vr.hit_list_stereo sets it for one eye frame and "
      "reads the count 1, proving the counter counts; 0 = shipped (the shape as built)." },
    { ArmId::ReflectFlatHits, 0.0, 0.0, 1.0,
      "THE HITS FLATTENED (PHOTON-7 stage 6, the lead's attribution arm (H), a measuring arm): 1 = every reflection "
      "ray's hit answered by a constant of its instance (0.2 + 0.6 x the slot's golden-ratio fraction), no cache read, "
      "no footprint or mip, no fog, no record - and the SCREEN gives no answer (its read of the previous picture is a "
      "cache; PHOTON-7-9A, the lead's ruling (A)) - the reflection's ray estimator and denoiser measured alone, the "
      "caches out: the STEREO chain's route (no screen sources in stereo); the desktop hybrid's motion and lag are "
      "rtreflect.walk_world_hybrid's and rtreflect.history_detectors' (the hit caches owned ~half the glossy noise map "
      "and a third of the lag law). 0 = shipped." },
    { ArmId::ReflectWindow, 0.0, 0.0, 64.0,
      "THE MOVING WINDOW (PHOTON-7 stage 6, the lead's window measurement, a measuring arm): the reflection's "
      "MaxFrames N while moving - and with it every reader of N, the hit's footprint and the sky's mip (1 / sqrt N), "
      "the rest's hand-over length (gatherSettleFramesOf N) and the temporal pass' window. 0 = shipped "
      "(kReflectMaxFrames, Lumen's 12)." },
    { ArmId::ReflectPosed, 1.0, 0.0, 1.0,
      "The POSED identification (SKINNED-VELOCITY-1): the trace and the march's velocity take "
      "the posed geometry rows. 0 = the id image alone, the pre-lane motion for a character. "
      "gi.reflect_mover --cost-posed. Was JAH_R7_NO_POSED (two per-frame reads)." },
    { ArmId::ReflectPick, 0.0, 0.0, 16777216.0,
      "THE PICK (PHOTON-7 11-2, the reds' instrument; jahlab pick): 1 + x + 4096 y names a full-resolution pixel - its "
      "trace texel's sample (the direction, the hit, the traced and C2 parts, the NEE, the record) and rest terms (the "
      "count, the stop window, the standard error and its bar) a frame, RayQueryStatus::reflectPick. 0 = off." },
    { ArmId::ColourPick, 0.0, 0.0, 16777216.0,
      "THE COLOUR PICK (BUGS-8; jahlab colourpick): 1 + x + 4096 y names a full-resolution pixel - every colour pass's "
      "fragment there records what built it (the pass-buffer lights, each Forward+ lamp's attenuation, the environment, "
      "the output before and after the fog law) a frame a slot of a 256-frame ring, RayQueryStatus::colourPick. The pass "
      "property jah_colour_pick exists only while it is on. 0 = off." },
    { ArmId::ReflectAlphaTested, 1.0, 0.0, 1.0,
      "Alpha-tested (cut-out) geometry traced as cut-out by the reflection, the gather and the "
      "sun contact (REFLECT-MOVERS-2's alpha table). 0 = every cut-out traced opaque. "
      "gi.rt_alpha_tested's cost arm. Was JAH_R6_NO_ALPHA (a per-frame read)." },
    { ArmId::ReflectMonoEyes, 0.0, 0.0, 1.0,
      "A stereo view's trace reconstructs with the MONO basis (the pre-REFLECT-VR-1 arm, "
      "wrong for one eye by construction): the A/B that proves the per-eye basis. Was "
      "JAH_R5_MONO_EYES (read once per process)." },
    { ArmId::TlasRefit, 0.0, 0.0, 1.0,
      "Refit the top-level structure when the traced SET is unchanged, instead of rebuilding "
      "it (the rebuild is the default: the better tree, 0.21-0.35 ms at 8,001 instances). "
      "far_blas_measure --tlas. Was JAH_RQ_REFIT (read once per process)." },
    { ArmId::ProceedPublishAll, 0.0, 0.0, 1.0,
      "A TEST DOOR (GATHER-HANG-1 stage 2, gi.pane_stack): 1 = every ray query loop of the jobs with the hit params "
      "publishes its trips into the tier's counter [1] (threshold 1, not the law 1024): the counter then reads the "
      "deepest loop's true small count - THE BOUND's negative control (jah_rq_alpha.glsl). 0 = shipped.",
      true },
    { ArmId::StepBound, 0.0, 0.0, 4096.0,
      "A TEST DOOR (GATHER-HANG-1 stage 2, gi.pane_stack): N = the ray query loops of the jobs with the hit params are "
      "CUT at N trips instead of kRayQueryStepBound (4096; never above it): a loop that reaches the bound terminates "
      "its query, the frame ends, and the counter [1] reads N - the bound proved to fire. 0 = shipped.",
      true },
    { ArmId::NanRay, 0.0, 0.0, 1.0,
      "A TEST DOOR (GATHER-HANG-1 stage 2, gi.ray_nan_refused): 1 = invocation 0 of each ray job with the hit params "
      "traces its rays from a NaN origin (by its bits, jah_rq_alpha.glsl): JAH_RQ_INIT must refuse every one (an "
      "empty query, a miss) and count it in the tier's counter [2] - never an unguarded NaN ray. 0 = shipped.",
      true },
    { ArmId::GatherTemporal, 1.0, 0.0, 1.0,
      "The screen-probe gather's pixel history (PHOTON-GATHER-1c). 0 = each frame's estimate alone, "
      "no history read or written (the measurement lever: gi.gather, gi.gather_temporal, "
      "gi.gather_reference, gi.gather_phase2). Was JAHSHAKA_GATHER_NO_TEMPORAL (a per-frame read)." },
    { ArmId::AtomDecode, 1.0, 0.0, 1.0,
      "The screen decode armed in the decode pass. 0 = unarmed: the Atom items are drawn by NOTHING "
      "in that pass (the proof that the view's passes skip their queue; scale's negative control). "
      "Was JAHSHAKA_ATOM_DECODE_OFF (a per-frame read)." },
    { ArmId::AtomClusterOcclusion, 1.0, 0.0, 1.0,
      "THE PER-CLUSTER OCCLUSION'S A/B DOOR (ATOM-8): 1 = the id pass's cut tests every cluster it would draw against "
      "the depth pyramid (the two passes) and culls one whose bound covers no pixel centre; 0 = it tests no cluster "
      "(the objects' own depth test stands) - the picture must be the same bytes either way." },
    { ArmId::AtomHistoryRebuild, 1.0, 0.0, 1.0,
      "THE HISTORY'S REBUILD (ATOM-8, R6): 1 = after the late id pass (and the stock arm's merge) the occlusion's "
      "pyramid is built again from the scene's depth, so the next frame's first cull tests against the late pass's "
      "surfaces too (one frame fewer of draws behind a revealed surface in motion); 0 = the pyramid the late pass "
      "built before its draw stands - the paired arm of the rebuild's cost. Exact either way." },
    { ArmId::AtomClusterFootprint, 8.0, 1.0, 16.0,
      "THE CLUSTER TEST'S FOOTPRINT (ATOM-8; a measured arm, never a band-aid: it exists so the footprint can be "
      "measured, as atom.clusterOcclusion is the exactness door): the pyramid mip where a cluster's rectangle spans at "
      "most N texels a side - 8 shipped (<= 81 reads: Bistro law88's hidden share 13.0 -> 11.8 % against 4, +0.014 ms "
      "of the cut's GPU time), 4 the instance test's (<= 25 reads). The instance test stays at 4." },
    { ArmId::FieldScroll, 1.0, 0.0, 1.0,
      "The irradiance field SCROLLS on a cascade-0 step (keeps the probes that stay inside). 0 = the "
      "same snapped window re-placed WHOLE, the behaviour the scroll replaced (gi.field_scroll walks "
      "one path both ways). Was JAHSHAKA_GI_FIELD_NO_SCROLL (a per-step read)." },
    { ArmId::FieldEnterInline, 0.0, 0.0, 1.0,
      "A MEASUREMENT arm (PHOTON-2 J1): a scroll's entered planes integrated in the follow frame, four samples "
      "deep (H3's rule, 16.7 ms GPU on photon-court's crossing), instead of invalidated and faded in one sample "
      "a pass at the budget. 0 = the shipped fade." },
    { ArmId::GiFreeze, 0.0, 0.0, 2.0,
      "THE GI FROZEN (PHOTON-2 round 2, M1's measuring arm): no GI cache works - no field, cascade, settle, tick or card "
      "work is planned, no card is captured or relit - and the gather and the reflections keep every history they hold "
      "(no new sample enters - their moving histories AND their rest means: a texel or pixel at rest keeps its rest "
      "mean as it is; a glossy reflection keeps the live estimator's own reprojection, the virtual point's or the "
      "surface's, unclamped). A walk under it measures the motion's own resampling; the walk without it minus that is "
      "the GI's flicker under motion (the stillness door's moving window). 2 = THE WORLD HELD (PHOTON-7 stage 6): no GI "
      "cache works and the gather keeps its histories as under 1, but the REFLECTIONS run live - no hit radiance can "
      "change, so a walk under it less the frozen walk is the reflection's own estimator and denoiser alone "
      "(rtreflect.walk_world). 0 = shipped." },
    { ArmId::HitListCap, 0.0, 0.0, 16777216.0,
      "THE OVERFLOW ARM (PHOTON-2 stage 2's tail, a test door): the traces and the hit write-back hold at most this many "
      "hit records a frame, so a fixture FORCES drops whatever the list's own capacity - a dropped record is NO "
      "SAMPLE for its ray (the gather's filter and SH sums leave it out; the reflection's frame has none), never black. "
      "0 = the list's own capacity (shipped)." },
    { ArmId::ReflectRestReference, 0.0, 0.0, 2.0,
      "THE REFLECTION'S REFERENCE AT REST (PHOTON-2 round 2, R1 (f)'s measuring arm): from the first rest frame each "
      "texel's raw samples are averaged in a 32-bit image (an fp16 running mean stalls past a few hundred samples) "
      "for 4,096 rest frames - no texel stops, the view holds after them - and the filter composites that mean "
      "unfiltered (reach 0): the per-texel integral the held picture is compared against; 2 = the same over a disjoint "
      "rest sequence (two references measure the reference's own noise). 0 = shipped (the image is 1 x 1)." },
    { ArmId::GatherDecodeHits, 0.0, 0.0, 1.0,
      "EVERY screen-probe gather hit is a hit RECORD shaded by the visibility-buffer decode, "
      "never read from the cards or the voxels (SPECKLE-FIX-1). The route-agreement instrument: "
      "the decode answers a gather hit with the diffuse response only, exactly what the caches "
      "store, so the two routes on the same hit agree within the caches' own quantisation "
      "(gi.speckle). The hit list grows on a frame that overflowed it (kHitListWidth's law), so it "
      "holds every gather ray within a few frames of the arm going on; a drop before that is no "
      "sample (never black), and any drop left is giStatus rayQuery.hitDropped, which a measurement "
      "that reads it refuses." },
    { ArmId::GatherOctRes, 0.0, 0.0, 8.0,
      "The screen-probe gather's probe map resolution: rays per probe = octRes^2 (GATHER-NOISE-1's "
      "noise lever; GatherTuning::octRes). 0 = the tier's (8: 64 rays). At most 8 - one ray is one "
      "thread of the trace's 8x8 workgroup." },
    { ArmId::GatherStride, 0.0, 0.0, 64.0,
      "The screen-probe gather's probe stride in pixels (GatherTuning::probeStride). 0 = the tier's "
      "(8 at Epic, 16 at High and Medium)." },
    { ArmId::GatherHistory, 0.0, 0.0, 64.0,
      "The gather's pixel history floor in frames: a true mean that long, then an EMA at 1/N "
      "(GatherTuning::historyFrames). 0 = the shipped value; clamped to the history count's range. The new gather's "
      "(photon.module): its mean's cap, kept once the view has converged too, so takes a few caps apart are independent." },
    { ArmId::GatherFilterRadius, 0.0, 0.0, 2.0,
      "The probe-space filter's reach (GatherTuning::filterRadius): 1 = the 3x3 neighbourhood, "
      "2 = plus the ring of eight at two cells (17 taps). 0 = the shipped reach." },
    { ArmId::GatherRestOff, 0.0, 0.0, 1.0,
      "No rest mean (GatherTuning::restOff): a still view keeps running the history's EMA instead of "
      "handing over to the rest mean and holding - the door that measures the history at rest." },
    { ArmId::GatherRestFrames, 0.0, 0.0, 4096.0,
      "The rest mean's length in frames (GatherTuning::restFrames): a still view averages this many "
      "rest frames before it holds. 0 = the settle. With gather.restSeed it builds a CONVERGED "
      "reference (gi.flythrough_noise)." },
    { ArmId::GatherRestSeed, 0.0, 0.0, 255.0,
      "The rest frames' sample-sequence offset (GatherTuning::restSeed): two references of one pose "
      "at two seeds are independent draws. 0 = the shipped sequence. At most 255: the frame index "
      "travels as a float, exact below 2^24." },
    { ArmId::GatherAgeView, 0.0, 0.0, 64.0,
      "THE HISTORY-AGE VIEW (GatherTuning::ageView, an instrument): N > 0 replaces the gather's "
      "answer with magenta where the pixel's reprojected history held fewer than N frames and black "
      "elsewhere (read in the diffuse photon view). 0 = off." },
    { ArmId::GatherFreezeFrame, 0.0, 0.0, 1.0,
      "The gather's sample sequence held at one frame (GatherTuning::freezeFrameIndex): every frame "
      "draws the same rays at the same cell, so two runs of one path differ only by what is NOT the "
      "gather's Monte-Carlo (the caches' state, the rounding) - GATHER-NOISE-1's separation arm." },
    { ArmId::GatherYoungFrames, 0.0, 0.0, 64.0,
      "THE YOUNG HISTORY'S REACH (GatherTuning::youngFrames): a pixel whose history holds fewer "
      "frames than this reads a wider probe neighbourhood, narrowing to the bilinear four as its "
      "history fills. 0 = the shipped value; 1 with gather.youngReach 1 = off." },
    { ArmId::GatherYoungReach, 0.0, 0.0, 64.0,
      "The young pixel's reach in PIXELS at a history of 0 (GatherTuning::youngReach): a tent that "
      "wide, in probe cells of the view's stride, never under the bilinear's one cell (any reach up "
      "to the stride = off). 0 = the shipped 24 px." },
    { ArmId::GatherValidationOff, 0.0, 0.0, 1.0,
      "THE HISTORY'S VALIDATION OFF (GatherTuning::historyValidationOff, a test door): every "
      "reprojected texel on the previous picture is accepted, the distance and normal tests off - "
      "what separates a pixel new to the screen from one the tests rejected (GATHER-NOISE-1)." },
    { ArmId::GatherClassOff, 0.0, 0.0, 1.0,
      "THE SURFACE CLASS OUT OF THE HISTORY TEST (GatherTuning::classOff, a test door; PHOTON-2 K5): every "
      "pixel is held to the 1 % rule and a foliage (cut-out) history may blend a non-foliage one - the gather "
      "without its class, the guard's base arm. The class bit is still written (the door counts by it)." },
    { ArmId::GatherCrossStrata, 0.0, 0.0, 8.0,
      "THE RAYS STRATIFIED ACROSS NEIGHBOURING PROBES (GatherTuning::crossStrata): a ray's jitter in "
      "its octahedral texel is confined to one of N x N sub-cells, any N x N block of probes covering "
      "all of them once (shifted at random per texel and frame). 1 = off; 0 = the shipped N." },
    { ArmId::GiCascadeFault, -1.0, -1.0, 15.0,
      "FAULT INJECTION (a test door, gi.cascades F2): cascade N's rebuild throws after its region "
      "moved and BEFORE its build - the revert path. -1 = none. Was JAH_GI_CASCADE_FAULT (a "
      "per-rebuild read)." },
    { ArmId::GiCascadeFaultPost, -1.0, -1.0, 15.0,
      "FAULT INJECTION (a test door, gi.cascades round-2 F1): cascade N's rebuild throws AFTER its "
      "build - the keep-the-placement path. -1 = none. Was JAH_GI_CASCADE_FAULT_POST (a per-rebuild "
      "read)." },
    { ArmId::GiCascadeFaultCommit, -1.0, -1.0, 15.0,
      "FAULT INJECTION (a test door, gi.scroll_slab case F; ENGINE-UPGRADE-U5 decision 11 a): cascade N's "
      "scroll commit throws after copying the first half of its volumes into the live store - the torn-store "
      "path (the cascade owes a whole rebuild, never a scroll). -1 = none." },
    { ArmId::GiScrollFrames, 0.0, 0.0, 1000.0,
      "THE INCREMENTAL SCROLL'S SPREAD (PHOTON-7 stage 2): the chunk frames a scroll is planned over, read "
      "when it is planned - a fixture's slab spread over many frames (gi.scroll_slab's spread arms). "
      "0 = the tier's count (giCascadeScrollFrames: the cascade's motion slack at 1.4 m/s)." },
    { ArmId::GiVoxelOctants, 1.0, 1.0, 2.0,
      "THE VOXELISER'S WORK PARTITION (ENGINE-UPGRADE-U5 stage 2, measured first): a whole cascade "
      "build divided into N x N x N octants - each octant's dispatches loop only the records the "
      "gather put in it - instead of one. Exact by the order-independent merge. 1 = shipped." },
    { ArmId::GiRebuildCascade, -1.0, -1.0, 7.0,
      "A MEASURING DOOR (ENGINE-UPGRADE-U5 stage 2): while set to N, cascade N owes a whole rebuild "
      "every frame (an edit's, at its own placement) - what a measurement of a whole build's cost "
      "needs on a still scene. -1 = none." },
    { ArmId::GiRegenerateDirectional, -1.0, -1.0, 7.0,
      "A TEST DOOR (PHOTON-7 stage 2's read D1, gi.scroll_slab case D): while set to N, cascade N's directional "
      "volumes - every level - are regenerated whole from its level-0 light as it stands (step 0 and step 1), every "
      "frame, nothing else written: a commit's own levels must already equal them. -1 = none." },
    { ArmId::GiBounceJacobi, 0.0, 0.0, 16.0,
      "A MEASURING DOOR (PHOTON-7 stage 4, gi.bounce_series): the bounces' JACOBI REFERENCE over the innermost N cascades "
      "(set to N; the chain's count or more = every cascade) - on the frame the arm comes on their totals are restarted "
      "from their direct terms (a whole injection), and every frame while it is set EVERY brick of them runs the "
      "feedback's pass (no stop): F frames set = F Jacobi passes from the direct term; the cascades outside them hold "
      "their state. 0 = shipped." },
    { ArmId::GiHitLevelMargin, -1.0, -1.0, 64.0,
      "A MEASURING DOOR (PHOTON-7 stage 10, 10-2e): the hit read's LEVEL MARGIN - a TLAS hit reads cascade L only "
      "within L's guaranteed radius (half - step - cell) less M cells of L from the GI camera - set to M cells; "
      "-1 = the measured default (kGiHitLevelMarginCells)." },
    { ArmId::GiFeedbackCarriedRoute, 0.0, 0.0, 1.0,
      "A TEST DOOR (PHOTON-7 stage 5's read A2 (i), gi.bounce_series (7)): while set, the feedback's selection never "
      "passes a brick whose injection moved it this frame - it is carried - and the stopped bricks accumulate the "
      "selection's carried section alone (the passed bricks' moves unread): a carried brick's injection is then the "
      "only route to its stopped neighbours. 0 = shipped." },
    { ArmId::GiOrbitSteps, 0.0, 0.0, 4096.0,
      "A TEST DOOR (REDS-C2 (5), the cap's guard; LightVctBounceInject_piece_cs.any): while set to N, the bounce's "
      "rounding orbit is N store steps in every brick - the write hold (a) and the no-move (ii) take N in place of "
      "0.5 / (1 - r) - so each hold reaches its cap of under a code at the value's level, which gi.field_oracle_orbit's "
      "law (7) holds. 0 = shipped (r the brick's measured contraction).",
      true },
    { ArmId::ShadowCasterCull, 1.0, 0.0, 1.0,
      "THE CASTER CULL BY THE LIGHT'S OWN DEPTH (ENGINE-UPGRADE-U5 stage 4): 1 = shipped, a sun map's Atom "
      "casters are tested against the previous frame's depth pyramid of that map, the rejected tested again "
      "against this frame's once the map holds the survivors, and only the visible drawn - the map is the "
      "frustum-only map texel for texel. 0 = frustum only (the parity arm: the pyramids are still built)." },
    { ArmId::ShadowLightDepth, 1.0, 0.0, 1.0,
      "THE SUN MAPS' LIGHT-DEPTH PATH (ENGINE-UPGRADE-U5 stages 4 + 4b) as one paired arm: 1 = shipped, each sun map "
      "keeps its depth pyramid, runs the late cut against it and builds its receiver grid. 0 = none of the three is "
      "built or recorded - the caster pass before U5, frustum-only (scale.shadow_cut's paired arm: the casters' own "
      "cost apart from U5's per-map term)." },
    { ArmId::ShadowCasterPbsProbe, 0.0, 0.0, 1.0,
      "A MEASURING DOOR (ENGINE-UPGRADE-U5 stage 4): 1 = every sun map's stock (PBS) casters are tested "
      "against the map's final depth pyramid and counted (world.atomStatus casterPerMap: pbsInstances / "
      "pbsTriangles in the frustum, pbsVisible* the ones not wholly behind the map's depth). Nothing is "
      "drawn differently." },
    { ArmId::GiFieldRays, 0.0, 0.0, 7.0,
      "The irradiance field's rays per depth texel at its next build (1-7; 0 = the shipped count). "
      "gi.field_thin_wall's noise arms. Was JAHSHAKA_GI_FIELD_RAYS (a per-build read)." },
    { ArmId::GiFieldSamples, 0.0, 0.0, 4096.0,
      "The irradiance field's sample target per texel at its next build (0 = the shipped "
      "kIfdTargetSamples). gi.field_thin_wall. Was JAHSHAKA_GI_FIELD_SAMPLES (a per-build read)." },
    { ArmId::GiFieldStatic, 0.0, 0.0, 1.0,
      "The irradiance field's ray set NOT rotated per frame at its next build (the fixed-set arm). "
      "gi.field_thin_wall. Was JAHSHAKA_GI_FIELD_STATIC (a per-build read)." },
    { ArmId::GiFieldStopOff, 0.0, 0.0, 1.0,
      "The irradiance field's per-probe variance stop OFF at its next build: every probe "
      "integrates to the target (the oracle gi.field_variance_stop compares the stop with)." },
    { ArmId::GiFieldMarkRingFull, 0.0, 0.0, 1.0,
      "THE MARK RING'S KEEP PATH (a test door, stage 5's read B3; gi.field_oracle (1)): the field's mark "
      "ring reads FULL on every other frame, so that frame's report is kept for the next ticket - the "
      "marks must still arrive (the old drop lost them)." },
    { ArmId::GiRelightShaderHold, 0.0, 0.0, 1.0,
      "THE RELIGHT CREDIT'S TEST DOOR (stage 5's read B1; gi.relight_credit): while set, every cascade's owed relight "
      "waits as it does while its delta shader builds - a frame that cannot pay, where its floor credit must not "
      "bank. Off, the first paying frame relights at most its credit's cap plus the frame's pool." },
    { ArmId::ShaderForceParamsMisfit, 0.0, 0.0, 1.0,
      "THE MISFIT COUNTER'S NEGATIVE CONTROL (stage 5's read W5; shader.async_after_open): each time the arm comes on, "
      "the next compute dispatch is refused and counted as a parameters misfit (app.asyncShaders().paramsMisfits) - "
      "the fork's door HlmsCompute::_jahForceParamsMisfits; the refused job dispatches the next frame." },
    { ArmId::GiVoxelAreaStrata, 0.0, 0.0, 32.0,
      "The voxels' area light visibility at the next injections: n x n stratified marches over the rectangle, "
      "the ratio of their form-factor weights (0 = the shipped one march to its centre). A measuring arm "
      "(PHOTON-7 stage 5's 5-3 fix: the bounce the centre march leaves)." },
    { ArmId::GiRefuseGeometry, 0.0, 0.0, 1.0,
      "THE REFUSAL HOOK (a test door, gi.voxel_resident case 5): a voxel build runs with NO geometry "
      "source - the state of a device with no buffer device addresses - and must build an empty "
      "volume, not crash. Was JAH_VCT_REFUSE_GEOMETRY (a per-build read)." },
    { ArmId::AtomDiscriminate, 0.0, 0.0, 2.0,
      "THE DECODE'S DISCRIMINATOR (a test door, ATOM-BLACK-FRAMES-1): 1 = a colour code per failed "
      "validity term instead of the discard, 2 = also the code chart. 0 = shipped. scale's decode "
      "rows. Was JAHSHAKA_ATOM_DISCRIMINATE (a per-pass read)." },
    { ArmId::AtomHitWorldLights, 0.0, 0.0, 1.0,
      "The ray-hit decode's light list: 0 = shipped (every hit the world list, each lamp traced from the hit - "
      "PHOTON-7 10-4 R9 deleted the hit's Forward+ cell), 1 = off (the picture before the list). "
      "gi.hit_shade. Was JAHSHAKA_HIT_WORLD_LIGHTS (a per-pass read)." },
    { ArmId::AtomHitVctSpecular, 1.0, 0.0, 1.0,
      "The voxel specular (the roughness split: K(alpha) rays and the field along R) in the ray-hit decode. 0 = "
      "compiled out (vct_disable_specular). "
      "gi.hit_shade. Was JAHSHAKA_HIT_VCT_SPECULAR (a per-pass read)." },
    { ArmId::AtomMaskPyramid, 1.0, 0.0, 1.0,
      "THE CUT-OUTS' MASK PYRAMID (ATOM-3 stage 2): 1 = shipped, the id pass and the caster cut sample each "
      "cut-out's 1-bit mask at the level its fragment's UV footprint asks for (a coverage-preserving pyramid: every "
      "level's set fraction is level 0's). 0 = level 0 alone, nearest (the base's mask): the level-0 reference a "
      "cut-out's silhouette bound is measured against. The rays read level 0 either way." },
    { ArmId::GatherHitsReadback, 0.0, 0.0, 1.0,
      "THE GATHER-HITS READBACK (FAR-SUN-1, an instrument): every ray of every uniform probe records "
      "what answered it (the card, the voxels and which cascade, the sky, a decode record, a far one, "
      "a dropped one), the radiance it returned, its hit and the sun's visibility there - "
      "GatherStatus::rays, the verb world.gatherHits. One more ray per hit while on, and the view "
      "never holds its rest (a held view traces nothing). Nothing reads it but the readback." },
    { ArmId::ReflectNee, 1.0, 0.0, 1.0,
      "THE REFLECTION'S NEXT-EVENT ESTIMATION (PHOTON-7 stage 11, 11-1b): 1 = every VNDF draw of a texel an emitter of "
      "the table reaches is paired with ONE ray drawn in an emitter's bounding-sphere cone, the two combined by the "
      "balance heuristic (unbiased: each strategy takes the first hit's emission); 0 = the BRDF-only estimator, the "
      "acceptance's reference. Shipped 1." },
    { ArmId::ReflectC2Picks, 1.0, 0.0, 1.0,
      "THE HIT'S OWN SPECULAR'S PICKS (REFLECT-ESTIMATOR-1 0c, the lead's call E; a KEPT measuring arm): 1 = the "
      "reflection's C2 (jahHitSpecularLobeTraced) draws its two NEE picks - toward the sky's portals and the lamps' "
      "images - with its BRDF draw by the balance heuristic, on every lobe draw; 0 = its BRDF draw alone, the pair's "
      "reference (rtreflect.c2_pair). The cards' gather's C2 is untouched. Shipped 1." },
    { ArmId::GiHitDirect, 1.0, 0.0, 1.0,
      "THE HIT'S DIRECT LIGHT AT THE HIT (FAR-SUN-2, jah_rq_hit_direct.glsl): a voxel-answered gather or "
      "reflection hit sums every light's direct term at the hit (its material, its normal, its own shadow "
      "rays) plus its emissive and the store's bounce part. 0 = the measuring arm: the hit reads the store "
      "whole, the cell's light (the paired cost A/B, gi.far_sun_lamp's base)." },
    { ArmId::GpuWalkWhole, 0.0, 0.0, 1.0,
      "THE DIRTY SCAN'S WHOLE WALK (ENGINE-UPGRADE-2B stage 2, the measuring arm): 1 = every walk "
      "compares every slot's transform and recomputes every unmoved slot's flags word (the walk before "
      "the named walk; the paired cost A/B, scale.cpu_walks). 0 = shipped: the walk compares the slots "
      "the change set and the engine's seams named." },
    { ArmId::GpuWalkParity, 0.0, 0.0, 1.0,
      "THE NAMED WALK'S GUARD (ENGINE-UPGRADE-2B stage 2, engine.gpu_walk_parity): 1 = after every "
      "frame's compose, every slot's world transform and flags word is compared with what the table "
      "holds — what a whole walk would have staged and the named walk did not is a MISS "
      "(GpuSubstrateStatus::walkMissed). A test door: O(items) a frame while on." },
    { ArmId::MessagesRefuse, 0.0, 0.0, 1.0,
      "THE REFUSING MESSAGE (ENGINE-UPGRADE-U3 decision 44, host.error_door): 1 = every scene message a frame drains is "
      "refused unapplied, its refusal a completion and a refusal of the snapshot — the frame writes the engine's error "
      "sink every frame while the host's error pump drains its own door. A test door." },
    { ArmId::InterpSerial, 0.0, 0.0, 1.0,
      "THE APPLY'S MEASURING ARM (ENGINE-UPGRADE-U3 stage 5, frame.interpolation_apply): 1 = the free frames' "
      "interpolation of the newest step's nodes runs on the frame's thread, never on the scene's pool." },
    { ArmId::FakeRuntimePace, 0.0, 0.0, 100.0,
      "A RUNTIME'S PACE WITHOUT A RUNTIME (ENGINE-UPGRADE-U3 decision 53, frame.runtime_pace): N > 0 = every free frame "
      "with no session waits for its next display time N ms after the last, as xrWaitFrame would, and counts as paced by "
      "the runtime (the render loop pads nothing after it). A test door: the one way to put a headset faster than the "
      "panel on a rig whose runtime (Monado's null compositor) runs at 20 Hz." },
    { ArmId::FakePresentBlock, 0.0, 0.0, 100.0,
      "A BLOCKING PRESENT WITHOUT A DISPLAY THAT BLOCKS (ENGINE-UPGRADE-U3 decision 65, editor.drag_latency): N > 0 = "
      "every free frame, after its publish at the record/swap split, blocks until N ms after its start, as a FIFO "
      "present would — the end-block shape of the render loop's order (the host's tick runs during the block). A test "
      "door." },
    { ArmId::CardsSunGridParity, 0.0, 0.0, 1.0,
      "THE SUN-SPACE GRID'S GUARD (ENGINE-UPGRADE-U4 stage 2, gi.trace_sun_cost): 1 = every sun trace's three grid "
      "searches (the moved still casters, the movers' changed and current footprints) are repeated as the exhaustive "
      "search of every footprint against every landed card, and every card whose answer differs is a MISS "
      "(inspect::SceneEcho::traceSun().parityMisses). A test door: O(footprints x cards) a frame while on." },
    { ArmId::GiGeomSigParity, 0.0, 0.0, 1.0,
      "THE INCREMENTAL GEOMETRY SIGNATURE'S GUARD (ENGINE-UPGRADE-U4 stage 3): 1 = after every signature pass (the "
      "written items' terms replaced) the whole order-free sum is recomputed over every GI item, and a difference is a "
      "MISS (inspect::SceneEcho::giPlan().sigMisses). A test door: O(items) a pass while on." },
    { ArmId::GiRootBoxParity, 0.0, 0.0, 1.0,
      "THE ROOT BOXES' GUARD (ENGINE-UPGRADE-U4 stage 3): 1 = the GI walk also keeps every moved item's own box, and "
      "every cascade mark is checked against the cascades those boxes reach — one the marks miss is a MISS "
      "(inspect::SceneEcho::giPlan().rootMisses; one box per moved subtree root must mark no cascade fewer), one marked "
      "that no item box reaches is counted as the union's extra. A test door." },
    { ArmId::GpuWalkTiming, 0.0, 0.0, 1.0,
      "THE GPU SCENE WALK'S NOTIFY TIMER (ENGINE-UPGRADE-U4 stage 3): 1 = every observed notify of the compose is timed "
      "(inspect::SceneEcho::gpuWalk().notifyMicros); 0 = shipped: no clock read per notify." },
    { ArmId::GpuObserversOff, 0.0, 0.0, 1.0,
      "THE NOTIFY SHARE'S PAIRED ARM (ENGINE-UPGRADE-U4 stage 3, engine.gpuscene_compose): 1 = the compose stages its "
      "slots without telling the change feed's observers (the card feed, the ray tier's feed), so the compose's time "
      "with and without them is measured in one process. A test door: the feeds miss what changes while it is on." },
    { ArmId::CardsNullMove, 0.0, 0.0, 1.0,
      "THE NON-FINITE SEARCH'S TEST DOOR (ENGINE-UPGRADE-U4 stage 3, gi.trace_sun_cost): 1 = every sun trace takes one "
      "more still-caster move whose old and new boxes are Ogre's BOX_NULL (no engine item can carry one: createMesh "
      "refuses an empty mesh), so the grid's unbounded and unplaceable paths run under the parity arm. A test door." },
    { ArmId::GpuSerialCompose, 0.0, 0.0, 1.0,
      "THE COMPOSE'S IDENTITY ARM (ENGINE-UPGRADE-U4 stage 4, engine.gpuscene_identity): 1 = the GPU scene's compose "
      "runs after the compare's barrier on the frame's thread instead of inside the workers' shares — the same rows, "
      "tails and replay order, so the two composes are compared byte for byte in one process. A test door." },
    { ArmId::GpuComposeDigest, 0.0, 0.0, 1.0,
      "THE COMPOSE'S DIGEST (ENGINE-UPGRADE-U4 stage 4): 1 = every walk folds each composed slot (its index, its "
      "staged row, its tail) in replay order into inspect::SceneEcho::gpuWalk().composeDigest. 0 = shipped: nothing." },
    { ArmId::GpuThrowInLane, 0.0, 0.0, 48.0,
      "THE COMPOSE'S THROW DOOR (ENGINE-UPGRADE-U4 decisions 18.3 + 22.4, engine.gpuscene_identity): 1-16 = share N-1 "
      "of the GPU scene's compose throws at its first composed slot before the stage, once per walk; 17-32 = share "
      "N-17 throws after its first stage (the row staged, not collected), once per walk; 33-48 = share N-33 throws "
      "every time it composes, lane and recompose. The share's error is recorded and it is redone from its start on "
      "the frame's thread after the barrier; a second throw gives up for the frame (its staged rows replayed, its "
      "other slots marked for the next compose). Every barrier still pairs. A test door; 0 = off." },
    { ArmId::GatherJitter, 0.0, 0.0, 1.0,
      "THE GATHER'S PROBE JITTER (GATHER-INTEGRATION-FACTOR, a measuring arm - ENGINE-UPGRADE-U5 decision 20): "
      "0 = shipped (one offset a frame for the whole grid, read by the integrate's bilinear on the shifted grid - "
      "ENGINE-POLISH-PHOTON-2), 1 = off (every probe at its cell's centre). Over the scene's own tuning (a "
      "tuning's jitterOff wins)." },
    { ArmId::GatherFilterOff, 0.0, 0.0, 1.0,
      "THE GATHER'S PROBE-SPACE FILTER OFF (GATHER-INTEGRATION-FACTOR, a measuring arm - decision 20): "
      "1 = GatherTuning::filterOff for every scene." },
    { ArmId::GatherIrradianceReadback, 0.0, 0.0, 1.0,
      "THE GATHER'S E/PI TO THE HOST (an instrument): GatherTuning::readback for every scene - the verb "
      "world.gatherIrradiance reads it. One image copy a frame while on." },
    { ArmId::PhotonAreaBits, 0.0, 0.0, 1.0,
      "THE NEW PHOTON's AREA VISIBILITY, ALONE: 1 = the pixel's area lights are shadowed by a bit a stratum (both eyes, nothing "
      "averaged) in place of the two sums over time. 0 = the sums, and no area shadow in a view of two eyes." },
    { ArmId::ConvergedVisits, 0.0, 0.0, 65536.0,
      "THE VISITS A CONVERGED VIEW ASKS of every card and far probe since the last change (a test's control, gi.converged_bound): a count "
      "in place of the derived one. 0 = the derived count." },
    { ArmId::AreaVisReadback, 0.0, 0.0, 1.0,
      "THE PIXEL'S AREA LIGHT VISIBILITY READ BACK (PHOTON-7 stage 7, 7-A; a test door, gi.card_lamp_shadow's pixel arms): "
      "1 = every frame the ray tier copies its jahAreaVis (RG32_UINT: x the forward LTC light i's diffuse visible share in "
      "byte i, y its specular share) "
      "into a host ring, ScenePublished::areaVis.vis the latest retired frame's. 0 = shipped (nothing copied)." },
    { ArmId::GlassEscapeOff, 0.0, 0.0, 1.0,
      "THE BLENDED PASSES' ESCAPES UNTRACED (PHOTON-7 10-4 R4; a test door, gi.glass_escape): 1 = the ray tier registers "
      "no escape list for the blended pass and the refractives (the same permutation: a zero address), so a blended "
      "fragment lights its specular lobe's open share by the environment, as before the escapes followed the ray - the "
      "row's reference for the record's weight and its red. 0 = shipped." },
    { ArmId::GatherRoughQuadrature, 0.0, 0.0, 2.0,
      "THE ROUGH SPECULAR'S QUADRATURE DOOR (PHOTON-7 stage 7, 7-3; gi.rough_lobe_quadrature): the split sum's own error. "
      "1 or 2 = the prefiltered image holds one more layer (switching the door re-makes the view's targets), the probes' FILTERED "
      "map itself; 1 = the shipped read (the levels along the dominant direction), 2 = the lobe by BRUTE FORCE over "
      "that map - every texel of every tap weighed by the GGX BRDF at the pixel's own view (D G2 / 4 NoV, the texel's "
      "solid angle). 0 = shipped (no extra layer)." },
    { ArmId::ShadowReceiverBoxesOff, 0.0, 0.0, 1.0,
      "THE RECEIVER GRID WITHOUT THE STOCK ROUTE'S BOXES (ENGINE-UPGRADE-U5 decision 22.3): 1 = the sun maps' receiver "
      "grid takes the view's id depth only - an alpha-tested, blended or skinned receiver is no receiver, and the "
      "caster cut drops what shadows it. The negative control of shadow.caster_receivers (its pictures must then "
      "differ). A test door." },
    { ArmId::TexturePumpFault, 0.0, 0.0, 2.0,
      "THE HOST'S TEXTURE WAIT, FAULTED (ENGINE-UPGRADE-U5 decision 22.5, engine.texture_drain_reset): 1 = the drain "
      "Engine::pumpTextureLoads steps never agrees the queues are empty (the frame's own drain is untouched), 2 = and "
      "its step THROWS - the exception path that must leave the next wait clean. A test door." },
    { ArmId::AtomDensityJobsMissing, 0.0, 0.0, 1.0,
      "THE DENSITY COUNT'S FAIL-SAFE (BUGS-1 item 6): 1 = the Atom view's Density count finds its "
      "compute jobs missing, as on a tree whose media did not stage them - the frame must paint nothing and report no "
      "figures, never the table a frame before it wrote. A test door." },
    { ArmId::GatherHistoryReadback, 0.0, 0.0, 1.0,
      "THE GATHER'S PIXEL-HISTORY COUNT TO THE HOST (PHOTON-2 stage 0, an instrument): every gathered frame's "
      "per-pixel history count (1 = the pixel's history was refused or absent that frame, n = it carried n - 1 frames, "
      "15 saturates: jah_probe_history.glsl's packed word) copied out of the history the integrate wrote, decoded once the frame retires into "
      "GatherStatus::historyCount - the gather's OWN same-surface test, read by the stillness door (Stillness.h) as "
      "'was this pixel's surface visible before the stop'. One image copy a frame while on; nothing it copies is read "
      "back by the renderer, and a held frame's copy rides the host's frame, never the view's counter (PHOTON-7 stage 5: "
      "it advanced it, and every later frame's picture differed with the arm on)." },
    { ArmId::ReflectHistoryReadback, 0.0, 0.0, 1.0,
      "THE REFLECTION HISTORY'S COUNT TO THE HOST (PHOTON-2 stage 0, an instrument): every traced frame's "
      "per-texel temporal-mean count (rq_reflect.comp's history w, 0 = no answer yet) copied out after the filter and "
      "decoded once the frame retires into RayQueryStatus::reflectHistoryCount - the stillness door's count histogram "
      "(how young each glossy pixel's mean is after a stop) - and the moving mean's standard error in display codes, "
      "RayQueryStatus::reflectHistorySe (the lag law's SE_walk, PHOTON-7 stage 6). One image and one buffer copy a frame "
      "while on." },
    { ArmId::CardDemandCount, 0.0, 0.0, 1.0,
      "THE CARD READERS' HITS COUNTED (PHOTON-7 stage 5, 5-2's acceptance: photon-glass's uncarded share): 1 = every "
      "hit the reflection and the gather read a card at counts, as one that found a card or one that found none "
      "(CardCacheStatus::demandHits). A measuring arm: one atomic a hit while on." },
    { ArmId::CardGatherLate, 0.0, 0.0, 64.0,
      "A TEST DOOR (PHOTON-7 stage 5's read W3, gi.card_residency (5)): while set to N, the cache drops the GATHER's "
      "demand stamps (its cards' reads and its face marks) made within N frames of each demand change - the gather "
      "reads for the first time N frames after the change, a late first reader. 0 = shipped." },
    { ArmId::CardForce, 0.0, -1.0e9, 1.0e9,
      "A TEST DOOR (PHOTON-7 stage 10, L1's law in gi.card_residency): +(node x 64 + card) holds that card RESIDENT whatever "
      "its demand (admitted as soon as its instance is offered, never drained or evicted); -(node x 64 + card) holds it "
      "ABSENT (never admitted, evicted if resident); card 63 names EVERY card of the node (gi.card_truth holds a lit "
      "wall's cards absent so its hits read the voxels). A card's presence moves its readers by at most the face's "
      "card-voxel disagreement (gi.card_residency (8)). 0 = shipped." },
    { ArmId::GiForeignDetect, 0.0, 0.0, 100000.0,
      "NONDET-1's DETECTOR (a measuring instrument): while set to N > 0, every landed brick-mask reading of every "
      "cascade (word 0: the injection's largest relative change of a brick's direct term; word 1: the bounce's of its "
      "total) taken at a frame at or after the arm came on is judged against N codes (1 code = 1 % relative): the "
      "largest of each and the first reading over N (its frame, cascade, brick, word) are published "
      "(GiStatus::CascadeStatus::foreign*). A chain built while it is on starts its own record. 0 = off (shipped)." },
    { ArmId::GiTruthRays, 0.0, 0.0, 4096.0,
      "A MEASURING DOOR (PHOTON-7 stage 10, (8)'s truth): the cards' indirect gather (rq_card_gather.comp) and the voxel "
      "sides' gather (rq_voxel_sides.comp) at N fixed cosine rays a texel / side instead of the tier's - the same "
      "estimators' high-sample limit, the truth a card and a voxel answer are held against. Read at the GI's build. "
      "0 = shipped." },
    { ArmId::RayBuildHold, 0.0, 0.0, 100000.0,
      "A TEST DOOR (COLD-BOOT-1 item 3, gi.card_build_late): while set to N, a ray pipeline build launched at frame f counts "
      "as IN FLIGHT until frame f + N, finished or not - a consumer in a scene that compiles in the background takes its "
      "'not this frame' path and the frame's harvest leaves it unjoined; a consumer that joins in its frame, and a wait "
      "for the background compiles, land it at once (a hold is never a wait). A late driver compile on a warm cache. "
      "0 = shipped.",
      true },
    { ArmId::RayBuildHoldIds, 0.0, 0.0, 2047.0,
      "A TEST DOOR (COLD-BOOT-1 item 3, gi.card_build_late): the builds rays.buildHold holds, bit k for RayQueryTier's "
      "AheadId k (1 the reflection, 2 the cards' gather, 4 the card movers, 8 the voxel sides, 16 the glass escape, 32 "
      "the screen-probe gather, 64 the new gather's screen trace, 128 its cards' rays, 256 its far cache's, 512 its glass's, 1024 its reflection's). 0 = every build.",
      true },
    { ArmId::RayBuildFail, 0.0, 0.0, 2047.0,
      "A TEST DOOR (COLD-BOOT-1 item 3, gi.card_build_late's failure case): the builds named, bit k for RayQueryTier's AheadId "
      "k (rays.buildHoldIds' bits), FAIL on their workers - nothing is built, the build reports a failure, and its consumer "
      "latches it as a pipeline that cannot be made (no reader). Read at each build's launch. 0 = shipped.",
      true },
    { ArmId::ShaderServiceSlow, 0.0, 0.0, 1000.0,
      "A TEST DOOR (SHADER-SYSTEM-1 7a R2 (c), gi.async_same_picture): N > 0 = every job a background compile thread takes "
      "is held N ms before it runs (the fork's HlmsAsyncCompiler::_jahServiceDelayMs): a slow service - a loaded box, a "
      "cold driver - made on demand, so a frame's dependence on WHEN a background build lands can be shown. Read at "
      "each frame's top. 0 = shipped.",
      true },
    { ArmId::ShaderReplayHold, 0.0, 0.0, 600.0,
      "A TEST DOOR (SHADER-SYSTEM-1 7.5, engine.service_priority): N > 0 = the background compiler takes a REPLAY job (a "
      "recorded compute program a warm boot replays) at most once every N publishes (the fork's "
      "HlmsAsyncCompiler::_jahReplayHoldFrames: a count of frames, never a sleep), so the replay stays queued while a "
      "frame's own jobs run and a dispatch that needs a record finds it queued. Read at the replay's submit and at each "
      "frame's top. 0 = shipped.",
      true },
    { ArmId::ShaderAsyncFail, 0.0, 0.0, 1.0,
      "A TEST DOOR (COLD-BOOT-1 item 3, gi.card_build_late's failure case): 1 = every object's OWN graphics permutation "
      "requested while on FAILS at its request (the fork's HlmsAsyncCompiler::_jahFailRequests; a placeholder's request "
      "is never failed): the object draws its placeholder as its final answer. 0 = shipped.",
      true },
    { ArmId::TextureResidencyHold, 0.0, 0.0, 1.0,
      "A TEST DOOR (COLD-BOOT-1 item 3, gi.card_build_late's texture case): 1 = every texture bound to a material while on "
      "is AWAITED as if its pixels had not landed (PhotonComponent's awaiting list), and nothing on the list settles "
      "while on - a material wearing a texture still loading, held. 0 = shipped (the list settles the next frame).",
      true },
    { ArmId::FrameIncompleteHold, 0.0, 0.0, 1.0,
      "A TEST DOOR (SHADER-SYSTEM-1, COLD-BOOT-1's leftover L2; gi.card_build_late.window): 1 = every scene's drawn frame "
      "is noted INCOMPLETE (PublishedFrame::Completeness term bit 4, the door's own) - a frame that turns incomplete with "
      "NO demand change, as an object entering the view under a sub-pixel turn while its permutation compiles. Read at "
      "each frame's completeness note. 0 = shipped.",
      true },
    { ArmId::AheadPassOff, 0.0, 0.0, 1.0,
      "THE MEASURING ARM OF P3 (SHADER-SYSTEM-1 stage 7, gi.route_landing): 1 = while a ray route is pending, no AHEAD "
      "pass (the fork's RenderQueue::AheadListener answers false: the landed pass's permutations and placeholders are not "
      "asked for ahead) and no REQUEST-ONLY hit decode, and a route's door does not wait for its landed set - the landing "
      "as it was before P3 (the gather's cut to black: gi.route_landing.gather's red). That its pictures equal the off "
      "frames' is OWED (no still picture to compare yet). 0 = shipped.",
      true },
    { ArmId::ReflectPortalScanDelay, 0.0, 0.0, 10000.0,
      "A TEST DOOR (PORTAL-LAG-1, rtreflect.portal_lag): N > 0 = the sky portal scan's thread is held N ms before its work - "
      "a LATE scan (a loaded box, a slow core), made on demand, so the table's landing frame can be shown to depend on "
      "the frames alone (it lands at launch + K, the render thread waiting for a scan not done by then). Read at each "
      "scan's launch. 0 = shipped.",
      true },
    { ArmId::ReflectHandover, double(kRayReflectHandover), 0.0, 1.0,
      "THE REFLECTION's HAND-OVER (SSR-CUTOFF-REMOVE; Planar.h kRayReflectHandover): the perceptual roughness where the "
      "traced reflection hands the specular lobe to the gather's rough specular, each side feathered by "
      "kRayReflectFeather - the trace's gate and the gather's lobe gate read it. 0 = the gather's lobe alone wherever a "
      "surface is rougher than the feather; 1 = the trace on every surface (the rays' own reference). Was the World row "
      "reflectionRoughnessCutoff (rough_spec, rough_lag, nee_pair, c2_pair). Shipped = the constant." },
    { ArmId::ReferenceLampStrategy, 0.0, 0.0, 2.0,
      "A TEST DOOR (PHOTON-REBUILD S0 a4, engine.reference_lamp_mis / engine.reference_rect_mis): how the REFERENCE "
      "(Scene::reference, rq_reference.comp) finds a SIZED lamp's light (a point or spot lamp's sphere, an area light's "
      "rectangle) - 0 both strategies combined by the balance heuristic (the reference's own); 1 next-event estimation "
      "alone; 2 the BRDF draw's hits alone. Each is unbiased for the same quantity: the row proves they agree and that the "
      "combination's variance is within the heuristic's bound. Read at each batch. 0 = shipped.",
      true },
    { ArmId::UpscaleSharpen, 1.0, 0.0, 1.0,
      "THE UPSCALE's SHARPEN, A SCALE ON ITS LOBE (UPSCALER-U1 d, a measuring arm; DESIGN-upscaler.md section 2): 1 = "
      "shipped; 0 = the sharpen's lobe 0, so JahUpscale_cs.glsl's step 2 is the identity and the display picture below "
      "render scale 1 is the upsample's own - upscale.bounded (L3: the upsample within its four nearest texels) and "
      "upscale.edge (L4: the upsample's edge width) read it there. Pushed to the job Jahshaka/UpscaleSharpen's "
      "`sharpness` at each frame's latch (the job is process-wide, as the arm is)." },
    { ArmId::GatherInterpUnweighted, 0.0, 0.0, 1.0,
      "THE NEW GATHER's DEFECT ARM (JahPhotonIntegrate_cs.glsl): 1 = a pixel reads its four probes by the bilinear weight "
      "alone, the plane's and the normals' weights off, so light crosses every edge of depth and normal; the judge row "
      "reference.photon.photon-room.indirect_d_edges must read red under it. Read each frame. 0 = shipped. Heard with "
      "photon.module 1." },
    { ArmId::CardFixedDirections, 0.0, 0.0, 1.0,
      "THE CARDS' BOUNCE, ITS DEFECT ARM (rq_photon_cards.comp): 1 = a visit's rays are not turned: every texel of every card "
      "sends the first sixteen points of the sequence, eight visits' worth, and those again for ever, so the store holds a "
      "fixed pattern no visit averages out. Read at each visit; a mean begun before it keeps its light. 0 = shipped. Heard "
      "with photon.module 1." },
    { ArmId::PhotonRefuseHits, 0.0, 0.0, 1.0,
      "A TEST DOOR (jah_photon_ray.glsl): this share of the new Photon's rays that hit is refused, at random, as a hit whose map "
      "is not up yet is: no sample, for the screen's rays and the cards'. gi.refused_hits compares the light with the "
      "unrefused room's. Read each frame. 0 = shipped. Heard with photon.module 1." },
    { ArmId::CardsRefuse, 0.0, 0.0, 1.0,
      "A TEST ARM (jah_photon_hit.glsl): 1 = no card answers a hit of the new Photon's rays; each is shaded from its material, one "
      "lamp's direct light and the far cache's. reference.photon.photon-room.indirect_d_uncarded is judged under it. Read "
      "each frame. 0 = shipped. Heard with photon.module 1." },
    { ArmId::RaysOriginNew, 1.0, 0.0, 1.0,
      "WHERE THE NEW PHOTON's RAYS LEAVE A SURFACE (jah_ray_origin_line.glsl): 1 = shipped, on the ray's own true line, where it "
      "crosses the surface; 0 = from a start lifted along the surface's normal by the drawn surface's bound, so a sheet nearer than "
      "that is passed unseen: gi.origin_on_line must read red under it. Read each frame. Heard with photon.module 1." },
    { ArmId::HitAreaFloored, 0.0, 0.0, 1.0,
      "THE NARROW LOBE's DEFECT ARM (jah_photon_hit.glsl): 1 = an area light is asked from its own side at every hit, by a lobe as "
      "wide as the ray's cone, and the continued ray meets no light: gi.card_scene.sends (area_narrow) and "
      "reference.photon.photon-area.indirect_d must read red under it. Read each frame. 0 = shipped. Heard with photon.module 1." },
    { ArmId::HitLegsShared, 0.0, 0.0, 1.0,
      "THE CONTINUED RAY's DEFECT ARM (jah_photon_ray.glsl): 1 = its second leg draws with the first leg's numbers, so the two "
      "draws move together: gi.card_scene.sends (legs). Read each frame. 0 = shipped. Heard with photon.module 1." },
    { ArmId::ReflectEmitterTwice, 0.0, 0.0, 1.0,
      "THE TRACED REFLECTION's DEFECT ARM (rq_photon_reflect.comp): 1 = an emitter's light is counted by the lobe's ray and by the light sampling "
      "both: rtreflect.decode_emitter must read red under it" },
    { ArmId::ReflectSurfaceHistory, 0.0, 0.0, 1.0,
      "THE TRACED REFLECTION's DEFECT ARM (rq_photon_reflect.comp): 1 = its mean is found at the surface's own point, not where the reflected "
      "thing stood in it: rtreflect.walk_world_photon must read red under it" },
    { ArmId::ReflectScreenEverywhere, 0.0, 0.0, 1.0,
      "THE SCREEN SOURCE's DEFECT ARM (jah_reflect_screen.glsl): 1 = the eye's last picture answers every hit it holds a place for, whether it "
      "shows that surface or not and whatever the hit's lobe: rtreflect.screen_source_unbiased must read red under it" },
    { ArmId::ReflectRaw, 0.0, 0.0, 1.0,
      "THE TRACED REFLECTION's MEASURE ARM (rq_photon_reflect.comp): 1 = each frame shows its own rays, no memory and no filter" },
    { ArmId::LobeMainDirection, 0.0, 0.0, 1.0,
      "THE ROUGH LOBE's DEFECT ARM (JahPhotonIntegrate_cs.glsl): 1 = the lobe is read from the probes along its main direction alone, "
      "not by draws of it: reference.photon.photon-room.indirect_s must read red under it. Read each frame. 0 = shipped. Heard with "
      "photon.module 1." },
    { ArmId::FarOff, 0.0, 0.0, 1.0,
      "THE FAR CACHE's DEFECT ARM (jah_photon_far.glsl): 1 = every read of it is 0, so a hit no card answers loses every "
      "bounce after the first. Read each frame. 0 = shipped. Heard with photon.module 1." },
    { ArmId::FarDistanceOff, 0.0, 0.0, 1.0,
      "THE FAR CACHE's LEAK ARM (jah_photon_far.glsl): 1 = a read asks no probe's stored plane, so a probe outside a wall lights "
      "the room inside it. Read each frame. 0 = shipped. Heard with photon.module 1." },
    { ArmId::PhotonModule, 0.0, 0.0, 1.0,
      "THE NEW PHOTON (photon/PhotonModule.h), while the old one stands beside it: 1 = every part the new module has built "
      "replaces its old part, the parts not yet built stay old. Read when a scene's light is built or refreshed, never per "
      "frame. 0 = shipped. Dies at the switch-over." },
};
static_assert(sizeof(kArms) / sizeof(kArms[0]) == unsigned(ArmId::Count),
              "ArmId grew: give the new arm its row in kArms, in the same order");
// EACH ROW IS ITS ARM'S (decision 17): the table's names in ArmId's order, kArmNames's (EnginePrivate.h).
constexpr bool armNameIs(const char *a, const char *b) {
    for (; *a && *a == *b; ++a, ++b) {}
    return *a == *b;
}
static_assert(sizeof(kArms) / sizeof(kArms[0]) == unsigned(ArmId::Count), "the arm table has a row per arm");
#define JAH_ARM_ROW_CHECK(e, n) \
    static_assert(kArms[unsigned(ArmId::e)].id == ArmId::e, "the arm table's row for " n " is out of place");
JAH_ARM_LIST(JAH_ARM_ROW_CHECK)
#undef JAH_ARM_ROW_CHECK
}   // namespace

ArmRegistry::ArmRegistry() {
    for (unsigned i = 0; i < unsigned(ArmId::Count); ++i) mPending[i] = mLive[i] = kArms[i].def;
}

bool ArmRegistry::set(const std::string &name, double value, std::string &err) {
    for (unsigned i = 0; i < unsigned(ArmId::Count); ++i) {
        if (name != kArmNames[i]) continue;
        if (!(value >= kArms[i].lo && value <= kArms[i].hi)) {   // a NaN fails too
            err = "arm " + name + ": " + std::to_string(value) + " is outside [" +
                  std::to_string(kArms[i].lo) + ", " + std::to_string(kArms[i].hi) + "]";
            return false;
        }
        mPending[i] = value;
        return true;
    }
    err = "no arm named '" + name + "' (Engine::arms() lists them)";
    return false;
}

std::vector<ArmInfo> ArmRegistry::list() const {
    std::vector<ArmInfo> out;
    for (unsigned i = 0; i < unsigned(ArmId::Count); ++i) {
        ArmInfo a;
        a.name = kArmNames[i];
        a.value = mLive[i];
        a.defaultValue = kArms[i].def;
        a.minValue = kArms[i].lo;
        a.maxValue = kArms[i].hi;
        a.what = kArms[i].what;
        a.test = kArms[i].test;
        out.push_back(std::move(a));
    }
    return out;
}

bool OgreEngine::setArm(const std::string &name, double value) {
    JAH_HOST_CALL("Engine::setArm");
    return mArms.set(name, value, mLastError);
}

std::vector<ArmInfo> OgreEngine::arms() const { JAH_SYNC_GETTER("Engine::arms"); return mArms.list(); }



MonitorStatus OgreEngine::monitorStatus() const {
    MonitorStatus st;
    st.level = mMonitor ? mMonitor->mLevel : MonitorLevel::Off;
    if (!mMonitor) {
        // THE ZERO-COST ASSERTIONS, answered from the ABSENCE of the object
        // rather than from a flag: there is nothing to count. The one thing
        // that can survive a stop is the unpopped tail of the last capture
        // (the hand-back; ringCapacity 0 — the monitor is gone).
        st.ringFrames = mMonitorOut.records();
        st.pendingEvents = mMonitorOut.events();
        gpuTimingStatus(st);
        return st;
    }
    st.attachedListeners = mMonitor->mAttachedCount;
    st.ringCapacity  = monitor::kRingCapacity;
    st.ringFrames    = mMonitor->ringFrames();
    st.pendingEvents = mMonitor->pendingEvents();
    st.framesRecorded = mMonitor->framesRecorded();
    st.framesDropped  = mMonitor->framesDropped();
    st.eventsDropped  = mMonitor->eventsDropped();
    st.overheadMs     = mMonitor->lastOverheadMs();
    gpuTimingStatus(st);
    return st;
}

// THE MONITOR'S DOOR (FRAME-MONITOR-DOOR-1): a POP of the hand-back, never a request and never counted (a door, like
// published()): it touches only the queue, under its lock, and returns what is there now — 0 when it is empty.
unsigned OgreEngine::popMonitorRecords(std::vector<MonitorRecord> &out) { return mMonitorOut.popRecords(out); }

unsigned OgreEngine::openMonitorTee() { return mMonitorOut.openTee(); }

unsigned OgreEngine::popMonitorTee(unsigned tee, std::vector<MonitorRecord> &out) { return mMonitorOut.popTee(tee, out); }

void OgreEngine::closeMonitorTee(unsigned tee) { mMonitorOut.closeTee(tee); }

unsigned OgreEngine::popMonitorEvents(std::vector<MonitorEvent> &out) { return mMonitorOut.popEvents(out); }

void OgreEngine::noteMonitorEvent(const MonitorEvent &event) {
    // THE HOST'S CALL IS A MESSAGE of the engine's stream (U3 stage 4a, decision 39 c), applied at the drain.
    if (postedAsMessage([=](OgreEngine &e) { e.noteMonitorEvent(event); return true; })) return;
    if (!mMonitor) return;
    MonitorEvent e = event;
    mMonitor->event(std::move(e));
}

void OgreEngine::noteHostStage(const std::string &name, float ms) {
    // A DOOR (the hand-over slot, under its lock): never counted.
    // THE HOST'S HALF OF THE RECORD (ENGINE-UPGRADE-U3): banked beside the record the host is building and handed
    // over with it; the frame that applies that hand-over folds it in (RenderThread::tickInline).
    mRenderThread.noteHostStage(name, ms);
}


// WHAT THE NEXT FRAMES MAY PUT OFF (OPEN_COVER_SPEC §2.1): IN FORCE UNTIL SET AGAIN (Engine::setFramePace) - unlike
// the cause, never reset by a frame; a caller that sets Streaming gives Complete back itself.

bool OgreEngine::framePaceOwesWork() const
{
    for (const auto &sc : mScenes)
        if (sc->giBuildOwesWork()) return true;
    return false;
}

// WHAT THE WORLD STILL OWES, FOR THE ONE LINE THAT SAYS SO (§2.1, §3, lane
// OPEN-COVER-2b). The same scenes `framePaceOwesWork` walks, with the counts
// instead of the verdict — so the host's indicator and its slow-frame line read
// the same state the pace rule reads, and cannot drift from it.
//
// EVERY FIELD IS ALREADY KEPT. Nothing here computes anything: the arm's stage
// is the scene's own state machine, the texture term is the list
// `settleTextureResidency` spends, and the shader pair comes from the cache's
// `progress()` — DELIBERATELY not from `shaderCacheStats()`, which stats every
// file in the cache directory to report its size and is therefore a once-a-load
// call, not a once-a-frame one.
StreamingWork OgreEngine::streamingWork() const
{
    StreamingWork out;
    for (const auto &sc : mScenes) {
        // The stage reported is the FURTHEST-BEHIND scene's: there is one world
        // arriving at a time in this application, and a second scene that owes
        // nothing must not overwrite the one that does.
        const unsigned left = sc->giBuildStagesLeft();
        if (left > out.giStagesLeft) {
            out.giStagesLeft = left;
            out.giStage = sc->giBuildStage();
        }
        out.materialsAwaitingTexture += sc->materialsAwaitingTexture();
        out.giRebuilds += sc->giRebuildCount();
    }
    unsigned fromCache = 0u, expected = 0u;
    mShaderCache.progress(out.shadersCompiled, fromCache, expected);
    out.textureDrains = mTextureDrains;
    out.textureDrainLanded = mTextureDrainLanded;
    return out;
}

// EVERY LIVE WORKSPACE THIS ENGINE CAN REACH, once a frame.
//
// Same shape and same reason as the shadow counters' re-attach: workspaces are
// recreated by atlas rebuilds, GI rebuilds and probe placement, and a listener
// list dies with its workspace. The view's listener rides the view's SEAM (so it
// survives a rebuild between two frames); the scenes' private workspaces are attached directly and the
// attached set is rebuilt from scratch, so a workspace that vanished is simply
// not in it any more and is never dereferenced.
void OgreEngine::syncMonitorListeners(const std::vector<OgreScene *> &drawn) {
    if (!mMonitor) return;
    JAH_TRY {
        unsigned attached = 0u;
        const auto attach = [&](Ogre::CompositorWorkspace *w) {
            if (!w) return;
            const Ogre::CompositorWorkspaceListenerVec &ls = w->getListeners();
            if (std::find(ls.begin(), ls.end(), &mMonitor->mListener) == ls.end())
                w->addListener(&mMonitor->mListener);
            ++attached;
        };
        for (auto &v : mViews) {
            if (!v->isEnabled()) continue;
            v->addWorkspaceListener(&mMonitor->mListener);   // idempotent, rides rebuilds
            if (v->workspace()) ++attached;
            // ...AND ITS OTHER WORKSPACES (lane TEST-1, F2): the inset, the blank one.
            std::vector<Ogre::CompositorWorkspace *> ws;
            v->monitorWorkspaces(ws);
            for (Ogre::CompositorWorkspace *w : ws) attach(w);
        }
        // THE HEADSET'S DESKTOP MIRROR (F2): a workspace of the session's own.
        if (mVrSession) attach(vrSessionMirrorWorkspace(mVrSession));
        for (OgreScene *s : drawn) {
            std::vector<Ogre::CompositorWorkspace *> ws;
            s->monitorWorkspaces(ws);
            for (Ogre::CompositorWorkspace *w : ws) {
                const Ogre::CompositorWorkspaceListenerVec &ls = w->getListeners();
                if (std::find(ls.begin(), ls.end(), &mMonitor->mListener) == ls.end())
                    w->addListener(&mMonitor->mListener);
                ++attached;
            }
        }
        // A COUNT, never a list of pointers to keep: a workspace can die
        // between this frame and the next call, and detaching walks the live
        // scenes and views rather than anything remembered here.
        mMonitor->mAttachedCount = attached;
    } JAH_CATCH(mLastError, );
}


// ---------------------------------------------------------------------------
// THE ENGINE SNAPSHOT (§4.8 `snapshot_start.json` / `snapshot_end.json`)
// ---------------------------------------------------------------------------
//
// Everything a capture needs to be read MONTHS later without the scene in front
// of you: what was asked for, what it resolved to, what exists, what it costs
// and — the part nothing else in the engine can see — THE COMPOSITOR GRAPH:
// every live workspace, its nodes, its passes and the scene each renders.
//
// Works with the monitor OFF. It renders nothing, allocates nothing persistent
// and takes no lock, so the host can take one before it starts recording and
// one after it stops.

void OgreEngine::collectCompositorGraph(std::vector<CompositorWorkspaceInfo> &out) const {
    if (!mRoot || mHeadless) return;
    JAH_TRY {
        const auto describe = [&](Ogre::CompositorWorkspace *ws, const std::string &owner) {
            if (!ws) return;
            CompositorWorkspaceInfo info;
            info.owner = owner;
            const Ogre::CompositorWorkspaceDef *wdef = ws->getDefinition();
            if (wdef) info.name = wdef->getNameStr();
            if (ws->getSceneManager()) info.scene = ws->getSceneManager()->getName();
            info.enabled = ws->getEnabled();
            info.listeners = unsigned(ws->getListeners().size());
            if (Ogre::TextureGpu *t = ws->getFinalTarget()) {
                info.width = t->getWidth();
                info.height = t->getHeight();
            }
            const Ogre::CompositorNodeVec &nodes = ws->getNodeSequence();
            for (Ogre::CompositorNode *n : nodes) {
                if (!n) continue;
                CompositorNodeInfo ni;
                const Ogre::CompositorNodeDef *ndef = n->getDefinition();
                ni.name = ndef ? ndef->getNameStr() : std::string();
                if (ndef) {
                    const size_t targets = ndef->getNumTargetPasses();
                    for (size_t t = 0; t < targets; ++t) {
                        const Ogre::CompositorTargetDef *td = ndef->getTargetPass(t);
                        if (!td) continue;
                        const Ogre::CompositorPassDefVec &passes = td->getCompositorPasses();
                        for (const Ogre::CompositorPassDef *pd : passes) {
                            if (!pd) continue;
                            CompositorPassInfo pi;
                            pi.type = monitor::passTypeName(pd->getType());
                            pi.profilingId = pd->mProfilingId;
                            pi.shadowMapIdx = pd->mShadowMapIdx;
                            pi.numInitialPasses =
                                pd->mNumInitialPasses == ~Ogre::uint32(0) ? 0u : pd->mNumInitialPasses;
                            if (pd->getType() == Ogre::PASS_SCENE) {
                                const Ogre::CompositorPassSceneDef *sd =
                                    static_cast<const Ogre::CompositorPassSceneDef *>(pd);
                                pi.camera = sd->mCameraName.getFriendlyText();
                                // WHICH SHADOW NODE THIS PASS NAMES. The single
                                // most expensive line in a capture's graph: a
                                // probe face that names the VIEW's node costs a
                                // full-resolution atlas per probe, and a pass
                                // that names one at all re-renders it.
                                pi.shadowNode = sd->mShadowNode.getFriendlyText();
                            }
                            ni.passes.push_back(std::move(pi));
                        }
                    }
                }
                info.nodes.push_back(std::move(ni));
            }
            out.push_back(std::move(info));
        };

        for (const auto &v : mViews) describe(v->workspace(), "view:" + v->name());
        for (const auto &s : mScenes) {
            std::vector<Ogre::CompositorWorkspace *> ws;
            std::vector<std::string> owners;
            s->monitorWorkspaces(ws, &owners);
            for (size_t i = 0; i < ws.size(); ++i)
                describe(ws[i], (i < owners.size() ? owners[i] : std::string("?")) + " (" +
                                    s->name() + ")");
        }
    } JAH_CATCH(mLastError, );
}

bool OgreEngine::captureSnapshot(EngineSnapshot &out, const std::string &label,
                                 Scene *scene) const {
    // A HOST ENTRY THAT WALKS OGRE (FRAME-MONITOR-DOOR-1 stage 3): asked through ONE Engine::request (its scope makes
    // the reads below the engine's own); called directly from the host it is counted and, under JAH_DEBUG with the
    // render thread up, aborts on the affinity assert — the door is enforced, never trusted.
    JAH_HOST_CALL("Engine::captureSnapshot");
    out = EngineSnapshot();
    out.label = label;
    out.atMs = monitor::nowMs();
    // THE LAST FRAME THAT CLOSED before the request ran, in MonitorRecord::frame's numbering: records are numbered by
    // the frame their renderOneFrame publishes (mPublishedFrames + 1 at the open, OgreEngine.cpp), so a capture's start
    // and end snapshots bracket its records by frame (PHOTON-7 stage 0's read R6: the shadow cache's frame counter is
    // 0 on a headless engine and drifts wherever the cache is skipped - G3's sibling).
    out.frame = mPublishedFrames;
    if (!mRoot) return false;
    JAH_TRY {
        // THE SCENE THE SNAPSHOT DESCRIBES: the caller's, or the first enabled
        // on-screen view's — the same "one view speaks for the process" rule the
        // HUD owner and the post chain's globals follow.
        OgreScene *s = static_cast<OgreScene *>(scene);
        if (!s) {
            for (const auto &v : mViews)
                if (v->isEnabled() && v->presentsAsWindow() && v->ogreScene()) { s = v->ogreScene(); break; }
            if (!s)
                for (const auto &v : mViews)
                    if (v->isEnabled() && v->ogreScene()) { s = v->ogreScene(); break; }
        }
        out.live = true;
        out.device = readDeviceInfo();
        out.shaderCache = shaderCacheStats();
        out.shadow = shadowStatus();
        objectCounts(out.objects);
        memoryStats(out.memory);
        threading(out.threading);
        renderStats(out.render);
        textureMemory(out.textures);
        // The texture list is the biggest thing in a snapshot by far; the
        // largest entries are what an engine review reads, so it is sorted and
        // capped rather than dropped.
        std::sort(out.textures.begin(), out.textures.end(),
                  [](const TextureMemoryEntry &a, const TextureMemoryEntry &b) {
                      return a.bytes > b.bytes;
                  });
        out.textureCount = unsigned(out.textures.size());
        static const unsigned kMaxSnapshotTextures = 256u;
        if (out.textures.size() > kMaxSnapshotTextures) {
            out.texturesTruncated = out.textureCount - kMaxSnapshotTextures;
            out.textures.resize(kMaxSnapshotTextures);
        }
        out.texturesDoneStreaming = texturesDoneStreaming();
        // PER-HLMS DATABLOCK COUNTS. Ogre keeps its compiled-shader cache
        // private at this pin (`Hlms::mShaderCache` has no size accessor —
        // recorded for the upstream list), so what the snapshot can say
        // exactly is how many datablocks each Hlms holds: the number behind
        // the batching-collapse question ("> ~240 datablocks" in the render
        // audit), and the one that grows when materials are per object.
        if (Ogre::HlmsManager *hm = mRoot->getHlmsManager()) {
            static const char *kBlockNames[Ogre::HLMS_MAX] = {
                "low_level", "pbs", "toon", "unlit", "user0", "user1", "user2", "user3"
            };
            for (unsigned i = 0; i < Ogre::HLMS_MAX; ++i) {
                Ogre::Hlms *h = hm->getHlms(Ogre::HlmsTypes(i));
                if (!h) continue;
                out.hlmsDatablocks.emplace_back(kBlockNames[i],
                                                unsigned(h->getDatablockMap().size()));
            }
        }
        if (s) {
            out.scene = s->name();
            out.giParams = s->giParams();
            out.gi = s->giStatus();
            out.mobility = s->mobilityStatus();
            s->collectLightInfo(out.lights);
            // The per-light shadow-cache state is process-wide (it lives on the
            // shadow node instances), so it is joined in here rather than
            // guessed at in the scene.
            for (SnapshotLight &l : out.lights)
                for (const ShadowMapInfo &m : out.shadow.mapped)
                    if (m.node == l.node) {
                        l.cached = m.isCached;
                        l.dirty = m.dirty;
                        l.shadowSlot = m.slot;
                    }
        }
        collectCompositorGraph(out.workspaces);
    } JAH_CATCH(mLastError, false);
    return out.live;
}

// ---------------------------------------------------------------------------
// GPU timing status — BOTH off-switches, visible (owner decision D3)
// ---------------------------------------------------------------------------
void OgreEngine::gpuTimingStatus(MonitorStatus &st) const {
    st.gpuCompiled = false;
    st.gpuSupported = false;
    st.gpuActive = false;
    st.gpuQueryPools = 0u;
    Ogre::RenderSystem *rs = mRoot ? mRoot->getRenderSystem() : nullptr;
    if (!rs) { st.gpuReason = "no render system"; return; }
    // LOCK 1, THE BUILD. `getCustomAttribute` THROWS on an unknown name, and in
    // a render system built without JAH_GPU_TIMESTAMPS the name does not exist:
    // that exception IS the answer, and it is why a production build needs no
    // runtime flag of its own to be honest here.
    bool available = false;
    try {
        rs->getCustomAttribute("JahGpuTimestamps", &available);
        st.gpuCompiled = true;
    } catch (...) {
        st.gpuReason = "this Ogre build has no GPU timestamp support "
                       "(JAH_GPU_TIMESTAMPS is off — a production build)";
        return;
    }
    // LOCK 2, THE RUNTIME. `available` is true only while a query pool exists,
    // and a pool exists only inside a capture.
    st.gpuSupported = true;
    st.gpuActive = available;
    st.gpuQueryPools = 0u;
    if (available) {
        Ogre::uint32 pools = 0u;
        try { rs->getCustomAttribute("JahGpuQueryPools", &pools); } catch (...) {}
        st.gpuQueryPools = unsigned(pools);
    }
    if (available && mMonitor) st.gpuFramesAgedOut = mMonitor->mGpuFramesAgedOut;
    if (available && mMonitor) st.gpuMarksDropped = mMonitor->gpuMarksDropped();
    if (!available)
        st.gpuReason = mMonitor ? "the device or queue has no usable timestamps"
                                : "no capture is running (no query pool exists)";
    else
        st.gpuReason.clear();
}

// The frame's GPU bookkeeping: collect every query pool whose results are back
// (the render system answers each sample once — a time, or negative for "never"),
// and reset a free pool for this frame. ONE call,
// at the top of the frame and outside every encoder — which is the only place
// vkCmdResetQueryPool is legal (see fork 1a81f866a+1bccc3f93 (was 0027)).
//
// THE TURNOVER RUNS AT THE CLOSE OF A FRAME (lane TEST-1, F5), not at the top of
// the next: closeRenderFrame calls it after the record is closed, and then opens
// the NEXT frame's own pair, so everything recorded before that frame's passes —
// the mirror's between-frames GI half, which its record adopts — is inside the
// span it reports. Between frames nothing is open (the swap ended every encoder),
// which is all vkCmdResetQueryPool asks. The top of renderOneFrame turns over only
// on a capture's first frame (`mTurnedOver` false).
void OgreEngine::gpuFrameBegin() {
    if (!mMonitor || !mMonitor->mGpu) return;
    Ogre::RenderSystem *rs = mRoot ? mRoot->getRenderSystem() : nullptr;
    if (!rs) return;
    // An open pair belongs to the pool being turned over: close it first (the
    // fork clears its stack at the turnover and would never answer it).
    mMonitor->closeFrameSample();
    ++mMonitor->mTurnovers;
    try {
        rs->getCustomAttribute("JahGpuFrameBegin", nullptr);
        // THE MARKS THE POOL COULD NOT HOLD in the frame that just ended — the
        // fork's count for the pool it has just recycled, read EVERY frame so no
        // dropping frame goes unrecorded between two host drains.
        Ogre::uint32 dropped = 0u;
        rs->getCustomAttribute("JahGpuSamplesTruncated", &dropped);
        mMonitor->noteGpuMarksDropped(unsigned(dropped));
        mMonitor->noteStaging(rs);
        // THE BUBBLES FIRST (urgent #64): the same pools resolve both, and a row's bubble must be filed before its
        // sample's answer can retire its frame
        std::vector<std::pair<Ogre::uint32, float>> bubbles;
        rs->getCustomAttribute("JahGpuBubbleResults", &bubbles);
        for (const auto &b : bubbles) mMonitor->noteGpuBubble(unsigned(b.first), b.second);
        std::vector<Ogre::VulkanRenderSystem::JahGpuSampleResult> results;
        rs->getCustomAttribute("JahGpuSampleResults", &results);
        for (const auto &r : results) mMonitor->noteGpuSample(unsigned(r.sample), r.ms, r.beginMs);
        mMonitor->openFrameSample(rs);
        mMonitor->mTurnedOver = true;
    } catch (...) {
        // A render system that stopped answering (a device loss took the pools)
        // turns GPU sampling off for the rest of the capture rather than
        // half-filling records.
        mMonitor->mGpu = false;
        monitor::noteEvent(MonitorEventKind::DeviceLost, WorkReason::None, "gpu.timestamps.lost");
    }
}

}   // namespace detail
}}  // namespace jahshaka::engine
