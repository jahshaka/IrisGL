// ATOM-2 stage 1 — THE DENSITY COUNT AND THE CUT PROBE (SPECS/ATOM-2.md), a view's two measuring instruments of
// the visibility buffer's cluster cut.
//
// THE DENSITY COUNT. At the Atom view's quad (after the post chain, OgreAtomDraw.cpp's listener) one compute job
// counts the frame's VISIBLE Atom pixels per (GPU scene slot, DAG depth) over the view's id image — a pixel counts
// where the final depth is the id pass's, exactly the pixels the Atom view paints (JahAtomDensityCount_cs.glsl) —
// and a second job adds up, from each list's drawn-cluster RECORDS, the triangles and clusters the cut DREW per slot,
// the frame's drawn total and the share drawn by slots with NO visible pixel - THE HIDDEN SHARE (ATOM-8 stage 0,
// JahAtomDensityDrawn_cs.glsl); in the 'density' mode a third turns each slot's drawn triangles per visible pixel
// into the view's own table texture, which the quad colours (JahAtomDensityResolve_cs.glsl, JahAtomView_ps.glsl
// mode 5). In the probe's frame the count also marks every (slot, cluster) pair with a visible pixel, and the drawn
// job counts each object's VISIBLE clusters. The jobs run only while the view is Triangles or Density or the
// probe's frame is this one: the view Off records nothing here, never a production frame. The two header words
// (hidden, drawn) come back without a wait: a non-fenced download read at a later frame's head
// (OgreGpuVoxelGather.cpp's readout) — AtomDrawStatus::drawnHiddenTriangles and the published frame's figure.
//
// THE CUT PROBE. Scene::armAtomCutProbe arms the scene; the first view of it whose next frame draws the id pass
// TAKES the arming (atomDensityFrame) and that frame's two culls run the cut job's `cut_probe` permutation: every
// group of every surviving instance's DAG, judged by the job's own function, written with the terms it was judged
// on (JahCullCut_cs.glsl). Scene::atomCutProbe then reads the frame back — the two probe buffers, the frame's
// pixel counts, the two lists' drawn-cluster records and the request the first list was culled with — with
// SYNCHRONOUS readRequests (a measuring door's read, never a frame's), before any later frame overwrites them.
//
// NOTHING HERE IS VULKAN: Ogre's UAV buffers, an Ogre UAV texture and HlmsCompute jobs dispatched through Ogre's
// barrier solver (the id pass's own discipline for its pyramid, OgreAtomIdPass.cpp recordPyramid).
#include "EnginePrivate.h"
#include "GpuCull.h"
#include "GpuScene.h"

#include <Compositor/OgreCompositorNode.h>
#include <Compositor/Pass/OgreCompositorPass.h>
#include <Compositor/Pass/PassQuad/OgreCompositorPassQuad.h>
#include <OgrePass.h>
#include <OgreHlmsCompute.h>
#include <OgreHlmsComputeJob.h>
#include <OgreHlmsManager.h>
#include <OgreRenderSystem.h>
#include <OgreRoot.h>
#include <OgreTextureGpu.h>
#include <OgreTextureGpuManager.h>
#include <Vao/OgreAsyncTicket.h>
#include <Vao/OgreUavBufferPacked.h>
#include <Vao/OgreVaoManager.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>
#include "jahshaka/engine/Atom.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Overlay.h"

namespace jahshaka {
namespace engine {
namespace detail {

namespace {
constexpr unsigned long long kNever = ~0ull;
/// The count buffer (JahAtomDensityCount_cs.glsl's words): a header of four — [0] the slot capacity, [1] the visible-
/// cluster bitmap's bits (0 = none this frame), [2] the triangles drawn by slots with no visible pixel, [3] every
/// triangle drawn — then kSlotWords a slot: 0-15 the pixels by DAG depth, kDrawnWord the triangles the cut drew,
/// kClustersWord its drawn clusters, kVisibleWord its clusters with a visible pixel (the probe's frame), one zero.
constexpr uint32_t kCountHeader = 4u;
constexpr uint32_t kDepths = 16u;
constexpr uint32_t kSlotWords = 20u;
constexpr uint32_t kDrawnWord = 16u, kClustersWord = 17u, kVisibleWord = 18u;
constexpr uint32_t kHeaderBits = 1u, kHeaderHidden = 2u, kHeaderDrawn = 3u;
/// The density table's width: the Atom view's table layout (AtomComponent's kViewTableWidth, the shader's 1024).
constexpr uint32_t kTableWidth = 1024u;
/// A probe record is two uvec4 after a one-uvec4 header.
constexpr uint32_t kProbeHeader = 1u;
constexpr uint32_t kProbeRecordElements = 2u;
}  // namespace

struct AtomDensityState {
    Ogre::UavBufferPacked *counts = nullptr;   ///< kCountHeader + kSlotWords x capacity words
    uint32_t capacity = 0u;                    ///< slots the counts cover
    /// THE VISIBLE CLUSTERS' BITMAP (ATOM-8 stage 0): per slot the first bit of its clusters (a prefix of the slots'
    /// DAG cluster counts, `capacity` words, written in the probe's frame) and the bits, one an (instance, cluster).
    Ogre::UavBufferPacked *clusterBase = nullptr;
    Ogre::UavBufferPacked *seen = nullptr;
    uint32_t seenWords = 0u;
    /// THE HIDDEN SHARE'S READ, never waited on: the header's download, issued after the drawn job and read at a
    /// later frame's head once the device has finished it.
    Ogre::AsyncTicketPtr hiddenTicket;
    uint32_t hiddenTicketFrame = 0u;           ///< the VaoManager frame it was issued in (never polled in it)
    bool hiddenRead = false;                   ///< a read of a counted frame has landed (the view still counting)
    bool hiddenValid = false;                  ///< ...and this frame's lists recorded: the figure the status reports
    unsigned long long hiddenTriangles = 0ull, drawnTriangles = 0ull;
    Ogre::TextureGpu *table = nullptr;         ///< R32_UINT, kTableWidth x rows, UAV: the Density mode's colours
    Ogre::UavBufferPacked *probe[2] = { nullptr, nullptr };   ///< the first list's records, the late list's
    uint32_t probeCapacity = 0u;               ///< records each buffer holds
    /// THE PROBE'S CLASS BITS (ATOM-8 stage 2): two bits a cut record of each list (sky, depth slack), in uvec4s after
    /// the group records; and the probe frame's per-slot first-cluster bits (the visible bitmap's prefix, host copy).
    uint32_t probeClassWords = 0u;
    std::vector<uint32_t> clusterBaseHost;
    /// THE HZB PROBE (ATOM-6 stage 3): per slot, what each list's depth test read (JahCullTest_cs.glsl
    /// `hzbProbe`): the first list's at [slot], the disocclusion list's at [slot + slots].
    Ogre::UavBufferPacked *hzbProbe = nullptr;
    uint32_t hzbProbeSlots = 0u;
    unsigned long long frames = 0ull;          ///< the view's own frames, counted at their head
    unsigned long long countedAt = kNever;     ///< the frame whose pixels the counts hold
    unsigned long long probeAt = kNever;       ///< the frame that took the probe's arming
    unsigned width = 0u, height = 0u;          ///< the id image the count read
    bool count = false, resolve = false;       ///< this frame's work
    std::string probeError;                    ///< why the probe's frame could not record
};

namespace {
Ogre::VaoManager *vaoOf() {
    Ogre::Root *root = Ogre::Root::getSingletonPtr();
    Ogre::RenderSystem *rs = root ? root->getRenderSystem() : nullptr;
    return rs ? rs->getVaoManager() : nullptr;
}
Ogre::TextureGpuManager *texturesOf() {
    Ogre::Root *root = Ogre::Root::getSingletonPtr();
    Ogre::RenderSystem *rs = root ? root->getRenderSystem() : nullptr;
    return rs ? rs->getTextureGpuManager() : nullptr;
}
void destroyBuffer(Ogre::UavBufferPacked *&b) {
    if (b)
        if (Ogre::VaoManager *vao = vaoOf()) vao->destroyUavBuffer(b);
    b = nullptr;
}
void destroyProbe(AtomDensityState &st) {
    destroyBuffer(st.probe[0]);
    destroyBuffer(st.probe[1]);
    st.probeCapacity = 0u;
    destroyBuffer(st.hzbProbe);
    st.hzbProbeSlots = 0u;
}
Ogre::DescriptorSetUav::BufferSlot uavSlot(Ogre::UavBufferPacked *b, Ogre::ResourceAccess::ResourceAccess access) {
    Ogre::DescriptorSetUav::BufferSlot slot = Ogre::DescriptorSetUav::BufferSlot::makeEmpty();
    slot.buffer = b;
    slot.offset = 0;
    slot.sizeBytes = 0;   // to the end
    slot.access = access;
    return slot;
}
Ogre::DescriptorSetTexture2::TextureSlot texSlot(Ogre::TextureGpu *t) {
    Ogre::DescriptorSetTexture2::TextureSlot ts = Ogre::DescriptorSetTexture2::TextureSlot::makeEmpty();
    ts.texture = t;
    return ts;
}
void dispatch(Ogre::RenderSystem *rs, Ogre::HlmsCompute *hc, Ogre::HlmsComputeJob *job) {
    Ogre::ResourceTransitionArray &rt = rs->getBarrierSolver().getNewResourceTransitionsArrayTmp();
    job->analyzeBarriers(rt);
    rs->executeResourceTransition(rt);
    hc->dispatch(job, nullptr, nullptr);
}
/// `count` elements of `bytes` each out of a UAV buffer: readRequest records the download and the ticket's map()
/// waits on Ogre's own fence for it (OgreGpuCull.cpp's readUints, the documented route).
void readElements(Ogre::UavBufferPacked *b, size_t first, size_t count, size_t bytes, std::vector<uint32_t> &out) {
    out.assign(count * bytes / sizeof(uint32_t), 0u);
    if (!b || !count) return;
    Ogre::AsyncTicketPtr ticket = b->readRequest(first, count);
    std::memcpy(out.data(), ticket->map(), count * bytes);
    ticket->unmap();
}
float bitsToFloat(uint32_t u) {
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}
uint32_t floatToBits(float f) {
    uint32_t u = 0u;
    std::memcpy(&u, &f, sizeof(u));
    return u;
}
/// The instance's largest axis scale (JahLevelRuleScale's jahWorldMaxAxisScale, from the table's rows).
float maxAxisScale(const GpuInstance &e) {
    float best = 0.0f;
    for (int c = 0; c < 3; ++c) {
        const float x = e.world[0 + c], y = e.world[4 + c], z = e.world[8 + c];
        best = std::max(best, std::sqrt(x * x + y * y + z * z));
    }
    return best;
}
uint32_t meshIndexOf(const GpuInstance &e) {
    uint32_t m = 0u;
    std::memcpy(&m, &e.boundsMin[3], sizeof(m));
    return m;
}
}  // namespace

void AtomDensityStateDelete::operator()(AtomDensityState *p) const {
    if (!p) return;
    p->hiddenTicket.reset();
    destroyBuffer(p->counts);
    destroyBuffer(p->clusterBase);
    destroyBuffer(p->seen);
    destroyProbe(*p);
    if (p->table)
        if (Ogre::TextureGpuManager *tm = texturesOf()) tm->destroyTexture(p->table);
    delete p;
}

namespace {
/// THE HIDDEN SHARE'S READ, at the view's frame head: a download issued in an EARLIER frame and finished by the
/// device is read (never waited on); a frame that stops counting drops the figure, so no stale share is reported.
void harvestHidden(AtomDensityState &st, bool counting) {
    if (!counting) st.hiddenRead = st.hiddenValid = false;
    if (!st.hiddenTicket) return;
    Ogre::VaoManager *vao = vaoOf();
    if (!vao || vao->getFrameCount() == st.hiddenTicketFrame) return;   // never polled in the frame it was issued in
    JAH_TRY {
        if (!st.hiddenTicket->queryIsTransferDone()) return;
        const uint32_t *w = static_cast<const uint32_t *>(st.hiddenTicket->map());
        st.hiddenTriangles = w[kHeaderHidden];
        st.drawnTriangles = w[kHeaderDrawn];
        st.hiddenTicket->unmap();
        st.hiddenRead = counting;
    }
    catch (Ogre::Exception &) {
        st.hiddenRead = st.hiddenValid = false;
    }
    st.hiddenTicket.reset();
}
}  // namespace

bool atomHiddenReading(const std::vector<OgreView *> &views, unsigned long long &drawn, unsigned long long &hidden) {
    for (OgreView *v : views) {
        const AtomDensityState *st = v ? v->atomDensity().get() : nullptr;
        if (!st || !st->hiddenValid) continue;
        drawn = st->drawnTriangles;
        hidden = st->hiddenTriangles;
        return true;
    }
    return false;
}

Ogre::TextureGpu *atomDensityFrame(OgreView *view, OgreScene *scene, AtomView mode, bool &paint) {
    paint = false;
    if (!view || !scene) return nullptr;
    AtomDensityStatePtr &sp = view->atomDensity();
    if (!sp) sp.reset(new AtomDensityState());
    AtomDensityState &st = *sp;
    ++st.frames;
    st.count = st.resolve = false;
    const bool probe = scene->takeAtomCutProbeArm();
    const bool density = mode == AtomView::Density;
    // THE HIDDEN SHARE IS READ WITH THE VIEW ON (ATOM-8 stage 0): Triangles or Density - the owner reads it there.
    const bool hidden = density || mode == AtomView::Triangles;
    if (probe) {
        st.probeAt = st.frames;
        st.probeError.clear();
    }
    harvestHidden(st, hidden);
    if (!probe && !hidden) return nullptr;
    GpuScene &gs = scene->gpuScene();
    Ogre::VaoManager *vao = vaoOf();
    Ogre::TextureGpuManager *tm = texturesOf();
    if (!gs.live() || !vao || !tm) {
        if (probe) st.probeError = "the view's frame has no GPU scene to count";
        return nullptr;
    }
    const uint32_t cap = std::max(gs.slotCapacity(), 1u);
    JAH_TRY {
        // THE COUNTS, zeroed for this frame (the slot capacity in the header: the job's bound).
        if (!st.counts || st.capacity < cap) {
            // THE READ IN FLIGHT NAMES THE BUFFER (its creator): it goes first, as in the deleter (the stage 0 read's
            // use-after-free: a slot-capacity grow under the Triangles view freed the buffer an outstanding ticket mapped).
            st.hiddenTicket.reset();
            st.hiddenRead = st.hiddenValid = false;
            destroyBuffer(st.counts);
            destroyBuffer(st.clusterBase);
            st.counts = vao->createUavBuffer(kCountHeader + kSlotWords * size_t(cap), sizeof(uint32_t), 0, nullptr, false);
            st.clusterBase = vao->createUavBuffer(cap, sizeof(uint32_t), 0, nullptr, false);
            st.capacity = cap;
        }
        // THE HEADER ONLY (four words): the slot words and the two figures are cleared on the device before the count
        // (JahAtomDensityClear_cs.glsl) - never a per-frame upload of the whole buffer.
        uint32_t header[kCountHeader] = { st.capacity, 0u, 0u, 0u };
        // THE VISIBLE CLUSTERS (the probe's frame): one bit an (instance, cluster) - the prefix of the slots' DAG
        // cluster counts (a slot past the count holds the total: its bits are past the bitmap).
        uint32_t bits = 0u;
        if (probe) {
            std::vector<uint32_t> base(st.capacity, 0u);
            const GpuInstance *m = gs.mirrorData();
            for (uint32_t s = 0; s < st.capacity; ++s) {
                base[s] = bits;
                if (s >= gs.slotCount()) continue;
                const uint32_t mi = meshIndexOf(m[s]);
                if (mi < gs.meshEntryCount()) bits += gs.meshEntry(mi).dag[1];
            }
            st.clusterBase->upload(base.data(), 0, base.size());
            st.clusterBaseHost = base;
        }
        const uint32_t words = std::max((bits + 31u) / 32u, 1u);
        if (!st.seen || st.seenWords < words) {
            destroyBuffer(st.seen);
            st.seen = vao->createUavBuffer(words, sizeof(uint32_t), 0, nullptr, false);
            st.seenWords = words;
        }
        if (bits) {
            const std::vector<uint32_t> none(words, 0u);
            st.seen->upload(none.data(), 0, words);
        }
        header[kHeaderBits] = bits;
        st.counts->upload(header, 0, kCountHeader);
        // THE TABLE the quad binds in this frame: the Density mode's colours, and a texture of the right kind at the
        // quad's fourth unit in the probe's frame (whose mode 0 reads nothing). Kept for the view's life (16 KB at
        // 4,096 slots), regrown with the slot capacity.
        const uint32_t rows = (st.capacity + kTableWidth - 1u) / kTableWidth;
        if (st.table && st.table->getHeight() != rows) {
            tm->destroyTexture(st.table);
            st.table = nullptr;
        }
        if (!st.table) {
            st.table = tm->createTexture("jahAtomDensity/" + std::to_string(reinterpret_cast<uintptr_t>(&st)),
                                         Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::Uav,
                                         Ogre::TextureTypes::Type2D);
            st.table->setPixelFormat(Ogre::PFG_R32_UINT);
            st.table->setResolution(kTableWidth, rows);
            st.table->setNumMipmaps(1u);
            st.table->scheduleTransitionTo(Ogre::GpuResidency::Resident);
        }
        if (probe) {
            // THE PROBE'S BUFFERS: one record per group of every live slot's DAG bounds what either list can write
            // (a survivor is a live slot, judged once by one list).
            size_t records = 64u;
            const GpuInstance *m = gs.mirrorData();
            for (uint32_t s = 0; s < gs.slotCount(); ++s) {
                const uint32_t mi = meshIndexOf(m[s]);
                if (mi >= gs.meshEntryCount()) continue;
                records += floatToBits(gs.meshEntry(mi).localBoundsMin[3]);
            }
            // ...and the class bits: two a record of the larger list's budget, 128 a uvec4.
            const uint32_t recordBudget = std::max(view->atomCull().cutRecordBudget(), view->atomCullLate().cutRecordBudget());
            const uint32_t classWords = std::max((2u * recordBudget + 127u) / 128u, 1u);
            if (!st.probe[0] || st.probeCapacity < records || st.probeClassWords < classWords) {
                destroyProbe(st);
                for (int k = 0; k < 2; ++k)
                    st.probe[k] = vao->createUavBuffer(kProbeHeader + kProbeRecordElements * records + classWords,
                                                       4u * sizeof(uint32_t), 0, nullptr, false);
                st.probeCapacity = uint32_t(records);
                st.probeClassWords = classWords;
            }
            const uint32_t header[4] = { 0u, st.probeCapacity, 0u, 0u };
            const std::vector<uint32_t> noClass(size_t(st.probeClassWords) * 4u, 0u);
            for (int k = 0; k < 2; ++k) {
                st.probe[k]->upload(header, 0, 1u);
                st.probe[k]->upload(noClass.data(), kProbeHeader + kProbeRecordElements * st.probeCapacity,
                                    st.probeClassWords);
            }
            const uint32_t slots = std::max(gs.slotCount(), 1u);
            if (!st.hzbProbe || st.hzbProbeSlots < slots) {
                destroyBuffer(st.hzbProbe);
                st.hzbProbe = vao->createUavBuffer(2u * slots, 4u * sizeof(uint32_t), 0, nullptr, false);
                st.hzbProbeSlots = slots;
            }
            const std::vector<uint32_t> zeros(size_t(st.hzbProbeSlots) * 8u, 0u);
            st.hzbProbe->upload(zeros.data(), 0, 2u * st.hzbProbeSlots);
        }
    }
    catch (Ogre::Exception &e) {
        if (probe) st.probeError = "the probe's buffers could not be made: " + e.getDescription();
        return nullptr;
    }
    st.count = true;
    st.resolve = density;
    paint = probe;
    return (density || mode == AtomView::Off) ? st.table : nullptr;
}

namespace {
/// A DENSITY FRAME WHOSE TABLE WAS NOT WRITTEN PAINTS NOTHING (BUGS-1 item 6). workspacePreUpdate armed the quad with
/// the Density mode before this count ran (OgreAtomDraw.cpp); when the count or its resolve cannot record, the quad
/// would paint the table as an earlier frame left it (or a new UAV texture never written). The mode is set to 0 here
/// - the quad's values are read at its execute - and countedAt stays unset, so no figure claims the frame. Only for a
/// Density frame: a probe frame of another mode paints that mode's own table.
void densityPaintsNothing(const AtomDensityState &st, Ogre::CompositorPass *quad) {
    if (!st.resolve || !quad || quad->getType() != Ogre::PASS_QUAD) return;
    Ogre::Pass *pass = static_cast<Ogre::CompositorPassQuad *>(quad)->getPass();
    if (!pass || !pass->hasFragmentProgram()) return;
    Ogre::GpuProgramParametersSharedPtr ps = pass->getFragmentProgramParameters();
    ps->setIgnoreMissingParams(true);
    ps->setNamedConstant("atomViewParams", Ogre::Vector4(0, 0, 0, 0));
}
}  // namespace

void atomDensityRecord(OgreView *view, OgreScene *scene, Ogre::CompositorPass *quad) {
    AtomDensityState *st = view ? view->atomDensity().get() : nullptr;
    if (!st || !st->count || !scene || !quad) return;
    st->count = false;
    if (!st->counts) {
        densityPaintsNothing(*st, quad);
        return;
    }
    Ogre::Root *root = Ogre::Root::getSingletonPtr();
    Ogre::RenderSystem *rs = root ? root->getRenderSystem() : nullptr;
    Ogre::HlmsCompute *hc = root && root->getHlmsManager() ? root->getHlmsManager()->getComputeHlms() : nullptr;
    const bool jobsMissing = view->mEngine && view->mEngine->armRegistry().on(ArmId::AtomDensityJobsMissing);
    Ogre::HlmsComputeJob *countJob =
        hc && !jobsMissing ? hc->findComputeJobNoThrow("Jahshaka/AtomDensityCount") : nullptr;
    Ogre::HlmsComputeJob *resolveJob =
        hc && !jobsMissing ? hc->findComputeJobNoThrow("Jahshaka/AtomDensityResolve") : nullptr;
    Ogre::HlmsComputeJob *drawnJob =
        hc && !jobsMissing ? hc->findComputeJobNoThrow("Jahshaka/AtomDensityDrawn") : nullptr;
    Ogre::HlmsComputeJob *clearJob =
        hc && !jobsMissing ? hc->findComputeJobNoThrow("Jahshaka/AtomDensityClear") : nullptr;
    st->hiddenValid = false;   // until this frame's reduce runs (below): a frame that cannot count reports no figure
    if (!rs || !countJob || !resolveJob || !drawnJob || !clearJob) {
        if (st->probeAt == st->frames) st->probeError = "the density jobs are not staged (JahshakaCompute.material.json)";
        densityPaintsNothing(*st, quad);
        return;
    }
    Ogre::TextureGpu *ids = nullptr, *idDepth = nullptr, *finalDepth = nullptr;
    JAH_TRY {
        const Ogre::CompositorNode *node = quad->getParentNode();
        ids = node->getDefinedTexture(Ogre::IdString(kAtomIdTexture));
        idDepth = node->getDefinedTexture(Ogre::IdString(kAtomViewDepthTexture));
        finalDepth = node->getDefinedTexture(Ogre::IdString(kSceneDepthTexture));
    }
    catch (Ogre::Exception &) {
        ids = nullptr;
    }
    if (!ids || !idDepth || !finalDepth) {
        if (st->probeAt == st->frames) st->probeError = "the Atom view's node holds no id image or depth";
        densityPaintsNothing(*st, quad);
        return;
    }
    GpuScene &gs = scene->gpuScene();
    JAH_TRY {
        rs->endRenderPassDescriptor();
        clearJob->_setUavBuffer(0u, uavSlot(st->counts, Ogre::ResourceAccess::ReadWrite));
        clearJob->setNumThreadGroups((st->capacity + 63u) / 64u, 1u, 1u);
        dispatch(rs, hc, clearJob);
        countJob->setTexture(0u, texSlot(ids));
        countJob->setTexture(1u, texSlot(idDepth));
        countJob->setTexture(2u, texSlot(finalDepth));
        countJob->_setUavBuffer(0u, uavSlot(st->counts, Ogre::ResourceAccess::ReadWrite));
        countJob->_setUavBuffer(1u, uavSlot(st->clusterBase, Ogre::ResourceAccess::Read));
        countJob->_setUavBuffer(2u, uavSlot(st->seen, Ogre::ResourceAccess::ReadWrite));
        countJob->setNumThreadGroups((ids->getWidth() + 7u) / 8u, (ids->getHeight() + 7u) / 8u, 1u);
        dispatch(rs, hc, countJob);
        // THE DRAWN HALF (ATOM-8 stage 0): each list that recorded THIS frame, from its records - the dispatch its
        // own emit's (count[8..10]: a workgroup a record), so no permutation follows the record count.
        bool drawnAll = gs.instanceBuffer() && gs.meshBuffer() && gs.clusterBuffer();
        const uint32_t vaoFrame = rs->getVaoManager()->getFrameCount();
        bool drawnAny = false;   // a frame whose first list recorded nothing has no cut to account (no figure)
        for (int k = 0; k < 2 && drawnAll; ++k) {
            GpuCull &list = k ? view->atomCullLate() : view->atomCull();
            if (!list.count() || !list.cutRecords() || !list.params() || list.recordedFrame() != vaoFrame) continue;
            drawnJob->_setUavBuffer(0u, uavSlot(st->counts, Ogre::ResourceAccess::ReadWrite));
            drawnJob->_setUavBuffer(1u, uavSlot(list.params(), Ogre::ResourceAccess::Read));
            drawnJob->_setUavBuffer(2u, uavSlot(list.cutRecords(), Ogre::ResourceAccess::Read));
            drawnJob->_setUavBuffer(3u, uavSlot(list.count(), Ogre::ResourceAccess::Read));
            drawnJob->_setUavBuffer(4u, uavSlot(gs.instanceBuffer(), Ogre::ResourceAccess::Read));
            drawnJob->_setUavBuffer(5u, uavSlot(gs.meshBuffer(), Ogre::ResourceAccess::Read));
            drawnJob->_setUavBuffer(6u, uavSlot(gs.clusterBuffer(), Ogre::ResourceAccess::Read));
            drawnJob->_setUavBuffer(7u, uavSlot(st->clusterBase, Ogre::ResourceAccess::Read));
            drawnJob->_setUavBuffer(8u, uavSlot(st->seen, Ogre::ResourceAccess::Read));
            drawnJob->setIndirectDispatchBuffer(list.count(), GpuCull::kDrawnIndirectOffsetBytes);
            dispatch(rs, hc, drawnJob);
            drawnAny = true;
        }
        // THE FIGURE STAYS ONLY WHILE THE LISTS RECORD (the stage 0 read's (c)): a frame whose first list recorded
        // nothing (no cluster tables yet) has no cut to account - the status reads null, never the last frame's.
        st->hiddenValid = drawnAny && st->hiddenRead;
        if (!st->hiddenTicket && drawnAny) {
            // THE HEADER'S READ, without a fence or a flush: the frame's own submission carries the copy.
            st->hiddenTicket = st->counts->readRequest(0, kCountHeader, /*accurateTracking=*/false);
            st->hiddenTicketFrame = vaoFrame;
        }
        bool resolved = false;
        if (st->resolve && st->table) {
            resolveJob->_setUavBuffer(0u, uavSlot(st->counts, Ogre::ResourceAccess::Read));
            Ogre::DescriptorSetUav::TextureSlot t = Ogre::DescriptorSetUav::TextureSlot::makeEmpty();
            t.texture = st->table;
            t.access = Ogre::ResourceAccess::Write;
            resolveJob->_setUavTexture(1u, t);
            resolveJob->setNumThreadGroups((st->capacity + 63u) / 64u, 1u, 1u);
            dispatch(rs, hc, resolveJob);
            resolved = true;
        }
        if (st->resolve && !resolved) {
            // a Density frame whose table could not be resolved: nothing painted, no figures
            densityPaintsNothing(*st, quad);
        } else {
            st->countedAt = st->frames;
            st->width = unsigned(ids->getWidth());
            st->height = unsigned(ids->getHeight());
        }
    }
    catch (Ogre::Exception &e) {
        if (st->probeAt == st->frames) st->probeError = "the density count did not record: " + e.getDescription();
        densityPaintsNothing(*st, quad);
    }
    // The jobs' descriptor sets hold raw pointers: nothing of this view's outlives the dispatch on them.
    for (Ogre::uint8 i = 0u; i < 3u; ++i)
        countJob->setTexture(i, Ogre::DescriptorSetTexture2::TextureSlot::makeEmpty());
    for (Ogre::uint8 i = 0u; i < 3u; ++i)
        countJob->_setUavBuffer(i, Ogre::DescriptorSetUav::BufferSlot::makeEmpty());
    for (Ogre::uint8 i = 0u; i < 9u; ++i)
        drawnJob->_setUavBuffer(i, Ogre::DescriptorSetUav::BufferSlot::makeEmpty());
    drawnJob->setIndirectDispatchBuffer(0);
    clearJob->_setUavBuffer(0u, Ogre::DescriptorSetUav::BufferSlot::makeEmpty());
    resolveJob->_setUavBuffer(0u, Ogre::DescriptorSetUav::BufferSlot::makeEmpty());
    resolveJob->_setUavTexture(1u, Ogre::DescriptorSetUav::TextureSlot::makeEmpty());
}

Ogre::TextureGpu *atomDensityTable(OgreView *view) {
    const AtomDensityState *st = view ? view->atomDensity().get() : nullptr;
    return st ? st->table : nullptr;
}

Ogre::UavBufferPacked *atomCutProbeBuffer(OgreView *view, bool late) {
    const AtomDensityState *st = view ? view->atomDensity().get() : nullptr;
    if (!st || st->probeAt != st->frames) return nullptr;
    return st->probe[late ? 1 : 0];
}

Ogre::UavBufferPacked *atomCutProbeHzbBuffer(OgreView *view) {
    const AtomDensityState *st = view ? view->atomDensity().get() : nullptr;
    if (!st || st->probeAt != st->frames) return nullptr;
    return st->hzbProbe;
}

namespace {
/// The frame's per-slot pixel counts (kDepths words a slot), read back synchronously.
bool readCounts(AtomDensityState &st, std::vector<uint32_t> &counts) {
    if (!st.counts || st.countedAt != st.frames) return false;
    readElements(st.counts, 0, kCountHeader + kSlotWords * size_t(st.capacity), sizeof(uint32_t), counts);
    return true;
}
unsigned slotPixels(const std::vector<uint32_t> &counts, uint32_t slot) {
    unsigned n = 0u;
    for (uint32_t d = 0; d < kDepths; ++d) n += counts[kCountHeader + slot * kSlotWords + d];
    return n;
}
unsigned slotWord(const std::vector<uint32_t> &counts, uint32_t slot, uint32_t word) {
    return counts[kCountHeader + slot * kSlotWords + word];
}
unsigned long long level0TrianglesOf(const GpuScene &gs, uint32_t slot) {
    const uint32_t mi = meshIndexOf(gs.entry(slot));
    return mi < gs.meshEntryCount() ? gs.meshEntry(mi).counts[1] / 3u : 0ull;
}
}  // namespace

/// THE DENSITY FIGURES (AtomDrawStatus; ATOM-2): the first view of the scene whose last frame counted.
void atomDensityStatus(OgreScene *scene, const std::vector<OgreView *> &views, AtomDrawStatus &out) {
    if (!scene || scene->atomView() != AtomView::Density) return;
    const GpuScene &gs = scene->gpuScene();
    for (OgreView *v : views) {
        AtomDensityState *st = v ? v->atomDensity().get() : nullptr;
        std::vector<uint32_t> counts;
        if (!st || !readCounts(*st, counts)) continue;
        out.densityValid = true;
        const uint32_t slots = std::min(st->capacity, gs.slotCount());
        for (uint32_t s = 0; s < slots; ++s) {
            const unsigned px = slotPixels(counts, s);
            if (!px) continue;
            for (uint32_t d = 0; d < kDepths; ++d) out.densityDepthPixels[d] += slotWord(counts, s, d);
            const float tpp = float(slotWord(counts, s, kDrawnWord)) / float(px);
            const int c = tpp > 4.0f ? 2 : tpp >= 1.0f ? 1 : 0;
            out.densityClassPixels[c] += px;
            ++out.densityClassObjects[c];
            out.densityPixels += px;
            ++out.densityObjects;
        }
        return;
    }
}

bool OgreScene::armAtomCutProbe() {
    if (hostPosts()) { bool r = false; requestOnEngine([&] { r = armAtomCutProbe(); }); return r; }
    JAH_HOST_CALL("Scene::armAtomCutProbe");
    if (!atomDrawOn()) return false;
    for (OgreView *v : mEngine ? mEngine->viewsOf(this) : std::vector<OgreView *>())
        if (AtomDensityState *st = v ? v->atomDensity().get() : nullptr) st->probeAt = kNever;
    mAtomCutProbeArmed = true;
    return true;
}

void OgreScene::disarmAtomCutProbe() {
    if (hostPosts()) { requestOnEngine([&] { disarmAtomCutProbe(); }); return; }
    JAH_HOST_CALL("Scene::disarmAtomCutProbe");
    mAtomCutProbeArmed = false;
    for (OgreView *v : mEngine ? mEngine->viewsOf(this) : std::vector<OgreView *>())
        if (AtomDensityState *st = v ? v->atomDensity().get() : nullptr) st->probeAt = kNever;
}

bool OgreScene::atomCutProbe(AtomCutProbe &out) {
    if (hostPosts()) { bool r = false; requestOnEngine([&] { r = atomCutProbe(out); }); return r; }
    JAH_HOST_CALL("Scene::atomCutProbe");
    out = AtomCutProbe();
    OgreView *view = nullptr;
    AtomDensityState *st = nullptr;
    for (OgreView *v : mEngine ? mEngine->viewsOf(this) : std::vector<OgreView *>()) {
        AtomDensityState *s = v ? v->atomDensity().get() : nullptr;
        if (s && s->probeAt != kNever) {
            view = v;
            st = s;
            break;
        }
    }
    if (!st) {
        // STILL OWED while the arming waits for a frame; nothing was armed otherwise.
        out.error = mAtomCutProbeArmed ? "armed: no frame of a view with the id pass has drawn yet"
                                       : "not armed (Scene::armAtomCutProbe)";
        return !mAtomCutProbeArmed;
    }
    const unsigned long long at = st->probeAt;
    st->probeAt = kNever;   // read once
    struct Release {
        AtomDensityState *s = nullptr;
        ~Release() { destroyProbe(*s); }
    } release{ st };
    if (at != st->frames) {
        out.error = "a later frame of the view overwrote the probe's frame";
        return true;
    }
    if (!st->probeError.empty()) {
        out.error = st->probeError;
        return true;
    }
    if (!st->probe[0] || !st->probe[1]) {
        out.error = "the probe's buffers do not exist";
        return true;
    }
    JAH_TRY {
        // ---- THE REQUEST the first list was culled with, as the device holds it ----
        std::vector<uint32_t> words;
        readElements(view->atomCull().params(), 0, 1u, sizeof(GpuCullParams), words);
        GpuCullParams p;
        std::memcpy(&p, words.data(), sizeof(p));
        out.tolerance = p.lod[0];
        out.projScaleY = p.lod[1];
        out.viewportHeight = p.lod[2];
        out.orthographic = p.lod[3] > 0.5f;
        for (int i = 0; i < 3; ++i) out.eye[i] = p.eye[i];
        // ---- THE GROUPS, both lists ----
        const GpuScene &gs = gpuScene();
        std::map<uint32_t, AtomCutProbeObject> objects;
        auto objectOf = [&](uint32_t slot) -> AtomCutProbeObject & {
            auto it = objects.find(slot);
            if (it != objects.end()) return it->second;
            AtomCutProbeObject &o = objects[slot];
            o.slot = slot;
            if (slot < gs.slotCount()) {
                const GpuInstance &e = gs.entry(slot);
                o.node = nodeOfGpuKey(e.ids[0]);
                o.meshEntry = meshIndexOf(e);
                o.scale = maxAxisScale(e);
                o.level0Triangles = level0TrianglesOf(gs, slot);
            }
            return o;
        };
        const bool lateRecorded = view->chainAtomOcclusion() && view->atomFirstTested();
        for (int k = 0; k < (lateRecorded ? 2 : 1); ++k) {
            std::vector<uint32_t> head;
            readElements(st->probe[k], 0, 1u, 16u, head);
            const uint32_t n = std::min(head[0], head[1]);
            out.groupsDropped += head[2];
            std::vector<uint32_t> rec;
            readElements(st->probe[k], kProbeHeader, size_t(n) * kProbeRecordElements, 16u, rec);
            for (uint32_t r = 0; r < n; ++r) {
                const uint32_t *w = &rec[size_t(r) * 8u];
                AtomCutProbeGroup g;
                g.slot = w[0];
                g.group = w[1];
                g.depth = w[2];
                g.affordable = (w[3] & 1u) != 0u;
                g.terminal = (w[3] & 2u) != 0u;
                g.late = k == 1;
                g.error = bitsToFloat(w[4]);
                g.allowed = bitsToFloat(w[5]);
                g.distance = bitsToFloat(w[6]);
                g.radius = bitsToFloat(w[7]);
                out.groups.push_back(g);
                AtomCutProbeObject &o = objectOf(g.slot);
                ++o.groups;
                if (g.affordable) ++o.groupsAffordable;
                if (g.terminal) ++o.groupsTerminal;
            }
        }
        // ---- THE DRAWN CLUSTERS, both lists' records (a skip's slot is all ones) ----
        const std::vector<GpuCluster> &clusters = gs.clusterMirror();
        for (int k = 0; k < (lateRecorded ? 2 : 1); ++k) {
            GpuCull &list = k ? view->atomCullLate() : view->atomCull();
            if (!list.count() || !list.cutRecords()) continue;
            std::vector<uint32_t> cw;
            readElements(list.count(), 0, GpuCull::kCountElements, sizeof(uint32_t), cw);
            const uint32_t n = std::min(cw[8], list.cutRecordBudget());
            std::vector<uint32_t> rec;
            readElements(list.cutRecords(), 0, n, 16u, rec);
            for (uint32_t r = 0; r < n; ++r) {
                const uint32_t *w = &rec[size_t(r) * 4u];
                if (w[0] == 0xFFFFFFFFu || w[1] >= clusters.size()) continue;
                AtomCutProbeObject &o = objectOf(w[0]);
                const unsigned long long tris = clusters[w[1]].indexCount / 3u;
                ++o.drawnClusters;
                o.drawnTriangles += tris;
                if (k) o.drawnTrianglesLate += tris;
                o.depthTriangles[std::min(w[3], kDepths - 1u)] += tris;
            }
        }
        // ---- THE DRAWN CLUSTERS' CLASSES (ATOM-8 stage 2): visible (a pixel), sky / depth-slack kept, per object ----
        {
            std::vector<uint32_t> counts, seen;
            const bool haveCounts = readCounts(*st, counts);
            const uint32_t bits = haveCounts ? counts[kHeaderBits] : 0u;
            if (bits && st->seen) readElements(st->seen, 0, (bits + 31u) / 32u, sizeof(uint32_t), seen);
            for (int k = 0; k < (lateRecorded ? 2 : 1); ++k) {
                GpuCull &list = k ? view->atomCullLate() : view->atomCull();
                if (!list.count() || !list.cutRecords()) continue;
                std::vector<uint32_t> cw;
                readElements(list.count(), 0, GpuCull::kCountElements, sizeof(uint32_t), cw);
                const uint32_t n = std::min(cw[8], list.cutRecordBudget());
                std::vector<uint32_t> rec, cls;
                readElements(list.cutRecords(), 0, n, 16u, rec);
                readElements(st->probe[k], kProbeHeader + kProbeRecordElements * st->probeCapacity, st->probeClassWords,
                             16u, cls);
                for (uint32_t r = 0; r < n; ++r) {
                    const uint32_t *w = &rec[size_t(r) * 4u];
                    if (w[0] == 0xFFFFFFFFu || w[1] >= clusters.size() || w[0] >= gs.slotCount()) continue;
                    const unsigned long long tris = clusters[w[1]].indexCount / 3u;
                    const uint32_t bit = 2u * r;
                    const bool sky = (bit >> 5u) < cls.size() && ((cls[bit >> 5u] >> (bit & 31u)) & 1u);
                    const bool slack = (bit >> 5u) < cls.size() && ((cls[bit >> 5u] >> (bit & 31u)) & 2u);
                    bool visible = false;
                    if (!seen.empty() && w[0] < st->clusterBaseHost.size()) {
                        const uint32_t mi = meshIndexOf(gs.entry(w[0]));
                        const uint32_t dagBase = mi < gs.meshEntryCount() ? gs.meshEntry(mi).dag[0] : 0u;
                        const uint32_t b = st->clusterBaseHost[w[0]] + (w[1] - dagBase);
                        visible = b < bits && (b >> 5u) < seen.size() && ((seen[b >> 5u] >> (b & 31u)) & 1u);
                    }
                    AtomCutProbeObject &o = objectOf(w[0]);
                    if (sky) o.skyTriangles += tris;
                    if (slack) o.slackTriangles += tris;
                    if (!visible) {
                        out.unseenClusterTriangles += tris;
                        if (sky) out.unseenSkyTriangles += tris;
                        if (slack) out.unseenSlackTriangles += tris;
                    }
                }
            }
        }
        // ---- WHAT EACH LIST'S DEPTH TEST READ (ATOM-6 stage 3), for the objects already listed ----
        if (st->hzbProbe && st->hzbProbeSlots) {
            std::vector<uint32_t> hw;
            readElements(st->hzbProbe, 0, 2u * st->hzbProbeSlots, 16u, hw);
            for (auto &kv : objects) {
                const uint32_t s = kv.first;
                if (s >= st->hzbProbeSlots) continue;
                for (int k = 0; k < 2; ++k) {
                    const uint32_t *w = &hw[(size_t(s) + (k ? st->hzbProbeSlots : 0u)) * 4u];
                    AtomCutProbeHzb &h = k ? kv.second.hzbLate : kv.second.hzbFirst;
                    h.state = w[0];
                    h.mip = w[1];
                    h.nearest = bitsToFloat(w[2]);
                    h.farthest = bitsToFloat(w[3]);
                }
            }
        }
        // ---- THE FRAME'S VISIBLE PIXELS ----
        std::vector<uint32_t> counts;
        if (readCounts(*st, counts)) {
            out.width = st->width;
            out.height = st->height;
            const uint32_t slots = std::min(st->capacity, gs.slotCount());
            for (uint32_t s = 0; s < slots; ++s) {
                // THE VISIBLE CLUSTERS (ATOM-8 stage 0): every object the cut drew, its clusters with a pixel.
                if (slotWord(counts, s, kClustersWord)) objectOf(s).visibleClusters = slotWord(counts, s, kVisibleWord);
                if (!slotPixels(counts, s)) continue;
                AtomCutProbeObject &o = objectOf(s);
                for (uint32_t d = 0; d < kDepths; ++d) {
                    const unsigned px = slotWord(counts, s, d);
                    o.depthPixels[d] += px;
                    o.pixels += px;
                    out.depthPixels[d] += px;
                    out.atomPixels += px;
                }
            }
        } else {
            out.error = "the probe's frame did not count its pixels (the Atom view's quad did not run)";
        }
        out.objects.reserve(objects.size());
        for (auto &kv : objects) out.objects.push_back(kv.second);
        out.valid = out.error.empty();
        return true;
    }
    catch (Ogre::Exception &e) {
        out.error = "the probe's read failed: " + e.getDescription();
        return true;
    }
}

}  // namespace detail
}  // namespace engine
}  // namespace jahshaka

// THE ESTIMATOR CENSUS (scripts/census.py; the lead repo's SPECS/PHOTON_REBUILD_SPEC.md E1): the staged shaders this file runs, marked here because their own bytes are staged (a comment there would move the warm-up's key).
// JAH_NOT_ESTIMATE( not an estimator of light: the Atom's density and depth bookkeeping and its debug view: geometry ) covers Hlms/Jahshaka/JahAtomDensityClear_cs.glsl, Hlms/Jahshaka/JahAtomDensityCount_cs.glsl, Hlms/Jahshaka/JahAtomDensityDrawn_cs.glsl
// JAH_NOT_ESTIMATE( not an estimator of light: the Atom's density and depth bookkeeping and its debug view: geometry ) covers Hlms/Jahshaka/JahAtomDensityResolve_cs.glsl, Hlms/Jahshaka/JahAtomDepthMerge_ps.glsl, Hlms/Jahshaka/JahAtomView_ps.glsl
