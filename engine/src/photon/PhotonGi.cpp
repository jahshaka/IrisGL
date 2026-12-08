// PHOTON'S GI (photon/PhotonComponent.h) — the component's methods, moved out of
// OgreGi.cpp by ENGINE-UPGRADE-2B stage 2 (the scene keeps its glue there).
//
// Global illumination: voxel cone tracing (VCT), the VCT +
// parallax-corrected-cubemap hybrid and Photon's camera-centred cascade chain —
// the public verbs and the internals that drive Photon's own PhotonVoxelizer,
// PhotonVoxelLighting and PhotonIrradianceField (photon/voxel/) and Ogre's
// ParallaxCorrectedCubemapAuto.
// (Instant Radiosity was the fourth arm and was deleted 2026-09-15,
// PHOTON_SPEC §7 E2 (4).)
//
// THE LIVE PROGRAM DOC IS SPECS/PHOTON_SPEC.md. The realtime-GI program was
// called RAYON until 2026-09-13 and GI_SPEC.md / GI_UNIFIED_SPEC.md are its
// earlier specs: section numbers cited below still live in those files, and
// every one of them is HISTORY, not a second live design. The `gi*` identifiers
// keep their names by the rename's own mapping rule.
#include "EnginePrivate.h"
#include "FeedbackBudgetLaw.h"   // MATERIAL-SWAP-1 stage 3: the feedback's count, floors and pool
#include "FeedbackRestLaw.h"     // MATERIAL-SWAP-1 stage 4: the published band
#include "HlmsAtom.h"
#include "photon/voxel/PhotonPassBinding.h"
#include "photon/CascadeLevelBound.h"
#include "SurfaceCache.h"   // SURFACE-CACHE phase 2: giStatus copies the Component's counters
#include "photon/voxel/PhotonVoxelMaterial.h"
#include "photon/voxel/PhotonVoxelScroll.h"
#include "photon/PhotonInjectBoxes.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>

#include <OgreHlmsManager.h>
#include <OgreLight.h>
#include <OgreAsyncTextureTicket.h>
#include <OgreHlmsCompute.h>
#include <OgreHlmsAsyncCompiler.h>
#include <OgreBitwise.h>
#include <OgrePixelFormatGpuUtils.h>
#include <OgreMesh2.h>
#include <OgreSubMesh2.h>
#include <Vao/OgreAsyncTicket.h>
#include <Vao/OgreIndexBufferPacked.h>
#include <Vao/OgreUavBufferPacked.h>
#include <Vao/OgreVertexArrayObject.h>
#include "jahshaka/engine/FrameInput.h"
#include "jahshaka/engine/GiCards.h"
#include "jahshaka/engine/GiModes.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/GiVoxels.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Math.h"
#include "jahshaka/engine/Monitor.h"

namespace jahshaka { namespace engine { namespace detail {

// THE GI SIDE'S OWN SCENE-GRAPH UPDATES, COUNTED (lane D1-SCALE-FIXTURES, the owed
// "extra updateSceneGraph calls per frame during a drag" row): the frame's relight (relightAndFeedback) and the
// arm / cascade builds each update the graph themselves, on top of the frame's own
// update. Each call files a `gi.sceneGraph` monitor stage — one record
// per call, so a frame's count and cost are readable — but only INSIDE a frame: a
// call between frames would be banked into the next frame's stages and make them
// sum past its wall time. The call itself is unchanged.
static void giUpdateSceneGraph(Ogre::SceneManager *sm) {
    std::unique_ptr<monitor::Stage> st;
    if (monitor::live() && monitor::gMonitor->inFrame()) st.reset(new monitor::Stage("gi.sceneGraph"));
    sm->updateSceneGraph();
}

/// EVERY VOXELISER READS THE SCENE'S GEOMETRY ROW TABLE (ATOM P4b), and it is bound
/// IMMEDIATELY BEFORE EVERY BUILD, never once at construction.
///
/// THAT IS NOT TIDINESS, IT IS THE BUG THIS LANE ALREADY PAID FOR: `growMeshTable`
/// DESTROYS and re-creates the row buffer when the mesh table doubles (32 entries,
/// then 64...), so a pointer taken at construction is dangling the moment the 33rd
/// mesh attaches. Ogre's destroy is DELAYED, so the dispatch did not fault - it read
/// freed VRAM and hung the channel: NVRM Xid 109 CTX SWITCH TIMEOUT, device lost, on
/// the selftest's second scene. Binding per build costs one pointer store.
/// THE ONE MATERIAL STORE A CHAIN SHARES (A5b §2, decision (a)).
///
/// Every voxeliser used to `new` its own, which made a material's (pool, slot) a
/// PER-CASCADE fact — `findFreeBucketFor` fills buckets in insertion order and no two
/// cascades see the same attach set in the same order — so nothing scene-wide could
/// name a material, which is precisely what one word per instance in the GPU scene's
/// table has to do. One store also means one conversion per datablock instead of one
/// per cascade, one set of pool const buffers, one texture pool, one by-pointer alias
/// cache and one eviction.
///
/// LIFETIME: created here, before any voxeliser asks for it, and destroyed in
/// `destroyVctMaterialStore` AFTER every voxeliser is gone. Measured at the code
/// (A5b's lifetime check): the ONLY reader of `getTexturePool()` is the voxeliser's
/// own dispatch binding — no `PhotonVoxelLighting` touches it — so "outlive every voxeliser"
/// is the whole constraint.
Ogre::PhotonVoxelMaterial *PhotonComponent::vctMaterialStore() {
    if (!mVctMaterialStore && mRoot) {
        mVctMaterialStore = new Ogre::PhotonVoxelMaterial(
            Ogre::Id::generateNewId<Ogre::PhotonVoxelMaterial>(),
            mRoot->getRenderSystem()->getVaoManager(), mRoot->getCompositorManager2(),
            mRoot->getRenderSystem()->getTextureGpuManager());
    }
    return mVctMaterialStore;
}

void PhotonComponent::destroyVctMaterialStore() {
    // AFTER every voxeliser: they hold a pointer they do not own, and a dispatch that
    // outlived its pool is the hazard this shape exists to remove.
    if (!mVctMaterialStore) return;
    mVctMaterialStore->destroyTempResources();   // idempotent; a throw may have skipped it
    delete mVctMaterialStore;
    mVctMaterialStore = nullptr;
}

/// THE STORE'S TEMP RESOURCES: a 64x64 render target, a dummy camera and two (disabled)
/// workspaces under the store's own names, created once (idempotent) and destroyed with the store
/// (destroyVctMaterialStore). They used to be a per-rebuild bracket: a texture creation and
/// two workspaces inside the GI step on every re-voxelisation.
void PhotonComponent::ensureVctMaterialTemps() {
    if (Ogre::PhotonVoxelMaterial *store = vctMaterialStore()) store->initTempResources(mSceneMgr);
}

void PhotonComponent::bindGeometrySource(Ogre::PhotonVoxelizer *v) {
    // THE ROWS MUST BE ON THE DEVICE, NOT MERELY IN THE MIRROR (a row only in the mirror is read
    // as a ZERO ADDRESS: Xid 109 on the selftest's second scene). The frame's scan uploads them,
    // and prepareGiInputs flushes the rows staged since — both before any build reads them.
    if (v) v->setGeometrySource(mScene.gpuScene().geomBuffer());
}

void PhotonComponent::prepareGiInputs() {
    if (mVctCascades.empty() && !mVctVoxelizer) return;   // no arm to feed
    // A rebuild that converts materials binds the store's pool, which the conversion renders
    // into: the temps exist before the first conversion.
    ensureVctMaterialTemps();
    convertPendingMaterials();
    mScene.ensureGpuTables();
    Ogre::HlmsManager *hm = mRoot->getHlmsManager();
    Ogre::RenderSystem *rs = mRoot->getRenderSystem();
    // Rebuilt only when the mesh set changed (it flushes the rows itself first).
    mScene.gpuScene().ensurePartitions(hm, rs, Ogre::PhotonVoxelizer::kIndicesPerPartition);
    mScene.gpuScene().flushGeomRows();
}


// ---------------------------------------------------------------------------
// THE VOXEL FEED (ATOM P4b, A5b §2) - what replaced `addItem`.
//
// A voxel build used to be fed from the CPU: an `addItem` per GI item, a
// `PhotonVoxelMaterial` conversion and a bucket per sub-item, a queued instance per
// (item, octant) and a CPU-filled instance buffer uploaded per build. Now the
// GPU scene already holds every instance (transform, bounds, flags, mesh, and
// since this lane the MATERIAL WORD in ids.y), so a build is: bring that table
// current, convert whatever material it could not yet name, and let three
// compute jobs (Jahshaka/VoxelGather*) write the voxeliser's records on the
// device. Nothing per item crosses from the CPU on a rebuild.

/// Every GI-visible slot queued for conversion. A from-scratch arm calls it: the
/// store may never have seen these datablocks (GI was off, or the store is new),
/// and a slot composed while there was no store answered "none" without queueing.
void PhotonComponent::queueAllGiMaterials() {
    for (const auto *np : mScene.itemNodes()) {
        if (!np->item || !(np->item->getVisibilityFlags() & kGiGeometryBit)) continue;
        if (np->itemSlot != size_t(-1)) mVctPendingMaterialSlots.push_back(uint32_t(np->itemSlot));
    }
}

/// INSIDE THE STORE'S BRACKET: the owed refresh, then every pending slot's datablock
/// converted and its slot marked, so the next scan re-composes it with a real word.
///
/// THE REFRESH IS IN PLACE (PhotonVoxelMaterial::refreshAll): a converted datablock keeps its
/// (pool, slot) and only its row is re-written - which is what keeps every instance's
/// word valid across a material edit. A datablock whose texture CLASS changed (it
/// gained or lost a diffuse or emissive map) moves pool; only then do words change,
/// and every GI slot is re-composed.
void PhotonComponent::convertPendingMaterials() {
    Ogre::PhotonVoxelMaterial *store = vctMaterialStore();
    if (!store) return;
    // A SLOT IS RE-COMPOSED ONLY WHEN ITS WORD CHANGES. A from-scratch arm queues
    // every GI slot and a refresh re-reads every row, but a datablock that keeps its
    // (pool, slot) leaves the table exactly as it is - so a rebuild of a still scene
    // copies nothing into the GPU scene (gi.voxel_feed asserts it).
    const detail::GpuInstance *mirror = mScene.gpuScene().live() ? mScene.gpuScene().mirrorData() : nullptr;
    const auto restageIfChanged = [&](const auto &n) {
        if (n.itemSlot == size_t(-1) || !n.item || !n.item->getNumSubItems()) return;
        const Ogre::PhotonVoxelMaterial::DatablockConversionResult *r =
            store->lookupDatablock(n.item->getSubItem(0)->getDatablock());
        const uint32_t word = r ? ((r->bucketIdx << 16u) | (r->slotIdx & 0xFFFFu))
                                : detail::GpuScene::kNoMaterialWord;
        if (!mirror || n.itemSlot >= mScene.itemNodes().size() || mirror[n.itemSlot].ids[1] != word) {
            mScene.markGpuSlotDirty(n);
        }
    };
    if (mVctMaterialRefreshOwed) {
        mVctMaterialRefreshOwed = false;
        Ogre::FastArray<Ogre::HlmsDatablock *> moved;
        store->refreshAll(&moved);
        if (!moved.empty())
            for (const auto *np : mScene.itemNodes())
                if (np->item && (np->item->getVisibilityFlags() & kGiGeometryBit)) restageIfChanged(*np);
    }
    if (!mVctStaleRows.empty()) {
        // THE ROWS OF AN EDIT NO GENERATION BUMP COVERED (BUGS-1 item 3): re-written in place
        // (a converted datablock keeps its slot; one whose texture class changed moves and is
        // re-composed). A datablock the store never converted has no row to be stale.
        std::vector<MaterialId> ids;
        ids.swap(mVctStaleRows);
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        for (const auto &kv : mScene.nodeRecords()) {
            const auto &n = kv.second;
            if (!n.item || !n.item->getNumSubItems() || !std::binary_search(ids.begin(), ids.end(), n.materialRef))
                continue;
            Ogre::HlmsDatablock *db = n.item->getSubItem(0)->getDatablock();
            if (!db || !store->lookupDatablock(db)) continue;
            bool moved = false;
            store->addDatablock(db, &moved);
            if (moved) restageIfChanged(n);
        }
    }
    if (mVctPendingMaterialSlots.empty()) return;
    std::vector<uint32_t> pending;
    pending.swap(mVctPendingMaterialSlots);
    for (uint32_t slot : pending) {
        if (slot >= mScene.itemNodes().size()) continue;            // the slot died since it queued
        const auto &n = *mScene.itemNodes()[slot];
        if (!n.item || !n.item->getNumSubItems()) continue;
        Ogre::HlmsDatablock *db = n.item->getSubItem(0)->getDatablock();
        if (!db) continue;
        if (!store->lookupDatablock(db)) store->addDatablock(db);
        restageIfChanged(n);
    }
}

/// How many items carry the GI geometry channel - the existence test of the single
/// chain (an arm over no geometry is not built). A flag test per item, nothing handed to Ogre.
unsigned PhotonComponent::countGiItems() const {
    unsigned n = 0;
    for (const auto *np : mScene.itemNodes())
        if (np->item && (np->item->getVisibilityFlags() & kGiGeometryBit)) ++n;
    return n;
}

/// ONE VOXEL BUILD over the device-side feed. The caller has placed the voxeliser's
/// region and brought the scene graph current.
bool PhotonComponent::gatherAndBuild(detail::VoxelFeed &feed, Ogre::PhotonVoxelizer *voxelizer,
                               const VoxelGatherInputs &in) {
    if (!gatherFeed(feed, voxelizer, in)) return false;
    voxelizer->build(mSceneMgr);
    return true;
}

/// THE GATHER ALONE (ENGINE-UPGRADE-U5 stage 1): what gatherAndBuild does before the build - the
/// inputs prepared in a graphics region, the records written for the voxeliser's octants - so a
/// scroll's chunks (their octants are the chunks) and its census (the whole new box) gather
/// exactly as a whole build does.
bool PhotonComponent::gatherFeed(detail::VoxelFeed &feed, Ogre::PhotonVoxelizer *voxelizer,
                                 const VoxelGatherInputs &in) {
    if (!voxelizer) return false;
    if (!inComputeRegion()) {
        // A GRAPHICS-REGION BUILD (an arm build, a verb-time build): in order, so the inputs are
        // brought current first. THE TABLE, CURRENT - the transforms and flags the gather reads;
        // composing a slot whose datablock the store has not converted QUEUES it
        // (gpuMaterialWordFor), the conversion converts it, and the second compose re-composes
        // the converted slots with their words (a no-op scan otherwise).
        mScene.ensureGpuScene(/*graphIsCurrent=*/true);
        prepareGiInputs();
        mScene.ensureGpuScene(/*graphIsCurrent=*/true);
    }
    // THE COMPUTE REGION (ENGINE-UPGRADE-ASYNC-3 stage 1) composes nothing: the gather reads the
    // instance table the last frame committed (the ring, GpuScene::createTables — this frame's
    // commit takes the next copy) and the inputs the last graphics region prepared. THE RING'S
    // DEPTH COVERS IT: a copy is rewritten only by the commit `tableCopies()` frames later, after the
    // graphics fence of this frame has been waited by the ring. The assert is a TAUTOLOGY
    // (GpuScene::createTables makes exactly framesInFlight + 1 copies), kept as the ring's statement.
    // NOT ALWAYS THE LAST FRAME'S (the stage-1 read): a GRAPHICS region earlier in this frame (the
    // still frame's re-solve -> a graphics build -> ensureGpuScene) commits the table, and this
    // region then reads THIS frame's copy - in order, harmless. Running this region on a second
    // queue (debt ASYNC-4-PINGPONG, if the owner takes it) would owe both: a wait on its own
    // completion before a copy is reused, and a cover for the graphics writes of its inputs.
    else if (mScene.gpuScene().live()) {
        assert(mScene.gpuScene().tableCopies() >= mScene.gpuScene().framesInFlight() + 1u &&
               "the instance table's ring is shallower than the frames in flight + the one a frame writes");
    }
    bindGeometrySource(voxelizer);
    // THE REFUSAL HOOK (gi.voxel_resident case 5): the state a device with no buffer
    // device addresses is in for the whole scene - no geometry the voxeliser can
    // read - which must build (an empty volume) and not crash. The registered arm
    // `gi.refuseGeometry`, read per build like the cascade fault arms.
    if (mEngine && mEngine->armRegistry().on(ArmId::GiRefuseGeometry)) {
        voxelizer->setInstanceSource(nullptr, nullptr);
        feed.noteEmpty();
    } else if (!mScene.runVoxelGather(feed, voxelizer, in))
        Ogre::LogManager::getSingleton().logMessage(
            "Jahshaka GI: the voxel gather did not run (" + mError +
            ") - the volume builds empty", Ogre::LML_CRITICAL);
    return true;
}

const detail::VoxelReading &PhotonComponent::currentReading(detail::VoxelFeed *feed) {
    static const detail::VoxelReading kNone;
    if (!feed) return kNone;
    // THE LAST LANDED READING, never a request and never a wait (VOXEL-READOUT-1).
    // THE RENDER THREAD'S ALONE (ENGINE-UPGRADE-U3 stage 6, the 10-08 audit's VoxelFeed::mReading): giStatus is
    // composed at the frame's publish into the scene's snapshot (PublishedFrame::gi) and the host reads that — the
    // feed's reading is written (harvest, noteEmpty) and read (here) on the render thread only, so the race the one
    // thread hid has no second thread left. A caller that needs the newest gather's numbers renders frames until
    // cascades[i].voxelReadingGather reaches voxelGathers.
    return feed->reading();
}

/// FRAME START: every feed's finished readout is collected and an owed one is
/// requested while the frame's command buffer holds nothing (VoxelFeed::markReadoutOwed).
void PhotonComponent::serviceVoxelReadouts() {
    for (VctCascade &c : mVctCascades)
        if (c.feed) c.feed->serviceReadout();
}

/// GiToggle::Auto defers to the quality dial; Off/On pin it either way. Exists
/// so a suite can measure HDR probes and shadowed probes ONE AT A TIME instead
/// of measuring "GiQuality::High", which changes three things at once.
static bool resolveToggle(GiToggle t, bool autoValue) {
    switch (t) {
    case GiToggle::Off: return false;
    case GiToggle::On:  return true;
    case GiToggle::Auto: default: return autoValue;
    }
}

// HOW FAR A PROBE'S PARALLAX BOX MAY REACH PAST ITS OWN CELL, as a multiple of
// that cell's half-extent, before it is reported as a defect
// (GiStatus::probesExceedingCell, 2026-09-07 fix wave defect 2b).
//
// WHY IT IS NOT 1. The parallax box is a PROXY FOR THE GEOMETRY THE CUBEMAP
// CAPTURED, not a region of influence: a probe standing in a room legitimately
// sees that room's far wall, so its box legitimately reaches several cells away.
// The number that IS wrong is a box unrelated to any surface — the shrink-fit
// returning twice the room because one 1x1 averaged depth sample per face was
// meaningless. So the allowance is generous enough for "this probe can see the
// whole room" on the grids we ship (an 8-wide grid's corner probe needs ~7.5
// half-cells to reach the far wall, and the clamp keeps it inside the region
// anyway) and tight enough that a fit which escaped the room is caught.
static const float kProbeShapeCellAllowance = 8.0f;

// WHEN A PROBE IS WORTH BUILDING (buildPcc's depth rule; PHOTON-5 stage 1).
// The placement hands back one depth ratio per cube face (fork
// PccPerPixelGridPlacement::processProbeDepth): 1 = on the region's face, and
// kProbeDepthSaturation is the encoding's ceiling — "nothing within twice that
// distance", which is what a face full of sky returns. A probe is kept when at
// least kProbeFacesOfGeometry of its six faces read under the ceiling: it
// photographed geometry in two directions (a floor and a wall, a floor and the
// facade across a street). A probe that saw one direction of geometry and sky
// in the other five IS the sky, which answers wherever no probe's box does
// (SKY-FALLBACK-1). How many of the kept a tier pays for is the VRAM budget's
// question, never this rule's (the budget ranks them below).
//
// MEASURED AT THE RULE'S BASE (spikes/photon-5/stage1/BASE_RATIOS.txt): the
// ratio is ONE averaged texel per face, so a horizontal face over a floor reads
// ~1.1 whether or not a wall stands there — an open 20 m court with 3 m walls
// reads 5 faces under the ceiling, a bare 20 m floor also 5, a sealed room 6.
// The rule cannot tell a court from a bare floor and need not: a probe over a
// floor photographs the floor and the sky, which is what a reflective thing on
// that floor must reflect. What it must not do is the volume rule it replaced
// did: drop every probe with one sky-facing face (the court kept 0 of 18; a
// street, an atrium — Bistro Exterior at Low/Medium had no grid at all).
static const float kProbeDepthSaturation = 2.0f;
static const int   kProbeFacesOfGeometry = 2;

// WHAT THE SCOUT PASS CAPTURES AT (buildPcc). The placement's shrink-fit reads
// ONE 1x1 AVERAGED TEXEL per cube face — the smallest mip — so the only thing
// the scout's resolution buys is how faithfully that average represents the
// face. 32 is 1024 samples per face: enough that a wall, a column or a doorway
// is in the average, small enough that the whole scout costs a fraction of one
// real capture (a real one is 256 or 512 per face, 64x-256x the pixels).
static const Ogre::uint32 kProbeScoutResolution = 32u;

// ---- DDGI (GI_UNIFIED_SPEC.md §4 P1) constants ---------------------------

// HOW MANY PROBES A FIELD HAS, total. A power of two, because the per-axis
// counts must each be one (upstream asserts it, and the assert is compiled out
// of our release engine) and the aspect fit below splits this budget between
// the axes by handing out one doubling at a time.
//
// 8192 is upstream's own default count (32x8x32) and the number the P0 spike
// measured everything at: 14.25 MB of atlas (2.00 MB irradiance R10G10B10A2 +
// 12.25 MB depth RG32F at depthRes 12), ~5 ms of GPU work to converge once,
// ~0.8 ms/frame CHEAPER than plain VCT once bound. Deliberately NOT tiered off
// GiQuality: the quality dial already moves the voxel resolution the field is
// fed FROM, and the Photon tier table (owner option (b), 2026-09-09) decided
// against a probe-count column too — every DDGI-fed tier (Medium, High, Epic)
// gets this same fitted grid; Epic's columns are bounces and dynamic probes.
static const Ogre::uint32 kIfdTotalProbes = 8192u;

// The DEPTH probe resolution and the irradiance one. Upstream's defaults, kept
// because they are what the spike measured and because depthRes is the VRAM
// knob (86% of the atlas bytes) — moving it is a tuning decision with a
// measurement attached, not a default to drift.
static const Ogre::uint8 kIfdDepthRes  = 12u;
static const Ogre::uint8 kIfdIrradRes  = 6u;
// THE FIELD'S ESTIMATOR (PHOTON-FIELD-ROTATE-1). Ogre's field settings keep ONE ray
// per depth texel (their default: 144 rays a probe at depthRes 12) in a spherical-
// Fibonacci set rotated per integration, every texel integrating every ray (DDGI's
// estimator), and a probe's value is the MEAN of its integrations until it holds
// kIfdTargetSamples. (Upstream's per-texel rays over-read a one-voxel emissive wall
// 1.7x even at 256 rays a texel - the octahedral texels are not equal solid angle -
// and any FIXED set aliases on top: the Fibonacci set unrotated reads the same wall
// at 1.52x, integration after integration; the old kIfdRaysPerPixel = 2 paid twice
// the rays for another aliasing. gi.field_thin_wall, gi.field_alias.)
//
// THE TARGET, DERIVED FROM THE STORE THE RAYS READ: the estimator need not be more
// precise than what it integrates. The field's hardest case - a source of about one
// ray's solid angle, gi.field_thin_wall's one-voxel wall - is uncertain THROUGH THE
// STORE by the trilinear half-cell at its envelope's edge: e = 1 - ((n-1)/n)^2 =
// 0.1597 of its irradiance at n = 12 cells (a MODEL of the edge: a symmetric blur of a
// box keeps its integral; the compositing at the edge is what breaks that). K is the
// smallest count whose two-sigma error sits inside it, K = ceil((2 sigma / e)^2).
// THE CONVENTION, stated honestly: sigma is the MEASURED worst of one sample on that
// fixture - 0.389 on the GPU (gi.field_alias, which re-derives it: 24) - and 25 is
// that derivation plus one sample of margin. At the simulated 0.40 the same formula
// gives 26 (25.1 rounded up), so 25 covers sigma <= 0.399. An ordinary lit room's
// probes read 2 % (median) per sample and are converged long before K; they pay the
// K passes anyway (a per-probe variance stop is the recorded saving, F7). The cost
// is time, not frames: K whole-grid passes at the update budget after an event
// (about 8 K = 200 frames at budget 1), a pass skipping every probe already at K.
// Every event's own pass - a build's and a re-placement's included - is the first
// kIfdChangeSamples samples everywhere (unbiased, every probe valid; PHOTON-2 K2: never a
// one-sample probe); a PAUSED field (budget 0) targets one sample.
static const Ogre::uint32 kIfdTargetSamples = 25u;
// THE PER-PROBE VARIANCE STOP (ENGINE-UPGRADE-2B stage 4): the same precision e, PER PROBE. A
// probe whose estimate is already inside it pays none of the samples after: the generation job
// keeps a running second moment beside every texel's mean and stops the probe once, on every
// texel, the 95 % interval of its mean sits inside e of it (kIfdStopPrecision = the e above,
// rounded: 0.16). The interval is Student's t standard errors wide, not two: the deviation is
// itself estimated from the probe's n samples (the job's jahIfdStudentT; at n = 4 that estimate
// reads under half the truth one time in seven). K stays the target - the count that covers the worst
// probe the derivation names; a probe that reads 4 % a sample (the lit room's median, the
// instrument test_gi_field_dependency --variance) is at e after a handful. THE FEWEST SAMPLES A
// STOP MAY FOLLOW is 4 (three degrees of freedom; the t interval is 3.18 standard errors there).
// Measured against the 25-sample oracle (gi.field_variance_stop): 94.6 % of the stopped probes'
// lit texels within two sigma, at 5.2x less work than the target; a stop from 6 samples moved
// neither the coverage (94.7 %) nor the tail (the worst texel 0.23 at 4, 0.19 at 6 - one draw of
// a 2-sigma statement over 300k texels) and paid 4.0x. A texel whose mean is at or below
// kIfdStopMeanFloor has read no light and NEVER stops its probe (a small emitter its rays have not met yet reads
// exactly that way: gi.field_variance_stop_sliver; an absolute floor in stored units, not a fraction of the
// exposure - a debt line in the spec). The arm gi.fieldStopOff turns the
// stop off (the oracle: every probe to the target).
static const Ogre::uint32 kIfdStopMinSamples = 4u;
static const float kIfdStopPrecision = 0.16f;
static const float kIfdStopMeanFloor = 1e-6f;
// A LIGHT CHANGE IS INTEGRATED kPhotonBlendFrames DEEP (PHOTON-2 stage 2a): the pass that
// integrates a change gives every probe of its batch four samples of the NEW light at
// once (PhotonIrradianceField::setChangeSamples), so a probe NEVER shows a one-sample
// value — one integration's noise is 2 % median on the leak room (gi.field_alias item 5),
// four halve it, the noise the old one-sample replace put on every wall after every
// injection at the cadence the settles and the light ticks land (the owner's "dancing")
// — and none of the OLD light is kept (keep 0). MEASURED against the blend the spec named
// first (keep kPhotonBlendFrames - 1 = 3 samples of the old answer, the old light weighing
// 3 / (3 + j) after j new integrations): on photon-room's lamp step 8 -> 12 the kept
// samples' bias inflated every probe's variance estimate and the field refined for 17
// passes (frames 23-160 after the step); on photon-court's crossing its refinements ran
// to frame 58 after the stop (keep 0: 45). Four fresh samples carry no bias, and the
// variance stop (minimum 4) can end a probe in the change's own pass.
static const Ogre::uint32 kIfdKeepOnChange  = 0u;
static const Ogre::uint32 kIfdChangeSamples = kPhotonBlendFrames;

// HOW FAST A RE-CONVERGE RUNS, in "field fractions per frame" at update budget
// 1. The P0 spike's cost table is the argument for converging FAST rather than
// trickling: the incremental cost of update() at any batch size from 8 to 2048
// probes was below the noise floor (<=0.1 ms), and the whole field converges in
// about 5 ms of GPU work — next to the ~2.1 ms a SINGLE live PCC probe costs.
// So a budget-1 scene re-converges its diffuse in 8 frames (~0.6 ms/frame)
// instead of spreading a barely-measurable cost over hundreds of them and
// showing stale bounce for two seconds. Higher budgets scale it linearly, and
// the batch is rounded UP to a power of two so it always divides the field.
static const Ogre::uint32 kIfdConvergeFrames = 8u;



/// How far this probe's fitted SHAPE reaches past its own AREA (its share of
/// the probe region), as a multiple of the area's half-extent — worst axis,
/// worst side. 1.0 = exactly its own cell.
static float probeShapeCellRatio(const Ogre::CubemapProbe *p) {
    const Ogre::Aabb area = p->getArea();
    const Ogre::Aabb shape = p->getProbeShape();
    const Ogre::Vector3 c = area.mCenter, h = area.mHalfSize;
    const Ogre::Vector3 smn = shape.getMinimum(), smx = shape.getMaximum();
    float worst = 0.0f;
    for (size_t ax = 0; ax < 3u; ++ax) {
        const float half = std::max(h[ax], 1e-4f);
        worst = std::max(worst, (c[ax] - smn[ax]) / half);
        worst = std::max(worst, (smx[ax] - c[ax]) / half);
    }
    return worst;
}

// ---------------------------------------------------------------------------
// AT A RAY TIER THE PROBE GRID IS NOT BUILT (PHOTON-F12-PCC; C3 design §2.2)
// ---------------------------------------------------------------------------
// The tier's facts say its reflections are traced, and this scene traces on this
// machine: the SAME two terms the screen-probe gather is resolved from
// (`probeGatherWanted`), so a tier traces its reflections exactly where it
// traces its diffuse. There the three sources are the answer — the screen march,
// the rays (a hit lit from its card, the decode or the voxels) and the
// anisotropic cone with the sky as its escape — and a grid of photographs under
// them is 839 MB of texture and 713-799 ms of the open (Grand Showroom 2 at
// Epic, measured — GiQualityFacts::rayReflections has the breakdown).
//
// THE ONE GATE. Every grid path asks `probeGridWanted` and nothing else: the
// placement (rebuildVct and the staged machine), and the cheap paths' belts
// that refuse a hybrid with no grid. With no grid everything downstream is
// already a no-op on `mPcc` — `staleProbeGrid` marks nothing, the budget scans
// nothing, `ensureCubemapProbeSlots` is never reached (the Forward+ probe slots
// stay at the scene's default), the binding's `pcc` stays null, so
// `reflectionTexFor` hands the env slot to the authored map or the sky cube and
// the IBL mip count follows that cube.
bool PhotonComponent::probeGridByRays() const {
    if (!giQualityFacts(mGi.quality,
                        mGiDriverStereo ? GiViewProfile::Vr : GiViewProfile::Desktop)
             .rayReflections)
        return false;
    return mScene.rayTracingResolved();
}

bool PhotonComponent::probeGridWanted() const {
    return mGi.mode == GiMode::VctPccHybrid && !probeGridByRays();
}


// THE DOWN HALF, in one place: the grid a ray tier does not build is taken down
// (the binding lets go, the datablocks take their sky cube back) and the probe
// record goes with it, so giStatus reads the ray tier and not a drop verdict. A
// staged build parked on a probe stage walks on to the field. Called by the
// frame's flush for every way the rule can turn — the device answering
// `rayQueryAvailable` only once a view exists, the tier's facts.
void PhotonComponent::dropProbeGridByRays() {
    JAH_TRY {
        destroyProbeGrid();
        mProbesDropped = 0;
        mProbesOverBudget = 0;
        mProbeSlots.clear();
        mGiProbeRegion = Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO);
        if (mGiBuildStage == GiBuildStage::ProbeScout || mGiBuildStage == GiBuildStage::ProbeFit ||
            mGiBuildStage == GiBuildStage::ProbeFinish)
            mGiBuildStage = GiBuildStage::Field;
    } JAH_CATCH(mError, );
}

bool PhotonComponent::setGlobalIllumination(const GiParams &p) {
    JAH_TRY {
        switch (p.mode) {
        default:
        case GiMode::Off:
            teardownGi();
            mGi = p;
            mCascadeVoxelLod = p.cascadeVoxelLod;
            // Switching GI off is the user's own "start over": the hysteresis
            // floor forgets what used to be lit, so switching back on fits the
            // scene as it is now rather than as it was.
            noteProbeFitVolume(Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO), false);
            mScene.noteSceneTransformWrite();
            return true;

        case GiMode::Vct:
        case GiMode::VctPccHybrid:
            mGi = p;
            // THE APPLIED far-field-proxy answer (ATOM-2): the scene's request
            // met with the run-wide latch, resolved once per push and reported
            // by giStatus — never read per item, and deliberately NOT written
            // back into `mGi`, which must keep comparing equal to what the
            // document pushes or every push under the latch would rebuild.
            mCascadeVoxelLod = p.cascadeVoxelLod;
            giDeferrable([this]() { rebuildVct(); });   // ASYNC-SHADERS-1: see applyPendingGiDeferrable
            return true;
        }
    } JAH_CATCH(mError, false);
}

// THE TUNING PUSH (PHOTON_SPEC §7 E2 (8) / audit A F6). No rebuild: the per-frame
// rows below are read by the frame that follows, and none of them is geometry —
// nothing is torn down, nothing re-voxelises, and no probe is staled.
bool PhotonComponent::setGiTuning(const GiParams &p) {
    JAH_TRY {
        // THE CARD CACHE'S TWO PER-FRAME KNOBS. Written and nothing else: the
        // residency pass reads them at the head of the next frame, so a smaller
        // radius gives pages back on that frame and a bigger budget captures
        // more of the queue on it. Nothing is torn down and no card is thrown
        // back on the queue — a budget is not a change to what a card HOLDS.
        // ...AND THE ROW ITSELF. `updateSurfaceCache` builds the atlas on the
        // first frame the row is on and frees it on the first frame it is off,
        // so a toggle needs nothing from the GI configuration push — putting it
        // there would tear down and re-voxelise the whole cascade chain to
        // allocate a texture the next frame allocates anyway.
        mGi.cards                = p.cards;
        mGi.cardBudgetTexels     = p.cardBudgetTexels;
        // THE RAY MARCH IS NOT A CONSTANT — it is read by the light INJECTION, so
        // moving it changes nothing at all until something else happens to
        // re-inject, and this file's own header calls a silently ignored slider
        // the worse outcome. So a change re-injects, on the spot, over the voxels
        // that are already there: no teardown, no re-voxelisation, 0.1-0.3 ms per
        // cascade (S1 §3). The other two ARE constants and are already live in
        // the line above.
        return true;
    } JAH_CATCH(mError, false);
}

// THE ONE GI SCHEDULER (ENGINE-UPGRADE-1 U0 3c) — what decides WHEN this scene's GI RE-SOLVES. It was the mirror's
// debounce; it is the engine's own, run by the drain once per record that carries the scene's GI (an environment frame),
// over facts the engine holds itself — the geometry term (giGeometryKey), the material generation — and the few only the
// document knows, carried by the record (world.refreshGi()'s serial, a material hover preview, a mobility flip).
//
// THE RULES (PHOTON-7 stage 4: a LIGHT is no longer the scheduler's - a lamp's old and new spheres are the changed-region
// list's, and the writer point re-injects their direct term as a delta while the feedback converges the bounces; no
// light cadence, no moving lamp's cadence and no owed at-rest tick exist):
//  * a configuration PUSH answers everything: the state restarts from it;
//  * a geometry or material change ARMS a pending re-solve until it has held still for kStableFrames, then ONE re-solve
//    (Settle: the dirty path's marks, the probe grid's staleness); a hover preview is no change;
//  * a mobility FLIP's geometry move is adopted, never armed (no flip moves a voxel: PHOTON-7 stage 8A);
//  * world.refreshGi() re-solves at once;
//  * a paused budget (updateBudget 0) follows nothing and keeps what it owes for the un-pause.
void PhotonComponent::plan(const FrameInputScene &part, bool pushed) {
    GiPlan &g = mGiPlan;
    g.frame = giWriterFrame();
    const bool vctLike = mGi.mode == GiMode::Vct || mGi.mode == GiMode::VctPccHybrid;
    const unsigned long long serial = part.giRefreshSerial ? *part.giRefreshSerial : g.refreshSerialSeen;
    const auto geometryNow = [&]() -> unsigned long long { return vctLike ? giGeometryKey() : 0ull; };
    const auto materialNow = [&]() -> unsigned long long {
        return part.materialPreview ? g.materialSig : mGiMaterialGeneration;
    };
    if (!g.pushed || pushed) {
        g.pushed = true;
        g.geometrySig = geometryNow();
        g.materialSig = materialNow();
        g.pendingRefresh = false;
        g.stableFrames = 0;
        g.refreshSerialSeen = serial;
        g.mobilityFlipped = false;
        ++g.pushes;
        return;
    }
    if (mGi.mode == GiMode::Off) return;
    const bool live = mGi.updateBudget > 0;
    const unsigned long long geomSig = geometryNow();
    const unsigned long long matSig = materialNow();
    const bool sigChanged = vctLike && geomSig != g.geometrySig;
    const bool explicitRefresh = serial != g.refreshSerialSeen;
    const bool matChanged = matSig != g.materialSig;
    if (matChanged && live) {
        g.materialSig = matSig;
        g.pendingRefresh = true;
        g.stableFrames = 0;
    }
    const bool flipped = g.mobilityFlipped;
    g.mobilityFlipped = false;              // per environment frame, like the mirror's flag it replaced
    if (sigChanged && flipped) {
        if (live) g.geometrySig = geomSig;
    } else if (sigChanged) {
        if (live) {
            g.geometrySig = geomSig;
            g.pendingRefresh = true;
            g.stableFrames = 0;
        }
    } else if (g.pendingRefresh && !matChanged) {
        ++g.stableFrames;
    }
    // A re-solve answers the geometry and the material it saw.
    const auto answered = [&]() {
        if (vctLike) g.geometrySig = giGeometryKey();
        g.materialSig = materialNow();
    };
    if (explicitRefresh) {
        g.refreshSerialSeen = serial;
        g.pendingRefresh = false;
        g.stableFrames = 0;
        refreshGlobalIllumination(GiRefreshReason::Explicit);
        ++g.resolves;
        answered();
    } else if (g.pendingRefresh && g.stableFrames >= GiPlan::kStableFrames) {
        g.pendingRefresh = false;
        g.stableFrames = 0;
        refreshGlobalIllumination(GiRefreshReason::Settle);   // the cheapest correct step, never a drained stage
        ++g.resolves;
        answered();
    }
}

void PhotonComponent::refreshGlobalIllumination(GiRefreshReason reason) {
    JAH_TRY {
        // THE HOST ASKED, EXPLICITLY. Recorded before the arm runs so that
        // whatever it does carries `Refresh` as its reason rather than whatever
        // staled the grid last. Read only by the render-loop monitor and by
        // giStatus.
        mLastStaleReason = GiStaleReason::Refresh;
        if (mGi.mode == GiMode::Vct || mGi.mode == GiMode::VctPccHybrid) {
            // THE PER-CASCADE DIRTY PATH FIRST (G1). Both refuse in exactly the cases the from-scratch rule
            // exists for, and rebuildVct is what happens then — so these lines
            // can only make a refresh cheaper, never wrong.
            //
            // THE DECISION IS THE ENGINE'S, not the host's, and deliberately:
            // only the engine knows whether a chain is live, which cascade can
            // see which edit, and whether anything geometric moved at all. A
            // host that asks for a refresh gets the cheapest correct answer on
            // every arm, so the Player, the previews and a script get it too.
            //
            // AND AN EXPLICIT REFRESH CAN BE DEFERRED TOO — correcting what this
            // comment and BOOTVOX-1's commit message both said (the lead's
            // fix-round item 2). When there is no chain to mark, the answer is
            // `rebuildVct`, which waits for a voxel input that is still
            // streaming exactly as the automatic flush does: the refresh then
            // lands on the frame those pixels arrive (bounded by
            // `kGiVoxelTextureWaitFrames` deferrals), through the `mGiCachesDirty`
            // flag the wait re-arms. That is the right answer and not a
            // concession: a refresh that voxelised without the albedo would be
            // the double build BOOTVOX-1 removed, asked for by hand. A refresh
            // over a LIVE chain (the common case) is never deferred — it marks
            // cascades or re-injects, and touches none of this.
            // AN EXPLICIT REFRESH FINISHES A STAGED BUILD FIRST (OPEN_COVER_SPEC
            // §2 A). The host asking by hand — `world.refreshGi()`, a quality
            // change, and every suite that asserts on the frame after it — is
            // promised the whole answer, and a half-placed probe grid is not
            // one.
            //
            // A SETTLE IS NOT THAT ASK (fix round item 4). The mirror also
            // arrives here when a drag stopped moving, and draining the machine
            // there lands every remaining stage in ONE driver frame — the whole
            // block back, ~700 ms on Grand Showroom 2, for a gesture that ended
            // inside the streaming window. A settle over a staged build marks
            // what it can and lets the stages keep their own pace.
            giDeferrable([this, reason]() {   // ASYNC-SHADERS-1: see applyPendingGiDeferrable
                if (reason == GiRefreshReason::Explicit)
                    while (mGiBuildStage != GiBuildStage::Idle) stepStagedGiBuild();
                if (mVctCascades.empty() || !refreshCascadesFast(reason == GiRefreshReason::Explicit)) rebuildVct();
            });
        }
    } JAH_CATCH(mError, );
}

// THE ONE WRITER (PHOTON-WRITER-1; render audit F3/F13). Every write to a voxel volume's DIRECT light in this engine is
// this function: the from-scratch arm's closing injection, a cascade rebuild's, a scroll commit's delta and its inner
// cascades', and a lamp's (or the sun's) delta at the writer point (relightAndFeedback). What an injection IS therefore
// has one definition - `PhotonVoxelLighting::update` with the scene's own lights and ray march - and no path can hand a
// volume a different answer from another (DRAG-1: the flicker was two writers with two answers alternating on cascade 0).
// The BOUNCES are not an injection's (PHOTON-7 stage 4): the feedback converges them, a pass a frame over the active bricks.
//
// THE LATCH. A volume is injected at most once per writer frame. The second
// injection of one cascade in one frame was always one of two things: WASTED
// (an injection over voxels a rebuild is about to replace in the same frame) or a
// symptom of two paths not knowing about each other (F3's residue). So it is
// refused here, counted, and every caller that can meet a refusal keeps its
// work OWED rather than dropped: the scheduler leaves a latched cascade's
// rebuild pending, and a lamp's delta waits for the next frame. A refusal is not asserted in Debug on purpose: Debug is
// the daily driver, and an owed injection one frame late is a correct picture
// one frame late, whereas an abort is not a picture at all; `gi.one_writer`
// asserts the counter stays 0 on a drag + settle.
unsigned long long PhotonComponent::giWriterFrame() const {
    return (unsigned long long)mRoot->getNextFrameNumber();
}

bool PhotonComponent::injectedThisFrame(size_t i) const {
    const unsigned long long frame = giWriterFrame();
    return i < mVctCascades.size() && mVctCascades[i].injectedFrame == frame;
}

// THE INJECTION'S PARTS AS ROWS (PHOTON-7 stage 1, the split rows): a light tick of cascade N is
// `vct.inject.directN` (the injection dispatch: every lamp's and the sun's march), `vct.inject.mipsN`
// (the directional levels and the mip chains after it), `vct.inject.skyN` (the sky pass) and
// `vct.inject.bounceN` (the bounce passes, each with its own levels) - nested in whatever row holds the
// injection (vct.cascadeN, vct.light.settle, ...). The names are compile-time constants per cascade
// index for the reason the rows above them give (nothing is constructed while the monitor is off).
static const char *const kInjectRowNames[4][8] = {
    { "vct.inject.direct0", "vct.inject.direct1", "vct.inject.direct2", "vct.inject.direct3",
      "vct.inject.direct4", "vct.inject.direct5", "vct.inject.direct6", "vct.inject.direct7" },
    { "vct.inject.mips0", "vct.inject.mips1", "vct.inject.mips2", "vct.inject.mips3",
      "vct.inject.mips4", "vct.inject.mips5", "vct.inject.mips6", "vct.inject.mips7" },
    { "vct.inject.sky0", "vct.inject.sky1", "vct.inject.sky2", "vct.inject.sky3",
      "vct.inject.sky4", "vct.inject.sky5", "vct.inject.sky6", "vct.inject.sky7" },
    { "vct.inject.bounce0", "vct.inject.bounce1", "vct.inject.bounce2", "vct.inject.bounce3",
      "vct.inject.bounce4", "vct.inject.bounce5", "vct.inject.bounce6", "vct.inject.bounce7" } };

namespace {
/// The listener PhotonVoxelLighting::update names its parts to: one CacheScope per part, filed as it closes.
struct InjectionRows final : Ogre::PhotonVoxelLighting::PhaseListener {
    Ogre::RenderSystem *rs = nullptr;
    size_t cascade = 0;
    std::optional<monitor::CacheScope> row;
    void phaseBegin(Ogre::PhotonVoxelLighting::Phase phase) override {
        row.reset();
        row.emplace(CacheKind::Gi, WorkReason::Light, (unsigned long long)cascade,
                    kInjectRowNames[size_t(phase)][std::min(cascade, size_t(7))], rs);
    }
    void phaseEnd() override { row.reset(); }
};
}   // namespace

// THE COMMIT'S SHADER IS ASYNCHRONOUS ONLY WHERE THE SCENE IS (PHOTON-7 stage 2's read D3): the delta injection's permutation
// goes to the background compiler in a scene whose views compile in the background (View::setAsyncShaders) with the
// compiler running - giDeferrable's rule - and a commit waits a frame for it only on a frame that may put work off: on one
// that owes the whole picture the fork answers ready (commitLightReady's requestAsync) and the dispatch joins the build in
// flight (SHADER-SYSTEM-1 7a R2 (c): the pace meets compute in the fork's one place). Everywhere else the commit compiles in
// its own frame, so when a commit lands is a function of the frames, never of a compile's wall time.
bool PhotonComponent::commitShaderAsync() const { return mScene.computeOnService(); }   // the fork decides by the pace

// THE CELLS INJECTED UNJUDGED (VctCascade::markOwed) in the cascade's present placement, 4-aligned (the injection's
// groups); false where none of them is inside it.
bool PhotonComponent::markOwedCells(const VctCascade &c, std::array<int, 6> &out) {
    const float cell = c.cell();
    if (!c.markOwed || !(cell > 0.0f)) return false;
    const int res = int(c.resolution);
    const Ogre::Vector3 corner = c.centre - Ogre::Vector3(c.halfSize);
    for (int a = 0; a < 3; ++a) {
        const int l = std::max(0, int(std::floor((c.markOwedBox.getMinimum()[a] - corner[a]) / cell + 0.5f)));
        const int h = std::min(res, int(std::floor((c.markOwedBox.getMaximum()[a] - corner[a]) / cell + 0.5f)));
        if (h <= l) return false;
        out[size_t(a)] = l / 4 * 4;
        out[size_t(a) + 3u] = std::min(res, (h + 3) / 4 * 4);
    }
    return true;
}

bool PhotonComponent::injectCascade(size_t i, const Ogre::PhotonCommitLight *commit) {
    Ogre::PhotonVoxelLighting *lighting = i < mVctCascades.size() ? mVctCascades[i].lighting : nullptr;
    if (!lighting) return false;
    VctCascade &c = mVctCascades[i];
    unsigned long long &stamp = c.injectedFrame;
    const unsigned long long frame = giWriterFrame();
    if (stamp == frame) {
        ++mGiInjectionRefusals;
        if (mGiInjectionRefusals == 1u)
            Ogre::LogManager::getSingleton().logMessage(
                "Jahshaka GI: the one-writer latch refused a second injection of cascade " +
                std::to_string(i) + " in one frame (left owed; GiStatus::chainInjectionRefusals)");
        return false;
    }
    // THE BOUNCES ARE THE FEEDBACK'S (PHOTON-7 stage 4): bounces off is THE DIRECT STORE ALONE (BOUNCES-ZERO-1) - no
    // pass ever runs, so no surface re-emits the sky or another surface.
    lighting->setFeedbackOn(mGi.bounces);
    // THE CACHE RAYS (PHOTON-7 stage 10, 10-1): the bounce's rays a side, the world shell they read to and THIS cascade's
    // level bound (GATHER-TRUTH-1 stage 6: the voxelised level against the traced level 0; CascadeLevelBound.h)
    {
        unsigned bounceRays =
            giQualityFacts(mGi.quality, mGiDriverStereo ? GiViewProfile::Vr : GiViewProfile::Desktop).voxelBounceRays;
        if (mEngine && mEngine->armRegistry().on(ArmId::GiTruthRays))   // THE TRUTH DOOR (gi.card_truth): the estimators' high-sample limit
            bounceRays = unsigned(std::max(1.0, mEngine->armRegistry().value(ArmId::GiTruthRays)));
        lighting->setCacheRays(rayLastShellMetres(), bounceRays, detail::cascadeLevelBound(c.cell(), mCascadeVoxelLod));
    }
    // THE SIDES' GATHER BY TLAS RAYS (PHOTON-7 stage 10, 10-2b): the ray tier traces a pass's listed bricks first; the
    // cascade's place in the hit set's chain is found from the lighting (PhotonComponent::volumes' order, innermost first)
    lighting->setSideTracer([this](const Ogre::PhotonVoxelSideTrace &t) {
        unsigned index = 0u, k = 0u;
        bool found = false;
        for (const VctCascade &c : mVctCascades) {
            if (!c.lighting || !c.built) continue;
            if (c.lighting == t.lighting) { index = k; found = true; break; }
            ++k;
        }
        return found ? mScene.gatherVoxelSides(t, index) : 0;
    });
    lighting->setLightFrame(frame);
    // THE HIDDEN HALVES JUDGED BEFORE THE LIGHT (GATHER-TRUTH-1 stage 1, the lead's ruling F1): the mark is a function of
    // the geometry, and every write of a voxel's geometry (a whole build, a scroll's entering slab, a region) leaves it
    // UNJUDGED (PhotonVoxelizerSourceBase::kHalfMarkUnjudged) - so the judge (the mark's one writer, rq_voxel_sides.comp)
    // runs here, over this injection's own cells, before the injection reads the mark: no half's light ever depends on how
    // far the feedback's cursor has got (gi.scroll_slab's walk = teleport). Judged voxels are left as they are (the judge
    // traces only the unjudged ones). THE NOT-READY CASE: a judge that does not trace (the ray tier waits) leaves those
    // voxels unjudged, so this injection gives them NO light (LightInjection_piece_cs.any: an unjudged voxel's halves
    // (0, 0, 0, 0)) and its cells are OWED (markOwed): carried into the next injection of this cascade, which judges them
    // first - and injected by relightAndFeedback the frame no other injection comes.
    const Ogre::PhotonCommitLight *light = commit;
    Ogre::PhotonCommitLight carried;
    {
        const int res = int(c.resolution);
        const float cell = c.cell();
        const Ogre::Vector3 corner = c.centre - Ogre::Vector3(c.halfSize);
        const bool whole = !commit || commit->numInjectBoxes == 0u;
        std::vector<std::array<int, 6>> boxes;
        if (!whole)
            for (Ogre::uint32 b = 0; b < commit->numInjectBoxes; ++b)
                boxes.push_back({ int(commit->injectLo[b][0]), int(commit->injectLo[b][1]), int(commit->injectLo[b][2]),
                                  int(commit->injectHi[b][0]), int(commit->injectHi[b][1]), int(commit->injectHi[b][2]) });
        std::array<int, 6> owed{};
        const bool owedIn = markOwedCells(c, owed);
        if (owedIn) boxes.push_back(owed);
        if (owedIn && !whole) {   // (the owed cells ride this delta)
            detail::foldInjectBoxes(boxes, Ogre::PhotonCommitLight::kMaxInjectBoxes);
            carried = *commit;
            carried.numInjectBoxes = 0u;
            for (const auto &b : boxes) {
                const Ogre::uint32 k = carried.numInjectBoxes++;
                for (int a = 0; a < 3; ++a) {
                    carried.injectLo[k][a] = Ogre::uint32(b[size_t(a)]);
                    carried.injectHi[k][a] = Ogre::uint32(b[size_t(a) + 3u]);
                }
            }
            light = &carried;
        }
        Ogre::uint32 lo[3] = { Ogre::uint32(res), Ogre::uint32(res), Ogre::uint32(res) }, hi[3] = { 0u, 0u, 0u };
        if (whole) {
            lo[0] = lo[1] = lo[2] = 0u;
            hi[0] = hi[1] = hi[2] = Ogre::uint32(res);
        } else {
            for (const auto &b : boxes)
                for (int a = 0; a < 3; ++a) {
                    lo[a] = std::min(lo[a], Ogre::uint32(std::max(0, b[size_t(a)])));
                    hi[a] = std::max(hi[a], Ogre::uint32(std::max(0, b[size_t(a) + 3u])));
                }
        }
        if (hi[0] > lo[0] && hi[1] > lo[1] && hi[2] > lo[2]) {
            if (lighting->judgeHalfMarks(lo, hi) == 1) {
                if (c.markOwed) ++c.markLandings;   // (the owed cells' light lands now: giLightingSerial)
                c.markOwed = false;
            } else {
                const Ogre::Aabb w = Ogre::Aabb::newFromExtents(
                    corner + Ogre::Vector3(float(lo[0]), float(lo[1]), float(lo[2])) * cell,
                    corner + Ogre::Vector3(float(hi[0]), float(hi[1]), float(hi[2])) * cell);
                if (c.markOwed) c.markOwedBox.merge(w);
                else c.markOwedBox = w;
                c.markOwed = true;
            }
        }
    }
    // A WHOLE INJECTION (a first build, a jump, a new placement) WRITES THE TOTAL FROM ITS DIRECT TERM: the volume's
    // light starts there and every brick resumes the feedback; a DELTA keeps what the feedback built (setCommitLight).
    if (!commit) lighting->resetBrickState();
    lighting->setCommitLight(light);
    {
        InjectionRows rows;
        rows.rs = mRoot->getRenderSystem();
        rows.cascade = i;
        lighting->setPhaseListener(&rows);
        struct Unhook {
            Ogre::PhotonVoxelLighting *l = nullptr;
            ~Unhook() { if (l) l->setPhaseListener(nullptr); }
        } unhook{ lighting };
        lighting->update(mSceneMgr);
    }
    stamp = frame;
    // (a whole volume's injection - whole, or a delta with no boxes - read every lamp as it stands)
    if (!commit || commit->numInjectBoxes == 0u) c.injectedWholeFrame = frame;
    if (!commit) c.wholeInjectedFrame = frame;   // every voxel new: every card's indirect (updateSurfaceCacheFrame)
    // THE FEEDBACK OWES THIS FRAME A PASS: the bricks whose direct term changed resume (the mask's word 0), and after a
    // whole injection every brick does.
    if (mGi.bounces) {
        c.fbActivatedFrame = frame;
        if (!commit) c.fbForce = true;
    }
    if (mGiInjectionCountFrame != frame) {
        mGiInjectionCountFrame = frame;
        mGiInjectionsThisFrame = 0;
    }
    mGiInjectionsPeak = std::max(mGiInjectionsPeak, ++mGiInjectionsThisFrame);
    // where its light changed (PHOTON-7 stage 3) - a lamp's relight is the Lamp region its spheres already are
    if (!mInjectingRelight) listInjectionRegion(i, light);
    // THE DELTA'S SHADER, ASKED FOR AT THE CASCADE'S FIRST INJECTION (ASYNC-SHADERS-1): the delta injection's
    // permutation goes to the background compiler long before a walk's first commit or a lamp's delta needs it (a commit
    // that finds it still building waits a frame: recordCascades). Once per cascade.
    if (!commit && !c.commitShaderAsked && commitShaderAsync()) {
        lighting->commitLightReady();
        c.commitShaderAsked = true;
    }
    return true;
}

void PhotonComponent::listInjectionRegion(size_t i, const Ogre::PhotonCommitLight *commit) {
    VctCascade &c = mVctCascades[i];
    const Ogre::Aabb box(c.centre, Ogre::Vector3(c.halfSize));
    const uint32_t bit = i < 32u ? 1u << i : 0u;
    if (commit && commit->delta) {
        // A COMMIT'S DELTA: the cells its direct was computed over, in the new placement's cells - the changed direct
        // set lies in them, the rest kept every bit (gi.scroll_slab G). None = the whole box.
        const Ogre::uint32 n = std::min(commit->numInjectBoxes, Ogre::PhotonCommitLight::kMaxInjectBoxes);
        if (n) {
            const Ogre::Vector3 corner = box.getMinimum();
            const float cell = c.cell();
            for (Ogre::uint32 b = 0; b < n; ++b) {
                const Ogre::Vector3 lo(corner.x + cell * float(commit->injectLo[b][0]), corner.y + cell * float(commit->injectLo[b][1]),
                                       corner.z + cell * float(commit->injectLo[b][2]));
                const Ogre::Vector3 hi(corner.x + cell * float(commit->injectHi[b][0]), corner.y + cell * float(commit->injectHi[b][1]),
                                       corner.z + cell * float(commit->injectHi[b][2]));
                appendRegion(GiRegionKind::Slab, Ogre::Aabb::newFromExtents(lo, hi), bit);
            }
        } else {
            appendRegion(GiRegionKind::Slab, box, bit);
        }
    } else if (!c.regionListed || c.regionPlacement != c.centre) {
        appendRegion(GiRegionKind::Slab, box, bit);   // the whole box at a new placement
    }
    c.regionListed = true;
    c.regionPlacement = c.centre;
}

// THE WHOLE RELIGHT, ASKED FOR (Scene::refreshGiLighting; an explicit refresh with nothing geometric to mark): every
// cascade's direct term re-injected as a DELTA over its whole volume at the next writer point (a voxel whose direct did not
// change keeps every bit) and every brick resumed by the feedback - the store converges to the fixed point of the scene's
// current inputs, whatever it held. PHOTON-7 stage 4: there is no light tick any more (the whole chain re-solved from its
// direct terms, outermost first, on a cadence) - a lamp is the changed-region list's, relit over its spheres.
bool PhotonComponent::refreshGiLighting() {
    JAH_TRY {
        if (!mVctLighting || !mVctVoxelizer || mVctCascades.empty()) return false;
        mGiRelightAllOwed = true;
        return true;
    } JAH_CATCH(mError, false);
}

GiStatus PhotonComponent::giStatus() const {
    GiStatus st;
    st.mode = mGi.mode;
    st.updateBudget = mGi.updateBudget;   // (0 = paused: the route judgement's word, GiStatus.h)
    // SSAO-DOUBLE-1: the chain's refusal, from the one rule OgreView::chainDesc reads.
    st.ssaoSuppressed = mScene.ssaoRefused();
    if (st.ssaoSuppressed) st.ssaoSuppressedReason = ssaoSuppressedReason();
    // THE SURFACE CACHE (SURFACE-CACHE phase 2) — outside the try, because it
    // touches no Ogre object of its own: it copies counters the Component holds
    // and leaves the struct's zeroed defaults when there is no cache, which is
    // every scene with the card row off.
    if (mSurfaceCache) mSurfaceCache->fillStatus(st.cards);
    mScene.voxelSideCounts(st.voxelSides);   // (10-2b: the ray tier's counts; zero elsewhere)
    for (const VctCascade &c : mVctCascades)
        if (c.lighting) {
        }
    // THE CHANGED-REGION LIST as it last closed (PHOTON-7 stage 3): counters the component holds, no Ogre object.
    st.regionFrame = mRegionsClosed.frame;
    st.regionCount = unsigned(mRegionsClosed.regions.size());
    for (const GiChangedRegion &r : mRegionsClosed.regions)
        if (unsigned(r.kind) < kGiRegionKindCount) ++st.regionsByKind[unsigned(r.kind)];
    st.regionOverflow = mRegionsClosed.overflow;
    st.regionRestart = mRegionsClosed.restart;
    st.regionMerges = mRegionsClosed.merges;
    st.regionCloses = mRegionCloses;
    st.regionClosesListing = mRegionClosesListing;
    JAH_TRY {
        if (mPcc) st.probeCount = int(mPcc->getProbes().size());
        // "Bound" means THIS scene's passes sample the arm (SceneGiBinding): a
        // finished arm is bound whenever the scene is drawn, whatever else draws.
        // Read through the REGISTRY — the lookup every pass makes — so "bound"
        // says what a pass of this scene will actually bind, and a scene whose
        // record never reached the registry (or was unregistered) reads false.
        const SceneGiBinding *passBinds = sceneGiBindingOf(mSceneMgr);
        st.pccBound = mPcc && passBinds && passBinds->pcc == mPcc;
        st.vctBound = mVctLighting && passBinds && passBinds->vct == mVctLighting;
        const auto toV = [](const Ogre::Vector3 &v) { return Vec3(v.x, v.y, v.z); };
        st.boundsMin      = toV(mGiLitVolume.getMinimum());
        st.boundsMax      = toV(mGiLitVolume.getMaximum());
        // METRES PER VOXEL — of the volume that was actually built (audit B9).
        // Under a cascade chain the lit volume is the OUTERMOST cascade's box
        // and its resolution is that cascade's, which is not the tier's: at
        // High the outer cascade is 64^3 over 120 m, so dividing by the tier's
        // 128 reported 0.94 m for a 1.875 m voxel.
        st.voxelMetres    = !mVctCascades.empty() ? mVctCascades.back().cell() : 0.0f;
        st.probeRegionMin = toV(mGiProbeRegion.getMinimum());
        st.probeRegionMax = toV(mGiProbeRegion.getMaximum());
        if (probeGridWanted()) {
            st.probeFitMin = toV(mProbeFitVolume.getMinimum());
            st.probeFitMax = toV(mProbeFitVolume.getMaximum());
        }
        // RESOLVED, not requested: both default to GiToggle::Auto, and the
        // shadow half additionally falls back when there is no shadow node.
        st.probeCaptureSize   = mPcc ? mPccCaptureSize : 0;
        // The depth rule's verdict (buildPcc). Reported in EVERY mode so a
        // caller can tell "no grid because every candidate probe saw nothing"
        // from "no grid because the mode does not build one".
        st.probesDropped      = mProbesDropped;
        // THE PROBE GRID'S BUDGET (PCC-BUDGET-1), where a grid is placed.
        if (probeGridWanted()) {
            const GiQualityFacts facts = giQualityFacts(mGi.quality);
            st.probeGridBudgetBytes  = facts.probeGridBudgetBytes;
            st.probeGridBudgetProbes = mPccProbeRes
                ? int(giProbeGridBudgetCount(facts.probeGridBudgetBytes, mPccProbeRes, mPccHdr,
                                             probeShadowBytes()))
                : 0;
            st.probeGridBytes = mPcc && mPccProbeRes
                ? giProbeGridBytes(mPccProbeRes, mPccHdr, probeShadowBytes(),
                                   unsigned(mPcc->getProbes().size()))
                : 0ull;
            st.probesOverBudget = mProbesOverBudget;
        }
        st.probeGridByRays    = mGi.mode == GiMode::VctPccHybrid && probeGridByRays();
        st.probePlacements    = mProbePlacements;
        st.probeReplacements  = mProbeReplacements;
        st.probeCapturesTotal = mProbeCapturesTotal;
        st.probeHdr     = mPcc && mPccHdr;
        st.probeShadows = mPcc && mPccShadowed;
        // RESOLVED, like the two above: the request is clamped to the probes
        // that exist, and it is only ACTED ON once a view has pushed a tracked
        // camera position (updateGiTracking), so this reads 0 for the frame
        // between the rebuild and the first tracking update.
        st.probeUpdatesPerFrame = mPcc ? mProbeUpdatesPerFrame : 0;
        st.cubemapProbeSlotsPerCell = int(mCubemapProbeSlots);
        if (mPcc) {
            const Ogre::CubemapProbeVec &probes = mPcc->getProbes();
            if (!probes.empty()) {
                Ogre::Vector3 smn(1e30f), smx(-1e30f);
                for (const Ogre::CubemapProbe *p : probes) {
                    smn.makeFloor(p->getProbeShape().getMinimum());
                    smx.makeCeil(p->getProbeShape().getMaximum());
                }
                st.probeShapeMin = toV(smn);
                st.probeShapeMax = toV(smx);
                // THE PER-PROBE LOCALITY CHECK (Types.h says why the union above
                // cannot be one). Measured against the probe's own AREA, which
                // is its share of the region — the same box updateProbeBudget
                // calls "the space this probe is responsible for".
                for (const Ogre::CubemapProbe *p : probes) {
                    const float r = probeShapeCellRatio(p);
                    if (r > st.worstProbeShapeCellRatio) st.worstProbeShapeCellRatio = r;
                    if (r > kProbeShapeCellAllowance) ++st.probesExceedingCell;
                }
                st.probesClampedToRegion = mProbesClampedToRegion;
            }
        }
        st.reusedLastRefresh = mGiReusedLastRefresh;
        // Outside the probe block on purpose: a material can cross the gate in
        // a scene that has no probe grid at all (the shader is rebuilt either
        // way), and the count is the honest answer there too.
        st.probeGateCrossings = mProbeGateCrossings;
        // DDGI, reported the same way pccBound/vctBound are: what this scene's
        // passes bind, not what was requested.
        st.ifdBound          = mIfd && passBinds && passBinds->ifd == mIfd;
        st.ifdProbes         = int(mIfdTotalProbes);
        st.ifdProbesPerFrame = mIfd ? int(mIfdProbesPerFrame) : 0;
        if (mIfd) {
            st.ifdMin = toV(mIfdVolumeOrigin);
            st.ifdMax = toV(mIfdVolumeOrigin + mIfdVolumeSize);
        }
        st.ifdFollows = mIfdFollows;
        st.ifdScrollProbes = mIfdScrolledProbes;
        st.ifdScrolls = mIfdScrolls;
        st.ifdReplacements = mIfdReplacements;
        st.ifdTargetSamples = mIfd ? unsigned(mIfd->getTargetSamples()) : 0u;
        if (mIfd) {
            st.ifdRestartDepth = mIfd->getChangeSamples();
            st.ifdMarkLag = unsigned(mRoot->getRenderSystem()->getVaoManager()->getDynamicBufferMultiplier()) + 1u;
            st.ifdOwedRestarts = mIfd->getOwedRestarts();
            st.ifdOwedRefines = mIfd->getOwedRefines();
            st.ifdOwedIntegrations = mIfd->getOwedIntegrations();
            st.ifdWorking = !mIfd->isWorkDone() || mIfd->getOwedEmpty() > 0u;
            st.ifdMarkedByMoves = mIfd->getMarkedByMoves();
            st.ifdReportsKept = mIfd->getReportsKept();
            st.ifdMarkedByRegion = mIfd->getMarkedByRegion();
            st.ifdMarkAlls = mIfd->getMarkAlls();
            st.ifdRestarts = mIfd->getRestarts();
            st.ifdIntegrations = mIfd->getIntegrations();
            st.ifdDispatchedLastFrame = mIfdLastUnitsFrame + 1u >= giWriterFrame() ? mIfdLastUnits : 0u;
            st.ifdGrantLastFrame = mIfdGrantLastFrame;
            st.ifdReadUnheld = mIfd->countReadUnheld();
        }
        {
            // THE ONE SETTLE PREDICATE (GiStatus.h, GiStatus::giAtRest; giInputsOwed) - AND THE CARDS OWE NOTHING
            // (PHOTON-7 stage 10, the contract fix): the stop's one decision taken, its captures, relights and
            // card-to-card rounds done, no report in flight (readersHoldOwed). "At rest" with the cards still relighting
            // was false since 10-2c: the voxels' sides and the reflection read the cards, and a screenshot taken
            // mid-rounds was not the next one's picture (hdr.bloom_showroom: two shots 7 codes apart). Not in
            // giInputsOwed: the gather's rest reads that, and the decision waits for the readers' rest (a deadlock).
            st.giAtRest = !giInputsOwed() && !readersHoldOwed();
            st.chainOwed = chainWorkOwed();
        }
        // THE PROBE CACHE (ENGINE_CACHE_POLICY_SPEC P1/P6/P7).
        st.probeCapturesLastFrame = mPcc ? mProbeCapturesLastFrame : 0;
        st.probeCapturesDeferred  = mProbeCapturesDeferred;
        int stale = 0;
        if (mPcc) for (const ProbeSlot &sl : mProbeSlots) if (sl.sweepPending) ++stale;
        st.staleProbes     = stale;
        st.lastStaleReason = mLastStaleReason;
        st.staleSerial     = mStaleSerial;
        st.rebuilds        = mGiRebuilds;
        mScene.giWalkStatusInto(st);   // the walk's own counters (the walk is the scene's)
        st.giAabbReads     = mGiAabbReads;
        // THE PHOTON CHAIN, as BUILT.
        st.cascades.clear();
        st.cascades.reserve(mVctCascades.size());
        for (const VctCascade &c : mVctCascades) {
            GiStatus::CascadeStatus cs;
            cs.halfSize   = c.halfSize;
            cs.resolution = int(c.resolution);
            cs.cell       = c.cell();
            cs.step       = c.step();
            // THE NEAR-FIELD GUARANTEE THIS CASCADE IS ACHIEVING, in metres —
            // THROUGH THE HEADER'S OWN FUNCTION, never a second copy of the
            // formula here: the radius around the head inside which the near
            // field is voxelised by THIS cascade (Types.h, where the derivation
            // and what it does and does not include are written out).
            GiParams::GiCascadeDesc shape;
            shape.halfSize   = c.halfSize;
            shape.resolution = int(c.resolution);
            shape.stepCells  = c.stepCells;
            cs.guaranteedRadius = giCascadeGuaranteedRadius(shape);
            cs.hitLevelRadius = giHitLevelRadius(
                shape, giHitLevelMarginCells(mEngine ? mEngine->armRegistry().value(ArmId::GiHitLevelMargin) : -1.0));
            cs.centre     = toV(c.centre);
            cs.builtCam   = toV(c.builtCam);
            cs.rebuilds   = c.rebuilds;
            cs.regionRebuilds = c.regionRebuilds;
            cs.moverRegionRebuilds = c.moverRegionRebuilds;
            cs.regionCells = c.regionCells;
            cs.regionOwed = unsigned(c.regionOwed.size());
            cs.marchOwed = unsigned(c.marchOwed.size());
            cs.regionBouncePasses = c.regionBouncePasses;
            cs.regionBounceLast = c.regionBounceLast;
            cs.regionBounceRuns = c.regionBounceRuns;
            cs.pending    = c.pending;
            cs.scrolls      = c.scrolls;
            cs.scrollFrames = c.scrollFrames;
            cs.scrolling    = c.scroll.active;
            cs.tornCleared  = c.tornCleared;
            if (c.lighting) cs.shellEnds = c.lighting->getLastShellEnds();
            cs.commitLitSlab     = c.commitLitSlab;
            cs.commitLitBand     = c.commitLitBand;
            cs.commitSlabCells   = c.commitSlabCells;
            cs.lagLast           = c.lagLast;
            cs.lagMax            = c.lagMax;
            // THE BRICK MASK (PHOTON-7 stage 3)
            cs.bricks = c.lighting ? c.lighting->getNumBricks() : 0u;
            cs.bricksDirectLast = c.bricksDirectLast;
            cs.bricksBounceLast = c.bricksBounceLast;
            cs.bricksActiveLast = c.bricksActiveLast;
            cs.brickUpdates = c.lighting ? c.lighting->getBrickUpdates() : 0ull;
            cs.brickReadings = c.brickReadings;
            cs.brickReadingsSkipped = c.lighting ? c.lighting->getBrickReadingsSkipped() : 0ull;
            cs.foreignDirectMax = c.foreignDirectMax;   // NONDET-1's detector (gi.foreignDetect)
            cs.foreignBounceMax = c.foreignBounceMax;
            cs.foreignReadings = c.foreignReadings;
            cs.foreignFirstFrame = c.foreignFirstFrame;
            cs.foreignFirstBrick = c.foreignFirstBrick;
            cs.foreignFirstWord = c.foreignFirstWord;
            cs.foreignFirstCodes = c.foreignFirstCodes;
            cs.foreignFirstSkipped = c.foreignFirstSkipped;
            cs.foreignDirectMaxBrick = c.foreignDirectMaxBrick;
            cs.foreignBounceMaxBrick = c.foreignBounceMaxBrick;
            cs.foreignFirstCount = c.foreignFirstCount;
            cs.signReadings = c.signReadings;
            cs.signFirstFrame = c.signFirstFrame;
            cs.signFirstBrick = c.signFirstBrick;
            cs.signFirstCodes = c.signFirstCodes;
            cs.signFirstCount = c.signFirstCount;
            cs.commitInjectCells = c.commitInjectCells;
            cs.commitCounted     = c.commitCounted;
            cs.deltaMarched      = c.deltaMarched;
            // THE FEEDBACK (PHOTON-7 stage 4): its last landed reading and its books
            cs.feedbackActive    = c.fbLastActive;
            cs.feedbackOnPrior   = c.fbLastOnPrior;
            cs.feedbackPasses    = c.fbPasses;
            cs.feedbackBricksRan = c.fbBricksRan;
            cs.feedbackStops     = c.fbStops;
            cs.feedbackResumes   = c.fbResumes;
            cs.feedbackSaturated = c.fbSaturated;
            cs.feedbackReadings  = c.fbReadings;
            cs.feedbackCarried   = c.fbCarried;
            cs.feedbackRefused   = c.fbRefused;
            cs.bandCodes         = c.fbBandPrior > 0.0f
                                       ? jahshaka::engine::detail::restlaw::bandCodes(std::min(double(c.fbBandPrior), 0.999))
                                       : 0.0;
            cs.relightCarried    = c.relightCarried;
            cs.relightRounds     = c.relightRounds;
            cs.relightVoxels     = c.relightVoxels;
            cs.relightSlab       = c.relightSlab;
            cs.feedbackOwed      = cascadeFeedbackOwed(c);
            // WHAT THIS CASCADE VOXELISED - A READING of the device's own counts,
            // written as the gather wrote the records (ATOM P4b, A5b §3). They
            // used to be CPU walks: `items` an AABB test per GI item per rebuild,
            // `attached` the size-filtered set, `lodLevels` the CPU's REQUEST
            // histogram (DELETED - nothing on the CPU decides a level any more)
            // and `voxelTriangles` the voxeliser's CPU queue.
            const detail::VoxelReading &rd = currentReading(c.feed.get());
            cs.items      = int(rd.instances);      // enclosed: at least one record written
            cs.attached   = int(rd.candidates);     // passed every predicate
            cs.lastCpuMs  = c.lastCpuMs;
            cs.voxelLevels = rd.histogram;          // partitions per level, attach set
            cs.voxelTriangles = (long long)(rd.indexTotal / 3u);
            cs.voxelRecords   = (long long)rd.records;
            cs.voxelOverflow  = (long long)rd.overflow;
            cs.voxelGathers        = c.feed ? (long long)c.feed->gathers() : 0;
            cs.voxelReadingGather  = (long long)rd.gather;
            cs.voxelReadoutFlushes = c.feed ? (long long)c.feed->readoutFlushes() : 0;
            // WHAT THE REBUILD COST IN DISPATCHES (fork ad452604a+155a56bf8+0338ca7f2+c4c80b5f7 (was 0065)): counted by the
            // voxeliser's last build() - one per store bucket per octant, 0 when it
            // only cleared. A dispatch is sized by the whole octant, so this is the
            // material-count half of a cascade's bill.
            cs.voxelDispatches = c.voxelizer ? (long long)c.voxelizer->getLastDispatchCount() : 0;
            if (c.lighting) {
                cs.lightsInRange = int(c.lighting->getLastLightsInRange());
                cs.lightsInjected = int(c.lighting->getLastLightsInjected());
                cs.lightCapacity = int(c.lighting->getLightCapacity());
                cs.lightsOverBudget = int(c.lighting->getLastLightsOverBudget());
                cs.lightsInRangeMax = int(c.lighting->getLightsInRangeMax());
                cs.injectionsOverSlots = (unsigned long long)c.lighting->getInjectionsOverSlots();
            }
            st.cascades.push_back(cs);
        }
        st.cascadesAwaitingCamera = mGiCascadeAwaitingCamera;
        // Reported as a STATE and not as a counter: what a reader wants to know
        // is "is the arm waiting for pixels right now", and the frames it has
        // waited are the wait's own business (see giVoxelTexturesPending).
        st.awaitingVoxelTextures = mGiVoxelTextureWaitFrames > 0u;
        st.cascadeVoxelLod = mCascadeVoxelLod;
        // WHICH COLUMN OF THE TIER TABLE THE CHAIN CAME FROM (V1-RIG item 4) —
        // the chain's own record, so the MONOLITHIC arm (no chain at all) reads
        // false whoever is driving.
        st.cascadeProfileVr = !mVctCascades.empty() && mGiChainProfileVr;
        st.cascadeFullRebuilds = mCascadeFullRebuilds;
        st.cascadeDeferrals    = mCascadeDeferrals;
        st.cascadeDirtyMajority = mCascadeDirtyMajority;
        st.cascadeScrollAborts  = mCascadeScrollAborts;
        st.cascadeCommitShaderWaits = mCommitShaderWaits;
        st.relightCount = mRelightCount;
        st.cascadeTornCleared   = mCascadeTornCleared;
        st.chainInjectionRefusals   = mGiInjectionRefusals;
        st.chainInjectionsPeakFrame = mGiInjectionsPeak;
        st.feedbackRests        = mGiFeedbackRests;
        st.feedbackOwed         = feedbackOwed();
        st.dragMovers           = int(mDragMovers.size());     // MOVER-1
        st.dragMoverGestures    = mDragMoverGestures;
        st.gestureActive        = mScene.gestureActive();
        st.schedulerPushes      = mGiPlan.pushes;            // THE ONE GI SCHEDULER (U0 3c)
        st.schedulerResolves    = mGiPlan.resolves;
        st.settlePending        = mGiPlan.pendingRefresh;
        st.settleStableFrames   = mGiPlan.stableFrames;
        // THE SCREEN-PROBE GATHER (GATHER-1a): the row resolved against the
        // machine, and — where a view has drawn one — the grid it placed, the
        // rays it traced and the GPU milliseconds the three jobs cost. Filled
        // in OgreRayQuery.cpp, which is where the tier is; `on` false with
        // every other field zero is the shipped state.
        mScene.gatherStatusInto(st.gather);
        // ...AND THE SETTLED HISTORY IS THE PREDICATE'S FOURTH TERM
        // (PHOTON-GATHER-1d; the 1c audit's M1). Where the gather is the diffuse,
        // the picture keeps moving after everything above is done: the pixel
        // history is an EMA, so a young view shows the raw estimate and a
        // lighting step arrives over N frames. "At rest" therefore also waits
        // for a history at least N frames old over lighting that has held for N
        // (GatherStatus::settled, N = settleFrames — 16 for a 5-code step).
        // Everything that waits on `giAtRest` — editor.screenshot, the selftest's
        // poses, gi.ddgi — waits for it with no change of its own.
        if (st.gather.running && !st.gather.settled) st.giAtRest = false;
        // ...AND THE FIELD'S LAST WRITE IS A LIGHTING STEP FOR IT (ENGINE-UPGRADE-2B stage 4): a gather pixel reads
        // the field, and every field dispatch breaks the gather's rest (its rest key, PHOTON-2 H1: no rest mean
        // starts while the field writes), so rest waits the gather's settle frames after the last write the readback
        // saw - the held picture is then a mean of the finished field only (pool.world_sky_b's height_fog: two
        // at-rest shots 1.4e-4 apart without it).
        if (st.gather.running && mIfd && giWriterFrame() - mIfdWriteFrame < st.gather.settleFrames) st.giAtRest = false;
        // ...AND EVERY READER's REST PAST ITS HAND-OVER: THE REFLECTION's AND THE GATHER's (PHOTON-7 stage 10-3, carrier 2
        // and the gather's term; the lead's ruling - the contract, as with the cards). A shot that ended "at rest"
        // photographed the reflection mid-hand-over, its rest restarted a history-dependent number of times during the
        // settle (scripting.e2e.resize_history: 0 rest frames at both shots), so the picture carried the path. Past its
        // hand-over since its last restart every texel's composite is its rest mean, a function of the pose and the rest
        // index alone: the reflection's is 2N rest samples, at least one a frame (2N rest frames); the gather's N rest
        // frames (its hand-over weight reaches 1 at restK = N). NOT their holds (open-ended until stage 11 bounds them).
        // A shot freezes the document clock while it settles, so an animated scene is still for its shot and owes the
        // rest like any other (scripting.e2e.paused_shot).
        if (st.giAtRest && !mScene.reflectRestPastHandOver()) st.giAtRest = false;
        if (st.giAtRest && !mScene.gatherRestPastHandOver()) st.giAtRest = false;
        // ...AND THE READERS' HOLD, beside it and never in it (HISTORY-1 stage 3: the still picture waits for both)
        st.readersHeld = mScene.reflectReadersHeld();
        // ...AND THE FRAME IS COMPLETE (COLD-BOOT-1 item 3, PublishedFrame::Completeness): a scene that drew a placeholder,
        // skipped a pending draw, had a ray consumer refused by its build or wore a fallback texture is not at rest
        if (st.giAtRest && mScene.frameIncomplete()) st.giAtRest = false;
    } JAH_CATCH(mError, st);
    return st;
}

// THE LIGHTING SERIAL (PHOTON-GATHER-1d). What the gather's hits read — the
// voxels' radiance, the environment the misses read, the cards the hits read
// first — changes at a light write and where the chain's radiance finishes moving (the feedback's rest, PHOTON-7
// stage 4: the bounces converge over frames, and the brick mask resumes the gather's cells they reach meanwhile); the settled
// history counts its frames from the last change. Folded from the same terms as
// the surface cache's re-injection signature (OgreScene::updateSurfaceCache) plus
// the write-time light serial: here a write MUST restart the count (the history
// is about to owe a step), where the card cache must not re-march on one. A light's REMOVAL is such a write: it moves
// only the removal count, never the write serial (the pair, ENGINE-UPGRADE-U5 decision 14.1), so both are folded
// (GATHER-TRUTH-1 stage 9a: a removed lamp left the settle counting on its light; gi.removal_restart).
unsigned long long PhotonComponent::giLightingSerial() const {
    unsigned long long sig = 1469598103934665603ull;
    const auto fold = [&sig](unsigned long long v) {
        sig ^= v;
        sig *= 1099511628211ull;
    };
    fold(mScene.lightWriteSerial());
    fold(mScene.lightsRemoved());
    fold(mGiFeedbackRests);   // the feedback came to rest: the chain's radiance finished moving (PHOTON-7 stage 4)
    for (const VctCascade &c : mVctCascades) {
        fold(c.rebuilds);
        fold(c.markLandings);   // an injection that lit cells owed since an unjudged one (F1's not-ready case)
        fold((unsigned long long)c.latticeX);
        fold((unsigned long long)c.latticeY);
        fold((unsigned long long)c.latticeZ);
    }
    return sig;
}

// WHAT THE VOXEL LIGHTING VOLUME HOLDS (PHOTON-M3) — the test-and-tool
// readback behind `Scene::giVoxelStats` and `world.giVoxelStats`.
//
// A TOTAL volume is a physical quantity (the surface radiance of the voxel,
// times the store's normalisation k) in a FIXED-RANGE format, and PHOTON-M2's
// F1 is the proof that whether it FITS cannot be read from the picture: a
// clipped gather draws a picture that is simply dimmer, exactly like a scene
// with less bounce in it. So the question is answered where it lives — in the
// bytes.
//
// It blocks: `flushCommands()` (the sky/IBL rule — an AsyncTextureTicket reads
// VRAM, and the injection's dispatches are only RECORDED until something
// submits them) and then a synchronous download of the whole volume. Never on
// a frame path; `traceRays` above is the same contract.
bool PhotonComponent::giFieldAtlas(GiFieldAtlas &out) {
    out = GiFieldAtlas();
    if (!mIfd || mIfdTotalProbes == 0u) return false;
    JAH_TRY {
        Ogre::RenderSystem *rs = mRoot->getRenderSystem();
        rs->flushCommands();
        Ogre::TextureGpuManager *tm = rs->getTextureGpuManager();
        const auto grab = [&](Ogre::TextureGpu *tex, std::vector<unsigned char> &bytes,
                              unsigned &w, unsigned &h, unsigned &bpp) -> bool {
            if (!tex || tex->getResidencyStatus() != Ogre::GpuResidency::Resident) return false;
            Ogre::AsyncTextureTicket *ticket = tm->createAsyncTextureTicket(
                tex->getWidth(), tex->getHeight(), 1u, Ogre::TextureTypes::Type2D,
                tex->getPixelFormat());
            bool ok = false;
            try {
                ticket->download(tex, 0u, true);
                const Ogre::TextureBox box = ticket->map(0);
                w = tex->getWidth(); h = tex->getHeight(); bpp = unsigned(box.bytesPerPixel);
                bytes.resize(size_t(w) * h * bpp);
                for (unsigned y = 0; y < h; ++y)
                    std::memcpy(&bytes[size_t(y) * w * bpp], box.at(0, y, 0), size_t(w) * bpp);
                ticket->unmap();
                ok = true;
            } catch (Ogre::Exception &e) { mError = e.getFullDescription(); }
            tm->destroyAsyncTextureTicket(ticket);
            return ok;
        };
        if (!grab(mIfd->getIrradianceTex(), out.irradiance, out.irradWidth, out.irradHeight,
                  out.irradBytesPerTexel) ||
            !grab(mIfd->getDepthVarianceTex(), out.depth, out.depthWidth, out.depthHeight,
                  out.depthBytesPerTexel))
            return false;
        for (int a = 0; a < 3; ++a) {
            out.probes[a] = mIfdProbeCounts[a];
            out.windowOffset[a] = mIfd->getWindowOffset()[a];
        }
        out.irradBordered = unsigned(kIfdIrradRes) + 2u;
        out.depthBordered = unsigned(kIfdDepthRes) + 2u;
        out.available = true;
        return true;
    } JAH_CATCH(mError, false);
}

// THE CASCADES' VOXEL DIGESTS ALONE (PHOTON-2 stage 2's round, H5): the light volumes' and the direct volume's bytes,
// hashed a 64-bit word at a time (FNV-1a over words: an eighth of giVoxelStats' byte walk), run on the render thread
// from Scene::requestGiVoxelDigests' message — the host that asked renders on and polls `ready`, where giVoxelStats'
// caller waits out every download (the stillness door's path check stalled Studio's UI thread 2.1 s).
void PhotonComponent::giVoxelDigests(GiVoxelDigests &out) {
    out.light.clear();
    out.direct.clear();
    JAH_TRY {
        Ogre::RenderSystem *rs = mRoot->getRenderSystem();
        rs->flushCommands();   // (the AsyncTextureTicket trap: a download reads stale VRAM without it)
        Ogre::TextureGpuManager *tm = rs->getTextureGpuManager();
        const auto hashInto = [&](Ogre::TextureGpu *tex, Ogre::uint64 &h) -> bool {
            if (!tex || tex->getResidencyStatus() != Ogre::GpuResidency::Resident) return false;
            Ogre::AsyncTextureTicket *ticket = tm->createAsyncTextureTicket(
                tex->getWidth(), tex->getHeight(), tex->getDepth(), Ogre::TextureTypes::Type3D, tex->getPixelFormat());
            bool ok = true;
            try {
                ticket->download(tex, 0u, true);
                const Ogre::TextureBox box = ticket->map(0);
                const size_t rowBytes = size_t(tex->getWidth()) * box.bytesPerPixel;
                for (Ogre::uint32 z = 0; z < tex->getDepth(); ++z)
                    for (Ogre::uint32 y = 0; y < tex->getHeight(); ++y) {
                        const Ogre::uint8 *row = reinterpret_cast<const Ogre::uint8 *>(box.at(0, y, z));
                        size_t b = 0;
                        for (; b + 8u <= rowBytes; b += 8u) {
                            Ogre::uint64 word;
                            std::memcpy(&word, row + b, 8u);
                            h ^= word;
                            h *= 1099511628211ull;
                        }
                        for (; b < rowBytes; ++b) {
                            h ^= row[b];
                            h *= 1099511628211ull;
                        }
                    }
                ticket->unmap();
            } catch (Ogre::Exception &e) { mError = e.getFullDescription(); ok = false; }
              catch (std::exception &e)  { mError = std::string("engine: ") + e.what(); ok = false; }
            tm->destroyAsyncTextureTicket(ticket);
            return ok;
        };
        const auto hex = [](Ogre::uint64 h) {
            char buf[17];
            std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)h);
            return std::string(buf);
        };
        for (const VctCascade &c : mVctCascades) {
            std::string light, direct;
            if (Ogre::PhotonVoxelLighting *lighting = c.lighting) {
                Ogre::uint64 h = 1469598103934665603ull;
                bool all = lighting->getNumVoxelTextures() > 0u;
                for (size_t v = 0; v < lighting->getNumVoxelTextures() && all; ++v)
                    all = hashInto(lighting->getLightVoxelTextures()[v], h);
                if (all) light = hex(h);
                Ogre::uint64 hd = 1469598103934665603ull;
                if (lighting->getHalfDirectTexture() && hashInto(lighting->getHalfDirectTexture(), hd))
                    direct = hex(hd);
            }
            out.light.push_back(light);
            out.direct.push_back(direct);
        }
    } JAH_CATCH(mError, );
}

GiVoxelStats PhotonComponent::giVoxelStats(int cascadeIdx) {
    GiVoxelStats st;
    st.cascade = cascadeIdx;
    JAH_TRY {
        Ogre::PhotonVoxelLighting *lighting = nullptr;
        Ogre::PhotonVoxelizer *voxelizer = nullptr;
        if (!mVctCascades.empty()) {
            if (cascadeIdx < 0 || size_t(cascadeIdx) >= mVctCascades.size()) return st;
            lighting = mVctCascades[size_t(cascadeIdx)].lighting;
            voxelizer = mVctCascades[size_t(cascadeIdx)].voxelizer;
        } else if (cascadeIdx == 0) {
            lighting = mVctLighting;
            voxelizer = mVctVoxelizer;
        }
        if (!lighting) return st;
        Ogre::TextureGpu *total = lighting->getHalfLightTexture();
        if (!total || total->getResidencyStatus() != Ogre::GpuResidency::Resident) return st;

        Ogre::RenderSystem *rs = mRoot->getRenderSystem();
        rs->flushCommands();
        Ogre::TextureGpuManager *tm = rs->getTextureGpuManager();

        // ONE pass over a volume, for the total and (when the cascade bounces)
        // for the DIRECT term beside it: the same walk answers "is the fixed
        // point clipped" and "is the normalisation itself wrong", which are
        // different defects with the same symptom.
        struct Walk {
            float     peak = 0.0f;
            double    sum = 0.0;
            long long lit = 0, atMax = 0, aboveOne = 0, count = 0;
        };
        // (VOXEL-R13: the half store holds a cell's six HALVES side by side along x, `blocks` of them - each texel
        // (radiance x k, k) - and the walk counts a CELL by its brightest half's radiance, rgb / k; a volume of one
        // block is read texel by texel as stored)
        const auto walk = [&](Ogre::TextureGpu *tex, Walk &w, Ogre::uint32 blocks = 1u) -> bool {
            const Ogre::PixelFormatGpu fmt = tex->getPixelFormat();
            const bool isHalf = (fmt == Ogre::PFG_RGBA16_FLOAT);
            const bool isByte = (fmt == Ogre::PFG_RGBA8_UNORM_SRGB || fmt == Ogre::PFG_RGBA8_UNORM);
            if (!isHalf && !isByte) return false;
            if (blocks > 1u && (!isHalf || tex->getWidth() % blocks != 0u)) return false;
            const Ogre::uint32 cells = tex->getWidth() / blocks;
            const bool decodeSrgb = (fmt == Ogre::PFG_RGBA8_UNORM_SRGB);
            Ogre::AsyncTextureTicket *ticket = tm->createAsyncTextureTicket(
                tex->getWidth(), tex->getHeight(), tex->getDepth(),
                Ogre::TextureTypes::Type3D, fmt);
            bool ok = false;
            // A plain try here, not JAH_CATCH: the macro RETURNS, and the
            // ticket below it must be destroyed on every path.
            try {
                ticket->download(tex, 0u, true);
                const Ogre::TextureBox box = ticket->map(0);
                for (Ogre::uint32 z = 0; z < tex->getDepth(); ++z) {
                    for (Ogre::uint32 y = 0; y < tex->getHeight(); ++y) {
                        const void *row = box.at(0, y, z);
                        for (Ogre::uint32 x = 0; x < cells; ++x) {
                            float m = 0.0f;
                            bool top = false;
                            if (isHalf) {
                                for (Ogre::uint32 b = 0; b < blocks; ++b) {
                                    const Ogre::uint16 *p = reinterpret_cast<const Ogre::uint16 *>(row) +
                                                            (size_t(b) * cells + x) * 4u;
                                    float c[3];
                                    for (int i = 0; i < 3; ++i) c[i] = Ogre::Bitwise::halfToFloat(p[i]);
                                    if (blocks > 1u) {
                                        const float k = Ogre::Bitwise::halfToFloat(p[3]);
                                        for (int i = 0; i < 3; ++i) c[i] = k > 0.0f ? c[i] / k : 0.0f;
                                    }
                                    m = std::max(m, std::max(std::max(c[0], c[1]), c[2]));
                                }
                            } else {
                                const Ogre::uint8 *p =
                                    reinterpret_cast<const Ogre::uint8 *>(row) + size_t(x) * 4u;
                                float c[3];
                                for (int i = 0; i < 3; ++i) {
                                    if (p[i] == 255u) top = true;
                                    const float v = float(p[i]) / 255.0f;
                                    // THE STORE IS sRGB-ENCODED (the injection's
                                    // toSRGB, an 8-bit volume's dark-end
                                    // precision): the value the cone gather
                                    // reads is the DECODE, so that is the value
                                    // reported.
                                    c[i] = decodeSrgb
                                               ? (v <= 0.04045f ? v / 12.92f
                                                                : std::pow((v + 0.055f) / 1.055f, 2.4f))
                                               : v;
                                }
                                m = std::max(std::max(c[0], c[1]), c[2]);
                            }
                            ++w.count;
                            if (m > 0.0f) { ++w.lit; w.sum += double(m); }
                            if (m > w.peak) w.peak = m;
                            if (top) ++w.atMax;
                            if (m > 1.0f) ++w.aboveOne;
                        }
                    }
                }
                ticket->unmap();
                ok = true;
            } catch (Ogre::Exception &e) { mError = e.getFullDescription(); }
              catch (std::exception &e)  { mError = std::string("engine: ") + e.what(); }
            tm->destroyAsyncTextureTicket(ticket);
            return ok;
        };

        Walk wt;
        if (!walk(total, wt, 6u)) return st;
        st.available = true;
        st.width  = int(total->getWidth() / 6u);   // (cells: the six halves sit side by side along x)
        st.height = int(total->getHeight());
        st.depth  = int(total->getDepth());
        st.format = Ogre::PixelFormatGpuUtils::toString(total->getPixelFormat());
        st.formatMax = (total->getPixelFormat() == Ogre::PFG_RGBA16_FLOAT) ? 0.0f : 1.0f;
        st.peak = wt.peak;
        st.meanLit = wt.lit ? wt.sum / double(wt.lit) : 0.0;
        st.voxelsLit = wt.lit;
        st.voxelsAtMax = wt.atMax;
        st.voxels = wt.count;
        st.voxelsAboveOne = wt.aboveOne;

        // THE BYTES of every light volume a reader samples (all of
        // getNumVoxelTextures(): the half store, the directional axes, the coverage and the
        // position per half), hashed raw — the one-sweep
        // proof's instrument.
        {
            Ogre::uint64 h = 1469598103934665603ull;
            bool all = true;
            const size_t volumes = lighting->getNumVoxelTextures();
            for (size_t v = 0; v < volumes && all; ++v) {
                Ogre::TextureGpu *tex = lighting->getLightVoxelTextures()[v];
                if (!tex || tex->getResidencyStatus() != Ogre::GpuResidency::Resident) {
                    all = false;
                    break;
                }
                Ogre::AsyncTextureTicket *ticket = tm->createAsyncTextureTicket(
                    tex->getWidth(), tex->getHeight(), tex->getDepth(),
                    Ogre::TextureTypes::Type3D, tex->getPixelFormat());
                try {
                    ticket->download(tex, 0u, true);
                    const Ogre::TextureBox box = ticket->map(0);
                    const size_t rowBytes = size_t(tex->getWidth()) * box.bytesPerPixel;
                    for (Ogre::uint32 z = 0; z < tex->getDepth(); ++z)
                        for (Ogre::uint32 y = 0; y < tex->getHeight(); ++y) {
                            const Ogre::uint8 *row =
                                reinterpret_cast<const Ogre::uint8 *>(box.at(0, y, z));
                            for (size_t b = 0; b < rowBytes; ++b) {
                                h ^= row[b];
                                h *= 1099511628211ull;
                            }
                        }
                    ticket->unmap();
                } catch (Ogre::Exception &e) { mError = e.getFullDescription(); all = false; }
                  catch (std::exception &e)  { mError = std::string("engine: ") + e.what(); all = false; }
                tm->destroyAsyncTextureTicket(ticket);
            }
            if (all) {
                char buf[17];
                std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)h);
                st.lightDigest = buf;
            }
            // THE VOXELISER'S STORE (storeDigest, ENGINE-UPGRADE-U5 stage 2): the same hash over what a
            // build writes - level 0 of the albedo, emissive, coverage and position per half, and (VOXEL-R13) the
            // halves' faces: their place across the axis and their mean normal, per axis.
            if (voxelizer) {
                const Ogre::PhotonVoxelizer::VolumeSet vs = voxelizer->liveVolumes();
                // ALL OF THEM (decision 12.2): the raw integer area weight too - the volume a build's integer sums
                // write directly - the metal (METAL-BOUNCE-1) and the emissive factor per half (JUNCTION-NORMAL-1).
                // (The position sums are gone with the cell-relative position, PHOTON-7 stage 1.)
                Ogre::TextureGpu *store[16] = { vs.albedo,      vs.emissive,    vs.coverage[0], vs.coverage[1],
                                                vs.position[0], vs.position[1], vs.accumVal,    vs.metal,
                                                vs.emit[0],     vs.emit[1],     vs.halfSide[0], vs.halfSide[1],
                                                vs.halfSide[2], vs.halfNrm[0],  vs.halfNrm[1],  vs.halfNrm[2] };
                Ogre::uint64 hs = 1469598103934665603ull;
                bool ok = true;
                for (Ogre::TextureGpu *tex : store) {
                    if (!tex || tex->getResidencyStatus() != Ogre::GpuResidency::Resident) { ok = false; break; }
                    Ogre::AsyncTextureTicket *ticket = tm->createAsyncTextureTicket(
                        tex->getWidth(), tex->getHeight(), tex->getDepth(), Ogre::TextureTypes::Type3D,
                        tex->getPixelFormat());
                    try {
                        ticket->download(tex, 0u, true);
                        const Ogre::TextureBox box = ticket->map(0);
                        const size_t rowBytes = size_t(tex->getWidth()) * box.bytesPerPixel;
                        for (Ogre::uint32 z = 0; z < tex->getDepth(); ++z)
                            for (Ogre::uint32 y = 0; y < tex->getHeight(); ++y) {
                                const Ogre::uint8 *row = reinterpret_cast<const Ogre::uint8 *>(box.at(0, y, z));
                                for (size_t b = 0; b < rowBytes; ++b) {
                                    hs ^= row[b];
                                    hs *= 1099511628211ull;
                                }
                            }
                        ticket->unmap();
                    } catch (Ogre::Exception &e) { mError = e.getFullDescription(); ok = false; }
                      catch (std::exception &e)  { mError = std::string("engine: ") + e.what(); ok = false; }
                    tm->destroyAsyncTextureTicket(ticket);
                    if (!ok) break;
                }
                if (ok) {
                    char buf[17];
                    std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)hs);
                    st.storeDigest = buf;
                }
            }
        }

        // The DIRECT volume exists only on a cascade that bounces (fork ae2ed529f+155a56bf8
        // (was 0076)'s D term). Its peak is the normalisation's own self-check.
        if (Ogre::TextureGpu *direct = lighting->getHalfDirectTexture()) {
            Walk wd;
            if (walk(direct, wd, 6u)) {   // (per cell, its brightest half)
                st.peakDirect = wd.peak;
                st.directAtMax = wd.atMax;
            }
            // ...AND ITS BYTES (PHOTON-2 stage 0, directDigest): the light-is-a-world-function instrument.
            if (direct->getResidencyStatus() == Ogre::GpuResidency::Resident) {
                Ogre::uint64 hd = 1469598103934665603ull;
                bool ok = true;
                Ogre::AsyncTextureTicket *ticket = tm->createAsyncTextureTicket(
                    direct->getWidth(), direct->getHeight(), direct->getDepth(), Ogre::TextureTypes::Type3D,
                    direct->getPixelFormat());
                try {
                    ticket->download(direct, 0u, true);
                    const Ogre::TextureBox box = ticket->map(0);
                    const size_t rowBytes = size_t(direct->getWidth()) * box.bytesPerPixel;
                    for (Ogre::uint32 z = 0; z < direct->getDepth(); ++z)
                        for (Ogre::uint32 y = 0; y < direct->getHeight(); ++y) {
                            const Ogre::uint8 *row = reinterpret_cast<const Ogre::uint8 *>(box.at(0, y, z));
                            for (size_t b = 0; b < rowBytes; ++b) {
                                hd ^= row[b];
                                hd *= 1099511628211ull;
                            }
                        }
                    ticket->unmap();
                } catch (Ogre::Exception &e) { mError = e.getFullDescription(); ok = false; }
                  catch (std::exception &e)  { mError = std::string("engine: ") + e.what(); ok = false; }
                tm->destroyAsyncTextureTicket(ticket);
                if (ok) {
                    char buf[17];
                    std::snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)hd);
                    st.directDigest = buf;
                }
            }
        }

        // AND THE SOURCE THE INJECTION SEEDS FROM (VOXEL-CLIP-1, fork ad452604a+155a56bf8
        // (was 0087)): the voxeliser's EMISSIVE volume, in scene radiance. The lit
        // volumes above are the injection's OUTPUT, and an emitter clipped on
        // its way in is indistinguishable there from a dimmer emitter — the
        // same argument that put the volumes in this readback in the first
        // place, one stage earlier. No normalisation: the voxeliser writes the
        // material's emissive as authored.
        if (voxelizer) {
            Ogre::TextureGpu *emissive = voxelizer->getEmissiveVox();
            if (emissive && emissive->getResidencyStatus() == Ogre::GpuResidency::Resident) {
                st.emissiveFormat =
                    Ogre::PixelFormatGpuUtils::toString(emissive->getPixelFormat());
                Walk we;
                if (walk(emissive, we)) {
                    st.peakEmissive = we.peak;
                    st.emissiveAtMax = we.atMax;
                    st.emissiveAboveOne = we.aboveOne;
                }
            }
        }
    } JAH_CATCH(mError, st);
    return st;
}

// ONE CASCADE'S VOXELS, WHOLE (PHOTON-VOXEL-3) — Engine.h. The same blocking
// contract as giVoxelStats: flush, then a synchronous download of mip 0.
// THE FEEDBACK'S BRICK STATE (Scene::giFeedbackBricks): the state buffer read back whole, stalling (a law's instrument).
bool PhotonComponent::giFeedbackBricks(int cascadeIdx, GiFeedbackBricks &out) {
    out = GiFeedbackBricks();
    JAH_TRY {
        if (cascadeIdx < 0 || size_t(cascadeIdx) >= mVctCascades.size()) return false;
        const VctCascade &c = mVctCascades[size_t(cascadeIdx)];
        if (!c.lighting || !c.built) return false;
        unsigned dims[3] = { 0u, 0u, 0u };
        Ogre::UavBufferPacked *state = c.lighting->feedbackBrickState(dims);
        const size_t bricks = size_t(dims[0]) * dims[1] * dims[2];
        constexpr size_t kWords = 10u;   // PhotonBrickFeedback_cs.glsl's FB_W
        if (!state || !bricks || state->getNumElements() < bricks * kWords) return false;
        Ogre::RenderSystem *rs = mRoot->getRenderSystem();
        rs->flushCommands();
        Ogre::AsyncTicketPtr ticket = state->readRequest(0u, bricks * kWords, false);
        const Ogre::uint32 *w = static_cast<const Ogre::uint32 *>(ticket->map());
        out.flags.resize(bricks);
        out.r.resize(bricks);
        out.lastMove.resize(bricks);
        for (size_t b = 0; b < bricks; ++b) {
            out.flags[b] = w[kWords * b];
            std::memcpy(&out.lastMove[b], &w[kWords * b + 1u], sizeof(float));
            std::memcpy(&out.r[b], &w[kWords * b + 2u], sizeof(float));
        }
        ticket->unmap();
        for (int a = 0; a < 3; ++a) out.dims[a] = dims[a];
        out.available = true;
        return true;
    } JAH_CATCH(mError, false);
    return false;
}

// Scene::giHalfStoreWords (BISTRO-REST-1): level 0 of the half light as stored - its RGBA16F words in texel order, x
// fastest, no decode (a rest compared word for word: one download, a memcmp; the decode of fifty million halves was
// most of a rest law's read in Debug)
bool PhotonComponent::giHalfStoreWords(int cascadeIdx, std::vector<std::uint16_t> &out) {
    out.clear();
    JAH_TRY {
        Ogre::PhotonVoxelLighting *lighting = nullptr;
        if (!mVctCascades.empty()) {
            if (cascadeIdx < 0 || size_t(cascadeIdx) >= mVctCascades.size()) return false;
            lighting = mVctCascades[size_t(cascadeIdx)].lighting;
        } else if (cascadeIdx == 0) {
            lighting = mVctLighting;
        }
        Ogre::TextureGpu *hl = lighting ? lighting->getHalfLightTexture() : nullptr;
        if (!hl || hl->getResidencyStatus() != Ogre::GpuResidency::Resident ||
            hl->getPixelFormat() != Ogre::PFG_RGBA16_FLOAT)
            return false;
        Ogre::RenderSystem *rs = mRoot->getRenderSystem();
        rs->flushCommands();
        Ogre::TextureGpuManager *tm = rs->getTextureGpuManager();
        const Ogre::uint32 W = hl->getWidth(), H = hl->getHeight(), D = hl->getDepth();
        Ogre::AsyncTextureTicket *ticket =
            tm->createAsyncTextureTicket(W, H, D, Ogre::TextureTypes::Type3D, Ogre::PFG_RGBA16_FLOAT);
        bool ok = false;
        try {
            ticket->download(hl, 0u, true);
            const Ogre::TextureBox box = ticket->map(0);
            out.resize(size_t(W) * H * D * 4u);
            for (Ogre::uint32 z = 0; z < D; ++z)
                for (Ogre::uint32 y = 0; y < H; ++y)
                    std::memcpy(&out[((size_t(z) * H + y) * W) * 4u], box.at(0, y, z), size_t(W) * 4u * sizeof(std::uint16_t));
            ticket->unmap();
            ok = true;
        } catch (Ogre::Exception &e) { mError = e.getFullDescription(); }
          catch (std::exception &e)  { mError = std::string("engine: ") + e.what(); }
        tm->destroyAsyncTextureTicket(ticket);
        if (!ok) out.clear();
        return ok;
    } JAH_CATCH(mError, false);
}

bool PhotonComponent::giVoxelVolume(int cascadeIdx, GiVoxelVolume &out, int part, const float *worldLo,
                                    const float *worldHi) {
    const bool lightOnly = part == 1;
    // THE CELL BOX (VOXEL-R13: Scene::giVoxelHalves' region): only the level-0 texels of the cells the world box
    // [worldLo, worldHi] reaches are decoded (the rest stay 0) - a law over one room reads that room, not the cascade
    bool useBox = false;
    Ogre::uint32 cellLo[3] = { 0u, 0u, 0u }, cellHi[3] = { ~0u, ~0u, ~0u };
    out = GiVoxelVolume();
    JAH_TRY {
        Ogre::PhotonVoxelLighting *lighting = nullptr;
        Ogre::PhotonVoxelizer *voxelizer = nullptr;
        if (!mVctCascades.empty()) {
            if (cascadeIdx < 0 || size_t(cascadeIdx) >= mVctCascades.size()) return false;
            lighting = mVctCascades[size_t(cascadeIdx)].lighting;
            voxelizer = mVctCascades[size_t(cascadeIdx)].voxelizer;
        } else if (cascadeIdx == 0) {
            lighting = mVctLighting;
            voxelizer = mVctVoxelizer;
        }
        if (!lighting || !voxelizer) return false;
        Ogre::TextureGpu *total = lighting->getHalfLightTexture();
        Ogre::TextureGpu *albedo = voxelizer->getAlbedoVox();
        Ogre::TextureGpu *coverage[2] = { voxelizer->getCoverageVox(0u), voxelizer->getCoverageVox(1u) };
        Ogre::TextureGpu *position[2] = { voxelizer->getPositionVox(0u), voxelizer->getPositionVox(1u) };
        if (!total || !albedo || !coverage[0] || !coverage[1] || !position[0] || !position[1] ||
            total->getResidencyStatus() != Ogre::GpuResidency::Resident ||
            albedo->getResidencyStatus() != Ogre::GpuResidency::Resident ||
            coverage[0]->getResidencyStatus() != Ogre::GpuResidency::Resident ||
            coverage[1]->getResidencyStatus() != Ogre::GpuResidency::Resident ||
            position[0]->getResidencyStatus() != Ogre::GpuResidency::Resident ||
            position[1]->getResidencyStatus() != Ogre::GpuResidency::Resident)
            return false;
        Ogre::RenderSystem *rs = mRoot->getRenderSystem();
        rs->flushCommands();
        Ogre::TextureGpuManager *tm = rs->getTextureGpuManager();
        const Ogre::uint32 volW = voxelizer->getAlbedoVox() ? voxelizer->getAlbedoVox()->getWidth() : 0u;
        if (worldLo && worldHi && volW) {
            const Ogre::Vector3 o = voxelizer->getVoxelOrigin(), c = voxelizer->getVoxelCellSize();
            const Ogre::uint32 dims[3] = { volW, voxelizer->getAlbedoVox()->getHeight(),
                                           voxelizer->getAlbedoVox()->getDepth() };
            for (int k = 0; k < 3; ++k) {
                const float lo = std::floor((worldLo[k] - o[size_t(k)]) / c[size_t(k)]);
                const float hi = std::floor((worldHi[k] - o[size_t(k)]) / c[size_t(k)]) + 1.0f;
                cellLo[k] = Ogre::uint32(std::min(std::max(lo, 0.0f), float(dims[k])));
                cellHi[k] = Ogre::uint32(std::min(std::max(hi, 0.0f), float(dims[k])));
            }
            useBox = true;
        }
        const auto grab = [&](Ogre::TextureGpu *tex, std::vector<float> &dst, Ogre::uint8 mip = 0u) -> bool {
            const Ogre::PixelFormatGpu fmt = tex->getPixelFormat();
            const bool isHalf = (fmt == Ogre::PFG_RGBA16_FLOAT);
            const bool isByte = (fmt == Ogre::PFG_RGBA8_UNORM_SRGB || fmt == Ogre::PFG_RGBA8_UNORM);
            const bool is1010102 = (fmt == Ogre::PFG_R10G10B10A2_UNORM);
            const bool isUnorm16 = (fmt == Ogre::PFG_RGBA16_UNORM);
            if (!isHalf && !isByte && !is1010102 && !isUnorm16) return false;
            const bool srgb = (fmt == Ogre::PFG_RGBA8_UNORM_SRGB);
            const Ogre::uint32 W = std::max(1u, tex->getWidth() >> mip), H = std::max(1u, tex->getHeight() >> mip),
                               D = std::max(1u, tex->getDepth() >> mip);
            // THE CELL BOX's COMPACT VOLUME (VOXEL-R13): with a box, level 0 is returned as the box alone - its own
            // width (times the blocks a packed volume holds along x), height and depth, x fastest
            const bool boxed = useBox && mip == 0u && volW && W % volW == 0u;
            const Ogre::uint32 blocks = boxed ? W / volW : 1u;
            const Ogre::uint32 bw = boxed ? cellHi[0] - cellLo[0] : W;
            const Ogre::uint32 oW = boxed ? blocks * bw : W, oH = boxed ? cellHi[1] - cellLo[1] : H,
                               oD = boxed ? cellHi[2] - cellLo[2] : D;
            dst.assign(size_t(oW) * oH * oD * 4u, 0.0f);
            if (boxed && (oH == 0u || oD == 0u)) return true;   // (a box that reaches no cell: nothing to download)
            // (BISTRO-REST-1: a box DOWNLOADS its rows and slices alone - Ogre's own sub-box ticket, every x of them, the
            // packed blocks; the ticket's size the box's, its texel (x, y, z) the box's own. Before, each volume came whole
            // and the box only limited the decode.)
            const Ogre::uint32 tH = boxed ? oH : H, tD = boxed ? oD : D;
            Ogre::AsyncTextureTicket *ticket =
                tm->createAsyncTextureTicket(W, tH, tD, Ogre::TextureTypes::Type3D, fmt);
            bool ok = false;
            try {
                if (boxed) {
                    Ogre::TextureBox src = tex->getEmptyBox(mip);
                    src.y = cellLo[1];
                    src.height = tH;
                    src.z = cellLo[2];
                    src.depth = tD;
                    ticket->download(tex, mip, true, &src);
                } else {
                    ticket->download(tex, mip, true);
                }
                const Ogre::TextureBox box = ticket->map(0);
                for (Ogre::uint32 z = 0; z < tD; ++z)
                    for (Ogre::uint32 y = 0; y < tH; ++y) {
                        const void *row = box.at(0, y, z);
                        float *o = &dst[((size_t(z) * tH + y) * (boxed ? oW : W)) * 4u];
                        for (Ogre::uint32 x = 0; x < W; ++x) {
                            // (a packed volume's texel x holds cell x mod the volume's width, block x / width)
                            if (boxed && ((x % volW) < cellLo[0] || (x % volW) >= cellHi[0])) continue;
                            const Ogre::uint32 ox = boxed ? (x / volW) * bw + (x % volW - cellLo[0]) : x;
                            for (int c = 0; c < 4; ++c) {
                                float v;
                                if (is1010102) {
                                    const Ogre::uint32 p =
                                        reinterpret_cast<const Ogre::uint32 *>(row)[x];
                                    v = c < 3 ? float((p >> (10 * c)) & 0x3FFu) / 1023.0f
                                              : float(p >> 30) / 3.0f;
                                } else if (isUnorm16) {
                                    v = float(reinterpret_cast<const Ogre::uint16 *>(row)[size_t(x) * 4u + c]) /
                                        65535.0f;
                                } else if (isHalf) {
                                    v = Ogre::Bitwise::halfToFloat(
                                        reinterpret_cast<const Ogre::uint16 *>(row)[size_t(x) * 4u + c]);
                                } else {
                                    v = float(reinterpret_cast<const Ogre::uint8 *>(row)[size_t(x) * 4u + c]) /
                                        255.0f;
                                    if (srgb && c < 3)
                                        v = v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
                                }
                                o[size_t(ox) * 4u + c] = v;
                            }
                        }
                    }
                ticket->unmap();
                ok = true;
            } catch (Ogre::Exception &e) { mError = e.getFullDescription(); }
              catch (std::exception &e)  { mError = std::string("engine: ") + e.what(); }
            tm->destroyAsyncTextureTicket(ticket);
            return ok;
        };
        const auto placement = [&]() {
            out.width = int(albedo->getWidth());
            out.height = int(albedo->getHeight());
            out.depth = int(albedo->getDepth());
            const Ogre::Vector3 o = voxelizer->getVoxelOrigin(), c = voxelizer->getVoxelCellSize();
            for (int k = 0; k < 3; ++k) { out.origin[k] = o[size_t(k)]; out.cell[k] = c[size_t(k)]; }
            if (useBox) {   // the cell box's compact volume: its own size, its first cell's corner the origin
                out.width = int(cellHi[0] - cellLo[0]);
                out.height = int(cellHi[1] - cellLo[1]);
                out.depth = int(cellHi[2] - cellLo[2]);
                for (int k = 0; k < 3; ++k) out.origin[k] += float(cellLo[k]) * out.cell[k];
            }
            out.available = true;
        };
        // VOXEL-R13: THE HALF STORE (Scene::giVoxelHalves) - the six half lights, their direct terms, the halves' own
        // faces, the coverage and position per half
        if (part == 2) {
            if (!grab(coverage[0], out.coverageP) || !grab(coverage[1], out.coverageN) ||
                !grab(position[0], out.positionP) || !grab(position[1], out.positionN))
                return false;
            Ogre::TextureGpu *hl = lighting->getHalfLightTexture();
            if (!hl || !grab(hl, out.halfLight)) return false;
            if (Ogre::TextureGpu *hd = lighting->getHalfDirectTexture())
                if (!grab(hd, out.halfDirect)) return false;
            for (size_t a = 0; a < 3u; ++a) {
                if (!grab(voxelizer->getHalfSideVox(a), out.halfSide[a]) ||
                    !grab(voxelizer->getHalfNrmVox(a), out.halfNormal[a]))
                    return false;
            }
            placement();
            return true;
        }
        // THE CELL'S LIGHT (VOXEL-R13 stage 2): level 0 holds six halves a cell; `light` (and `direct`, below) is the
        // cell's coverage-weighted mean over them - rgb / a = the halves' k-weighted mean radiance, a = the largest k -
        // derived here from the half store (returned too, `halfLight`: what the readers read, half by half).
        const auto cellOfHalves = [&](const std::vector<float> &halves, std::vector<float> &dst) -> bool {
            const size_t cells = halves.size() / 24u;
            if (cells * 24u != halves.size()) return false;
            const Ogre::uint32 w = useBox ? cellHi[0] - cellLo[0] : volW;
            if (!w || cells % w != 0u) return false;
            dst.assign(cells * 4u, 0.0f);
            for (size_t row = 0; row < cells / w; ++row)
                for (Ogre::uint32 x = 0; x < w; ++x) {
                    float rgb[3] = { 0.0f, 0.0f, 0.0f }, kSum = 0.0f, kMax = 0.0f;
                    for (size_t b = 0; b < 6u; ++b) {
                        const float *t = &halves[((row * 6u + b) * w + x) * 4u];
                        for (int c = 0; c < 3; ++c) rgb[c] += t[c];
                        kSum += t[3];
                        kMax = std::max(kMax, t[3]);
                    }
                    float *o = &dst[(row * w + x) * 4u];
                    for (int c = 0; c < 3; ++c) o[c] = kSum > 0.0f ? rgb[c] / kSum * kMax : 0.0f;
                    o[3] = kMax;
                }
            return true;
        };
        // THE DIRECT TERM ALONE (Scene::giVoxelDirect): the half store's direct terms and the cell's, nothing else read
        if (part == 3) {
            Ogre::TextureGpu *hd = lighting->getHalfDirectTexture();
            if (!hd || hd->getResidencyStatus() != Ogre::GpuResidency::Resident || !grab(hd, out.halfDirect) ||
                !cellOfHalves(out.halfDirect, out.direct))
                return false;
            placement();
            return true;
        }
        if (!grab(total, out.halfLight) || !cellOfHalves(out.halfLight, out.light)) return false;
        if (lightOnly) {   // Scene::giVoxelLight: the cell's light alone
            placement();
            return true;
        }
        if (!grab(albedo, out.albedo) || !grab(coverage[0], out.coverageP) ||
            !grab(coverage[1], out.coverageN) || !grab(position[0], out.positionP) ||
            !grab(position[1], out.positionN))
            return false;
        // ENGINE-UPGRADE-U5 (decision 11 g): the emissive, and the build's raw integers.
        if (!grab(voxelizer->getEmissiveVox(), out.emissive)) return false;
        // VOXEL-R13: the halves' own faces (where they lie across their axis, their mean normal), per axis
        for (size_t a = 0; a < 3u; ++a)
            if (!grab(voxelizer->getHalfSideVox(a), out.halfSide[a]) ||
                !grab(voxelizer->getHalfNrmVox(a), out.halfNormal[a]))
                return false;
        if (!grab(voxelizer->getEmitVox(0), out.emitP) || !grab(voxelizer->getEmitVox(1), out.emitN)) return false;
        {
            const Ogre::PhotonVoxelizer::VolumeSet vs = voxelizer->liveVolumes();
            const auto grabUint = [&](Ogre::TextureGpu *tex, std::vector<unsigned> &dst) -> bool {
                if (!tex) return false;
                const Ogre::PixelFormatGpu fmt = tex->getPixelFormat();
                if (fmt != Ogre::PFG_R32_UINT && fmt != Ogre::PFG_R16_UINT) return false;
                dst.assign(size_t(tex->getWidth()) * tex->getHeight() * tex->getDepth(), 0u);
                Ogre::AsyncTextureTicket *ticket = tm->createAsyncTextureTicket(
                    tex->getWidth(), tex->getHeight(), tex->getDepth(), Ogre::TextureTypes::Type3D, fmt);
                bool ok = false;
                try {
                    ticket->download(tex, 0u, true);
                    const Ogre::TextureBox box = ticket->map(0);
                    for (Ogre::uint32 z = 0; z < tex->getDepth(); ++z)
                        for (Ogre::uint32 y = 0; y < tex->getHeight(); ++y) {
                            const void *row = box.at(0, y, z);
                            unsigned *o = &dst[(size_t(z) * tex->getHeight() + y) * tex->getWidth()];
                            for (Ogre::uint32 x = 0; x < tex->getWidth(); ++x)
                                o[x] = fmt == Ogre::PFG_R32_UINT ? reinterpret_cast<const uint32_t *>(row)[x]
                                                                 : uint32_t(reinterpret_cast<const Ogre::uint16 *>(row)[x]);
                        }
                    ticket->unmap();
                    ok = true;
                } catch (Ogre::Exception &e) { mError = e.getFullDescription(); }
                  catch (std::exception &e)  { mError = std::string("engine: ") + e.what(); }
                tm->destroyAsyncTextureTicket(ticket);
                return ok;
            };
            if (!grabUint(vs.accumVal, out.accumWeight)) return false;
        }
        // FAR-SUN-2: the DIRECT term beside the light (level 0, the cell's as `light`; empty where the cascade keeps none)
        out.direct.clear();
        if (Ogre::TextureGpu *direct = lighting->getHalfDirectTexture())
            if (direct->getResidencyStatus() == Ogre::GpuResidency::Resident &&
                (!grab(direct, out.halfDirect) || !cellOfHalves(out.halfDirect, out.direct)))
                return false;
        // ENGINE-UPGRADE-ASYNC-3 stage 1: the albedo's levels 1..n, the compute chain's proof.
        out.albedoLevels.assign(albedo->getNumMipmaps() > 1u ? albedo->getNumMipmaps() - 1u : 0u,
                                std::vector<float>());
        for (Ogre::uint8 mip = 1u; mip < albedo->getNumMipmaps(); ++mip)
            if (!grab(albedo, out.albedoLevels[mip - 1u], mip)) return false;
        // PHOTON-7 stage 2's read D1: the directional volumes, every level.
        for (size_t a = 0; a < 3u; ++a) {
            Ogre::TextureGpu *dir = lighting->getLightVoxelTextures()[a + 1u];
            out.directional[a].clear();
            if (!dir || dir->getResidencyStatus() != Ogre::GpuResidency::Resident) return false;
            out.directional[a].assign(dir->getNumMipmaps(), std::vector<float>());
            for (Ogre::uint8 mip = 0u; mip < dir->getNumMipmaps(); ++mip)
                if (!grab(dir, out.directional[a][mip], mip)) return false;
        }
        placement();
        return true;
    } JAH_CATCH(mError, false);
}

bool PhotonComponent::materialSeenByGi(MaterialId id, bool &voxelized) const {
    voxelized = false;
    bool seen = false;
    for (const auto &kv : mScene.nodeRecords()) {
        if (kv.second.materialRef != id || !kv.second.item) continue;
        if (kv.second.item->getVisibilityFlags() & kGiGeometryBit) { voxelized = true; seen = true; break; }
        if (mScene.probeSeesItem(kv.second)) seen = true;
    }
    return seen;
}

void PhotonComponent::settleTextureResidency() {
    // ONE empty() TEST on a scene that is not waiting for anything — which is
    // every frame once a scene has opened. Entries appear only in setPbrTexture,
    // and only for a bind whose texture was not resident yet.
    if (mMaterialsAwaitingTexture.empty()) return;
    if (mEngine && mEngine->armRegistry().on(ArmId::TextureResidencyHold)) return;   // (the test door: held)
    // EVERY ENTRY THAT BECAME READY THIS FRAME IS ONE EVENT (clean-2 lane
    // review, F5). A scene's textures arrive in batches, and noting each
    // material separately staled the grid once per material and — worse — bumped
    // the material generation once per material, which is what the host re-reads
    // to re-inject the voxel bounce. Ten maps landing together used to buy ten
    // re-injects; they buy one.
    bool stale = false, bumpVoxels = false, arrived = false;
    for (size_t i = 0; i < mMaterialsAwaitingTexture.size();) {
        const MaterialId mat = mMaterialsAwaitingTexture[i].first;
        const bool voxelInput = mMaterialsAwaitingTexture[i].second;
        auto mit = mScene.materialRecords().find(mat);
        bool waiting = false;
        if (mit != mScene.materialRecords().end()) {
            for (size_t sl = 0; sl < kPbrTextureSlotCount && !waiting; ++sl) {
                const TextureId tid = mit->second.boundTextures[sl];
                if (!tid) continue;
                auto tit = mScene.textureRecords().find(tid);
                if (tit == mScene.textureRecords().end() || !tit->second.texture) continue;
                waiting = !tit->second.texture->isDataReady();
            }
        }
        if (waiting) { ++i; continue; }
        arrived = true;
        // The material (or the whole entry) is settled. A material that died
        // while waiting simply leaves, having staled nothing.
        if (mit != mScene.materialRecords().end()) {
            // ITS CARDS ARE RE-CAPTURED (REDS-C2, the lead's red at 1.6): a card captured while the map streamed holds the
            // fallback's albedo, normal or roughness - the bind's own note re-queued it BEFORE the pixels came - so the
            // landing re-queues the wearers' cards through the cache's one invalidation hook (noteMaterialChanged's).
            if (mSurfaceCache) mSurfaceCache->noteMaterialChanged(mat);
            bool bump = false;
            if (giMaterialChangeEffect(mat, voxelInput, bump)) { stale = true; bumpVoxels |= bump; }
            if (bump) mGiMaterialEdits.push_back(mat);   // its wearers' boxes owe the rebuild (refreshCascadesFast)
        }
        mMaterialsAwaitingTexture[i] = mMaterialsAwaitingTexture.back();
        mMaterialsAwaitingTexture.pop_back();
    }
    if (arrived) ++mTextureArrivals;   // one event a frame, as the stale below (G6: the reflection's rest key)
    if (stale) staleProbeGrid(GiStaleReason::Material);
    if (bumpVoxels) {
        ++mGiMaterialGeneration;
        // THE STORE'S ROWS ARE STALE, and this is the signal that says so: a voxel
        // input on a material a GI-visible item wears has changed. The next build
        // re-reads every converted datablock IN PLACE (convertPendingMaterials) - the
        // slots stay, so every instance's material word stays valid.
        mVctMaterialRefreshOwed = true;
    }
}

// WHAT A MATERIAL EDIT COSTS THE GI CACHES — THE ONE DEFINITION, so the single
// edit and the batched settle below can never decide it differently.
// Returns "the probe grid is stale because of this"; `bumpVoxels` says the
// voxel/IR solve has to be re-read too.
bool PhotonComponent::giMaterialChangeEffect(MaterialId id, bool voxelInputsChanged,
                                       bool &bumpVoxels) const {
    bumpVoxels = false;
    if (mGi.mode == GiMode::Off) return false;
    // NOTHING CACHED TO INVALIDATE: no probe grid and no voxelizer built yet,
    // or a from-scratch rebuild already owed (it reads every material fresh and
    // stales the whole grid itself). This is also what keeps the node walk
    // below off the LOAD path — every material and every texture bind is pushed
    // once while a scene opens, and an O(nodes) walk per push there is the
    // O(nodes x binds) class that once cost 2.1 s of boot (setPbrTexture's
    // note). A live edit on a built arm walks once per push.
    // (UNDER A CASCADE CHAIN a pending flush is NOT a from-scratch rebuild any
    // more — `applyPendingGi` takes the dirty path, which keeps every voxeliser
    // and therefore every cached material conversion. Swallowing the generation
    // bump there would lose the edit outright, so the chain does not take this
    // early-out; the second clause, which is what keeps the node walk below off
    // the scene-load path, still applies to it.)
    if ((mGiCachesDirty && mVctCascades.empty()) ||
        (!mPcc && !mVctVoxelizer)) return false;
    bool voxelized = false;
    if (!materialSeenByGi(id, voxelized)) return false;   // nothing GI can see wears it
    bumpVoxels = voxelized && voxelInputsChanged;
    return true;
}

void PhotonComponent::noteMaterialChanged(MaterialId id, bool voxelInputsChanged) {
    ++mMaterialEditSerial;   // every edit, before any early answer: the ray tier's alpha table reads it
    // THE SURFACE CACHE'S ONE INVALIDATION HOOK (SURFACE-CACHE phase 2), and
    // it is deliberately BEFORE the GI effect test: a card holds a picture of a
    // surface, so ANY change to what that surface looks like stales it —
    // including the ones `giMaterialChangeEffect` declines because they cannot
    // move a VOXEL (a normal map, a material nothing GI-lit wears yet; the
    // roughness and the metalness DO move one - the voxel's albedo and lobe -
    // and the edit says so, OgreMaterials.cpp's voxelInputs). It throws the cards of the instances wearing THAT material
    // back on the queue and frees no page; the counter model is
    // `gi.material_swap`'s.
    if (mSurfaceCache) mSurfaceCache->noteMaterialChanged(id);
    bool bumpVoxels = false;
    const bool seen = giMaterialChangeEffect(id, voxelInputsChanged, bumpVoxels);
    // EVERY WEARER'S BOX IS LISTED (PHOTON-7 stage 3's read F6): a material edit changes how every item wearing it looks
    // - a ray-only wearer (every mover) and a non-voxel input (a normal map) included, which no dirty path lists. The
    // GI wearers of an edit that moves a VOXEL are listed by the dirty path at their rebuild (refreshCascadesFast); every
    // other wearer is listed here, at the edit, so each wearer is listed once. Only under a live chain (the list's
    // consumers; the load path pushes every material once with nothing built, and must not walk the nodes per push).
    if (!mVctCascades.empty()) {
        for (const auto &kv : mScene.nodeRecords()) {
            const auto &n = kv.second;
            if (!n.item || n.materialRef != id) continue;
            const bool giWearer = n.scan.giKnown && (n.item->getVisibilityFlags() & kGiGeometryBit);
            if (bumpVoxels && giWearer) continue;   // the dirty path's
            appendRegion(GiRegionKind::Edit, n.item->getWorldAabb());
        }
    }
    // A VOXEL INPUT CHANGED AND NO REFRESH COVERS IT (BUGS-1 item 3): the material's row
    // still goes stale — a mover wears it today and is voxelised from that row the moment
    // it turns still. Only with a store (no store, no row).
    if (voxelInputsChanged && !bumpVoxels && !mVctMaterialRefreshOwed && vctMaterialStore())
        mVctStaleRows.push_back(id);
    if (!seen) return;
    staleProbeGrid(GiStaleReason::Material);
    if (bumpVoxels) {
        ++mGiMaterialGeneration;
        mVctMaterialRefreshOwed = true;   // see the sibling above
        mGiMaterialEdits.push_back(id);   // its wearers' boxes owe the rebuild (refreshCascadesFast)
    }
}

void PhotonComponent::staleProbeGrid(GiStaleReason why) {
    // THE SCENE'S OWN RECORD FIRST, BEFORE THE PROBE-LESS RETURN (the smoke-fix
    // hand-down, item 4). `mLastStaleReason`/`mStaleSerial` are read by
    // `giStatus()` and by every monitor row this file files — they describe why
    // the GI arm did work, which has nothing to do with whether the scene has a
    // reflection-probe grid. Written after the return, a plain VCT scene (no
    // PCC) reported `None` for ever, so a capture of a cascade scroll could not
    // even see E0's `Camera` reason it exists to report.
    mLastStaleReason = why;
    ++mStaleSerial;
    // WHICH INPUT OWES THE CAPTURE (DRAG-1). The motion deferral below holds
    // only the captures MOTION asked for; any other input still spends the
    // budget in the frame it arrives, drag or no drag.
    if (why != GiStaleReason::Moved) mProbeStaleBeyondMotion = true;
    if (!mPcc) return;
    const size_t n = mPcc->getProbes().size();
    if (mProbeSlots.size() != n) mProbeSlots.assign(n, ProbeSlot());
    for (ProbeSlot &sl : mProbeSlots) { sl.sweepPending = true; sl.staleReason = why; }
}

// WHAT THE FRAME ACTUALLY RE-CAPTURES (GiStatus::probeCapturesLastFrame).
// Counted at the last moment before the render, from the probes' own dirty
// flags, so it covers every source that can raise one — the budget, a shape
// clamp's CubemapProbe::set — rather than trusting any one of them to report
// itself. A from-scratch placement captures synchronously inside buildPcc —
// buildStart's updateAllDirtyProbes over every CANDIDATE probe, and a closing
// one of our own over the survivors once their shapes are final — bypassing
// the flags, so it reports its own count through mPlacementCapturesThisFrame.
void PhotonComponent::latchProbeCaptures(bool drawn) {
    // A SCENE NOTHING DRAWS THIS FRAME CAPTURES NO PROBES. Ogre's automatic PCC
    // captures from its own frame listener (allWorkspacesBeginUpdate) for every
    // scene in the process, but only the scenes an enabled view draws get
    // updateSceneGraph — so an undrawn scene's probe would render against a
    // light list and transforms from whenever it was last drawn. Measured (E2,
    // 2026-09-12): after a GI rebuild of the off-screen editor scene, the
    // placement's own updateAllDirtyProbes ends in clearFrameData, a same-frame
    // capture's shadow node early-outs with the sun still in its slot 0, and
    // the pass is hashed as "one directional caster, zero lights" — a PBS
    // shader that cannot compile ('lights' : no such field in 'passBuf'), and
    // the shader-cache save then crashed on the broken PSO. Paused, the probes
    // wait for the frame the scene is drawn again; nothing else is gated by
    // mPaused (the rebuild's own placement runs updateAllDirtyProbes directly).
    if (mPcc) mPcc->mPaused = !drawn;
    int captures = mPlacementCapturesThisFrame;
    mPlacementCapturesThisFrame = 0;
    if (drawn && mPcc) {
        for (const Ogre::CubemapProbe *p : mPcc->getProbes())
            if (p->mDirty && p->mEnabled) ++captures;
    }
    mProbeCapturesLastFrame = captures;
    if (captures > 0) mProbeCapturesTotal += (unsigned long long)captures;
    // THE MONITOR'S CACHE-WORK RECORD (RENDER_LOOP_MONITOR_SPEC §4.7). One
    // entry per probe that is about to capture, carrying the input change that
    // staled it — or `None`, which is the value that matters: a probe captured
    // with no recorded input change is redundant work. RECORDED, never judged.
    if (monitor::live()) {
        // A capture the PLACEMENT did (buildPcc's synchronous
        // updateAllDirtyProbes, which bypasses the dirty flags) is a build.
        if (captures > int(mProbeDirtiedThisFrame.size()))
            monitor::noteCacheWork(CacheKind::Probe, WorkReason::Build, 0, "placement",
                                   unsigned(captures - int(mProbeDirtiedThisFrame.size())));
        for (const auto &pd : mProbeDirtiedThisFrame)
            monitor::noteCacheWork(CacheKind::Probe, monitor::reasonOf(pd.second), pd.first,
                                   "capture", 6u);   // six cube faces per capture
        monitor::noteProbeCaptures(unsigned(std::max(0, captures)));
    }
    mProbeDirtiedThisFrame.clear();
}

// ---- GI internals ----
// THE REFLECTION-PROBE GRID'S PLACEMENT REGION (D4-PHOTON-TIERS). Everything from
// here to `computeProbeRegion` decides ONE thing: where a reflection-probe grid is
// placed where a technique keeps the grid (a pinned hybrid at Low or Medium). It is
// the grid's PLACEMENT REGION and NEVER a lighting volume: the voxels are
// the camera's cascade chain and nothing here reaches them. The single scene-fitted
// voxel volume this machinery used to size is deleted (the owner's law: no fixed
// GI volume, no "room" in any lighting definition); where the notes below say
// "lit volume" they describe that history, and the region they now size is the
// probe grid's.
//
// The GI-participating items' world AABBs, AFTER the two document-driven
// filters: the per-node probe-grid exclude flag, and the extent-outlier
// TRIMMING below.
//
// WHY ANY OF THIS EXISTS. Every default scene has a ground plane 200 units
// across under a handful of 1-2 unit primitives. Unioning it puts the voxel
// volume and the probe grid over 40,000 square units of empty air — the "basic
// cubemap" look GI_SPEC blamed on probe count — so an enormous piece of
// scenery must not be allowed to define the lit world on its own.
//
// WHAT WAS WRONG WITH THE FIRST ATTEMPT (the owner's regression, rig-measured
// 2026-09-07). It took the MEDIAN largest extent and DROPPED every item more
// than 4x it, and only ran at four items or more. Both halves are cliffs:
//   * a drop is binary, so an item goes from defining the volume to not
//     existing between one rebuild and the next;
//   * the median is an order statistic, so ONE added object can move it by a
//     factor of five (extents [1,1,10,10] -> median 5.5, all kept; add one more
//     1 -> median 1, both tens dropped);
//   * and the "four items or more" gate is itself a cliff by construction —
//     the scene's fourth mesh changed the answer by two orders of magnitude
//     (measured: 3 cubes -> y +-17, 4 cubes -> y +-1.1).
// The visible symptom is a scene going dark, or losing its bounce, because a
// user added an object.
//
// THE REPLACEMENT — trim, never drop; and never shrink below what is already
// lit. Three properties, each one killing one of the cliffs above:
//
//  1. A SMOOTH POPULATION SCALE. The reference size is the GEOMETRIC MEAN of
//     the items' largest extents, not the median. log(scale) is an arithmetic
//     mean, so adding one item moves it by (log e - log scale)/(n+1): bounded,
//     and it never jumps the way an order statistic does.
//  2. A CONTINUOUS PER-ITEM WEIGHT, not a verdict. w = 1 while the item is at
//     most kOutlierSoftStart scales big, 0 once it is kOutlierSoftEnd scales
//     big, smoothstep in LOG space between. An item's contribution is then
//     lerp(item clipped into the content region, item's own AABB, w) — a box
//     that morphs continuously from trimmed to whole. At w = 1 the result is
//     byte-identical to the plain union, which is the overwhelmingly common
//     case and returns early.
//  3. A HYSTERESIS FLOOR. An item that the PREVIOUS auto-resolved lit volume
//     already covered is never trimmed, whatever its weight. This is what makes
//     "add one object" incapable of collapsing a live scene's volume: the
//     ground that was lit stays lit. It resets when GI is switched off and on,
//     when the scene's bounds are typed by hand, and when the item is removed
//     or flagged out of the bounds — every deliberate user action still gets a
//     fresh, tight fit.
//     ITS ONE QUALIFIER, and it is load-bearing (see noteProbeFitVolume): the
//     floor only remembers a fit made over a real POPULATION, two items or
//     more. A scene holding nothing but a ground plane has nothing to be an
//     outlier against, so the ground IS the volume — recording that would pin
//     the default editor scene's thousand-unit ground for the session. The
//     guarantee is therefore the narrower, honest one: ONCE A SCENE HAS
//     CONTENT, adding more content can never collapse its lit volume.
//
// The document's explicit per-node exclude flag remains the deterministic
// escape hatch, and it runs BEFORE all of this: an excluded item is not in the
// population, cannot be protected by the hysteresis floor, and therefore still
// shrinks the volume the instant it is flagged.
// The PLAIN gather, before any outlier trimming: every GI item's world AABB as
// it actually is.
// AN ITEM IS A SLAB FOR AN AXIS when it is at least kSlabAspect times broader
// on BOTH other axes than it is thick on this one. Self-relative, so it is
// scale-free and population-free — a floor is a floor whatever else is in the
// scene, and nothing here reads a position or a size constant. The lit volume's
// ground clip (giItemBounds) is its ONE caller.
static bool giIsSlab(const Ogre::Aabb &a, size_t ax);

std::vector<Ogre::Aabb> PhotonComponent::giItemBoundsRaw() const {
    std::vector<Ogre::Aabb> all;
    all.reserve(mScene.nodeRecords().size());
    for (const auto &kv : mScene.nodeRecords()) {
        const Ogre::Item *item = kv.second.item;
        // (THE STILL WORLD's: a mover - GI geometry since PHOTON-7 stage 8A - fits no volume)
        if (!item || !(item->getVisibilityFlags() & kGiGeometryBit) || (item->getVisibilityFlags() & kMovableBit)) continue;
        if (kv.second.probeGridExcluded) continue;
        ++mGiAabbReads;
        // (after the scene graph — the frame's `engine.plan`, U4 stage 3 — the cached box is this frame's; the
        // recomputing read would overwrite Ogre's SoA-derived transform with its scalar recompute)
        Ogre::Item *it = const_cast<Ogre::Item *>(item);
        all.push_back(mScene.boxesCurrent() ? it->getWorldAabb() : it->getWorldAabbUpdated());
    }
    return all;
}

// THE CONTENT THE CURRENT FIT WAS MADE FOR (lane ENGINE-7 item 2). A hash of
// the gathered boxes, each quantized by its OWN largest extent — the same
// quantum the scheduler's geometry term (giGeometryKey) uses, so an idle sway or a settling physics body
// reads as "unchanged" here exactly as it does there. Order is mNodes' order,
// which is stable for a still scene.
unsigned long long PhotonComponent::giContentSignature(const std::vector<Ogre::Aabb> &boxes) {
    unsigned long long h = 1469598103934665603ull;      // FNV-1a
    const auto fold = [&h](unsigned long long v) { h ^= v; h *= 1099511628211ull; };
    for (const Ogre::Aabb &a : boxes) {
        const float quantum = giAabbQuantum(a);
        const Ogre::Vector3 mn = a.getMinimum(), mx = a.getMaximum();
        for (size_t ax = 0; ax < 3u; ++ax) {
            fold((unsigned long long)(long long)std::floor(mn[ax] / quantum));
            fold((unsigned long long)(long long)std::floor(mx[ax] / quantum));
        }
    }
    return h;
}

std::vector<Ogre::Aabb> PhotonComponent::giItemBounds() const {
    std::vector<Ogre::Aabb> all = giItemBoundsRaw();
    // What this fit is being made FOR. The memo below is keyed on it.
    mGiFitContentNow = giContentSignature(all);
    // One item IS the scene; there is no population to be an outlier against.
    mGiLastItemCount = all.size();
    // THE ANSWER ALREADY ADOPTED FOR THIS CONTENT (lane ENGINE-7 item 2, round
    // 2). Everything below is a pure function of the gathered boxes AND of the
    // volume the last fit produced — and that second input is what makes a
    // re-fit non-idempotent: an outlier the first fit trimmed sits inside the
    // volume that trim produced, so the next fit keeps it WHOLE and the volume
    // grows to hold it (Showroom 2: 48.14 -> 56.62 m, 0.376 -> 0.442 m per
    // voxel, on the second solve of an open nobody touched).
    //
    // So the fit is COMPUTED ONCE PER CONTENT and remembered: while the content
    // signature holds, every caller gets the answer that was adopted for it.
    // That is both halves of the contract in one line — no ratchet (the fit
    // cannot re-read its own output) and no oscillation (a re-solve with
    // unchanged content cannot drop a floor an earlier solve granted; arming
    // the floor on the content change alone did exactly that, 48 -> 56 -> 48,
    // which is worse than the ratchet because it takes light away one solve
    // late).
    if (mGiFitBoxesValid && mGiFitBoxesKey == mGiFitContentNow) return mGiFitBoxes;
    const auto adopt = [this](std::vector<Ogre::Aabb> out) {
        mGiFitBoxes = out;
        mGiFitBoxesKey = mGiFitContentNow;
        mGiFitBoxesValid = true;
        return out;
    };
    if (all.size() < 2u) return adopt(all);

    const size_t n = all.size();
    std::vector<float> extents(n);
    double logSum = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const Ogre::Vector3 s = all[i].getSize();
        extents[i] = std::max(std::max(std::max(s.x, s.y), s.z), 1e-4f);
        logSum += std::log(double(extents[i]));
    }
    const float scale = float(std::exp(logSum / double(n)));
    if (!(scale > 0.0f)) return adopt(all);   // degenerate (all points) — keep everything

    // The weight ramp, in log space so it is scale-invariant.
    static const float kOutlierSoftStart = 4.0f;    // content up to here
    static const float kOutlierSoftEnd   = 16.0f;   // pure scenery beyond here
    const float logStart = std::log(kOutlierSoftStart);
    const float logSpan  = std::log(kOutlierSoftEnd) - logStart;

    // THE HYSTERESIS FLOOR (property 3): items the previous auto volume covered
    // are kept whole, so ADDING an object can never take light away from
    // something that was already lit (gi.cliff's live table).
    //
    // It applies to every fit this function actually COMPUTES — which, since
    // the memo above, is one per content: the volume it reads is the one
    // adopted for the PREVIOUS content, which is exactly the question the floor
    // asks ("did this change take light away from something already lit?").
    const bool havePrev = mProbeFitVolumeValid;
    const Ogre::Vector3 prevMin = mProbeFitVolume.getMinimum();
    const Ogre::Vector3 prevMax = mProbeFitVolume.getMaximum();
    const auto coveredByPrev = [&](const Ogre::Aabb &a) {
        if (!havePrev) return false;
        const Ogre::Vector3 mn = a.getMinimum(), mx = a.getMaximum();
        return mn.x >= prevMin.x && mn.y >= prevMin.y && mn.z >= prevMin.z &&
               mx.x <= prevMax.x && mx.y <= prevMax.y && mx.z <= prevMax.z;
    };

    std::vector<float> w(n, 1.0f);
    // How far into the ramp each item is, kept because the SLAB CLIP below has
    // its own, shorter ramp over the same axis (round-2 review F2).
    std::vector<float> ramp(n, 0.0f);
    bool anyTrimmed = false;
    for (size_t i = 0; i < n; ++i) {
        const float t = (std::log(extents[i] / scale) - logStart) / logSpan;
        if (t <= 0.0f) continue;                                  // content: w = 1
        const float c = std::min(t, 1.0f);
        w[i] = 1.0f - (c * c * (3.0f - 2.0f * c));                // smoothstep
        if (coveredByPrev(all[i])) { w[i] = 1.0f; continue; }     // already lit: keep it whole
        ramp[i] = c;
        if (w[i] < 1.0f) anyTrimmed = true;
    }
    if (!anyTrimmed) return adopt(all);   // the common case: the plain union, untouched

    // THE CONTENT CORE: every item at its weight, an outlier collapsing towards
    // its own centre rather than vanishing. Continuous in w by construction —
    // and GEOMETRICALLY so, for the same reason the final morph below is: a
    // linear collapse leaves 2.4% of a 200-unit ground still measuring 5 units,
    // which would then define the "content" it is supposed to be excluded from.
    // kCoreFloor is a FRACTION of the item's own size rather than an absolute,
    // so the shape of the ramp does not depend on the scene's units.
    static const float kCoreFloor = 1e-3f;
    Ogre::Vector3 coreMin(1e30f), coreMax(-1e30f);
    for (size_t i = 0; i < n; ++i) {
        const Ogre::Vector3 c = all[i].mCenter;
        const float shrink = std::pow(kCoreFloor, 1.0f - w[i]);
        const Ogre::Vector3 h = all[i].mHalfSize * shrink;
        coreMin.makeFloor(c - h); coreMax.makeCeil(c + h);
    }
    // THE REGION an outlier is trimmed into: the core plus half of itself
    // again, so the floor a scene stands on keeps the patch under (and around)
    // the content and loses only the empty acres.
    static const float kRegionGrow = 0.5f;
    const Ogre::Vector3 grow = (coreMax - coreMin) * (kRegionGrow * 0.5f);
    const Ogre::Vector3 regionMin = coreMin - grow, regionMax = coreMax + grow;

    // THE CONTENT PATCH — what a SUPPORTING SLAB is clipped to (round-2 review
    // F2). It is the union of the items that are NOT outliers at all (w == 1),
    // i.e. the content itself, grown by a fraction of ITS OWN size — and that
    // is the whole point of computing it separately from the core above: the
    // core contains the collapsed outlier, so it carries the SLAB's own size
    // into the answer (a 1 m cube on a 200 m ground resolved to a 2 m patch and
    // on a 50 m ground to a 15 m one — the same scene, three answers). Nothing
    // below reads the slab's extent.
    //
    // THE MARGIN IS A FRACTION OF THE CONTENT'S SMALLEST EXTENT, and that
    // choice is measured rather than tasteful. A patch that ends exactly on the
    // content's own boundary takes the floor's bounce away with the acres: on a
    // bare scene — one 2 m crate on the default ground, the case
    // scripting.e2e.live_texture_pixels photographs — the crate's lit surface
    // reads 83 of 255 with a volume its own size, 162 at twice it, 179 at four
    // times and 220 with the whole 46 m the old fit gave it (GI off reads 83,
    // i.e. at its own size the bounce contributes NOTHING). So the patch has to
    // reach a real distance past the content, and the honest scale for "how far
    // does a floor's bounce matter" is the content's own SMALLEST dimension —
    // its height, for anything standing on the ground — not its footprint,
    // which would grow a room's patch by the width of the room.
    //
    // Half of it, each side: a 2 m crate gets a 4 m patch (162, the bounce back
    // within a point of what it was) and an 18 m room whose storey is 4.75 m
    // gets 2.4 m of floor past its walls. Nothing here reads the slab.
    static const float kSlabPatchMargin = 0.5f;    // x the content's smallest extent, a side
    Ogre::Vector3 contentMin(1e30f), contentMax(-1e30f);
    bool haveContent = false;
    for (size_t i = 0; i < n; ++i) {
        if (w[i] < 1.0f) continue;
        contentMin.makeFloor(all[i].getMinimum());
        contentMax.makeCeil(all[i].getMaximum());
        haveContent = true;
    }
    Ogre::Vector3 patchMin = coreMin, patchMax = coreMax;
    if (haveContent) {
        const Ogre::Vector3 csize = contentMax - contentMin;
        const float reach = kSlabPatchMargin *
                            std::max(std::min(std::min(csize.x, csize.y), csize.z), 1e-4f);
        patchMin = contentMin - Ogre::Vector3(reach);
        patchMax = contentMax + Ogre::Vector3(reach);
    }
    // THE GEOMETRIC BLEND between two boxes, by `k` (0 = a, 1 = b): sizes
    // interpolated in LOG space and centres linearly, which is exactly what the
    // outlier morph below does and for the reason stated there (a linear blend
    // of a 2-unit box and a 200-unit one spends almost all of its travel near
    // the large end). Shared so the two paths cannot drift apart.
    const auto blendBoxes = [](const Ogre::Vector3 &amn, const Ogre::Vector3 &amx,
                               const Ogre::Vector3 &bmn, const Ogre::Vector3 &bmx, float k) {
        Ogre::Vector3 omn, omx;
        for (size_t ax = 0; ax < 3u; ++ax) {
            const float ac = 0.5f * (amn[ax] + amx[ax]), ah = 0.5f * (amx[ax] - amn[ax]);
            const float bc = 0.5f * (bmn[ax] + bmx[ax]), bh = 0.5f * (bmx[ax] - bmn[ax]);
            const float eps = 1e-4f;
            const float c = ac + (bc - ac) * k;
            const float h = std::exp(std::log(std::max(ah, eps)) * (1.0f - k) +
                                     std::log(std::max(bh, eps)) * k);
            omn[ax] = c - h; omx[ax] = c + h;
        }
        return std::make_pair(omn, omx);
    };

    std::vector<Ogre::Aabb> out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        const Ogre::Vector3 mn = all[i].getMinimum(), mx = all[i].getMaximum();
        if (w[i] >= 1.0f) { out.push_back(all[i]); continue; }
        // WHAT THE GROUND SUPPORTS, AND NO MORE (UNPIN-1's measurement, lane
        // ENGINE-4 item 5). An oversized item that is a SLAB — a self-relative
        // shape test of this ONE item, and the only thing read here: no
        // position, no size constant, no world origin — is
        // the thing the rest of the scene stands on. Its extent past the
        // content is empty ground, and lighting it costs resolution: on the
        // three shipped rooms the morph below left the 100 m default ground
        // measuring +-20.6 m around an 18 m room (41.3 m of volume at 0.32 m
        // per voxel, with visible cone-trace banding), +-18.3 around 24, and
        // +-32.5 around 48 — roughly twice the room, every time, and exactly
        // the room once the ground was hidden.
        //
        // So a slab contributes on its BROAD axes only where the content is:
        // clipped to the content core, which is the same box the trim region
        // below is grown from. Its THIN axis is kept whole, because that is the
        // surface itself — the floor stays in the volume, it just stops
        // reaching past the walls. Non-slab outliers (a big prop, an imported
        // vehicle) keep the geometric morph: they are content, not scenery.
        size_t thin = 3u;
        for (size_t ax = 0; ax < 3u; ++ax)
            if (giIsSlab(all[i], ax) &&
                (thin == 3u || all[i].mHalfSize[ax] < all[i].mHalfSize[thin]))
                thin = ax;
        if (thin != 3u) {
            Ogre::Vector3 smn = mn, smx = mx;
            for (size_t ax = 0; ax < 3u; ++ax) {
                if (ax == thin) continue;
                smn[ax] = std::max(smn[ax], patchMin[ax]);
                smx[ax] = std::min(smx[ax], patchMax[ax]);
                if (smn[ax] > smx[ax]) {                  // no overlap: a point at the patch
                    const float c = std::min(std::max(all[i].mCenter[ax], patchMin[ax]), patchMax[ax]);
                    smn[ax] = smx[ax] = c;
                }
            }
            // CONTINUOUS AT THE RAMP ENTRANCE (round-2 review F2). Clipping a
            // slab the instant its weight leaves 1 would be a cliff of exactly
            // the kind the trim was rewritten to remove: a floor sitting near
            // kOutlierSoftStart would snap between WHOLE and FOOTPRINT when one
            // prop is added, and that snap is a GI brightness jump plus a full
            // re-voxelise. So the clip has its own ramp over the FIRST QUARTER
            // of the trim's — geometric, like every other blend here — and by
            // the time an item is a quarter of the way to "pure scenery" it is
            // the footprint, which is where every real ground plane already is
            // (the 100 m default ground in an 18 m room sits at 0.62 of the
            // trim ramp, and on a bare 100 m ground under one 2 m crate at
            // 0.41). The width is a MEASURED choice, not a taste: at a quarter
            // the ramp a 50 m ground under that same crate sat at 0.16, i.e.
            // inside the blend, and answered 5.53 m where the 100 m and 200 m
            // grounds both answered 2.23 — the slab size leaking back in
            // through the blend, which is the very thing the patch removes. A
            // tenth puts every one of them past the blend and leaves the
            // transition continuous, which is what it is for.
            static const float kSlabClipRamp = 0.1f;
            const float k = std::min(ramp[i] / kSlabClipRamp, 1.0f);
            const float kb = k * k * (3.0f - 2.0f * k);           // smoothstep
            const auto blended = blendBoxes(mn, mx, smn, smx, kb);
            out.push_back(Ogre::Aabb::newFromExtents(blended.first, blended.second));
            continue;
        }
        // The trimmed box...
        Ogre::Vector3 tmn = mn, tmx = mx;
        tmn.makeCeil(regionMin);  tmx.makeFloor(regionMax);
        for (size_t ax = 0; ax < 3u; ++ax)
            if (tmn[ax] > tmx[ax]) {                 // wholly outside the region
                const float c = all[i].mCenter[ax];  // ...keep it as a point there
                tmn[ax] = tmx[ax] = std::min(std::max(c, regionMin[ax]), regionMax[ax]);
            }
        // ...morphed back towards the whole one by w. The SIZE is interpolated
        // GEOMETRICALLY, not linearly, and that is not decoration: this
        // interpolates between a 2-unit box and a 200-unit one, and a linear
        // blend spends most of its travel near the large end (at w = 0.02 a
        // linear blend of 200 still measures 4 units of ground, i.e. twice the
        // content). Geometrically the RATIO moves smoothly instead, which is
        // exactly the quantity "no order-of-magnitude collapse" is about —
        // measured on the ground-plus-N-cubes table, the same step went from
        // 6.5x to 1.1x. Centres move linearly: they are bounded by the region
        // either way, and a geometric mean of a coordinate is meaningless.
        Ogre::Vector3 fmn, fmx;
        for (size_t ax = 0; ax < 3u; ++ax) {
            const float tc = 0.5f * (tmn[ax] + tmx[ax]), th = 0.5f * (tmx[ax] - tmn[ax]);
            const float fc = all[i].mCenter[ax],         fh = all[i].mHalfSize[ax];
            const float c = tc + (fc - tc) * w[i];
            const float eps = 1e-4f;
            const float h = std::exp(std::log(std::max(th, eps)) * (1.0f - w[i]) +
                                     std::log(std::max(fh, eps)) * w[i]);
            fmn[ax] = c - h; fmx[ax] = c + h;
        }
        out.push_back(Ogre::Aabb::newFromExtents(fmn, fmx));
    }
    return adopt(out);
}

// THE GEOMETRY SIGNATURE (audit D4; ENGINE-UPGRADE-U4 stage 3: ORDER-FREE AND
// INCREMENTAL). Each GI item contributes one term — FNV-1a over its id and its
// world box quantised to a 64th of its OWN size — and the signature is their SUM
// (mod 2^64): order-free, so a frame that wrote K items re-reads those K (the
// scene's signature name list, fed by the same door that names the scans) and
// replaces their terms, instead of one getWorldAabbUpdated per GI item on every
// frame the movement epoch moved. A full pass is taken when the scene owes one
// (the item set changed, a node died, a nodeless write, an incomplete change set)
// or the mode changed. The arm `gi.geomSigParity` recomputes the whole sum after
// every pass and counts a miss where they differ (the guard). Only equality over
// time is read (planGi's geometry term), so the value's form is free.
//
// (The MOVEMENT SCAN — ensureGiWalk/walkItems — is deliberately NOT folded in:
// its `mGiMovedBoxes` are per FRAME and are consumed by the probe budget inside
// `renderOneFrame`, while this is read by the mirror BEFORE it, after the mirror
// has written this frame's transforms. One walk serving both would answer at two
// different epochs in the same frame.)
namespace {
/// One item's term, or false when the item is not in the signature: it bounces
/// light, or is a mover because the user has hold of it.
///
/// A PROMOTED DRAG MOVER STAYS IN THIS SIGNATURE (MOVER-1), and it has to. The
/// host's settle gate measures STABILITY of exactly this hash: an object that
/// dropped out of it while being dragged would make the scene look still from the
/// mirror's side, and the full re-solve the gate fires after GiPlan::kStableFrames
/// would land in the MIDDLE of the gesture — the hitch the whole mobility design
/// exists to avoid. At the gesture's end the term is exactly the term the same
/// pose would have had without the promotion.
/// `current`: the scene graph has made this frame's world boxes (after updateSceneGraph): the cached SoA box, no
/// recompute (U4 stage 3); else the recomputing read (a scene no view draws this frame).
template <class NodeT>
bool geomSigTerm(NodeT &n, unsigned long long &term, unsigned long long &reads, bool current) {
    const Ogre::Item *item = n.item;
    // (a MOVABLE is GI geometry by region since PHOTON-7 stage 8A, and its motion is the region list's, never the
    // scheduler's: out of the term, as before; a still the gesture holds stays in it)
    if (!item || n.itemSlot == size_t(-1) || !(item->getVisibilityFlags() & kGiGeometryBit) || n.movable)
        return false;
    Ogre::Item *it = const_cast<Ogre::Item *>(item);
    ++reads;   // an item box read, whichever form (the rows count the signature's reads)
    const Ogre::Aabb a = current ? it->getWorldAabb() : it->getWorldAabbUpdated();
    const Ogre::Vector3 mn = a.getMinimum(), mx = a.getMaximum();
    const float quantum = PhotonComponent::giAabbQuantum(a);
    unsigned long long h = 1469598103934665603ull;
    const auto fold = [&h](unsigned long long v) { h ^= v; h *= 1099511628211ull; };
    fold((unsigned long long)n.selfId);
    for (size_t ax = 0; ax < 3u; ++ax) {
        fold((unsigned long long)(long long)std::floor(mn[ax] / quantum));
        fold((unsigned long long)(long long)std::floor(mx[ax] / quantum));
    }
    term = h;
    return true;
}
}   // namespace

void PhotonComponent::computeGiGeometrySignature() const {
    const auto tSig = std::chrono::steady_clock::now();
    const unsigned long long epoch = mScene.transformEpoch();
    const bool current = mScene.boxesCurrent();
    const bool full = !mGeomSigValid || mGeomSigMode != mGi.mode || mScene.geomSigFullOwed();
    if (full) {
        if (++mGeomSigGen == 0u) mGeomSigGen = 1u;   // a node's term counts only in its generation
        unsigned long long sum = 0ull;
        for (auto *np : mScene.itemNodes()) {          // the item index, not the map (D4)
            unsigned long long term = 0ull;
            if (geomSigTerm(*np, term, mGiAabbReads, current)) {
                np->geomSigTerm = term;
                np->geomSigGen = mGeomSigGen;
                sum += term;
            } else {
                np->geomSigGen = 0u;
            }
        }
        mGeomSig = sum;
        ++mGeomSigFullPasses;
    } else {
        // THE WRITTEN NODES ONLY: each named node's old term (if it counted) out, its new one (if it counts) in.
        unsigned long long sum = mGeomSig;
        for (auto *np : mScene.geomSigNames()) {
            if (np->geomSigGen == mGeomSigGen) sum -= np->geomSigTerm;
            unsigned long long term = 0ull;
            if (geomSigTerm(*np, term, mGiAabbReads, current)) {
                np->geomSigTerm = term;
                np->geomSigGen = mGeomSigGen;
                sum += term;
            } else {
                np->geomSigGen = 0u;
            }
        }
        mGeomSig = sum;
    }
    const_cast<OgreScene &>(mScene).tookGeomSigNames();
    if (mEngine && mEngine->armRegistry().on(ArmId::GiGeomSigParity)) {
        unsigned long long whole = 0ull, reads = 0ull;
        for (auto *np : mScene.itemNodes()) {
            unsigned long long term = 0ull;
            if (geomSigTerm(*np, term, reads, current)) whole += term;
        }
        ++mGeomSigChecks;
        if (whole != mGeomSig) ++mGeomSigMisses;
    }
    mGeomSigEpoch = epoch;
    mGeomSigMode = mGi.mode;
    mGeomSigValid = true;
    const_cast<PlanLog &>(mPlanLog).signatureMicros =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - tSig).count();
}

void PhotonComponent::noteProbeFitVolume(const Ogre::Aabb &fitted, bool automatic) {
    mProbeFitVolume = fitted;
    // THE FLOOR ONLY REMEMBERS A REAL POPULATION, and this qualifier is the
    // difference between a useful hysteresis and a broken heuristic.
    //
    // A scene with ONE GI item has nothing to be an outlier against, so
    // giItemBounds keeps it whole and the volume is that object — for the
    // DEFAULT EDITOR SCENE that object is the ground, and the volume is a
    // thousand units across. Recording that as "what is already lit" would
    // protect the ground for the rest of the session: every cube the user then
    // added would be lit inside a 1000-unit voxel volume, which is the state
    // the trimming exists to prevent (caught by scripting.e2e.gi_bounds, which
    // measured exactly that: extent 1088 where it expects < 30).
    //
    // So the floor guarantees the narrower, honest thing: ONCE A SCENE HAS
    // CONTENT, adding more content can never collapse its lit volume. The very
    // first object to appear in an empty-but-for-scenery scene legitimately
    // re-centres the volume onto it, and that is the heuristic working.
    mProbeFitVolumeValid = automatic && mGiLastItemCount >= 2u;
    // THE MEMO IS NOT TOUCHED HERE, and that is the load-bearing half: every
    // re-solve is a teardown followed by a build, and the teardown comes
    // through this function with `automatic` false (the zero volume at the top
    // of rebuildGi). Dropping the memo there made the "unchanged content" test
    // fail on every re-solve — measured on a Showroom 2 open, which fits the
    // SAME 16-item signature seven times — so the floor read its own output
    // again and the volume grew 48.10 -> 56.62. The memo is keyed on the
    // content and nothing else, because nothing else changes the answer.
}

bool PhotonComponent::probeRegionPinned() const {
    const Vec3 &a = mGi.testProbeRegionMin, &b = mGi.testProbeRegionMax;
    return a.x != b.x || a.y != b.y || a.z != b.z;
}

// THE CEILING ON THE AUTOMATIC PROBE REGION, kProbeGridFitMax (SMOKE_FIX S14 /
// LIGHTING_PIPELINE_AUDIT L4.1; renamed by D4-PHOTON-TIERS). A PLACEMENT
// HEURISTIC PENDING A9 — never a lighting volume.
//
// WHAT IT IS FOR: a scene that is one kilometre-wide ground plane has nothing to
// trim (one item is no population), so without a ceiling its probe grid spreads
// eighteen probes 346 m apart, nine of them under a solid floor. The ceiling
// holds the region to a 64 m window, IN METRES and not per cell, so a tier
// switch never moves where the probes stand. The window is CENTRED ON THE
// CONTENT (giContentCentre: the mean of the centres of the items that fit inside
// the ceiling, i.e. everything that is not scenery), then slid to stay inside
// the union. It never touches a suite's pinned region.
//
// WHAT IT IS NOT: the camera-centred probe window A9 owes (walk out of this window
// and there are no probes, only the cones and the sky).
bool PhotonComponent::giContentCentre(float maxEdge, Ogre::Vector3 &centre) const {
    Ogre::Vector3 sum(0.0f);
    size_t n = 0;
    for (const auto &kv : mScene.nodeRecords()) {
        const Ogre::Item *item = kv.second.item;
        if (!item || !(item->getVisibilityFlags() & kGiGeometryBit) || (item->getVisibilityFlags() & kMovableBit)) continue;
        if (kv.second.probeGridExcluded) continue;
        ++mGiAabbReads;
        Ogre::Item *it = const_cast<Ogre::Item *>(item);   // (cached after the scene graph, as giItemBounds)
        const Ogre::Aabb a = mScene.boxesCurrent() ? it->getWorldAabb() : it->getWorldAabbUpdated();
        const Ogre::Vector3 size = a.getSize();
        if (std::max(std::max(size.x, size.y), size.z) > maxEdge) continue;   // scenery
        sum += a.mCenter;
        ++n;
    }
    if (!n) return false;
    centre = sum / float(n);
    return true;
}

void PhotonComponent::clampProbeRegion(Ogre::Vector3 &mn, Ogre::Vector3 &mx) const {
    // A constant, and `testProbeGridFitMax` a suite's lever over it (negative =
    // this value). Nothing a user can reach varies it.
    static const float kProbeGridFitMax = 64.0f;
    const float maxEdge = mGi.testProbeGridFitMax < 0.0f ? kProbeGridFitMax
                                                       : mGi.testProbeGridFitMax;
    if (!(maxEdge > 0.0f)) return;
    const Ogre::Vector3 size = mx - mn;
    if (size.x <= maxEdge && size.y <= maxEdge && size.z <= maxEdge) return;

    Ogre::Vector3 centre = (mn + mx) * 0.5f;
    Ogre::Vector3 content;
    if (giContentCentre(maxEdge, content)) centre = content;

    const float half = maxEdge * 0.5f;
    for (size_t ax = 0; ax < 3u; ++ax) {
        if (mx[ax] - mn[ax] <= maxEdge) continue;
        float lo = centre[ax] - half, hi = centre[ax] + half;
        if (lo < mn[ax]) { lo = mn[ax]; hi = lo + maxEdge; }   // slide, never shrink
        if (hi > mx[ax]) { hi = mx[ax]; lo = hi - maxEdge; }
        mn[ax] = std::max(lo, mn[ax]);
        mx[ax] = std::min(hi, mx[ax]);
    }
}

bool PhotonComponent::computeProbeRegion(Ogre::Vector3 &mn, Ogre::Vector3 &mx) const {
    const Vec3 &a = mGi.testProbeRegionMin, &b = mGi.testProbeRegionMax;
    if (probeRegionPinned()) {
        mn = Ogre::Vector3(std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z));
        mx = Ogre::Vector3(std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z));
        return true;
    }
    const std::vector<Ogre::Aabb> items = giItemBounds();
    if (items.empty()) return false;
    mn = Ogre::Vector3(1e30f); mx = Ogre::Vector3(-1e30f);
    for (const Ogre::Aabb &aabb : items) {
        mn.makeFloor(aabb.getMinimum());
        mx.makeCeil(aabb.getMaximum());
    }
    clampProbeRegion(mn, mx);
    // THE MARGIN IS ONE CELL AT THE TIER'S FINEST DENSITY (P1a's one-cell slack):
    // the region's extent over the resolution of the tier's innermost cascade
    // (giQualityFacts — 64 at Low and Medium, 128 at High and Epic, the densities
    // the deleted single volume used, so no placement moved with it). A surface
    // lying exactly on the union's face stays inside the region. It is small on
    // purpose — an over-inflated region moves the probe's parallax hit far enough
    // from the cone hit that `getPccVctBlendWeight` hands the pixel to the cone
    // and the probe reflection vanishes (gi.pcc_bounds: the old 10 % margin killed
    // the reflection between 1.0 and 1.3 units).
    const float kProbeRegionMarginDivisions =
        float(std::max(giQualityFacts(mGi.quality).cascades[0].resolution, 1));
    const Ogre::Vector3 size = mx - mn;
    Ogre::Vector3 margin = size / kProbeRegionMarginDivisions;
    // Degenerate axes (a single ground plane is flat in Y) get a real one from
    // the scene's own scale rather than a magic constant.
    const float maxExtent = std::max(std::max(size.x, size.y), size.z);
    const float floorMargin = std::max(maxExtent / kProbeRegionMarginDivisions, 1e-3f);
    for (size_t a = 0; a < 3u; ++a) margin[a] = std::max(margin[a], floorMargin);
    mn -= margin; mx += margin;
    return true;
}

// THE ONE SHAPE READING LEFT IN THIS FILE (ENGINE-4 item 5's ground clip).
//
// An item is a SLAB for an axis when it is at least this many times broader on
// BOTH other axes than it is thick on this one. Self-relative, so it is
// scale-free and population-free: nothing about the rest of the scene can make
// a floor stop being a floor, and nothing here reads a position, a count or a
// world origin. Its ONE caller is `giItemBounds`, which clips an oversized slab
// to the content it supports — a statement about ONE item's own shape, not
// about the layout of a scene and not about any enclosure.
//
// 2.0 IS MEASURED, not chosen. The two populations it has to separate, taken
// from the shapes the suites and the shipped samples actually contain:
//   floors and walls    gi.pcc_bounds' THICK room — a 1.4 m wall over a 5 m
//                       storey — is the slimmest real one at 3.57; the thin
//                       rooms are 12.5, a ground plane is hundreds;
//   everything else     a column or pillar is 1.00 whatever its size (square
//                       cross-section, by definition), an imported car 1.36,
//                       a sofa ~1.1.
// So the honest split is the geometric middle of 1.36 and 3.57, and it costs
// 1.8x of margin on the slab side and 1.5x on the other.
//
// (THE ROOM-MEASURING PROBE RULE THAT USED TO LIVE HERE IS GONE — lane R5-ROOM,
// 2026-09-15, owner+lead joint decision "no room in any definition", PHOTON_SPEC
// §13. `computeProbeRegion` read the LAYOUT of a scene's items — facing slabs,
// covering faces, an enclosed-axis count — to decide both where the probe grid
// lived and whether it was built at all. No lighting decision may test for a
// room, an enclosure, a wall or an axis count: the replacement is what each
// probe SEES, measured from its own captured depth, and it is in `buildPcc`.)
static const float kSlabAspect = 2.0f;
static bool giIsSlab(const Ogre::Aabb &a, size_t ax) {
    const size_t o1 = (ax + 1u) % 3u, o2 = (ax + 2u) % 3u;
    const float thin  = std::max(a.mHalfSize[ax], 1e-5f);   // a plane has zero
    const float broad = std::min(a.mHalfSize[o1], a.mHalfSize[o2]);
    return broad > 0.0f && broad >= kSlabAspect * thin;
}

// THE PARALLAX SHAPE CANNOT BE BIGGER THAN THE SPACE THE PROBES LIVE IN
// (FIX WAVE defect A2, 2026-09-07).
//
// `PccPerPixelGridPlacement::buildEnd` shrink-fits every probe from ONE 1x1
// AVERAGED depth value per cube face: `0.5 * fDist / fApproxDist`, where
// fApproxDist is measured to the region box (OgrePccPerPixelGridPlacement.cpp,
// processProbeDepth). Averaging one ratio over a 90-degree face is only well
// behaved when the face sees a wall. Put anything between the probe and the
// wall — the Grand Showroom's columns, a partition, a parked car — and the
// average is pulled towards the NEAR object on some faces and towards the
// FAR wall on others, and the reconstructed box comes out far larger than the
// room: measured on the shipped Showroom, shapes reaching +-23.68 units in a
// room spanning +-12.25.
//
// Downstream that is not a soft error. `getPccVctBlendWeight` compares the hit
// the oversized parallax box reconstructs against the VCT cone hit, finds them
// further apart than the trust window, and hands the pixel to cone tracing —
// which in an interior is black. The artifact is hard-edged and quantized to
// the Forward+ cluster grid, because the trust test flips per cluster cell,
// which is exactly how the owner saw it: black rectangles crawling over the
// metal as the camera moves.
//
// A parallax box larger than the probe REGION is never right — the region IS
// the space the grid was placed in, i.e. the scene's own fitted box, and a
// reflection reprojected onto a box bigger than everything the renderer knows
// about is reprojecting onto nothing. So every fitted shape is clamped into it,
// per axis. This does not fight the shrink-fit: a shape that fits inside the
// region is untouched, which is the case for every probe in a plain empty room.
//
// IT RUNS AFTER THE DEPTH RULE HAS ALREADY READ THE FIT (R5-ROOM), and that
// order is load-bearing in both directions: this clamp is what makes an
// unshrunk box harmless, and it is also what makes an unshrunk box
// indistinguishable from a shrunk one — so the rule that decides which probes
// are worth keeping reads the placement's own ratios BEFORE this runs.
//
// Ogre's own bookkeeping is respected rather than poked around: the shape is
// re-published through `CubemapProbe::set`, keeping the probe's camera
// position, influence AREA, inner region and orientation exactly as the
// placement left them. It also raises `mDirty`, so the clamped probes
// re-capture on the next frame, which is what we want anyway.
//
// AND THE RE-PUBLISH SAYS SO (lane SKY-FALLBACK-1, second read). `set` used to
// re-apply its own 1.005 padding to anything it was handed, so this function
// divided both boxes by a copy of that constant on the way in — a private
// number copied out of the pin, and a divide-then-multiply round trip that is
// not even bit-exact. fork 618d95cca (was 0049) gave `set` a `bValuesAlreadyPadded`
// argument for exactly this: these ARE the probe's own boxes, padding included,
// so they are handed back as they are and the constant is gone.
void PhotonComponent::clampProbeShapesToRegion(const Ogre::Aabb &region) {
    if (!mPcc) return;
    // The clamp target is the region grown slightly. Clamping to the region
    // EXACTLY puts a box face on the floor plane the region was pulled in to,
    // and a parallax ray that leaves a surface lying in its own box face
    // reprojects at ~zero distance: measured on the Grand Showroom, an exact
    // clamp stippled the polished floor (min luminance 0.320 -> 0.260 with
    // visible scan-line noise). Upstream pads its own fit by 1% for the same
    // reason (OgrePccPerPixelGridPlacement.cpp "// Padding").
    static const float kClampPad = 1.05f;
    const Ogre::Aabb padded(region.mCenter, region.mHalfSize * kClampPad);
    const Ogre::Vector3 rmn = padded.getMinimum(), rmx = padded.getMaximum();
    const Ogre::CubemapProbeVec &probes = mPcc->getProbes();
    mProbesClampedToRegion = 0;
    for (size_t i = 0; i < probes.size(); ++i) {
        Ogre::CubemapProbe *p = probes[i];
        const Ogre::Aabb shape = p->getProbeShape();
        Ogre::Vector3 smn = shape.getMinimum(), smx = shape.getMaximum();
        Ogre::Vector3 cmn = smn, cmx = smx;
        cmn.makeCeil(rmn); cmx.makeFloor(rmx);
        // Degenerate only if the fit ran off the region entirely on some axis.
        // Keep a real box there rather than an inverted one: the probe's own
        // camera position is inside the region by construction, so collapsing
        // onto it is the honest fallback.
        const Ogre::Vector3 cam = p->getProbeCameraPos();
        bool changed = false, degenerate = false;
        for (size_t ax = 0; ax < 3u; ++ax) {
            if (!(cmn[ax] < cmx[ax])) {
                const float c = std::min(std::max(cam[ax], rmn[ax]), rmx[ax]);
                const float h = std::max((rmx[ax] - rmn[ax]) * 0.01f, 1e-3f);
                cmn[ax] = std::max(c - h, rmn[ax]); cmx[ax] = std::min(c + h, rmx[ax]);
                degenerate = true;
            }
            if (cmn[ax] != smn[ax] || cmx[ax] != smx[ax]) changed = true;
        }
        if (!changed) continue;
        // COUNTED, not just logged (2026-09-07). Every clamp here is a probe
        // whose depth-readback shrink-fit came back with a box outside the
        // space the grid was fitted to — i.e. one 1x1 averaged sample per cube
        // face that meant nothing, which is what a room with anything standing
        // in it produces. giStatus reports the count so "the fit is degenerate
        // in this scene" is a number the author can see, instead of a fact
        // buried behind an environment variable.
        ++mProbesClampedToRegion;
        const Ogre::Aabb area = p->getArea();
        const Ogre::Aabb clamped = Ogre::Aabb::newFromExtents(cmn, cmx);
        p->set(cam, area, p->getAreaInnerRegion(), p->getOrientation(), clamped,
               /*bValuesAlreadyPadded*/ true);   // fork 618d95cca (was 0049)
    }
}

void PhotonComponent::invalidateGiCaches(const Ogre::Aabb *where, bool geometryVoxelsChanged, GiRegionKind kind) {
    // INSIDE A STRUCTURE EDIT (beginStructureEdit) the cache invalidation and the staged build's rewind are
    // collected and applied once at its end; the changed BOX is noted now, per edit (the cascades each
    // need their own). Outside one, applied at once — as every caller has always had it.
    const bool restart = !mInGiStage;
    if (mScene.inStructureEdit()) {
        mGiInvalidationPending = true;
        mGiRestartPending = mGiRestartPending || restart;
    } else {
        applyGiInvalidation(restart);
    }
    if (geometryVoxelsChanged) {
        noteGiCascadeDirty(where, nullptr, kind);
        noteScrollEdit(where);    // ...and a scroll in flight whose TARGET it reaches (ENGINE-UPGRADE-U5)
    }
}

void PhotonComponent::invalidateGiCachesListed(const Ogre::Aabb &listed) {
    const bool restart = !mInGiStage;
    if (mScene.inStructureEdit()) {
        mGiInvalidationPending = true;
        mGiRestartPending = mGiRestartPending || restart;
    } else {
        applyGiInvalidation(restart);
    }
    noteGiCascadeDirty(nullptr, &listed);
    noteScrollEdit(nullptr);
}

// THE WALK, ABSORBED (ENGINE-UPGRADE-2B stage 2): the scene's walk records what it found
// (PhotonComponent::WalkRecord) and the component folds it into its own state — the flags its
// consumers clear when they spend them, the promoted movers, the boxes the cascades owe (merged
// in walk order, as the walk used to merge them itself), the AABB reads it reports.
void PhotonComponent::absorbWalk(const WalkRecord &w) {
    if (w.probeOnlyChanged) mProbeOnlyChanged = true;
    if (w.itemsAppeared) mGiItemsAppeared = true;
    mGiAabbReads += w.aabbReads;
    mDragMovers.insert(mDragMovers.end(), w.promoted.begin(), w.promoted.end());
    for (const Ogre::Aabb &box : w.cascadeDirty) {
        noteGiCascadeDirty(&box);
        noteScrollEdit(&box);     // ENGINE-UPGRADE-U5: the target box the dirty path cannot see
    }
    mGiItemDirtyBoxes.insert(mGiItemDirtyBoxes.end(), w.itemDirty.begin(), w.itemDirty.end());
}

void PhotonComponent::structureEditClosed() {
    if (!mGiInvalidationPending) return;
    const bool restart = mGiRestartPending && !mInGiStage;
    mGiInvalidationPending = mGiRestartPending = false;
    applyGiInvalidation(restart);
}

void PhotonComponent::applyGiInvalidation(bool restartStagedBuild) {
    mScene.countGiInvalidation();
    // EVERY STRUCTURAL CHANGE TO THE SCENE FUNNELS THROUGH HERE — a mesh
    // attached or detached, a node destroyed, a material or texture replaced,
    // a light removed. It deliberately does NOT touch the cached lamp maps any
    // more (ENGINE_CACHE_POLICY_SPEC P3): the caster scan sees an attach, a
    // detach, a removal or a visibility edge by itself, per LIGHT, in the frame
    // it happens (OgreScene::collectShadowCacheFrame) — funnelling them through
    // here re-rendered every lamp in the scene for a prop spawned in one room.
    // The depth-relevant edits the scan cannot see (material parameters, new
    // vertex data) flag their items themselves (noteShadowShapeChanged,
    // updateMeshVertices).
    if (mGi.mode == GiMode::Vct || mGi.mode == GiMode::VctPccHybrid)
        mGiCachesDirty = true;   // VCT never dereferences stale keys: the flush
                                 // rebuilds the whole arm from scratch — or,
                                 // under a cascade chain, marks the cascades the
                                 // change reaches and keeps everything else (G1)
    // ...AND A STAGED BUILD DESCRIBES A SCENE THAT NO LONGER EXISTS
    // (OPEN_COVER_SPEC §2 A). The stages run in later frames against the box the
    // SCOUT was fitted to, so a spawn between two of them would place the probe
    // grid over the world as it was before the spawn — measured as
    // `scripting.e2e.page_gi`'s 0 probes kept of 18 when a cube arrived after
    // the chain. So the machine REWINDS to its first stage and re-photographs
    // the space; it does NOT stop. Never from INSIDE a stage: those legitimately
    // touch the arm they are building.
    if (restartStagedBuild) restartStagedProbeBuild();
    // (THE CHAIN'S `itemsStale` IS GONE, ATOM P4b. It closed a window in which a
    // scroll rebuild could dereference a dead `Item*` still attached to a
    // cascade's voxeliser; a voxeliser holds no Item* any more - the gather reads
    // the GPU scene, whose slot for a dead item is gone - so there is no window.)
}

// WHERE the scene changed, for the per-cascade dirty path (G1). A cascade is
// only re-voxelised when its own box can see the change, so an edit in one
// corner of a scene costs the cascades that reach that corner and nothing else.
// A null box is "somewhere": the whole chain owes a rebuild, which the scheduler
// still spends one per frame.
void PhotonComponent::clearCascadeDirtyUnion() {
    mGiDirtyCollapsed = false;
    mGiDirtyListMerged = false;
    mGiDirtySumVolume = 0.0;
    mGiDirtyReach = 0u;
    mGiDirtyMembers.clear();
    mGiDirtyMemberMaterial.clear();
    mGiDirtyMaterialMembers = 0;
}

void PhotonComponent::clearCascadeDirty() {
    mGiCascadeDirtyBoxes.clear();
    mGiCascadeDirtyAll = false;
    clearCascadeDirtyUnion();
}

void PhotonComponent::noteGiCascadeDirty(const Ogre::Aabb *box, const Ogre::Aabb *listed, GiRegionKind kind) {
    if (mVctCascades.empty()) return;          // no chain: nothing to describe
    // THE EDIT'S REGION (PHOTON-7 stage 3): every box the dirty path is told is the changed-region list's, as told -
    // never a merged or collapsed one; "somewhere" is the list's overflow - unless the caller knows where (`listed`:
    // the voxeliser is told "somewhere" for its own reasons, the list the box - stage 3's read F3). Its kind as told
    // (an Edit, or a coverage-keeping swap's Material).
    if (box) appendRegion(kind, *box);
    else if (listed) appendRegion(kind, *listed);
    else noteRegionOverflow(kGiRegionOverflowSomewhere);
    if (mGiCascadeDirtyAll) return;            // already the strongest statement
    if (!box) { clearCascadeDirty(); mGiCascadeDirtyAll = true; return; }
    // THE RUNNING UNION AND THE COLLAPSE (ENGINE-UPGRADE-U4 decision 12.2). The voxeliser's cost is the VOLUME a box
    // covers, so the list of boxes earns its keep only while the union of what it holds is much larger than their
    // sum: once union.volume <= 2 x sum(list volumes) the list IS the union (one box), and every further box this
    // mark merges into it alone — O(1), where the cap-16 merge below is O(16) per box (10k moved leaves = 160k
    // merges). A box's volume is taken with each extent at least the finest cascade's cell (a flat box still covers
    // a voxel layer: plain volume would read every coplanar box as zero).
    // ...AND THE UNION MARKS NO CASCADE ITS MEMBERS DO NOT (gi.cascades' flat clusters: two far-apart groups of
    // movers are dense along their slab, and the slab crosses the inner cascades between them). The marks are the
    // list's one consumer (markDirtyCascadesPending: a box test per cascade), so the collapse — and every merge into
    // the collapsed union — is taken only where the union's reach equals the OR of its members' reaches against the
    // cascades as they stand: the marks are exactly the list's, and a box that would widen them stands apart.
    const float cell = std::max(mVctCascades.front().cell(), 1e-4f);
    const auto volumeOf = [cell](const Ogre::Aabb &a) {
        return double(std::max(2.0f * a.mHalfSize.x, cell)) * double(std::max(2.0f * a.mHalfSize.y, cell)) *
               double(std::max(2.0f * a.mHalfSize.z, cell));
    };
    const auto reachOf = [this](const Ogre::Aabb &a) {
        unsigned m = 0u;
        for (size_t i = 0; i < mVctCascades.size() && i < 32u; ++i)
            if (Ogre::Aabb(mVctCascades[i].centre, Ogre::Vector3(mVctCascades[i].halfSize)).intersects(a)) m |= 1u << i;
        return m;
    };
    const unsigned reach = reachOf(*box);
    if (mGiCascadeDirtyBoxes.empty()) {
        clearCascadeDirtyUnion();
        mGiDirtyPlacementSerial = mGiPlacementSerial;
    }
    // AT THE CAP THE LIST MERGES; IT DOES NOT GIVE UP (PHOTON audit F14). The
    // member's note has the why — seventeen crates settling in one corner used
    // to read as "the scene changed everywhere" and rebuild the chain out to the
    // horizon, one cascade per frame, for as long as they moved.
    //
    // LEAST MARGIN ENLARGEMENT — the R*-tree's metric, and NOT the volume
    // (the lead's read of the first version, 2026-09-18). A box's margin is the
    // sum of its extents; the new box joins the entry whose margin grows least,
    // so boxes near each other coalesce and boxes far apart stay apart.
    //
    // WHY NOT VOLUME, which is what a plain R-tree uses: THIS ENGINE'S BOXES GO
    // FLAT. A Plane primitive's world AABB has zero height, so the volume of
    // every coplanar box — and of their union — is zero, and a flat mover slid
    // in x/z merged at zero growth with any coplanar box HOWEVER FAR AWAY: the
    // first entry won every comparison and a floor of moving planes coalesced
    // into one slab spanning the whole scene. Never WRONG (a merged box is
    // conservative by construction) but the exact opposite of what the merge is
    // for, and it would have dirtied every cascade between two far-apart flat
    // clusters. The margin is degenerate for nothing: a zero-height box still
    // has width and depth, and a union that reaches further has a bigger one.
    // (Surface area would also do; the margin is one add per axis and has no
    // degenerate case at all.)
    //
    // O(cap) per call with cap 16, against a test that is O(cap) per cascade
    // anyway.
    const auto marginOf = [](const Ogre::Aabb &a) {
        // Half-extents, not extents — a factor of 2 changes no ordering. A
        // degenerate (null) box has a negative half size; max() keeps the
        // growth monotonic.
        return double(std::max(a.mHalfSize.x, 0.0f)) + double(std::max(a.mHalfSize.y, 0.0f)) +
               double(std::max(a.mHalfSize.z, 0.0f));
    };
    // One box into the list: appended under the cap, merged into its least-margin entry at it (the entry then holds a
    // box no single note made: mGiDirtyListMerged).
    const auto insertBox = [&](const Ogre::Aabb &b) {
        if (mGiCascadeDirtyBoxes.size() < kGiCascadeDirtyBoxCap) {
            mGiCascadeDirtyBoxes.push_back(b);
            mGiDirtySumVolume += volumeOf(b);
            return;
        }
        size_t best = 0;
        double bestGrowth = std::numeric_limits<double>::max();
        for (size_t i = 0; i < mGiCascadeDirtyBoxes.size(); ++i) {
            Ogre::Aabb merged = mGiCascadeDirtyBoxes[i];
            merged.merge(b);
            const double growth = marginOf(merged) - marginOf(mGiCascadeDirtyBoxes[i]);
            if (growth < bestGrowth) { bestGrowth = growth; best = i; }
        }
        mGiDirtySumVolume -= volumeOf(mGiCascadeDirtyBoxes[best]);
        mGiCascadeDirtyBoxes[best].merge(b);
        mGiDirtySumVolume += volumeOf(mGiCascadeDirtyBoxes[best]);
        mGiDirtyListMerged = true;
    };
    // EVERY NOTED BOX IS A MEMBER, as noted (decision 18.2): never a merged box, never the union — the mark's
    // re-check against a re-placed cascade tests exactly what was noted, on every path (the stand-apart, a
    // re-collapse, the cap's merges).
    mGiDirtyMembers.push_back(*box);
    mGiDirtyMemberMaterial.push_back(kind == GiRegionKind::Material ? 1 : 0);
    if (kind == GiRegionKind::Material) ++mGiDirtyMaterialMembers;
    if (mGiDirtyCollapsed) {
        Ogre::Aabb merged = mGiCascadeDirtyBoxes.front();
        merged.merge(*box);
        if (reachOf(merged) == (mGiDirtyReach | reach)) {
            mGiCascadeDirtyBoxes.front() = merged;
            mGiDirtyReach |= reach;
            return;
        }
        // The union would reach a cascade no member does: this box STANDS APART, and the list becomes the MEMBERS
        // (decision 22.2) — every box noted, this one last, through the list's own cap — never the union box, which
        // would carry its reach on past a cascade re-placement with nothing left to say it was a union. (No
        // re-collapse: the members' union is `merged`, which reaches past them — the test just taken.)
        mGiDirtyCollapsed = false;
        mGiDirtyListMerged = false;
        mGiDirtyReach |= reach;
        mGiCascadeDirtyBoxes.clear();
        mGiDirtySumVolume = 0.0;
        mGiDirtyUnion = merged;
        for (const Ogre::Aabb &m : mGiDirtyMembers) insertBox(m);
        return;
    }
    mGiDirtyReach |= reach;
    if (mGiCascadeDirtyBoxes.empty()) mGiDirtyUnion = *box;
    else mGiDirtyUnion.merge(*box);
    insertBox(*box);
    if (mGiCascadeDirtyBoxes.size() >= 2u && volumeOf(mGiDirtyUnion) <= 2.0 * mGiDirtySumVolume &&
        reachOf(mGiDirtyUnion) == mGiDirtyReach) {
        mGiCascadeDirtyBoxes.assign(1u, mGiDirtyUnion);
        mGiDirtySumVolume = volumeOf(mGiDirtyUnion);
        mGiDirtyCollapsed = true;
        mGiDirtyListMerged = true;
    }
}

// A DATABLOCK OR A TEXTURE THE MATERIAL STORE HOLDS IS DYING. Narrower than
// `invalidateGiCaches`: the store keys its conversions on the datablock POINTER,
// so a recycled address would silently paint the new material with the old one's
// colour - the eviction below is what prevents it (fork ad452604a+0338ca7f2+c4c80b5f7 (was 0081)).
void PhotonComponent::noteGiDatablockDied(Ogre::HlmsDatablock *dying) {
    if (!dying) {
        // A TEXTURE a converted material bound died (the caller cannot name a
        // datablock): the store's texture pool is re-copied by the owed refresh
        // (PhotonVoxelMaterial::refreshAll forgets its by-pointer slice cache), and every
        // cascade re-voxelises in place.
        mVctMaterialRefreshOwed = true;
        mGiCascadeDirtyAll = true;
        noteRegionOverflow(kGiRegionOverflowSomewhere);   // the list cannot say where (PHOTON-7 stage 3)
        return;
    }
    // Evict from every voxeliser that may hold it (each cascade's). Erasing an entry twice is
    // a no-op. Nothing else moves: the voxels already hold the dead material's
    // albedo where its items stood, and the items' own detach re-voxelised
    // those boxes (destroyMaterial).
    // ONE STORE, ONE EVICTION (A5b §2). This used to be the head voxeliser's store and
    // then every cascade's, one by one, because each owned its own cache.
    if (mVctMaterialStore) mVctMaterialStore->removeDatablock(dying);
}

// The cascades the recorded dirty region can be seen from, marked `pending`.
// Returns how many were marked; clears the region either way.
size_t PhotonComponent::markDirtyCascadesPending(GiStaleReason why) {
    size_t marked = 0;
    // THE COLLAPSED UNION'S REACH, RE-CHECKED HERE (decision 16.4): it was taken equal to its members' against the
    // cascades as they stood at the last note; a cascade re-placed since then is tested against the members.
    // (a cleared list holds no union: the collapsed state goes with it — decision 18.1)
    // Keyed on THE LIST HOLDING A UNION (decision 22.2) — the collapsed union, or a cap merge — not on the collapse
    // alone: any box no single note made is re-tested through the members it stands for.
    const bool replaced = mGiDirtyListMerged && !mGiCascadeDirtyBoxes.empty() &&
                          mGiDirtyPlacementSerial != mGiPlacementSerial;
    const std::vector<Ogre::Aabb> &boxes = replaced ? mGiDirtyMembers : mGiCascadeDirtyBoxes;
    const unsigned long long frame = giWriterFrame();
    // A MATERIAL REGION (MATERIAL-SWAP-1 stage 4): a marked box no member but a coverage-keeping swap's meets - a merge
    // with any other member's box is an Edit's (conservative: its activation grows by the occlusion reach)
    const auto materialOnly = [this](const Ogre::Aabb &d) {
        if (mGiDirtyMaterialMembers == 0) return false;
        for (size_t m = 0; m < mGiDirtyMembers.size(); ++m)
            if (!mGiDirtyMemberMaterial[m] && mGiDirtyMembers[m].intersects(d)) return false;
        return true;
    };
    for (VctCascade &c : mVctCascades) {
        // A CHANGE WITH NO BOX (the dirty-all path: a texture's death, a chain shape, a flush that cannot say where): the
        // whole cascade owes a rebuild, the scheduler's (one a frame, oldest first).
        if (mGiCascadeDirtyAll) {
            c.pending = 1;
            c.pendingReason = why;
            // Rebuilt once the frame's commit carries the edit (VctCascade::editSince).
            if (!c.editSince) c.editSince = frame;
            c.editLast = frame;
            ++marked;
            continue;
        }
        // ...AND A CHANGE WITH ONE IS ITS BOX'S (PHOTON-7 stage 8A: the whole-cascade rebuild on a dirty box is DELETED).
        // ONLY THE BOX TEST DECIDES (round-2 F2): a structural edit in one corner, or a light REMOVAL that moved no
        // geometry, must not mark the whole chain. Each box that meets the cascade is its REGION REBUILD, at the first
        // writer point whose table carries the edit (the next frame's: serviceRegions), in place - the box's cells and
        // nothing else re-voxelised, the direct term re-marched where they change it.
        const Ogre::Aabb box(c.centre, Ogre::Vector3(c.halfSize));
        bool hit = false;
        for (const Ogre::Aabb &d : boxes)
            if (box.intersects(d)) {
                hit = true;
                c.regionOwed.push_back(VctCascade::RegionOwed{ d, false, frame, materialOnly(d) });
            }
        if (hit) ++marked;
    }
    clearCascadeDirty();
    return marked;
}

void PhotonComponent::endDragGesture() {
    if (mDragMovers.empty()) return;
    bool anyDemoted = false;
    // (The node leaves the mover channel; gone mid-gesture or no longer a mover, nothing owed. No END BOX: it stayed GI
    // geometry and the store holds it where it stopped - PHOTON-7 stage 8A deleted the box with the whole-cascade
    // rebuild it fed.)
    for (NodeId id : mDragMovers)
        if (mScene.demoteDragMover(id)) anyDemoted = true;
    mDragMovers.clear();
    if (!anyDemoted) return;
    ++mDragMoverGestures;
    // ...AND THE GESTURE OWES ITS PHOTOGRAPHS, LAST (mDragSettleOwed's note has the measurement): one probe sweep, paid
    // on the first frame the feedback owes nothing. A probe capture PHOTOGRAPHS the room as the voxels light it, so a
    // sweep spent while the light around the object still converges stores the room as it was (161,318 pixels at up to
    // 32/255 on the Mirror Room's dragged torus, measured when the sweep ran early). Geometry, then light, then the
    // photographs of it.
    mDragSettleOwed = true;
}

// THE PER-CASCADE DIRTY PATH (PHOTON_SPEC G1) — what makes an EDIT under the
// cascade arm affordable.
//
// Before it, every settle re-solve (a box dragged and released), every material
// edit, every spawn, hide, delete, mobility flip and shadow-atlas growth went
// `rebuildVct` -> `teardownVct` + `buildCascadeArm`: N voxelisers destroyed and rebuilt from scratch in ONE
// frame. At room scale that was N x (3-6 ms GPU + 1.2-1.6 ms CPU); on a dense
// scene N x 17-108 ms.
//
// Nothing about an edit requires that. What an edit really says is:
//
//   * WHERE it happened — so only the cascades whose box reaches there owe a
//     re-voxelisation, and they owe it through the SAME one-per-frame queue the
//     camera scroll uses. Objects, voxel textures, light voxels and mesh
//     buffers are all KEPT.
//   * whether the ITEM SET changed — answered by each build's gather, which
//     reads membership off the GPU scene (ATOM P4b); nothing is held to re-select.
//   * whether a DATABLOCK died or a material PARAMETER changed — answered by
//     the chain's one material store, refreshed in place and evicted on a death;
//     no voxeliser is replaced (they are made only by a chain build,
//     buildCascadeArm; setVoxelizer, which once swapped one, is deleted: NONDET-1 N1).
//   * and, when nothing geometric moved at all and the host asked, a whole RELIGHT — a re-INJECTION of every
//     cascade's direct term over the voxels that are already there, never a re-voxelisation (a lamp is the
//     changed-region list's: PHOTON-7 stage 4).
//
// BOUNCE ORDERING carries no meaning: the feedback converges every cascade's bounces from the outer cascades' current
// light, whatever order the rebuilds came in (PHOTON-7 stage 4).
//
// Returns FALSE when there is no chain to mark — the caller then takes the
// from-scratch `rebuildVct`, which is where a chain gets built in the first
// place.
bool PhotonComponent::refreshCascadesFast(bool explicitAsk) {
    if (mVctCascades.empty() || !mVctCascades[0].built || !mVctCascades[0].lighting)
        return false;
    if (mGi.mode != GiMode::Vct && mGi.mode != GiMode::VctPccHybrid) return false;
    bool replaceProbes = false;
    Ogre::Aabb replacedRegion;
    // A CHAIN IS NOT A WHOLE ARM WHEN THE REST OF IT IS STILL OWED (fix round
    // item 1's belt). This path keeps a LIVE arm cheap, and a hybrid with no
    // probe grid — and no record of having dropped every candidate, which is a
    // BUILT state (buildPcc's depth rule) — or a scene
    // that wants an irradiance field and has none is not one. Refusing forces
    // the caller's `rebuildVct`, which is the only thing that can finish it.
    //
    // ONLY WHILE NO BUILD IS STAGED: between two stages this is exactly the
    // state the machine is walking through on purpose, and refusing there would
    // rebuild the 57 ms chain on every edit inside the window.
    if (mGiBuildStage == GiBuildStage::Idle) {
        if (probeGridWanted() && !mPcc && !mProbesDropped) return false;
        if (ddgiWanted() && !mIfd) return false;
        // THE PROBE GRID IS PLACED IN THE CONTENT'S REGION (computeProbeRegion — a
        // placement heuristic pending A9), so a refresh whose content MOVED that
        // region materially RE-PLACES THE GRID — the grid ALONE (REGION-REBUILD-1):
        // the chain is camera-relative and re-voxelises the moved item's box on
        // its own dirt below, so tearing it down for a probe placement (what this
        // did through `rebuildVct` until D8) rebuilt every cascade for nothing.
        // Without the re-placement a grid placed around a hidden, deleted or moved
        // object stayed there until the next configuration push. "Materially" is
        // 2 % of the box's own size, scale-free. Small edits inside a space keep
        // the space, so they keep its probes. The comparison is against the FIT
        // the grid was placed from (mProbeFitVolume, the question), never against
        // mGiProbeRegion — the scout's answer, smaller by construction, which
        // would re-place on every refresh. The walk is memoised on the content
        // (giItemBounds' signature): a refresh over unchanged content pays the
        // boxes' read, not the fit.
        if (probeGridWanted() && !mProbeFitVolume.mHalfSize.isZeroLength()) {
            Ogre::Vector3 mn, mx;
            if (computeProbeRegion(mn, mx)) {
                const Ogre::Aabb now = Ogre::Aabb::newFromExtents(mn, mx);
                const Ogre::Vector3 scale = now.getSize() + mProbeFitVolume.getSize();
                const float tol = std::max(std::max(std::max(scale.x, scale.y), scale.z) * 0.02f,
                                           1e-4f);
                const Ogre::Vector3 dc = now.mCenter - mProbeFitVolume.mCenter;
                const Ogre::Vector3 dh = now.mHalfSize - mProbeFitVolume.mHalfSize;
                for (size_t ax = 0; ax < 3u; ++ax)
                    if (std::fabs(dc[ax]) > tol || std::fabs(dh[ax]) > tol) replaceProbes = true;
                replacedRegion = now;
            }
        }
    }
    JAH_TRY {
        // A MATERIAL PARAMETER THE VOXELISER READ HAS CHANGED.
        const bool materialGen = mGiBuiltMaterialGeneration != mGiMaterialGeneration;
        if (materialGen) {
            // A PLAIN DIRTY HIT (A5b fix round): the store re-reads the edited rows in
            // place at the next build, so the cascades that hold a WEARER owe a rebuild of the SAME
            // voxeliser - spread one per frame like any other dirty region. THE WEARERS' BOXES, never the
            // whole chain (PHOTON-7 stage 3, AB A19 deleted): a voxel input of a material changes the voxels
            // of the GI items that wear it and nothing else - each item's box as the GI walk last saw it (an
            // item the walk has not met yet arrives with its own box), into the dirty path and the scroll in
            // flight like any other edit, and so into the changed-region list.
            for (const auto &kv : mScene.nodeRecords()) {
                const auto &n = kv.second;
                if (!n.item || !n.scan.giKnown || !(n.item->getVisibilityFlags() & kGiGeometryBit)) continue;
                if (std::find(mGiMaterialEdits.begin(), mGiMaterialEdits.end(), n.materialRef) == mGiMaterialEdits.end())
                    continue;
                noteGiCascadeDirty(&n.scan.giBox);
                noteScrollEdit(&n.scan.giBox);
            }
            mGiMaterialEdits.clear();
            mGiBuiltMaterialGeneration = mGiMaterialGeneration;
        }
        // WHY this refresh is about to mark what it marks (BOOTVOX-1's
        // diagnosis needed it and nothing reported it): the three inputs of
        // `markDirtyCascadesPending`'s hit test, beside the reason. A refresh
        // that marks the whole chain ("somewhere") reads very differently from
        // one that marks two cascades for a material's wearers' boxes.
        const bool dirtyAllNow = mGiCascadeDirtyAll;
        const size_t dirtyBoxes = mGiCascadeDirtyBoxes.size();
        // (THE MOVERS ARE NOT RE-RECORDED HERE, round-2 F4. `walkItems` folds
        // every mover's box into the region as it finds it — once, at the one
        // place that knows a box moved — and re-reading `mGiMovedBoxes` on this
        // path recorded the same boxes a second and a third time, spending the
        // 16-box cap three times as fast and collapsing a two-object edit into
        // "mark the whole chain".)
        const size_t marked = markDirtyCascadesPending(
            mLastStaleReason == GiStaleReason::None ? GiStaleReason::Refresh : mLastStaleReason);
        // NOTHING GEOMETRIC CHANGED AND THE HOST ASKED (an explicit Refresh with nothing moved): every cascade's direct
        // term is re-injected as a whole delta and every brick resumes the feedback (refreshGiLighting) - the store
        // converges to the scene's current inputs whatever it held. A SETTLE that marks nothing owes no light: a lamp is
        // the changed-region list's, relit over its spheres at the writer point (PHOTON-7 stage 4; LAMPREST-3's
        // "never skipped" re-injection existed because the scheduler could not see a movable lamp's pose - the list
        // compares the poses, stage 3).
        if (!marked && explicitAsk) refreshGiLighting();
        mGiReusedLastRefresh = true;
        if (replaceProbes) {
            // THE GRID, RE-PLACED IN THE MOVED REGION — rebuildVct's probe half
            // and nothing else: staged over the next frames when the frame asked
            // for staging (the streaming open), whole here otherwise. A fresh grid
            // captures every probe, so there is nothing to mark stale after it.
            destroyProbeGrid();
            mGiProbeRegion = replacedRegion;
            ++mProbeReplacements;
            if (mGiStageBuild) {
                mGiStagedVolume = replacedRegion;
                mGiBuildStage = GiBuildStage::ProbeScout;
            } else {
                buildPcc(mGiProbeRegion);
                mScene.applyReflectionToAll();
            }
            noteProbeFitVolume(replacedRegion, !probeRegionPinned());
        } else if (mGi.updateBudget > 0) {
            staleProbeGrid(GiStaleReason::Refresh);
        } else if (mPcc) {
            for (Ogre::CubemapProbe *p : mPcc->getProbes()) p->mDirty = true;
            for (ProbeSlot &sl : mProbeSlots) sl.sweepPending = false;
            mLastStaleReason = GiStaleReason::Refresh;
            ++mStaleSerial;
        }
        return true;
    } JAH_CATCH(mError, false);
}

// A VOXEL INPUT THAT IS STILL STREAMING MEANS "BUILD LATER", NOT "BUILD TWICE"
// (BOOTVOX-1, 2026-09-18, measured on the default scene at boot).
//
// THE DEFECT. The voxeliser reads a material's ALBEDO and EMISSIVE textures
// (PhotonVoxelMaterial copies exactly those two into its texture pool), so voxelising
// before they are resident stores the wrong albedo — and the engine knows it
// does: `settleTextureResidency` bumps `mGiMaterialGeneration` when the pixels
// arrive, and the next refresh re-voxelised every cascade that held a wearer through
// `refreshCascadesFast` (then a FRESH voxeliser each; the same voxeliser over the wearers' boxes since A5b and
// PHOTON-7 stage 3). On the DEFAULT SCENE that fired every single boot: the
// ground's `tile.png` is bound on slot 0 (a voxel input) before it is
// data-ready, the chain is built from scratch in that same frame, the texture
// lands one frame later, and all four cascades were re-voxelised one per frame
// — rebuilds 1 -> 2 on each of them (5.75 / 1.29 / 1.42 / 1.36 ms CPU, plus the
// settle debt LAMPREST-3's incremental settle then owes), with the camera
// perfectly still. That is where the self-test's "boot re-voxelisation" came
// from; no phantom camera move was ever involved.
//
// THE RULE. The flush that BUILDS the arm waits for the voxel inputs it already
// knows are in flight. `settleTextureResidency` runs earlier in the same frame
// (OgreEngine::renderOneFrame), so the wait ends in the frame the last texture
// lands and the build then reads it — one build, correct the first time. And
// while the flush is owed, `updateGiTracking` does not run the cascade
// scheduler either, so nothing is voxelised in the meantime.
//
// IT IS BOUNDED, because a texture that never becomes ready must not park GI
// for ever (a decode that fails, a file that vanished): after
// `kGiVoxelTextureWaitFrames` deferrals the arm is built anyway, which is
// exactly the behaviour this replaces. The counter is per SCENE, it counts
// DEFERRALS (the flush asks once per frame, so that is frames in the case this
// exists for) and it resets the moment nothing is pending.
//
// ONLY THE AUTOMATIC FLUSH WAITS. `refreshGlobalIllumination` — the host asking
// explicitly, which is what a script's `world.refreshGi()` and every suite that
// asserts on the frame after it do — is answered immediately, as it always was.
// THE FIRST ARM WAITS FOR ITS SKY (PHOTON-ENV-1 audit F7). Pending = the capture
// is queued (it runs after updateSceneGraph in THIS frame), a host-pushed cube's
// convolution is queued (applyPendingIbl), or its SH read is in flight.
// A first build only: a live chain meets a sky change through
// noteEnvironmentChanged's settle, which is the cheap path for an edit. Bounded
// like the albedo wait — a scene whose capture never runs (it is never drawn)
// must not park its GI for ever — and a sky-less scene waits for nothing.
bool PhotonComponent::giEnvironmentPending() {
    const bool firstArm = mVctCascades.empty() && !mVctVoxelizer;
    const bool pending = firstArm && mScene.skyEnvironmentPending();
    if (!pending || mGiEnvWaitFrames >= kGiEnvWaitFrames) {
        mGiEnvWaitFrames = 0u;
        return false;
    }
    ++mGiEnvWaitFrames;
    return true;
}

bool PhotonComponent::giVoxelTexturesPending() {
    bool pending = false;
    for (const auto &e : mMaterialsAwaitingTexture)
        if (e.second) { pending = true; break; }        // .second = "a voxel input"
    // NOTHING IN FLIGHT: the wait is over and the next one starts fresh.
    if (!pending) {
        mGiVoxelTextureWaitFrames = 0u;
        mGiVoxelTextureWaitGaveUp = false;
        return false;
    }
    // ...AND ONCE GIVEN UP ON THIS SET, GIVEN UP FOR GOOD (the lead's fix-round
    // item 5). The cap used to reset the COUNTER and return false once, with the
    // entry still parked — so every later from-scratch rebuild re-charged its
    // own thirty frames against a texture that had already been waited out, and
    // a decode that never completes would have deferred every rebuild of the
    // session in bursts of thirty. The latch stands until the pending set is
    // EMPTY again (the pixels arrived, or the material died), which is also when
    // a genuinely new bind deserves its own budget.
    //
    // THE ENTRY IS LEFT PARKED ON PURPOSE: `settleTextureResidency` still owes
    // the material generation bump if those pixels ever land, and that bump is
    // what re-voxelises the chain with the albedo it was built without. Giving
    // up on WAITING is not giving up on the texture.
    if (mGiVoxelTextureWaitGaveUp) return false;
    if (++mGiVoxelTextureWaitFrames > kGiVoxelTextureWaitFrames) {
        mGiVoxelTextureWaitGaveUp = true;
        mGiVoxelTextureWaitFrames = 0u;
        return false;
    }
    return true;
}

// ONE STAGE OF A STAGED ARM BUILD (OPEN_COVER_SPEC §2 A). Returns true when the
// build is finished. Each stage is a whole, self-contained piece of the arm —
// never half of a GPU resource — so a scene torn down between two of them is in
// exactly the state `teardownVct` already knows how to unwind.
bool PhotonComponent::giBuildOwesWork() const { return mGiBuildStage != GiBuildStage::Idle; }

// A STAGED BUILD WHOSE WORLD MOVED REWINDS — IT DOES NOT STOP (fix round item 1).
//
// The first cut of this simply set the machine to `Idle`, and its comment said
// that made the flush build from scratch. It did not, and the hole was total:
// the CHAIN is live by then, so the flush takes `refreshCascadesFast`, which
// refuses only on a missing cascade 0 or the wrong mode — `rebuildVct` never
// ran again. The scene was left with its cascades, NO probe grid, NO irradiance
// field and `applyReflectionToAll` never called, for the rest of its life: sky
// reflections and cone diffuse where a hybrid was asked for. Every caller of
// `invalidateGiCaches` reached it inside the three-to-five frame window a
// streaming build occupies — a node destroyed, a mesh or material destroyed, a
// bounds exclusion, a mobility heal, and a primitive ADDED, which is exactly
// `project.create` followed by `scene.addPrimitive`.
//
// The rewind is the cheap correct answer, and the reason it is cheap is that
// the chain is NOT stale: `invalidateGiCaches` marks every cascade's item set
// and the flush's own dirty path spends them one per frame (G1). What went
// stale is the box the probes were about to be placed in, and that box is
// re-fitted by the scout — so the 57 ms chain is not paid again for an edit.
void PhotonComponent::restartStagedProbeBuild() {
    if (mGiBuildStage == GiBuildStage::Idle) return;
    mScene.countProbeBuildRestart();
    // A grid `buildPccFit` created and `buildPccFinish` never bound is an
    // orphan the moment we rewind past it (item 2).
    destroyProbeGrid();
    mGiBuildStage = GiBuildStage::ProbeScout;
    mGiCachesDirty = true;      // the cascades still owe their marks
}

bool PhotonComponent::stepStagedGiBuild() {
    // A stage builds the very arm `invalidateGiCaches` watches; without this it
    // would abandon itself half way through.
    struct InStage {
        bool &f;
        explicit InStage(bool &b) : f(b) { f = true; }
        ~InStage() { f = false; }
    } inStage(mInGiStage);
    JAH_TRY {
        switch (mGiBuildStage) {
        case GiBuildStage::Idle:
            return true;
        case GiBuildStage::ProbeScout: {
            // A RAY TIER REACHED BETWEEN TWO STAGES PLACES NOTHING (F12-PCC):
            // the machine walks straight on to the field.
            if (!probeGridWanted()) {
                mGiBuildStage = GiBuildStage::Field;
                return false;
            }
            // THE BOX IS RE-FITTED HERE, never carried from the cascade stage:
            // an edit between two stages rewinds the machine to THIS one, and
            // the whole point of the rewind is that the grid is placed in the
            // world as it is now (`restartStagedProbeBuild`).
            Ogre::Vector3 mn, mx;
            if (!computeProbeRegion(mn, mx)) {      // nothing to place a grid in
                mGiBuildStage = GiBuildStage::Field;
                return false;
            }
            buildPccScout(Ogre::Aabb::newFromExtents(mn, mx));
            // The scout is also the refusal: no probe workspace, no camera, no
            // grid. Skip straight to the field rather than placing nothing.
            mGiBuildStage = mPccStageOk ? GiBuildStage::ProbeFit : GiBuildStage::Field;
            return false;
        }
        case GiBuildStage::ProbeFit:
            buildPccFit();
            // `buildPccFit` deletes the grid when every candidate photographed
            // nothing (the sky is then the reflection), and there is nothing
            // left for stage 3 to finish.
            mGiBuildStage = mPcc ? GiBuildStage::ProbeFinish : GiBuildStage::Field;
            if (!mPcc) mScene.applyReflectionToAll();
            return false;
        case GiBuildStage::ProbeFinish:
            buildPccFinish();
            mScene.applyReflectionToAll();
            mGiBuildStage = GiBuildStage::Field;
            return false;
        case GiBuildStage::Field: {
            const auto tField = std::chrono::steady_clock::now();
            buildIrradianceField();
            const double msField = std::chrono::duration<double, std::milli>(
                                       std::chrono::steady_clock::now() - tField).count();
            if (monitor::live())
                monitor::noteCacheWork(CacheKind::Gi, monitor::reasonOf(mLastStaleReason), 0,
                                       "vct.field.build", 1u, float(msField));
            mGiBuildStage = GiBuildStage::Idle;
            return true;
        }
        }
        return true;
    // A STAGE THAT THREW LEAVES THE MACHINE IDLE WITH AN UNFINISHED ARM, and
    // that is the one state `refreshCascadesFast`'s belt below exists for: the
    // next flush sees a hybrid with no grid, refuses the cheap path and builds
    // from scratch.
    } JAH_CATCH(mError, (destroyProbeGrid(), mGiBuildStage = GiBuildStage::Idle,
                         mGiCachesDirty = true, true));
}

void PhotonComponent::noteProbeCollection() {
    if (!mEngine || !mEngine->armRegistry().on(ArmId::GiPccPlacementLights) || !mSceneMgr) return;
    ++mPlanLog.pccCollections;
    mPlanLog.pccCollectLights = unsigned(mSceneMgr->getGlobalLightList().lights.size());
}

PhotonComponent::PlacementNote::PlacementNote(PhotonComponent &pc, const Ogre::ParallaxCorrectedCubemapAuto *p)
    : c(pc), pcc(p), on(pc.mEngine && pc.mEngine->armRegistry().on(ArmId::GiPccPlacementLights)),
      before(pc.mSceneMgr ? pc.mSceneMgr->getGlobalLightList().lights.size() : 0u) {}

void PhotonComponent::notePccPlacement(size_t lightsBefore, const Ogre::ParallaxCorrectedCubemapAuto *pcc) {
    // What a frame that placed probes AFTER its updateSceneGraph draws with: the light list the scene graph built (a
    // placement's updateAllDirtyProbes leaves it as it found it — fork) and every placed probe's node where it was
    // set (CubemapProbe::syncInternalProbe makes it current at once — fork). Root-parented nodes: derived = local.
    PlanLog &l = mPlanLog;
    const size_t after = mSceneMgr->getGlobalLightList().lights.size();
    ++l.pccStages;
    if (lightsBefore) ++l.pccStagesLit;   // inside a frame, after its scene graph built the list
    if (after != lightsBefore) ++l.pccLightChanges;
    l.pccLightsBefore = unsigned(lightsBefore);
    l.pccLightsAfter = unsigned(after);
    if (!pcc) pcc = mPcc;
    if (!pcc) return;
    for (const Ogre::CubemapProbe *probe : pcc->getProbes()) {
        const Ogre::SceneNode *node = probe ? probe->getInternalCubemapProbeSceneNode() : nullptr;
        if (!node) continue;
        ++l.pccProbes;
        const float d = (node->_getDerivedPosition() - node->getPosition()).length();
        l.pccProbeOffsetMax = std::max(l.pccProbeOffsetMax, d);
    }
}

void PhotonComponent::applyPendingGi() {
    GiRegion region(RegionKind::Graphics);   // Photon's compute work is made inside the GI region
    // NOTHING OF THIS WORLD IS ON SCREEN YET: spend nothing at all
    // (Scene::setLoading). The ordinary flush below is gated on the same thing
    // inside `rebuildVct`; this is the staged machine's half.
    // A GRID THE RULE NO LONGER WANTS GOES FIRST (PHOTON-F12-PCC) — a ray tier
    // reached by any route but the row's own write (dropProbeGridByRays).
    if ((mPcc || mProbesDropped) && !probeGridWanted() && mGi.mode == GiMode::VctPccHybrid)
        dropProbeGridByRays();
    const bool staged = (mGiBuildStage != GiBuildStage::Idle);
    if (staged && mScene.sceneLoading()) return;
    // THE ORDINARY FLUSH RUNS FIRST, AND IT RUNS WHILE A BUILD IS STAGED — the
    // first cut returned early here and that was a second hole of the same
    // family as item 1: the CHAIN is live between two stages, so an edit that
    // arrives in the window still has to reach it, and the cascades' dirty
    // marks are made on this path (`refreshCascadesFast` -> the one-per-frame
    // queue). It is cheap by construction: over a live chain it marks or
    // re-injects and never rebuilds.
    applyPendingGiFlush();
    // ...then ONE stage of the staged build. Re-read, because the flush may
    // have rewound the machine (an edit) or built the arm outright.
    if (mGiBuildStage != GiBuildStage::Idle && !mScene.sceneLoading()) {
        stepStagedGiBuild();
        // A `Complete` frame owes the WHOLE arm, however it was staged: a
        // thumbnail, a capture, a suite or a script's editor.frame must see the
        // finished picture, which is the rule that keeps every pixel gate and
        // both selftest hashes untouched.
        if (mScene.framePace() == FramePace::Complete)
            while (mGiBuildStage != GiBuildStage::Idle) stepStagedGiBuild();
    }
}

// THE LIGHTING ARM NEVER COMPILES IN THE FRAME OF AN ASYNCHRONOUS SCENE (ASYNC-SHADERS-1).
// The arm is a burst of compute dispatches (the voxelisers, the anisotropic mips, the bounce
// injection, the field) and cannot wear a placeholder; its first build after an open runs
// after the reveal (OPEN_COVER_SPEC: no first-time arm until the world is on screen), staged by
// the frame's pace, so under load a permutation the session had not built yet compiled on the
// UI thread (shader.sample_opens_quiet, red 2 of 7 gate runs). Here the arm runs under the
// fork's deferred dispatch: a missing permutation is requested in the background and its
// dispatch skipped. The arm that frame is then incomplete and, once the compute permutations in
// flight have landed, the arm is rebuilt whole.
void PhotonComponent::applyPendingGiDeferrable() {
    GiRegion region(RegionKind::Graphics);   // Photon's compute work is made inside the GI region
    // THE NEXT GI STEP'S GRAPHICS INPUTS (ENGINE-UPGRADE-ASYNC-3 stage 1): the conversions, the
    // partitions and the rows the Compute region of the next frame reads — prepared here, in order.
    if (mGi.mode == GiMode::Vct || mGi.mode == GiMode::VctPccHybrid) {
        [this]() { JAH_TRY { prepareGiInputs(); } JAH_CATCH(mError, ); }();   // JAH_CATCH returns
    }
    Ogre::HlmsManager *hm = mRoot->getHlmsManager();
    Ogre::HlmsCompute *hc = hm ? hm->getComputeHlms() : nullptr;
    if (mGiDeferralRetry && mScene.asyncShaders() && hc) {
        // Still building: a frame that may put work off waits for the rebuild; one that owes its picture rebuilds now,
        // its dispatches joining what is in flight (the fork's one place, Ogre::HlmsCompute::jahMayDefer).
        if (hc->getNumAsyncInFlight() != 0u && Ogre::HlmsCompute::jahMayDefer()) return;
        mGiDeferralRetry = false;
        mGiChainShapeDirty = true;   // the partial arm is rebuilt whole
        mGiCachesDirty = true;
    }
    giDeferrable([this]() { applyPendingGi(); });
}

// THE DEFERRABLE ARM IS GI-REGION WORK WHEREVER IT RUNS (stage 3 read, finding A): the frame's
// flush, and the two verb/drain-time callers — setGlobalIllumination's rebuild and
// refreshGlobalIllumination's (the drain's plan()) — build NOW, in the same order as before,
// inside the region, so the witness and the ASYNC bracket see every one of their dispatches.
void PhotonComponent::giDeferrable(const std::function<void()> &work) {
    GiRegion region(RegionKind::Graphics);
    deferDispatches(work);
}

// THE DEFERRAL ITSELF, IN WHATEVER REGION IS OPEN: giDeferrable's (a Graphics region) and the frame's record's (the
// Compute region, updateGi: SHADER-SYSTEM-1 7a fixes B and C - the feedback set and the field's generation were
// dispatched outside it, so an empty cache parsed and built them inside the frame).
void PhotonComponent::deferDispatches(const std::function<void()> &work) {
    Ogre::HlmsManager *hm = mRoot->getHlmsManager();
    Ogre::HlmsCompute *hc = hm ? hm->getComputeHlms() : nullptr;
    if (!hc || !mScene.computeOnService()) {
        mGiDeferralRetry = false;
        work();
        return;
    }
    const unsigned long long before = hc->getNumDeferredDispatches();
    struct Deferral {
        Ogre::HlmsCompute *hc = nullptr;
        bool prev = false;
        ~Deferral() { if (hc) hc->setDeferredDispatch(prev); }
    } deferral;
    deferral.hc = hc;
    deferral.prev = hc->getDeferredDispatch();
    hc->setDeferredDispatch(true);
    work();
    if (hc->getNumDeferredDispatches() != before) {
        mGiDeferralRetry = true;
        if (mGiDeferrals++ == 0u)
            Ogre::LogManager::getSingleton().logMessage(
                "Jahshaka GI: the lighting arm met a compute permutation still building - the arm "
                "is rebuilt once it lands");
    }
}

// The flush proper — what `applyPendingGi` was before the staged machine.
void PhotonComponent::applyPendingGiFlush() {
    GiRegion region(RegionKind::Graphics);   // Photon's compute work is made inside the GI region
    if (!mGiCachesDirty) return;
    mGiCachesDirty = false;
    // A STREAMING FRAME BUILDS THE CHAIN AND PARKS (see rebuildVct's tail).
    const bool stage = (mScene.framePace() == FramePace::Streaming);
    struct StageFlag {
        bool &f;
        explicit StageFlag(bool &b, bool v) : f(b) { f = v; }
        ~StageFlag() { f = false; }
    } stageFlag(mGiStageBuild, stage);
    JAH_TRY {
        if (mGi.mode == GiMode::Vct || mGi.mode == GiMode::VctPccHybrid) {
            // A STRUCTURAL CHANGE UNDER THE CHAIN IS NOT A CHAIN REBUILD (G1).
            // A spawn, a hide, a delete, a mobility flip and a preset apply all
            // arrive here through `invalidateGiCaches`, and all of them used to
            // tear down N voxelisers and re-upload every mesh buffer in one
            // frame. The dirty path answers them by marking the cascades the
            // change can be seen from and letting the scheduler spend them one
            // per frame; `rebuildVct` remains the answer when there is no chain
            // to mark (or nothing built yet).
            // ...AND A CHANGE OF CHAIN SHAPE IS NOT A STRUCTURAL CHANGE EITHER
            // (V1-RIG item 4): the VR column of the tier table has a different
            // CASCADE COUNT and a different outer step, so there is no dirty
            // box that can express it — the chain has to be built again from
            // the other column, exactly as a quality change is.
            if (mGiChainShapeDirty) {
                // THE DEBT IS PAID BY A BUILD, NOT BY A CALL (the lead's
                // fix-round item 1). `rebuildVct` can come back having built
                // nothing — no camera yet, or a voxel input still streaming
                // (BOOTVOX-1) — and clearing the flag first left the chain in
                // the OLD column with nothing to re-arm it: `updateGiTracking`
                // raises this flag on a driver CHANGE only, so a session that
                // began while an albedo was in flight kept the desktop's
                // cascade set for its whole life. The flush itself stays armed
                // through `mGiCachesDirty` either way.
                if (rebuildVct()) mGiChainShapeDirty = false;
            } else if (mVctCascades.empty() || !refreshCascadesFast(false))
                rebuildVct();  // fresh voxelizer over the LIVE scene
        }
    } JAH_CATCH(mError, );
}

// FORWARD+ DEPTH SLICES (LIGHTING_FIX fix 8 / F-F1).
//
// `setForwardClustered`'s last two arguments are the near and far ends of the
// LOGARITHMIC depth-slice distribution the clustered grid uses: 24 slices are
// spread between them, and lights are binned into the slice their depth falls
// in. They were hardcoded at 2 and 50 — numbers from the sample this engine's
// scene setup was written against. In a scene 8 units across, 22 of the 24
// slices sit behind everything that exists and the whole scene shares two
// cells' worth of depth resolution; in a scene 400 units across, everything
// past 50 shares the last slice. Either way the per-cell light list is far
// longer than it needs to be, which is what makes the 96-light budget bite.
//
// So it is derived from the camera and the scene's own extent instead. Two
// things keep it honest:
//   * RATE LIMIT. The call recreates the grid buffers (and, on a light-slot
//     change, would recompile shaders), so it is considered once every
//     kFwdPlusEveryNFrames frames, never per frame.
//   * HYSTERESIS. Even then it only re-applies when the wanted range is at
//     least 2x away from the one in force. A camera dollying smoothly must not
//     rebuild anything; a camera that has actually changed scale must.
void PhotonComponent::updateForwardPlusRanges(const Ogre::Camera *cam) {
    static const unsigned kFwdPlusEveryNFrames = 30u;
    // The default 2..50 ratio, kept: 24 log slices over 25x is the shape
    // upstream's sample tuned, and only its ABSOLUTE placement was wrong.
    static const float kRangeRatio = 25.0f;
    if (!cam) return;
    if (++mFwdPlusTick < kFwdPlusEveryNFrames) return;
    mFwdPlusTick = 0;
    JAH_TRY {
        // THE SCENE'S EXTENT IS CACHED AGAINST THE MOVEMENT EPOCH (clean-2
        // lane): the walk below is a root-recursive getWorldAabbUpdated per
        // drawn item, and a still scene's answer cannot have changed. Only the
        // CAMERA half below is recomputed on every tick.
        const unsigned long long epoch = mScene.transformEpoch();
        if (!mFwdPlusBoundsValid || mFwdPlusBoundsEpoch != epoch) {
            Ogre::Vector3 bmn(1e30f), bmx(-1e30f);
            size_t found = 0;
            for (const auto &kv : mScene.nodeRecords()) {
                Ogre::Item *item = kv.second.item;
                // Everything the VIEW draws — the still world and the movers
                // (kMovableBit) — because this is the camera's clustered grid,
                // not a capture's.
                if (!item || !(item->getVisibilityFlags() & (kVisibleBit | kMovableBit))) continue;
                ++mGiAabbReads;
                const Ogre::Aabb a = mScene.boxesCurrent() ? item->getWorldAabb() : item->getWorldAabbUpdated();
                bmn.makeFloor(a.getMinimum()); bmx.makeCeil(a.getMaximum());
                ++found;
            }
            mFwdPlusBoundsValid = found != 0;
            if (mFwdPlusBoundsValid) mFwdPlusBounds = Ogre::Aabb::newFromExtents(bmn, bmx);
            mFwdPlusBoundsEpoch = epoch;
        }
        if (!mFwdPlusBoundsValid) return;   // an empty scene keeps whatever it has
        const Ogre::Vector3 mn = mFwdPlusBounds.getMinimum(), mx = mFwdPlusBounds.getMaximum();
        const Ogre::Vector3 camPos = cam->getDerivedPosition();
        // The far end: the distance to the furthest corner of what exists.
        float far2 = 0.0f;
        for (int c = 0; c < 8; ++c) {
            const Ogre::Vector3 corner((c & 1) ? mx.x : mn.x,
                                       (c & 2) ? mx.y : mn.y,
                                       (c & 4) ? mx.z : mn.z);
            far2 = std::max(far2, (corner - camPos).squaredLength());
        }
        const float wantMax = std::min(std::max(std::sqrt(far2), 1.0f),
                                       float(cam->getFarClipDistance()));
        const float wantMin = std::max(wantMax / kRangeRatio,
                                       float(cam->getNearClipDistance()) * 2.0f);
        if (!(wantMax > wantMin)) return;
        const bool maxMoved = wantMax > mFwdPlusMax * 2.0f || wantMax < mFwdPlusMax * 0.5f;
        const bool minMoved = wantMin > mFwdPlusMin * 2.0f || wantMin < mFwdPlusMin * 0.5f;
        if (!maxMoved && !minMoved) return;
        // Every other argument is byte-identical to createScene's call: only the
        // range moves, so no shader property (and therefore no shader) changes.
        applyForwardClustered(wantMin, wantMax);
    } JAH_CATCH(mError, );
}

void PhotonComponent::applyForwardClustered(float minDistance, float maxDistance) {
    if (!mSceneMgr) return;
    // WHAT MUST BE RE-ASSERTED AFTER THIS CALL: setForwardClustered destroys and
    // recreates the ForwardClustered object, so anything set ON that object goes
    // with it. (Instant Radiosity's `setEnableVpls` was the one such setting and
    // was re-armed here until IR was deleted — PHOTON_SPEC E2 (4). Nothing rides
    // the Forward+ object today; this note is the rule for the next thing that
    // does.)
    mSceneMgr->setForwardClustered(true, 16, 8, 24, 96, kDecalsPerCell, mCubemapProbeSlots,
                                   minDistance, maxDistance);
    mFwdPlusMin = minDistance; mFwdPlusMax = maxDistance;
}

bool PhotonComponent::ensureCubemapProbeSlots(size_t probeCount) {
    // Quantised, so a grid edit that does not cross a step costs nothing, and
    // capped, because the buffer is uploaded every frame.
    Ogre::uint32 want = kCubemapProbeSlotsDefault;
    while (want < probeCount && want < kCubemapProbeSlotsMax) want *= 2u;
    if (probeCount > kCubemapProbeSlotsMax) {
        // Honest about the one case this cannot cover: a user-chosen grid past
        // the ceiling can still overflow a cell, and the symptom is the black
        // rectangles this budget exists to remove. Said out loud rather than
        // discovered again.
        Ogre::LogManager::getSingleton().logMessage(
            "Jahshaka GI: " + std::to_string(probeCount) + " probes exceed the Forward+ per-cell "
            "cubemap budget of " + std::to_string(kCubemapProbeSlotsMax) +
            "; cells that see more than that will drop probes (dark patches on reflective "
            "surfaces). Use a smaller probe grid.");
    }
    if (want <= mCubemapProbeSlots) return false;   // monotonic: never pay the recompile twice
    mCubemapProbeSlots = want;
    applyForwardClustered(mFwdPlusMin, mFwdPlusMax);
    return true;
}

// THE FORWARD+ LIGHT CENSUS (fix 8 / F-F2) — and an honest statement of what it
// can and cannot see.
//
// What Forward+ actually does when a cell fills up is drop the light silently:
// `if( numLightsInCell->lightCount[0] < mLightsPerCell )` with no else branch,
// three times over in OgreForwardClustered.cpp (lines 479, 618, 759). There is
// no counter behind it and no accessor for the per-cell counts, so an EXACT
// "lights dropped this frame" number cannot be produced without patching
// upstream — which is a whole-tree engine rebuild for a diagnostic, and was
// left out of this lane deliberately.
//
// What CAN be said exactly is the necessary condition: a cell can only overflow
// if the scene holds more Forward+ lights than the per-cell budget in the first
// place. So this reports the scene's count of lights that go through the
// clustered list at all (everything except directionals, which ride the pass
// buffer) and the budget they compete for. `lights > budget` means drops are
// possible and the scene should be looked at; `lights <= budget` is a proof
// that nothing was dropped.
void PhotonComponent::forwardPlusLightCensus(unsigned &lights, unsigned &budget) const {
    lights = 0u;
    budget = 96u;      // the lightsPerCell argument createScene passes
    for (const auto &kv : mScene.nodeRecords()) {
        const Ogre::Light *l = kv.second.light;
        if (!l) continue;
        if (l->getType() == Ogre::Light::LT_DIRECTIONAL) continue;
        ++lights;
    }
}

// THE AUTHORITATIVE CAMERA AND THE DRIVER'S PROFILE, AT THE FRAME'S HEAD (ENGINE-UPGRADE-U4 stage 3): planFrame runs after
// the scene graph now (the boxes it reads are the frame's own there), but what these two OWE — a rebuild through the
// ordinary pending-GI flush — must be owed before that flush runs, in this frame, as before; and the cards' residency
// centres on this camera before planFrame has run.
void PhotonComponent::noteGiCamera(const Ogre::Vector3 &camPos, bool driverStereo, bool still, const GiEyePose *eyes,
                                   unsigned eyeCount) {
    mGiCamStillFrames = still ? std::min(mGiCamStillFrames + 1u, 1u << 20) : 0u;
    mGiEyeCount = std::min(eyeCount, 2u);
    for (unsigned k = 0; k < mGiEyeCount; ++k) mGiEyes[k] = eyes[k];
    // THE VR CASCADE PROFILE FOLLOWS THE DRIVER (V1-RIG item 4). The view that
    // places the chain is the one that reads it, and in a session that is the
    // headset's — five times the pixels for half the frame. A change of driver
    // profile is a change of TABLE, so the chain is rebuilt through the ordinary
    // dirty flush rather than mutated: `resolveCascadeTable` reads this.
    if (driverStereo != mGiDriverStereo) {
        mGiDriverStereo = driverStereo;
        if (mGi.mode == GiMode::Vct || mGi.mode == GiMode::VctPccHybrid) {
            mGiChainShapeDirty = true;
            mGiCachesDirty = true;
        }
    }
    // THE AUTHORITATIVE CAMERA, remembered: the Photon arm is built around it,
    // and a rebuild can arrive on a frame where no view has tracked yet.
    const bool firstCamera = !mGiCamPosKnown;
    mGiCamPos = camPos; mGiCamPosKnown = true;
    // ...and the arm that was waiting for it (B3) is asked for now. Through
    // the ordinary pending-GI flush rather than by calling rebuildVct here, so
    // the build lands where every other structural rebuild lands — after the
    // frame's tracking updates, once per frame, inside applyPendingGi's
    // try/catch.
    if (firstCamera && mGiCascadeAwaitingCamera &&
        (mGi.mode == GiMode::Vct || mGi.mode == GiMode::VctPccHybrid))
        mGiCachesDirty = true;
}

PhotonComponent::FrameWork PhotonComponent::planFrame(const Ogre::Vector3 &camPos, bool driverStereo) {
    // THE PLAN'S LOG (U4 stage 3): its CPU, what the walk handed the cascades, what was marked and picked.
    const auto tPlan = std::chrono::steady_clock::now();
    mPlanLog.boxes = 0u;
    mPlanLog.marked = 0u;
    mPlanLog.rebuild = -1;
    struct PlanTimed {
        PlanLog &log; std::chrono::steady_clock::time_point t0;
        ~PlanTimed() {
            log.micros = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
            ++log.plans;
        }
    } planTimed{ mPlanLog, tPlan };
    FrameWork w;
    // (THE DRIVER'S PROFILE AND THE FIRST CAMERA are noteGiCamera's, at the frame's head, before the pending flush
    // they may owe — U4 stage 3: this runs after the scene graph.)
    // The DDGI half runs FIRST and unconditionally: it is scene-fitted, so it
    // needs no camera at all, and it must run in plain VCT mode too — where
    // there is no PCC and the probe half below returns immediately. (Both
    // halves are driven once a frame, from the ONE authoritative view of the
    // scene: OgreEngine::renderOneFrame picks it, for the same reason the probe
    // budget must not be spent once per view.)
    mScene.openGiWalkFrame();     // one GI walk per frame; the first consumer runs it
    mGiCamPos = camPos; mGiCamPosKnown = true;
    planField(w);   // the field's batch (recorded FIRST, before the cascades, as it always ran)
    // THE CASCADE SCHEDULER (PHOTON_SPEC P0). Before the probe half and
    // unconditionally: it is per SCENE and per FRAME, it costs one quantise
    // and three comparisons per cascade when the camera has not left its step
    // cell, and it is a no-op in every arm but Photon's.
    // ...AND NOT ON A FRAME THAT IS ABOUT TO REBUILD THE WHOLE ARM (audit D7):
    // `applyPendingGi` runs LATER IN THIS SAME FRAME and its `rebuildVct`
    // rebuilds the chain at this very camera, so a scroll rebuild spent here
    // would be torn down within the frame that paid for it.
            // THE MOVEMENT SCAN, UNDER A CHAIN (G1). Without it `mGiMovedBoxes` is only
    // ever filled for a scene with a live probe budget, so a plain-VCT cascade
    // scene would have no idea WHERE anything
    // moved and every edit would mark the whole chain. It is epoch-gated like
    // every other consumer — a still scene runs no walk at all — and D4 makes
    // it the one walk the frame pays for. The walk itself records the boxes
    // (round-2 F4); this only spends them.
    if (!mVctCascades.empty()) {
        monitor::Stage boxesStage("engine.plan.boxes");   // the walk, its boxes, the marks (U4 stage 3)
        const auto tBoxes = std::chrono::steady_clock::now();
        struct BoxesTimed {
            double &us; std::chrono::steady_clock::time_point t0;
            ~BoxesTimed() { us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count(); }
        } boxesTimed{ mPlanLog.boxesMicros, tBoxes };
        JAH_TRY {
            if (mScene.ensureGiWalk(walkInputs())) {
                mPlanLog.boxes = unsigned(mScene.giWalk().cascadeDirty.size());
                absorbWalk(mScene.giWalk());
            }
            // A STILL OBJECT THAT IS MOVING RIGHT NOW IS RE-VOXELISED WHILE IT
            // MOVES (smoke rig 2026-09-15, ledger §320) — not left until the
            // settle. THE DEFECT, measured on the monolithic arm: a STILL-
            // classified cube dragged in the editor keeps a voxel copy of
            // itself at its OLD pose, because a geometry move restarts BOTH of
            // the GI scheduler's stability gates on every frame of the gesture, so
            // the full re-solve never fires during it; the every-tenth-frame
            // light tick (deleted by PHOTON-7 stage 4) then re-injected light over those
            // stale voxels and the cone's self-occlusion start bias paints
            // vertical stripes on the lit face (a 15 degree turn of a 2 m cube
            // displaces its corners 4.4 voxels at High).
            //
            // The settle was the right place to answer it only while an answer
            // cost a WHOLE from-scratch arm. It no longer does: the cascades the
            // mover's box (old united with new) actually reaches are marked
            // here, and the scheduler below spends AT MOST ONE of them in this
            // frame, innermost first — so the near field, which is what the user
            // is looking at, follows the object live and the outer cascades
            // drain within N frames of the gesture ending. The frame budget is
            // the same one a camera scroll lives inside.
            //
            // The MONOLITHIC arm is deliberately unchanged here: one volume
            // cannot be re-voxelised per frame at any useful resolution, and
            // what to do there is the owner's call, not this lane's.
            // THE GESTURE'S END (MOVER-1; the record's since U0 3c), before the marking below so the
            // demotion's own box is spent by this same frame's scheduler.
            if (!mScene.gestureActive()) endDragGesture();
            if (!mGiCascadeDirtyBoxes.empty() || mGiCascadeDirtyAll) {
                const auto before = [this]() {
                    unsigned m = 0u;
                    for (size_t i = 0; i < mVctCascades.size() && i < 32u; ++i)
                        if (mVctCascades[i].pending) m |= 1u << i;
                    return m;
                };
                // THE ROOT BOXES' GUARD (gi.rootBoxParity): which cascades the items' own boxes reach, exactly.
                unsigned exact = 0u;
                const bool parity = mEngine && mEngine->armRegistry().on(ArmId::GiRootBoxParity);
                if (parity)
                    for (size_t i = 0; i < mVctCascades.size() && i < 32u; ++i) {
                        const Ogre::Aabb box(mVctCascades[i].centre, Ogre::Vector3(mVctCascades[i].halfSize));
                        for (const Ogre::Aabb &d : mGiItemDirtyBoxes)
                            if (box.intersects(d)) { exact |= 1u << i; break; }
                    }
                const unsigned was = before();
                markDirtyCascadesPending(GiStaleReason::Moved);
                mPlanLog.marked = before();   // the pending set after the mark (the newly marked and the waiting)
                if (parity) {
                    // A cascade already pending before the mark counts as marked (the mark cannot un-mark it).
                    const unsigned got = mPlanLog.marked;
                    ++mPlanLog.rootChecks;
                    mPlanLog.rootMisses += unsigned(__builtin_popcount(exact & ~got));
                    mPlanLog.rootExtras += unsigned(__builtin_popcount(got & ~exact & ~was));
                }
                mGiItemDirtyBoxes.clear();
            }
        } JAH_CATCH(mError, (w.aborted = true, w));   // an exception ends the frame's GI after the field
    }
    w.camPos = camPos;
    {
        monitor::Stage pickStage("engine.plan.pick");   // the scheduler's pick (U5's planCascades), timed here
        const auto tPick = std::chrono::steady_clock::now();
        if (!mGiCachesDirty) planCascades(camPos, w);
        mPlanLog.pickMicros = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - tPick).count();
    }
    // (the general slot's cascade, else the reserved slot's cascade 0)
    mPlanLog.rebuild = w.rebuild >= 0 ? w.rebuild : (w.reserved0 ? 0 : -1);
    return w;
}

// THE FRAME'S GI WORK, RECORDED (ENGINE-UPGRADE-2B stage 2), in the order the frame has always
// paid it: the field's batch, then the cascade stage (cascade 0's field follow, the ONE
// re-voxelisation, the owed light tick, the settle step, the drag settle), then the probe
// budget. What it records is what planFrame decided; the light tick, the settle step and the
// drag settle are decided where they run because each reads what the work before it left
// (an injection this frame, a cascade still pending after the rebuild).
void PhotonComponent::recordFrame(const FrameWork &w) {
    // THE VOXELS' AREA STRATA, a measuring arm (gi.voxelAreaStrata; PHOTON-7 stage 5's 5-3 fix): read by the injections.
    if (mEngine) {
        const double an = mEngine->armRegistry().value(ArmId::GiVoxelAreaStrata);
        for (VctCascade &c : mVctCascades)
            if (c.lighting) c.lighting->setAreaStrata(an > 0.0 ? Ogre::uint32(an + 0.5) : 0u);
    }
    {
        monitor::PhaseScope phase("gi.field", mRoot->getRenderSystem());
        recordField(w);
    }
    if (w.aborted) return;
    if (w.cascadeStage) {
        monitor::PhaseScope phase("gi.cascades", mRoot->getRenderSystem());
        recordCascades(w);
    }
    // THE DIRECTIONAL LEVELS' DOOR (gi.regenerateDirectional; PHOTON-7 stage 2's read D1): cascade N's directional
    // volumes regenerated WHOLE from its level-0 light as it stands (step 0 and step 1, nothing else written) - what a
    // commit's own levels must already equal (gi.scroll_slab D).
    if (mEngine) {
        const double n = mEngine->armRegistry().value(ArmId::GiRegenerateDirectional);
        if (n >= 0.0 && size_t(n) < mVctCascades.size() && mVctCascades[size_t(n)].lighting)
            mVctCascades[size_t(n)].lighting->regenerateDirectional();
    }
    if (!mPcc || !mGiCamera) return;
    monitor::PhaseScope phase("gi.probes", mRoot->getRenderSystem());
    JAH_TRY {
        mGiCamera->setPosition(w.camPos);
        mPcc->setUpdatedTrackedDataFromCamera(mGiCamera);
        updateProbeBudget(w.camPos);
    } JAH_CATCH(mError, );
}

// THE ENGINE'S PER-FRAME GI STEP (the authoritative view, engine.pre): the readouts that
// landed (harvest), the frame's decisions (planFrame), its work (recordFrame).
void PhotonComponent::updateGiTracking(const Ogre::Vector3 &camPos, bool driverStereo) {
    // A FRAME THAT DRAINED NO RECORD OF THIS SCENE IS STILL (ENGINE-UPGRADE-2B stage 4): nothing the scheduler
    // reads changed, so it runs once for it as for a record that carries no change - a pending re-solve's
    // stability window advances and the re-solve lands. A screenshot's settle drains no record (the document's
    // clock does not move), and its picture at rest used to be taken with the re-solve still pending
    // (pool.world_sky_b's height_fog: two at-rest shots 0.1 % apart once the field settled faster).
    // A GRAPHICS REGION, BEFORE THE COMPUTE ONE (ENGINE-UPGRADE-ASYNC-3 stage 1): the re-solve it lands is a
    // refresh (refreshGlobalIllumination), which may rebuild an arm or re-place the probe grid - texture
    // creations and render passes. It ran first in the GI step and still does.
    {
        GiRegion still(RegionKind::Graphics);
        if (mGiPlan.pushed && mGiPlan.frame != giWriterFrame()) plan(FrameInputScene(), false);
    }
    // THE COMPUTE REGION: the GI step - compute-legal, bracketed in the region row only
    // (gi.region_compute_only).
    GiRegion region(RegionKind::Compute);
    // ITS GPU SPAN, one monitor row (ENGINE-UPGRADE-ASYNC-3 stage 2: THE JOB the window is measured
    // against; nothing is constructed while the monitor is off - CacheScope's own rule).
    monitor::CacheScope stepRow(CacheKind::Gi, WorkReason::None, 0ull, "gi.step", mRoot->getRenderSystem(), this);
    stepRow.markAggregate();   // its dispatches no child row names file their own (photonDispatch)
    // ITS PHASES ARE ROWS (PHOTON-7's naming step: gi.harvest, gi.plan, gi.field, gi.cascades, gi.probes), each filed
    // only when it dispatched or submitted - so a submission's bubble is placed, never gi.step's own time.
    {
        monitor::PhaseScope phase("gi.harvest", mRoot->getRenderSystem());
        harvest();     // before any of this frame's GI work is recorded
    }
    // THE GI FREEZE (M1's measuring arm, "gi.freeze"): no cache work is planned - the field, the cascades, the settle,
    // the ticks stand as they are.
    if (mEngine && mEngine->armRegistry().on(ArmId::GiFreeze)) return;
    FrameWork work;
    {
        monitor::PhaseScope phase("gi.plan", mRoot->getRenderSystem());
        work = planFrame(camPos, driverStereo);
    }
    // AN ASYNCHRONOUS SCENE's RECORD DEFERS LIKE ITS BUILD (SHADER-SYSTEM-1 7a): a permutation still missing goes to
    // the background compiler, its dispatch is skipped, and the arm is rebuilt whole once nothing is in flight.
    deferDispatches([&]() { recordFrame(work); });
    // A STILL FRAME FILES NO GI ROW (gi.coalesce): the row exists only when the step dispatched (or submitted: a
    // bubble its phases place).
    if (!computeRegionDispatched() && !stepRow.submittedInside()) stepRow.cancel();
}

// THE FRAME'S RESULTS, HARVESTED: the voxel feeds' device readouts that have landed (the
// cascades' readings giStatus reports), never waited on.
void PhotonComponent::harvest() {
    serviceVoxelReadouts();
    harvestBrickMasks();
    harvestFeedback();
}

// THE BRICK MASK (PHOTON-7 stage 3): every cascade's landed readings, oldest first, folded into the brick-wise most since the
// door last took them; a reading taken at another box corner starts the fold again (its bricks are other cells). The last
// reading's counts are the status's: a brick is ACTIVE when a word reads one code or more (a relative change of 1 %).
void PhotonComponent::harvestBrickMasks() {
    std::vector<Ogre::uint32> words;
    // NONDET-1's DETECTOR (gi.foreignDetect = N codes): the readings of the frames since the arm came on
    const double foreignBar = mEngine ? mEngine->armRegistry().value(ArmId::GiForeignDetect) : 0.0;
    if (foreignBar <= 0.0) mForeignArmedFrame = 0u;
    else if (!mForeignArmedFrame) mForeignArmedFrame = giWriterFrame();
    for (VctCascade &c : mVctCascades) {
        if (!c.lighting) continue;
        Ogre::Vector3 origin;
        Ogre::uint32 dims[3];
        Ogre::uint64 readingFrame = 0u;
        while (c.lighting->takeBrickReading(words, origin, dims, &readingFrame)) {
            ++c.brickReadings;
            if (mForeignArmedFrame && readingFrame >= mForeignArmedFrame) {
                // per reading: each word's largest brick (its index) and the bricks over the bar; word 0's over 100 codes
                // (THE SIGN BAR, READ-9: D is affine in the lamp with non-negative terms, so a relative change over 100 %
                // needs an old and a new term of OPPOSITE signs - a value no input of the injection makes)
                ++c.foreignReadings;
                float most[2] = { -1.0f, -1.0f };
                unsigned mostBrick[2] = { 0u, 0u }, over[2] = { 0u, 0u }, signOver = 0u;
                for (size_t i = 0; i + 1u < words.size(); i += 2u) {
                    for (unsigned w = 0u; w < 2u; ++w) {
                        float f;
                        std::memcpy(&f, &words[i + w], sizeof f);
                        float codes = f / 0.01f;
                        if (!std::isfinite(codes) || codes > 1e30f) codes = 1e30f;   // (a non-finite word reads over any bar)
                        if (codes > most[w]) { most[w] = codes; mostBrick[w] = unsigned(i / 2u); }
                        if (codes > float(foreignBar)) ++over[w];
                        if (w == 0u && codes > 100.0f) ++signOver;
                    }
                }
                if (most[0] > c.foreignDirectMax) { c.foreignDirectMax = most[0]; c.foreignDirectMaxBrick = mostBrick[0]; }
                if (most[1] > c.foreignBounceMax) { c.foreignBounceMax = most[1]; c.foreignBounceMaxBrick = mostBrick[1]; }
                if (!c.foreignFirstFrame && (over[0] || over[1])) {
                    const unsigned w = over[0] ? 0u : 1u;   // (word 0 named first when both cross in one reading)
                    c.foreignFirstFrame = readingFrame;
                    c.foreignFirstWord = w;
                    c.foreignFirstBrick = mostBrick[w];
                    c.foreignFirstCodes = most[w];
                    c.foreignFirstCount = over[w];
                    c.foreignFirstSkipped = c.lighting->getBrickReadingsSkipped();
                }
                if (signOver) {
                    ++c.signReadings;
                    if (!c.signFirstFrame) {
                        c.signFirstFrame = readingFrame;
                        c.signFirstBrick = mostBrick[0];
                        c.signFirstCodes = most[0];
                        c.signFirstCount = signOver;
                    }
                }
            }
            if (c.brickUnion.size() != words.size() || c.brickOrigin != origin || c.brickDims[0] != dims[0] ||
                c.brickDims[1] != dims[1] || c.brickDims[2] != dims[2]) {
                c.brickUnion.assign(words.size(), 0u);
                c.brickOrigin = origin;
                for (int a = 0; a < 3; ++a) c.brickDims[a] = dims[a];
                c.brickUnionReadings = 0u;
            }
            unsigned direct = 0u, bounce = 0u, active = 0u;
            const auto codes = [](Ogre::uint32 bits) {
                float f;
                std::memcpy(&f, &bits, sizeof f);
                return f / 0.01f;
            };
            for (size_t i = 0; i + 1u < words.size(); i += 2u) {
                c.brickUnion[i] = std::max(c.brickUnion[i], words[i]);
                c.brickUnion[i + 1u] = std::max(c.brickUnion[i + 1u], words[i + 1u]);
                const bool d = codes(words[i]) >= 1.0f, b = codes(words[i + 1u]) >= 1.0f;
                direct += d ? 1u : 0u;
                bounce += b ? 1u : 0u;
                active += (d || b) ? 1u : 0u;
            }
            ++c.brickUnionReadings;
            c.bricksDirectLast = direct;
            c.bricksBounceLast = bounce;
            c.bricksActiveLast = active;
        }
    }
}

bool PhotonComponent::takeGiBrickMask(int cascade, GiBrickMask &out) {
    out = GiBrickMask();
    if (cascade < 0 || size_t(cascade) >= mVctCascades.size()) return false;
    VctCascade &c = mVctCascades[size_t(cascade)];
    out.cascade = cascade;
    for (int a = 0; a < 3; ++a) out.dims[a] = int(c.brickDims[a]);
    out.origin = Vec3(float(c.brickOrigin.x), float(c.brickOrigin.y), float(c.brickOrigin.z));
    out.brickMetres = 8.0f * c.cell();
    out.readings = c.brickUnionReadings;
    const size_t n = c.brickUnion.size() / 2u;
    out.direct.resize(n);
    out.bounce.resize(n);
    for (size_t i = 0; i < n; ++i) {
        float d, b;
        std::memcpy(&d, &c.brickUnion[2u * i], sizeof d);
        std::memcpy(&b, &c.brickUnion[2u * i + 1u], sizeof b);
        out.direct[i] = d / 0.01f;
        out.bounce[i] = b / 0.01f;
    }
    out.available = n > 0u;
    std::fill(c.brickUnion.begin(), c.brickUnion.end(), 0u);   // the fold starts again
    c.brickUnionReadings = 0u;
    return out.available;
}

// THE PROBE UPDATE BUDGET (FIX WAVE B2) — what replaced P5a's "keep the nearest
// N probes live for ever".
//
// The budget is a RATE: `GiParams::updateBudget` probe re-captures per frame,
// spent on the probes that need them most. Three things make that work, and all
// three are corrections to the shipped dynamic-probe design:
//
//  1. mDirty ONLY, never setStatic. Upstream's collect rule is
//     `( areaLS.contains( trackedPos ) && !mStatic ) || mDirty`
//     (OgreParallaxCorrectedCubemapAuto.cpp:328-346), so raising the PUBLIC
//     mDirty field is sufficient on its own — the same field
//     updateAllDirtyProbes uses, cleared by updateRender after the capture.
//     Flipping mStatic was not: `setStatic` runs `switchInternalProbeStaticValue`,
//     which destroys and recreates the probe's INTERNAL scene node in the other
//     memory manager (F9). Probes therefore stay static for their whole lives
//     and nothing reparents anything.
//
//  2. mNumIterations = 1 on EVERY probe (set once, in buildPcc). In automatic
//     mode it is not an iteration count: above 1 a dirty probe renders in
//     `updateExpensiveCollectedDirtyProbes`, which wraps EACH probe in its own
//     `_beginFrameOnce`/`_endFrameOnce`; at 1 it renders inline in `updateRender`
//     with the frame's other workspaces. A budgeted probe wants the second.
//
//  3. A STALE SET, so the budget is a guarantee and not a heuristic — and so a
//     still scene costs NOTHING (ENGINE_CACHE_POLICY_SPEC P1, 2026-09-12). Every
//     probe carries "stale: owes a capture". Inputs mark it (staleProbeGrid,
//     with a reason — the invalidation table, spec §3: a GI rebuild or re-solve,
//     geometry moving or appearing, a light or material or sky or ambient or fog
//     change, time-varying content); the budget spends itself on stale probes
//     only, and with nothing stale it spends nothing. So every probe re-captures
//     within ceil(probes / budget) frames OF A CHANGE, whatever the priority
//     prefers — the property gi.budget pins — and the priority (staleness x
//     proximity x covers-a-moved-AABB) only decides the ORDER of the catch-up:
//     the probes the viewer is looking at and the ones a moving object is
//     inside come first.
//
//     WHAT IT REPLACED: the sweep used to REFILL itself whenever it emptied, so
//     one probe re-captured every frame of a still scene, for ever — 131 draws
//     and 19.3 ms a frame on the Showroom (spec §1), for a picture that could
//     not change. That refill was also, silently, the only thing that ever
//     brought reflections round after a material, sky or light-colour edit —
//     nothing invalidated a probe on any of them — which is why the refill and
//     the missing invalidations (P7) went out together.
//
//     v1 STALES THE WHOLE GRID per input, a mover included: indoors every
//     parallax shape contains everything (the A2 clamp), so area or shape
//     locality would discriminate nothing; v2 can add it for open fields.
//
// Called once per scene per frame, from the AUTHORITATIVE view only (F7): the
// engine picks one on-screen view per scene in renderOneFrame, because two views
// sharing a scene used to drive the tracker twice a frame with two different
// camera positions — which is both double the probe work and a priority that
// depends on view order.
void PhotonComponent::updateProbeBudget(const Ogre::Vector3 &camPos) {
    const Ogre::CubemapProbeVec &probes = mPcc->getProbes();
    const size_t n = probes.size();
    if (mProbeSlots.size() != n) mProbeSlots.assign(n, ProbeSlot());
    const int budget = std::max(0, mGi.updateBudget);
    mProbeUpdatesPerFrame = std::min(budget, int(n));
    if (!n || !budget) return;          // paused: nothing dirtied, nothing scanned

    if (mScene.ensureGiWalk(walkInputs())) absorbWalk(mScene.giWalk());

    // THE INPUTS THIS PASS CAN SEE FOR ITSELF (the rest arrive through the
    // setters: setLight, setPbrMaterial, setSky, attach/detach/visibility ...).
    // Geometry the probes capture that moved or arrived since the last scan —
    // GI geometry and unlit geometry alike — is out of date in every probe
    // that can see it, which in v1 is all of them.
    // WHAT MOVED THIS FRAME, CAPTURED BEFORE THE FLAGS ARE CLEARED (DRAG-1
    // round 2, F3). `mGiMovedBoxes` holds GI geometry only; a PROBE-ONLY item —
    // unlit geometry the probe faces capture but the voxels do not, an image
    // plane, a backdrop card — reports through `mProbeOnlyChanged` instead, and
    // it stales the grid exactly the same way. Reading the boxes alone made a
    // dragged image plane look like a STILL scene to the gesture rule below, so
    // it spent a capture on every frame of the drag, which is the whole defect.
    const bool movedThisFrame = !mScene.giWalk().movedBoxes.empty() || mProbeOnlyChanged;
    if (movedThisFrame || mGiItemsAppeared)
        staleProbeGrid(GiStaleReason::Moved);
    // (An ARRIVAL is not motion and does not arm the gesture: a thing that
    // appears once is an event the probes should answer. It is still deferred
    // while a gesture is running — it arrived into one — and the ceiling below
    // bounds how long that can last.)
    mGiItemsAppeared = mProbeOnlyChanged = false;

    // ---- THE MOTION DEFERRAL (DRAG-1, REFLECT F3) -------------------------
    // A PHOTOGRAPH OF A MOVING BOX IS OUT OF DATE BEFORE IT IS DISPLAYED, and
    // this frame's move stales it again on the next frame: during a drag the
    // budget bought one 512-square six-face HDR capture per frame — each with
    // `shadows JahshakaProbeShadowNode recalculate` on every face, so both of
    // the Mirror Room's point lamps re-rendered their probe-kind cubes six
    // times over — and every one of those captures was invalidated by the
    // frame after it. The work is not merely wasted: it is the bulk of the
    // measured 5-6 fps while the teapot is dragged.
    //
    // So the SPEND waits for the content to hold still. What does NOT wait is
    // the RECORD: `staleProbeGrid` above has already marked every slot, and
    // `framesSinceUpdate` keeps counting below, so the sweep guarantee keeps
    // its shape — every stale probe is re-captured within ceil(probes/budget)
    // frames OF THE CONTENT COMING TO REST, instead of within that many frames
    // of a move that has not finished happening. The picture the user is left
    // looking at when the drag ends is the same picture; only the frames
    // during the drag differ, and during the drag the probes were showing a
    // photograph of somewhere the object no longer is either way.
    //
    // THIS IS THE SHIPPED POLICY, NOT A NEW ONE. The probes are the STATIC
    // environment layer — the comment above says so for time-varying content
    // (a posing rig, a particle system, a clock-driven material): SSR, the
    // planar mirrors and the ray arm are what show a moving thing live. A box
    // that is still moving is exactly that case.
    //
    // WHAT IS NOT DEFERRED: staleness from any other input
    // (`mProbeStaleBeyondMotion` — a light, a material, the sky, an explicit
    // refresh). A lamp switched on during a drag reaches the probes in the
    // frame it is switched on.
    // A SINGLE MOVE IS NOT A GESTURE. A scripted setPosition, a nudge or a
    // paste has to reach the probes in the frame it happens: nothing can know
    // at the first move whether a second is coming, and one capture is the
    // honest price of finding out. So the deferral arms on the SECOND move,
    // and lifts after kProbeMotionSettleFrames frames with none — a drag costs
    // exactly that one wasted photograph instead of one a frame.
    //
    // "SECOND" IS WITHIN THE SETTLE WINDOW AND NOT ON THE NEXT FRAME, and that
    // is measured rather than cautious: the editor renders about TWO frames per
    // document edit during a drag (SMOKE-41: 170 monitor frames for 90 scripted
    // steps), so the moved boxes arrive on alternate frames and a rule that
    // wanted two CONSECUTIVE moving frames never fired at all — 59 captures
    // over a 60-frame drag, i.e. exactly the behaviour it was replacing.
    if (!movedThisFrame) {
        if (++mProbeMotionQuietFrames >= kProbeMotionSettleFrames) {
            mProbeDragActive = false;
            mProbeMotionRun = 0;
            mProbeDeferredRun = 0;      // a new gesture starts its ceiling fresh
        }
    } else {
        if (mProbeMotionRun) mProbeDragActive = true;   // a second move, still inside the window
        mProbeMotionRun = 1;
        mProbeMotionQuietFrames = 0;
    }
    bool deferring = mProbeDragActive && !mProbeStaleBeyondMotion;
    if (deferring) {
        // ...WITH A CEILING (DRAG-1 round 2, F4). A drag ends and a keyframed
        // object in play does not: without this, a motion that never stops is
        // one endless gesture and the probes would show the pre-motion room for
        // as long as it lasts. One capture every kProbeDeferredCaptureEvery
        // frames keeps a long motion live at a bounded price — see the constant
        // for the arithmetic.
        if (++mProbeDeferredRun >= kProbeDeferredCaptureEvery) {
            mProbeDeferredRun = 0;
            deferring = false;
        }
    }
    if (deferring) {
        // The queue still ages while it waits, so the order the settle spends
        // in is the order the wait earned.
        for (ProbeSlot &sl : mProbeSlots) ++sl.framesSinceUpdate;
        ++mProbeCapturesDeferred;
        return;
    }
    // TIME-VARYING CONTENT IS FROZEN (REALTIME_REFLECTIONS_SPEC O4 = A, lead
    // decision 2026-09-12): a posing rig, a particle system, a clock-driven
    // material or a live texture stales nothing by itself. SSR and planar
    // reflections show it live; the probes are the static-environment layer.

    // THE CATCH-UP RATE (spec D2) IS THE BUDGET (option A, the shipped answer:
    // no hitch, progressive — a 32-probe grid catches up in about half a second
    // at 60 Hz). Option B, a separate faster rate while probes are stale, was a
    // dead constant at 0 with a branch nobody could reach; raising the rate now
    // means raising the tier's budget, which is the same number the status
    // reports (clean-2 lane, 2026-09-13).

    // How much a probe covering something that just moved may jump the queue.
    // It cannot break the sweep guarantee (it only reorders within one), so the
    // value is about responsiveness, not correctness.
    static const float kMovedBoost = 8.0f;
    const float diag = std::max(mGiProbeRegion.getSize().length(), 1e-3f);

    std::vector<std::pair<float, size_t>> ranked;   // (-score, index): sorts ascending
    ranked.reserve(n);
    for (size_t i = 0; i < n; ++i) {
        ++mProbeSlots[i].framesSinceUpdate;
        if (!mProbeSlots[i].sweepPending) continue;
        const float d = (probes[i]->getArea().mCenter - camPos).length();
        const float proximity = 1.0f / (1.0f + d / diag);
        // The probe's AREA, not its SHAPE. The shape is the parallax box, and
        // since A2 clamps every one of those into the probe region they all
        // contain everything — a "covers what moved" test against them would be
        // true for every probe and would discriminate nothing (measured: the
        // budget-1 sweep picked a probe on the far side of the room while the
        // mover sat in front of the mirror). The AREA is the probe's share of
        // the region, which is exactly "the space this probe is responsible
        // for", and it is per probe.
        bool covers = false;
        for (const Ogre::Aabb &b : mScene.giWalk().movedBoxes)
            if (probes[i]->getArea().intersects(b)) { covers = true; break; }
        const float score = float(mProbeSlots[i].framesSinceUpdate) * proximity *
                            (covers ? kMovedBoost : 1.0f);
        ranked.emplace_back(-score, i);
    }
    const size_t take = std::min(size_t(budget), ranked.size());
    std::partial_sort(ranked.begin(), ranked.begin() + std::ptrdiff_t(take), ranked.end());
    // The non-motion debt is paid once the sweep it armed has drained: this
    // frame spends `take` of `ranked.size()` pending slots, so the last of them
    // is the frame the flag goes down (and a new non-motion input raises it
    // again through staleProbeGrid).
    if (take >= ranked.size()) mProbeStaleBeyondMotion = false;
    for (size_t k = 0; k < take; ++k) {
        const size_t i = ranked[k].second;
        probes[i]->mDirty = true;
        mProbeSlots[i].sweepPending = false;
        mProbeSlots[i].framesSinceUpdate = 0;
        // The slot keeps its reason until the capture is COUNTED
        // (latchProbeCaptures), which is where the monitor reads it.
        if (monitor::live())
            mProbeDirtiedThisFrame.emplace_back(unsigned(i), mProbeSlots[i].staleReason);
    }

    // (THE DYNAMIC-PROBE RESERVATION LIVED HERE and is DELETED, lane R2.) It
    // spent up to `GiParams::dynamicProbes` extra captures per frame on the
    // probes a MOVING object was inside, so that its reflection followed it
    // frame by frame. Movers are no longer in a probe capture at all
    // (kMovableBit): the reflection of a moving thing is the per-frame layers'
    // job — SSR and the planar mirrors — and re-photographing the room because
    // something walked through it is exactly the cost this program removes
    // (measured on the alive scene at Epic, where the column was the last
    // ~3 ms of per-frame probe work). What is left is the sweep above: a
    // guarantee about every STALE probe, spent at the tier's budget.
}

// THE MOVEMENT TERM OF THE GI SCHEDULER (FIX WAVE B3; the scheduler's since U0 3c).
//
// A quantized hash of every GI item's world AABB, deliberately STATELESS so that
// computing it cannot disturb the movement scan above (the two ran into each other
// in an earlier draft: whichever consumer looked first consumed the movement).
//
// What it buys: geometry that moves ARMS the scheduler's stability window, so the
// CHEAP paths run during the drag — the probes the object is inside re-capture on
// their next turn in the sweep — and exactly ONE re-solve lands when the movement
// stops. Before this, moving an object
// changed nothing at all until somebody pressed Refresh.
//
// Quantized to a 64th of the ITEM'S OWN largest extent: a settling physics body or an idle sway must not hold the mirror's
// stability window open for ever.
//
// PER ITEM, not per lit volume, and that is a correction rather than a taste:
// quantizing against the lit volume makes the signature change when the VOLUME
// changes, and the volume changes the moment GI first builds — so an idle scene
// spent one spurious re-solve immediately after arming (caught by gi.coalesce's
// "20 idle frames cost nothing at all"). An item's own size is a property of the
// item, so the hash of a still scene is still whatever the volume does.
unsigned long long PhotonComponent::giGeometryKey() const {
    // THE SCHEDULER'S GEOMETRY TERM (U0 3c: no longer a host-facing signature — planGi is its one reader, at the
    // drain, after the frame's change set landed). Not gated on the mode: the term is the GI items' geometry,
    // whatever the mode. Cached against the movement epoch: nothing written, nothing re-read.
    const unsigned long long epoch = mScene.transformEpoch();
    if (mGeomSigValid && mGeomSigEpoch == epoch && mGeomSigMode == mGi.mode) return mGeomSig;
    computeGiGeometrySignature();
    return mGeomSig;
}

// The movement quantum for one item, and the test that uses it. Shared by the
// signature above and the engine-side movement scan so the two can never
// disagree about what counts as having moved.
float PhotonComponent::giAabbQuantum(const Ogre::Aabb &a) {
    const Ogre::Vector3 s = a.getSize();
    return std::max(std::max(std::max(s.x, s.y), s.z) / 64.0f, 1e-4f);
}

bool PhotonComponent::giAabbMoved(const Ogre::Aabb &before, const Ogre::Aabb &after) {
    const float quantum = std::max(giAabbQuantum(before), giAabbQuantum(after));
    const Ogre::Vector3 dc = after.mCenter - before.mCenter;
    const Ogre::Vector3 dh = after.mHalfSize - before.mHalfSize;
    for (size_t ax = 0; ax < 3u; ++ax)
        if (std::fabs(dc[ax]) >= quantum || std::fabs(dh[ax]) >= quantum) return true;
    return false;
}

bool PhotonComponent::giPoseMoved(const Ogre::Aabb &local, const Ogre::Matrix4 &before, const Ogre::Matrix4 &after,
                                  const Ogre::Aabb &boxBefore, const Ogre::Aabb &boxAfter) {
    return localBoxCornersMoved(local, before, after, std::max(giAabbQuantum(boxBefore), giAabbQuantum(boxAfter)));
}

bool PhotonComponent::giPastNoise(const Ogre::Aabb &local, const Ogre::Aabb &recBox, const Ogre::Matrix4 &recXform,
                                  const Ogre::Aabb &box, const Ogre::Matrix4 &xform) {
    return boxMovedForShadows(recBox, box) || localBoxCornersMoved(local, recXform, xform, shadowMoveEpsilon(box));
}


// TRUE WHEN THE ARM WAS ACTUALLY (RE)BUILT, and that is a contract a caller
// depends on (the lead's fix-round item 1): `applyPendingGi` clears
// `mGiChainShapeDirty` — the VR column's debt, which no dirty BOX can express —
// only when a build really happened, because this function has three ways to
// come back having built nothing (no camera yet, a voxel input still streaming,
// nothing to voxelise). It used to clear the flag before calling, so a shape
// rebuild that deferred left the chain in the old column with nothing left to
// re-arm it: the next flush took the cheap `refreshCascadesFast` branch on the
// live chain and the headset kept the desktop's cascade set. The two paths that
// return false AFTER tearing the arm down need no flag: `teardownVct` clears the
// shape debt itself, and every teardown is followed by a build from the current
// table.
bool PhotonComponent::rebuildVct() {
    // THE PHOTON ARM IS THE ONLY ARM: camera-centred cascades from the cascade
    // table and the tracked camera. (The single scene-fitted volume is deleted —
    // D4-PHOTON-TIERS; where a probe grid is wanted it is still PLACED in the
    // content's region, computeProbeRegion, which is placement and not light.)

    // A CAMERA-CENTRED ARM NEEDS A CAMERA, AND WAITS FOR ONE (audit B3).
    // `mGiCamPos` is the authoritative view's last tracked position, and it is
    // the ORIGIN until the first frame has tracked one — while a scene open
    // pushes its GI before any frame renders. Building the chain there and
    // letting the first tracked frame discover that every cascade is a
    // teleport away cost N counted full rebuilds and voxelised the whole chain
    // TWICE on every open (measured: 8 rebuilds for 4 cascades, 4 of them
    // `cascadeFullRebuilds`; gi.cascades case 0). So the arm waits: nothing is
    // built, the request stays armed in `mGi`, and `updateGiTracking` asks for
    // the build on the frame a camera first appears — the same frame, because
    // the tracking update runs before `applyPendingGi` in `renderOneFrame`.
    // A scene that never gets a view never builds a camera-centred arm, which
    // is the honest answer rather than one built around a camera that does not
    // exist — and `giStatus().cascadesAwaitingCamera` says so, which is what
    // tells "no view yet" apart from "the build failed".
    //
    // BEFORE THE REBUILD IS COUNTED OR TIMED (round-2 review F4/F5): waiting is
    // not a rebuild. Counting it left a cascade open reporting `rebuilds` 2 for
    // one build and filed a zero-length `gi.rebuild` event in every capture.
    // The teardown still happens — an arm from before must not stay bound.
    if (!mGiCamPosKnown) {
        mGiLitVolume = mGiProbeRegion = Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO);
        teardownVct();
        mGiCascadeAwaitingCamera = true;
        return false;                    // nothing was built; see the return contract
    }
    mGiCascadeAwaitingCamera = false;

    // AND IT WAITS FOR THE ALBEDO IT IS ABOUT TO VOXELISE (BOOTVOX-1), the same
    // shape as the camera wait above and for the same reason: building now
    // means building again. See giVoxelTexturesPending — the request stays
    // armed through `mGiCachesDirty` and the flush retries on the frame the
    // last voxel-input texture is resident. Whatever is bound stays bound
    // while it waits (no teardown): a frame of the previous arm is a better
    // answer than a frame of nothing.
    if (giVoxelTexturesPending()) { mGiCachesDirty = true; return false; }

    // ...AND FOR THE SKY IT WILL READ (PHOTON-ENV-1 audit F7). The bounce
    // injection reads the environment where its cones escape, so a first chain
    // built before its sky's capture and convolution have landed is built over
    // no sky, and the cube's arrival a frame later (noteEnvironmentChanged) owes
    // it a whole settle — on EVERY boot of a sky + bounce + chain scene
    // (measured by gi.chain_converge case 0: one settle per boot before this
    // wait, none after). Same shape as the albedo wait, the same bound; see
    // giEnvironmentPending.
    if (giEnvironmentPending()) { mGiCachesDirty = true; return false; }

    // ...AND IT WAITS FOR THE WORLD TO BE ON SCREEN (OPEN_COVER_SPEC §2 A).
    // The same shape as the two waits above and for a related reason: this is
    // the longest single thing the engine does on the UI thread (1,025 ms on
    // Grand Showroom 2), and doing it while a load is still installing spends
    // it on a frame nobody can see — the loading cover's, the open runner's
    // slice boundary, the shader warm-up's 4x4 target. Nothing is built, the
    // request stays armed through `mGiCachesDirty`, and the first frame after
    // the reveal takes it (one STAGE at a time when that frame says so).
    //
    // ONLY A FIRST arm: a scene that already has one keeps every cheap path
    // while the next world loads, and a rebuild of a LIVE arm is not the cost
    // this defers.
    //
    // IT IS HERE AND NOT AT THE FLUSH because `setGlobalIllumination` — which
    // is how the mirror arms a freshly installed world — calls this function
    // DIRECTLY, and a guard at `applyPendingGi` never saw it (measured: three
    // gate reds whose common cause was the arm building inside the create).
    if (mScene.sceneLoading() && mVctCascades.empty() && !mVctVoxelizer) {
        mGiCachesDirty = true;
        return false;
    }

    ++mGiRebuilds;
    ++mGiPlacementSerial;   // the chain is placed anew (noteGiCascadeDirty's reach premise)
    // THE MONITOR'S GI EVENT (§4.7 / §4.8). A rebuild is the single most
    // expensive thing this engine does on the UI thread — measured in seconds
    // on a page return — so it is timed and tagged with the stale reason that
    // asked for it, or `None` when nothing recorded one.
    monitor::EventScope giEvent(MonitorEventKind::GiRebuild, monitor::reasonOf(mLastStaleReason),
                                "gi.rebuild", "vct");
    // Every early return below leaves "nothing built" showing in giStatus.
    mGiLitVolume = mGiProbeRegion = Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO);
    // ALWAYS from scratch - the arm's SHAPE (resolution, cascades, probe grid) is
    // decided here. (The reason this used to give - a voxeliser holding raw Item*
    // and a per-voxeliser material cache - is gone: the feed is the GPU scene and
    // the chain shares one store, refreshed in place and evicted on a death. That
    // store dies with the chain in the teardown below and the build makes a new one;
    // only a cascade's own rebuild, rebuildCascade, keeps it.)
    teardownVct();

    size_t itemCount = 0;
    {
        // The voxelisation and the first light injection: compute dispatches,
        // so the GPU half is a 0027 timestamp pair around them (the compositor
        // never sees this work and the frame's pass list cannot show it).
        monitor::CacheScope work(CacheKind::Gi, monitor::reasonOf(mLastStaleReason), 0,
                                 "vct.cascades.build", mRoot->getRenderSystem());
        itemCount = buildCascadeArm(mGiCamPos);
        work.setUnits(unsigned(itemCount));
        // NOTHING TO VOXELISE IS NOT WORK (ENGINE-5 review, ledger §208). An
        // empty scene, or one whose every item is excluded, left a units-0
        // `vct.rebuild` row in every capture — a cache row for a cache that was
        // not filled. The row is abandoned, not zeroed: the early return below
        // is the same decision.
        if (!itemCount) work.cancel();
    }
    if (!itemCount) { teardownVct(); return false; }   // stay armed; next churn re-flags

    mScene.bindGiVct(mVctLighting);   // this scene's passes read it from now on
    mGiReusedLastRefresh = false;

    // WHAT THE ARM LIT: the OUTERMOST cascade's box, which is what
    // `giStatus().boundsMin/Max` and `voxelMetres` report.
    mGiLitVolume = Ogre::Aabb(mVctCascades.back().centre,
                              Ogre::Vector3(mVctCascades.back().halfSize));
    // THE PROBE REGION IS THE CONTENT'S FITTED BOX (R5-ROOM; computeProbeRegion —
    // a placement heuristic pending A9). The probes are spread through it and
    // each one then photographs its own surroundings; `buildPcc` keeps the ones
    // that saw something and drops the rest.
    // ...AND NOT AT A RAY TIER (PHOTON-F12-PCC): `probeGridWanted`.
    Ogre::Vector3 mn, mx;
    const bool haveBounds = probeGridWanted() && computeProbeRegion(mn, mx);
    const Ogre::Aabb aabb = haveBounds ? Ogre::Aabb::newFromExtents(mn, mx)
                                       : Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO);
    if (haveBounds) {
        mGiProbeRegion = aabb;
        // STAGED, WHEN THE FRAME ASKED FOR IT (OPEN_COVER_SPEC §2 A). The
        // cascade arm above is 57 ms and the probe grid below is 673 on Grand
        // Showroom 2, so this is where a streaming open parks: the world draws
        // with the chain it has, and the next three streaming frames spend one
        // probe stage each. `Complete` — every other caller — falls straight
        // through and builds the grid in this call, as it always did.
        if (mGiStageBuild) {
            mGiStagedVolume = aabb;
            mGiBuildStage = GiBuildStage::ProbeScout;
        } else {
            buildPcc(mGiProbeRegion);
            // The probe grid now owns the shader's one env-probe slot in this
            // scene's passes, so the IBL cubemap must come OFF every datablock —
            // see OgreSky.cpp's long note, THE ENV-PROBE SLOT HAS ONE OCCUPANT.
            // Unconditional: applyReflectionToAll is a no-op walk when there is
            // no sky reflection.
            mScene.applyReflectionToAll();
        }
    }
    // LAST: the hysteresis floor inside giItemBounds must see the same record the
    // region was fitted against or the two could disagree about which items exist.
    if (haveBounds) noteProbeFitVolume(aabb, !probeRegionPinned());
    // A BUILT ARM MOVES THE TRANSFORM EPOCH (it did through the single volume's fit
    // record until D4-PHOTON-TIERS): the epoch-gated walks — the GI walk, the ray
    // tier's instance update, the geometry signature — re-read the world once after
    // a from-scratch build instead of trusting what they cached before it.
    mScene.noteSceneTransformWrite();

    // The DDGI layer, over the volume this build just lit. After the VCT
    // binding (the field joins the same SceneGiBinding) and after the PCC
    // build (the field is diffuse-only; the probes keep the specular they had).
    // A no-op — including a teardown of any previous field — when the toggle is
    // off, which is what makes `rebuildVct` the single place the arm's shape is
    // decided.
    //
    // THE FIELD RIDES CASCADE 0 (PHOTON_SPEC E1). It needs no cascade-specific
    // code here at all: cascade 0 IS `mVctVoxelizer`/`mVctLighting` by the
    // chain's own rule 5, so `buildIrradianceField` fits its probes to the
    // voxel box the innermost cascade was just built over. What the arm owes on
    // top of that is its WINDOW - `stepFieldWindow`, once a frame: it steps with
    // the eye (PHOTON-7 stage 5, 5-5), never with cascade 0's commits.
    //
    // (This is where the arm used to REFUSE the field and say so. The refusal
    // was correct at the pin it was written against: `initialize()` is
    // upstream's only placement API and it re-creates the atlases, so a field
    // on a scrolling cascade was either wrong or black. fork 822d538f5 (was 0044) added
    // the placement hook that was missing (`setFieldVolume`; its re-binding twin
    // setVctLighting is deleted, stage 5's read B4: no caller since the field's
    // window stopped following cascade 0) - and the refusal, and the measured cost
    // it quoted (plain cone diffuse leaking 0.97 of the light through a 0.5 m
    // wall), are history.)
    // ...AND THE FIELD IS THE LAST STAGE, for the same reason (§2 A). When the
    // probe stages are staged it rides behind them; when the scene has no probe
    // grid at all it is a stage of its own, because a cold field is 45 ms of
    // compute-shader compile.
    if (mGiStageBuild) {
        if (mGiBuildStage == GiBuildStage::Idle) mGiBuildStage = GiBuildStage::Field;
        return true;                     // the chain IS built; the stages owe the rest
    }
    const auto tField = std::chrono::steady_clock::now();
    buildIrradianceField();
    const double msField = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - tField).count();
    if (monitor::live())
        monitor::noteCacheWork(CacheKind::Gi, monitor::reasonOf(mLastStaleReason), 0,
                               "vct.field.build", 1u, float(msField));

    return true;                             // the arm was built, from the CURRENT table
}

// ===========================================================================
// PHOTON — THE CAMERA-CENTRED CASCADE SCHEDULER (PHOTON_SPEC.md P0)
// ===========================================================================
//
// WHAT IT REPLACED AND WHY IT IS OURS.
//
// The single-volume arm (deleted, D4-PHOTON-TIERS) fitted ONE voxel box around
// the scene's content under a 64 m cap: stand inside it and the bounce was
// right; walk out of it and the world went unlit, and a scene bigger than the
// cap was voxelised at metres per cell. Photon's arm is N camera-centred cascades — fine cells near the eye,
// coarse ones far away, and what escapes the outermost cascade takes
// `PhotonVoxelLighting`'s ambient hemisphere, i.e. the Sky Light (measured in
// spikes/photon-s1 §4.2: the horizon reads exactly the GI-off value, so there
// is no wall of darkness at the boundary).
//
// Upstream Ogre-Next HAS a cascade manager (`VctCascadedVoxelizer`); we never used
// it, and since ATOM-VOXEL-2 it (with `VctImageVoxelizer`) is deleted from our
// fork. Three measured reasons (spikes/photon-s1):
//   * it hard-wires `VctImageVoxelizer`, which reproduces NONE of the
//     rasteriser's bounce at any cache resolution (§2: 0 % in the big scene,
//     3.6-6.2 % at 64^3 in the small one, 195-261 % at 128^3 — the error
//     changes sign with geometry, so it cannot be calibrated away);
//   * it rebuilds every dirty cascade in the frame it notices, with no budget:
//     43-75 ms CPU frames on a diagonal walk (§4);
//   * its `buildRelative` has no guard against a camera jump longer than a
//     cascade, and that is not cosmetic — an ordinary 142 m "look at the room
//     from outside" move lost the GPU (`VK_ERROR_DEVICE_LOST`), a 2 km jump
//     segfaulted the next frame (§4.4).
//
// What we DO use is everything underneath it: `PhotonVoxelizer` (the rasteriser),
// `PhotonVoxelLighting`, and `PhotonVoxelLighting::addCascade` — the chaining that makes
// HlmsPbs sample N volumes with the pin's own cone-continuation (its
// per-cascade brightness stabilisation is NOT used: the bounces converge by feedback, PHOTON-7 stage 4, and
// fork 8f09c0cd4+155a56bf8+5230c9390+8282f6d70 (was 0074/0075) for the two defects it was compensating for). The
// cascade transforms reach the shader
// from the LIVE voxelisers every frame (`PhotonVoxelLighting::fillConstBufferData`
// builds `invXform` from `getVoxelOrigin()/getVoxelSize()`), so moving a
// cascade's region is picked up by the next frame with no extra push.
//
// THE SCHEDULER'S RULES, all of them:
//   1. Each cascade owns a lattice: `cell = 2*halfSize/resolution`, and it
//      re-centres when the camera crosses a plane of the `stepCells` lattice
//      (the pin's `consistentCascadeSteps` test). That lattice is ABSOLUTE
//      world space, not a radius about the camera it was built for, so a
//      re-centre arrives anywhere between the hysteresis band and a whole step
//      of travel — `step` is the SUPREMUM of the travel, never the distance
//      between two rebuilds. The new centre is quantised to the CELL lattice,
//      so the voxel grid never slides under the geometry.
//   2. AT MOST ONE cascade is re-voxelised per frame, innermost first. A
//      cascade that owes a rebuild and did not get the frame carries it (the
//      queue), and the queue is bounded: three owed rebuilds collapse into one,
//      because a rebuild is always AT THE CURRENT CAMERA and a backlog of old
//      positions is worthless work.
//   3. Godot's two DIRTY_ALL guards. A move of half a cascade's resolution or
//      more in cells means nothing of the old volume is reusable: every cascade
//      is queued at once and the counter says so. (In this arm a rebuild is
//      whole anyway, so the guard costs nothing to honour — it exists because
//      the incremental arms measured in P0's Stage B DO underflow without it,
//      and because a teleport must be a counted, bounded event rather than a
//      surprise.)
//   4. The ambient pair goes into EVERY cascade after every update that creates
//      or refreshes one. Upstream never does this and the room renders 2,2,2:
//      binding a `PhotonVoxelLighting` suppresses HlmsPbs' own ambient scene-wide
//      (`vctSpecular.w == 1` unconditionally), so a cascade with black
//      hemispheres is a cascade with no ambient at all (S1 §4.3).
//   5. Cascade 0 IS `mVctVoxelizer`/`mVctLighting`. Every binding, teardown,
//      status and material rule in this file goes on working unchanged.
//
// NOT here, and named so nobody looks for them: the sliced build, the double
// buffer and the blend fade (P0 Stage B measures whether they are needed), the
// per-cascade dirty path for edits (P2), the irradiance field riding a cascade
// (P1 — it needs a source patch: `IrradianceField` captures the voxel origin at
// `initialize()` and only ever binds cascade 0's textures, S1 §6).

std::vector<GiParams::GiCascadeDesc> PhotonComponent::resolveCascadeTable() const {
    std::vector<GiParams::GiCascadeDesc> table;
    const int wanted = std::min(std::max(mGi.cascadeCount, 0), kGiTierMaxCascades);
    for (int i = 0; i < wanted; ++i) {
        const GiParams::GiCascadeDesc &d = mGi.cascadeSet[i];
        // A half-specified row is not a request the engine can honour halfway:
        // the whole table falls back to the tier's, which is the documented
        // meaning of "0 = the tier decides".
        if (d.halfSize <= 0.0f || d.resolution <= 0) { table.clear(); break; }
        GiParams::GiCascadeDesc e = d;
        e.resolution = giCascadeResolution(d.resolution);   // 16..256, a multiple of 8 (GiParams.h: the passes' whole bricks)
        // A PINNED STEP IS VALIDATED LIKE A DERIVED ONE (audit B10). The clamp
        // below was applied only where the engine derived the step, so a table
        // could ask for a step of a tenth of a cell (a re-centre every frame,
        // for a volume that moved a tenth of a voxel) or of ten thousand cells
        // (the camera leaves the box long before it re-centres). Both ends are
        // the pin's own guard, and they belong to the value, not to where it
        // came from.
        if (e.stepCells > 0.0f)
            e.stepCells = std::max(1.0f, std::min(e.stepCells, float(e.resolution) * 0.5f));
        // ...AND A TABLE THAT DOES NOT GROW OUTWARD IS NOT A REQUEST THE
        // RENDERER CAN HONOUR HALFWAY. `addCascade` chains coarse over fine:
        // Ogre derives `cascadeMaxLod` from the ratio of the cells, so a finer
        // (or equal) outer cascade gives Log2 of a value <= 1 — a negative or
        // zero maximum LOD — and the march never hands over. Same rule as the
        // half-specified row above and as the mirror's: the whole table falls
        // back to the tier's.
        if (!table.empty() &&
            (e.halfSize <= table.back().halfSize ||
             e.halfSize * 2.0f / float(e.resolution) <=
                 table.back().halfSize * 2.0f / float(table.back().resolution))) {
            table.clear();
            break;
        }
        table.push_back(e);
    }
    if (table.empty()) {
        // THE TIER TABLE. High is the Ogre sample's set, which is the set
        // PHOTON_SPEC §5's cadence table is arithmetic on (5 / 7.5 / 7.5 / 7.5 m
        // steps) — P0 measures it before anything is tuned. Medium and Low keep
        // the same reach at their own resolution: the far cascade is what stops
        // a corridor going black, and losing it would cost more picture than
        // the cells it saves.
        // THE TIER TABLE IS `giQualityFacts` (GiParams.h) — the same function the
        // app generates its tier descriptions from, so a chain the renderer
        // builds and a chain a tooltip promises are one table (render audit A5).
        // Low is 2 cascades at 64^3 and NOT the quality dial's 32 (PHOTON_SPEC
        // §7 E2 (4)); the reasoning for each row is at the table.
        // ...AND WHICH COLUMN OF IT (V1-RIG item 4): the VR one when the view
        // driving GI is the headset's. `mGiDriverStereo` is written by the
        // once-a-frame driver hook and a change marks the caches dirty, so
        // entering or leaving a session rebuilds the chain from the other
        // column exactly once.
        const GiQualityFacts facts =
            giQualityFacts(mGi.quality, mGiDriverStereo ? GiViewProfile::Vr
                                                        : GiViewProfile::Desktop);
        for (int i = 0; i < facts.cascadeCount; ++i) table.push_back(facts.cascades[i]);
    }
    // THE STEP TABLE, when a row did not pin one: `giResolveCascadeSteps`
    // (Types.h) — the pin's `autoCalculateStepSizes(4)` shape met with THE
    // NEAR-FIELD GUARANTEE (kGiNearFieldRadiusFraction, CASCADE-STEP-1), which
    // is a ceiling on it. It lives in the header rather than here because
    // `world.tierTable()` reports the resolved steps and the guaranteed radius
    // a tier's chain would have, and a chain the renderer builds and a chain a
    // tooltip promises must be one table (render audit A5) — the derivation is
    // pure arithmetic on the row and needs no scene, no device and no Ogre.
    //
    // WHAT THE RULE MOVED, exactly — every row not named here is arithmetically
    // unchanged, in both columns:
    //   Medium  c0  32 -> 16 cells   5.000 -> 2.500 m   r -0.156 -> 2.344
    //           c1  24 -> 16 cells   7.500 -> 5.000 m   r  2.188 -> 4.688
    //   High    c0  64 -> 34 cells   5.000 -> 2.656 m   r -0.078 -> 2.266
    //           c1  48 -> 34 cells   7.500 -> 5.313 m   r  2.344 -> 4.531
    // (Epic is High's table.) LOW WAS ALREADY COMPLIANT at every row and in
    // both columns — its outermost cascade is only 20 m, so the "every cascade
    // steps the outermost one's distance" rule already gave cascade 0 a 2.5 m
    // step — and so is the outermost cascade of every tier, including the VR
    // column's pinned 16 cells (60 m box, 30 m step, 28.125 m guaranteed
    // against the 27.0 the rule asks of it).
    giResolveCascadeSteps(table.data(), int(table.size()));
    return table;
}

// The lattice cell a position falls in, for a lattice of `size` metres (floor, signed) - the STEP lattice's
// (kStepHysteresis's planes and the hold: holdCascade, planCascades' step test).
static inline long long jahQuantAxis(float pos, float size) {
    return (long long)std::floor(double(pos) / double(size));
}

// THE PLACEMENT QUANTUM, Q = 2^K (PHOTON-7 stage 10, 10-2e; the lead's ruling, the clipmap law - was Q = 2 since stage
// 1): a cascade's centre is the camera ROUNDED to the nearest multiple of Q of its cells (its step, a power of two:
// giPlacementQuantumCells) - the cell index returned is a multiple of Q. With the box's corner a multiple of Q (the
// half-size res / 2 cells, res a multiple of Q) every level up to K - a level-L texel is 2^L cells, the directional
// volumes' level 0 two - sits on the same WORLD lattice at every placement: a hit, a cone or the field reading a coarse
// level reads the same texel whichever placement holds it (the 33-cell step re-blocked level 4 between two reachable
// placements: gi.field_oracle_shells (6b), a floor read 0 against 6.4e-3). ONE quantiser for the sites that must
// agree: recentreCascade, placedForCamera, planScroll's target and the jump guard.
static inline long long jahQuantPlacement(float pos, float cell, float quantumCells) {
    const double q = std::max(2.0, double(quantumCells));
    return (long long)q * (long long)std::floor(double(pos) / (q * double(cell)) + 0.5);
}

// THE WORK LAW'S DOOR (PHOTON-7 stage 2): every cascade's commit count whose read-back has landed, folded into its
// cumulative counters (GiStatus::CascadeStatus::commitLit*, deltaMarched: stage 4's marches), never waited on.
void PhotonComponent::harvestCommitCounts() {
    for (VctCascade &c : mVctCascades) {
        if (!c.lighting) continue;
        Ogre::uint32 inSlab = 0, outside = 0, injections = 0, marched = 0;
        if (!c.lighting->takeCommitCount(inSlab, outside, injections, marched)) continue;
        c.commitLitSlab += inSlab;
        c.commitLitBand += outside;
        c.commitCounted += injections;
        c.deltaMarched += marched;
    }
}

size_t PhotonComponent::buildCascadeArm(const Ogre::Vector3 &camPos) {
    // A FROM-SCRATCH CHAIN RE-READS EVERY MATERIAL (the VCT lifecycle's own rule):
    // its store is a new one (teardownVct destroyed the last chain's), so every GI slot
    // is queued for conversion and the refresh is owed.
    mVctMaterialRefreshOwed = true;
    queueAllGiMaterials();
    const std::vector<GiParams::GiCascadeDesc> table = resolveCascadeTable();
    if (table.empty()) return 0;

    // World transforms must be current before voxelisation: the GPU scene's table
    // is brought current from them.
    giUpdateSceneGraph(mSceneMgr);

    mVctCascades.clear();
    mVctCascades.resize(table.size());
    mGiRelightAllOwed = false;   // every cascade is injected by this build
    // WHICH COLUMN OF THE TIER TABLE THIS CHAIN IS (V1-RIG fix round item 4).
    // Recorded at the build and not read back from the driver flag: the flag is
    // a live reading of who is driving and the CHAIN is what was built, and the
    // two differ for exactly as long as a profile change is owed (the frame
    // between `mGiChainShapeDirty` and the flush). `giStatus` reports this one,
    // so "the chain is the VR column" is a fact about the chain.
    mGiChainProfileVr = mGiDriverStereo;
    for (size_t i = 0; i < table.size(); ++i) {
        VctCascade &c = mVctCascades[i];
        c.halfSize   = table[i].halfSize;
        c.resolution = Ogre::uint32(table[i].resolution);
        // THE STEP IS THE PLACEMENT QUANTUM (10-2e: giPlacementQuantumCells - a power of two, the clipmap law)
        c.stepCells  = giPlacementQuantumCells(table[i].stepCells);
        // `correctAreaLightShadows` on the INNERMOST cascade only, which is the
        // upstream's own recommendation (its VctCascadeSetting, not in our fork): it is a
        // per-cascade memory and time cost and the near field is the only place
        // an area light's shadow is legible.
        c.voxelizer = new Ogre::PhotonVoxelizer(Ogre::Id::generateNewId<Ogre::PhotonVoxelizer>(),
                                             mRoot->getRenderSystem(), mRoot->getHlmsManager(),
                                             i == 0u /*correctAreaLightShadows*/,
                                             vctMaterialStore());
        c.voxelizer->setResolution(c.resolution, c.resolution, c.resolution);
        recentreCascade(c, camPos);
    }

    // An arm over no GI geometry is not built (the caller stays armed). Nothing is
    // recorded: each cascade's gather reads the GPU scene for itself.
    const size_t itemCount = countGiItems();
    if (!itemCount) {
        for (VctCascade &c : mVctCascades) { delete c.voxelizer; c.voxelizer = nullptr; }
        mVctCascades.clear();
        return 0;
    }


    // BUILT OUTERMOST FIRST, and the order is load-bearing rather than a
    // preference: a cascade's multi-bounce pass reads the cascades OUTSIDE it
    // (`addCascade` gives cascade i the chain i+1..N-1), so the coarse volumes
    // must hold light before the fine ones propagate through them. Upstream
    // iterates in reverse for the same reason and says so.
    //
    // AND IT IS ALL-OR-NOTHING. A build that throws half way through would
    // otherwise leave a chain whose cascades EXIST but hold nothing — the arm
    // reports four cascades, the shader samples four empty volumes, and the
    // scene renders with no GI and no error anyone can see. A failure tears the whole chain down and
    // reports nothing built, which is the state every caller already handles.
    JAH_TRY {
    for (size_t i = table.size(); i--; ) {
        VctCascade &c = mVctCascades[i];
        const auto tCascade = std::chrono::steady_clock::now();
        c.voxelizer->dividideOctants(1u, 1u, 1u);
        // THE FEED, per cascade (its own records: see VctCascade::feed). An empty
        // cascade needs no special path any more - the gather writes no records
        // and build() clears the volume, which is the honest empty picture.
        if (!c.feed) c.feed.reset(new detail::VoxelFeed());
        std::vector<uint32_t> mask;
        const VoxelGatherInputs in = cascadeGatherInputs(c, mask);
        gatherAndBuild(*c.feed, c.voxelizer, in);
        c.lighting = new Ogre::PhotonVoxelLighting(Ogre::Id::generateNewId<Ogre::PhotonVoxelLighting>(),
                                           c.voxelizer, table.size() == 1u);
        // ITS PLACE IN THE CHAIN (PHOTON-7 stage 1): the injection marches from it through every cascade outside it.
        {
            // ...with every cascade's cell, innermost first (the shells' ends are the world chain's, stage 1's read F1).
            std::vector<float> cells;
            for (const VctCascade &o : mVctCascades) cells.push_back(o.cell());
            c.lighting->setChainIndex(Ogre::uint32(i), cells);
        }
        // THE BOUNCE VOLUMES (the bounce's target, the direct terms) AT EVERY TIER: the delta injection keeps the direct
        // term to replace it (PHOTON-7 stages 2 and 4), bounces on or off.
        c.lighting->setAllowMultipleBounces(true);
        if (i + 1u < table.size()) {
            c.lighting->reserveExtraCascades(table.size() - i - 1u);
            for (size_t j = i + 1u; j < table.size(); ++j)
                c.lighting->addCascade(mVctCascades[j].lighting);
        }
        injectCascade(i);                 // a fresh VctCascade: never latched
        c.lightPlaced = true;             // its light is this placement's (a same-placement rebuild is a delta)
        c.lightPlacement = c.centre;
        c.lastCpuMs = float(std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - tCascade).count());
        c.built = true;
        ++c.rebuilds;
        // WHAT A BOOT COSTS, AND HOW OFTEN (BOOTVOX-1 needed it and nothing
        // reported it per rebuild): giStatus carries only the LAST rebuild's
        // cost, so a burst — a boot's, a teleport's — could not be added up.
    }
    // THE SCROLL SCRATCHES, one per cascade (PHOTON-7 stage 2) - here, in the arm's build (a graphics
    // region: they are texture creations), once every cascade's volumes exist.
    buildScrollScratches();

    // The head IS cascade 0 — from here on every existing rule in this file
    // (binding, teardown, material generation, status) sees the arm it knows.
    } JAH_CATCH(mError, abandonCascadeChain());
    if (mVctCascades.empty() || !mVctCascades[0].lighting) return abandonCascadeChain();
    mVctVoxelizer = mVctCascades[0].voxelizer;
    mVctLighting  = mVctCascades[0].lighting;
    mGiBuiltMaterialGeneration = mGiMaterialGeneration;
    mGiMaterialEdits.clear();   // a whole build read every material
    // A FROM-SCRATCH CHAIN OWES NOTHING: every cascade was just built from the
    // live scene, so whatever the dirty path had recorded is answered (G1).
    clearCascadeDirty();   // the list, the union's state and its members (decision 18.1)
    return itemCount;
}

// Re-centres one cascade's region on the cell lattice around `camPos` and
// records the camera it was placed for. Does NOT voxelise.
// THE CAMERA A CASCADE IS PLACED FOR: the eye, or under a placement pin (a measuring door, GiParams.h GiPlacementPin) the
// pin's recorded camera - for EVERY placement decision the cascade takes (its step test and the jump guard, a scroll's
// target, a rebuild's recentre), never the pin for one and the eye for another (PHOTON-7 stage 1, PREFLIGHT_1_2 W2: the
// scroll aimed at the eye while its commit recentred at the pin - an assert in Debug, the store misplaced in Release).
Ogre::Vector3 PhotonComponent::placementCam(size_t idx, const Ogre::Vector3 &eyePos) const {
    if (mPlacementPin.on && idx < mVctCascades.size() && idx < mPlacementPin.cascadeBuiltCam.size() &&
        !(idx < mPlacementPin.cascadeFree.size() && mPlacementPin.cascadeFree[idx])) {   // (a cascade left free: the eye)
        const Vec3 &p = mPlacementPin.cascadeBuiltCam[idx];
        return Ogre::Vector3(p.x, p.y, p.z);
    }
    return eyePos;
}

void PhotonComponent::recentreCascade(VctCascade &c, const Ogre::Vector3 &eyePos) {
    const Ogre::Vector3 camPos = placementCam(size_t(&c - mVctCascades.data()), eyePos);
    const float cell = c.cell();
    const long long lattice[3] = { jahQuantPlacement(camPos.x, cell, c.stepCells), jahQuantPlacement(camPos.y, cell, c.stepCells),
                                   jahQuantPlacement(camPos.z, cell, c.stepCells) };
    recentreCascadeAt(c, lattice, camPos);
}

void PhotonComponent::recentreCascadeAt(VctCascade &c, const long long lattice[3], const Ogre::Vector3 &builtCam) {
    ++mGiPlacementSerial;
    const float cell = c.cell();
    c.latticeX = lattice[0];
    c.latticeY = lattice[1];
    c.latticeZ = lattice[2];
    c.centre = Ogre::Vector3(float(double(c.latticeX) * double(cell)),
                             float(double(c.latticeY) * double(cell)),
                             float(double(c.latticeZ) * double(cell)));
    c.builtCam = builtCam;
#ifndef NDEBUG
    // THE LATTICE THE VOXELISER'S EXACTNESS RESTS ON (ENGINE-UPGRADE-U5 decisions 12.4 and 14.9; the piece's
    // note at its per-lane group-box cull): origin + cell x id is EXACT in a float for every voxel when the
    // cell is a dyadic rational of s significant bits, the box's corner an exact multiple q of it, and
    // |q| + resolution < 2^(24 - s) - every lattice point then fits the float's 24-bit significand. The
    // shipped cells have s <= 4 (10/128 = 5 x 2^-6, 20/128, 30/64 = 15 x 2^-5, 120/64), so the bound is
    // 2^20 cells from the origin: 81 km at the finest cell. A placement past it is a bug, not a case.
    {
        int e = 0;
        double mantissa = std::ldexp(std::frexp(double(cell), &e), 24);
        assert(mantissa == std::floor(mantissa) && "a cascade's cell is a dyadic rational");
        int sigBits = 24;
        while (sigBits > 1 && std::fmod(mantissa, 2.0) == 0.0) { mantissa *= 0.5; --sigBits; }
        assert(sigBits <= 12 && "a cascade's cell is a SHORT dyadic rational");
        const double limit = std::ldexp(1.0, 24 - sigBits);
        const Ogre::Vector3 lo = c.centre - Ogre::Vector3(c.halfSize);
        for (int a = 0; a < 3; ++a) {
            const double q = double(lo[size_t(a)]) / double(cell);
            assert(q == std::floor(q) && "a cascade's corner is an exact multiple of its cell");
            assert(std::fabs(q) + double(c.resolution) < limit &&
                   "a cascade's lattice points are exact floats (|corner / cell| + resolution < 2^(24 - bits))");
            (void)q;
        }
        (void)limit;
    }
#endif
    if (c.voxelizer)
        c.voxelizer->setRegionToVoxelize(Ogre::Aabb(c.centre, Ogre::Vector3(c.halfSize)));
}

// WHAT A CASCADE VOXELISES, and the rule behind it. (An EMPTY cascade needs
// no rule any more: the gather writes no records and build() clears the volume.
// RULE 1 - attach once, never re-select - is gone with the attached set.)
//
// EVERY INSTANCE AT EVERY CASCADE (PHOTON-7 stage 10-3; L9 is physics: the renderer follows the ray). A small object
// is geometry at every level: a coarse cell holds it by its coverage (the voxeliser's triangle-box test marks the cell,
// the coverage and the merge weigh it), exactly as the finer cascades already did. RULE 2 - "a coarse cascade declines
// what cannot fill half a voxel of it" (an instance's longest extent under half the cell: 0.234 m at High's c2, 0.94 m
// at c3) - is DELETED: a voxel ray reads cascade j over its shell (c2 from 1.875 m, c3 from 5.6 m), so every ray past
// 1.9 m passed through a lamp's bulb, a post or a shade - measured: the court's 0.20 m emitter was in no reflection,
// its c2 store 0 (spikes/photon-7/stage10/10-3/r2/emitters). Its cost, measured on Bistro Exterior at High in six ABBA
// blocks (spikes/photon-7/stage10/10-3/r2/rule2): c2 +35 instances (+0.5 % triangles), c3 +280 (+12.7 %), the cascades'
// GPU work within the blocks' noise (under 0.2 ms a frame on a walk).

// AND THE LOD FRACTION IS A DIFFERENT NUMBER, MEASURED (ATOM-3 A2, the render
// audit's A2). Until that lane ONE constant answered two unrelated questions —
// "is this whole object too small for the grid" (the deleted rule 2) and "how
// coarse a baked level may stand in for this mesh" — and the second answer was
// wrong by two orders of magnitude.
//
// WHY HALF A CELL IS NOT THE ANSWER FOR A LEVEL. A voxel is written by a
// TRIANGLE-BOX OVERLAP TEST (Voxelizer_piece_cs.any:411) and the occupancy it
// records is BINARY: one intersecting triangle fills it, none leaves it empty.
// So a level whose worst deviation is `e` moves the surface across a cell
// BOUNDARY wherever the surface sat within `e` of one — about `e / cell` of the
// object's surface voxels — and the cone march's transmittance through a
// flipped voxel changes by a whole factor. At `e = cell / 2` that is HALF the
// shell. The old argument ("a consumer that samples at `cell` cannot represent
// a difference below one sample") is the argument for a POINT-SAMPLED signal;
// this consumer integrates a volume, and it is the boundary, not the sample,
// that moves.
//
// THE NUMBER IS A MEASUREMENT, not an argument (spikes/atom-3/FINDINGS.md §1):
// 1,000 instances of an imported 6,768-triangle sphere (baked errors 3.1 / 5.2 /
// 10.7 / 21.4 mm), the High tier's four cascades (cells 78 / 156 / 469 /
// 1875 mm), three poses, one cascade's level moved per arm against an
// all-level-0 reference that reproduces bit-for-bit:
//
//   cascade / e per cell |  0.004  0.007  0.011  0.027  0.067  0.137  0.274
//   c2 (469 mm cell)     |    -     70/255  70    112     -      -      -
//   c3 (1875 mm)         |   3/255   4      7      -      -      -      -
//   c0 (78 mm)           |    -      -      -      -    2/255   2      3
//
// (worst channel delta over the three poses; the c2 row's 70/255 is 3,026
// pixels of 230,400 above 1/255, spread over the whole frame and stable across
// a repeat.) TWO THINGS FALL OUT. First, the same RATIO costs wildly different
// pictures in different cascades — 0.274 of a cell costs 3/255 in cascade 0 and
// 0.007 of a cell costs 70/255 in cascade 2 — because what decides the damage
// is whether that cascade is the FINEST one holding the surface the camera is
// looking at (at the 25 m pose cascades 0 and 1 stand in empty space and
// cascade 2 owns the near field). So a per-cascade factor by INDEX, which is
// what the audit expected, is not what the measurement supports: the index is
// not the variable. Second, on that fixture the only fraction that holds every
// arm inside 4/255 is below 1/151 (the ratio at which cascade 2 takes level 1),
// so:
//
//   kCascadeLodCellFraction = 1/256
//
// AND WHAT THAT NUMBER IS NOT, measured on two further fixtures (ATOM-3-FIX,
// spikes/atom-3/FINDINGS.md §6): it is NOT a picture bound (measured by capping
// a WHOLE cascade at a level; fractions between the fixture's item scales were
// not run — an extrapolation that changes nothing, since such a fraction would
// forfeit most of the saving). Take the same
// protocol to an AVENUE — 353 imported instances at three scales and mixed
// distances over 90 m of depth, as a thin knot tube and again as ATOM-3's
// convex sphere — and the outermost cascade becomes the only cover of what the
// camera sees at the mid and far poses. There, cascade 3 at LEVEL 1 (an error
// of 0.00094 of its cell, four times STRICTER than this constant) already costs
// 62-80/255 on sparse pixels and 400-2,300 pixels above 4/255, and the fourth
// level does not make the worst pixel any worse — it is the same pixel at the
// same magnitude, because a BINARY occupancy flip is not proportional to the
// error that caused it. No non-zero fraction is inside 4/255 for a cascade in
// that role.
//
// So this constant is honestly described as: the fraction at which a cascade
// that is NOT the finest cover of the camera's surfaces stays inside 4/255,
// and which keeps the outermost cascade's 4-5x saving (measured 4.8x and 3.9x
// on those two fixtures, 4.0x on the lattice). A real picture bound is a
// question about a cascade's ROLE, which the scheduler knows and a constant
// cannot — the measured follow-up, not a number to tune (FINDINGS.md §6).
//
// WHAT IT STILL BUYS, which is the reason it is not simply 0: the win was never
// spread over the chain, it is concentrated in the OUTERMOST cascade (225 ms of
// a ~300 ms chain on that lattice, spikes/atom-2) — and the outermost cascade
// has the largest cell, so it is exactly the one a small fraction still lets
// take a coarse level. On that lattice the outer cascade keeps level 2 (4x less
// geometry) where it used to take level 4 (16x) and its worst pixel goes from
// 112/255 to 4.
//
// AND THE REFERENCE IS NOT THE TRUTH: every number above is a DIFFERENCE from
// voxelising the authored mesh, which at a 1.875 m cell is itself a crude
// integral. The fraction bounds how far the proxy may move the picture we
// already ship; it is not an error bound against light transport.
using detail::kCascadeLodCellFraction;   // (its one home: photon/CascadeLevelBound.h - the cache rays' level bound reads it)

// WHAT A CASCADE'S GATHER IS ASKED (ATOM P4b). The level rule is no CPU walk: its
// terms are handed to the gather job, which applies them to every instance on the
// device (JahVoxelGather_cs.glsl).
//
//   * THE LEVEL RULE: `allowedWorldError(kCascadeLodCellFraction, cell, scale)` and
//     the coarsest baked level whose bound is below it - `cascadeVoxelLod`'s rule,
//     word for word, walking the level table's bounds (GpuMeshLevel::bound), which
//     are the same baked errors `lodBoundsFor` answers. `scale` is the largest
//     column length of the instance's world rows, the derived scale's largest axis.
//   * RULE 1 IS GONE, not moved: it existed to spare `removeAllItems` re-deriving
//     every mesh buffer, and there are no attached items and no per-voxeliser mesh
//     buffers any more - the geometry rows are the GPU scene's, written once.
//
// WHAT IT NEVER READS is unchanged: the camera, the drawn LOD and the LOD bias.
PhotonComponent::VoxelGatherInputs PhotonComponent::cascadeGatherInputs(const VctCascade &c,
                                                            std::vector<uint32_t> &mask,
                                                            const Ogre::Vector3 *centre) const {
    VoxelGatherInputs in;
    in.cell = c.cell();
    in.tolerance = kCascadeLodCellFraction;
    // ONE applied answer: the document's request met with the run-wide latch
    // (`GiStatus::cascadeVoxelLod` reports it).
    in.lod = mCascadeVoxelLod;
    if (mGi.cascadeInstanceCap > 0) {
        budgetMaskFor(c, centre ? *centre : c.centre, mask);
        in.budgetMask = &mask;
    }
    return in;
}

// THE INSTANCE BUDGET (PHOTON_SPEC §7 E2 (1), audit B7) - the one CPU walk left on
// the voxel path, and only when the document opts in (`cascadeInstanceCap` > 0).
//
// THE RANKING, and why it is size IN CELLS: `size / cell` is how many of THIS
// cascade's voxels an object spans, which is exactly how much of this cascade's
// picture it can possibly be. Distance to the cascade's own centre breaks ties.
// REACH BEFORE SIZE (round-2 review F3): the primary key is "can this cascade
// reach it" - its box grown by one step, so what it is about to scroll into is
// kept too. The pick is written as a bit per instance slot for the gather.
//
// WHY IT STAYS ON THE CPU: a top-K over a partial sort is a GPU radix select, not a
// one-pass predicate, and this lane moved the predicates. Stated, not hidden.
void PhotonComponent::budgetMaskFor(const VctCascade &c, const Ogre::Vector3 &centre,
                                    std::vector<uint32_t> &mask) const {
    const float cell = c.cell();
    const int cap = std::max(0, mGi.cascadeInstanceCap);
    mask.assign((mScene.itemNodes().size() + 31u) / 32u, 0u);
    if (!cap) return;
    const float reach = c.halfSize + c.step();
    const Ogre::Aabb reachBox(centre, Ogre::Vector3(reach));
    struct Ranked { bool reachable = false; float cells = 0.0f; float dist2 = 0.0f;
                    size_t slot = 0; };
    std::vector<Ranked> ranked;
    ranked.reserve(mScene.itemNodes().size());
    for (const auto *np : mScene.itemNodes()) {
        Ogre::Item *item = np->item;
        if (!item || !(item->getVisibilityFlags() & kGiGeometryBit)) continue;
        if (np->itemSlot == size_t(-1)) continue;
        const Ogre::Aabb wa = item->getWorldAabb();
        const Ogre::Vector3 h = wa.mHalfSize;
        const float extent = std::max(std::max(h.x, h.y), h.z) * 2.0f;
        const Ogre::Vector3 d = wa.mCenter - centre;
        ranked.push_back({ reachBox.intersects(wa), extent / cell, d.dotProduct(d), np->itemSlot });
    }
    const size_t take = std::min(size_t(cap), ranked.size());
    std::partial_sort(ranked.begin(), ranked.begin() + take, ranked.end(),
                      [](const Ranked &a, const Ranked &b) {
                          if (a.reachable != b.reachable) return a.reachable;
                          if (a.cells != b.cells) return a.cells > b.cells;
                          return a.dist2 < b.dist2;
                      });
    for (size_t i = 0; i < take; ++i)
        mask[ranked[i].slot >> 5u] |= 1u << (ranked[i].slot & 31u);
}

// THE MONITOR'S ROWS OF A CASCADE'S VOXEL WORK, a compile-time constant per cascade index for the
// reason EnginePrivate.h's CacheScope header gives (nothing is constructed at the call site while
// the monitor is off): `vct.cascadeN` one per rebuild (a whole one or a scroll's commit), with the GPU
// pair; `vct.voxelN` the voxelisation inside it (ENGINE-UPGRADE-U5 stage 1: the gather and build of
// a whole one, or the scroll's last chunks and its copies); `vct.scrollN` a scroll's chunk frame
// before its commit; `vct.scrollCopyN` the scroll's COPIES inside whichever of the two holds them (the
// target's clear and the overlap into it at the scroll's first step, the target into the live volumes at
// its commit) - the part of a scroll that does not scale with the slab: every texel of the store, read
// and written (70 B a voxel at level 0: 147 MB at 128^3), measured 0.70 - 0.76 ms at 128 cells
// (gi.scroll_slab's bar subtracts it: spikes/ship-fff575ecb/PHOTON-REPORT.md).
static const char *const kRowNames[8] = { "vct.cascade0", "vct.cascade1", "vct.cascade2",
                                          "vct.cascade3", "vct.cascade4", "vct.cascade5",
                                          "vct.cascade6", "vct.cascade7" };
static const char *const kVoxelRowNames[8] = { "vct.voxel0", "vct.voxel1", "vct.voxel2", "vct.voxel3",
                                               "vct.voxel4", "vct.voxel5", "vct.voxel6", "vct.voxel7" };
static const char *const kScrollRowNames[8] = { "vct.scroll0", "vct.scroll1", "vct.scroll2",
                                                "vct.scroll3", "vct.scroll4", "vct.scroll5",
                                                "vct.scroll6", "vct.scroll7" };
static const char *const kScrollCopyRowNames[8] = { "vct.scrollCopy0", "vct.scrollCopy1", "vct.scrollCopy2",
                                                    "vct.scrollCopy3", "vct.scrollCopy4", "vct.scrollCopy5",
                                                    "vct.scrollCopy6", "vct.scrollCopy7" };

// THE INNER RE-MARCH'S REGION (PHOTON-7 stage 4's read R4; D4: only the voxels whose march reaches the changed cells are
// re-marched). A voxel of inner cascade j marches its lights on fixed world shells: cascade k's level-0 cells for the
// distances [D_{k-1}, D_k), the OUTERMOST's from D_{n-2} to its box's exit, then the sun unoccluded or the lamp. So a change
// of cascade idx's cells inside a world box F reaches:
//   - idx not the outermost, an INNER cascade j: the voxels within D_idx of F (its shell's end; plus a cell of idx and of the
//     next, the march's last sample) - F grown by that reach;
//   - the OUTERMOST (any j), and EVERY cascade's OWN commit (j == idx; PHOTON-7's walk hitch: the light-blind band computed
//     3-29x a slab, 99.86-100 % of it unchanged), PER LIGHT: toward the SUN (direction u) the voxels p with p + t u in F for
//     some 0 <= t <= the march's reach (the outermost: to its exit) - F swept against u, the t-range where the swept box
//     meets cascade j's box (per axis), its two ends' boxes' hull; toward a LAMP at q of range R: the voxels p within R
//     whose segment to q crosses F - the cone from q through F beyond it, inside the frustum between F and its copy scaled
//     about q by min(R, |f - q| + reach) / (q's nearest distance to F) (every such point is q + s (f - q), s <= R / |f - q|,
//     and its march meets F within the reach), a lamp inside F its range's box; an area light its range's box (its
//     rectangle is not a point). An own commit's regions are cut to F grown by the reach (its march reads its own cells no
//     farther).
// Every region grows by a cell of idx and of j (the march's samples and the voxel's own extent), is cut to j's box and
// aligned to the injection's 4^3 groups; past the injection's box count the regions fold into their union (a bound). The
// injection marches each group once (LightInjection's union).

bool PhotonComponent::innerRemarchRegion(size_t idx, size_t j, const std::vector<Ogre::Aabb> &changed,
                                         Ogre::PhotonCommitLight &light, std::vector<Ogre::Aabb> &world, size_t reserve) {
    const VctCascade &outer = mVctCascades[idx];
    const VctCascade &inner = mVctCascades[j];
    const bool outermost = idx + 1 >= mVctCascades.size();
    const Ogre::Aabb ib(inner.centre, Ogre::Vector3(inner.halfSize));
    const Ogre::Vector3 bLo = ib.getMinimum(), bHi = ib.getMaximum();
    std::vector<std::pair<Ogre::Vector3, Ogre::Vector3>> regions;   // world (lo, hi)
    // THE MARCH's REACH in cascade idx's cells: its shell's end plus a cell of idx and of the next (the outermost: its exit)
    double reach = std::numeric_limits<double>::infinity();
    if (!outermost) {
        reach = 0.0;
        for (size_t k = 0; k <= idx; ++k) reach += 8.0 * double(mVctCascades[k].cell());
        reach += double(outer.cell()) + double(mVctCascades[idx + 1].cell());
    }
    const bool bounded = std::isfinite(reach);
    if (!outermost && j != idx) {
        for (const Ogre::Aabb &f : changed)
            regions.push_back({ f.getMinimum() - Ogre::Vector3(float(reach)), f.getMaximum() + Ogre::Vector3(float(reach)) });
    } else {
        SceneLightList::Consumer consumer;
        consumer.boxMin = bLo;
        consumer.boxMax = bHi;
        SceneLightList::Selection chosen;
        sceneLightListOf(mSceneMgr).select(mSceneMgr, consumer, chosen);
        for (const Ogre::Light *l : chosen.lights) {
            const Ogre::Light::LightTypes type = l->getType();
            for (const Ogre::Aabb &f : changed) {
                const Ogre::Vector3 fLo = f.getMinimum(), fHi = f.getMaximum();
                // AN OWN COMMIT's region stops at F grown by the reach (its march reads its own cells no farther)
                const auto push = [&](Ogre::Vector3 lo, Ogre::Vector3 hi) {
                    if (bounded) {
                        lo.makeCeil(fLo - Ogre::Vector3(float(reach)));
                        hi.makeFloor(fHi + Ogre::Vector3(float(reach)));
                    }
                    regions.push_back({ lo, hi });
                };
                if (type == Ogre::Light::LT_DIRECTIONAL) {
                    const Ogre::Vector3 u = -l->getDerivedDirection().normalisedCopy();
                    double t0 = 0.0, t1 = std::numeric_limits<double>::infinity();
                    bool meets = true;
                    for (int a = 0; a < 3 && meets; ++a) {
                        const double ua = double(u[a]);
                        if (std::fabs(ua) < 1e-6) {
                            meets = !(fHi[a] < bLo[a] || fLo[a] > bHi[a]);
                            continue;
                        }
                        // (F - t u) meets B on this axis: fLo - t ua <= bHi and fHi - t ua >= bLo
                        const double ta = (double(fLo[a]) - double(bHi[a])) / ua, tb = (double(fHi[a]) - double(bLo[a])) / ua;
                        t0 = std::max(t0, std::min(ta, tb));
                        t1 = std::min(t1, std::max(ta, tb));
                    }
                    if (bounded) t1 = std::min(t1, reach);   // (an own commit: its march meets F within the reach)
                    if (!meets || t0 > t1) continue;
                    const Ogre::Vector3 s0 = u * float(t0), s1 = u * float(t1);
                    Ogre::Vector3 lo = fLo - s0, hi = fHi - s0;
                    lo.makeFloor(fLo - s1);
                    hi.makeCeil(fHi - s1);
                    push(lo, hi);
                } else {
                    const Ogre::Vector3 q = l->getParentNode() ? l->getParentNode()->_getDerivedPosition() : Ogre::Vector3::ZERO;
                    const float R = l->getAttenuationRange();
                    const Ogre::Vector3 rLo = q - Ogre::Vector3(R), rHi = q + Ogre::Vector3(R);
                    if (fHi.x < rLo.x || fLo.x > rHi.x || fHi.y < rLo.y || fLo.y > rHi.y || fHi.z < rLo.z || fLo.z > rHi.z)
                        continue;   // the change is out of the lamp's reach
                    Ogre::Vector3 near = q;
                    near.makeCeil(fLo);
                    near.makeFloor(fHi);
                    const float dMin = (near - q).length();
                    if (type != Ogre::Light::LT_POINT && type != Ogre::Light::LT_SPOTLIGHT) {
                        push(rLo, rHi);   // an area light: its range
                        continue;
                    }
                    if (!(dMin > 1e-4f)) {
                        push(rLo, rHi);   // the lamp inside the change
                        continue;
                    }
                    float k = std::max(1.0f, R / dMin);
                    if (bounded) k = std::max(1.0f, std::min(k, float((double(dMin) + reach) / double(dMin))));
                    Ogre::Vector3 lo = fLo, hi = fHi;
                    lo.makeFloor(q + (fLo - q) * k);
                    lo.makeFloor(q + (fHi - q) * k);
                    hi.makeCeil(q + (fLo - q) * k);
                    hi.makeCeil(q + (fHi - q) * k);
                    lo.makeCeil(rLo);
                    hi.makeFloor(rHi);
                    push(lo, hi);
                }
            }
        }
    }
    // THE CELLS: grown by a cell of each cascade, cut to j's box, aligned to the groups
    const float pad = outer.cell() + inner.cell();
    const Ogre::Vector3 corner = bLo;
    const float icell = inner.cell();
    const int ires = inner.resolution;
    std::vector<std::array<int, 6>> cells;
    for (const auto &r : regions) {
        std::array<int, 6> c{};
        bool empty = false;
        for (int a = 0; a < 3; ++a) {
            const int l = std::max(0, int(std::floor((r.first[a] - pad - corner[a]) / icell)));
            const int h = std::min(ires, int(std::ceil((r.second[a] + pad - corner[a]) / icell)));
            if (h <= l) empty = true;
            c[size_t(a)] = l / 4 * 4;
            c[size_t(a) + 3u] = std::min(ires, (h + 3) / 4 * 4);
        }
        if (!empty) cells.push_back(c);
    }
    if (cells.empty()) { light.numInjectBoxes = 0u; return false; }
    // past the count: folded (a bound; foldInjectBoxes), leaving room for the boxes the caller adds (an own commit's slabs)
    foldInjectBoxes(cells, Ogre::PhotonCommitLight::kMaxInjectBoxes > reserve
                               ? Ogre::PhotonCommitLight::kMaxInjectBoxes - reserve : 1u);
    light.numInjectBoxes = 0u;
    for (const auto &c : cells) {
        const Ogre::uint32 n = light.numInjectBoxes++;
        for (int a = 0; a < 3; ++a) {
            light.injectLo[n][a] = Ogre::uint32(c[size_t(a)]);
            light.injectHi[n][a] = Ogre::uint32(c[size_t(a) + 3u]);
        }
        world.push_back(Ogre::Aabb::newFromExtents(corner + Ogre::Vector3(float(c[0]), float(c[1]), float(c[2])) * icell,
                                                   corner + Ogre::Vector3(float(c[3]), float(c[4]), float(c[5])) * icell));
    }
    return true;
}

bool PhotonComponent::rebuildCascade(size_t idx, GiStaleReason reason, bool *placementCommitted,
                                     bool scroll) {
    if (placementCommitted) *placementCommitted = false;
    if (idx >= mVctCascades.size()) return false;
    VctCascade &c = mVctCascades[idx];
    if (!c.voxelizer || !c.lighting) return false;
    // ONE MONITOR ROW PER CASCADE REBUILD, with the GPU pair (fork 1a81f866a+1bccc3f93 (was 0027)) — the
    // number P0 exists to measure. The detail is a compile-time constant per
    // cascade index for the reason EnginePrivate.h's CacheScope header gives:
    // nothing may be constructed at the call site while the monitor is off.
    monitor::CacheScope work(CacheKind::Gi, monitor::reasonOf(reason), (unsigned long long)idx,
                             kRowNames[std::min(idx, size_t(7))], mRoot->getRenderSystem());
    const auto t0 = std::chrono::steady_clock::now();
    // A FAILED REBUILD MUST NOT REPORT A SUCCESSFUL ONE (audit B4). The caller
    // has already re-centred this cascade — the voxeliser's region, which
    // `fillConstBufferData` reads LIVE, now describes the new place — so a
    // build that throws leaves the shader mapping the new region onto the old
    // place's voxels: a wrong bounce, silently, until the next scroll. The
    // exception is caught here (JAH_CATCH returns) and answered by the caller,
    // which puts the placement back and leaves the rebuild owed.
    // The body is a lambda because JAH_CATCH RETURNS: the bookkeeping below has
    // to run either way, and a failure has to be answerable rather than silent.
    // (A MATERIAL EDIT IS A PLAIN DIRTY HIT NOW, A5b fix round. It used to buy this
    // cascade a REPLACEMENT voxeliser - new volumes, swapped into the lighting -
    // because each voxeliser owned a material cache keyed by raw pointer. The chain
    // shares one store, refreshed IN PLACE (PhotonVoxelMaterial::refreshAll) and evicted on
    // a death (0081), so the rebuild below re-reads the edited rows into the same
    // voxeliser.)
    bool built = false;               // the volumes on the GPU describe the NEW placement
    const auto attempt = [&]() -> bool {
        JAH_TRY {
            giUpdateSceneGraph(mSceneMgr);
            // FAULT INJECTION, for the suite that proves the revert path (F2): the
            // registered arm `gi.cascadeFault` (the test sets it between frames;
            // it was an environment read per rebuild). The region has already
            // moved at this point, which is exactly the state a real `build()`
            // throw leaves behind.
            if (mEngine && mEngine->armRegistry().value(ArmId::GiCascadeFault) == double(idx))
                OGRE_EXCEPT(Ogre::Exception::ERR_INTERNAL_ERROR,
                            "gi.cascadeFault: forced cascade build failure",
                            "OgreScene::rebuildCascade");
            // THE FEED: the gather over the GPU scene, then the build over what it
            // wrote. The readings (items, levels, triangles) are its readout,
            // counted on the device and taken by giStatus.
            if (!c.feed) c.feed.reset(new detail::VoxelFeed());
            {
                // THE VOXELISATION ALONE, its own row inside this one (ENGINE-UPGRADE-U5 stage 1):
                // what a scroll saves is voxelising, and the light injection below is whole either
                // way - gi.scroll_slab's bar compares these rows, never the rebuild's.
                monitor::CacheScope voxelise(CacheKind::Gi, monitor::reasonOf(reason), (unsigned long long)idx,
                                             kVoxelRowNames[std::min(idx, size_t(7))],
                                             mRoot->getRenderSystem());
                if (scroll) {
                    // THE SCROLL'S COMMIT: its last chunks, the target into the live volumes, the
                    // placement moved (`built` the moment the live volumes describe the new box).
                    // The row carries the last chunks' budget units (thousands), like vct.scrollN.
                    const VctCascade::Scroll &sc = c.scroll;
                    if (sc.active && sc.frame < sc.frames()) {
                        double units = 0.0;
                        for (size_t k = sc.frame ? sc.frameEnd[sc.frame - 1u] : 0u; k < sc.frameEnd[sc.frame]; ++k)
                            units += sc.chunks[k].units;
                        voxelise.setUnits(unsigned(std::min(units * 1e-3, 4.0e9)));
                    }
                    stepScroll(idx, true, &built);
                    // THE FEEDBACK'S STATE MOVES WITH THE STORE (PHOTON-7 stage 4): every brick takes the state of the
                    // bricks its cells came from, and a brick the shift brought in (the slab) starts fresh and active.
                    if (built) {
                        const Ogre::int32 shift[3] = { c.scroll.shift[0], c.scroll.shift[1], c.scroll.shift[2] };
                        c.lighting->shiftBrickState(shift);
                    }
                } else {
                    // THE WORK PARTITION (gi.voxelOctants, stage 2's measurement): 1 x 1 x 1 shipped.
                    Ogre::uint32 octants = 1u;
                    if (mEngine && mEngine->armRegistry().value(ArmId::GiVoxelOctants) >= 2.0) octants = 2u;
                    c.voxelizer->dividideOctants(octants, octants, octants);
                    std::vector<uint32_t> mask;
                    gatherAndBuild(*c.feed, c.voxelizer, cascadeGatherInputs(c, mask));
                    built = true;
                }
            }
            // THE SECOND FAULT ARM (round-2 F1): everything above this line can
            // throw BEFORE the volumes describe the new placement and everything
            // below it AFTER, and the two failure paths are opposites - one puts
            // the placement back, the other keeps it. Both are proven by the suite.
            if (mEngine && mEngine->armRegistry().value(ArmId::GiCascadeFaultPost) == double(idx))
                OGRE_EXCEPT(Ogre::Exception::ERR_INTERNAL_ERROR,
                            "gi.cascadeFaultPost: forced failure after the build",
                            "OgreScene::rebuildCascade");
            // A RE-VOXELISED CASCADE IS A NEW VOXEL STATE, and the one-writer
            // latch is per state: an injection earlier in this writer frame (a
            // from-scratch build the host asked for between frames, at the
            // placement this rebuild has just left) lit voxels that no longer
            // exist, so the latch is re-armed for the volume the build just wrote.
            // Within
            // a frame nothing else injects a cascade before the scheduler's
            // rebuild (the host's tick is owed and runs after it), so a refusal
            // here would be a new path, and it is an error rather than a skip:
            // it would leave re-voxelised volumes lit for the old ones.
            c.injectedFrame = ~0ull;
            // WHAT IS LIT AT A SCROLL'S COMMIT (PHOTON-7 stage 2; PREFLIGHT_1_2 W1 / §5.4): the light was shifted with the
            // store, so the direct term is re-injected AS A DELTA (total += D_new - D_old: the bounces the shifted total
            // holds are kept, a voxel whose direct did not change keeps its bits); the slab's and the band's bounces are the
            // FEEDBACK's (PHOTON-7 stage 4: their bricks resume - the shift's fresh slab bricks, the mask's changed direct
            // terms - and converge a pass a frame; the commit runs no pass of its own any more). A WHOLE REBUILD AT THE SAME
            // PLACEMENT (an edit) is a delta over the whole volume too - its voxels changed where the edit was, and the light
            // the feedback built elsewhere is kept; at a new placement (a first build, a jump) it is a whole injection.
            Ogre::PhotonCommitLight commitLight;
            const bool scrollLight = scroll && c.scroll.active;
            const bool samePlace = !scrollLight && c.lightPlaced && c.lightPlacement == c.centre;
            if (scrollLight || samePlace) {
                commitLight.delta = true;
                for (int a = 0; a < 3; ++a) {
                    commitLight.keepLo[a] = scrollLight ? c.scroll.keepLo[a] : 0u;
                    commitLight.keepHi[a] = scrollLight ? c.scroll.keepHi[a] : Ogre::uint32(c.resolution);
                }
            }
            // THE MOVED FACES IN THE WORLD (a scroll's commit): per moved axis the entering slab (the new box's cells the
            // old one did not hold) and the trailing region (the old box's cells the new one does not hold).
            std::vector<Ogre::Aabb> movedFaces;
            if (scrollLight) {
                const float cell = c.cell();
                const Ogre::Vector3 nMin = c.centre - Ogre::Vector3(c.halfSize), nMax = c.centre + Ogre::Vector3(c.halfSize);
                Ogre::Vector3 oMin = nMin, oMax = nMax;
                for (int a = 0; a < 3; ++a) {
                    oMin[a] -= float(c.scroll.shift[a]) * cell;
                    oMax[a] -= float(c.scroll.shift[a]) * cell;
                }
                for (int a = 0; a < 3; ++a) {
                    if (c.scroll.shift[a] == 0) continue;
                    Ogre::Vector3 sLo = nMin, sHi = nMax, tLo = oMin, tHi = oMax;
                    for (int k = 0; k < 3; ++k) {
                        if (k == a) continue;
                        tLo[k] = std::min(oMin[k], nMin[k]);
                        tHi[k] = std::max(oMax[k], nMax[k]);
                    }
                    if (c.scroll.shift[a] > 0) { sLo[a] = oMax[a]; tHi[a] = nMin[a]; }
                    else                       { sHi[a] = oMin[a]; tLo[a] = nMax[a]; }
                    movedFaces.push_back(Ogre::Aabb::newFromExtents(sLo, sHi));
                    movedFaces.push_back(Ogre::Aabb::newFromExtents(tLo, tHi));
                }
            }
            if (scrollLight) {
                // THE CELLS WHOSE DIRECT CAN CHANGE (the injection's boxes): the entering slabs (new cells), and the kept
                // voxels whose visibility march TOWARD A LIGHT meets a face the shift moved (the slab, or the trailing face
                // whose cells left the box) - the faces swept against each light (innerRemarchRegion), within the march's
                // reach in this cascade's own cells (its shell end D_idx plus a cell of it and the next; the OUTERMOST to
                // its exit, PHOTON-7 stage 4's read R4). Every cascade, since PHOTON-7's walk hitch: the light-blind band
                // that stood here (both faces grown by the reach across the whole cascade, every moved axis) computed 3-29x
                // a slab of which 99.86-100 % ended unchanged (spikes/photon-7/hitch/README.txt, 2). Its few changed
                // voxels (a kept voxel's march reading another cascade's cells: the placement's dependence, L1 - stage
                // 10's) are in the sweep by construction: their march met a moved face.
                std::vector<Ogre::Aabb> ownWorld;
                const size_t slabs = std::min<size_t>(c.scroll.slabs.size(), Ogre::PhotonCommitLight::kMaxInjectBoxes - 1u);
                innerRemarchRegion(idx, idx, movedFaces, commitLight, ownWorld, slabs);   // (room left for the slabs)
                std::vector<std::array<int, 6>> boxes;
                for (Ogre::uint32 b = 0; b < commitLight.numInjectBoxes; ++b)
                    boxes.push_back({ int(commitLight.injectLo[b][0]), int(commitLight.injectLo[b][1]), int(commitLight.injectLo[b][2]),
                                      int(commitLight.injectHi[b][0]), int(commitLight.injectHi[b][1]), int(commitLight.injectHi[b][2]) });
                for (const VctCascade::Scroll::Slab &sl : c.scroll.slabs) {
                    std::array<int, 6> b{};
                    for (int a = 0; a < 3; ++a) {
                        b[size_t(a)] = int(sl.lo[a] / 4u * 4u);
                        b[size_t(a) + 3u] = int(std::min(Ogre::uint32(c.resolution), (sl.hi[a] + 3u) / 4u * 4u));
                    }
                    boxes.push_back(b);
                }
                foldInjectBoxes(boxes, Ogre::PhotonCommitLight::kMaxInjectBoxes);   // (past the count: folded, a bound)
                commitLight.numInjectBoxes = 0u;
                for (const auto &b : boxes) {
                    const Ogre::uint32 n = commitLight.numInjectBoxes++;
                    for (int a = 0; a < 3; ++a) {
                        commitLight.injectLo[n][a] = Ogre::uint32(b[size_t(a)]);
                        commitLight.injectHi[n][a] = Ogre::uint32(b[size_t(a) + 3u]);
                    }
                }
            }
            if (!injectCascade(idx, (scrollLight || samePlace) ? &commitLight : nullptr))
                OGRE_EXCEPT(Ogre::Exception::ERR_INTERNAL_ERROR,
                            "a rebuilt cascade was refused its injection",
                            "OgreScene::rebuildCascade");
            // THE LEAVING SLAB, LISTED (PHOTON-7 stage 5's ruling: stage 3's producer, beside the entering slab the
            // injection's boxes list): the old box's cells the new one dropped - what stood there is read from the next
            // cascade out now (a card, a probe there reads another cascade), and no brick of this one says so.
            for (size_t f = 1; f < movedFaces.size(); f += 2)
                appendRegion(GiRegionKind::Slab, movedFaces[f], idx < 32u ? 1u << idx : 0u);
            c.lightPlaced = true;
            c.lightPlacement = c.centre;
            // A SAME-PLACEMENT REBUILD RESUMES EVERY BRICK: its voxels changed where the edit was, and an albedo that
            // changed on a surface with no direct light changes its bounces with no direct term moving (the mask's word 0
            // cannot see it).
            if (samePlace && mGi.bounces) c.fbForce = true;
            // THE CASCADES INSIDE A WHOLE REBUILD (an edit at the same placement, a new placement; PHOTON-7 stage 4): an
            // inner voxel's visibility march reads this cascade's cells past its own shell end, so a re-voxelised cascade
            // changes the inner cascades' direct terms wherever their marches reach it - a roof over an inner cascade's
            // floor, an occluder the outer cascade alone holds (gi.directional_seam (4), gi.light_is_world's pinned
            // scroll). Re-marched as whole-volume deltas (a voxel whose direct did not change keeps its bits; the changed
            // bricks resume the feedback through the mask's word 0). The chain's settle used to re-solve them; a scroll's
            // commit re-marches only what its moved faces reach (below). An inner cascade already injected this frame
            // (the latch: one writer a frame) is re-marched on the next.
            // (WHOLE: a whole rebuild is a change with no box - the dirty-all path, a forced rebuild, a new placement; an edit
            // with a box is a region rebuild since PHOTON-7 stage 8A, serviceRegions, which re-marches by region.)
            if (!scrollLight) {
                for (size_t j = idx; j-- > 0;) {
                    VctCascade &inner = mVctCascades[j];
                    if (!inner.lighting || !inner.built) continue;
                    Ogre::PhotonCommitLight innerLight;
                    innerLight.delta = true;
                    for (int a = 0; a < 3; ++a) innerLight.keepHi[a] = Ogre::uint32(inner.resolution);
                    if (injectedThisFrame(j)) {
                        inner.remarchOwedFrame = giWriterFrame();
                        continue;
                    }
                    // (the field reads the inner cascades' moved voxels through its marks: the injection's moves
                    // accumulate into the probes that see them - PHOTON-7 stage 5, 5-4; no whole re-integration)
                    injectCascade(j, &innerLight);
                }
            }
            if (scrollLight) {
                // THE COUNTS (the work law's door): the slab's cells and the cells the direct was computed over now, the
                // voxels lit and marched when the read-back lands (harvestCommitCounts).
                unsigned long long slabCells = 0;
                for (const VctCascade::Scroll::Slab &sl : c.scroll.slabs)
                    slabCells += (unsigned long long)(sl.hi[0] - sl.lo[0]) * (sl.hi[1] - sl.lo[1]) * (sl.hi[2] - sl.lo[2]);
                // (THE UNION of the boxes, in the injection's 4^3 groups: an overlap is computed once - stage 4's read R4)
                unsigned long long injectCells = 0;
                {
                    const int g = (c.resolution + 3) / 4;
                    std::vector<char> seen(size_t(g) * size_t(g) * size_t(g), 0);
                    for (Ogre::uint32 b = 0; b < commitLight.numInjectBoxes; ++b)
                        for (Ogre::uint32 z = commitLight.injectLo[b][2] / 4u; z < (commitLight.injectHi[b][2] + 3u) / 4u; ++z)
                            for (Ogre::uint32 y = commitLight.injectLo[b][1] / 4u; y < (commitLight.injectHi[b][1] + 3u) / 4u; ++y)
                                for (Ogre::uint32 x = commitLight.injectLo[b][0] / 4u; x < (commitLight.injectHi[b][0] + 3u) / 4u; ++x) {
                                    char &k = seen[(size_t(z) * size_t(g) + y) * size_t(g) + x];
                                    if (!k) { k = 1; injectCells += 64ull; }
                                }
                }
                if (!commitLight.numInjectBoxes) injectCells = (unsigned long long)c.resolution * c.resolution * c.resolution;
                c.commitSlabCells += slabCells;
                c.commitInjectCells += injectCells;
                // ...AND THE CASCADES INSIDE IT, AS DELTAS OVER WHAT THEIR MARCHES CAN SEE OF THE MOVED FACES (PHOTON-7 stage
                // 2's read D4): an inner voxel's march reads this cascade's level-0 cells only for world distances
                // [D_{idx-1}, D_idx) - the kept cells are bit-exact after the shift - so only the inner voxels within D_idx
                // (plus a cell of this cascade and the next's first cell: the march's last sample) of the slab or the
                // trailing region can see another march; their boxes, in each inner cascade's cells, are re-marched and
                // counted by the work door's marches (deltaMarched), none where no inner voxel is that close. An
                // OUTERMOST commit's inner marches leave the chain through its moved faces at any distance (the sun's
                // rays): whole. Their bounces through this cascade are the feedback's (their bricks resume on its moves).
                for (size_t j = idx; j-- > 0;) {
                    VctCascade &inner = mVctCascades[j];
                    if (!inner.lighting || !inner.built) continue;
                    Ogre::PhotonCommitLight innerLight;
                    innerLight.delta = true;
                    for (int a = 0; a < 3; ++a) innerLight.keepHi[a] = inner.resolution;
                    std::vector<Ogre::Aabb> innerWorld;   // the boxes in the world (an owed re-march takes them)
                    // THE REGION THE MOVED FACES REACH (stage 4's read R4: an outermost commit too - the faces swept
                    // against each light - never the whole inner cascade)
                    if (!innerRemarchRegion(idx, j, movedFaces, innerLight, innerWorld)) {
                        ++mInnerMarchesSkipped;   // no inner voxel's march reads a face
                        continue;
                    }
                    // AN INNER CASCADE ALREADY INJECTED THIS FRAME (the one-writer latch: cascade 0's own commit in its
                    // reserved slot, the same frame) OWES ITS RE-MARCH (PHOTON-7 stage 4's read R1): the relight path
                    // takes it from the next frame over the regions the commit's moved faces reach (innerWorld: by region,
                    // stage 4's read R4), as the whole-rebuild path owes it whole (remarchOwedFrame). Skipped and owed
                    // nothing, the inner cascade kept the outer's old visibility for good once the camera stopped. A
                    // refused injection owes it the same way.
                    if (injectedThisFrame(j) || !injectCascade(j, &innerLight)) {
                        Ogre::Aabb owed = Ogre::Aabb::BOX_NULL;
                        for (const Ogre::Aabb &w : innerWorld) owed.merge(w);
                        oweRelight(inner, false, &owed);
                        ++mInnerMarchesOwed;
                    }
                }
                // (The field takes an outer commit through its marks - the commit's injected moves and its entering and
                // leaving slabs, PHOTON-7 stage 5, 5-4 - never a whole re-integration.)
            }
            return true;
        } JAH_CATCH(mError, false);
    };
    const bool ok = attempt();
    // A THROW AFTER THE BUILD (the ambient push, `PhotonVoxelLighting::update`'s dispatch -
    // the VK_ERROR_OUT_OF_DEVICE_MEMORY class is real on this box) leaves volumes
    // that are correct and current for the NEW placement with only the light
    // injection missing: the caller must NOT put the placement back, because the
    // region the shader reads live is the one these voxels were built for.
    if (!ok && built && placementCommitted) *placementCommitted = true;
    // ...AND A SCROLL WHOSE COMMIT LANDED IS OVER, whatever threw after it: the live volumes hold
    // the target and the placement moved with them. (One that threw before is dropped by the caller.)
    if (!ok && built && scroll) c.scroll = VctCascade::Scroll();
    // ...AND A WHOLE BUILD WHOSE VOXELS LANDED made the live store one box's, whatever threw after (12.3).
    if (!ok && built && !scroll) c.liveTorn = false;
    c.lastCpuMs = float(std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - t0).count());
    if (!ok) {
        // The row STANDS (the frame really did spend that time) with no units:
        // nothing was voxelised. Logged once per scene — a cascade that throws
        // usually throws again on the next scroll, and a log line per frame
        // would bury the first one.
        work.setUnits(0);
        if (!mCascadeFailureLogged) {
            mCascadeFailureLogged = true;
            Ogre::LogManager::getSingleton().logMessage(
                "Jahshaka GI: cascade " + std::to_string(idx) + " failed to rebuild (" +
                mError + ") — its placement is kept, the next frame retries, and a second "
                "failure stands the cascade down until the camera moves again");
        }
        return false;
    }
    c.built = true;
    ++c.rebuilds;
    {
        // THE REGION DEBTS IT ANSWERED (PHOTON-7 stage 8A): a whole rebuild read the table every owed box's change is in
        // (marked before this writer point) and re-injected the whole volume and its inner cascades; a scroll's commit
        // copied in chunks voxelised at the poses of their frames, so the movers it saw are re-voxelised once more.
        const unsigned long long frame = giWriterFrame();
        if (!scroll) {
            c.regionOwed.erase(std::remove_if(c.regionOwed.begin(), c.regionOwed.end(),
                                              [frame](const VctCascade::RegionOwed &r) { return r.frame < frame; }),
                               c.regionOwed.end());
            c.marchOwed.clear();
        } else if (c.scrollMoverUnion.mHalfSize.x >= 0.0f) {   // (BOX_NULL's half size is negative)
            c.regionOwed.push_back(VctCascade::RegionOwed{ c.scrollMoverUnion, true, frame });
        }
        c.scrollMoverUnion = Ogre::Aabb::BOX_NULL;
    }
    c.tornCleared = false;   // a rebuild that succeeded: the store is a box's again (decision 14.8)
    c.tornRebuildFailures = 0u;
    c.held = false;
    if (scroll) {
        ++c.scrolls;
        ++c.scrollFrames;
        c.scroll = VctCascade::Scroll();      // committed: the target is free
    } else {
        c.liveTorn = false;                   // a whole build: the live store is one box's again
    }
    monitor::noteCascadeRebuild();     // the frame's own "<= 1 per frame" counter
    // WHAT THIS CASCADE VOXELISED, not what the scene holds (audit D6, round-2
    // F1) - per cascade, so a capture can tell the outer cascade's work from the
    // inner one's. A READING now, and so UP TO mDynamicBufferMultiplier FRAMES LATE:
    // the gather's readout is collected without waiting (never a stall in the
    // rebuild frame), so the row carries the enclosed count of the newest gather
    // whose readout has LANDED - this cascade's previous gather, or an older one
    // when rebuilds come faster than the frames in flight drain.
    if (c.feed) c.feed->harvest();
    work.setUnits(c.feed ? c.feed->reading().instances : 0u);
    return true;
}

// THE RE-CENTRE HAS A HYSTERESIS BAND, AND A MEASUREMENT IS WHY (lane V1-RIG,
// 2026-09-18).
//
// THE DEFECT. The scroll test was "the camera's step cell is not the cell it
// was built in" — a plane, with no band. A camera that OSCILLATES across such a
// plane therefore re-voxelises on every crossing, for ever, while standing
// still. That is not a corner case in a headset: a wearer's head sways
// centimetres and the runtime reports every millimetre of it, so a wearer whose
// head happens to sit on a lattice plane pays cascade rebuilds at a fraction of
// every frame. Measured on the rig (spikes/v1-rig, Medium, a +-0.12 m sinusoid
// about x = 0, which IS a step plane at every tier): 64 cascade rebuilds and 16
// whole irradiance-field re-integrations in 200 still frames — 32 % of frames
// doing 5.5-8.8 ms of GPU work each — against ZERO for the same sway at
// x = 3.75, the middle of the same cell. The same mechanism was visible with a
// completely still head: Monado's simulated HMD sways +-0.1 m about x = 0 and
// the "static pose" arms of item 1 rebuilt the whole chain three times in 160
// frames.
//
// THE FIX, and why it costs nothing in placement quality. The lattice the test
// quantises on is SHRUNK by the band and the band is then added back on both
// sides: with `kStepHysteresis` = h, the planes sit every step*(1-h) metres and
// the camera must be h*step PAST the plane it crossed. The worst distance the
// camera can be from the centre it was built at is therefore
// step*(1-h) + h*step = step — EXACTLY what it was before, so no cascade holds
// the camera any further off-centre than it does today. What changes is the
// rebuild count while WALKING, up by 1/(1-h) = 11 % at h = 0.1, and what it buys
// is that no rest pose can thrash the chain at all.
//
// It is deliberately not a velocity or a time rule: the distance is the physics
// (how far the volume is from describing where the camera is), a clock is not.
static const float kStepHysteresis = kGiStepHysteresis;   // (GiParams.h: the level radius reads it)

// THE INCREMENTAL SCROLL'S SPREAD (PHOTON-7 stage 2; PREFLIGHT_1_2 §5.6): a scroll's entering slab is cut into chunks
// and the chunks into A COUNT of frames - giCascadeScrollFrames: the cascade's motion slack walked at 1.4 m/s, the
// commit's frame after them - its units split EVENLY over them (no per-frame cap: a frame's GPU is the walking row's
// measurement). The 16 ms budget that preceded it (a millisecond model of the units, a clock in all but name) is gone.
// THE UNITS ARE THE FORM THAT SPLITS A SLAB, estimated on the CPU from what the scene is, never from a clock, so the
// same scene and the same walk cut the same chunks into the same frames on every run (the hashes, "tests count
// frames"). The estimate is the voxeliser's own loop (Voxelizer_piece_cs.any): every 4^3 group of a dispatch walks
// the records whose box reaches it and votes over their triangles in batches of 64. An instance spanning G groups of
// the volume, cut into partitions of at most kIndicesPerPartition / 3 = 667 triangles, costs each of its groups at
// least one partition's worth and, all together, at least all of its triangles once - a dense mesh inside a few
// groups of a coarse cascade pays its whole count in each (measured on Bistro's walk: the first form alone put a
// 440 ms slab of cascade 2 into one frame):
//
//     units(box) = sum over the GI instances reaching `box` of
//                  max( g x min(T, 667), T x g / G ),   g = its groups inside `box`, G = all of them
//
// with T the instance's finest level's triangle count (the gather's level rule only coarsens, so this is an upper
// bound).
/// The triangles one record carries at most (a partition: PhotonVoxelizer::kIndicesPerPartition / 3).
static const double kScrollRecordTriangles = 667.0;

// A CAMERA DEBT THE CAMERA TOOK BACK (PHOTON-7 stage 2's read W2): a cascade owed a move (a cut scroll's remainder, a step)
// whose target lattice is, by the time it is served, the one it stands on - the camera came back - owes nothing: a scroll
// planned for it would shift by zero and still re-inject the whole cascade as a delta (and the cascades inside it).
// `vct.regionN`: one cascade's region rebuild's voxelisation (its clears, its chunk build, its mips and its census), with
// the GPU pair; its units the cells re-voxelised (thousands) - the region's price per m^3 a cascade (PHOTON-7 stage 8A).
static const char *const kRegionRowNames[8] = { "vct.region0", "vct.region1", "vct.region2", "vct.region3",
                                                "vct.region4", "vct.region5", "vct.region6", "vct.region7" };

// THE REGION REBUILD (PHOTON-7 stage 8A, item A1): ANY BOX's geometry re-voxelised IN PLACE, in every cascade it meets,
// within one frame - a mover's swept box each frame it moves (old and new pose: the last closed list's kGpuMover slots,
// OgreEngine::listRayMovers) and an edit's box (the dirty path's: a still moved, an arrival, a hide, a material) once its
// table has come. It replaces the whole-cascade rebuild an edit with a box used to buy (one cascade a frame, the whole
// volume re-voxelised) and the drag's end box; a movable thing is GI geometry by it (ONE_PICTURE B2).
//
// THE WORK, per frame, at the writer point after the slots' (recordCascades), each cascade the latch allows:
//   1. THE GEOMETRY (voxeliseRegion): the boxes' cells (4-aligned, disjoint, at most eight) set to a whole build's clear
//      (Photon/ScrollCopy's clear) and voxelised from the table by the voxeliser's own chunk build into the LIVE store
//      (the identity layout: the same dispatches, shader and merge as a whole build, so a box's voxels are a whole
//      build's bits), the mip chains regenerated; the boxes listed (kind Edit, this cascade's bit).
//   2. THE DIRECT TERM (one delta injection a cascade): the cells re-voxelised AND every voxel whose march toward a
//      light reads them - in this cascade and in every cascade inside it (innerRemarchRegion: the sun's sweep, a lamp's
//      frustum, an inner cascade's shell reach) - the changed cascade's own region first.
//   3. THE BOUNCE: the feedback's (runFeedback, after): the boxes activate the bricks that see them (editActivationBox),
//      the injection's changed direct terms theirs.
// THE CONTRACT (the lead's ruling, stage 8A): a MOVER's region rebuild lists its boxes and moves no rebuild count, no
// lighting serial and no chain owed (its feedback's rest is counted since 8B, B1: the movers' episode exemption went
// with the view-wide rests); an EDIT's keeps them (c.rebuilds, chainWorkOwed while owed: every edit row waits giAtRest for it).
// A cascade injected this frame already (a scroll's commit, a whole rebuild) keeps its debt for the next writer point; a
// material conversion or refresh owed holds every region (the gather would skip an unconverted mover: a hole).
void PhotonComponent::serviceRegions() {
    if (mVctCascades.empty() || !mVctCascades[0].built) return;
    const unsigned long long frame = giWriterFrame();
    // THE MOVERS OF THIS FRAME (listed by the GPU scene's commit and the skin pass a moment ago: OgreEngine::listRayMovers),
    // ONCE: each swept box owed to every cascade it meets (served now: the table this point reads is the one committed
    // with them), and remembered by a scroll in flight whose TARGET it meets (its chunks hold the poses of their frames:
    // re-voxelised once more after its commit).
    if (!mMoverVoxelOpen.empty()) {
        for (const Ogre::Aabb &f : mMoverVoxelOpen) {
            for (VctCascade &c : mVctCascades) {
                if (!c.built) continue;
                if (Ogre::Aabb(c.centre, Ogre::Vector3(c.halfSize)).intersects(f))
                    c.regionOwed.push_back(VctCascade::RegionOwed{ f, true, frame });
                if (c.scroll.active) {
                    const float cell = c.cell();
                    const Ogre::Vector3 tc(float(double(c.scroll.lattice[0]) * double(cell)),
                                           float(double(c.scroll.lattice[1]) * double(cell)),
                                           float(double(c.scroll.lattice[2]) * double(cell)));
                    if (Ogre::Aabb(tc, Ogre::Vector3(c.halfSize)).intersects(f)) c.scrollMoverUnion.merge(f);
                }
            }
        }
        mMoverVoxelOpen.clear();
    }
    if (!mVctPendingMaterialSlots.empty() || mVctMaterialRefreshOwed) return;
    const size_t n = mVctCascades.size();
    // (the scene graph current once, before the first region's gather or injection: an injection reads the lights'
    // derived poses, as every rebuild's own preamble)
    bool graphCurrent = false;
    const auto ensureGraph = [&]() {
        if (!graphCurrent) giUpdateSceneGraph(mSceneMgr);
        graphCurrent = true;
    };
    // (each cascade's re-voxelised cells this frame that take their own passes, phase 3: a Material region's never do)
    std::vector<std::vector<std::array<int, 6>>> rebuilt(n);
    // ---- 1. THE GEOMETRY ------------------------------------------------------------------------------------------
    for (size_t i = 0; i < n; ++i) {
        VctCascade &c = mVctCascades[i];
        if (!c.built) c.regionOwed.clear();   // (an unbuilt cascade's first build holds everything)
        if (c.regionOwed.empty() || !c.voxelizer || !c.lighting || c.liveTorn || injectedThisFrame(i)) continue;
        const Ogre::Aabb box(c.centre, Ogre::Vector3(c.halfSize));
        const Ogre::Vector3 corner = box.getMinimum();
        const float cell = c.cell();
        const int res = int(c.resolution);
        std::vector<std::array<int, 6>> cells;
        bool mover = true;
        bool material = true;   // (every owed box a coverage-keeping swap's: the cells are listed Material)
        std::vector<VctCascade::RegionOwed> keep;
        std::vector<RegionActivation> changed;
        for (const VctCascade::RegionOwed &r : c.regionOwed) {
            if (r.frame > frame) { keep.push_back(r); continue; }   // (a later frame's: none is - a guard)
            // (ONE CELL PAST THE BOX on every side: the voxeliser's triangle-box test is conservative, so a face on a cell
            // boundary is written into the cell beyond it too - measured: a bus's leading face at x = 5.0 left 1,776
            // texels of cascade 1 in the cells past it when the box stopped at the boundary)
            std::array<int, 6> b{};
            bool empty = false;
            for (int a = 0; a < 3; ++a) {
                const int l = std::max(0, int(std::floor((r.box.getMinimum()[a] - corner[a]) / cell)) - 1);
                const int h = std::min(res, int(std::ceil((r.box.getMaximum()[a] - corner[a]) / cell)) + 1);
                if (h <= l) empty = true;
                b[size_t(a)] = l / 4 * 4;
                b[size_t(a) + 3u] = std::min(res, (h + 3) / 4 * 4);
            }
            if (empty) continue;   // (it left this cascade's box: nothing of it here)
            cells.push_back(b);
            mover = mover && r.mover;
            material = material && r.material;
            Ogre::Vector3 lo = r.box.getMinimum(), hi = r.box.getMaximum();   // (cut to this cascade)
            // (a swap's: ITS VOXELS reach the cell past its box, as the cells above - the voxeliser's conservative test -
            // and the brick there is the swap's too: measured, a cube's top face on a brick boundary left the 168 halves
            // above it dark, their brick never met - box.wake, the B6 train's fixer 4)
            if (r.material) {
                lo -= Ogre::Vector3(cell);
                hi += Ogre::Vector3(cell);
            }
            lo.makeCeil(box.getMinimum());
            hi.makeFloor(box.getMaximum());
            changed.push_back(RegionActivation{ Ogre::Aabb::newFromExtents(lo, hi),
                                                r.material ? GiRegionKind::Material : GiRegionKind::Edit });
        }
        c.regionOwed.swap(keep);
        if (cells.empty()) continue;
        // AT MOST EIGHT (the voxeliser's octants, the gather's cap) AND DISJOINT (a cell in two octants would gather its
        // triangles twice into the merge): folded by the least added volume, then every overlapping pair joined.
        detail::foldInjectBoxes(cells, 8u);
        for (bool joined = true; joined;) {
            joined = false;
            for (size_t p = 0; p < cells.size() && !joined; ++p)
                for (size_t q = p + 1; q < cells.size() && !joined; ++q) {
                    bool overlap = true;
                    for (size_t a = 0; a < 3u; ++a)
                        overlap = overlap && cells[p][a] < cells[q][a + 3u] && cells[q][a] < cells[p][a + 3u];
                    if (!overlap) continue;
                    for (size_t a = 0; a < 3u; ++a) {
                        cells[p][a] = std::min(cells[p][a], cells[q][a]);
                        cells[p][a + 3u] = std::max(cells[p][a + 3u], cells[q][a + 3u]);
                    }
                    cells.erase(cells.begin() + std::ptrdiff_t(q));
                    joined = true;
                }
        }
        const auto t0 = std::chrono::steady_clock::now();
        bool ok = false;
        JAH_TRY {
            ensureGraph();
            voxeliseRegion(i, cells);
            ok = true;
        } JAH_CATCH(mError, (void)0);
        if (!ok) {
            // (logged once a scene, as a rebuild's failure; the debt stays: the next writer point tries again)
            if (!mCascadeFailureLogged) {
                mCascadeFailureLogged = true;
                Ogre::LogManager::getSingleton().logMessage("Jahshaka GI: cascade " + std::to_string(i) +
                                                            " failed a region rebuild (" + mError + ") - owed again");
            }
            for (const auto &b : cells)
                c.regionOwed.push_back(VctCascade::RegionOwed{
                    Ogre::Aabb::newFromExtents(corner + Ogre::Vector3(float(b[0]), float(b[1]), float(b[2])) * cell,
                                               corner + Ogre::Vector3(float(b[3]), float(b[4]), float(b[5])) * cell),
                    mover, 0ull, material });
            continue;
        }
        c.lastCpuMs = float(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        mRegionActivations.insert(mRegionActivations.end(), changed.begin(), changed.end());
        // A MATERIAL REGION TAKES NO IN-FRAME PASSES (MATERIAL-SWAP-1 stage 5): its swap moved no occluder and no
        // surface, so its bricks' bounce is a light change the feedback converges a pass a frame from its activation (the
        // relight's way); a mover's region, whose new surfaces have no bounce yet, and an edit's keep theirs
        if (!material) rebuilt[i] = cells;
        ++c.regionRebuilds;
        if (mover) ++c.moverRegionRebuilds;
        else ++c.rebuilds;   // AN EDIT'S counts as the rebuild it replaces (the lighting serial moves: the contract)
        const uint32_t bit = i < 32u ? 1u << i : 0u;
        for (const auto &b : cells) {
            c.regionCells += (unsigned long long)(b[3] - b[0]) * (unsigned long long)(b[4] - b[1]) *
                             (unsigned long long)(b[5] - b[2]);
            const Ogre::Aabb w = Ogre::Aabb::newFromExtents(
                corner + Ogre::Vector3(float(b[0]), float(b[1]), float(b[2])) * cell,
                corner + Ogre::Vector3(float(b[3]), float(b[4]), float(b[5])) * cell);
            // LISTED (the contract): where the store's geometry changed, this cascade's (a swap's alone: its light)
            appendRegion(material ? GiRegionKind::Material : GiRegionKind::Edit, w, bit);
            if (!mRegionsOpen.empty() && mRegionsOpen.back().box == w) mRegionsOpen.back().listedOnly = true;
            // ...and owed to this cascade's direct term and every inner cascade's march
            for (size_t j = 0; j <= i; ++j)
                if (mVctCascades[j].built && mVctCascades[j].lighting)
                    mVctCascades[j].marchOwed.push_back(VctCascade::MarchOwed{ w, Ogre::uint32(i), mover });
        }
    }
    // THE RING's SHARE (REDS-C4, 1.16; the lead's ruling): the region passes' calls a frame (the voxel sides' ring less
    // the judge's and the feedback's reserve: RayQueryTier::voxelSideRegionCalls) SHARED by the cascades with a region this
    // frame, the inner first on a remainder - each records only its share, so no cascade's post-convergence passes (empty
    // dispatches) take another's slots. Before it the first cascade recorded the cap (32) and took the whole share (24 a
    // frame), and every outer cascade's pass WAITED: on a drag their store held the mover's old pose (gi.cascades.mover
    // (5): cascade 1's 748 of 1916 lit cells dark at the motion's last frame).
    std::vector<unsigned> regionPasses(n, 0u);
    {
        unsigned chain = 0u, regions = 0u;
        for (size_t j = 0; j < n; ++j) {
            if (mVctCascades[j].lighting && mVctCascades[j].built) ++chain;
            if (mGi.bounces && !rebuilt[j].empty()) ++regions;
        }
        unsigned left = regions ? mScene.voxelSideRegionCalls(chain) : 0u;
        for (size_t j = 0; j < n && regions; ++j) {
            if (!mGi.bounces || rebuilt[j].empty()) continue;
            regionPasses[j] = (left + regions - 1u) / regions;
            left -= regionPasses[j];
            --regions;
        }
    }
    // ---- 2. THE DIRECT TERM, one delta injection a cascade ---------------------------------------------------------
    for (size_t j = 0; j < n; ++j) {
        VctCascade &c = mVctCascades[j];
        if (!c.built) c.marchOwed.clear();
        if (c.marchOwed.empty() || !c.lighting || injectedThisFrame(j)) continue;
        const Ogre::Aabb jb(c.centre, Ogre::Vector3(c.halfSize));
        const Ogre::Vector3 corner = jb.getMinimum();
        const float cell = c.cell();
        const int res = int(c.resolution);
        std::vector<std::array<int, 6>> boxes;
        for (const VctCascade::MarchOwed &m : c.marchOwed) {
            if (m.src >= n) continue;
            // (its own re-voxelised cells: their direct terms are new whatever the lights)
            if (m.src == Ogre::uint32(j)) {
                std::array<int, 6> b{};
                bool empty = false;
                for (int a = 0; a < 3; ++a) {
                    const int l = std::max(0, int(std::floor((m.box.getMinimum()[a] - corner[a]) / cell + 0.5f)));
                    const int h = std::min(res, int(std::floor((m.box.getMaximum()[a] - corner[a]) / cell + 0.5f)));
                    if (h <= l) empty = true;
                    b[size_t(a)] = l / 4 * 4;
                    b[size_t(a) + 3u] = std::min(res, (h + 3) / 4 * 4);
                }
                if (!empty) boxes.push_back(b);
            }
            Ogre::PhotonCommitLight tmp;
            std::vector<Ogre::Aabb> world;
            if (innerRemarchRegion(size_t(m.src), j, std::vector<Ogre::Aabb>(1u, m.box), tmp, world, 0u))
                for (Ogre::uint32 b = 0; b < tmp.numInjectBoxes; ++b)
                    boxes.push_back({ int(tmp.injectLo[b][0]), int(tmp.injectLo[b][1]), int(tmp.injectLo[b][2]),
                                      int(tmp.injectHi[b][0]), int(tmp.injectHi[b][1]), int(tmp.injectHi[b][2]) });
        }
        c.marchOwed.clear();
        if (boxes.empty()) continue;
        // ...AND THE LAMP'S RELIGHT THIS CASCADE OWES, ITS SLAB FOR THIS FRAME (the relight's budget law, one text:
        // takeRelightSlab): the one-writer latch lets a cascade take one injection a frame, so the region's injection pays
        // it too - else a mover moving every frame in a cascade would hold every lamp change there owed for as long as it
        // moved (the relights skip a cascade injected this frame).
        RelightSlab rslab;
        bool carriesRelight = false;
        if (c.relightOwed) {
            unsigned long long floorOf[8] = { 0ull, 0ull, 0ull, 0ull, 0ull, 0ull, 0ull, 0ull }, rBudget = 0ull, rLeft = 0ull;
            relightBudgetNow(floorOf, rBudget, rLeft);
            if (mRelightRegionFrame != frame) { mRelightRegionFrame = frame; mRelightRegionSpent = 0ull; }
            rLeft -= std::min(rLeft, mRelightRegionSpent);
            const bool shaderHold = mEngine && mEngine->armRegistry().on(ArmId::GiRelightShaderHold);
            if (takeRelightSlab(j, j < 8u ? floorOf[j] : 0ull, rLeft, shaderHold, rslab) == RelightTake::Pay) {
                carriesRelight = true;
                boxes.push_back({ rslab.lo[0], rslab.lo[1], rslab.start, rslab.hi[0], rslab.hi[1], rslab.end });
            }
        }
        detail::foldInjectBoxes(boxes, Ogre::PhotonCommitLight::kMaxInjectBoxes);
        Ogre::PhotonCommitLight light;
        light.delta = true;
        for (int a = 0; a < 3; ++a) light.keepHi[a] = Ogre::uint32(res);
        for (const auto &b : boxes) {
            const Ogre::uint32 k = light.numInjectBoxes++;
            for (int a = 0; a < 3; ++a) {
                light.injectLo[k][a] = Ogre::uint32(b[size_t(a)]);
                light.injectHi[k][a] = Ogre::uint32(b[size_t(a) + 3u]);
            }
        }
        ensureGraph();
        bool ok = false;
        JAH_TRY { ok = injectCascade(j, &light); } JAH_CATCH(mError, (void)0);
        if (ok && carriesRelight) mRelightRegionSpent += paidRelightSlab(j, rslab);
        if (!ok) {
            // (a refused injection: the cells are owed to the relight path - the chain's work - by region)
            Ogre::Aabb owed = Ogre::Aabb::BOX_NULL;
            for (const auto &b : boxes)
                owed.merge(Ogre::Aabb::newFromExtents(corner + Ogre::Vector3(float(b[0]), float(b[1]), float(b[2])) * cell,
                                                      corner + Ogre::Vector3(float(b[3]), float(b[4]), float(b[5])) * cell));
            oweRelight(c, false, &owed);
            continue;
        }
        // ---- 3. THE REGION'S OWN BOUNCE, in its frame (A2) ---------------------------------------------------------
        if (regionPasses[j]) regionBounce(j, rebuilt[j], regionPasses[j]);
    }
}

// THE REGION'S OWN BOUNCE IN THE FRAME OF ITS GEOMETRY (PHOTON-7 stage 8A, A2; the lead's rulings (i) and (b)). A
// re-voxelised region's bounce starts from its direct term (the delta injection kept the old voxels' totals; a new surface
// has none), and the feedback converges it a pass a frame: a moving object trailed 16-30 frames of stale bounce behind it
// (gi.cascades_asan case 12: 158-224 codes against its rest). So the region's bricks take passes IN THE FRAME they are
// rebuilt, UNTIL THEIR OWN CONVERGENCE: each pass's largest move over the region (the mask's word 1, a voxel's move
// relative to its radiance) is read on the device before the next, and under one code the remaining passes list no brick
// (PhotonBrickFeedback_cs.glsl's REGION mode) - the stop IS the one-code criterion, so an open region (whose series decays
// faster than a closed box's a_max a pass) stops early. Capped at kRegionBouncePassesMax (32: a closed box at albedo 0.85
// needs 35) and at the cascade's share of the voxel sides' ring (serviceRegions). The passes run on the region's bricks
// only (the box, never the cascade). PRINTED: the monitor row vct.regionBounceN (its GPU ms: the passes run; its units the
// passes recorded) and the passes the convergence took (GiStatus::CascadeStatus regionBounceLast / regionBouncePasses,
// read back with the feedback's readings).
static const char *const kRegionBounceRowNames[8] = { "vct.regionBounce0", "vct.regionBounce1", "vct.regionBounce2",
                                                      "vct.regionBounce3", "vct.regionBounce4", "vct.regionBounce5",
                                                      "vct.regionBounce6", "vct.regionBounce7" };
static constexpr unsigned kRegionBouncePassesMax = 32u;

void PhotonComponent::regionBounce(size_t j, const std::vector<std::array<int, 6>> &cells, unsigned passes) {
    VctCascade &c = mVctCascades[j];
    if (!c.lighting || mVctCascades.empty() || !mVctCascades[0].lighting) return;
    // (the cap and the ring's share: the device stops the loop at the region's convergence)
    const unsigned k = std::min(kRegionBouncePassesMax, passes);
    // THE REGION'S BRICKS (8^3 cells each), at most the activation's boxes; their count bounds the passes' rows
    Ogre::PhotonFeedbackActivation act;
    const int dims = (int(c.resolution) + 7) / 8;
    unsigned long long bricks = 0ull;
    for (const auto &b : cells) {
        if (act.numBoxes >= Ogre::PhotonFeedbackActivation::kMaxBoxes) break;
        Ogre::uint32 *lo = act.lo[act.numBoxes], *hi = act.hi[act.numBoxes];
        unsigned long long v = 1ull;
        for (int a = 0; a < 3; ++a) {
            lo[a] = Ogre::uint32(std::max(0, b[size_t(a)] / 8));
            hi[a] = Ogre::uint32(std::min(dims, (b[size_t(a) + 3u] + 7) / 8));
            v *= (unsigned long long)(hi[a] > lo[a] ? hi[a] - lo[a] : 0u);
        }
        bricks += v;
        ++act.numBoxes;
    }
    if (!bricks) return;
    Ogre::PhotonVoxelLighting *chain = mVctCascades[0].lighting;
    const Ogre::uint32 rows = Ogre::uint32(std::min<unsigned long long>(bricks, (unsigned long long)dims * dims * dims));
    JAH_TRY {
        if (mScene.rayTracingResolved()) chain->ensureSideGather(rows);
        mScene.applyCascadeEnvironment(c.lighting);   // the sky the passes' escapes read
        monitor::CacheScope row(CacheKind::Gi, WorkReason::Moved, (unsigned long long)j,
                                kRegionBounceRowNames[std::min(j, size_t(7))], mRoot->getRenderSystem());
        row.setUnits(k);   // (a plain row: every pass's dispatch is its own time - the region's price)
        c.lighting->feedbackRegionPasses(act, k, chain);
        ++c.regionBounceRuns;
    } JAH_CATCH(mError, );
}

void PhotonComponent::voxeliseRegion(size_t idx, const std::vector<std::array<int, 6>> &cells) {
    VctCascade &c = mVctCascades[idx];
    monitor::CacheScope voxelise(CacheKind::Gi, WorkReason::Moved, (unsigned long long)idx,
                                 kRegionRowNames[std::min(idx, size_t(7))], mRoot->getRenderSystem());
    if (!c.feed) c.feed.reset(new detail::VoxelFeed());
    const Ogre::PhotonVoxelizer::VolumeSet live = c.voxelizer->liveVolumes();
    std::vector<Ogre::PhotonVoxelizer::CellBox> boxes;
    double units = 0.0;
    for (const auto &b : cells) {
        const Ogre::uint32 origin[3] = { Ogre::uint32(b[0]), Ogre::uint32(b[1]), Ogre::uint32(b[2]) };
        const Ogre::uint32 size[3] = { Ogre::uint32(b[3] - b[0]), Ogre::uint32(b[4] - b[1]), Ogre::uint32(b[5] - b[2]) };
        Ogre::PhotonVoxelScroll::clearRegion(mRoot->getHlmsManager(), mRoot->getRenderSystem(), live, origin, size);
        Ogre::PhotonVoxelizer::CellBox cb;
        cb.x = origin[0]; cb.y = origin[1]; cb.z = origin[2];
        cb.w = size[0]; cb.h = size[1]; cb.d = size[2];
        cb.storeAxis = 0u;   // THE IDENTITY LAYOUT: each cell where a whole build stores it
        boxes.push_back(cb);
        units += double(size[0]) * double(size[1]) * double(size[2]);
    }
    voxelise.setUnits(unsigned(std::min(units * 1e-3, 4.0e9)));   // (the cells, thousands)
    {
        struct Restore {
            Ogre::PhotonVoxelizer *v = nullptr;
            ~Restore() { if (v) v->restoreOctants(); }
        } restore{ c.voxelizer };
        c.voxelizer->setChunkOctants(boxes.data(), boxes.size(),
                                     Ogre::Aabb(c.centre, Ogre::Vector3(c.halfSize)).getMinimum());
        std::vector<uint32_t> mask;
        gatherFeed(*c.feed, c.voxelizer, cascadeGatherInputs(c, mask));
        c.voxelizer->buildChunks(live);
    }
    c.voxelizer->finishScroll(Ogre::Aabb(c.centre, Ogre::Vector3(c.halfSize)));   // (the region kept; the mips whole)
    // THE CENSUS (as a scroll's commit takes it): one gather over the whole box, built into nothing, so the cascade's
    // readings describe the box, never the last region.
    std::vector<uint32_t> mask;
    gatherFeed(*c.feed, c.voxelizer, cascadeGatherInputs(c, mask));
}

bool PhotonComponent::placedForCamera(size_t idx, const Ogre::Vector3 &eyePos) const {
    if (idx >= mVctCascades.size()) return false;
    const VctCascade &c = mVctCascades[idx];
    const float cell = c.cell();
    if (!(cell > 0.0f)) return false;
    const Ogre::Vector3 camPos = placementCam(idx, eyePos);
    return jahQuantPlacement(camPos.x, cell, c.stepCells) == c.latticeX &&
           jahQuantPlacement(camPos.y, cell, c.stepCells) == c.latticeY &&
           jahQuantPlacement(camPos.z, cell, c.stepCells) == c.latticeZ;
}

bool PhotonComponent::planScroll(size_t idx, const Ogre::Vector3 &eyePos) {
    if (idx >= mVctCascades.size()) return false;
    VctCascade &c = mVctCascades[idx];
    const Ogre::Vector3 camPos = placementCam(idx, eyePos);   // the target the commit's recentre will place it at
    const float cell = c.cell();
    const int res = int(c.resolution);
    if (cell <= 0.0f || res <= 0) return false;
    VctCascade::Scroll sc;
    const long long target[3] = { jahQuantPlacement(camPos.x, cell, c.stepCells),
                                  jahQuantPlacement(camPos.y, cell, c.stepCells),
                                  jahQuantPlacement(camPos.z, cell, c.stepCells) };
    const long long live[3] = { c.latticeX, c.latticeY, c.latticeZ };
    long long d[3];
    for (int a = 0; a < 3; ++a) {
        d[a] = target[a] - live[a];
        if (d[a] <= -res || d[a] >= res) return false;     // nothing of the live box is kept: a whole rebuild
    }
    // THE SHIFTS THAT FIT THE SCRATCH (PHOTON-7 stage 2): the scratch holds `layers` layers of the volume's cells
    // (buildScrollScratches: one step on one axis), and every slab enters along its own axis as |shift| layers. The
    // axes go by the size of their shift, largest first: the first is cut to the layers when it alone is wider, every
    // other rides along while its slab fits what is left. An axis left out keeps its lattice AND its builtCam, so its
    // own step test asks again - a diagonal step is two scrolls; a CUT axis is placed at its box's centre and the
    // scroll marked `cut`: its commit leaves the cascade owed and the next scroll carries the rest (the remainder is
    // under the step test's band - a step past the layers by a cell or two - so the test alone never asked again:
    // gi.light_is_world's pinned scroll stopped two cells short of its pin).
    // EVERY SHIFT IS A WHOLE QUANTUM (10-2e, the placement lattice): the target and the live box both stand on the
    // lattice, so every axis's shift is a multiple of Q - and a CUT is cut to the whole quanta the layers hold (the
    // scratch holds a step and more, so at least one). Cut to the layers themselves, a cut left the cascade off its
    // lattice until the remainder landed: its coarse levels off the world-anchored grid the hit reads assume, and a
    // placement no whole build at its camera reproduces (gi.scroll_slab E1: origin -4.375 against -5.000).
    const int layers = c.scratch ? int(c.scratch->layers()) : 0;
    const long long q = std::max(2LL, (long long)c.stepCells);
    const int wholeQuanta = int((layers / q) * q);
    if (wholeQuanta < 2) return false;
    int order[3] = { 0, 1, 2 };
    std::stable_sort(order, order + 3, [&](int x, int y) { return std::llabs(d[x]) > std::llabs(d[y]); });
    int left = layers;
    Ogre::Vector3 placedFor = c.builtCam;
    for (int k = 0; k < 3; ++k) {
        const int a = order[k];
        long long sh = d[a];
        if (k == 0 && std::llabs(sh) > left) sh = sh > 0 ? wholeQuanta : -wholeQuanta;
        if (std::llabs(sh) > left) sh = 0;
        left -= int(std::llabs(sh));
        sc.shift[a] = int(sh);
        sc.lattice[a] = live[a] + sh;
        if (sh == d[a]) placedFor[a] = camPos[a];                                         // the whole of it (or none owed)
        else if (sh != 0) {
            placedFor[a] = float(double(sc.lattice[a]) * double(cell));                   // cut: the box's centre
            sc.cut = true;
        }
    }
    sc.cam = placedFor;
    sc.editMark = c.editLast;
    // THE TARGET BOX'S CORNER, by recentreCascade's arithmetic and the Aabb's (centre - half): the
    // float a whole build at this placement voxelises from.
    const Ogre::Vector3 centre(float(double(sc.lattice[0]) * double(cell)), float(double(sc.lattice[1]) * double(cell)),
                               float(double(sc.lattice[2]) * double(cell)));
    const Ogre::Vector3 lo = Ogre::Aabb(centre, Ogre::Vector3(c.halfSize)).getMinimum();

    // THE ENTERING REGION, as up to three disjoint slabs of the target's cells: the cells outside
    // the overlap along x (every y, z), then along y inside the overlap's x, then along z inside
    // both - their union is the target minus the overlap, each cell exactly once. Each slab takes the
    // scratch's next |shift| layers (PhotonVoxelScroll.h: its own axis first).
    struct Box { int lo[3] = {}, hi[3] = {}; int axis = 0, layer = 0; };
    int ovLo[3], ovHi[3];
    for (int a = 0; a < 3; ++a) {
        ovLo[a] = sc.shift[a] < 0 ? -sc.shift[a] : 0;
        ovHi[a] = sc.shift[a] > 0 ? res - sc.shift[a] : res;
    }
    std::vector<Box> slabs;
    int layer = 0;
    for (int a = 0; a < 3; ++a) {
        if (!sc.shift[a]) continue;
        Box b;
        for (int k = 0; k < 3; ++k) {
            if (k < a)       { b.lo[k] = ovLo[k]; b.hi[k] = ovHi[k]; }
            else if (k == a) { b.lo[k] = sc.shift[a] > 0 ? ovHi[a] : 0; b.hi[k] = sc.shift[a] > 0 ? res : ovLo[a]; }
            else             { b.lo[k] = 0; b.hi[k] = res; }
        }
        b.axis = a;
        b.layer = layer;
        layer += std::abs(sc.shift[a]);
        slabs.push_back(b);
        VctCascade::Scroll::Slab sl;
        for (int k = 0; k < 3; ++k) { sl.lo[k] = Ogre::uint32(b.lo[k]); sl.hi[k] = Ogre::uint32(b.hi[k]); }
        sl.axis = Ogre::uint32(a);
        sl.layer = Ogre::uint32(b.layer);
        sc.slabs.push_back(sl);
    }
    assert(layer <= layers && "a scroll's slabs fit its scratch");
    // THE BOX THE SCROLL KEEPS (PHOTON-7 stage 2): the overlap, in the target's cells (the slabs are outside it). (The
    // commit's pass region - the slabs' box dilated by the bounce reach - is deleted with the commit's passes: the
    // feedback converges the slab's bounces, PHOTON-7 stage 4.)
    for (int a = 0; a < 3; ++a) {
        sc.keepLo[a] = Ogre::uint32(ovLo[a]);
        sc.keepHi[a] = Ogre::uint32(ovHi[a]);
    }

    // THE INSTANCES THE ESTIMATE WALKS: the gather's own predicates that the CPU can read (the GI
    // channel, a live slot), in the target's cell coordinates.
    struct Inst { float mn[3] = {}, mx[3] = {}; double tris = 0.0, perGroup = 0.0, groups = 0.0; };
    std::vector<Inst> insts;
    if (!slabs.empty()) {
        std::unordered_map<const Ogre::Mesh *, double> meshTris;
        for (const auto *np : mScene.itemNodes()) {
            Ogre::Item *item = np->item;
            if (!item || !(item->getVisibilityFlags() & kGiGeometryBit) || np->itemSlot == size_t(-1)) continue;
            const Ogre::Aabb wa = item->getWorldAabb();
            Inst in;
            bool inside = true;
            const Ogre::Vector3 wmn = wa.getMinimum(), wmx = wa.getMaximum();
            for (int a = 0; a < 3; ++a) {
                in.mn[a] = (wmn[a] - lo[a]) / cell;
                in.mx[a] = (wmx[a] - lo[a]) / cell;
                if (in.mx[a] < 0.0f || in.mn[a] > float(res)) inside = false;
            }
            if (!inside) continue;
            const Ogre::Mesh *mesh = item->getMesh().get();
            double tris = 0.0;
            const auto it = meshTris.find(mesh);
            if (it != meshTris.end()) {
                tris = it->second;
            } else {
                if (mesh) {
                    for (unsigned sm = 0; sm < mesh->getNumSubMeshes(); ++sm) {
                        const Ogre::SubMesh *sub = mesh->getSubMesh(sm);
                        if (!sub || sub->mVao[Ogre::VpNormal].empty()) continue;
                        const Ogre::VertexArrayObject *vao = sub->mVao[Ogre::VpNormal][0];
                        if (vao && vao->getIndexBuffer())
                            tris += double(vao->getIndexBuffer()->getNumElements()) / 3.0;
                    }
                }
                meshTris.emplace(mesh, tris);
            }
            in.tris = tris;
            in.perGroup = std::min(tris, kScrollRecordTriangles);
            // ITS GROUPS IN THE VOLUME (G): the volume's 4^3 lattice over its box, clamped to the box.
            in.groups = 1.0;
            for (int a = 0; a < 3; ++a) {
                const float l = std::max(in.mn[a], 0.0f), h = std::min(in.mx[a], float(res) - 1e-3f);
                in.groups *= double(std::floor(std::max(l, h) / 4.0f) - std::floor(l / 4.0f) + 1.0f);
            }
            if (in.tris > 0.0) insts.push_back(in);
        }
    }

    // THE CHUNKS: each slab cut along its longest axis into layers one 4-cell group thick (on the
    // volume's own group lattice), consecutive layers merged while their units fit the budget; a
    // layer heavier than the budget is a chunk of its own. NOT CUT FINER, AND MEASURED (Bistro's walk,
    // spikes/engine-upgrade/u5/stage1): a chunk's GPU time is not the sum of its groups' work - a
    // layer is a few dozen 4^3 groups, a few per cent of the card, so a dispatch runs as long as its
    // slowest group's serial loop over every record and triangle near it. Cutting a heavy layer into
    // single groups raised the frames over 100 ms (29 -> 47), the spread (c3: 16 -> 206 frames) and
    // the total GPU per scroll, and left the tail where it was: the dense group's serial loop is
    // the voxeliser's per-voxel cost, stage 2's subject.
    // THE COUNT: the chunk frames this cascade's scroll spreads over (gi.scrollFrames forces one: the spread arms),
    // at most one per 4-cell layer of its slabs.
    int frameCount = 0;
    {
        GiParams::GiCascadeDesc desc;
        desc.halfSize = c.halfSize;
        desc.resolution = c.resolution;
        desc.stepCells = c.stepCells;
        frameCount = giCascadeScrollFrames(desc);
        if (mEngine && mEngine->armRegistry().value(ArmId::GiScrollFrames) >= 1.0)
            frameCount = int(mEngine->armRegistry().value(ArmId::GiScrollFrames));
    }
    const auto groupsOf = [](const Box &b, int k) { return (b.hi[k] + 3) / 4 - b.lo[k] / 4; };
    // THE LAYERS: each slab cut along its longest axis into layers one 4-cell group thick (on the volume's own group
    // lattice), each with its units.
    struct Layers { int axis = -1; int g0 = 0; std::vector<double> units; };
    const auto layersOf = [&](const Box &b) {
        int ax = -1;
        for (int k = 0; k < 3; ++k)
            if (groupsOf(b, k) > 1 && (ax < 0 || b.hi[k] - b.lo[k] > b.hi[ax] - b.lo[ax])) ax = k;
        std::vector<double> layer(size_t(ax < 0 ? 1 : groupsOf(b, ax)), 0.0);
        const int axis = ax < 0 ? 0 : ax;
        const int o1 = (axis + 1) % 3, o2 = (axis + 2) % 3;
        const int g0 = b.lo[axis] / 4, g1 = g0 + int(layer.size());
        for (const Inst &in : insts) {
            float olo[3], ohi[3];
            bool hit = true;
            for (int k = 0; k < 3; ++k) {
                olo[k] = std::max(in.mn[k], float(b.lo[k]));
                ohi[k] = std::min(in.mx[k], float(b.hi[k]));
                if (ohi[k] < olo[k]) hit = false;
            }
            if (!hit) continue;
            long long gl[3], gh[3];
            for (int k = 0; k < 3; ++k) {
                const float top = std::max(olo[k], std::min(ohi[k], float(b.hi[k]) - 1e-3f));
                gl[k] = (long long)std::floor(double(olo[k]) / 4.0);
                gh[k] = (long long)std::floor(double(top) / 4.0);
            }
            // ONE GROUP-LAYER's share: g = the groups across the layer, max( g x min(T, 667), T x g / G ).
            const double g = double(gh[o1] - gl[o1] + 1) * double(gh[o2] - gl[o2] + 1);
            const double w = std::max(g * in.perGroup, in.tris * g / std::max(in.groups, 1.0));
            const long long first = std::max<long long>(gl[axis], g0), last = std::min<long long>(gh[axis], g1 - 1);
            for (long long q = first; q <= last; ++q) layer[size_t(q - g0)] += w;
        }
        Layers out;
        out.axis = ax;
        out.g0 = g0;
        out.units = std::move(layer);
        return out;
    };
    std::vector<Layers> slabLayers;
    double totalUnits = 0.0;
    size_t totalLayers = 0;
    for (const Box &b : slabs) {
        slabLayers.push_back(layersOf(b));
        for (double u : slabLayers.back().units) totalUnits += u;
        totalLayers += slabLayers.back().units.size();
    }
    frameCount = std::max(1, std::min(frameCount, int(std::max<size_t>(totalLayers, 1u))));
    // THE CHUNKS AND THEIR FRAMES: a layer goes to the frame its slab's units reach by the time it starts -
    // frame = floor( frameCount x (units before it) / total ) - so the units split evenly over the count and no
    // scroll takes more frames than it; consecutive layers of a slab in one frame are one chunk (at most one chunk
    // per slab a frame: within the gather's eight). THE COMMIT IS THE FRAME AFTER THE LAST CHUNK FRAME, its own.
    // A scroll with nothing to voxelise (no units) builds its chunks in the commit's frame: one frame.
    std::vector<size_t> chunkFrame;
    const auto emit = [&](const Box &b, const Box &cb, double units, size_t frame) {
        VctCascade::Scroll::Chunk ch;
        ch.x = Ogre::uint32(cb.lo[0]); ch.y = Ogre::uint32(cb.lo[1]); ch.z = Ogre::uint32(cb.lo[2]);
        ch.w = Ogre::uint32(cb.hi[0] - cb.lo[0]); ch.h = Ogre::uint32(cb.hi[1] - cb.lo[1]);
        ch.d = Ogre::uint32(cb.hi[2] - cb.lo[2]);
        ch.units = units;
        // WHERE ITS VOXELS GO: its slab's layout in the scratch - the cell (its slab's axis first, the two others
        // in increasing order) minus the slab's corner, from the slab's first layer (PhotonVoxelScroll.h).
        const int pa = b.axis, pb = b.axis == 0 ? 1 : 0, pc = b.axis == 2 ? 1 : 2;
        ch.storeAxis = Ogre::uint32(b.axis);
        ch.storeBase[0] = b.layer - b.lo[pa];
        ch.storeBase[1] = -b.lo[pb];
        ch.storeBase[2] = -b.lo[pc];
        sc.units += units;
        sc.chunks.push_back(ch);
        chunkFrame.push_back(frame);
    };
    const auto frameAt = [&](double unitsBefore) {
        if (!(totalUnits > 0.0)) return size_t(0);
        return size_t(std::min<double>(double(frameCount - 1), std::floor(double(frameCount) * unitsBefore / totalUnits)));
    };
    double before = 0.0;
    for (size_t si = 0; si < slabs.size(); ++si) {
        const Box &b = slabs[si];
        const Layers &L = slabLayers[si];
        if (L.axis < 0) {   // one group: the grain
            emit(b, b, L.units[0], frameAt(before));
            before += L.units[0];
            continue;
        }
        for (size_t jl = 0; jl < L.units.size();) {
            const size_t f = frameAt(before);
            double units = 0.0;
            size_t j1 = jl;
            for (; j1 < L.units.size() && frameAt(before + units) == f; ++j1) units += L.units[j1];
            Box cb = b;
            cb.lo[L.axis] = std::max(b.lo[L.axis], (L.g0 + int(jl)) * 4);
            cb.hi[L.axis] = std::min(b.hi[L.axis], (L.g0 + int(j1)) * 4);
            emit(b, cb, units, f);
            before += units;
            jl = j1;
        }
    }
    // THE FRAMES: the chunks come in frame order (the units before them only grow); a frame no layer starts in is
    // skipped, then the commit's own frame (none when there was nothing to voxelise: the chunks are its).
    for (size_t k = 0; k < sc.chunks.size(); ++k)
        if (k + 1 == sc.chunks.size() || chunkFrame[k + 1] != chunkFrame[k]) sc.frameEnd.push_back(k + 1);
    if (totalUnits > 0.0 || sc.frameEnd.empty()) sc.frameEnd.push_back(sc.chunks.size());
    sc.active = true;
    c.scroll = std::move(sc);
    // THE COMMIT'S SHADER, ASKED FOR NOW (ASYNC-SHADERS-1): the delta injection's permutation is built in the background
    // over the chunk frames, never in the commit's frame (the commit waits a frame while it is still building).
    if (c.lighting && commitShaderAsync()) c.lighting->commitLightReady();
    return true;
}

void PhotonComponent::stepScroll(size_t idx, bool commit, bool *committed) {
    VctCascade &c = mVctCascades[idx];
    VctCascade::Scroll &sc = c.scroll;
    Ogre::PhotonVoxelScroll *scratch = c.scratch.get();
    if (!sc.active || !scratch || !c.voxelizer || sc.frame >= sc.frames())
        OGRE_EXCEPT(Ogre::Exception::ERR_INTERNAL_ERROR, "a scroll step with no scroll in flight",
                    "PhotonComponent::stepScroll");
    if (!commit) {
        // THE CHUNK FRAME'S OWN PREAMBLE, the whole rebuild's (rebuildCascade's attempt): the scene
        // graph current, and the fault arm that proves the failure path.
        giUpdateSceneGraph(mSceneMgr);
        if (mEngine && mEngine->armRegistry().value(ArmId::GiCascadeFault) == double(idx))
            OGRE_EXCEPT(Ogre::Exception::ERR_INTERNAL_ERROR, "gi.cascadeFault: forced cascade build failure",
                        "PhotonComponent::stepScroll");
    }
    if (!c.feed) c.feed.reset(new detail::VoxelFeed());
    const float cell = c.cell();
    const Ogre::Vector3 centre(float(double(sc.lattice[0]) * double(cell)), float(double(sc.lattice[1]) * double(cell)),
                               float(double(sc.lattice[2]) * double(cell)));
    if (!sc.begun) {
        // THE SCRATCH CLEARED (PHOTON-7 stage 2): the slab's cells start where a whole build's start.
        monitor::CacheScope copy(CacheKind::Gi, WorkReason::Moved, (unsigned long long)idx,
                                 kScrollCopyRowNames[std::min(idx, size_t(7))], mRoot->getRenderSystem());
        scratch->begin();
        sc.begun = true;
    }
    const size_t from = sc.frame ? sc.frameEnd[sc.frame - 1u] : 0u, to = sc.frameEnd[sc.frame];
    if (to > from) {
        std::vector<Ogre::PhotonVoxelizer::CellBox> boxes;
        boxes.reserve(to - from);
        for (size_t k = from; k < to; ++k) {
            const VctCascade::Scroll::Chunk &ch = sc.chunks[k];
            Ogre::PhotonVoxelizer::CellBox b;
            b.x = ch.x; b.y = ch.y; b.z = ch.z; b.w = ch.w; b.h = ch.h; b.d = ch.d;
            b.storeAxis = ch.storeAxis;
            for (int a = 0; a < 3; ++a) b.storeBase[a] = ch.storeBase[a];
            boxes.push_back(b);
        }
        // THE CHUNKS ARE THE VOXELISER'S OCTANTS for this one gather and build, and the live
        // division is put back whatever happens (the readers' region never moved).
        struct Restore {
            Ogre::PhotonVoxelizer *v = nullptr;
            ~Restore() { if (v) v->restoreOctants(); }
        } restore{ c.voxelizer };
        c.voxelizer->setChunkOctants(boxes.data(), boxes.size(),
                                     Ogre::Aabb(centre, Ogre::Vector3(c.halfSize)).getMinimum());
        // THE TARGET BOX'S INSTANCE SET (the lead's decision 1): the budget, when one is on, ranks
        // for the box being built, and the chunks' octants filter it - a whole build's set.
        std::vector<uint32_t> mask;
        gatherFeed(*c.feed, c.voxelizer, cascadeGatherInputs(c, mask, &centre));
        c.voxelizer->buildChunks(scratch->volumes());
    }
    ++sc.frame;
    if (!commit) return;
    // THE COMMIT (PHOTON-7 stage 2): the live store's geometry and light shifted in place, the scratch's slabs
    // copied into the far ends and, with no throw in between, the placement to it - the readers' region, the
    // voxels and their light move together.
    // A SHIFT THAT THROWS HALF WAY leaves the live volumes neither box's: the cascade then owes a
    // WHOLE rebuild (`liveTorn`: nothing of its volume is reusable), never a scroll shifting them.
    try {
        const bool fault = mEngine && mEngine->armRegistry().value(ArmId::GiCascadeFaultCommit) == double(idx);
        monitor::CacheScope copy(CacheKind::Gi, WorkReason::Moved, (unsigned long long)idx,
                                 kScrollCopyRowNames[std::min(idx, size_t(7))], mRoot->getRenderSystem());
        constexpr size_t kLight = Ogre::PhotonVoxelLighting::kScrollLightTextures;
        Ogre::TextureGpu *light[kLight] = {};
        Ogre::uint32 cellsPerTexel[kLight] = {};
        Ogre::uint32 blocks[kLight] = {};
        const size_t numLight = c.lighting ? c.lighting->scrollLightTextures(light, cellsPerTexel, blocks) : 0u;
        Ogre::PhotonVoxelScroll::LightVolume lv[kLight];
        for (size_t i = 0; i < numLight; ++i) {
            lv[i].texture = light[i];
            lv[i].cellsPerTexel = cellsPerTexel[i];
            lv[i].blocks = blocks[i];
        }
        std::vector<Ogre::PhotonVoxelScroll::Slab> slabs;
        for (const VctCascade::Scroll::Slab &s : sc.slabs) {
            Ogre::PhotonVoxelScroll::Slab o;
            for (int a = 0; a < 3; ++a) { o.lo[a] = s.lo[a]; o.hi[a] = s.hi[a]; }
            o.axis = s.axis;
            o.layer = s.layer;
            slabs.push_back(o);
        }
        const Ogre::int32 shift[3] = { sc.shift[0], sc.shift[1], sc.shift[2] };
        scratch->commit(c.voxelizer, lv, numLight, shift, slabs.data(), slabs.size(), fault);
    } catch (...) {
        c.liveTorn = true;   // outside the placement's revert (recordCascades): only a whole rebuild clears it
        throw;
    }
    recentreCascadeAt(c, sc.lattice, sc.cam);
    if (committed) *committed = true;
    c.voxelizer->finishScroll(Ogre::Aabb(c.centre, Ogre::Vector3(c.halfSize)));
    // THE CENSUS: one gather over the whole new box, built into nothing, so this cascade's readings
    // (items, attached, levels, triangles, records - GiStatus::CascadeStatus) describe the box as a
    // whole build's gather does, never the last chunk.
    std::vector<uint32_t> mask;
    gatherFeed(*c.feed, c.voxelizer, cascadeGatherInputs(c, mask));
}

void PhotonComponent::clearTornCascade(size_t idx) {
    if (idx >= mVctCascades.size()) return;
    VctCascade &c = mVctCascades[idx];
    bool cleared = false;
    JAH_TRY {
        if (c.voxelizer) {
            c.voxelizer->clearToEmpty();
            c.injectedFrame = ~0ull;
            cleared = injectCascade(idx);
        }
    } JAH_CATCH(mError, );
    // STILL TORN, cleared or not: what it holds is not the scene, so the next mark (the camera stepping
    // on, an edit) owes a WHOLE rebuild - a scroll would copy the empty overlap and keep the hole. Each
    // round of two failures clears it again and stands it down: bounded at every mark.
    c.tornCleared = cleared;
    c.tornRebuildFailures = 0u;
    if (cleared) ++mCascadeTornCleared;
    Ogre::LogManager::getSingleton().logMessage(
        "Jahshaka GI: cascade " + std::to_string(idx) + " was torn and its whole rebuild failed twice - " +
        (cleared ? std::string("its volumes are cleared (no bounce from it) and it stands down")
                 : std::string("its volumes could not be cleared (") + mError + "); it stands down"));
}

void PhotonComponent::holdCascade(VctCascade &c, const Ogre::Vector3 &eyePos) {
    const Ogre::Vector3 camPos = placementCam(size_t(&c - mVctCascades.data()), eyePos);   // what the step test reads
    const float lattice = c.step() * (1.0f - kStepHysteresis);
    if (!(lattice > 0.0f)) return;
    c.held = true;
    c.heldAt[0] = jahQuantAxis(camPos.x, lattice);
    c.heldAt[1] = jahQuantAxis(camPos.y, lattice);
    c.heldAt[2] = jahQuantAxis(camPos.z, lattice);
}

void PhotonComponent::abortScroll(size_t idx) {
    if (idx >= mVctCascades.size() || !mVctCascades[idx].scroll.active) return;
    mVctCascades[idx].scroll = VctCascade::Scroll();
    ++mCascadeScrollAborts;
}

void PhotonComponent::noteScrollEdit(const Ogre::Aabb *box) {
    for (VctCascade &c : mVctCascades) {
        if (!c.scroll.active || c.scroll.stale) continue;
        if (!box) { c.scroll.stale = true; continue; }
        const float cell = c.cell();
        const Ogre::Vector3 centre(float(double(c.scroll.lattice[0]) * double(cell)),
                                   float(double(c.scroll.lattice[1]) * double(cell)),
                                   float(double(c.scroll.lattice[2]) * double(cell)));
        if (Ogre::Aabb(centre, Ogre::Vector3(c.halfSize)).intersects(*box)) c.scroll.stale = true;
    }
}

void PhotonComponent::ScrollScratchDelete::operator()(Ogre::PhotonVoxelScroll *scratch) const { delete scratch; }

// THE SCROLL SCRATCHES, ONE PER CASCADE (PHOTON-7 stage 2; PhotonVoxelScroll.h): built with the chain's volumes (a
// graphics region: texture creations), each `layers` layers of the volume's cells - what ONE step on one axis enters:
// the step, the cell the even placement adds and ONE FRAME'S TRAVEL at the fastest camera it is sized for
// (kGiFlyMetresPerFrame: the step test fires up to a frame after the camera crossed - measured on gi.scroll_lag's fly:
// without it a 0.25 m/frame scroll was cut and its remainder cost a second scroll, cascade 0's lag 11 frames against
// its one step of 10), rounded up to even, at most the resolution. A scroll carries the shifts that fit (planScroll);
// a cut leaves the remainder owed. Every cascade owns its own, so no scroll waits for another of its size.
void PhotonComponent::buildScrollScratches() {
    releaseScrollScratches();
    for (VctCascade &c : mVctCascades) {
        if (!c.voxelizer) continue;
        const double travel = std::ceil(double(kGiFlyMetresPerFrame) / double(c.cell()));
        const Ogre::uint32 layers = std::min<Ogre::uint32>(
            c.resolution, 2u * Ogre::uint32(std::ceil((double(c.stepCells) + 1.0 + travel) * 0.5)));
        c.scratch.reset(new Ogre::PhotonVoxelScroll(mRoot->getRenderSystem(), mRoot->getHlmsManager(),
                                                    mRoot->getRenderSystem()->getTextureGpuManager(), c.voxelizer,
                                                    std::max<Ogre::uint32>(layers, 2u)));
    }
}

void PhotonComponent::releaseScrollScratches() {
    for (VctCascade &c : mVctCascades) {
        c.scroll = VctCascade::Scroll();
        c.scratch.reset();
    }
}

void PhotonComponent::planCascades(const Ogre::Vector3 &eyeCamPos, FrameWork &w) {
    const Ogre::Vector3 &camPos = eyeCamPos;
    if (mVctCascades.size() < 1u || !mVctCascades[0].built) return;
    w.cascadeStage = true;
    // THE MEASURING DOOR (gi.rebuildCascade, stage 2's measurement): cascade N owes a whole rebuild
    // at its own placement, every frame the arm names it.
    if (mEngine) {
        const double forced = mEngine->armRegistry().value(ArmId::GiRebuildCascade);
        if (forced >= 0.0 && size_t(forced) < mVctCascades.size()) {
            VctCascade &c = mVctCascades[size_t(forced)];
            abortScroll(size_t(forced));
            c.pending = 1;
            c.pendingReason = GiStaleReason::Refresh;
        }
    }
    // THE AGES (decision 7): a cascade that owes nothing has none; one the dirty path marked since the
    // last frame (planFrame's markDirtyCascadesPending ran before this) is stamped now.
    for (VctCascade &c : mVctCascades) {
        if (!c.pending) c.pendingSince = 0;
        else if (!c.pendingSince) c.pendingSince = c.editSince ? c.editSince : giWriterFrame();   // a NEW debt, aged from its mark (decision 13: re-stamped at each service while still owed)
    }
    for (VctCascade &c : mVctCascades) {
        const float cell = c.cell();
        const float step = c.step();
        if (cell <= 0.0f || step <= 0.0f) continue;
        // (the camera this cascade is placed for: the eye, or its pin - placementCam)
        const Ogre::Vector3 camPos = placementCam(size_t(&c - mVctCascades.data()), eyeCamPos);
        // THE HYSTERETIC STEP TEST ON THE PLACEMENT LATTICE (10-2e): the centre is a lattice point (Q = the step), and
        // the cascade re-centres once the camera is more than half a step PLUS the band (kStepHysteresis) off it on an
        // axis - so no placement holds the camera further off-centre than (0.5 + h) step, under the step the near-field
        // guarantee assumes (giCascadeGuaranteedRadius), and a camera swaying across the midpoint between two lattice
        // points cannot thrash it (the band). (`lattice` stays the stood-down test's cell, below.)
        const float lattice = step * (1.0f - kStepHysteresis);
        bool moved = false;
        {
            const float cam[3]    = { camPos.x, camPos.y, camPos.z };
            const float centre[3] = { c.centre.x, c.centre.y, c.centre.z };
            const double reach = (0.5 + double(kStepHysteresis)) * double(step);
            for (int a = 0; a < 3 && !moved; ++a)
                moved = std::fabs(double(cam[a]) - double(centre[a])) > reach;
        }
        // THE TWO DIRTY_ALL GUARDS (Godot's, and S1 §4.4's three GPU losses are
        // why they are a prerequisite rather than an improvement).
        //
        // GUARD 1 — MOVED AT LEAST ITS OWN SIZE. The new box does not overlap
        // the old at all: nothing of it is reusable, by any scheme. This is a
        // teleport, and it is what `cascadeFullRebuilds` counts. (It is also
        // exactly the case upstream's `buildRelative` underflows on:
        // `srcBox.width -= srcBox.x` with a diff bigger than the volume.)
        //
        // GUARD 2 — MORE THAN HALF THE VOLUME IS NEW. The reusable part is the
        // product over the axes of the overlapping fraction; one minus it is
        // what the scroll's slab re-voxelises. It changes no decision - such a
        // scroll still takes the slab path (ENGINE-UPGRADE-U5: the copy of what
        // is left costs a fraction of a millisecond, and the slab is spread by the
        // budget like any other) - so it is COUNTED (`cascadeDirtyMajority`): the
        // walking speed at which the copy stops saving anything.
        const long long diff[3] = {
            std::llabs(jahQuantPlacement(camPos.x, cell, c.stepCells) - jahQuantPlacement(c.builtCam.x, cell, c.stepCells)),
            std::llabs(jahQuantPlacement(camPos.y, cell, c.stepCells) - jahQuantPlacement(c.builtCam.y, cell, c.stepCells)),
            std::llabs(jahQuantPlacement(camPos.z, cell, c.stepCells) - jahQuantPlacement(c.builtCam.z, cell, c.stepCells)) };
        const long long res = (long long)c.resolution;
        const bool jumped = diff[0] >= res || diff[1] >= res || diff[2] >= res;
        double reusable = 1.0;
        for (int a = 0; a < 3; ++a)
            reusable *= std::max(0.0, 1.0 - double(diff[a]) / double(res));
        if (!jumped && (moved || diff[0] || diff[1] || diff[2]) && reusable < 0.5)
            ++mCascadeDirtyMajority;
        if (jumped) c.jumped = true;
        // A REBUILD IS OWED, AND OWING IT TWICE MEANS NOTHING. A rebuild always
        // happens AT THE CURRENT CAMERA, so a backlog of old positions is
        // worthless work by construction: `pending` is a FLAG ("this cascade is
        // behind"), and a burst of steps while the budget is spent elsewhere
        // collapses into the one rebuild that catches it up.
        // STOOD DOWN HERE (decision 14.8): the camera has not reached another step cell since.
        if (c.held) {
            if (jahQuantAxis(camPos.x, lattice) == c.heldAt[0] && jahQuantAxis(camPos.y, lattice) == c.heldAt[1] &&
                jahQuantAxis(camPos.z, lattice) == c.heldAt[2])
                continue;
            c.held = false;
        }
        if (moved || jumped) {
            if (!c.lagFrom) c.lagFrom = giWriterFrame();   // the lag's first frame (served at the rebuild)
            // A SCROLL CLAIMS A PENDING FLAG AN EDIT MAY ALREADY HAVE RAISED —
            // and the work is the same one rebuild either way. The REASON,
            // though, is the edit's: a capture must not read "the camera did
            // this" for a frame an edit paid for (E0's B12/D5 in reverse).
            if (!c.pending) { c.pendingReason = GiStaleReason::Camera; c.pendingSince = giWriterFrame(); }
            c.pending = 1;
        }
    }

    // ---- 2. A SCROLL IN FLIGHT THAT AN EDIT REACHED IS DROPPED -------------
    // (ENGINE-UPGRADE-U5 stage 1.) Its target holds the overlap copied from the live volumes and
    // the chunks built so far, each as the scene stood when it was built. An edit of the LIVE box
    // (the dirty path marked this cascade since the scroll was planned: `editLast` moved) makes the
    // copy stale: the scroll is dropped and the edit's own rebuild - whole, at the camera - answers
    // both. An edit that reached only the TARGET box (noteScrollEdit; the dirty path tests the live
    // box and cannot see it) makes the chunks stale: the scroll is dropped and planned again once
    // the frame's table carries the edit - marked exactly as the dirty path marks an edit.
    for (size_t i = 0; i < mVctCascades.size(); ++i) {
        VctCascade &c = mVctCascades[i];
        if (!c.scroll.active) continue;
        // (A camera that left the live box by a whole box or more owes the teleport's whole rebuild.)
        if (c.jumped || c.editLast != c.scroll.editMark) { abortScroll(i); continue; }
        if (c.scroll.stale) {
            abortScroll(i);
            const unsigned long long frame = giWriterFrame();
            if (!c.editSince) c.editSince = frame;
            c.editLast = frame;
        }
    }

    // ---- 3. SPEND AT MOST ONE CASCADE'S WORK, OLDEST FIRST ------------------
    // Among cascades that became owed together the near field goes first (it is what the user is
    // looking at); beyond that the oldest debt does, so none waits more than N frames. A cascade that
    // waits keeps showing its old, correctly-lit volume: the picture is never half-built, only behind.
    // THE ONE PIECE OF VOXEL WORK: the oldest pending cascade, unless the follow spent the frame
    // (every other pending cascade is deferred to a later frame).
    // A cascade whose first edit mark is THIS frame's waits for the frame's commit (editSince); and
    // no cascade re-voxelises while a material CONVERSION is owed (a new datablock: the gather would
    // skip its instances, word "none") - the frame's graphics region converts it, so this is one frame
    // at most (prepareGiInputs empties the queue every frame; a conversion is an attach's or a
    // preset's, never a slider's - a slider owes a refresh, which never holds a rebuild: F3).
    //
    // THE WORK IS A SCROLL OR A WHOLE REBUILD (ENGINE-UPGRADE-U5 stage 1). A cascade the CAMERA moved
    // (pending for the camera alone, built, its shift under a whole box on every axis) SCROLLS: the
    // overlap copied, the entering slab voxelised in chunks spread over frames by the per-frame
    // budget, the commit when the last is built - one step of it this frame. Everything else - an
    // edit, a teleport of a whole box or more, the first build - is a whole rebuild in one frame:
    // a load is a load, and an edit's box is its own. Every cascade builds its slab in its own
    // scratch (PHOTON-7 stage 2), so no scroll waits for another.
    // A scroll step waits out a material refresh owed this frame (the store's rows are re-read in
    // the frame's graphics region, after this step), so its chunks never mix two versions of a row.
    // THE PICK IS BY AGE (CASCADE-DRAG-STARVE-1, decision 7, measured by U4: a drag 7.5 m before the
    // camera marked cascades 1-3 every frame and "innermost first" rebuilt cascade 1 119 times in 120
    // frames, 2 and 3 never). The OLDEST owed work is served first (VctCascade::pendingSince), ties to
    // the innermost - so with N cascades pending each is served within N frames of its mark, a scroll's
    // chunks and an edit's rebuild alike; and a cascade served while it stays owed (a drag re-marks it
    // every frame; a scroll in flight) is re-stamped, so it waits its turn behind the others.
    // THE RESERVED SLOT (PHOTON-7 stage 2; PREFLIGHT_1_2 §5.5): CASCADE 0 FIRST, INTO ITS OWN SLOT, whenever it owes
    // work - a scroll's chunks, its commit, an edit's whole rebuild - so the box the walker stands in is never queued
    // behind the outer cascades (its lag is its scroll's own count: giCascadeScrollFrames). c1..cN by age into the
    // general slot; the field's follow and the settle take the general slot only.
    // THE ONE-WRITER RULE between the slots: an outer COMMIT re-injects cascade 0 (a delta, the same frame), so a frame
    // whose reserved slot commits or rebuilds cascade 0 gives the general slot only an outer scroll's CHUNK frame
    // (an outer commit or whole rebuild waits a frame).
    bool c0Writes = false;
    if (mVctPendingMaterialSlots.empty() && !mVctCascades.empty()) {
        VctCascade &c = mVctCascades[0];
        if (c.pending && c.editSince != giWriterFrame()) {
            const bool cameraOnly = c.built && !c.jumped && !c.liveTorn && c.pendingReason == GiStaleReason::Camera;
            if (cameraOnly && !c.scroll.active && placedForCamera(0, camPos)) {
                c.pending = 0;          // the camera took its move back: nothing is owed (W2)
                c.pendingSince = 0;
                c.lagFrom = 0;
            } else if (c.scroll.active || cameraOnly) {
                if (!mVctMaterialRefreshOwed && (c.scroll.active || planScroll(0, camPos))) {
                    w.reserved0 = true;
                    w.scroll0 = true;
                } else if (!mVctMaterialRefreshOwed) {
                    w.reserved0 = true;   // a camera move no scroll can carry: a whole rebuild
                }
            } else {
                w.reserved0 = true;
            }
            c0Writes = w.reserved0 && (!w.scroll0 || c.scroll.frame + 1u >= c.scroll.frames());
        }
    }
    if (mVctPendingMaterialSlots.empty()) {
        // The candidates, oldest first (a stable sort keeps the innermost first among equals).
        std::vector<size_t> order;
        for (size_t i = 1; i < mVctCascades.size(); ++i)
            if (mVctCascades[i].pending && mVctCascades[i].editSince != giWriterFrame()) order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return mVctCascades[a].pendingSince < mVctCascades[b].pendingSince;
        });
        for (size_t i : order) {
            VctCascade &c = mVctCascades[i];
            if (c.scroll.active) {
                if (mVctMaterialRefreshOwed) continue;
                if (c0Writes && c.scroll.frame + 1u >= c.scroll.frames()) continue;   // its commit waits a frame
                w.rebuild = int(i);
                w.scroll = true;
                break;
            }
            if (c0Writes) continue;   // a new scroll's plan or a whole rebuild waits a frame
            const bool cameraOnly = c.built && !c.jumped && !c.liveTorn &&
                                    c.pendingReason == GiStaleReason::Camera;
            if (cameraOnly && placedForCamera(i, camPos)) {
                c.pending = 0;          // the camera took its move back: nothing is owed (W2)
                c.pendingSince = 0;
                c.lagFrom = 0;
                continue;
            }
            if (cameraOnly) {
                if (mVctMaterialRefreshOwed) continue;
                if (planScroll(i, camPos)) {
                    w.rebuild = int(i);
                    w.scroll = true;
                    break;
                }
            }
            w.rebuild = int(i);
            break;
        }
    }
    w.spent = w.rebuild >= 0;
}

void PhotonComponent::recordCascades(const FrameWork &w) {
    const Ogre::Vector3 &camPos = w.camPos;

    // ---- 1. WHO MOVED, AND DID ANYTHING JUMP? ------------------------------
    bool spent = false;               // the GENERAL slot
    bool reservedWork = false;        // cascade 0's reserved slot did work this frame
    for (size_t i = 0; i < mVctCascades.size(); ++i) {
        VctCascade &c = mVctCascades[i];
        if (!c.pending) continue;
        // AN EDIT IS VOXELISED ONCE THE TABLE CARRIES IT (editSince): not in the frame that first
        // marked it - this frame's table is the last frame's commit.
        // THE TWO SLOTS: cascade 0's reserved one (planCascades), and the general one (the follow may have spent it).
        const bool reserved = i == 0u && w.reserved0;
        if ((!reserved && (spent || int(i) != w.rebuild)) || c.editSince == giWriterFrame() ||
            !mVctPendingMaterialSlots.empty()) {
            ++mCascadeDeferrals;
            continue;
        }
        const bool slotScroll = reserved ? w.scroll0 : w.scroll;
        // A SCROLL'S CHUNK FRAME (ENGINE-UPGRADE-U5 stage 1): this frame's share of the slab's chunks (the spread
        // is a frame COUNT, PHOTON-7 stage 2), built into the scratch. Nothing the readers sample changes; the frame
        // is spent. The LAST
        // frame of a scroll is its commit and takes the rebuild below, like a whole rebuild.
        if (slotScroll && c.scroll.active && c.scroll.frame + 1u < c.scroll.frames()) {
            const auto t0 = std::chrono::steady_clock::now();
            monitor::CacheScope row(CacheKind::Gi, monitor::reasonOf(GiStaleReason::Camera),
                                    (unsigned long long)i, kScrollRowNames[std::min(i, size_t(7))],
                                    mRoot->getRenderSystem());
            const size_t from = c.scroll.frame ? c.scroll.frameEnd[c.scroll.frame - 1u] : 0u;
            double units = 0.0;
            for (size_t k = from; k < c.scroll.frameEnd[c.scroll.frame]; ++k) units += c.scroll.chunks[k].units;
            row.setUnits(unsigned(std::min(units * 1e-3, 4.0e9)));   // the budget's units, thousands
            bool ok = false;
            JAH_TRY {
                stepScroll(i, false);
                ok = true;
            } JAH_CATCH(mError, (void)0);
            c.lastCpuMs = float(std::chrono::duration<double, std::milli>(
                                    std::chrono::steady_clock::now() - t0).count());
            if (ok) {
                ++c.scrollFrames;
                // A scroll's chunk frame: the debt is the same scroll, still owed; it waits its turn behind
                // older debts by the frame of this service, the scroll's own clock (decision 7).
                c.pendingSince = giWriterFrame();
            } else {
                row.setUnits(0);
                abortScroll(i);
                if (!mCascadeFailureLogged) {
                    mCascadeFailureLogged = true;
                    Ogre::LogManager::getSingleton().logMessage(
                        "Jahshaka GI: cascade " + std::to_string(i) + " failed a scroll step (" + mError +
                        ") - the scroll is dropped, the next frame plans it again, and a second "
                        "failure stands the cascade down until the camera moves again");
                }
                // (A TORN STORE IS NEVER STOOD DOWN, decision 12.1: it stays owed its whole rebuild.)
                if (++c.failures >= 2u && !c.liveTorn) { c.pending = 0; c.pendingSince = 0; holdCascade(c, camPos); }
            }
            if (!reserved) spent = true;
            reservedWork = reservedWork || reserved;
            continue;
        }
        // A SCROLL'S COMMIT WAITS FOR ITS SHADER (ASYNC-SHADERS-1): the delta injection's permutation is the background
        // compiler's while it is building - the commit, and nothing of it, is held a frame (the slot is not spent).
        if (slotScroll && c.scroll.active && c.lighting && commitShaderAsync() && !c.lighting->commitLightReady()) {
            ++mCascadeDeferrals;
            ++mCommitShaderWaits;
            continue;
        }
        // THE PLACEMENT, SAVED BEFORE IT MOVES (audit B4). recentreCascade
        // writes the voxeliser's region, and the shader reads that region live
        // — so if the build then throws, the old voxels would be sampled as if
        // they described the new place. On a failure it goes back exactly as it
        // was and the rebuild stays owed.
        const long long lx = c.latticeX, ly = c.latticeY, lz = c.latticeZ;
        const Ogre::Vector3 prevCentre = c.centre, prevCam = c.builtCam;
        const bool wasJumped = c.jumped;
        // A SCROLL'S COMMIT places the cascade itself, at the target it was planned for and only once
        // the target is in the live volumes (stepScroll); a whole rebuild is placed here.
        const bool scrollCommit = slotScroll && c.scroll.active;
        const bool cutCommit = scrollCommit && c.scroll.cut;   // its remainder stays owed (planScroll's `cut`)
        if (!scrollCommit) recentreCascade(c, camPos);
        // THE MONITOR'S REASON IS THE CAMERA (audit B12/D5): this work was
        // caused by walking, not by an edit, and `mLastStaleReason` — the last
        // thing that staled the PROBE grid, possibly minutes ago — said
        // "material" or "light" for it. `Rebuild` stays the reason for a
        // teleport-forced one, which is what `cascadeFullRebuilds` counts.
        bool placementCommitted = false;
        const GiStaleReason reason = c.jumped ? GiStaleReason::Rebuild : c.pendingReason;
        if (!rebuildCascade(i, reason, &placementCommitted, scrollCommit)) {
            // A SCROLL THAT THREW BEFORE ITS COMMIT moved nothing (the revert below is the identity):
            // its target is dropped and the next frame plans it again.
            if (scrollCommit && c.scroll.active) abortScroll(i);
            // ...UNLESS THE CASCADE KEPT IT (round-2 F1). A rebuild that failed
            // AFTER its build succeeded has current voxels for the NEW box; putting the old box back would describe them
            // wrong, which is exactly the defect the revert exists to prevent,
            // pointing the other way.
            if (!placementCommitted) {
                c.latticeX = lx; c.latticeY = ly; c.latticeZ = lz;
                c.centre = prevCentre; c.builtCam = prevCam; c.jumped = wasJumped;
                ++mGiPlacementSerial;
                if (c.voxelizer)
                    c.voxelizer->setRegionToVoxelize(
                        Ogre::Aabb(c.centre, Ogre::Vector3(c.halfSize)));
            }
            // ONE RETRY, THEN STAND DOWN (round-2 review F3). The next frame
            // tries again — a build can fail for a reason that passes (a
            // transient allocation, a device that has just come back) — but a
            // cascade whose build is genuinely impossible must not spend the
            // frame's whole GI budget for ever, starving the cascades that
            // still work. After the second failure it keeps the volume it has
            // and waits: the next step of the camera re-arms `pending` through
            // the ordinary scroll test, which is also when its box (and so the
            // reason it threw) has actually changed.
            // (those voxels ARE new and their light is not: the cascade stays pending, and its next rebuild injects it)
            if (!reserved) spent = true;           // the slot paid for it either way
            reservedWork = reservedWork || reserved;
            // ...otherwise `pending` stays set. A TORN store is never stood down AS IT IS (decision 12.1): after
            // its second failed whole rebuild its volumes are CLEARED and it stands down then (decision 14.8:
            // bounded - a rebuild that cannot succeed no longer spends the GI budget every frame for ever;
            // the status says torn-cleared, the owner sees missing bounce, never a torn store's).
            // (A torn store's own count: its WHOLE rebuilds that failed - the commit that tore it is not one.)
            const bool tornWholeFailed = c.liveTorn && !scrollCommit;
            if (tornWholeFailed) ++c.tornRebuildFailures;
            if (c.liveTorn ? c.tornRebuildFailures >= 2u : ++c.failures >= 2u) {
                if (c.liveTorn) clearTornCascade(i);
                c.pending = 0;
                c.pendingSince = 0;
                holdCascade(c, camPos);
            }
            continue;
        }
        c.failures = 0;
        if (c.jumped) { ++mCascadeFullRebuilds; c.jumped = false; }
        if (c.editLast == giWriterFrame() || mVctMaterialRefreshOwed) {
            // AN EDIT OF THIS FRAME IS NOT IN THE TABLE THIS REBUILD READ - nor, when a MATERIAL REFRESH
            // is owed, in the store's rows (the frame's graphics region refreshes them after this one,
            // prepareGiInputs): one more, next frame. (Never a hold of the rebuild itself: under a
            // material slider every cascade would freeze - the stage-1 read's F3.)
            c.editSince = giWriterFrame();
            c.editLast = giWriterFrame();
            // SERVED, STILL OWED: the age is re-stamped at this LAST mark (decision 13; decision 11 c's "first
            // mark" and 12.7(i)'s "keep the older mark" withdrawn): oldest-last-mark-first IS the round-robin
            // among the dirty. Kept at the older mark, a cascade edited every frame stays the oldest forever and
            // takes every slot (simulated: [238, 0, 0, 0] rebuilds; edited every other frame, gaps of 7 > N);
            // re-stamped, every dirty cascade is served within N frames (gi.cascade_drag_age's four-dirty case).
            c.pendingSince = c.editLast;
        } else if (cutCommit) {
            // A CUT SCROLL'S REMAINDER (planScroll's `cut`): still owed, for the camera, from this frame - the next
            // scroll plans the rest (it is under the step test's band: the test alone would never ask).
            c.pending = 1;
            c.pendingReason = GiStaleReason::Camera;
            c.pendingSince = giWriterFrame();
        } else {
            c.pending = 0;
            // Owes nothing: the age goes with the debt (a mark later this frame starts a new one - the
            // dirty path raises `pending` before the scheduler's own stamping can see it was clear).
            c.pendingSince = 0;
            c.pendingReason = GiStaleReason::Camera;
            c.editSince = c.editLast = 0;
        }
        // (The field does not follow cascade 0 - its window steps with the eye, PHOTON-7 stage 5, 5-5: its probes
        // read cascade 0's placement as it stands, per dispatch.)
        if (!reserved) spent = true;
        reservedWork = reservedWork || reserved;
        // THE LAG SERVED: the cascade is placed for the camera (a camera debt still owed starts a new one) - not by a
        // CUT scroll, whose remainder is still owed (below).
        if (c.lagFrom && !cutCommit) {
            c.lagLast = giWriterFrame() - c.lagFrom;
            c.lagMax = std::max(c.lagMax, c.lagLast);
            c.lagFrom = 0;
        }
    }
    // WHAT THE ARM LIT, KEPT CURRENT (audit B9). `giStatus().boundsMin/Max` is
    // the outermost cascade's box, and that box MOVES — it was written once at
    // build time and went stale on the first scroll, which made every reader
    // (the status verb, the mirror's GI-volume box, a capture) describe where
    // the lighting used to be.
    if ((spent || reservedWork) && !mVctCascades.empty())
        mGiLitVolume = Ogre::Aabb(mVctCascades.back().centre,
                                  Ogre::Vector3(mVctCascades.back().halfSize));

    // ---- 3. THE READINGS THAT LANDED, BEFORE THIS FRAME'S LIGHT WORK --------------------------------------------
    harvestCommitCounts();

    // ---- 4. THE REST IS THE FRAME'S LATE WORK (PHOTON-7 stage 8A, the lead's ruling (a)): the region rebuilds, the light
    // changes and the feedback run after the GPU scene's commit of THIS frame (recordLate) - the store holds this
    // frame's geometry.
    mLateOwed = true;
    mLateSpent = spent;
}

// THE FRAME'S LATE GI WORK (PHOTON-7 stage 8A, A2's ruling (a): physics - the store holds THIS frame's geometry). The GI
// step (engine.plan) records the slots' work against the instance table the LAST frame committed; the frame's own
// table - its transforms, its flags, the skin pass's poses - is committed after it (OgreEngine::applyShadowCacheDirties:
// the compose, the commit, the ray tier, the movers listed), and THIS runs after that, before the region list closes
// (OgreEngine, closeGiRegions): the region rebuilds (every mover listed this frame, every edit marked this frame - their
// table is this one), then the frame's light changes and the feedback (after the rebuilds: a lamp's delta never lights
// voxels a rebuild replaces, and the feedback's pass sees every direct term the frame changed), then the drag's
// photographs. Only on a frame whose GI step ran (mLateOwed).
void PhotonComponent::recordLate() {
    if (!mLateOwed) return;
    mLateOwed = false;
    GiRegion region(RegionKind::Compute);
    monitor::CacheScope lateRow(CacheKind::Gi, WorkReason::None, 0ull, "gi.late", mRoot->getRenderSystem(), this);
    lateRow.markAggregate();   // its dispatches no child row names file their own (photonDispatch)
    // THE LATE RECORD DEFERS LIKE THE FRAME's (SHADER-SYSTEM-1 7a, fix B: the feedback set): updateGi's rule.
    deferDispatches([&]() {
        {
            monitor::PhaseScope phase("gi.regions", mRoot->getRenderSystem());
            serviceRegions();
        }
        {
            monitor::PhaseScope phase("gi.light", mRoot->getRenderSystem());
            // (THE CHAIN'S SETTLE, the light tick and the drag's closing whole tick are deleted with the Jacobi restart
            // they existed for: no cascade is ever off a fixed point the feedback does not converge - a rebuild's bricks
            // resume, a commit's slab and band resume, a lamp's spheres resume.)
            relightAndFeedback();
        }
    });
    // THE END OF A DRAG GESTURE'S OWN DEBT (MOVER-1), paid last and only once the re-voxelisations have drained and the
    // feedback has nothing owed: the PHOTOGRAPHS. The object is GI geometry again, at its new pose, in a chain whose light
    // has converged; this is the first frame a capture can hold the room as it actually is. One per gesture.
    if (mDragSettleOwed && !mLateSpent) {
        bool pending = feedbackOwed();
        for (size_t i = 0; i < mVctCascades.size() && !pending; ++i) pending = mVctCascades[i].pending != 0;
        if (!pending) {
            mDragSettleOwed = false;
            staleProbeGrid(GiStaleReason::Mobility);
        }
    }
    if (!computeRegionDispatched() && !lateRow.submittedInside()) lateRow.cancel();
}

// THE FRAME'S LIGHT CHANGES, RELIT; THE FEEDBACK'S PASS (PHOTON-7 stage 4; SPECS/PHOTON_7_SPEC.md stage 4, L2, L3).
//
// (1) THE CHANGES, FROM THE LIST as it stands at the writer point (the drain's lamps and edits, this frame's commits): a
//     lamp's old and new range spheres owe each cascade they meet a DELTA of its direct term over them (total += D_new -
//     D_old: past its range a lamp lights nothing, and a voxel whose direct did not change keeps every bit); the sun (a
//     directional light, the cloud layer's shadow on it - the list's sun overflow) or the host's whole relight owes every
//     cascade a delta over its whole volume. A cascade the one-writer latch holds this frame is owed until the next (a
//     whole injection this frame read the lights already: answered).
// (2) THE FEEDBACK: one bounce pass over each cascade's ACTIVE bricks the frame's count selects by residual
//     (PhotonVoxelLighting::feedbackActivate: the bricks whose direct term changed this frame, the ones a listed lamp or
//     edit meets, every brick after a whole injection or a sky change - plus those still converging), then each cascade's
//     bricks accumulate what this frame's moves - its own and every other cascade's that ran - could move them by, and the
//     stop and resume rules run (feedbackEnd). A cascade owes a frame while an activation is unanswered by a landed
//     reading or its last reading counts active bricks; every cascade inside one that ran runs its accumulation and rules
//     too (its cones read it), and every one outside it (its sides' TLAS hits read it).
static const char *const kRelightRowNames[8] = { "vct.relight0", "vct.relight1", "vct.relight2", "vct.relight3",
                                                 "vct.relight4", "vct.relight5", "vct.relight6", "vct.relight7" };
static const char *const kFeedbackRowNames[8] = { "vct.feedback0", "vct.feedback1", "vct.feedback2", "vct.feedback3",
                                                  "vct.feedback4", "vct.feedback5", "vct.feedback6", "vct.feedback7" };

// A RELIGHT OWED (PHOTON-7 stage 5's read A2): a change STARTS a cascade's round when none runs; one that arrives
// DURING a round never restarts it (a sustained change - a drag, an animated lamp, a walk's outer commits - restarted
// every round every frame, and a round that never ends starves every voxel past its cursor) - what it touches (`part`,
// or the whole volume) is owed to the next round. Every site that owes a relight comes here.
void PhotonComponent::oweRelight(VctCascade &c, bool whole, const Ogre::Aabb *part) {
    if (!c.relightOwed) {
        c.relightOwed = true;
        c.relightWhole = whole;
        c.relightBox = part ? *part : Ogre::Aabb::BOX_NULL;
        c.relightCursor = std::numeric_limits<float>::quiet_NaN();
        c.relightSwept = 0;
        return;
    }
    if (!c.relightNextOwed) c.relightNextBox = Ogre::Aabb::BOX_NULL;
    c.relightNextOwed = true;
    c.relightNextWhole = c.relightNextWhole || whole;
    if (part) c.relightNextBox.merge(*part);
}

// THE RELIGHT'S FRAME COUNT (GiQualityFacts::lightWorkFrames: the chain's voxels over that many frames) and its FLOORS
// (every owed cascade's credit grows by half its own share of the count on a frame it can PAY - never while its delta
// shader builds, never on a refused injection: stage 5's read B1, a credit banked over a 40-frame shader wait relit the
// whole chain in one frame - up to ONE 4-plane slab of its owed box or one floor, the larger); the pool spent outermost
// first is the count less those floors. One function: the frame's relights and the region rebuilds that carry a slab
// (serviceRegions) read the same law.
void PhotonComponent::relightBudgetNow(unsigned long long floorOf[8], unsigned long long &budget,
                                       unsigned long long &left) const {
    unsigned long long chainVoxels = 0ull;
    for (const VctCascade &c : mVctCascades)
        if (c.lighting && c.built) chainVoxels += (unsigned long long)c.resolution * c.resolution * c.resolution;
    const unsigned shareFrames = std::max(1u, giQualityFacts(mGi.quality, mGiDriverStereo ? GiViewProfile::Vr
                                                                                      : GiViewProfile::Desktop)
                                                  .lightWorkFrames);
    budget = (chainVoxels + shareFrames - 1u) / shareFrames;
    unsigned long long floors = 0ull;
    for (size_t i = 0; i < mVctCascades.size(); ++i) {
        const VctCascade &c = mVctCascades[i];
        if (i < 8u) floorOf[i] = 0ull;
        if (!c.lighting || !c.built || !c.relightOwed) continue;
        const unsigned long long v = (unsigned long long)c.resolution * c.resolution * c.resolution;
        const unsigned long long floor = chainVoxels ? budget * v / (2ull * chainVoxels) : 0ull;
        if (i < 8u) floorOf[i] = floor;
        floors += floor;
    }
    left = floors < budget ? budget - floors : 0ull;
}

// (the round is done: the next one begins from what the changes during it touched, or none is owed)
void PhotonComponent::relightAnswered(VctCascade &c) {
    const bool next = c.relightNextOwed;
    c.relightOwed = next;
    c.relightWhole = next && c.relightNextWhole;
    c.relightBox = next ? c.relightNextBox : Ogre::Aabb::BOX_NULL;
    c.relightNextOwed = c.relightNextWhole = false;
    c.relightNextBox = Ogre::Aabb::BOX_NULL;
    c.relightCursor = std::numeric_limits<float>::quiet_NaN();
    c.relightSwept = 0;
}

// THE SLAB A CASCADE'S OWED RELIGHT PAYS THIS FRAME (the relight's budget law, one text): its owed cells (the box or the
// whole volume, aligned to the injection's 4^3 groups) from the cursor - a WORLD z (PHOTON-7 stage 5's read A4: a
// scroll shifts the planes by 2 (mod 4) cells, and the old count took the 4-aligned slab's start for the cursor and
// closed the round 2 planes short) - in whole planes of 4 (a slab may start up to 2 planes before the cursor, relit
// again, exact by the delta) up to the box's end, the next frame on from its end; the round counts the planes PAST THE
// CURSOR only; its credit first, then the pool `left`. A LAMP'S DELTA WAITS FOR ITS SHADER (ASYNC-SHADERS-1), as a
// scroll's commit does: the delta injection's permutation is the background compiler's while it builds - the relight
// stays owed a frame, never compiled in the frame (shader.async_after_open: 673 ms on the UI thread); such a frame
// cannot pay and its floor accrues nothing (the test door gi.relightShaderHold holds every cascade there).
PhotonComponent::RelightTake PhotonComponent::takeRelightSlab(size_t i, unsigned long long floorHere,
                                                              unsigned long long left, bool shaderHold, RelightSlab &s) {
    VctCascade &c = mVctCascades[i];
    const Ogre::Aabb box(c.centre, Ogre::Vector3(c.halfSize));
    const Ogre::Vector3 corner = box.getMinimum();
    const float cell = c.cell();
    const int res = c.resolution;
    for (int a = 0; a < 3; ++a) { s.lo[a] = 0; s.hi[a] = res; }
    if (!c.relightWhole) {
        bool empty = false;
        for (int a = 0; a < 3; ++a) {
            const int l = std::max(0, int(std::floor((c.relightBox.getMinimum()[a] - corner[a]) / cell)));
            const int h = std::min(res, int(std::ceil((c.relightBox.getMaximum()[a] - corner[a]) / cell)));
            if (h <= l) empty = true;
            s.lo[a] = l / 4 * 4;
            s.hi[a] = std::min(res, (h + 3) / 4 * 4);
        }
        if (empty) { relightAnswered(c); return RelightTake::Answered; }
    }
    s.area = (unsigned long long)(s.hi[0] - s.lo[0]) * (unsigned long long)(s.hi[1] - s.lo[1]);
    s.span = s.hi[2] - s.lo[2];
    s.cursorPlane = std::isfinite(c.relightCursor) ? int(std::lround((c.relightCursor - corner.z) / cell)) : s.lo[2];
    if (s.cursorPlane < s.lo[2] || s.cursorPlane >= s.hi[2]) s.cursorPlane = s.lo[2];
    s.start = std::max(s.lo[2], s.cursorPlane / 4 * 4);
    const bool shaderWaits = (commitShaderAsync() && !c.lighting->commitLightReady()) || shaderHold;
    // THE CREDIT THIS FRAME: the floor added on a frame that can pay, capped at one 4-plane slab of the owed box or one
    // floor, the larger (a frame always spends its own floor; nothing banks past it)
    const unsigned long long cap = std::max(4ull * s.area, floorHere);
    s.credit = shaderWaits ? std::min(c.relightCredit, cap) : std::min(c.relightCredit + floorHere, cap);
    c.relightSlab = cap;
    const unsigned long long avail = s.credit + left;
    int planes = int(std::min<unsigned long long>((unsigned long long)(s.hi[2] - s.start),
                                                  s.area ? avail / s.area / 4ull * 4ull : 0ull));
    planes = std::min(planes, (s.span - c.relightSwept + (s.cursorPlane - s.start) + 3) / 4 * 4);
    if (planes < 4 || !s.area) {   // its credit grows (capped): a later frame pays the slab
        c.relightCredit = s.credit;
        ++c.relightCarried;
        return RelightTake::Carry;
    }
    s.end = std::min(s.hi[2], s.start + planes);
    if (shaderWaits) {
        if (!shaderHold) ++mCommitShaderWaits;
        return RelightTake::ShaderWait;
    }
    return RelightTake::Pay;
}

// THE SLAB PAID (its injection landed): the credit spent first, the relit voxels counted, the round's planes swept past the
// cursor - the round answered at its span, else the cursor moved on. Returns what it took of the POOL.
unsigned long long PhotonComponent::paidRelightSlab(size_t i, const RelightSlab &s) {
    VctCascade &c = mVctCascades[i];
    const float cell = c.cell();
    const Ogre::Vector3 corner = Ogre::Aabb(c.centre, Ogre::Vector3(c.halfSize)).getMinimum();
    ++c.relights;
    const unsigned long long spent = s.area * (unsigned long long)(s.end - s.start);
    const unsigned long long fromCredit = std::min(spent, s.credit);
    c.relightCredit = s.credit - fromCredit;
    c.relightVoxels += spent;
    c.relightSwept += std::max(0, s.end - s.cursorPlane);
    if (c.relightSwept >= s.span) {
        ++c.relightRounds;
        relightAnswered(c);
    } else {
        c.relightCursor = corner.z + float(s.end >= s.hi[2] ? s.lo[2] : s.end) * cell;
        ++c.relightCarried;
    }
    return spent - fromCredit;
}

void PhotonComponent::relightAndFeedback() {
    if (mVctCascades.empty() || !mVctCascades[0].built) return;
    JAH_TRY {
        const unsigned long long frame = giWriterFrame();
        const bool sun = (mRegionOverflowOpen & kGiRegionOverflowSun) != 0u;
        const bool sky = (mRegionOverflowOpen & kGiRegionOverflowSky) != 0u;
        const size_t n = mVctCascades.size();
        // (1) THE CHANGES THE LIST SAYS, so far this frame (oweRelight: a change during a round is owed to the next).
        const auto owe = [](VctCascade &c, bool whole, const Ogre::Aabb *part) { oweRelight(c, whole, part); };
        for (size_t i = 0; i < n; ++i) {
            VctCascade &c = mVctCascades[i];
            if (!c.lighting || !c.built) continue;
            const Ogre::Aabb box(c.centre, Ogre::Vector3(c.halfSize));
            if (c.remarchOwedFrame && c.remarchOwedFrame < frame) {   // an outer whole rebuild after its injection
                c.remarchOwedFrame = 0ull;
                owe(c, true, nullptr);
            }
            if (sun || mGiRelightAllOwed) owe(c, true, nullptr);
            for (const RegionEntry &e : mRegionsOpen) {
                if (e.kind != GiRegionKind::Lamp || !box.intersects(e.box)) continue;
                Ogre::Vector3 lo = e.box.getMinimum(), hi = e.box.getMaximum();
                lo.makeCeil(box.getMinimum());
                hi.makeFloor(box.getMaximum());
                const Ogre::Aabb part = Ogre::Aabb::newFromExtents(lo, hi);
                if (c.relightOwed && !c.relightWhole && c.relightSwept == 0 && !std::isfinite(c.relightCursor)) {
                    c.relightBox.merge(part);   // (a round not begun yet takes the frame's other changes whole)
                    continue;
                }
                owe(c, false, &part);
            }
        }
        mGiRelightAllOwed = false;
        // (2) PAID where the latch allows, UNDER THE FRAME'S COUNT (GiQualityFacts::lightWorkFrames: the chain's voxels
        //     over that many frames), OUTERMOST FIRST (the feedback's order, below: an inner cascade's light rests on the
        //     outer ones'): each owed box is relit in slabs of 4-cell planes along z from its cursor, as many planes as
        //     the count left pays for (at least one slab on a frame nothing else spent it), and the rest carried. A
        //     voxel's delta reads its old direct term from the store, so a plane relit twice (a grown box re-swept) is
        //     exact.
        unsigned long long floorOf[8] = { 0ull, 0ull, 0ull, 0ull, 0ull, 0ull, 0ull, 0ull };
        unsigned long long relightBudget = 0ull, relightLeft = 0ull;
        relightBudgetNow(floorOf, relightBudget, relightLeft);
        for (VctCascade &c : mVctCascades)
            if (!c.lighting || !c.built || !c.relightOwed) c.relightCredit = 0ull;
        // (what the frame's region rebuilds paid of the pool already: their injections carried the slabs, serviceRegions)
        if (mRelightRegionFrame == frame) relightLeft -= std::min(relightLeft, mRelightRegionSpent);
        mRelightCount = relightBudget;
        const bool shaderHold = mEngine && mEngine->armRegistry().on(ArmId::GiRelightShaderHold);
        bool sceneGraphCurrent = false;
        for (size_t i = n; i-- > 0;) {
            VctCascade &c = mVctCascades[i];
            if (!c.relightOwed || !c.lighting || !c.built) continue;
            if (injectedThisFrame(i)) {
                if (c.injectedWholeFrame == frame) relightAnswered(c);   // a whole volume's injection read the lights as they are
                continue;
            }
            RelightSlab slab;
            const RelightTake take = takeRelightSlab(i, i < 8u ? floorOf[i] : 0ull, relightLeft, shaderHold, slab);
            if (take != RelightTake::Pay) continue;
            Ogre::PhotonCommitLight d;
            d.delta = true;
            for (int a = 0; a < 3; ++a) d.keepHi[a] = Ogre::uint32(c.resolution);
            d.injectLo[0][0] = Ogre::uint32(slab.lo[0]); d.injectHi[0][0] = Ogre::uint32(slab.hi[0]);
            d.injectLo[0][1] = Ogre::uint32(slab.lo[1]); d.injectHi[0][1] = Ogre::uint32(slab.hi[1]);
            d.injectLo[0][2] = Ogre::uint32(slab.start); d.injectHi[0][2] = Ogre::uint32(slab.end);
            d.numInjectBoxes = 1u;
            if (!sceneGraphCurrent) {
                giUpdateSceneGraph(mSceneMgr);   // an injection reads the lights' DERIVED poses
                sceneGraphCurrent = true;
            }
            bool ok = false;
            {
                monitor::CacheScope row(CacheKind::Gi, WorkReason::Light, (unsigned long long)i,
                                        kRelightRowNames[std::min(i, size_t(7))], mRoot->getRenderSystem());
                mInjectingRelight = true;
                ok = injectCascade(i, &d);
                mInjectingRelight = false;
                row.setUnits(ok ? 1u : 0u);
            }
            // (a refused injection keeps the credit it had: the frame paid nothing, so it accrued nothing)
            if (ok) relightLeft -= std::min(relightLeft, paidRelightSlab(i, slab));
        }
        // (2') THE CELLS INJECTED UNJUDGED (GATHER-TRUTH-1 stage 1, F1; injectCascade's not-ready case): a cascade no
        //      injection reached this frame injects its owed cells now - its judge runs first, so they take their light
        //      the frame the ray tier can judge them (a judge that waits again keeps them owed)
        for (size_t i = n; i-- > 0;) {
            VctCascade &c = mVctCascades[i];
            if (!c.markOwed || !c.lighting || !c.built || injectedThisFrame(i)) continue;
            std::array<int, 6> o{};
            if (!markOwedCells(c, o)) {   // (it left this cascade's box: nothing of it is here to light)
                c.markOwed = false;
                continue;
            }
            Ogre::PhotonCommitLight d;
            d.delta = true;
            for (int a = 0; a < 3; ++a) {
                d.keepHi[a] = Ogre::uint32(c.resolution);
                d.injectLo[0][a] = Ogre::uint32(o[size_t(a)]);
                d.injectHi[0][a] = Ogre::uint32(o[size_t(a) + 3u]);
            }
            d.numInjectBoxes = 1u;
            if (!sceneGraphCurrent) {
                giUpdateSceneGraph(mSceneMgr);   // an injection reads the lights' DERIVED poses
                sceneGraphCurrent = true;
            }
            injectCascade(i, &d);
        }
        // THE JACOBI REFERENCE (the measuring door gi.bounceJacobi, set to N): the innermost N cascades (every one when N
        // is the chain's count or more) restarted from their direct terms where it comes on, then every brick of them a
        // pass every frame while it is set; the cascades outside them hold their state (their feedback, at its rest).
        const double jacobiArm = mEngine ? mEngine->armRegistry().value(ArmId::GiBounceJacobi) : 0.0;
        const bool jacobi = jacobiArm >= 1.0;
        const size_t jacobiInner = jacobi ? std::min(n, size_t(jacobiArm)) : 0u;
        if (jacobi && !mJacobiOn) {
            for (size_t i = 0; i < jacobiInner; ++i)
                if (mVctCascades[i].lighting && mVctCascades[i].built && !injectedThisFrame(i)) injectCascade(i, nullptr);
        }
        mJacobiOn = jacobi;
        // (the door's cascades pass with the write hold lifted: law (i) is judged at the operator - GATHER-TRUTH-1 stage 0)
        // (and the test door gi.orbitSteps: every cascade's rounding orbit forced to N steps - the cap's guard)
        const float orbitSteps = mEngine ? float(mEngine->armRegistry().value(ArmId::GiOrbitSteps)) : 0.0f;
        for (size_t i = 0; i < n; ++i)
            if (mVctCascades[i].lighting) {
                mVctCascades[i].lighting->setJacobiDoor(i < jacobiInner);
                mVctCascades[i].lighting->setOrbitStepsDoor(orbitSteps);
            }
        // (3) THE FEEDBACK (and with it the cards' indirect accumulation; with no bounces, the injections' alone)
        if (mGi.bounces) {
            if (sky || mGiFeedbackForceAll) runFeedback(true, frame);
            else runFeedback(jacobi, frame, jacobiInner);
        } else {
            accumulateCardIndirect(nullptr);
        }
        mGiFeedbackForceAll = false;
        mRegionActivations.clear();   // (the frame's: spent by its pass)
    } JAH_CATCH(mError, );
    mRegionActivations.clear();
}

// THE BRICKS A CHANGE OF GEOMETRY REACHES BY OCCLUSION (PHOTON-7 stage 8A). A brick at distance d from a box sees it
// under a solid angle of at most A / d^2 (A = the sum of the box's three face areas: the most any projection of it
// covers), and whatever the box now blocks or no longer blocks moves the brick's gathered irradiance by at most that
// solid angle's cosine-weighted share, (A / d^2) / pi, of an incident field as bright as its mean (E / pi a steradian)
// - ONE CODE (1 % of the brick's own radiance) at d = sqrt(A / (0.01 pi)). A 1 m cube reaches 9.8 m, a 2.5 x 2.5 x 10 m
// bus 42 m: the box grown by that distance (in every direction: the field is the hemisphere's).
static Ogre::Aabb editActivationBox(const Ogre::Aabb &b) {
    if (!(b.mHalfSize.x >= 0.0f) || !std::isfinite(b.mHalfSize.x + b.mHalfSize.y + b.mHalfSize.z)) return b;
    const Ogre::Vector3 e = b.getSize();
    const double area = double(e.x) * double(e.y) + double(e.y) * double(e.z) + double(e.x) * double(e.z);
    const float reach = float(std::sqrt(std::max(area, 0.0) / (0.01 * M_PI)));
    return Ogre::Aabb::newFromExtents(b.getMinimum() - Ogre::Vector3(reach), b.getMaximum() + Ogre::Vector3(reach));
}

void PhotonComponent::runFeedback(bool forceAll, unsigned long long frame, size_t forceInner) {
    const size_t n = mVctCascades.size();
    std::vector<char> ran(n, 0);
    std::vector<Ogre::PhotonFeedbackActivation> acts(n);
    // (a) WHO OWES A PASS, outermost first (a cascade inside one that passes owes its accumulation: its cones read it)
    bool outerRan = false;
    for (size_t i = n; i-- > 0;) {
        VctCascade &c = mVctCascades[i];
        if (!c.lighting || !c.built) continue;
        Ogre::PhotonFeedbackActivation &act = acts[i];
        act.all = (forceAll && i < forceInner) || c.fbForce;
        {
            // THE REGIONS THAT MEET IT: a lamp's spheres (its direct changed there; whatever sees those walls changes) and
            // an edit's box. (A commit's Slab boxes are not activations - the commit's changed direct terms are the mask's
            // word 0, its fresh slab bricks start active, and a whole placement activates every brick: stage 3's read F4.)
            // UNDER A WHOLE ACTIVATION (`all`: an environment change, a forced cascade) every brick is met, and the boxes
            // carry the MATERIAL swaps' alone: their fresh marks (PRE writes them into the bricks' state) - a swap
            // serviced on such a frame wakes as on any other (the B6 train's second final read)
            const Ogre::Aabb box(c.centre, Ogre::Vector3(c.halfSize));
            const Ogre::Vector3 corner = box.getMinimum();
            const float brick = 8.0f * c.cell();
            const int dims = (c.resolution + 7) / 8;
            Ogre::Aabb all = Ogre::Aabb::BOX_NULL;
            bool collapse = false, anyFresh = false;
            // (the frame's region rebuilds' changed boxes join the list's lamps and edits as activations; a rebuild's own
            // listed cells do not activate - mRegionActivations' note)
            std::vector<RegionEntry> sources;
            sources.reserve(mRegionsOpen.size() + mRegionActivations.size());
            for (const RegionEntry &e : mRegionsOpen)
                if (!e.listedOnly) sources.push_back(e);
            for (const RegionActivation &a : mRegionActivations)
                sources.push_back(RegionEntry{ a.box, a.kind, 0u, false });
            for (const RegionEntry &e : sources) {
                if (e.kind != GiRegionKind::Lamp && e.kind != GiRegionKind::Edit && e.kind != GiRegionKind::Material)
                    continue;
                if (act.all && e.kind != GiRegionKind::Material) continue;
                // AN EDIT'S BOX IS GEOMETRY, AND GEOMETRY OCCLUDES (PHOTON-7 stage 8A): what the changed cells now block
                // or no longer block - the sky, another wall's bounce - changes the gather of every brick that SEES them,
                // and a stopped brick's resume test bounds the radiance its sources move, not a visibility its sources
                // gained or lost. The bricks it activates are those that see the box under a solid angle worth a code of
                // their own radiance (editActivationBox): a mover in the store darkens the floor around it. A MATERIAL's
                // box occludes as it did (its coverage kept: setNodeMaterial): only its own bricks' light moved, and the
                // bricks that see them follow by their resume test (MATERIAL-SWAP-1 stage 4, ruling 4) - its box alone.
                // ITS BRICKS ARE FRESH (the B6 train's final read): their sensitivity measured the OLD material, so the
                // feedback's refusal of a brick that cannot move waits for their next pass (PRE: the box's fresh bit into
                // the brick's own state, FB_FRESH, cleared by that pass)
                const Ogre::Aabb act0 = e.kind == GiRegionKind::Edit ? editActivationBox(e.box) : e.box;
                if (!box.intersects(act0)) continue;
                all.merge(act0);
                anyFresh = anyFresh || e.kind == GiRegionKind::Material;
                if (act.numBoxes >= Ogre::PhotonFeedbackActivation::kMaxBoxes) { collapse = true; continue; }
                if (e.kind == GiRegionKind::Material) act.freshBoxes |= 1u << act.numBoxes;
                Ogre::uint32 *lo = act.lo[act.numBoxes], *hi = act.hi[act.numBoxes];
                for (int a = 0; a < 3; ++a) {
                    lo[a] = Ogre::uint32(std::min(dims, std::max(0, int(std::floor((act0.getMinimum()[a] - corner[a]) / brick)))));
                    hi[a] = Ogre::uint32(std::min(dims, std::max(0, int(std::ceil((act0.getMaximum()[a] - corner[a]) / brick)))));
                }
                ++act.numBoxes;
            }
            if (collapse) {   // more boxes than the pass holds: their union, one box (conservative: fresh if any member is)
                act.numBoxes = 1u;
                act.freshBoxes = anyFresh ? 1u : 0u;
                for (int a = 0; a < 3; ++a) {
                    act.lo[0][a] = Ogre::uint32(std::min(dims, std::max(0, int(std::floor((all.getMinimum()[a] - corner[a]) / brick)))));
                    act.hi[0][a] = Ogre::uint32(std::min(dims, std::max(0, int(std::ceil((all.getMaximum()[a] - corner[a]) / brick)))));
                }
            }
        }
        const bool activated = act.all || act.numBoxes > 0u || c.injectedFrame == frame;
        if (activated) c.fbActivatedFrame = frame;
        const bool owes = activated || outerRan || c.fbActivatedFrame > c.fbLastFrame || c.fbLastActive > 0u;
        if (!owes) continue;
        ran[i] = 1;
        outerRan = true;
    }
    // (a') THE SIDES' TLAS RAYS READ INWARD TOO (10-2b): a side's hit reads the finest cascade there - an INNER one inside
    //      its box - so an inner cascade that passes is a source of each outer cascade, which owes its accumulation (c)
    //      whatever its own bricks owe. Without it a fresh build's outer bricks stopped against inner values still rising
    //      and never resumed: gi.field_oracle_marks (3) came to rest with cascade 1's store 323840 codes off its rebuild
    //      (the outside of two sealed rooms lit by a step, 0 in the rebuild; room B, unchanged, 6 % off).
    {
        bool innerRan = false;
        for (size_t i = 0; i < n; ++i) {
            VctCascade &c = mVctCascades[i];
            if (!c.lighting || !c.built) continue;
            if (!ran[i] && innerRan) ran[i] = 1;
            innerRan = innerRan || ran[i] != 0;
        }
    }
    // (b) THE FRAME'S LISTS UNDER ITS COUNT (GiQualityFacts::lightWorkFrames: the chain's bricks over that many frames, a
    //     brick-pass each; FeedbackBudgetLaw.h): every running cascade takes its FLOOR, its own OLDEST active bricks (the
    //     age bins, fbAgeBin), and the POOL goes to the chain's oldest active bricks no floor took, wherever they are
    //     (MATERIAL-SWAP-1 stage 3: PhotonBrickFeedback_cs.glsl HIST's age histogram then SELECT, on the GPU - the host
    //     never knows a frame's active count); the rest is carried. THE JACOBI DOOR passes its every brick a
    //     frame: no budget under it (a reference).
    unsigned long long chainBricks = 0ull;
    for (const VctCascade &c : mVctCascades)
        if (c.lighting && c.built) {
            const unsigned long long b = (unsigned long long)((c.resolution + 7) / 8);
            chainBricks += b * b * b;
        }
    const unsigned shareFrames = std::max(1u, giQualityFacts(mGi.quality, mGiDriverStereo ? GiViewProfile::Vr
                                                                                      : GiViewProfile::Desktop)
                                                  .lightWorkFrames);
    namespace budgetlaw = jahshaka::engine::detail::budgetlaw;
    const Ogre::uint32 budget = mJacobiOn ? 0xFFFFFFFFu : budgetlaw::countOf(chainBricks, shareFrames);
    // THE FLOORS (GiQualityFacts::lightWorkFrames' law, PHOTON-7 stage 5's read A2): every cascade that runs selects
    // half its own share of the count, rounded up, whatever the others owe - an inner cascade under a sustained change
    // is passed every frame; the pool is the count less the floors
    unsigned long long floorsSum = 0ull;
    std::vector<Ogre::uint32> floorOf(n, 0u);
    for (size_t i = 0; i < n; ++i) {
        if (!ran[i] || mJacobiOn) continue;
        const unsigned long long b = (unsigned long long)((mVctCascades[i].resolution + 7) / 8);
        floorOf[i] = budgetlaw::floorOf(budget, b * b * b, chainBricks);
        floorsSum += floorOf[i];
    }
    const Ogre::uint32 pool = mJacobiOn ? budget : budgetlaw::poolOf(budget, floorsSum);
    Ogre::PhotonVoxelLighting *chain = mVctCascades.empty() ? nullptr : mVctCascades[0].lighting;
    // THE SIDES' GATHER SCRATCH at the ray tier (PHOTON-7 stage 10, 10-2b; PhotonVoxelLighting::ensureSideGather): a
    // cascade's pass lists at most its floor and the pool - the frame's count - and never more than its own bricks, so rows
    // for the smaller of the count and the largest cascade's bricks hold every list (the Jacobi door's unbudgeted pass: a
    // whole cascade). Before the selections: the buffer never changes between a frame's dispatches.
    if (chain && mScene.rayTracingResolved()) {
        unsigned long long largest = 0ull;
        for (const VctCascade &c : mVctCascades)
            if (c.lighting && c.built) {
                const unsigned long long b = (unsigned long long)((c.resolution + 7) / 8);
                largest = std::max(largest, b * b * b);
            }
        JAH_TRY {
            chain->ensureSideGather(Ogre::uint32(std::min<unsigned long long>(budget, largest)));
        } JAH_CATCH(mError, );
    }
    // (the test door gi.feedbackCarriedRoute: a brick its injection moved this frame is carried, never passed, and the
    // stopped bricks accumulate the carried section alone)
    const bool carriedRoute = mEngine && mEngine->armRegistry().value(ArmId::GiFeedbackCarriedRoute) >= 1.0;
    // THE ACTIVATIONS AND THE CHAIN'S HISTOGRAM, then THE SELECTIONS (every HIST before any SELECT: the pool's cut reads
    // the whole chain); a tie at the pool's cut bin goes to the cascades in this order, innermost first
    bool first = true;
    for (size_t i = 0; i < n; ++i) {
        if (!ran[i]) continue;
        mVctCascades[i].lighting->setLightFrame(frame);
        mVctCascades[i].lighting->setCarriedRouteDoor(carriedRoute);
        mVctCascades[i].lighting->feedbackActivate(acts[i], chain, first, pool, floorOf[i]);
        first = false;
    }
    first = true;
    for (size_t i = 0; i < n; ++i) {
        if (!ran[i]) continue;
        mVctCascades[i].lighting->feedbackSelect(chain, first, pool, floorOf[i]);
        first = false;
    }
    // (c) THE PASSES, outermost first (a pass reads the CURRENT totals: any order converges to the one fixed point)
    for (size_t i = n; i-- > 0;) {
        if (!ran[i]) continue;
        VctCascade &c = mVctCascades[i];
        mScene.applyCascadeEnvironment(c.lighting);   // the sky the pass's escapes read
        {
            monitor::CacheScope row(CacheKind::Gi, WorkReason::Light, (unsigned long long)i,
                                    kFeedbackRowNames[std::min(i, size_t(7))], mRoot->getRenderSystem());
            // AN AGGREGATE (PHOTON-7 stage 10, lab.monitor's nesting law): the pass's every dispatch through the Photon
            // door files its own row by its job's name - the bounce's injection, the copy-back, the anisotropic mips -
            // beside the sides' TLAS gather (voxel.sides), so the pass's own time is its barriers' alone
            row.markAggregate();
            // A WAITED PASS IS NO PASS (NO-RAY-CUT-1 stage 3: a waiting side keeps its last value): it moved nothing, so
            // the cascade is not run this frame - no accumulation from it, no POST (its zero move would stop its bricks)
            if (!c.lighting->feedbackRun()) { ran[i] = 0; continue; }
        }
        // (the pass ran: a force it carried is spent)
        c.fbForce = false;
        ++c.fbPasses;
    }
    for (size_t i = n; i-- > 0;) {
        if (!ran[i]) continue;
        VctCascade &c = mVctCascades[i];
        c.lighting->feedbackAccumulate(c.lighting);
        for (size_t s = i + 1; s < n; ++s)
            if (ran[s]) c.lighting->feedbackAccumulate(mVctCascades[s].lighting);
        for (size_t s = 0; s < i; ++s)   // (a'): the sides' TLAS hits read the inner cascades too
            if (ran[s]) c.lighting->feedbackAccumulate(mVctCascades[s].lighting);
    }
    // THE CARDS' INDIRECT (PHOTON-7 stage 5, 5-1): every cascade that moved this frame - a pass, an injection - adds its
    // bricks' moves into the resident cards' would-move, BEFORE the stop and resume rules clear the passed bits.
    accumulateCardIndirect(&ran);
    for (size_t i = n; i-- > 0;) {
        if (!ran[i]) continue;
        mVctCascades[i].lighting->feedbackEnd(frame);
    }
}

// THE CARDS' INDIRECT ACCUMULATION (PHOTON-7 stage 5, 5-1; SurfaceCache::accumulateIndirect): each cascade that ran a pass
// (`ran`, its passed bits and moves current) or was injected this frame (its injections' moves, the brick state's word 7)
// into every resident card's would-move - the finer cascade's box skipped inside each - then the frame's list read back.
void PhotonComponent::accumulateCardIndirect(const std::vector<char> *ran) {
    const bool field = mIfd && mIfdTotalProbes > 0u;
    if ((!mSurfaceCache && !field) || mVctCascades.empty()) return;
    const unsigned long long frame = giWriterFrame();
    // (the row only when a cascade moved: a frame with nothing to accumulate records no GI work)
    bool moved = false;
    for (size_t i = 0; i < mVctCascades.size() && !moved; ++i) {
        const VctCascade &c = mVctCascades[i];
        moved = c.lighting && c.built && ((ran && i < ran->size() && (*ran)[i]) || c.injectedFrame == frame);
    }
    if (!moved) {
        if (mSurfaceCache) mSurfaceCache->endIndirectFrame(frame);
        return;
    }
    monitor::CacheScope row(CacheKind::Gi, WorkReason::Light, 0, "cards.accumulate", mRoot->getRenderSystem());
    for (size_t i = 0; i < mVctCascades.size(); ++i) {
        VctCascade &c = mVctCascades[i];
        if (!c.lighting || !c.built) continue;
        const bool passed = ran && i < ran->size() && (*ran)[i];
        if (!passed && c.injectedFrame != frame) continue;
        unsigned dims[3];
        Ogre::UavBufferPacked *state = c.lighting->feedbackBrickState(dims);
        if (!state) continue;
        const Ogre::Aabb box(c.centre, Ogre::Vector3(c.halfSize));
        Ogre::Aabb finer;
        const bool hasFiner = i > 0 && mVctCascades[i - 1].lighting && mVctCascades[i - 1].built;
        if (hasFiner) finer = Ogre::Aabb(mVctCascades[i - 1].centre, Ogre::Vector3(mVctCascades[i - 1].halfSize));
        if (mSurfaceCache)
            mSurfaceCache->accumulateIndirect(state, dims, box.getMinimum(), 8.0f * c.cell(), hasFiner ? &finer : nullptr,
                                              frame);
        // ...AND THE FIELD'S PROBES (PHOTON-7 stage 5, 5-4): the same moves, the probes as the receivers - a probe's ray
        // reads this cascade inside the finer box from the finer cascade's WORLD SHELL'S END on (D_(i-1) = the sum of
        // eight cells of every cascade up to i - 1, jah_voxel_march.glsl; stage 5's read W1)
        if (field) {
            const Ogre::Vector3 lo = finer.getMinimum(), hi = finer.getMaximum();
            float finerShellEnd = 0.0f;
            for (size_t k = 0; k < i; ++k) finerShellEnd += 8.0f * mVctCascades[k].cell();
            JAH_TRY {
                mIfd->accumulateMoves(state, dims, box.getMinimum(), 8.0f * c.cell(), hasFiner ? &lo : nullptr,
                                      hasFiner ? &hi : nullptr, finerShellEnd, frame);
            } JAH_CATCH(mError, );
        }
    }
    if (mSurfaceCache) mSurfaceCache->endIndirectFrame(frame);
    if (field) {
        JAH_TRY { mIfd->endMarkFrame(frame); } JAH_CATCH(mError, );
    }
}

// THE FEEDBACK'S READINGS THAT LANDED (never waited on): each cascade's newest count of its bricks still active, its
// books - and the chain's REST: the frame the feedback stops owing work, the chain's radiance has finished moving, so
// the field re-integrates from it once (as it did after the settle it replaces) and the lighting serial moves once.
void PhotonComponent::harvestFeedback() {
    for (VctCascade &c : mVctCascades) {
        if (!c.lighting) continue;
        Ogre::PhotonFeedbackReading r;
        while (c.lighting->takeFeedbackReading(r, giWriterFrame())) {
            c.fbLastFrame = std::max(c.fbLastFrame, (unsigned long long)r.frame);
            c.fbLastActive = r.activeAfter;
            c.fbLastOnPrior = r.onPrior;
            c.fbBricksRan += r.ran;
            c.fbStops += r.stops;
            c.fbResumes += r.resumes;
            c.fbSaturated += r.saturated;
            c.fbCarried += r.carried;
            c.fbRefused += r.refused;
            c.fbBandPrior = r.bandPrior;   // (the device's max since the whole build: the latest reading is the band's r)
            if (r.regionPasses) {   // (the passes the frame's region rebuilds took before their convergence stopped them)
                c.regionBouncePasses += r.regionPasses;
                c.regionBounceLast = r.regionPasses;
            }
            ++c.fbReadings;
        }
    }
    // (the chain's rest is counted; the field re-integrates nothing at it - its marks took every move as it came:
    // PHOTON-7 stage 5, 5-4, the rest's whole re-integration deleted with gi.hold_after_stop's frame-9 wave)
    // (THE MOVERS' EPISODE EXEMPTION is DELETED, PHOTON-7 stage 8B B1's CRUD: it kept a movers-only episode out of the
    // rest count and chainWorkOwed so a mover frame moved no VIEW-WIDE rest; the gather's rest is per cell now, and a
    // mover's store change reaches the cells it changes through the brick mask - the count is the feedback's again.)
    const bool owed = stillFeedbackOwed();
    if (mGiFeedbackOwedLast && !owed) ++mGiFeedbackRests;
    mGiFeedbackOwedLast = owed;
}

// The FAILED-BUILD path: nothing is bound yet (mVctVoxelizer/mVctLighting are
// assigned only once the whole chain is up), so cascade 0's objects are owned
// here too and every one of them must go — lighting before voxeliser, as
// always. Returns 0 so it can be the value of a JAH_CATCH.
size_t PhotonComponent::abandonCascadeChain() {
    ++mGiPlacementSerial;
    releaseScrollScratches();
    for (size_t i = mVctCascades.size(); i--; ) {
        delete mVctCascades[i].lighting;  mVctCascades[i].lighting = nullptr;
        delete mVctCascades[i].voxelizer; mVctCascades[i].voxelizer = nullptr;
    }
    mVctCascades.clear();       // each cascade's feed goes with it
    return 0;
}

void PhotonComponent::teardownExtraCascades() {
    ++mGiPlacementSerial;
    // Cascades 1..N-1 only: [0] is mVctVoxelizer/mVctLighting and belongs to
    // teardownVct, which deletes it in the order the arm requires (lighting
    // before voxeliser, both after the HlmsPbs unbind). The head's
    // `mExtraCascades` is a vector of raw pointers it does not own, so the
    // order between the head and the extras does not matter — but the extras
    // must still die lighting-first, for the same reason the head does.
    for (size_t i = mVctCascades.size(); i-- > 1u; ) {
        delete mVctCascades[i].lighting;  mVctCascades[i].lighting = nullptr;
        delete mVctCascades[i].voxelizer; mVctCascades[i].voxelizer = nullptr;
    }
    mVctCascades.clear();
}

// THE PLACEMENT'S FIVE PHASES, FILED AS CACHE ROWS (OPEN_COVER_SPEC A(4)).
// `CacheKind::Probe / "placement"` used to carry a unit count and ms -1 — "the
// time is already inside the pass records" — which is true of a probe CAPTURE
// that a compositor pass renders and false of everything else this call does:
// the scout, upstream's placement fit, the keep/drop readback and the grid's
// re-create at the real resolution are UI-thread work no pass record can see.
// Measured on Grand Showroom 2 they are the largest single item in the whole
// arm, so they get rows with real milliseconds and the capture keeps its -1.
static void notePlacementPhases(double msScout, double msPlace, double msDrop,
                                double msRecreate, double msCapture,
                                unsigned candidates, unsigned kept)
{
    if (!monitor::live()) return;
    monitor::noteCacheWork(CacheKind::Probe, WorkReason::Build, 0, "placement.scout",
                           1u, float(msScout));
    monitor::noteCacheWork(CacheKind::Probe, WorkReason::Build, 0, "placement.fit",
                           candidates, float(msPlace));
    monitor::noteCacheWork(CacheKind::Probe, WorkReason::Build, 0, "placement.keepDrop",
                           candidates, float(msDrop));
    if (msRecreate > 0.0)
        monitor::noteCacheWork(CacheKind::Probe, WorkReason::Build, 0, "placement.recreate",
                               kept, float(msRecreate));
    if (msCapture > 0.0)
        monitor::noteCacheWork(CacheKind::Probe, WorkReason::Build, 0, "placement.capture",
                               kept, float(msCapture));
}

// THE PROBE GRID, GONE — out of this scene's binding (and off any host the last
// pass left it on), then deleted, with every reading that described it put back
// to "none".
//
// TWO CALLERS, and the second is why it is a function (fix round item 2): the
// "every candidate photographed nothing" path, which always had this code, and
// `restartStagedProbeBuild`, where a grid that `buildPccFit` CREATED and
// `buildPccFinish` never bound would otherwise be orphaned — still registered
// with Root and the CompositorManager2 as a listener by its own `setEnabled`,
// still holding three 32 px textures, reported by `giStatus().probeCount` with
// `pccBound` false, and re-captured at 32 px by the budget every frame once
// something marked it stale.
void PhotonComponent::destroyProbeGrid() {
    if (!mPcc) return;
    forgetGiArms(mRoot->getHlmsManager(), nullptr, nullptr, mPcc);
    if (mScene.unbindGiPcc(mPcc)) {
        // This scene's datablocks may take their own sky cube back now.
        mScene.applyReflectionToAll();
    }
    delete mPcc; mPcc = nullptr;
    mProbeSlots.clear();
    mProbeUpdatesPerFrame = 0;
    mPccCaptureSize = 0;
    mPccHdr = mPccShadowed = false;
}

// THE PROBE GRID, WHOLE — the three stages back to back, which is the order and
// the code the single function always ran. Every caller but the streaming flush
// (OPEN_COVER_SPEC §2 A) uses this, so a complete frame builds the grid exactly
// as it did before the split.
void PhotonComponent::buildPcc(const Ogre::Aabb &litVolume) {
    buildPccScout(litVolume);
    if (!mPccStageOk) return;
    buildPccFit();
    buildPccFinish();
}

// Milliseconds since the last phase split, and restarts the clock. A member
// rather than a lambda because the three stages run in three different frames
// when the build is staged.
double PhotonComponent::pccPhaseSplit() {
    const auto now = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(now - mPccPhaseClock).count();
    mPccPhaseClock = now;
    return ms;
}

// STAGE 1 OF THE PROBE GRID: WHERE IT GOES (OPEN_COVER_SPEC §2 A). One
// photograph of the space from the middle of the scene's own box, and the
// knobs the other two stages read. 69-84 ms measured. Leaves mPccStageOk
// false when the grid cannot be built at all — this stage's only refusal.
void PhotonComponent::buildPccScout(const Ogre::Aabb &litVolume) {
    mPccStageOk = false;
    ++mProbePlacements;
    mGiStagedVolume = litVolume;
    for (double &v : mPccPhaseMs) v = 0.0;
    // BY VALUE, and it has to be: the caller passes `mGiProbeRegion` itself and
    // this function assigns that member below, so a reference would alias — the
    // volume every measurement here is relative to would silently become the
    // answer halfway through (it did: every probe of a pinned room read as
    // having seen nothing, because its span was divided by the region instead
    // of by the volume).
    const Ogre::Aabb aabb = litVolume;
    // THE PLACEMENT'S PHASES, TIMED (OPEN_COVER_SPEC A(4); lane OPEN-COVER-2a).
    // `probe placement` reported ONE number and the bundle reported -1, so the
    // 770 ms this call costs on Grand Showroom 2 could not be attributed to any
    // of its five phases. Each is a monitor CacheScope of its own — the same
    // instrument the cascades already carry — so a capture names the phase.
    mPccPhaseClock = std::chrono::steady_clock::now();
    // The probe GRID is (re)placed here: every probe workspace in the scene is
    // destroyed and rebuilt, which is why the monitor re-syncs its listeners
    // every frame rather than once.
    if (monitor::live())
        monitor::noteEvent(MonitorEventKind::ProbeGridBuild, monitor::reasonOf(mLastStaleReason),
                           "gi.probeGrid");
    Ogre::CompositorManager2 *cm = mRoot->getCompositorManager2();
    mPccHdr = mPccShadowed = false;
    mPccCaptureSize = 0;
    mProbesDropped = 0;
    mProbesOverBudget = 0;

    // The slots name probes that are about to be (re)created; the first
    // updateProbeBudget after the build re-sizes and re-fills them.
    mProbeSlots.clear();
    mProbeUpdatesPerFrame = 0;
    // Our own probe workspace (media/Hlms/Jahshaka/JahshakaPcc.compositor):
    // per-face scene render + PCC depth compression + IBL specular mips — the
    // sample's LocalCubemapsProbeWorkspace, with the sample's shadow node behind
    // a quality gate (P3b) rather than always-on.
    if (!cm->hasWorkspaceDefinition("JahshakaPccProbeWorkspace")) {
        Ogre::LogManager::getSingleton().logMessage(
            "Jahshaka GI: PCC probe workspace missing; hybrid renders as plain VCT");
        return;
    }
    // SHADOWED CAPTURES (REFLECTIONS_ADOPTION_SPEC.md P3b). Two ways this can be
    // asked for and refused, and neither may take the hybrid down with it: the
    // shadowed workspace definition could be missing (an old staged media tree),
    // and the shadow NODE definition could be missing (a headless engine never
    // builds it — OgreEngine::createShadowNode runs only on the pixels path).
    // Ogre resolves the pass's shadow node at workspace instantiation and THROWS
    // when it is absent, so both are checked here, before the instantiation, and
    // the answer is recorded for giStatus rather than logged and forgotten.
    //
    // The node the shadowed workspace names is the PROBE node (OgreView::
    // kProbeShadowNodeName — the main layout at a quarter of the resolution,
    // four focused maps at most, an R/2 scratch cube), NOT the view's: Ogre
    // instantiates a shadow node per workspace and this workspace is
    // instantiated once per probe, which at the full atlas cost 80 MB per
    // probe (the numbers are at the constant's declaration).
    const bool wantShadows =
        resolveToggle(mGi.probeShadows, giQualityFacts(mGi.quality).probeShadowsDefault);
    mPccWorkspaceName = "JahshakaPccProbeWorkspace";
    if (wantShadows) {
        if (cm->hasWorkspaceDefinition("JahshakaPccProbeWorkspaceShadows") &&
            cm->hasShadowNodeDefinition(OgreView::kProbeShadowNodeName)) {
            mPccWorkspaceName = "JahshakaPccProbeWorkspaceShadows";
            mPccShadowed = true;
        } else {
            Ogre::LogManager::getSingleton().logMessage(
                "Jahshaka GI: shadowed probe captures requested but no shadow node is "
                "defined; capturing unshadowed");
        }
    }
    if (!mGiCamera) mGiCamera = mSceneMgr->createCamera(processUniqueName("giPccCamera"));
    mGiCamera->setPosition(aabb.mCenter);

    const auto clampProbes = [](int n) { return Ogre::uint32(std::min(std::max(n, 1), 8)); };
    mPccNumProbes[0] = clampProbes(mGi.pccProbesX);
    mPccNumProbes[1] = clampProbes(mGi.pccProbesY);
    mPccNumProbes[2] = clampProbes(mGi.pccProbesZ);

    // ---- WHERE THE PROBES LIVE: ONE PHOTOGRAPH (lane R5-ROOM, 2026-09-15) --
    //
    // The probes are about to be spread through a box, and WHICH box decides
    // the picture. `aabb` is the scene's fitted LIT VOLUME — the content's union
    // plus a voxel of margin — and that is a box around the GEOMETRY, not
    // around the space inside it. The two differ by a lot in ordinary scenes,
    // because a room's floor and ceiling slabs overhang its walls and every
    // scene stands on a ground. Handing the volume to the placement is
    // measurably wrong, twice over:
    //   * gi.probe_inputs' room — an 8 x 5 x 8 interior on a 17.6 m floor, so
    //     the volume is +-9.07 — puts all four probes of a 2x1x2 grid at +-4.54,
    //     i.e. INSIDE the wall slabs, each photographing the inside of a wall.
    //     No probe's fitted shape then covers the middle of the room and the
    //     mirror there renders BLACK (measured: r 0.004 against 1.000).
    //   * gi.pcc_bounds' columned room renders 467 of its 1344 metal pixels as
    //     hard black holes with the region at the volume (+-8.66), 467 at 0.96x
    //     of it and ZERO at 0.924x — i.e. at the +-8.0 interior. Eight per cent
    //     of slack brings back the artifact clampProbeShapesToRegion documents.
    //
    // THE RULE THAT USED TO COMPUTE THE TIGHT BOX HERE is deleted, not patched:
    // it measured the scene for a ROOM — facing slabs, covering faces, an
    // enclosed-axis count — and no lighting decision may do that any more
    // (PHOTON_SPEC §13, owner+lead joint decision 2026-09-14). So the space is
    // PHOTOGRAPHED instead, by ONE probe at the centre of the scene's own box,
    // captured once at 32 px: its six averaged depth values are exactly "how
    // far is the nearest surface in each direction", `PccPerPixelGridPlacement`
    // fits its shape from them, and that shape — clamped into the volume — is
    // where the grid goes. It reads no wall, counts no axis, and knows nothing
    // about rooms; a room translated across the world measures identically
    // (gi.probe_open cases 7 and 8).
    //
    // TWO THINGS ABOUT THE READING, both measured rather than assumed:
    //
    // 1. IT IS TAKEN AS SYMMETRIC ABOUT THE VIEWPOINT — the FURTHER of the two
    //    readings on each axis sets both faces. A single viewpoint is truncated
    //    by whatever stands in front of it, and taking its raw box reproduced
    //    defect A1 exactly (the Mirror Room's free-standing panel: the region
    //    stopped at the panel's face, the parallax boxes lost the room and the
    //    mirror went black — measured on gi.pcc_bounds' A1 case and on the
    //    partitioned hall of gi.probe_open case 10, whose whole -X half was
    //    lost). The near side of a photograph can only be wrong SHORT — an
    //    occluder — while the far side saw past it, so the far reading is the
    //    one that bounds the space. It cannot over-reach: the volume clamps it.
    //
    // 2. A GRID OF VIEWPOINTS IS NOT BETTER, it is worse, and three ways of
    //    combining one were built and measured before this was written. Each
    //    probe's reading is LOCAL to it, so they cannot be pooled into a
    //    boundary: the UNION of 27 scout boxes is dragged out by the viewpoints
    //    standing outside the space (that same room read +-7.30 instead of
    //    +-3.80, because a probe on the floor's overhang sees floor in the lower
    //    half of every horizontal face); the MINIMUM is dragged across the scene
    //    by the ones beyond the far wall (their "+X boundary" sits behind the
    //    opposite wall); and the MEDIAN mixes readings that are not of the same
    //    boundary at all (measured: a -X median of +2.02 for a room spanning
    //    +-3.8). One viewpoint, from the middle, is the honest reading.
    //
    // The cost is six 32 px renders — the fit consumes ONE 1x1 AVERAGED TEXEL
    // per face, so resolution buys nothing above that — measured at 5-10 ms on
    // this box against 20-150 ms for the real placement, and paid for several
    // times over by the closing re-capture the placement no longer does (see
    // buildEnd below). A centre that opens inside something, or a scene with
    // nothing near it, gives a degenerate or unchanged box and the volume is
    // kept, which is the honest answer in both cases.
    Ogre::Aabb region = aabb;
    {
        Ogre::ParallaxCorrectedCubemapAuto scoutPcc(
            Ogre::Id::generateNewId<Ogre::ParallaxCorrectedCubemapAuto>(), mRoot, mSceneMgr,
            cm->getWorkspaceDefinition("JahshakaPccProbeWorkspace"));
        Ogre::PccPerPixelGridPlacement scout;
        scout.setParallaxCorrectedCubemapAuto(&scoutPcc);
        PlacementNote placementNote(*this, &scoutPcc);   // the guard over the Scout's own PCC (decision 16.3)
        Ogre::uint32 one[3] = { 1u, 1u, 1u };
        scout.setNumProbes(one);
        scout.setFullRegion(aabb);
        scout.setOverlap(Ogre::Vector3::UNIT_SCALE);
        scout.setSnapDeviationError(Ogre::Vector3::ZERO);
        scout.setSnapSides(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO);
        const float scoutDiag = aabb.getSize().length();
        scout.buildStart(kProbeScoutResolution, mGiCamera, Ogre::PFG_RGBA8_UNORM_SRGB,
                         std::max(0.02f, scoutDiag * 0.001f), std::max(1.0f, scoutDiag * 2.0f));
        scout.buildEnd(false);
        if (!scoutPcc.getProbes().empty()) {
            const Ogre::Aabb saw = scoutPcc.getProbes()[0]->getProbeShape();
            const Ogre::Vector3 c = aabb.mCenter;
            Ogre::Vector3 mn = saw.getMinimum(), mx = saw.getMaximum();
            // Symmetric about the viewpoint, per axis — point 1 above.
            for (size_t ax = 0; ax < 3u; ++ax) {
                const float h = std::max(c[ax] - mn[ax], mx[ax] - c[ax]);
                mn[ax] = c[ax] - h; mx[ax] = c[ax] + h;
            }
            mn.makeCeil(aabb.getMinimum());
            mx.makeFloor(aabb.getMaximum());
            const Ogre::Vector3 size = mx - mn, whole = aabb.getSize();
            bool usable = true;
            for (size_t ax = 0; ax < 3u; ++ax)
                if (!(size[ax] > 0.05f * std::max(whole[ax], 1e-4f))) usable = false;
            if (usable) region = Ogre::Aabb::newFromExtents(mn, mx);
        }
        scoutPcc.destroyAllProbes();
    }
    mPccPhaseMs[0] = pccPhaseSplit();
    mGiProbeRegion = region;
    mGiCamera->setPosition(region.mCenter);
    // Quality -> probe face resolution (the probe render + memory knob), and
    // the per-scene override that now sits beside it in the World panel
    // (owner, 2026-09-13 Q4: "yes halve it but add it to the world settings").
    //
    // HIGH WAS 512, WAS HALVED TO 256 ON 2026-09-13, AND IS 512 AGAIN (owner,
    // 2026-09-15, ledger §324, after the rig measured both ends of the trade on
    // the Mirror Room's chrome sphere). A probe costs 6 faces x size^2 x mips,
    // so the size is the grid's biggest memory lever: at High/HDR one probe is
    // 4.0 MiB at 256 and 16.0 MiB at 512 (REFLECTION_PROBE_AUDIT §4.2's table).
    // What the halving lost was NOT only "detail the specular mip chain blurs
    // away": mip 0 is what a near-mirror reads, and a chrome sphere in a room
    // reads it over most of its disc. The rig's measurement of the restore, on
    // that sphere: +85 % strong reflection edges for +152 MB of VRAM and
    // +2.5 ms of still-frame GPU (spikes/smoke-2026-09-15/reportB). 1024 was
    // measured too and refused: +131 % for +1.3 GB and 12.5 ms.
    //
    // WHY IT LIVES HERE AND NOT IN STUDIO'S TIER TABLE (lane SSR-2): the tier
    // table's probeSize column is 0 = "follow this dial" in every row, and a
    // scene stores the RESOLVED value it was given. Writing 512 into the High
    // and Epic rows instead would move only scenes authored after the change —
    // every document already saved carries 0, would keep rendering at 256, and
    // would additionally read as "Custom" in the World panel because its 0 no
    // longer matches the tier's 512 (worldmodes::photonDeviations). The dial is
    // the one place that reaches every scene at once, and it is where Low's 128
    // and Medium's 256 already live.
    //
    // High AND Epic share the 512 row (giQualityFacts), which is exactly the
    // pair the decision names.
    //
    // 0 = follow the dial; anything else is the author's, clamped to a sane
    // power of two because Ogre sizes the IBL mip chain from it.
    // From the ONE tier table (`giQualityFacts`), like the cascade chain and
    // the voxel resolution: 128 at Low, 256 at Medium, 512 at High and Epic.
    Ogre::uint32 probeRes = giQualityFacts(mGi.quality).probeFaceSize;
    if (mGi.probeCaptureSize > 0) {
        unsigned want = unsigned(std::min(std::max(mGi.probeCaptureSize, 64), 1024));
        unsigned pot = 64u;
        while ((pot << 1u) <= want) pot <<= 1u;
        probeRes = pot;
    }
    // The REQUEST. What the grid ends up with is read off the bind texture
    // after it is built (below) — the two are the same number and this line is
    // the provisional one, so a failure to build reports 0 rather than a size
    // nothing has.
    mPccCaptureSize = 0;
    // HDR PROBES (P3a). The main chain renders PFG_RGBA16_FLOAT (OgreChain.cpp),
    // so an LDR probe target clamps every value above 1.0 at CAPTURE time — i.e.
    // before the IBL convolution spreads a highlight across the mip chain, which
    // is exactly the moment the extra range is worth having. Everything
    // downstream is format-generic: the DepthCompressor writes its packed depth
    // into alpha (never sRGB-encoded either way, and more precise as float), and
    // buildEnd reads it back through TextureBox::getColourAt with the bind
    // texture's own format. The cost is 2x the probe VRAM, hence the High gate.
    mPccHdr = resolveToggle(mGi.probeHdr, giQualityFacts(mGi.quality).probeHdrDefault);
    mPccProbeFormat = mPccHdr ? Ogre::PFG_RGBA16_FLOAT : Ogre::PFG_RGBA8_UNORM_SRGB;
    const float diag = region.getSize().length();
    // ...REMEMBERED, because a shadow-atlas rebuild re-creates the probe
    // workspaces (and so their cameras) without re-placing the grid (G2).
    mProbeCamNear = std::max(0.02f, diag * 0.001f);
    mProbeCamFar  = std::max(1.0f, diag * 2.0f);
    mPccProbeRes = probeRes;
    mPccStageOk = true;
}

// STAGE 2 OF THE PROBE GRID: THE PLACEMENT AND THE JUDGEMENT. Upstream's
// PccPerPixelGridPlacement over every candidate at the scout resolution, then
// the per-probe keep/drop. 186-316 ms measured, the largest single stage.
void PhotonComponent::buildPccFit() {
    PlacementNote placementNote(*this, nullptr);   // the guard (gi.pccPlacementLights): the Fit's buildStart update
    if (!mPccStageOk) return;
    Ogre::CompositorManager2 *cm = mRoot->getCompositorManager2();
    const Ogre::Aabb aabb = mGiStagedVolume;
    const Ogre::Aabb region = mGiProbeRegion;
    mPccPhaseClock = std::chrono::steady_clock::now();

    mPcc = new Ogre::ParallaxCorrectedCubemapAuto(
        Ogre::Id::generateNewId<Ogre::ParallaxCorrectedCubemapAuto>(),
        mRoot, mSceneMgr, cm->getWorkspaceDefinition(mPccWorkspaceName.c_str()));
    // THE ENGINE COLLECTS THIS PCC'S DIRTY PROBES (U4 decision 14.3): once a frame after its probe budget, in the
    // frame's `engine.plan` (OgreScene::collectDirtyProbes) — Ogre's frameStarted collection would run before the
    // budget dirtied the frame's probes.
    mPcc->setCollectsExternally(true);

    Ogre::PccPerPixelGridPlacement placement;
    placement.setParallaxCorrectedCubemapAuto(mPcc);
    placement.setNumProbes(mPccNumProbes);
    placement.setFullRegion(region);
    // PLACEMENT KNOBS (P3c). All three were previously left at the pin's ctor
    // defaults — overlap 1.5 by inheritance rather than by choice, and the snap
    // tolerances never touched at all. They are now OURS and set explicitly, so
    // an upstream default change shows up as a diff instead of as moved probes.
    // The overlap default is 1.25 (upstream's own sample's value): fewer probe
    // volumes over each point, which is cheaper on the Forward+ cubemap slots.
    // Its old workaround value is worth naming — before fork 4d5fbef16 (was 0017), MORE
    // overlapping probes meant a DARKER reflection (the count division), so a
    // large overlap was quietly paying for itself in the wrong currency. With
    // 0017 the choice is purely about blend smoothness.
    placement.setOverlap(Ogre::Vector3(std::max(0.01f, mGi.probeOverlap)));
    placement.setSnapDeviationError(Ogre::Vector3(std::max(0.0f, mGi.probeSnapDeviation)));
    placement.setSnapSides(Ogre::Vector3(std::max(0.0f, mGi.probeSnapSidesMin)),
                           Ogre::Vector3(std::max(0.0f, mGi.probeSnapSidesMax)));

    const auto tPlace = std::chrono::steady_clock::now();
    // THE PLACEMENT RUNS AT THE SCOUT'S RESOLUTION (lane SKY-FALLBACK-1; the
    // debt R5-ROOM recorded). Everything buildStart/buildEnd consume is ONE
    // 1x1 AVERAGED TEXEL per cube face — the fit's six reaches and fork 618d95cca (was 0047)'s
    // six ratios are read from the smallest mip — so a placement capture at the
    // real probe resolution renders 256 or 512 px faces to average them down to
    // one texel each, for every CANDIDATE, including the ones about to be
    // dropped. In an open scene that is every probe but a handful. The scout a
    // few lines above has run at 32 px since R5-ROOM for exactly this reason
    // and its box agrees with the full-resolution one; this is the same
    // argument applied to the placement itself.
    //
    // AND THE GRID IS RE-CREATED BELOW AT THE REAL RESOLUTION, which is NOT
    // optional: `buildStart` calls `setEnabled(true, resolution, resolution,
    // maxNumProbes, format)` and that creates mRenderTarget, mIblTarget AND
    // mBindTexture — the cube array the SHADER samples — at whatever resolution
    // it was handed. Placing at 32 px and stopping there leaves every reflection
    // in the scene at 32 px, at every tier, silently. The re-create is also what
    // frees the array slices a dropped probe was holding: `destroyProbe` deletes
    // the object, but the array was sized at `getMaxNumProbes()` here, so the
    // dropped candidates' slices stayed allocated for the life of the grid.
    placement.buildStart(kProbeScoutResolution, mGiCamera, mPccProbeFormat,
                         mProbeCamNear, mProbeCamFar);
    // buildEnd's CLOSING RE-CAPTURE IS DEFERRED, not skipped (fork 618d95cca (was 0047)'s flag;
    // second read, 2026-09-15). Upstream ends the fit by re-rendering every
    // probe, and that render is NOT redundant: `processProbeDepth` re-publishes
    // each probe through `CubemapProbe::set`, which raises mDirty
    // unconditionally, and the packed depth in a probe's alpha was encoded
    // against the FULL REGION while the shader decodes it against the probe's
    // FITTED SHAPE (Cubemap_piece_all.any) — so the closing capture is exactly
    // the re-encode, and without it the Auto would also collect every
    // still-dirty probe in frameStarted and render ALL of them, unbudgeted, in
    // the next frame. What IS wasted is doing it before the probes this build
    // is about to throw away have been thrown away, and before their shapes
    // have been clamped. So it happens below instead, over the survivors, once.
    placement.buildEnd(false);   // reads probe depth back and re-fits probe shapes
    mPccPhaseMs[1] = pccPhaseSplit();
    // ---- WHICH OF THESE PROBES IS WORTH BUILDING (lane R5-ROOM; PHOTON-5) --
    //
    // The unit is the PROBE, and the instrument is the probe itself: no
    // lighting decision may test for a room, an enclosure, a wall or an axis
    // count (PHOTON_SPEC §13, owner+lead joint decision 2026-09-14). The
    // placement has just read one averaged depth value per cube face and the
    // fork hands those six numbers back (kProbeDepthSaturation's note). The
    // KEEP is the count of faces under the ceiling (kProbeFacesOfGeometry);
    // the RANK the budget below needs is the box the six measure: on each axis
    // it reaches
    //     (H - cam) * ratio(+face) + (H + cam) * ratio(-face)
    // with H the region's half size and cam the probe's camera in the region's
    // frame, and the three over the extents of THE VOLUME THE RENDERER LIT,
    // multiplied, are its volume ratio — the smaller, the more of the world
    // near it the probe photographed.
    //
    // It is per probe, positionless, scale-free, and costs no capture of its
    // own: the measurement is a by-product of the placement that already ran.
    // It is read BEFORE `clampProbeShapesToRegion`, and that ordering is the
    // whole measurement — the A2 clamp pins an unshrunk box back to exactly the
    // region, and upstream's padding and its two snaps do the same for anything
    // near it, so the fitted SHAPE cannot tell "saw a wall just inside the
    // region" from "saw nothing and was snapped back to it". The ratios can.
    {
        const Ogre::FastArray<float> &ratios = placement.getProbeDepthRatios();
        const Ogre::CubemapProbeVec &built = mPcc->getProbes();
        const Ogre::Vector3 H = region.mHalfSize, W = aabb.getSize();
        std::vector<Ogre::CubemapProbe *> drop;
        // The survivors with their volume ratio: the budget below keeps the ones
        // that saw the MOST (the smallest ratio) when they cannot all fit.
        std::vector<std::pair<float, Ogre::CubemapProbe *>> keptBy;
        for (size_t i = 0; i < built.size(); ++i) {
            if ((i + 1u) * 6u > ratios.size()) break;      // no reading: keep it
            const float *r = &ratios[i * 6u];
            const Ogre::Vector3 cam = built[i]->getProbeCameraPos() - region.mCenter;
            float spanVol = 1.0f;
            float span[3];
            for (size_t ax = 0; ax < 3u; ++ax) {
                // CubemapSide order is PX, NX, PY, NY, PZ, NZ — the positive
                // face of axis `ax` is 2*ax, the negative 2*ax+1.
                const float reach = (H[ax] - cam[ax]) * r[ax * 2u] +
                                    (H[ax] + cam[ax]) * r[ax * 2u + 1u];
                span[ax] = reach / std::max(W[ax], 1e-6f);
                spanVol *= span[ax];
            }
            // THE KEEP: geometry in at least two directions.
            int facesOfGeometry = 0;
            for (size_t f = 0; f < 6u; ++f)
                if (r[f] < kProbeDepthSaturation) ++facesOfGeometry;
            const bool keep = facesOfGeometry >= kProbeFacesOfGeometry;
            if (!keep) drop.push_back(built[i]);
            else       keptBy.push_back({ spanVol, built[i] });
        }
        mProbesDropped = int(drop.size());
        // THE VRAM BUDGET (PCC-BUDGET-1). The WHOLE grid — array, shadow targets,
        // cubes — must fit the tier's budget (GiQualityFacts::probeGridBudgetBytes),
        // so the count is DERIVED from it at this grid's face size, format and
        // shadowing (giProbeGridBudgetCount). A scene whose placement keeps more
        // keeps the probes whose faces measured the smallest box (the volume ratio)
        // and the rest are cut here, before stage 3 sizes the array — with a log
        // line, not a toast: nothing a user can fix, a budget the tier states.
        mProbesOverBudget = 0;
        {
            const GiQualityFacts facts = giQualityFacts(mGi.quality);
            const unsigned cap = giProbeGridBudgetCount(facts.probeGridBudgetBytes, mPccProbeRes,
                                                        mPccHdr, probeShadowBytes());
            if (keptBy.size() > cap) {
                std::stable_sort(keptBy.begin(), keptBy.end(),
                                 [](const std::pair<float, Ogre::CubemapProbe *> &a,
                                    const std::pair<float, Ogre::CubemapProbe *> &b) {
                                     return a.first < b.first;
                                 });
                for (size_t i = cap; i < keptBy.size(); ++i) drop.push_back(keptBy[i].second);
                mProbesOverBudget = int(keptBy.size() - cap);
                Ogre::LogManager::getSingleton().logMessage(
                    "Jahshaka GI: the probe grid's VRAM budget (" +
                    std::to_string(facts.probeGridBudgetBytes >> 20) + " MiB at " +
                    std::to_string(mPccProbeRes) + " px" + (mPccHdr ? " HDR" : "") +
                    (mPccShadowed ? ", shadowed" : "") + ") holds " + std::to_string(cap) +
                    " probes: " + std::to_string(mProbesOverBudget) + " of " +
                    std::to_string(keptBy.size()) +
                    " that photographed geometry in two directions were cut, ranked by the box "
                    "their faces measured (the largest first)");
            }
        }
        for (Ogre::CubemapProbe *p : drop) mPcc->destroyProbe(p);
        if (mPcc->getProbes().empty()) {
            // NOTHING TO PHOTOGRAPH. No grid, and the sky cubemap goes back onto
            // every datablock — `reflectionTexFor` hands it back the moment no
            // grid is bound (OgreMaterials.cpp), and the caller runs
            // applyReflectionToAll right after this. Cheaper and sharper than a
            // grid of photographs of the sky, which is the owner's rule
            // (2026-09-13 Q3) measured per probe instead of per scene.
            Ogre::LogManager::getSingleton().logMessage(
                "Jahshaka GI: no probe grid — all " + std::to_string(mProbesDropped) +
                " probes photographed geometry in fewer than two directions, so reflections "
                "come from the sky and cone tracing");
            mPccPhaseMs[2] = pccPhaseSplit();
            notePlacementPhases(mPccPhaseMs[0], mPccPhaseMs[1], mPccPhaseMs[2], 0.0, 0.0,
                                unsigned(mProbesDropped), 0u);
            destroyProbeGrid();
            return;
        }
        if (mProbesDropped)
            Ogre::LogManager::getSingleton().logMessage(
                "Jahshaka GI: " + std::to_string(mProbesDropped) + " of " +
                std::to_string(mProbesDropped + int(mPcc->getProbes().size())) +
                " probes saw nothing inside the lit volume and were dropped");
    }
    // THE SURVIVORS ARE QUIET UNTIL STAGE 3 BINDS THEM (fix round item 3).
    //
    // `buildEnd` re-publishes every probe through `CubemapProbe::set`, which
    // raises `mDirty` unconditionally, and a probe is born with upstream's
    // `mNumIterations` of 8. When the three stages ran back to back that state
    // lived for microseconds; STAGED, it survives to the end of the frame, and
    // `ParallaxCorrectedCubemapAuto::frameStarted` then collects every dirty
    // probe and renders all of them — 32 probes x 6 faces of full scene passes
    // — at the SCOUT's 32 px, for a grid that stage 3 is about to re-create at
    // the tier's size and capture properly. Pure waste, inside the "fit"
    // number.
    //
    // Cleared here rather than paused: `latchProbeCaptures` writes `mPaused`
    // every frame from "is anyone looking at this scene", so a pause set here
    // would be undone before the frame ends. Stage 3's own `set()` raises
    // `mDirty` again for the one capture that is not waste.
    for (Ogre::CubemapProbe *p : mPcc->getProbes()) {
        p->mNumIterations = 1u;
        p->mDirty = false;
    }
    // ...AND THE SURVIVORS' SHAPES ARE CLAMPED, and then the grid is RE-CREATED
    // at the kept count and the REAL resolution (lane SKY-FALLBACK-1, second
    // read). Both halves of that sentence are load-bearing:
    //
    //   * THE RESOLUTION. `PccPerPixelGridPlacement::buildStart` calls
    //     `mPcc->setEnabled(true, resolution, resolution, maxNumProbes, format)`
    //     and `ParallaxCorrectedCubemapAuto::setEnabled` creates mRenderTarget,
    //     mIblTarget AND mBindTexture — the cube array the SHADER samples — at
    //     that size. Placing at the scout's 32 px without re-creating therefore
    //     leaves every probe reflection in the scene at 32 px, silently, at
    //     every tier: a defect this lane shipped for one round and the second
    //     read caught. The placement wants 32 px (it consumes one 1x1 averaged
    //     texel per face); the PICTURE wants the tier's size; so the grid is
    //     built twice, small then right.
    //   * THE COUNT. `setEnabled` sizes the array at `getMaxNumProbes()`, the
    //     CANDIDATE count, and `destroyProbe` frees only the object — so an
    //     open scene keeping 2 of 18 held 18 slices for the life of the grid
    //     (~300 MB at High/HDR 512). Re-creating at the kept count is what
    //     releases them.
    //
    // setEnabled(false) keeps the CubemapProbe objects and their published
    // geometry — it destroys their workspaces, releases their array slices and
    // drops the three textures — so the survivors are re-armed in place:
    // initWorkspace re-acquires a slice in the new, smaller array and set()
    // re-publishes the same camera, area and shape into the internal probe the
    // acquisition just re-created.
    //
    // AND THE RE-PUBLISH IS EXACT, which needed fork 618d95cca (was 0049) (SOURCE):
    // `CubemapProbe::set` applied its 1.005 padding on EVERY call, so handing a
    // probe back its own boxes grew them half a percent — measured here as the
    // probe union leaving the region (gi.pcc_bounds' A2 invariant) and
    // gi.budget's paused re-capture reading (g-r) +0.259 where it reads +0.380.
    // The patch adds `bValuesAlreadyPadded`, which every existing caller
    // defaults to false; this is the one caller that passes true, because these
    // are the probe's OWN boxes coming back. The clamp therefore still runs
    // BEFORE this block, exactly where it always did, and the geometry the
    // shader sees is bit-for-bit what it was.
    mPccPhaseMs[2] = pccPhaseSplit();
}

// STAGE 3 OF THE PROBE GRID: THE GRID THE SHADER SAMPLES. The survivors'
// shapes clamped, the grid re-created at the real resolution, and one closing
// capture each. 288 ms measured on a 32-probe grid at 512 px.
void PhotonComponent::buildPccFinish() {
    PlacementNote placementNote(*this, nullptr);   // the guard (gi.pccPlacementLights): the Finish's update
    if (!mPccStageOk || !mPcc) return;
    const Ogre::Aabb region = mGiProbeRegion;
    const Ogre::uint32 probeRes = mPccProbeRes;
    const Ogre::PixelFormatGpu probeFormat = mPccProbeFormat;
    const float diag = region.getSize().length();
    mPccPhaseClock = std::chrono::steady_clock::now();
    clampProbeShapesToRegion(region);
    {
        const Ogre::CubemapProbeVec &kept = mPcc->getProbes();
        const Ogre::uint32 keptCount = Ogre::uint32(kept.size());
        mPcc->setEnabled(false, probeRes, probeRes, keptCount, probeFormat);
        mPcc->setEnabled(true, probeRes, probeRes, keptCount, probeFormat);
        for (Ogre::CubemapProbe *p : kept) {
            const Ogre::Vector3 cam    = p->getProbeCameraPos();
            const Ogre::Aabb    area   = p->getArea();
            const Ogre::Vector3 inner  = p->getAreaInnerRegion();
            const Ogre::Matrix3 orient = p->getOrientation();
            const Ogre::Aabb    shape  = p->getProbeShape();
            p->initWorkspace(mProbeCamNear, mProbeCamFar);
            p->set(cam, area, inner, orient, shape, /*bValuesAlreadyPadded*/ true);
        }
    }
    // THE CAPTURE SIZE IS READ FROM THE TEXTURE, never from the local that asked
    // for it (second read): the local said 512 while the array was 32 for a
    // round, and every probe assertion in the suites is a hue check that cannot
    // see the difference. gi.probe_open asserts this against the tier's size.
    mPccCaptureSize = mPcc->getBindTexture() ? int(mPcc->getBindTexture()->getWidth())
                                             : int(probeRes);
    mPccPhaseMs[3] = pccPhaseSplit();
    mPcc->updateAllDirtyProbes();
    mPccPhaseMs[4] = pccPhaseSplit();
    notePlacementPhases(mPccPhaseMs[0], mPccPhaseMs[1], mPccPhaseMs[2], mPccPhaseMs[3],
                        mPccPhaseMs[4],
                        unsigned(mProbesDropped + int(mPcc->getProbes().size())),
                        unsigned(mPcc->getProbes().size()));
    // EVERY probe renders in the INLINE stage from now on (B2 point 2). Set once,
    // here, rather than flipped as probes come and go: in automatic mode this
    // selects a render stage, not an amount of work, and the budget already
    // decides how many probes render at all.
    for (Ogre::CubemapProbe *p : mPcc->getProbes()) p->mNumIterations = 1u;
    // ONE CAPTURE PER CANDIDATE AT THE SCOUT'S 32 px, PLUS ONE PER SURVIVOR AT
    // THE REAL RESOLUTION (lane SKY-FALLBACK-1; it was two per CANDIDATE at the
    // real resolution). Counted as captures either way so a rebuild frame
    // reports what it cost (GiStatus::probeCapturesLastFrame) — but they are not
    // the same size: a scout face is 1/64 of a 256 px one and 1/256 of a 512 px
    // one by pixel count, so the placement's share of a rebuild is now
    // negligible beside the survivors' one real capture each.
    mPlacementCapturesThisFrame += int(mProbesDropped + int(mPcc->getProbes().size()) +
                                       int(mPcc->getProbes().size()));
    // ...and every probe is STALE all the same: the placement captured before
    // the grid was bound to HlmsPbs and before this build's irradiance field
    // existed, so those captures show neither probe reflections nor the DDGI
    // bounce. The budget re-captures each once, over the next frames.
    mProbeSlots.assign(mPcc->getProbes().size(), ProbeSlot());
    staleProbeGrid(GiStaleReason::Rebuild);
    // THE FORWARD+ PER-CELL PROBE BUDGET MUST HOLD THIS GRID
    // (EnginePrivate.h kCubemapProbeSlotsDefault has the measurement and the
    // upstream anchor). Done HERE, right after the probes exist and before the
    // first frame that shades through them, because a cell that overflows
    // silently drops probes and paints black rectangles on every reflective
    // surface it covers.
    ensureCubemapProbeSlots(mPcc->getProbes().size());

    // The hybrid blend: reflections whose PCC-vs-VCT parallax error is below
    // minDistance come from the probes (near geometry, sharp), above maxDistance
    // from cone tracing (far, soft), faded in between. Scaled to the PROBE
    // REGION now that the region and the lit volume are two different boxes:
    // what the shader measures (getPccVctBlendWeight -> distToVct) is a
    // disagreement between two answers about the space the probes cover, so
    // that space is the right thing to scale it by — not a voxel volume that
    // may be padded out well past it.
    //
    // MEASURED LIMIT, left as a finding rather than tuned away: when the LIT
    // VOLUME is padded to roughly twice the room (a user typing very generous
    // bounds rows — the auto path cannot produce it any more), the VCT cone hit
    // drifts 16+ voxels from the probe's parallax hit and this blend correctly
    // concludes the two disagree, so probe reflections fade out even though the
    // probes themselves are placed perfectly. Widening the window to ~32 voxels
    // restores them, but that is the hybrid abandoning its own judgement, so it
    // is NOT the default. gi.pcc_bounds' header records the numbers.
    float minDist = std::max(0.25f, diag * 0.05f);
    // ...AND THE TEST IS INVERTED WHEN THE PROBES ARE LIVE (P5a). This is the
    // finding of the dynamic-probe half, and it is not a tuning choice — the
    // feature does not work at all without it.
    //
    // The blend above asks "do the probe and the voxel volume agree about where
    // this reflection lands?", and hands the pixel to VCT when they do not. That
    // question assumes both halves are equally current, which is true for a
    // STATIC grid: both were built from the same scene at the same moment. A
    // DYNAMIC probe breaks the assumption on purpose. It re-captures the scene
    // every frame; the voxel volume is only re-voxelized by a full re-solve. So
    // the instant an object MOVES — which is the only reason to turn dynamic
    // probes on — the probe knows and the voxels do not, the two disagree
    // exactly where the movement is, and the disagreement is settled in favour
    // of the half that is out of date. In a sealed room VCT's specular answer is
    // black, so the mirror does not merely lag: it goes BLACK precisely where the
    // moving object should appear.
    //
    // MEASURED IN-LANE (gi.dynamic_probes' room; a green slab sliding across the
    // red wall the mirror reflects; four live probes; the probe grid, the shapes
    // and the geometry all identical, ONLY this window changing):
    //     window x1 (shipped static value)   mirror r 0.000 g 0.000   <- black
    //     window x2, x3, x4, x8, x20         mirror r 0.059 g 1.000   <- the slab
    // and with the probes STATIC the same slide leaves the mirror at r 1.000
    // g 0.059, i.e. showing the wall the slab is now covering. The three
    // readings are the whole argument: static is stale, dynamic-with-the-old-
    // window is broken, dynamic-with-this-window is right.
    //
    // So when any probe is live the window becomes the probe region's own
    // diagonal, which makes the test always pass INSIDE the region: a probe that
    // covers the pixel wins, and VCT keeps everything the probes do not cover
    // (probeFade is 0 there, so nothing changes outside). The rule reads as one
    // sentence — "the fresher of the two answers wins, and with dynamic probes
    // on that is always the probe" — which is exactly the judgement the static
    // case makes in the other direction. Note the sweep above found NO gradient
    // between x2 and x20: the disagreement is either inside the window or it is
    // not, so there is no honest number to tune between them and the principled
    // extreme is the one to take.
    //
    // WHAT IT COSTS, stated rather than hidden: rough surfaces inside the region
    // take their environment from the probes instead of from cone tracing
    // whenever the budget is live, which is every hybrid scene that has not
    // paused GI (measured on the same room's floor pixel: 0.000 ->
    // 0.059/1.000/0.059 when the inversion first came on). The mirror-sharp
    // pixels do not move.
    //
    // THE REFINEMENT THIS IS NOT (recorded, not built — it needs upstream): the
    // honest version of this rule is PER PROBE, since only the recently
    // re-captured probes are fresher than the voxels. `pccVctMinDistance` is a
    // single pass constant, and making it per-probe means a new field in the
    // probe const buffer plus the shader that reads it — an upstream change on
    // both sides, which §9 of the spec makes a stop-and-report rather than a
    // lane decision.
    //
    // WHAT THE FIX WAVE CHANGED HERE (B1/B2): the gate used to be the retired
    // `dynamicProbes > 0` knob, which defaulted to 0, so this inversion was
    // opt-in and almost nobody saw it. The realtime budget model defaults to 1,
    // so it is now the SHIPPED look for every hybrid scene that has not paused
    // GI — and that is stated loudly here, in the panel's tooltip and in the
    // spec rather than discovered later. The freshness gap it papers over is
    // narrowed by the probe cache's invalidations (a change re-captures the
    // probes that can see it, and the lights are re-injected on the cheap
    // cadence), and the principled per-probe fix is still upstream's to make.
    if (mGi.updateBudget > 0) minDist = std::max(minDist, diag);
    mScene.bindGiPcc(mPcc, minDist, minDist * 2.0f);
    // ...and THIS scene's datablocks drop their manual cubemap now: its passes
    // make texEnvProbeMap a cube array from here on (OgreSky.cpp, THE ENV-PROBE SLOT HAS ONE OCCUPANT).
    mScene.applyReflectionToAll();
}

// ===========================================================================
// DDGI — PhotonIrradianceField (photon/voxel/) as the diffuse GI layer (GI_UNIFIED_SPEC.md
// §4 P1; the P0 spike that gates it: spikes/ddgi-vulkan/FINDINGS.md).
//
// WHAT IT IS. Majercik et al.'s Dynamic Diffuse GI: a grid of probes, each
// storing octahedrally-mapped irradiance plus a depth-variance map used as a
// Chebyshev visibility test. A pixel reads the eight probes of its cell, and
// the depth test is what stops a probe on the far side of a wall from lighting
// it — the leak the cone-traced diffuse term could not avoid. Ours is the
// VCT-FED path: the probes are integrated by cone-tracing the voxel volume
// PhotonVoxelLighting already lit, so DDGI costs no second scene representation.
//
// WHAT IT REPLACES, and this is the fact to carry: binding a field makes
// HlmsPbs set `VctDisableDiffuse` (OgreHlmsPbs.cpp:1784-1788). The field does
// not ADD to the voxel-cone diffuse — it TAKES OVER from it. Measured on the
// spike's closed room, the pure-indirect term goes from a mean 84/54/56 (VCT,
// with a blown-out 1.0 in the dark corner where it leaks) to 6.4/3.3/4.0
// (DDGI, smooth and plausible): the right SHAPE roughly 13x too dim — a reading
// the pass-buffer misalignment fork ae2ed529f+822d538f5 (was 0050) fixed; the field is applied at its
// own answer (media/Hlms/Jahshaka/JahIfd_piece_ps.any), with no dial.
//
// WHERE IT LIVES IN THE LIFECYCLE. Inside the VCT arm and strictly within
// PhotonVoxelLighting's lifetime: the field holds that pointer and binds its voxel
// textures on every update. So it is built at the end of a VCT (re)build, it
// dies FIRST in teardownVct, and the only thing that may re-use an existing
// field is the light-only cheap path (`refreshGiLighting`), which leaves the
// PhotonVoxelLighting object in place and merely re-injects — upstream's `reset()`
// case exactly. `reset()` does not clear the atlases (spike §4 methodology),
// which is a FEATURE here: a re-converge runs progressively over the previous
// converged data, so a light drag never flashes the room black.
// ===========================================================================

unsigned long long PhotonComponent::probeShadowBytes() const {
    return mPccShadowed && mEngine ? mEngine->probeShadowNodeBytes() : 0ull;
}

bool PhotonComponent::ddgiWanted() const {
    // Fed by PhotonVoxelLighting: there is nothing to build without a voxel volume.
    if (mGi.mode != GiMode::Vct && mGi.mode != GiMode::VctPccHybrid) return false;
    // Auto = the tier's (GiQualityFacts::fieldDefault), resolved here like every
    // other Auto toggle (D4-PHOTON-TIERS deleted the "Auto is OFF so old scenes
    // render as they did" arm).
    return resolveToggle(mGi.ddgi,
                         giQualityFacts(mGi.quality, mGiDriverStereo ? GiViewProfile::Vr
                                                                     : GiViewProfile::Desktop)
                             .fieldDefault);
}

void PhotonComponent::ifdProbeCounts(const Ogre::Vector3 &size, Ogre::uint32 outCounts[3]) {
    // THE FIT (spike §9b). Upstream's default is a fixed 32x8x32, which over a
    // room-shaped volume leaves the Y probes at 1.13 m apart against 0.56 m on
    // X and Z — and the coarse axis BANDS, visibly, in the indirect term. The
    // grid must therefore come from the volume's aspect, not from a constant.
    //
    // Every axis count must be a power of two: upstream only OGRE_ASSERT_LOWs
    // it (PhotonIrradianceField.h:96) and that assert is compiled out of our
    // release-built engine, and `getDepthProbeFullResolution` additionally
    // assumes the TOTAL is one (it takes ctz32 of it). So the fit hands out the
    // total's 13 doublings one at a time, each to whichever axis currently has
    // the coarsest spacing: the greedy "make the three spacings as equal as
    // possible" solution, and a power of two per axis by construction.
    //
    // Every axis starts at 2, never 1: the shader reads a CAGE of eight probes
    // (grid position, then +1 on each axis), so a single-probe axis would index
    // past the field's own row. And no axis may exceed 128, which stops a
    // pathologically flat volume from collapsing the grid into a line.
    float extent[3] = { std::max(std::fabs(size.x), 1e-4f),
                        std::max(std::fabs(size.y), 1e-4f),
                        std::max(std::fabs(size.z), 1e-4f) };
    Ogre::uint32 n[3] = { 2u, 2u, 2u };
    Ogre::uint32 spent = 3u;                     // the three seed doublings
    const Ogre::uint32 doublings = Ogre::Bitwise::ctz32(kIfdTotalProbes);   // 13 at 8192
    const Ogre::uint32 kMaxPerAxis = 128u;
    // TIE-BREAK ORDER X, Z, Y, and it decides the shape of every room-shaped
    // volume. 13 doublings across 3 axes cannot come out even, so ONE axis
    // always ends up at double the others' spacing; this chooses which. On a
    // wide, shallow room (18 x 9 x 18) plain left-to-right order gives
    // 32x16x16 — X and Z have the SAME extent and get different densities,
    // which bands across depth. Preferring the horizontal axes on a tie gives
    // 32x8x32: symmetric in the plane the viewer moves through, with the coarse
    // axis vertical, where indirect light varies least (and which is the shape
    // upstream's own default picked). A genuinely tall volume still wins Y the
    // doublings on merit — 9 x 18 x 9 fits 16x32x16, spacing equal on all three.
    static const int kAxisOrder[3] = { 0, 2, 1 };
    while (spent < doublings) {
        int best = -1;
        float worstSpacing = -1.0f;
        for (int i = 0; i < 3; ++i) {
            const int ax = kAxisOrder[i];
            if (n[ax] >= kMaxPerAxis) continue;
            const float spacing = extent[ax] / float(n[ax]);
            if (spacing > worstSpacing) { worstSpacing = spacing; best = ax; }
        }
        if (best < 0) break;                     // every axis capped (cannot happen at 8192)
        n[best] *= 2u;
        ++spent;
    }
    outCounts[0] = n[0]; outCounts[1] = n[1]; outCounts[2] = n[2];
}

Ogre::uint32 PhotonComponent::ifdProbesPerFrame(const Ogre::PhotonIrradianceFieldSettings &settings,
                                          int updateBudget, Ogre::uint32 totalProbes) {
    // Paused is paused (GiParams::updateBudget == 0): no re-converge, and — the
    // reason this returns 0 rather than 1 — update() is then never called at
    // all, which is the only way to be sure a zero-work-group dispatch cannot
    // happen on the paused path.
    if (updateBudget <= 0 || totalProbes == 0u) return 0u;

    // ONE WORK GROUP PER PROBE (PHOTON-FIELD-ROTATE-1): the generation job's
    // dispatch is the batch's probe count, so every batch of one or more probes
    // dispatches (upstream's ray-count arithmetic could dispatch zero groups and
    // throw at frame time; that floor is gone with it).
    (void)settings;

    // The budget's meaning here: at budget 1 the field re-converges in
    // kIfdConvergeFrames frames, and the cost scales linearly with the dial
    // like every other GI budget. Rounded UP to a power of two so the batch
    // always divides a power-of-two field exactly (the last batch is the same
    // size as every other one). One pass over the field is ONE sample per probe;
    // the refinements the field owes after it (kIfdTargetSamples) run at the
    // same rate.
    Ogre::uint64 desired =
        (Ogre::uint64(totalProbes) * Ogre::uint64(updateBudget) + kIfdConvergeFrames - 1u) /
        kIfdConvergeFrames;
    Ogre::uint32 ppf = 1u;
    while (Ogre::uint64(ppf) < desired && ppf < totalProbes) ppf <<= 1u;
    if (ppf > totalProbes) ppf = totalProbes;
    return ppf;
}

void PhotonComponent::buildIrradianceField() {
    // Called on every VCT (re)build, including the ones that must DROP the
    // field (the toggle went off, the mode left VCT, the arm failed to build).
    if (!ddgiWanted() || !mVctLighting || !mVctVoxelizer) { teardownIrradianceField(); return; }

    JAH_TRY {
        Ogre::PhotonIrradianceFieldSettings settings;
        // The registered arms `gi.fieldRays` (rays per depth texel), `gi.fieldSamples`
        // (the target sample count) and `gi.fieldStatic` (no rotation) are MEASUREMENT
        // switches, like `gi.fieldScroll`: gi.field_thin_wall drives them in one process.
        // Read at the build, LATCHED at the top of a frame (a test sets them and steps a
        // frame before it builds); 0 is the shipped value.
        const ArmRegistry *arms = mEngine ? &mEngine->armRegistry() : nullptr;
        if (arms) {
            const int n = int(arms->value(ArmId::GiFieldRays));
            if (n >= 1 && n <= 7) settings.mNumRaysPerPixel = Ogre::uint16(n);   // <= 1024 rays a probe
        }
        Ogre::uint32 targetSamples = kIfdTargetSamples;
        if (arms) {
            const int n = int(arms->value(ArmId::GiFieldSamples));
            if (n >= 1 && n <= 4096) targetSamples = Ogre::uint32(n);
        }
        const bool rotateRays = !(arms && arms->on(ArmId::GiFieldStatic));
        // A PAUSED budget integrates nothing progressively, so its target is the one
        // sample every event's own pass writes inline: it owes nothing after it.
        if (mGi.updateBudget <= 0) targetSamples = 1u;
        settings.mDepthProbeResolution   = kIfdDepthRes;
        settings.mIrradianceResolution   = kIfdIrradRes;
        // THE VOLUME: cascade 0's SIZE (the chain's rule 5: cascade 0 IS mVctVoxelizer/mVctLighting), CENTRED ON THE
        // EYE on the field's own world lattice (PHOTON-7 stage 5, 5-5: the window steps with the eye, decoupled from
        // cascade 0's commits - stepFieldWindow; a probe cascade 0's box does not hold starts its march in the
        // next cascade). The outer cascades hold the far field and hand the ring its bounce (G3); gi.cascades' 20 m
        // pixel is the bar that says so.
        const Ogre::Vector3 size = mVctVoxelizer->getVoxelSize();
        ifdProbeCounts(size, settings.mNumProbes);
        const Ogre::Vector3 origin =
            mPlacementPin.on && mPlacementPin.field
                ? Ogre::Vector3(mPlacementPin.fieldOrigin.x, mPlacementPin.fieldOrigin.y, mPlacementPin.fieldOrigin.z)
                : fieldOriginFor(mGiCamPosKnown ? mGiCamPos : mVctVoxelizer->getVoxelOrigin() + size * 0.5f, size,
                                 settings.mNumProbes);

        // HOST-SIDE VALIDATION. settings.testValidity() is three OGRE_ASSERT_LOWs
        // and our Ogre is built with them off, so the checks it would have made
        // are made here — where a violation logs and declines instead of
        // producing a mis-sized atlas nobody can explain later.
        bool valid = settings.mIrradianceResolution <= settings.mDepthProbeResolution &&
                     (settings.mDepthProbeResolution % settings.mIrradianceResolution) == 0u;
        Ogre::uint32 total = 1u;
        for (size_t i = 0; i < 3u; ++i) {
            const Ogre::uint32 c = settings.mNumProbes[i];
            if (!c || (c & (c - 1u)) != 0u) valid = false;
            total *= c;
        }
        if (!valid || !total || (total & (total - 1u)) != 0u) {
            Ogre::LogManager::getSingleton().logMessage(
                "Jahshaka GI: DDGI declined — invalid irradiance-field settings (" +
                std::to_string(settings.mNumProbes[0]) + "x" +
                std::to_string(settings.mNumProbes[1]) + "x" +
                std::to_string(settings.mNumProbes[2]) + ")");
            teardownIrradianceField();
            return;
        }

        // Re-INITIALIZE an existing field rather than churning the object: the
        // field is bound to every pass by POINTER (SceneGiBinding, read by
        // PhotonPassBinding), and initialize() re-creates the atlases for the new
        // settings on its own — the instruction the class carries over from
        // upstream for "major changes to the voxel lighting" is exactly this call.
        if (!mIfd) mIfd = new Ogre::PhotonIrradianceField(mRoot, mSceneMgr);
        mIfd->setIntegrationPolicy(targetSamples, kIfdKeepOnChange, rotateRays);
        mIfd->setChangeSamples(std::min(kIfdChangeSamples, targetSamples));
        mIfd->setRayLastShell(rayLastShellMetres());
        mIfd->setVarianceStop(arms && arms->on(ArmId::GiFieldStopOff) ? 0u : kIfdStopMinSamples,
                              kIfdStopPrecision, kIfdStopMeanFloor);
        mIfd->initialize(settings, origin, size, mVctLighting);
        // WHERE THE FIELD IS, recorded as asked for (the field enlarges it by a
        // probe block per side for itself): the scheduler compares against this
        // to tell a re-placement from a re-voxelisation at the same place.
        mIfdVolumeOrigin = origin;
        mIfdVolumeSize   = size;
        for (size_t i = 0; i < 3u; ++i) mIfdProbeCounts[i] = settings.mNumProbes[i];
        mIfdFollows = 0;
        mIfdScrolledProbes = 0;
        mIfdScrolls = mIfdReplacements = 0;
        mIfdTotalProbes    = total;
        mIfdProbesPerFrame = ifdProbesPerFrame(settings, mGi.updateBudget, total);

        // THE BUILD AT THE BUDGET (PHOTON-2 round 2, L3). A freshly created atlas holds whatever the recycled VRAM held
        // (the stale-VRAM fact, in its texture guise), so before anything reads it every probe is INVALIDATED - count
        // 0, no say in the reader, whose pixels fall back as outside the field - and the probes are integrated fresh,
        // kIfdChangeSamples deep, at the budget (5-5: the J1/L3 weight fade deleted - a probe has its say from its
        // first, deep integration). (It converged inline, four samples deep since K2: ~93 ms of GPU in one frame on
        // Bistro at 2.84 us an integration - on every GI-arm build. "Bound" and "converged" are not the same state:
        // giAtRest waits for the field's work, which is what every suite and screenshot reads.) A PAUSED field runs no
        // later pass: it converges inline, one sample (its target), as it always did.
        if (!mIfdProbesPerFrame) {
            mIfd->update(mIfdTotalProbes);
        } else {
            monitor::CacheScope work(CacheKind::Gi, WorkReason::Light, 0, "ifd.build", mRoot->getRenderSystem());
            mIfd->beginWholeFresh();
            work.setUnits(mIfdTotalProbes);
        }
        // The planner runs the entering passes, then the refinements the probes owe (to the target, at the update
        // budget; GiStatus::ifdOwedRefines reaches 0 when the field has CONVERGED and stops).

        // Our two scalars, and the two probe counts the shader's sky-visibility
        // threshold needs but upstream's own IrradianceField block does not
        // carry, reach the shader through the pass buffer.
        pushIfdState(settings.mNumProbes);
        // WHOLE, so this scene's passes read it from now on (SceneGiBinding).
        mScene.bindGiIfd(mIfd);

    } JAH_CATCH(mError, );
}

void PhotonComponent::pushIfdState(const Ogre::uint32 numProbes[3]) {
    FogHlmsListener::IfdState st;
    st.numProbesY = float(numProbes[1]);
    st.numProbesZ = float(numProbes[2]);
    if (mIfd) {
        const Ogre::uint32 *o = mIfd->getWindowOffset();
        st.windowOffsetPacked = float(o[0] + 128u * o[1] + 16384u * o[2]);
    }
    FogHlmsListener::setIfdState(mSceneMgr, st);
}

void PhotonComponent::teardownIrradianceField() {
    mIfdTotalProbes = mIfdProbesPerFrame = 0u;
    mIfdVolumeOrigin = mIfdVolumeSize = Ogre::Vector3::ZERO;
    mIfdProbeCounts[0] = mIfdProbeCounts[1] = mIfdProbeCounts[2] = 0u;
    mIfdFollows = 0;
    mIfdScrolledProbes = 0;
    mIfdScrolls = mIfdReplacements = 0;
    if (!mIfd) return;
    // THE PHOTON VIEW's probe picture dies with the field (~IrradianceField takes
    // Ogre's visualizer down); the view puts it up again on the next field.
    if (mPhotonIfd == mIfd) mPhotonIfd = nullptr;
    JAH_TRY {
        mScene.bindGiIfd(nullptr);
        forgetGiArms(mRoot->getHlmsManager(), nullptr, mIfd, nullptr);
        delete mIfd;
    } JAH_CATCH(mError, );
    mIfd = nullptr;
}

// THE ONE SETTLE PREDICATE (GiStatus::giAtRest = its negation; the gather's inputsBusy reads it too, PHOTON-2 stage
// 2's round): the chain's own owed work.
/// THE FIELD AT WORK (PHOTON-7 stage 8B, B1): its integration running, its empties, the probes it restarted (an edit's
/// marks, the brick moves' accumulation - anywhere its probes' rays read a change) or its refinements owed: what a
/// fallback pixel reads moves until none is (giInputsOwed's field term, the same terms).
bool PhotonComponent::fieldWideWorkOwed() const {
    return mIfd && mIfdTotalProbes > 0u &&
           (!mIfd->isWorkDone() || mIfd->getOwedEmpty() > 0u || mIfd->getOwedRestarts() > 0u ||
            (mIfdProbesPerFrame > 0u && mIfd->getOwedRefines() > 0u));
}

bool PhotonComponent::giInputsOwed() const {
    // (the field's: its work running, the marked probes' restarts or the refinements owed - PHOTON-7 stage 5, 5-4:
    // the ledger's; a paused field refines nothing and runs its restarts inline)
    return chainWorkOwed() || fieldWideWorkOwed();
}

// THE CHAIN'S OWN OWED WORK (GiStatus::chainOwed, PHOTON-7 stage 1's voxel door): a rebuild, a re-voxelisation or an
// injection the cascades still owe - the field's integration aside.
bool PhotonComponent::chainWorkOwed() const {
    // (an edit's region rebuild not served yet is a rebuild owed; a MOVER's is not chain work - THE CONTRACT, stage 8A)
    bool cascadePending = mGiCascadeDirtyAll || !mGiCascadeDirtyBoxes.empty() || stillRegionOwed();
    // (and a cascade whose cells went in UNJUDGED - VctCascade::markOwed: their light lands at its next injection, so the
    // store still moves; GATHER-TRUTH-1 stage 7, the B5 train's chainOwed finding)
    for (const VctCascade &c : mVctCascades) cascadePending = cascadePending || c.pending > 0 || c.markOwed;
    const bool rebuildPending = mGiCachesDirty || mGiChainShapeDirty ||
                                mGiBuildStage != GiBuildStage::Idle || cascadePending;
    // ...AND A RE-SOLVE THE SCHEDULER HOLDS PENDING IS NOT REST (ENGINE-UPGRADE-2B stage 4): it fires
    // once the change has held still for its window, and a picture taken before it is not the scene's
    // answer. A paused budget follows nothing and keeps what it owes for the un-pause (plan()).
    const bool resolvePending = mGiPlan.pendingRefresh && mGi.updateBudget > 0;
    // ...AND THE FEEDBACK'S OWED WORK (PHOTON-7 stage 4): a relight owed (a lamp's delta, the sun's, the host's), or a
    // cascade whose bricks are active by its last landed reading - or activated since: its bounces are still converging.
    // THE CHAIN'S EPISODE ONLY (PHOTON-7 stage 8A, THE CONTRACT): an episode of mover activations alone is the movers'.
    return rebuildPending || resolvePending || stillFeedbackOwed();
}

// THE CHAIN'S FEEDBACK WORK: a relight owed (a lamp's spheres, the sun, the host's whole relight, an outer whole
// rebuild's inner re-march) or the feedback owing passes - a mover's activations included (PHOTON-7 stage 8B, B1: the
// movers' episode exemption is deleted with the view-wide rests it served).
bool PhotonComponent::stillFeedbackOwed() const {
    if (mGiRelightAllOwed || mGiFeedbackForceAll) return !mVctCascades.empty();
    for (const VctCascade &c : mVctCascades)
        if (c.relightOwed) return true;
    return feedbackOwed();
}

bool PhotonComponent::stillRegionOwed() const {
    for (const VctCascade &c : mVctCascades) {
        for (const VctCascade::RegionOwed &r : c.regionOwed)
            if (!r.mover) return true;
        for (const VctCascade::MarchOwed &m : c.marchOwed)
            if (!m.mover) return true;
    }
    return false;
}

// THE FEEDBACK OWES CASCADE `c` WORK (PHOTON-7 stage 4): an activation the readings have not answered yet (a frame's
// injection, a listed region, a forced pass: no reading taken at or after that frame has landed), or active bricks by
// the newest landed reading - the GPU's own count of the bricks still converging after its frame's pass.
bool PhotonComponent::cascadeFeedbackOwed(const VctCascade &c) const {
    if (c.relightOwed) return true;
    if (!mGi.bounces || !c.lighting) return false;
    return c.fbForce || c.fbActivatedFrame > c.fbLastFrame || c.fbLastActive > 0u;
}

bool PhotonComponent::feedbackOwed() const {
    if (mGiRelightAllOwed || mGiFeedbackForceAll) return !mVctCascades.empty();
    for (const VctCascade &c : mVctCascades)
        if (cascadeFeedbackOwed(c)) return true;
    return false;
}

// THE ONE DISPLACEMENT RULE (the residency's, PHOTON-7 stage 5): an eye MOVED from its reference pose by more than one
// card texel (1/64 m: the cards' own density) or TURNED by more than one pixel's angle of its projection (a tracked head
// never repeats a pose bit for bit: a pose test would never close in VR) - or the eyes' count changed.
bool PhotonComponent::eyesLeft(const GiEyePose *ref, unsigned refCount) const {
    if (refCount != mGiEyeCount) return true;
    for (unsigned k = 0; k < mGiEyeCount; ++k) {
        const GiEyePose &a = ref[k], &b = mGiEyes[k];
        const Ogre::Quaternion rel = a.orientation.Inverse() * b.orientation;
        const float turn = 2.0f * std::acos(std::min(1.0f, std::fabs(rel.w)));
        if ((b.position - a.position).length() > 1.0f / 64.0f || turn > std::min(a.pixelAngle, b.pixelAngle)) return true;
        // THE FRUSTUM (PHOTON-7 stage 10-3, F2): what the readers' rays can hit is the frustum's, not the pose's alone - a
        // window resize (the aspect: the horizontal extent), a lens change (the vertical) or a VR runtime's new eye
        // tangents moves it, and a decided cache that kept the old frustum's set at the new one held a set no rest at
        // that frustum would decide (the resize row's case B). An edge moved by more than one pixel's angle (or one
        // card texel of an orthographic window) is a change.
        // WITHIN ONE DRIVING VIEW ONLY (the lead's ruling): a screenshot's offscreen view drives the scene's GI while it
        // settles, with its own frustum, and the editor drives again after it. Comparing their frusta would make every
        // shot, and the editor after every shot, re-decide - captures, relights and a visible settle in the user's view.
        // RESIDENCY IS AN OPTIMISATION: the law that bounds what a shot's picture owes the editor's resident set is item
        // 3's agreement bar (a card's answer within a code of the voxels'), so the shot reads the editor's set.
        if (a.view != b.view) continue;
        if (a.orthographic != b.orthographic) return true;
        const float ea[4] = { a.left, a.right, a.top, a.bottom }, eb[4] = { b.left, b.right, b.top, b.bottom };
        for (int e = 0; e < 4; ++e) {
            const float moved = a.orthographic ? std::fabs(eb[e] - ea[e]) : std::fabs(std::atan(eb[e]) - std::atan(ea[e]));
            if (moved > (a.orthographic ? 1.0f / 64.0f : std::min(a.pixelAngle, b.pixelAngle))) return true;
        }
    }
    return false;
}

void PhotonComponent::planField(FrameWork &w) {
    if (!mIfd) return;
    // The variance stop's readback (the integrations and the per-slot stops), read back from an earlier frame's
    // integrations - and the frame the field's writes last moved them (the gather's settle waits on it: giStatus).
    // THEN THE MARKS (PHOTON-7 stage 5, 5-4): the accumulation's reports that landed, and the changed-region list's.
    JAH_TRY {
        mIfd->harvestVarianceReadout();
        if (mIfd->getIntegrations() != mIfdIntegrationsSeen) {
            mIfdIntegrationsSeen = mIfd->getIntegrations();
            mIfdWriteFrame = giWriterFrame();
            mScene.noteGiRestBroken();   // THE SETTLE's START (USAGE-STATS-1, stamp A): the field's write
        }
        mIfd->harvestMarks(giWriterFrame());
        mIfd->setMarkRingHold(mEngine && mEngine->armRegistry().on(ArmId::GiFieldMarkRingFull));
        markFieldFromRegions();
    } JAH_CATCH(mError, );
    // THE WINDOW STEPS WITH THE EYE (5-5) before the frame's work: a step's entered planes are the next work. (The
    // plan's eye: planFrame set it just before this - the frame work's own camPos is filled after the field's plan.)
    (void)w;
    stepFieldWindow(mGiCamPos);
    JAH_TRY {
        // PAUSED (budget 0): nothing refines (the target is one sample), and update() is not called on the
        // budget's path at all - which keeps the zero-work-group abort unreachable; a mark's restarts run inline.
        if (!mIfdProbesPerFrame) {
            if (mIfd->getOwedRestarts() && mIfd->beginNextWork() &&
                mIfd->getWorkMode() == Ogre::PhotonIrradianceField::IntegrateChange) {
                monitor::CacheScope work(CacheKind::Gi, WorkReason::Light, 0, "ifd.converge.inline",
                                         mRoot->getRenderSystem());
                const Ogre::uint32 n = mIfd->getWorkRemaining();
                mIfd->update(n);
                work.setUnits(n * mIfd->getChangeSamples());
            }
            mIfd->refreshOwed();
            return;
        }
        // THE FIELD'S WORK (5-4): the window's own (a build's or a re-placement's whole grid, a scroll's entered
        // planes) and its entering passes, then the MARKED probes restarted, then the probes below the target the
        // variance stop has not ended, one sample a pass (PhotonIrradianceField::beginNextWork) - the field costs
        // nothing once none is owed. THE GRANT IS INTEGRATIONS A FRAME (PHOTON-2 stage 2a: a restart's or a fresh
        // integration's probe takes kIfdChangeSamples of them), the budget's count at rest as in motion (a reader's
        // rest is its inputs' rest, never the pose's: it does not hold while the field works, so a rest grant for its
        // work would overspend - the readers' counted unspent work is stage 8's), and recordField spends it WHOLE
        // across the works it reaches (a list that ends mid-frame hands the rest of the grant to the next).
        if (!mIfd->beginNextWork()) {
            mIfd->refreshOwed();
            return;
        }
        w.field = FrameWork::Field::Work;
        w.fieldGrant = mIfdProbesPerFrame;
        mIfd->refreshOwed();
    } JAH_CATCH(mError, );
}

// THE FIELD'S MARKS FROM THE CHANGED-REGION LIST (PHOTON-7 stage 5, 5-4; L2; the lead's ruling): the LAST CLOSED list,
// once (the open one is the next frame's closed - read here only once, so a region never restarts a probe twice). AN
// EDIT restarts the probes inside its boxes; what it moved elsewhere is the brick moves' (the re-voxelised voxels'
// re-injection: the accumulation). The sky's change or one with no box: every probe (physics: a probe's escaping rays
// read the sky). A SLAB marks nothing here (the lead's ruling, measured: whole cascade boxes and inner re-march bands,
// thousands of probes a commit on photon-court's walk): the field's own start cascade follows its window - the entered
// planes are fresh - so a slab reaches a probe only through what its rays read, which is the moves (measured against
// what a reader read there before: LightInjection's and the bounce's cleared-voxel reference). A WHOLE INJECTION marks
// by what it moved, the same way - never every probe.
void PhotonComponent::markFieldFromRegions() {
    if (!mIfd || mIfdTotalProbes == 0u) return;
    if (!mRegionsClosed.available || mRegionsClosed.frame == mFieldClosedTaken) return;
    mFieldClosedTaken = mRegionsClosed.frame;
    if ((mRegionsClosed.overflow & (kGiRegionOverflowSky | kGiRegionOverflowSomewhere)) != 0u) {
        mIfd->markAll();
        return;
    }
    for (const GiChangedRegion &r : mRegionsClosed.regions)
        if (r.kind == GiRegionKind::Edit || r.kind == GiRegionKind::Material) mIfd->markBox(toOgre(r.lo), toOgre(r.hi));
}

void PhotonComponent::recordField(const FrameWork &w) {
    mIfdGrantLastFrame = 0u;
    if (w.field == FrameWork::Field::None || !w.fieldGrant || !mIfd) return;
    mIfdGrantLastFrame = w.fieldGrant;
    JAH_TRY {
        // THE GRANT, SPENT WHOLE (PHOTON-7 stage 5, 5-4): each work's batch at its own depth (a restart's or a fresh
        // integration's probe is kIfdChangeSamples integrations, a refinement's one), then the next work the ledger
        // owes, until the grant is spent or nothing is owed. Each batch is its own row: ifd.converge (restarts),
        // ifd.replace (a fresh pass: a build's, a re-placement's, a step's entered planes), ifd.refine. THE ROWS COUNT
        // INTEGRATIONS (K2; the round-2 read's F6): a refinement's dispatched probe whose group exits at its history read
        // (at the target, or stopped) integrates nothing, so its row is an upper bound; the GPU's own count is
        // GiStatus::ifdIntegrations.
        Ogre::uint32 left = w.fieldGrant, spent = 0u;
        for (int guard = 0; left > 0u && guard < 16; ++guard) {
            if (!mIfd->beginNextWork()) break;
            const Ogre::PhotonIrradianceField::IntegrationMode mode = mIfd->getWorkMode();
            const bool deep = mode == Ogre::PhotonIrradianceField::IntegrateChange ||
                              mode == Ogre::PhotonIrradianceField::IntegrateFresh;
            const Ogre::uint32 per = deep ? std::max(mIfd->getChangeSamples(), 1u) : 1u;
            if (left < per) break;   // (the grant's remainder is under one probe of this work)
            const Ogre::uint32 n = std::min(left / per, mIfd->getWorkRemaining());
            if (!n) break;
            const char *row = mode == Ogre::PhotonIrradianceField::IntegrateRefine ? "ifd.refine"
                            : mode == Ogre::PhotonIrradianceField::IntegrateFresh ? "ifd.replace" : "ifd.converge";
            monitor::CacheScope work(CacheKind::Gi, WorkReason::Sweep, 0, row, mRoot->getRenderSystem());
            mIfd->update(n);
            work.setUnits(n * per);
            left -= n * per;
            spent += n * per;
        }
        mIfdLastUnits = spent;
        mIfdLastUnitsFrame = giWriterFrame();
    } JAH_CATCH(mError, );
}

// THE FIELD'S WINDOW STEPS WITH THE EYE (PHOTON-7 stage 5, 5-5; PHOTON-WRITER-1's toroidal window, FIELD-SCROLL).
//
// THE LATTICE IS THE WORLD'S. The field's probes stand on a lattice fixed in the world - multiples of its probe
// spacing (fieldOriginFor) - and the window is a box of N probes per axis over it, its atlas tile a probe's lattice
// coordinate modulo N: a step of one plane keeps N - 1 planes of probes where they stand, in the world and in the
// atlas, and hands the leaving plane's tiles to the plane that enters on the far side.
//
// THE STEP IS THE EYE'S, ONE PLANE AT A TIME. Once a frame, an eye a whole spacing (or more) from the window's centre
// on an axis moves the window that way: one plane for the walking eye (a frame's travel is a fraction of a spacing),
// the whole lag at once for a jump (several spacings in a frame), a RE-PLACEMENT for a jump of the whole grid (nothing
// kept). The hysteresis is the spacing itself: an eye swaying inside a spacing never steps (gi.cascades' sway).
// Cascade 0's commits do not move it (they moved it by cascade 0's step - several planes - and the frame after paid
// the follow out of the cascades' own GI slot): a probe cascade 0's box does not hold starts its march in the next
// cascade (jah_voxel_march.glsl's walk), and cascade 0's commit re-marks it through its entering slab's moves.
//
// THE GUARD BAND IS THE WINDOW'S OUTER PLANE (the lead's ruling: the field's existing one-block enlargement, 0 MB).
// No reader reads the window's outermost plane (JahIfd_piece_ps.any's cage and edge), so a plane a step entered is
// integrated there - invalidated first (count 0: never another place's value), then fresh and kIfdChangeSamples deep
// at the budget - before the next step makes it read: the reader never meets a probe filling in, and the J1/L3 weight
// fade is deleted. (A jump's planes beyond the band are read invalid - no say, the reader's fallback - until they fill.)
// PRICED by "ifd.follow" (the invalidation) and "ifd.replace" (the entered planes' fresh pass).
Ogre::Vector3 PhotonComponent::fieldOriginFor(const Ogre::Vector3 &eye, const Ogre::Vector3 &size,
                                              const Ogre::uint32 counts[3]) const {
    Ogre::Vector3 o;
    for (int a = 0; a < 3; ++a) {
        const double n = double(std::max(counts[a], 1u));
        const double block = double(size[a]) / n;                 // the enlargement, a block a side (setFieldVolume)
        const double enlarged = double(size[a]) + 2.0 * block;
        const double spacing = enlarged / n;
        const double first = std::round((double(eye[a]) - 0.5 * enlarged) / spacing) * spacing;   // probe 0, on the lattice
        o[a] = float(first + block);
    }
    return o;
}

void PhotonComponent::placeField(const Ogre::Vector3 &origin, const Ogre::Vector3 &size, GiStaleReason reason) {
    // NOTHING KEPT: setFieldVolume invalidates every probe and makes the work the whole grid, fresh - integrated at the
    // budget from this frame on (the reader gives a probe no say until its first integration, and a cage with none
    // falls back); a PAUSED budget integrates it inline (one sample a probe: a paused field refines nothing).
    mIfd->setFieldVolume(origin, size);
    mIfdVolumeOrigin = origin;
    mIfdVolumeSize   = size;
    ++mIfdFollows;
    ++mIfdReplacements;
    pushIfdState(mIfdProbeCounts);                  // the window's offset is 0 again
    if (!mIfdProbesPerFrame) {
        monitor::CacheScope work(CacheKind::Gi, monitor::reasonOf(reason), 0, "ifd.follow", mRoot->getRenderSystem());
        mIfd->update(mIfdTotalProbes);
        work.setUnits(mIfdTotalProbes * mIfd->getChangeSamples());
    }
}

void PhotonComponent::stepFieldWindow(const Ogre::Vector3 &eye) {
    // A field whose initialize() threw is a non-null mIfd with no atlases; mIfdTotalProbes is written only after a
    // successful build, so it is the "built" reading.
    if (!mIfd || mIfdTotalProbes == 0u || mVctCascades.empty() || !mVctCascades[0].voxelizer) return;
    JAH_TRY {
        const GiStaleReason reason = GiStaleReason::Camera;
        const Ogre::Vector3 size = mVctCascades[0].voxelizer->getVoxelSize();   // cascade 0's size: the tier's
        // ...at the PINNED origin when a placement pin says so (a measuring door, GiPlacementPin): held there.
        if (mPlacementPin.on && mPlacementPin.field) {
            const Ogre::Vector3 at(mPlacementPin.fieldOrigin.x, mPlacementPin.fieldOrigin.y, mPlacementPin.fieldOrigin.z);
            if (at != mIfdVolumeOrigin || size != mIfdVolumeSize) placeField(at, size, reason);
            return;
        }
        const float tol = 1e-4f;
        if (std::fabs(size.x - mIfdVolumeSize.x) > tol || std::fabs(size.y - mIfdVolumeSize.y) > tol ||
            std::fabs(size.z - mIfdVolumeSize.z) > tol) {
            placeField(fieldOriginFor(eye, size, mIfdProbeCounts), size, reason);   // a resize keeps nothing
            return;
        }
        const Ogre::Vector3 spacing = mIfd->getProbeSpacing();
        const Ogre::Vector3 centre = mIfdVolumeOrigin + mIfdVolumeSize * 0.5f;
        Ogre::int32 d[3];
        bool any = false;
        for (int a = 0; a < 3; ++a) {
            // a whole spacing from the centre (the hysteresis), the whole lag at once
            d[a] = Ogre::int32(std::trunc(double(eye[a] - centre[a]) / double(spacing[a])));
            if (std::llabs((long long)d[a]) >= (long long)mIfdProbeCounts[a]) {   // a jump of the whole grid
                placeField(fieldOriginFor(eye, size, mIfdProbeCounts), size, reason);
                return;
            }
            any = any || d[a] != 0;
        }
        if (!any) return;
        // The arm "gi.fieldScroll" = 0, for MEASUREMENT only: the same step re-placed WHOLE (every probe integrated
        // fresh) - the behaviour the scroll replaced, on the same lattice.
        if (mEngine && !mEngine->armRegistry().on(ArmId::FieldScroll)) {
            Ogre::Vector3 target = mIfdVolumeOrigin;
            for (int a = 0; a < 3; ++a) target[a] += float(d[a]) * spacing[a];
            placeField(target, size, reason);
            return;
        }
        // WORK IN FLIGHT (a mark's restarts, the refinements) IS NEVER LOST TO A STEP (PHOTON-7 stage 5, 5-4): its
        // probes keep their slots, and the ledger still owes them - beginNextWork takes them after the entered planes.
        mIfd->scrollWindow(d);
        for (int a = 0; a < 3; ++a) mIfdVolumeOrigin[a] += float(d[a]) * spacing[a];
        ++mIfdFollows;
        ++mIfdScrolls;
        pushIfdState(mIfdProbeCounts);                      // the reader's modulo offset
        // THE ENTERED PLANES, invalidated in the step frame (count 0: no say, never another place's value) and
        // integrated fresh and deep at the budget in the guard band; the arm gi.fieldEnterInline (and a PAUSED field,
        // which runs no later pass) integrates them now instead, to measure (H3: 16.7 ms GPU on a step frame of
        // photon-court's crossing).
        const bool inlineEnter = !mIfdProbesPerFrame || (mEngine && mEngine->armRegistry().on(ArmId::FieldEnterInline));
        const Ogre::uint32 entered = mIfd->getWorkProbeCount();
        monitor::CacheScope work(CacheKind::Gi, monitor::reasonOf(reason), 0, "ifd.follow", mRoot->getRenderSystem());
        if (inlineEnter) {
            mIfd->update(entered);
            work.setUnits(entered * mIfd->getChangeSamples());
        } else {
            mIfd->invalidateWork();
            work.setUnits(entered);
        }
        mIfdScrolledProbes = entered;
    } JAH_CATCH(mError, );
}

void PhotonComponent::teardownVct() {
    // A STAGED BUILD IS OVER (OPEN_COVER_SPEC §2 A): the arm it was filling in
    // is about to stop existing, so the stages it still owed describe nothing.
    // STOPPED, not rewound — the caller is tearing the whole arm down and the
    // build that follows starts from the beginning anyway. Every stage is whole,
    // so there is never half a GPU resource to unwind; the grid this function
    // deletes below is the same one a rewind would have deleted.
    mGiBuildStage = GiBuildStage::Idle;
    // THE DDGI FIELD DIES FIRST (spike §8, verified across all four shapes: GI
    // off under a bound field, a refresh under one, a rebuild over a refreshed
    // arm, and the Engine destroyed with one live). It holds a raw PhotonVoxelLighting*
    // and binds that object's voxel textures on every update, and its own
    // generation workspace lives in the SceneManager — so it must be gone
    // before either. Unbinding it from HlmsPbs is part of the same call.
    teardownIrradianceField();
    mGiLitVolume = mGiProbeRegion = Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO);
    mPccHdr = mPccShadowed = false;
    mProbeSlots.clear();
    mProbeUpdatesPerFrame = 0;
    mProbesClampedToRegion = 0;
    mPccCaptureSize = 0;
    mProbesDropped = 0;
    mProbesOverBudget = 0;
    // A CHAIN THAT NO LONGER EXISTS OWES NO CASCADE ANYTHING (G1): whatever the
    // dirty path recorded is answered by the build that follows, and carrying it
    // across would mark every cascade of the NEXT chain pending on its first
    // frame.
    clearCascadeDirty();   // the list, the union's state and its members (decision 18.1)
    // ...NOR A MOVER'S REGION (NONDET-1 1a): a box listed before the teardown is in the table the next build voxelises.
    mMoverVoxelOpen.clear();
    // ...AND NO RELIGHT OR FEEDBACK (PHOTON-7 stage 4): the next chain's build injects every cascade whole, which
    // activates every brick of it.
    mGiRelightAllOwed = false;
    mGiFeedbackForceAll = false;
    mGiFeedbackOwedLast = false;
    // ...NOR A CHAIN-SHAPE REBUILD (fix round item 4). Every path that tears the
    // arm down is followed by a build from the CURRENT table, so a shape debt
    // raised before it is already paid; left set, a teardown reached directly
    // (`rebuildVct`, a mode or quality change, GI off) would make the next
    // flush spend one more whole rebuild for nothing.
    mGiChainShapeDirty = false;
    mGiReusedLastRefresh = false;
    // THIS SCENE'S PASSES STOP READING ITS ARMS, and any PBS-family host the
    // last pass left them on lets go before the deletes below.
    mScene.bindGiVct(nullptr);
    mScene.bindGiPcc(nullptr, 1.0f, 2.0f);   // the dists stay what the last grid bound

    forgetGiArms(mRoot->getHlmsManager(), mVctLighting, nullptr, mPcc);
    // Reverse dependency order, all while the SceneManager is still alive:
    // PCC (probe workspaces + cubemap textures) -> PhotonVoxelLighting (reads the
    // voxelizer's textures) -> PhotonVoxelizer (drops its MeshPtr refs).
    delete mPcc;          mPcc = nullptr;
    delete mVctLighting;  mVctLighting = nullptr;
    delete mVctVoxelizer; mVctVoxelizer = nullptr;
    // The Photon chain's cascades 1..N-1 (cascade 0 was the two pointers above,
    // so the vector's [0] is already dangling and teardownExtraCascades knows
    // not to touch it). After the head, which is the order the arm requires.
    teardownExtraCascades();
    // The scroll scratches go with the chain that owns them (one slab-sized scratch per cascade, PHOTON-7 stage 2).
    releaseScrollScratches();
    // ...and LAST, the one material store they all shared (A5b §2). Its texture pool is
    // bound into the shared compute jobs' descriptors by every dispatch, so it may not
    // die while a voxeliser can still be dispatched — which, after the two lines above,
    // none can.
    destroyVctMaterialStore();
    // THE THREE CASCADE COUNTERS ARE NOT RESET HERE (audit B9). Types.h calls
    // them cumulative and every reading that spans a re-solve — an edit, a
    // settle, a shadow-atlas rebuild, all of which tear the arm down — depended
    // on them being exactly that. They are cleared in teardownGi (GI off, or
    // the scene dying), which is the only point at which "this scene's history"
    // really starts again.
    if (mGiCamera) { mSceneMgr->destroyCamera(mGiCamera); mGiCamera = nullptr; }
    // ...and back ON now that the slot is free again (the mirror of the call in
    // rebuildVct); the roughness-to-LOD map follows (applyReflectionToAll marks it).
    mScene.applyReflectionToAll();
}

void PhotonComponent::teardownGi() {
    mGiLitVolume = mGiProbeRegion = Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO);
    teardownVct();
    // ...and only here: the scene's GI history starts again (B9).
    mGiCascadeAwaitingCamera = false;   // no arm is wanted at all now (F5)
    mCascadeDeferrals = 0;
    mCascadeFullRebuilds = 0;
    mCascadeDirtyMajority = 0;
    mCascadeFailureLogged = false;
    releaseRegionBuffer();   // the list's GPU buffer (the next close makes it again)
}

// ---------------------------------------------------------------------------
// The shadow-atlas rebuild's GI half (SHADOW_TOOLING_SPEC.md risk R3)
// ---------------------------------------------------------------------------
// A shadow-node DEFINITION cannot be deleted while anything instantiates it,
// and the shadowed probe captures do: each PCC probe workspace names
// JahshakaProbeShadowNode, so the probe arm holds live CompositorShadowNodes
// exactly like a view's workspace does. Before this
// existed, changing the shadow resolution with hybrid GI at high quality left
// those instances pointing at freed definition memory and the next frame died
// inside Hlms::preparePassHashBase — reproduced as a SEGV by tests/shadow's r3
// mode. It could only ever fire on a Shadow Quality change; the derived map
// count (which grows when a lamp is added) would have made it routine.
//
// IT USED TO BE THE WHOLE VCT ARM, and that was the defect (PHOTON_SPEC G2 /
// audit C finding 2). `teardownVct()` + `rebuildVct()` re-voxelised the volume
// and re-PLACED every probe — thirty-two probes photographed twice,
// synchronously — because a shadow atlas GREW: on the 3rd, 5th and 9th casting
// lamp, and on the one-way first-lamp clear flip. Under Photon's cascade chain
// it was the entire chain as well, N voxelisers from scratch in one frame, for
// a change that says nothing whatever about where the geometry is.
//
// What actually holds the dying shadow-node DEFINITION is the WORKSPACES, one
// per PCC probe. Those are what must go, and they are all that goes. The
// voxels, the cascade chain, the probe shapes, the placement's depth fit and
// the field's converged atlases all survive; the
// probes' CONTENTS are staled instead, so the ordinary per-frame budget
// re-captures them a few at a time rather than the placement capturing the
// whole grid inline.
bool PhotonComponent::dropGiForShadowRebuild() {
    // THE SURFACE CACHE IS KEPT (PHOTON-7 stage 5, 5-2): its capture holds no shadow node (the sun term is traced,
    // ATOM-S3-CARDCAP), and its residency is the readers' demand - a function of what the rays read, not of the camera
    // where the cache filled - so the drop that re-derived a first-come set is deleted with the first-come set.
    // The shadowed PCC probes hold live CompositorShadowNodes on the probe
    // definition, one workspace each.
    if (!mPcc || !mPccShadowed) return false;
    JAH_TRY {
        for (Ogre::CubemapProbe *p : mPcc->getProbes()) p->destroyWorkspace();
    } JAH_CATCH(mError, false);
    return true;
}

void PhotonComponent::recreateGiAfterShadowRebuild() {
    JAH_TRY {
        if (mPcc && mPccShadowed) {
            // The same near/far the placement gave them (buildPcc remembers
            // them), and the same workspace definition — `initWorkspace` with no
            // override takes the PCC's own, which is the shadowed one this arm
            // was built with.
            for (Ogre::CubemapProbe *p : mPcc->getProbes())
                p->initWorkspace(mProbeCamNear, mProbeCamFar);
            // THROUGH THE BUDGET, NOT INLINE. The probes' cubemaps went back to
            // the pool with their workspaces, so every one of them is empty and
            // must be re-photographed — but re-photographing them HERE is the
            // 32-probe, 192-face frame the placement used to pay for. Staled,
            // the per-frame budget spends them a few at a time and no frame
            // costs more than an ordinary one (ENGINE_CACHE_POLICY_SPEC P6).
            mProbeSlots.assign(mPcc->getProbes().size(), ProbeSlot());
            staleProbeGrid(GiStaleReason::Rebuild);
            // A PAUSED BUDGET has nothing to spend, and a probe with no picture
            // at all is worse than a slightly old one — so there, and only
            // there, the captures happen now, exactly as they did before.
            if (mGi.updateBudget <= 0) {
                for (Ogre::CubemapProbe *p : mPcc->getProbes()) p->mDirty = true;
                for (ProbeSlot &sl : mProbeSlots) sl.sweepPending = false;
                PlacementNote placementNote(*this, nullptr);   // the guard (gi.pccPlacementLights)
                mPcc->updateAllDirtyProbes();
                mPlacementCapturesThisFrame += int(mPcc->getProbes().size());
            }
        }
    } JAH_CATCH(mError, );
}

// THE CARDS' FRAME (the surface cache is Photon's; the scene's facts come through
// OgreScene::cardSceneFacts / cardCandidates; the stale set from the changed-region list).
void PhotonComponent::updateSurfaceCache() {
    bool built = false;
    updateSurfaceCacheFrame(built);
    // PHOTON_UPDATE follows: the GI workspace exists whenever the scene runs Photon, right after
    // a capture workspace built this frame.
    syncUpdatePass(built);
}

/// THE CACHE RAYS' LAST WORLD SHELL (PHOTON-7 stage 10, 10-1; jah_voxel_ray.glsl): the outermost cascade's GUARANTEED
/// RADIUS (GiParams.h's giCascadeGuaranteedRadius, through its own function) - the ball about the head its box covers at
/// every placement, so a ray from near the head that has read that far unhit has left every placement's world and is
/// the sky's, whichever way the scroll's hysteresis put the box. A ray from farther out may meet the box's face first:
/// THE BAND, that ray the placement's.
float PhotonComponent::rayLastShellMetres() const {
    if (mVctCascades.empty()) return 0.0f;
    const VctCascade &c = mVctCascades.back();
    GiParams::GiCascadeDesc shape;
    shape.halfSize   = c.halfSize;
    shape.resolution = int(c.resolution);
    shape.stepCells  = c.stepCells;
    return std::max(giCascadeGuaranteedRadius(shape), 0.0f);
}

void PhotonComponent::updateSurfaceCacheFrame(bool &built) {
    // THE CARDS RUN ONLY WHERE RAYS RUN (PHOTON-CARDS-2; ATOM-S3-CARDCAP): every
    // reader of a card is a ray job's hit (rq_reflect.comp, the gather,
    // jah_rq_card.glsl), and a card's sun term is itself TRACED (traceSun) — so
    // the cache exists exactly where the ray tier does (`rayTracingResolved`,
    // the device's answer) and costs nothing elsewhere.
    // Off refuses it; on (the default) resolves against the rays.
    const bool want = mGi.cards && mScene.rayTracingResolved();
    if (!want) {
        if (mSurfaceCache) mSurfaceCache.reset();
        return;
    }
    if (!mSceneMgr) return;
    if (!mSurfaceCache) {
        mSurfaceCache.reset(new SurfaceCache());
        std::string err;
        if (!mSurfaceCache->build(mSceneMgr, err)) {
            // A cache that cannot be built is a reported failure and not a
            // crash: the row stays on, the cache stays null, and the status
            // says `built` false.
            if (!err.empty()) mError = err;
            mSurfaceCache.reset();
            return;
        }
        // THE SUN ON THE CARDS (PHOTON-CARDS-4; ATOM-S3-CARDCAP): the scene's
        // in-frame answers and the ray tier's two traces (the still world's, the
        // movers').
        CardMoverHooks hooks;
        hooks.frame = [this](CardMoverFrame &f) { return cardMoverFrame(f); };
        hooks.trace = [this](const CardMoverTrace &t) { return mScene.traceCardMovers(t); };
        // ...and THE CARDS' INDIRECT BY TLAS RAYS (PHOTON-7 stage 10, 10-2a) and its counts.
        hooks.gather = [this](const CardGatherTrace &t) { return mScene.gatherCards(t); };
        hooks.gatherCounts = [this](CardCacheStatus::GatherCounts &c) { mScene.cardGatherCounts(c); };
        hooks.gatherSky = [this](std::vector<std::pair<unsigned, unsigned>> &s) { mScene.cardGatherSky(s); };
        hooks.present = [this]() { return mScene.cardTracePresent(); };
        hooks.readTimes = [this](float &a, float &b) { mScene.cardMoverTimes(a, b); };
        mSurfaceCache->setMoverHooks(hooks);
        built = true;
    }
    mSurfaceCache->setAsyncShaders(mScene.asyncShaders());
    // A CAMERA-RELATIVE CACHE NEEDS A CAMERA, exactly as the cascade chain
    // does, and waits for one the same way: `mGiCamPos` is the authoritative
    // view's last tracked position and is the ORIGIN until a frame has tracked
    // one. Capturing around the origin and then re-capturing everything on the
    // first tracked frame is the defect the chain already learned (audit B3).
    if (!mGiCamPosKnown) return;

    const GiQualityFacts facts =
        giQualityFacts(mGi.quality, mGiDriverStereo ? GiViewProfile::Vr : GiViewProfile::Desktop);
    CardSceneView view;
    view.sceneMgr = mSceneMgr;
    view.viewerPos = mGiCamPos;
    view.budgetTexels = mGi.cardBudgetTexels > 0 ? unsigned(mGi.cardBudgetTexels)
                                                 : facts.cardBudgetTexels;
    mScene.cardSceneFacts(view);   // the footprint rule, the cloud shadow field, the ambient SH
    view.lightBudgetTexels = facts.cardLightTexels;
    view.areaStrata = facts.cardAreaStrata;
    // THE INDIRECT HALF: the chain the pixel's cones march (the cascade-0 PhotonVoxelLighting the pass buffer is filled
    // from) and its budget.
    view.vct = mVctLighting;
    view.indirectBudgetTexels = facts.cardIndirectTexels;
    view.indirectRays = facts.cardIndirectRays;
    if (mEngine && mEngine->armRegistry().on(ArmId::GiTruthRays))   // THE TRUTH DOOR (gi.card_truth): the estimators' high-sample limit
        view.indirectRays = unsigned(std::max(1.0, mEngine->armRegistry().value(ArmId::GiTruthRays)));
    view.rayLastShell = rayLastShellMetres();
    // THE STALE SET FROM THE CHANGED-REGION LIST (PHOTON-7 stage 5, 5-1; L2: the light-walk fold of every lamp (C4) and the
    // re-injection signature folding every rest and commit (C5) are DELETED): the frame's LAMP regions stale the direct
    // half of the cards they meet, its SLAB regions (a commit's entering and leaving slabs) their indirect half; the sun's
    // overflow (the sun, the cloud sheet) every card's direct, the sky's, a change with no box, or a cascade injected
    // WHOLE this frame (a new placement: every voxel new) every card's indirect. The rest of the indirect is the GPU's
    // accumulation (runFeedback: accumulateIndirect).
    view.frame = giWriterFrame();
    // ...and THE LAMPS' SHADOWS (PHOTON-7 stage 5, 5-3: the cards' lamps are traced, so a caster that changed inside a
    // lamp's range changed that lamp's light on the cards there): a LampShadow region (a casting mover's lamp, listMover)
    // stales its sphere's box; an EDIT (a still thing moved, arrived, left or re-materialled) stales the sphere box of
    // every lamp whose range reaches it, by the light list's own test.
    // THE LIST IS READ WHOLE (PHOTON-7 stage 5, 5-1 fix, measured in 5-3: the movers are listed after this plan - at
    // the shadow caches' dirties, OgreShadow.cpp listRayMovers - and the sun's and sky's jumps at the close, so a plan
    // that read only the open list never saw a late producer's region): the LAST CLOSED list, once (its late
    // producers), and this frame's open one so far (its early ones). A region in both is taken twice: a card staled
    // twice is relit once.
    const SceneLightList *lampList = mSceneMgr ? &sceneLightListOf(mSceneMgr) : nullptr;
    const auto take = [&](GiRegionKind kind, const Ogre::Aabb &box) {
        if (kind == GiRegionKind::Lamp || kind == GiRegionKind::LampShadow) view.directBoxes.push_back(box);
        else if (kind == GiRegionKind::Slab) view.indirectBoxes.push_back(box);
        else if (kind == GiRegionKind::Edit && lampList) {
            SceneLightList::Consumer c;
            c.boxMin = box.getMinimum();
            c.boxMax = box.getMaximum();
            for (Ogre::Light *l : lampList->byRank(mSceneMgr)) {
                if (l->getType() == Ogre::Light::LT_DIRECTIONAL || !l->getParentNode()) continue;
                if (!SceneLightList::reaches(l, c)) continue;
                view.directBoxes.push_back(Ogre::Aabb(l->getParentNode()->_getDerivedPosition(),
                                                      Ogre::Vector3(std::max(float(l->getAttenuationRange()), 0.0f))));
            }
        }
    };
    uint32_t overflow = mRegionOverflowOpen;
    std::vector<GiRegionKind> lateKinds;   // the closed list's kinds (the demand's reopeners read them too)
    if (mRegionsClosed.available && mRegionsClosed.frame != mCardsClosedTaken) {
        mCardsClosedTaken = mRegionsClosed.frame;
        overflow |= mRegionsClosed.overflow;
        for (const GiChangedRegion &r : mRegionsClosed.regions) {
            take(r.kind, Ogre::Aabb::newFromExtents(toOgre(r.lo), toOgre(r.hi)));
            lateKinds.push_back(r.kind);
        }
    }
    for (const RegionEntry &e : mRegionsOpen) take(e.kind, e.box);
    view.allDirect = (overflow & (kGiRegionOverflowSun | kGiRegionOverflowSomewhere)) != 0u;
    view.allIndirect = (overflow & (kGiRegionOverflowSky | kGiRegionOverflowSomewhere)) != 0u;
    for (const VctCascade &c : mVctCascades)
        view.allIndirect = view.allIndirect || c.wholeInjectedFrame == view.frame || c.wholeInjectedFrame + 1u == view.frame;

    // THE CANDIDATE LIST — handed over rather than reached for, and since
    // ATOM-CPU-WALKS-1 NOT A WALK: the change feed files every item that can hold
    // cards (cardEligible), and the frame offers THE SLOTS THE CACHE ASKS FOR -
    // its resident instances and the items whose faces the readers marked
    // (PHOTON-7 stage 5, 5-2: residency by the readers' demand; the residency
    // sphere deleted). Each offered item's box is measured NOW (pre-frame, the
    // recomputing read). The cheap half of the predicate (shown, the GI channel)
    // is re-read here so a hide this frame is exact; the rest (blend, the card
    // list) changes only through a re-staged slot (a material edit reaches it
    // through the PBS change log).
    view.demandCount = mEngine && mEngine->armRegistry().on(ArmId::CardDemandCount);
    view.demandGatherLate = mEngine ? unsigned(std::max(0.0, mEngine->armRegistry().value(ArmId::CardGatherLate))) : 0u;
    if (mEngine && mEngine->armRegistry().on(ArmId::CardForce)) {
        const double f = mEngine->armRegistry().value(ArmId::CardForce);
        const unsigned long long k = (unsigned long long)std::llround(std::fabs(f));
        view.forcedCardNode = NodeId(k / 64ull);
        view.forcedCardIndex = unsigned(k % 64ull);
        view.forcedCardMode = f > 0.0 ? 1 : -1;
    }
    // THE DEMAND'S CHANGE (CardSceneView::demandChanged): what the readers' rays can hit changed - AN EYE MOVED from the
    // reference pose (the poses at the last change) by more than one card texel (1/64 m: the residency's own density)
    // or TURNED by more than one pixel's angle of its projection, per eye (a tracked head never repeats a pose bit for
    // bit: a pose test would never close in VR), geometry (an Edit, a Mover or its shadow, a change with no box), the
    // cache's build, or THE FRAME THAT BECOMES COMPLETE (COLD-BOOT-1 item 3, PublishedFrame::Completeness: the readers read
    // the scene's own picture from then on - no placeholder, no refused reader, no fallback texture). Lighting is not a change of what is hit (a Lamp, a sky or sun overflow), nor are the caches'
    // own regions. TRAP: the readers sample by direction alone today; if they ever sample by RADIANCE (the
    // optimisation list's radiance importance sampling), a lighting change moves what they hit and must reopen it.
    {
        const unsigned long long completion = mScene.completionSerial();
        bool hitChanged = built || (overflow & kGiRegionOverflowSomewhere) != 0u ||
                          mGiEyeCount != mCardDemandRefCount || completion != mCardDemandRefCompletion;
        for (GiRegionKind k : lateKinds)
            hitChanged = hitChanged || k == GiRegionKind::Edit || k == GiRegionKind::Mover || k == GiRegionKind::MoverShadow;
        hitChanged = hitChanged || eyesLeft(mCardDemandRef, mCardDemandRefCount);
        for (const RegionEntry &e : mRegionsOpen)
            hitChanged = hitChanged || e.kind == GiRegionKind::Edit || e.kind == GiRegionKind::Mover ||
                         e.kind == GiRegionKind::MoverShadow;
        if (hitChanged) {
            mCardDemandRefCount = mGiEyeCount;
            mCardDemandRefCompletion = completion;
            for (unsigned k = 0; k < mGiEyeCount; ++k) mCardDemandRef[k] = mGiEyes[k];
        }
        view.demandChanged = hitChanged;
        view.demandSettleFrames = facts.cardDemandSettleFrames;
        // (and NO REST DECISION ON AN INCOMPLETE FRAME: COLD-BOOT-1 item 3 - its readers read a picture still to come;
        // neither scheduled nor fired: CardSceneView::frameIncomplete)
        view.frameIncomplete = mScene.frameIncomplete();
        view.readersRestComplete = mScene.cardReadersRestComplete(view.readerRestFrames, view.readerActive) &&
                                   !view.frameIncomplete;
    }
    mSurfaceCache->takeDemand(mCardSlots, view);
    // THE TEST DOOR cards.force (+): a card held resident ARRIVES WHATEVER ITS DEMAND (SurfaceCache::refreshResidency) -
    // so its node is offered as a candidate though no reader marked it (it was offered only once something read it:
    // a face nothing reads could not be held in, PHOTON-7 10-3 R12's gi.card_truth patch)
    if (view.forcedCardMode > 0) {
        const size_t fs = mScene.itemSlotOfNode(view.forcedCardNode);
        if (fs != size_t(-1)) {
            const auto at = std::lower_bound(mCardSlots.begin(), mCardSlots.end(), uint32_t(fs));
            if (at == mCardSlots.end() || *at != uint32_t(fs)) mCardSlots.insert(at, uint32_t(fs));
        }
    }
    mScene.cardCandidates(mCardSlots, view);
    // THE REQUEST-ONLY CAPTURE SLOT's OFFER (item 2 (A)): only while a card reader is owed and its round is open
    if (view.readerOwed && mSurfaceCache->requestRoundOpen())
        mScene.cardRequestCandidates(mSurfaceCache->requestCursor(), view);
    // THE GI FREEZE (M1's measuring arm): no card is captured, relit or traced.
    if (mEngine && mEngine->armRegistry().on(ArmId::GiFreeze)) {
        mSurfaceCache->freezeFrame();
        return;
    }
    // THE CARDS' REGIONS (PHOTON-7 stage 3): the instances the last frame's trace relit after its plan, then the
    // instances whose cards this frame's plan relights - one box per instance.
    {
        std::vector<SurfaceCache::RelitBox> late;
        mSurfaceCache->takeLateRelitBoxes(late);
        for (const SurfaceCache::RelitBox &b : late) appendRegion(b.scene ? GiRegionKind::CardScene : GiRegionKind::Card, b.box);
    }
    mSurfaceCache->update(view);
    for (const Ogre::Aabb &b : mSurfaceCache->relitInstanceBoxes()) appendRegion(GiRegionKind::Card, b);
}

}}}  // namespace jahshaka::engine::detail
