// PHOTON, THE COMPONENT (ENGINE-UPGRADE-2 stage 2, SPECS/ENGINE-UPGRADE-2.md; the Terra
// pattern: a facility of ours with a type and a boundary, never OgreScene's members read
// from outside).
//
// WHAT IT IS. The scene's Photon GI — the voxel cascades, the irradiance field, the
// surface cache, the gather's inputs — as ONE object with ONE interface. Every reader
// outside Photon (the ray tier's traces and resolves, a view's binding) takes Photon's
// PRODUCTS through it; nobody reaches into the scene's members (the ray tier's friend
// access is gone: GPU-scene facts come through the substrate's view on OgreScene, the
// GI products through here).
//
// ITS GPU WORK IS THREE COMPOSITOR PASSES (PASS_CUSTOM, served by the engine's one pass
// provider, AtomPass.h):
//   photon_update  — the pass of the GI workspace right after the card capture's (the
//                    surface cache's two workspaces, positions 0 and 1): the cards' sun
//                    trace, the batch's close, the relight. The voxel cascades' and the
//                    irradiance field's dispatches are NOT in it yet: OgreGi.cpp's
//                    orchestration records them BEFORE the frame (engine.pre), each where
//                    its parameters are written — the voxeliser's compute jobs are shared
//                    across cascades and re-parameterised per dispatch, the field maps its
//                    parameter buffer per update — so a dispatch cannot be deferred alone;
//                    they move into the pass with the orchestration, at stage 4.
//   photon_trace   — per view, in front of the pass that shades the hits (the hit decode
//                    pass, or the first pass that reads the ray jobs' answer).
//   photon_resolve — per view, in front of the first pass that reads the answer: the
//                    write-back, the filters, the pass-scoped bindings.
// The compositor's own listing is the order (gi.photon_passes asserts it).
//
// ITS STATE IS ITS OWN (ENGINE-UPGRADE-2B stage 1). Every member of Photon's — the voxel
// cascades and the arm, the irradiance field, the probe grid and its budget, the GI scheduler
// (GiPlan) and the settle, the cards' inputs, the photon view — is the component's (the
// named list tests/hygiene/photon_members.txt; source.scene_no_photon_members holds it),
// and so is every method of OgreGi.cpp's that is Photon's, under its own name. The scene
// keeps what is the scene's: THE WALK (walkItems — one walk for the GI and the shadow scan;
// the component reads it through ensureGiWalk and its outputs), the item index, the change
// set's drain, the per-pass binding record, the card feed. The component reaches the scene
// through ONE back-reference (mScene) — the four facts it reads everywhere (the root, the
// manager, the engine, the error sink) bound by reference at construction, the rest through
// the scene's "as Photon reads it" seams — and the scene's public GI interface forwards to it.
// NOTHING OUTSIDE THE COMPONENT TOUCHES ITS STATE (stage 2): the scene and the engine go
// through THE INTERFACE below (its reads and its events) and its STEPS; the walk hands the
// component a record (WalkRecord) instead of writing into it; there is no friend.
#ifndef JAHSHAKA_ENGINE_PHOTONCOMPONENT_H
#define JAHSHAKA_ENGINE_PHOTONCOMPONENT_H

#include "jahshaka/engine/FrameInput.h"
#include "jahshaka/engine/GiCards.h"
#include "jahshaka/engine/GiModes.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/GiVoxels.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Math.h"
#include "jahshaka/engine/Monitor.h"
#include "jahshaka/engine/Overlay.h"
#include "photon/PhotonDispatch.h"

#include <OgrePixelFormatGpu.h>
#include <OgrePrerequisites.h>
#include <OgreQuaternion.h>
#include <OgreVector3.h>
#include <Math/Simple/OgreAabb.h>

#include <array>
#include <chrono>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <unordered_set>
#include <vector>

namespace Ogre {
class Camera;
class CompositorWorkspace;
class ConstBufferPacked;
class Light;
class ManualObject;
class ParallaxCorrectedCubemapAuto;
class PhotonIrradianceField;
struct PhotonIrradianceFieldSettings;
class PhotonVoxelLighting;
struct PhotonCommitLight;
class PhotonVoxelMaterial;
class PhotonVoxelizer;
class PhotonVoxelScroll;
class SceneManager;
class TextureGpu;
}  // namespace Ogre

namespace jahshaka {
namespace engine {
class SurfaceCache;
struct CardMoverFrame;
namespace detail {

class OgreEngine;
class OgreScene;
class VoxelFeed;
struct VoxelReading;

/// ONE EYE OF THE AUTHORITATIVE VIEW AS THE GI SEES IT (PHOTON-7 stage 5, 5-2: the cards' demand reopens on a
/// displacement from the pose at its last change): where it is, which way it looks, the angle one pixel of its
/// projection subtends (radians: the vertical extent over the view's rows) - and ITS FRUSTUM (PHOTON-7 stage 10-3, F2:
/// what the rays can hit is the frustum's, so a resize or a lens change is a change too): the extents as
/// Ogre::Frustum::getFrustumExtents(FET_TAN_HALF_ANGLES) gives them - tangents of the half-angles in perspective
/// (left and bottom negative), half-extents in metres orthographic - and WHICH VIEW drives it (its identity id): the
/// frustum is compared within one driving view only (a screenshot's offscreen view driving its settle is not a resize).
struct GiEyePose {
    Ogre::Vector3    position = Ogre::Vector3::ZERO;
    Ogre::Quaternion orientation = Ogre::Quaternion::IDENTITY;
    float            pixelAngle = 0.0f;
    float            left = 0.0f, right = 0.0f, top = 0.0f, bottom = 0.0f;
    bool             orthographic = false;
    unsigned long long view = 0ull;
};

// FORWARD+ CUBEMAP-PROBE SLOTS PER CELL — the budget a scene starts with, and
// the ceiling a probe grid may raise it to.
//
// THE DEFECT THIS EXISTS FOR (owner report 2026-09-07: "hard-edged black
// rectangles crawling over the Showroom's metals"). Per-pixel PCC is culled
// through the Forward+ cluster grid, and
// `ForwardClustered::collectObjsForSlice` writes a probe into a cell only while
// `numLightsInCell->objCount[objType] < currObjsPerCell`
// (OgreForwardClustered.cpp:291-298) — past the budget the probe is SILENTLY
// DROPPED, per cell, in scene order. A cluster cell is a frustum chunk spanning
// a whole logarithmic depth slice, so it is large in world space; the shipped
// Grand Showroom's 4x2x4 grid gives every probe an influence area of about
// 7.3 x 4.1 x 7.3 units at a 5.9-unit spacing, and one far cell routinely
// intersects a dozen of them. The pixels whose own probe was dropped fall
// through to VCT cone tracing, which inside a sealed room is black — hence
// hard-edged, SCREEN-AXIS-ALIGNED rectangles that move with the camera and
// cannot be tuned away by any GI knob.
//
// MEASURED, on the shipped Grand Showroom at the rig's camera
// (position 1.5, 5, -11), fraction of hard-black pixels in two fixed boxes on
// the chrome spheres, everything else identical:
//     8 slots per cell   0.742 / 0.298      <- the owner's black rectangles
//     32 slots per cell  0.000 / 0.000      <- gone, at every camera tested
//
// So the budget is DERIVED FROM THE GRID (PhotonComponent::ensureCubemapProbeSlots):
// a cell can never intersect more probes than exist, so a budget at least the
// probe count cannot drop one. It is quantised (8/16/32/64) and only ever grows
// within a scene's life, because changing it moves the Forward+ hlms property
// offsets and recompiles those shaders once — a scene that re-arms the same
// grid must not pay that twice.
//
// COST, stated: the grid buffer is cells x objsPerCell x uint16 and is uploaded
// every frame. At 16x8x24 = 3072 cells, each extra slot is +6 KiB per frame, so
// 8 -> 32 is +144 KiB and the 64 ceiling is +336 KiB. Runtime cost is nil: the
// shader loops over the probes a cell ACTUALLY holds, not over the budget.
constexpr Ogre::uint32 kCubemapProbeSlotsDefault = 8u;
constexpr Ogre::uint32 kCubemapProbeSlotsMax     = 64u;

class AtomPassProvider;
/// The ray passes' recorders (OgreRayQuery.cpp: photon_trace, photon_resolve).
void registerPhotonRayPasses(AtomPassProvider *provider);
/// The update pass's recorder (photon/PhotonComponent.cpp: photon_update).
void registerPhotonUpdatePass(AtomPassProvider *provider);


/// THE ONE SHARED BLEND RATE OF PHOTON'S CACHES (PHOTON-2 stage 2a; Lumen's radiosity accumulation,
/// r.LumenScene.Radiosity.Temporal.MaxFramesAccumulated = 4, SPECS/research/LUMEN_TEMPORAL_FACTS §8): a cache
/// that learns a new light never REPLACES what it held with ONE sample — it integrates the new light this many
/// samples deep before anything reads it. Its readers, and the curve each runs (the spec's
/// preflight line 3): the irradiance field's change integration (PhotonGi.cpp kIfdChangeSamples = this: a
/// change gives each probe this many samples of the NEW light in its own pass — measured better than keeping
/// this - 1 samples of the old light, whose bias held the field refining for 17 passes after a lamp step).
/// Not the reflections (the clamp's confidence decides) and not the gather (its 1/10 floor stands).
constexpr unsigned kPhotonBlendFrames = 4u;

class PhotonComponent {
public:
    /// One built voxel cascade, innermost first: what a ray reads the cascade chain by.
    struct Volume {
        Ogre::PhotonVoxelLighting *lighting = nullptr;
        Ogre::PhotonVoxelizer *voxelizer = nullptr;
        /// THE HIT READ'S LEVEL (PHOTON-7 stage 10, 10-2e): the cascade's shape (its guaranteed radius's inputs) and cell
        GiParams::GiCascadeDesc shape;
        float cell = 0.0f;
    };
    /// THE CAMERA THE CASCADES TRACK (the authoritative one, noteGiCamera): the hit read's level is chosen by a hit's
    /// distance to it (10-2e); false before any view tracked.
    bool giCameraPos(Ogre::Vector3 &out) const { out = mGiCamPos; return mGiCamPosKnown; }
    /// THE BACK-REFERENCE: the scene that holds the component, and the four scene facts
    /// every Photon path reads, bound BY REFERENCE to the scene's own members (never a
    /// copy: the manager pointer goes null in OgreScene::destroy, the engine is set after
    /// construction).
    PhotonComponent(OgreScene &scene, Ogre::Root *const &root, Ogre::SceneManager *const &sceneMgr,
                    OgreEngine *const &engine, std::string &error);
    ~PhotonComponent();
    PhotonComponent(const PhotonComponent &) = delete;
    PhotonComponent &operator=(const PhotonComponent &) = delete;

    // --- THE PRODUCTS ---------------------------------------------------------
    /// The built cascades, innermost first (cleared first).
    void volumes(std::vector<Volume> &out) const;
    /// The surface cache (the cards), or null where the row is off.
    SurfaceCache *surfaceCache() const { return mSurfaceCache.get(); }
    /// The chain's one voxel material store, or null before the first voxeliser.
    Ogre::PhotonVoxelMaterial *materials() const { return mVctMaterialStore; }
    /// A headset drives the scene's GI (the VR column of the quality table).
    bool driverStereo() const { return mGiDriverStereo; }

    // --- THE PASSES -------------------------------------------------------------
    static const char *const kUpdatePass;    ///< "photon_update"
    static const char *const kTracePass;     ///< "photon_trace"
    static const char *const kResolvePass;   ///< "photon_resolve"
    static const char *const kWalkPass;      ///< "photon_walk": the shown pixel's walk after the composite (REDS-C8)
    /// Registers the four passes' recorders and gates on the engine's pass provider
    /// (AtomPassProvider::install calls it: the provider is Ogre's one per manager).
    static void registerPasses(AtomPassProvider *provider);

    // --- ITS TYPES --------------------------------------------------------------
    /// THE FRAME'S GI WORK (planFrame decides it, recordFrame records it): the field's batch,
    /// the cascade stage's follow and its one re-voxelisation. The light tick, the settle step
    /// and the drag settle are decided where they are recorded: each reads what the work
    /// before it left (an injection this frame, a cascade still pending after the rebuild).
    struct FrameWork {
        enum class Field : unsigned char { None, Work };
        Field field = Field::None;
        /// THE FIELD'S GRANT (PHOTON-7 stage 5, 5-4): its integrations this frame (the budget's count, at rest as in
        /// motion), spent whole across its works (recordField).
        Ogre::uint32 fieldGrant = 0u;
        Ogre::Vector3 camPos = Ogre::Vector3::ZERO;
        bool cascadeStage = false;             ///< the cascade stage runs (a built chain, no flush owed)
        int rebuild = -1;                     ///< the cascade the GENERAL slot re-voxelises this frame (c1..cN)
        /// ...by its SCROLL (ENGINE-UPGRADE-U5 stage 1): a step of the incremental scroll - the
        /// entering slab's chunks this frame's share of the spread holds (a frame count), and the commit when they
        /// are the last -
        /// instead of a whole rebuild.
        bool scroll = false;
        /// THE RESERVED SLOT (PHOTON-7 stage 2; PREFLIGHT_1_2 §5.5): cascade 0's work, every frame it owes any - a
        /// scroll's chunks, its commit, an edit's whole rebuild - beside the general slot, never behind it.
        bool reserved0 = false;
        bool scroll0 = false;                 ///< ...by its scroll (else a whole rebuild)
        bool spent = false;                   ///< the follow or the general slot's rebuild spends the frame
        bool aborted = false;                 ///< the walk threw: nothing past the field this frame
    };
    /// THE WALK'S GI RECORD — what one GI walk found (OgreScene::walkItems: the scene's one
    /// walk for the GI and the shadow scan). The component's input: absorbed right after the
    /// walk ran (absorbWalk), never written by the walk into the component's state.
    struct WalkRecord {
        /// The AABBs that moved (union of each mover's old and new box), world space. Per walk;
        /// empty when still. Read in place (the probe budget's moved-cover test).
        std::vector<Ogre::Aabb> movedBoxes;
        std::vector<Ogre::Aabb> cascadeDirty;   ///< the boxes the cascades owe, in walk order
        /// THE ROOT BOXES' GUARD (the arm gi.rootBoxParity, U4 stage 3): with the arm on, every item's own box the
        /// walk would have owed the cascades before the roots — the law is that the roots mark no cascade fewer.
        std::vector<Ogre::Aabb> itemDirty;
        std::vector<NodeId> promoted;           ///< stills the gesture put on the mover channel
        bool probeOnlyChanged = false;          ///< a probe-only input moved (a non-GI item, a decal)
        bool itemsAppeared = false;             ///< a GI item seen for the first time
        unsigned long long aabbReads = 0;       ///< getWorldAabbUpdated calls the walk made
        void clear() {
            movedBoxes.clear(); cascadeDirty.clear(); itemDirty.clear(); promoted.clear();
            probeOnlyChanged = itemsAppeared = false; aabbReads = 0;
        }
    };
    /// What the walk asks of the component: the drag-mover channel's switch, and whether a
    /// cascade chain is built (an edit then owes the chain its box).
    struct WalkInputs { bool dragMoverChannel = false; bool chainBuilt = false; };
    /// The mover list as last walked, and the slot count it was walked at: the
    /// walk runs only on a frame whose moved set is not empty or whose slot
    /// count changed (or a moved slot now holds another node).
    struct CardMoverRec { NodeId node = 0; Ogre::Vector3 min, max; };
    /// Every slot's caster state as the cache last saw it (the node, its world
    /// transform, its box, its flags) — a still caster's OLD box when it moves,
    /// changes class or dies. Slots are renumbered by the swap-remove, so a walk
    /// compares these to the table BY NODE. Not the GPU scene's prevWorld: two
    /// updates in one frame (a reader before the frame, the frame's own) can
    /// re-stage a slot and erase it.
    /// `material` = GpuInstance::raster[0] (the PBS material word): a cut-out's
    /// shadow is its material's mask (REFLECT-MOVERS-2).
    struct CardCasterRec { NodeId node = 0; float world[12] = {}; Ogre::Vector3 min, max; Ogre::uint32 flags = 0u; uint32_t material = 0u; uint32_t maskGen = 0u; };
    // ---- THE ARM, IN STAGES (SPECS/OPEN_COVER_SPEC.md §2 A) ---------------
    //
    // WHY THE ARM IS SPLIT AT ALL, and where the split had to go. A world's
    // FIRST arm build is the single longest thing this engine does on the UI
    // thread, and until this lane it happened inside ONE frame — measured on
    // Grand Showroom 2 (quiet box, warm shader cache): 1,025 ms, of which the
    // cascade chain is 57 ms and the PROBE PLACEMENT is 673 (scout 69, the
    // placement fit 316, the re-create 19, the closing capture 269). A scene
    // that keeps NO probes still pays 261 ms of it, every boot and every
    // create, because the candidates are photographed before they are judged.
    // So the unit of the split is a STAGE OF THE ARM, and the probe grid is
    // three of the five; splitting the cascades instead would have moved 57 ms
    // of a second.
    //
    // A `FramePace::Streaming` frame spends exactly one stage and then draws,
    // so the world appears and its lighting arrives over the next few frames.
    // A `Complete` frame runs all of them back to back, in this order, which
    // is the order the un-staged function always ran them in — that is what
    // keeps every suite, thumbnail, capture and selftest byte-identical.
    enum class GiBuildStage : unsigned char {
        Idle,          ///< no staged build in flight
        ProbeScout,    ///< one photograph of the space, to place the grid in
        ProbeFit,      ///< upstream's placement over every candidate, then keep/drop
        ProbeFinish,   ///< clamp, re-create at the real resolution, the closing capture
        Field          ///< the irradiance field and the volume bookkeeping
    };
    // ---- PHOTON: the camera-centred cascade scheduler (PHOTON_SPEC P0) ------
    //
    // N camera-centred rasterising PhotonVoxelizer + PhotonVoxelLighting pairs, chained
    // through PhotonVoxelLighting::addCascade on the innermost one, scheduled BY US.
    // Upstream's VctCascadedVoxelizer was never used and is deleted from our fork
    // (ATOM-VOXEL-2, with VctImageVoxelizer): it hard-wired
    // VctImageVoxelizer (measured in spikes/photon-s1 to reproduce none of the
    // rasteriser's bounce), it rebuilds every dirty cascade in one frame with
    // no budget, and its buildRelative has no guard against a camera jump
    // longer than a cascade (three GPU losses in that spike).
    //
    // Cascade 0 IS mVctVoxelizer/mVctLighting — the head of the chain, the
    // object every pass binds (PhotonPassBinding) — so every existing binding, teardown, status
    // and irradiance-field rule keeps working unchanged; mVctCascades[0]
    // mirrors those two pointers and 1..N-1 are owned here.
    /// What a voxel gather is asked (GpuVoxelGather.h's params, in engine terms).
    struct VoxelGatherInputs {
        float cell = 0.0f;          ///< the volume's cell, metres (the level rule's sample)
        float tolerance = 0.0f;     ///< kCascadeLodCellFraction; 0 = level 0 always
        bool  lod = false;          ///< walk the level rule
        const std::vector<uint32_t> *budgetMask = nullptr;   ///< the budget's pick, or none
    };
    /// What one view of this scene can show (OgreView::syncPhotonView's report,
    /// every frame; a detach forgets the view).
    struct PhotonViewShape {
        bool passes = false;        ///< its chain carries the photon passes (the post-chain shape)
        bool rayReflect = false;    ///< ...and traces reflections (Hits)
        bool probeGather = false;   ///< ...and gathers screen probes (ScreenProbes)
        /// ...and draws both eyes (a headset's view, ChainDesc::stereo): its photon
        /// pass is instanced-stereo, and Ogre's voxel and probe visualizers are
        /// low-level materials the pin's stereo scheme does not serve (no per-eye
        /// matrix in their vertex programs) — Voxels and Probes refuse while one
        /// is live (photonViewRefusal) and its listener never draws them.
        bool stereo = false;
    };
    /// THE PROBE CACHE'S STALE SET (FIX WAVE B2; ENGINE_CACHE_POLICY_SPEC P1).
    /// One entry per probe, rebuilt with the grid. `sweepPending` is true while
    /// the probe is STALE — owes a capture because an input changed
    /// (staleProbeGrid) — and the budget spends only on those, which is what
    /// makes "every probe within ceil(probes / budget) frames of a change" a
    /// guarantee and a still scene free. (It no longer refills when it empties:
    /// that refill was the forever-sweep P1 removed.) `framesSinceUpdate` and
    /// the moved-cover test only decide the ORDER of the catch-up.
    struct ProbeSlot {
        bool     sweepPending = true;
        unsigned framesSinceUpdate = 0;
        /// WHY this probe is stale — carried from staleProbeGrid to the frame
        /// that actually captures it, so the render-loop monitor records a
        /// probe capture with the input change that justified it (or `None`).
        /// Costs one byte per probe and is written on paths that already
        /// touch the slot.
        GiStaleReason staleReason = GiStaleReason::None;
    };
    /// THE ONE GI SCHEDULER'S STATE (U0 3c — the mirror's debounce, its 19 declarations, moved here and reduced to
    /// what it decides; PhotonComponent::plan() takes it at EU-2's stage 4). Every count is in environment FRAMES —
    /// records that carried the scene's GI — never wall time (COLDGI-1).
    struct GiPlan {
        bool pushed = false;                ///< a configuration has been applied (the scheduler is running)
        bool pendingRefresh = false;        ///< a geometry or material change waits for the stability window
        /// A mobility CLASS FLIP of an item the GI had already seen (setNodeMovable): its geometry move is ADOPTED,
        /// never armed (the item is GI geometry either way: the flip moves no voxel - PHOTON-7 stage 8A).
        bool mobilityFlipped = false;
        unsigned stableFrames = 0;
        /// The engine frame the scheduler last ran on (giWriterFrame): a frame that drained NO record of the
        /// scene is an environment frame in which nothing changed, and planFrame runs the scheduler for it
        /// (ENGINE-UPGRADE-2B stage 4: a screenshot's settle drains none, and its pending re-solve must land).
        unsigned long long frame = ~0ull;
        unsigned long long geometrySig = 0, materialSig = 0, refreshSerialSeen = 0;
        unsigned long long pushes = 0, resolves = 0;
        /// HOW LONG IS STILL: 15 environment frames with no change before one re-solve (a 250 ms window at 60 Hz).
        static constexpr unsigned kStableFrames = 15u;
    };
    /// The scroll scratch's deleter (PhotonGi.cpp): the type is complete there only.
    struct ScrollScratchDelete { void operator()(Ogre::PhotonVoxelScroll *scratch) const; };
    struct VctCascade {
        Ogre::PhotonVoxelizer *voxelizer = nullptr;   ///< owned, except [0]
        Ogre::PhotonVoxelLighting  *lighting  = nullptr;   ///< owned, except [0]
        float        halfSize   = 0.0f;
        Ogre::uint32 resolution = 64u;
        float        stepCells  = 4.0f;
        /// The lattice cell this cascade is centred on (integer coordinates in
        /// units of `step`), and the world centre that resolves to.
        long long    latticeX = 0, latticeY = 0, latticeZ = 0;
        Ogre::Vector3 centre = Ogre::Vector3::ZERO;
        bool         built   = false;
        /// THIS CASCADE'S FEED (ATOM P4b): the records a gather writes on the
        /// device and this cascade's voxeliser reads, the ranges, and the readout
        /// of what it voxelised. ONE PER CASCADE so a rebuild can never overwrite
        /// records another cascade's recorded dispatches are about to read. Owned
        /// by pointer so the vector of cascades can move without copying buffers.
        /// `itemsAttached`, `itemsStale` and `attachedItems` are GONE: nothing is
        /// attached any more (the gather re-reads every predicate from the GPU
        /// scene on every rebuild), so there is no set to hold, stale or compare.
        std::unique_ptr<detail::VoxelFeed> feed;
        /// WHAT THIS CASCADE VOXELISED - items, attach set, levels, triangles - is
        /// no longer a CPU member: it is the feed's READOUT, counted on the device
        /// as the records were written and read by giStatus (`VoxelFeed::reading`).
        /// This cascade is BEHIND the camera and owes a rebuild — a flag, not a
        /// queue: a rebuild always happens at the CURRENT camera, so owing two
        /// of them is the same as owing one.
        int          pending = 0;
        /// WHY it is pending — the reason the monitor row and the event carry.
        /// `Camera` for an ordinary scroll (E0's B12/D5), the edit's own reason
        /// when the dirty path marked it (G1), so a capture can separate the
        /// cost of walking around a scene from the cost of changing it.
        GiStaleReason pendingReason = GiStaleReason::Camera;
        /// THE TABLE THE REBUILD WILL READ (ENGINE-UPGRADE-ASYNC-3 stage 1). The GI step's Compute region
        /// reads the instance table the LAST frame committed, which does not carry an edit made since
        /// (the dirty path: a moved still, a spawn, a converted material). `editSince` = the writer
        /// frame of the first edit mark not yet voxelised, `editLast` = the latest: a cascade is rebuilt
        /// only once editSince is an earlier frame (its table carries that edit), and a rebuild in a
        /// frame that marked it again stays pending for the next (the table carries this frame's edit
        /// then). Under a drag: one rebuild a frame, one frame behind the pose. 0 = no edit mark.
        unsigned long long editSince = 0, editLast = 0;
        /// This cascade's queued rebuild came from the JUMP guard, not from an
        /// ordinary scroll — i.e. nothing of its old volume was reusable.
        /// Cleared when the rebuild is serviced, and counted there, so the
        /// counter is one per cascade per teleport rather than one per frame
        /// the camera spends far away.
        bool         jumped  = false;
        /// Consecutive failed rebuilds. One retry on the next frame, then the
        /// cascade stands down and waits for the camera to move again (round-2
        /// review F3) — a cascade that cannot build must not spend the frame's
        /// whole GI budget for ever and starve the ones that still can.
        unsigned     failures = 0;
        unsigned long long rebuilds = 0;
        /// THE ONE-WRITER LATCH (PHOTON-WRITER-1): the writer frame
        /// (`giWriterFrame()`) this cascade was last injected in. `injectCascade`
        /// refuses a second injection of one cascade inside one frame.
        unsigned long long injectedFrame = ~0ull;
        /// ...and the frame a WHOLE VOLUME's injection last ran (whole, or a delta with no boxes): it read every lamp
        /// as it stands, so a relight owed that frame is answered (relightAndFeedback).
        unsigned long long injectedWholeFrame = ~0ull;
        /// ...and the frame a WHOLE injection (no delta: a new placement, a first build) last ran: every voxel new, every
        /// card's indirect stale (PHOTON-7 stage 5, 5-1).
        unsigned long long wholeInjectedFrame = ~0ull;
        /// ITS LIGHT IS THIS PLACEMENT'S (PHOTON-7 stage 4): a rebuild at the same placement re-injects as a delta (the
        /// light the feedback built is kept); one at a new placement (or a first build) injects whole.
        bool lightPlaced = false;
        Ogre::Vector3 lightPlacement = Ogre::Vector3::ZERO;
        /// THE RELIGHT OWED (PHOTON-7 stage 4; relightAndFeedback): a lamp's spheres' part of this box (`relightBox`,
        /// world) or the whole volume (`relightWhole`: the sun, the host's relight), the direct term re-injected as a delta
        /// at the next writer point the one-writer latch allows; and the relights paid.
        bool relightOwed = false, relightWhole = false;
        /// THE INNER RE-MARCH OWED (PHOTON-7 stage 4): an outer cascade was rebuilt whole (an edit at its placement, a
        /// new placement) in a frame this one had already been injected in, so its marches read the outer's old cells -
        /// re-marched whole on the next frame (`relightWhole`), the latch allowing. The frame it was owed in; 0 none.
        unsigned long long remarchOwedFrame = 0ull;
        Ogre::Aabb relightBox = Ogre::Aabb::BOX_NULL;
        /// THE CELLS INJECTED UNJUDGED (GATHER-TRUTH-1 stage 1, the lead's ruling F1; injectCascade): the world box of an
        /// injection whose mark judge did not trace (the ray tier not ready) - its unjudged voxels took no light - owed to
        /// the next injection of this cascade, which judges them first (relightAndFeedback injects it when none comes).
        bool markOwed = false;
        Ogre::Aabb markOwedBox = Ogre::Aabb::BOX_NULL;
        /// ...and the owed cells' LANDINGS: the injections whose judge traced while cells were owed - their light arrives
        /// in that frame, a change of what every reader of the store reads (giLightingSerial folds it: a reflection's rest
        /// begun on the unlit store restarts there - rtreflect.hit_area_shadow's control under-read its spot by 10 %)
        unsigned long long markLandings = 0;
        /// THE REGION REBUILD'S DEBT (PHOTON-7 stage 8A; PhotonComponent::serviceRegions): the WORLD boxes whose geometry
        /// this cascade re-voxelises IN PLACE - the box's cells cleared and built from the GPU scene's table - at the first
        /// writer point after `frame` (the table that point reads is the one committed after the change). `mover`: the
        /// box is a MOVER's (a kGpuMover slot's swept box from the last closed list), under THE CONTRACT (it moves no
        /// rebuild count, no lighting serial, no chain owed); else an EDIT's (the dirty path's box: a still moved, an
        /// arrival, a hide, an edit), which keeps them. `material`: noted by material swaps alone (GiRegionKind::Material:
        /// an edit's contract, its activation its own box).
        struct RegionOwed { Ogre::Aabb box; bool mover = false; unsigned long long frame = 0; bool material = false; };
        std::vector<RegionOwed> regionOwed;
        /// ...and the DIRECT TERM'S RE-MARCH it owes because cascade `src` (this one or an outer one) re-voxelised `box`:
        /// the box's own cells (src = this cascade) and every voxel whose march toward a light reads it
        /// (innerRemarchRegion), as ONE delta injection at a writer point the latch allows.
        struct MarchOwed { Ogre::Aabb box; Ogre::uint32 src = 0; bool mover = false; };
        std::vector<MarchOwed> marchOwed;
        /// THE MOVERS A SCROLL IN FLIGHT SAW (stage 8A): its chunks were voxelised at the poses of their frames, so the
        /// union of every mover box that met the cascade during the flight is re-voxelised once more after the commit.
        Ogre::Aabb scrollMoverUnion = Ogre::Aabb::BOX_NULL;
        /// the region rebuilds served (every one; the movers' alone) and the cells they re-voxelised (cumulative), and
        /// the last one's CPU ms (GiStatus::CascadeStatus)
        unsigned long long regionRebuilds = 0, moverRegionRebuilds = 0, regionCells = 0;
        /// ...and the passes its own bounce took in their frames before its convergence (read back; cumulative and the last)
        unsigned long long regionBouncePasses = 0;
        unsigned regionBounceLast = 0;
        /// ...and the region rebuilds that recorded those passes (the host's count, cumulative)
        unsigned long long regionBounceRuns = 0;
        /// THE RELIGHT'S SWEEP (PHOTON-7 stage 4's hitch fix: the voxels a frame relights are the tier's count,
        /// GiQualityFacts::lightWorkFrames): the owed box is relit in slabs of 4-cell planes along z, one sweep from the
        /// cursor (`relightCursor`, the world z of the next plane; NaN = the box's first) round the box once
        /// (`relightSwept` planes so far; a change that grows the owed box restarts the count from the cursor, so a
        /// continuous drag sweeps round-robin and never starves the far planes), and the frames a relight was carried.
        float relightCursor = std::numeric_limits<float>::quiet_NaN();
        int relightSwept = 0;
        /// THE NEXT ROUND (PHOTON-7 stage 5's read A2): a change that arrives during a round never restarts it - what it
        /// touches is owed to the round after (`relightNext*`); and the relight's FLOOR CREDIT (voxels; GiQualityFacts::
        /// lightWorkFrames' floor law), accumulated every frame it owes until it pays a slab.
        bool relightNextOwed = false, relightNextWhole = false;
        Ogre::Aabb relightNextBox = Ogre::Aabb::BOX_NULL;
        unsigned long long relightCredit = 0;
        /// the voxels the spread relit (cumulative) and the credit's cap at the last owed frame: one 4-plane slab of the
        /// owed box or one floor, the larger (GiStatus::CascadeStatus, stage 5's read B1)
        unsigned long long relightVoxels = 0, relightSlab = 0;
        unsigned long long relightCarried = 0;
        unsigned long long relights = 0;
        /// The relight's sweeps that went round their owed box (a round completed: GiStatus' relightRounds).
        unsigned long long relightRounds = 0;
        /// THE FEEDBACK'S BOOKS (PHOTON-7 stage 4; GiStatus::CascadeStatus::feedback*): every brick at its next pass
        /// (`fbForce`: a whole injection, a same-placement rebuild), the frame of the last activation the CPU knows of
        /// (an injection, a listed region, a forced pass), the newest landed reading's frame and its bricks still active
        /// after it, and the cumulative counts: frames with a pass, bricks run, stops, resumes, saturated pass counts and
        /// readings.
        bool fbForce = false;
        unsigned long long fbActivatedFrame = 0, fbLastFrame = 0;
        unsigned fbLastActive = 0, fbLastOnPrior = 0;
        unsigned long long fbPasses = 0, fbBricksRan = 0, fbStops = 0, fbResumes = 0, fbSaturated = 0, fbReadings = 0,
                           fbCarried = 0, fbRefused = 0;
        /// THE BAND's r (MATERIAL-SWAP-1 stage 4): the last landed reading's a' (GiStatus::CascadeStatus::bandCodes)
        float        fbBandPrior = 0.0f;
        float        lastCpuMs = -1.0f;
        /// The camera position this cascade was last BUILT for. The scroll test
        /// quantises BOTH on an absolute world lattice of `step * (1 -
        /// kStepHysteresis)` metres and requires the camera to be the band past
        /// the plane it left (OgreGi.cpp) — the pin's `consistentCascadeSteps`
        /// reading with the hysteresis added, which is what keeps two cascades
        /// from stepping on different frames for the same metre AND what stops a
        /// head swaying on a plane from thrashing the chain. Because the lattice
        /// is absolute, `step()` is the SUPREMUM of the travel between rebuilds,
        /// not the distance between them.
        Ogre::Vector3 builtCam = Ogre::Vector3::ZERO;
        /// THE SCROLL IN FLIGHT (ENGINE-UPGRADE-U5 stage 1; PHOTON-7 stage 2). A camera scroll keeps the voxels
        /// and the light the new box shares with the old one and voxelises only the ENTERING SLAB into this
        /// cascade's slab-sized `scratch` (Ogre::PhotonVoxelScroll), cut into chunks of the volume's cells and
        /// spread over frames; at the commit the live store is shifted in place, the slab copied in and only
        /// then does this cascade's placement move. Until then the readers sample the old box, which is correct
        /// for where it is. `pending` stays raised for the whole flight (GI is not at rest while a scroll is owed).
        struct Scroll {
            /// One box of the TARGET volume's cells: [x, x + w) x [y, y + h) x [z, z + d), stored in the scratch
            /// at its slab's layout (PhotonVoxelizer::CellBox's storeAxis / storeBase).
            struct Chunk {
                Ogre::uint32 x = 0, y = 0, z = 0, w = 0, h = 0, d = 0;
                double units = 0.0;
                Ogre::uint32 storeAxis = 0;
                Ogre::int32 storeBase[3] = { 0, 0, 0 };
            };
            bool active = false;
            bool begun = false;          ///< the scratch is cleared for this scroll (PhotonVoxelScroll::begin)
            /// AN AXIS WAS CUT to the scratch's layers (planScroll): the commit leaves the cascade OWED, so the next
            /// scroll takes the remainder (it is below the step test's band: nothing else would ask for it).
            bool cut = false;
            /// An edit reached the target box outside the live one (noteScrollEdit): the chunks
            /// already built may hold the scene before it, so the scroll restarts.
            bool stale = false;
            long long lattice[3] = { 0, 0, 0 };    ///< the target placement, in cells
            /// The camera the target is placed for, per axis: the camera on a shifted axis (the box's centre where
            /// the shift was cut to the scratch), the cascade's own builtCam on an axis the scroll leaves.
            Ogre::Vector3 cam = Ogre::Vector3::ZERO;
            int shift[3] = { 0, 0, 0 };             ///< new lattice - old lattice, per axis
            /// THE BOX THE SCROLL KEEPS (the overlap, in the target's cells; the slabs are outside it).
            Ogre::uint32 keepLo[3] = { 0, 0, 0 }, keepHi[3] = { 0, 0, 0 };
            /// THE ENTERING SLABS (at most three, one per shifted axis): a box of the TARGET volume's cells
            /// [lo, hi), the axis it enters along and its first layer in the scratch (PhotonVoxelScroll::Slab).
            struct Slab { Ogre::uint32 lo[3] = { 0, 0, 0 }, hi[3] = { 0, 0, 0 }, axis = 0, layer = 0; };
            std::vector<Slab> slabs;
            std::vector<Chunk> chunks;
            /// chunks [frameEnd[f - 1], frameEnd[f]) are frame f's (frameEnd[-1] = 0).
            std::vector<size_t> frameEnd;
            size_t frame = 0;                       ///< frames already spent
            /// `editLast` when the scroll was planned: the dirty path marking this cascade since
            /// (its LIVE box was edited) makes the copied overlap stale.
            unsigned long long editMark = 0;
            double units = 0.0;                     ///< the whole slab's cost (the budget's units)
            size_t frames() const { return frameEnd.size(); }
        } scroll;
        /// THE AGE OF WHAT THIS CASCADE OWES (CASCADE-DRAG-STARVE-1, the lead's decision 7): the writer
        /// frame it became pending, or was last given a frame of work while it stayed pending (a scroll's
        /// chunk frame, a rebuild an edit of the same frame keeps owed). The scheduler serves the OLDEST
        /// first, so N pending cascades are each served within N frames - under a drag too. 0 = owes nothing.
        unsigned long long pendingSince = 0;
        /// THE LIVE STORE IS TORN (the reader's decision 11 a): a scroll's commit threw between its copies, so
        /// the live volumes are part target, part old box. Never scrolled from (a scroll copies them); only a
        /// whole rebuild clears it. Outside the placement's revert on purpose.
        bool liveTorn = false;
        /// A TORN STORE CLEARED (decision 14.8): its whole rebuild failed twice, so its volumes were set
        /// to empty and it stood down - CascadeStatus::tornCleared until a rebuild succeeds.
        bool tornCleared = false;
        /// The WHOLE rebuilds that failed while the store was torn (the commit that tore it not counted):
        /// at two the store is cleared and stood down (decision 14.8).
        unsigned tornRebuildFailures = 0u;
        /// STOOD DOWN AT THIS CAMERA STEP (decision 14.8): after a cascade's second failure the camera
        /// step test does not re-arm it until the camera reaches ANOTHER step cell of the hysteretic
        /// lattice (an edit still marks it). The stand-down's own promise - "until the camera moves
        /// again" - which the step test, measuring from the placement the failure reverted to, broke:
        /// a camera standing away re-armed the failing rebuild every other frame.
        bool held = false;
        long long heldAt[3] = { 0, 0, 0 };
        /// THE SCROLL'S SCRATCH (PHOTON-7 stage 2): `scrollLayers(...)` x res x res, built with the chain.
        std::unique_ptr<Ogre::PhotonVoxelScroll, ScrollScratchDelete> scratch;
        /// THE WORK LAW'S DOOR (PHOTON-7 stages 2 and 4; GiStatus::CascadeStatus): cumulative - the voxels the delta
        /// injections lit inside the slabs and outside them (the changed direct set; read back), the slabs' cells, the
        /// cells a commit's direct was computed over, the delta injections whose counts landed, and the voxels every delta
        /// MARCHED (read back: the work, changed or not - an outer commit's inner cascades', a lamp's).
        unsigned long long commitLitSlab = 0, commitLitBand = 0, commitSlabCells = 0, commitInjectCells = 0,
                           commitCounted = 0, deltaMarched = 0;
        unsigned long long scrolls = 0;        ///< camera scrolls committed by the slab path
        /// THE LAG (PHOTON-7 stage 2; GiStatus::CascadeStatus::lagLast/lagMax): the frame the camera's step test
        /// first owed this cascade a move (0 = none owed), and the frames from it to the rebuild that served it.
        unsigned long long lagFrom = 0, lagLast = 0, lagMax = 0;
        bool commitShaderAsked = false;   ///< the delta injection's permutation requested (its first whole build)
        /// THE PLACEMENT THE CHANGED-REGION LIST LAST HEARD OF (PHOTON-7 stage 3; listInjectionRegion): an injection at
        /// a placement it has not listed (a first build, a jump, a whole rebuild elsewhere) lists the whole box.
        bool regionListed = false;
        Ogre::Vector3 regionPlacement = Ogre::Vector3::ZERO;
        /// THE BRICK MASK'S READINGS (PHOTON-7 stage 3; harvestBrickMasks): the most each brick's two words read over the
        /// readings landed since the door last took them (a new placement starts it again), and the last reading's counts.
        std::vector<Ogre::uint32> brickUnion;
        Ogre::Vector3 brickOrigin = Ogre::Vector3::ZERO;
        Ogre::uint32 brickDims[3] = { 0u, 0u, 0u };
        unsigned brickUnionReadings = 0u;
        unsigned bricksDirectLast = 0u, bricksBounceLast = 0u, bricksActiveLast = 0u;
        unsigned long long brickReadings = 0u;
        /// NONDET-1's DETECTOR (gi.foreignDetect): the readings judged, the largest words (codes), the first over the bar
        float foreignDirectMax = 0.0f, foreignBounceMax = 0.0f;
        unsigned foreignDirectMaxBrick = 0u, foreignBounceMaxBrick = 0u;
        unsigned long long foreignReadings = 0u, foreignFirstFrame = 0u, foreignFirstSkipped = 0u;
        unsigned foreignFirstBrick = 0u, foreignFirstWord = 0u, foreignFirstCount = 0u;
        float foreignFirstCodes = 0.0f;
        unsigned long long signReadings = 0u, signFirstFrame = 0u;
        unsigned signFirstBrick = 0u, signFirstCount = 0u;
        float signFirstCodes = 0.0f;
        unsigned long long scrollFrames = 0;   ///< frames spent building scrolls' chunks
        float step() const { return stepCells * (halfSize * 2.0f / float(resolution)); }
        float cell() const { return halfSize * 2.0f / float(resolution); }
    };

    // --- THE INTERFACE: what the scene and the engine ask of it (ENGINE-UPGRADE-2B stage 2) ---
    // The reads (the arms, the parameters, the counters a status or a pass binds) and the
    // events (a lamp, a mobility flip, a structure edit closed, a material or texture the
    // scene changed). Nothing outside the component touches its state but through these.
    const GiParams &giParams() const { return mGi; }
    Ogre::ParallaxCorrectedCubemapAuto *pcc() const { return mPcc; }
    bool pccShadowed() const { return mPccShadowed; }
    Ogre::PhotonVoxelLighting *voxelLighting() const { return mVctLighting; }
    Ogre::PhotonIrradianceField *irradianceField() const { return mIfd; }
    size_t cascadeCount() const { return mVctCascades.size(); }
    Ogre::PhotonVoxelLighting *cascadeLighting(size_t i) const { return mVctCascades[i].lighting; }
    /// HOW MUCH of a staged arm build is still owed, and which stage is next
    /// (OPEN_COVER_SPEC §2.1, lane OPEN-COVER-2b). The public mirror of
    /// `mGiBuildStage`, which names the stage that will run NEXT — so `Field`
    /// is one stage from done and `ProbeScout` is four. Read once per frame while
    /// a world streams in, by the indicator and by the slow-frame line.
    unsigned giBuildStagesLeft() const {
        switch (mGiBuildStage) {
        case GiBuildStage::Idle:        return 0u;
        case GiBuildStage::ProbeScout:  return 4u;
        case GiBuildStage::ProbeFit:    return 3u;
        case GiBuildStage::ProbeFinish: return 2u;
        case GiBuildStage::Field:       return 1u;
        }
        return 0u;
    }
    GiArmStage giBuildStage() const {
        switch (mGiBuildStage) {
        case GiBuildStage::Idle:        return GiArmStage::None;
        case GiBuildStage::ProbeScout:  return GiArmStage::ProbeScout;
        case GiBuildStage::ProbeFit:    return GiArmStage::ProbeFit;
        case GiBuildStage::ProbeFinish: return GiArmStage::ProbeFinish;
        case GiBuildStage::Field:       return GiArmStage::Field;
        }
        return GiArmStage::None;
    }
    unsigned materialsAwaitingTexture() const { return unsigned(mMaterialsAwaitingTexture.size()); }
    /// The lighting arm's deferred builds over the scene's life, and whether one still owes the arm its whole rebuild
    /// (giDeferrable): OgreScene::noteFrameCompleteness's "a compute dispatch deferred" term.
    unsigned long long giDeferrals() const { return mGiDeferrals; }
    bool giDeferralOwed() const { return mGiDeferralRetry; }
    unsigned long long giRebuildCount() const { return mGiRebuilds; }
    unsigned long long giMaterialGeneration() const { return mGiMaterialGeneration; }
    /// Moves on every frame a bound texture that was still streaming became resident (settleTextureResidency): the
    /// hit decode reads the map from then on - the reflection's rest key folds it (PHOTON-2 round 2, G6).
    unsigned long long textureArrivals() const { return mTextureArrivals; }
    SunContactDesc sunContact() const { return mSunContact; }
    void setPhotonView(PhotonView view) { mPhotonView = view; }
    PhotonView photonView() const { return mPhotonView; }
    void setPhotonVoxelCascade(int cascade) { mPhotonVoxelCascade = cascade < 0 ? -1 : cascade; }
    int photonVoxelCascade() const { return mPhotonVoxelCascade; }
    // ---- THE CHANGED-REGION LIST (PHOTON-7 stage 3, AB S1; GiStatus.h GiChangedRegions; PhotonComponent.cpp) ----------
    /// A PRODUCER'S APPEND, at its point of the frame: a world box of `kind`. `cascadeMask` 0 = the cascades whose box
    /// meets it, taken at the close (a Slab names its own). At the cap the box MERGES into the entry of its kind whose
    /// margin grows least (the dirty path's metric) - never an overflow. An empty box lists nothing.
    void appendRegion(GiRegionKind kind, const Ogre::Aabb &box, uint32_t cascadeMask = 0u);
    /// THE INJECTION'S REGION (injectCascade, the one writer): a scroll commit's delta lists the boxes its direct was
    /// computed over (the faces the shift moved: the slab and its band; the whole box where it has none - the
    /// outermost, an inner cascade re-injected as a delta), a whole injection at a placement the list has not heard of
    /// the whole box; a light tick at a listed placement lists nothing (its cause is listed where it happened).
    void listInjectionRegion(size_t i, const Ogre::PhotonCommitLight *commit);
    /// Does a scroll commit's delta-injection shader come from the background compiler (and the commit wait for it)?
    /// Only in an asynchronous scene on a frame that owes no complete picture (PhotonGi.cpp).
    bool commitShaderAsync() const;
    /// THE BRICK MASKS' LANDED READINGS, folded (harvest, once a frame).
    void harvestBrickMasks();
    /// THE DOOR (Scene::takeGiBrickMask): cascade `cascade`'s folded mask in codes, and the fold started again.
    bool takeGiBrickMask(int cascade, GiBrickMask &out);
    /// "CANNOT SAY WHERE" (kGiRegionOverflow* bits): the sun, the sky, a change with no box.
    void noteRegionOverflow(uint32_t why) { mRegionOverflowOpen |= why; }
    /// A MOVER (the ray tier's moved or skin-posed slot, OgreEngine::listRayMovers): its swept box (kind Mover), and for
    /// a caster its sun shadow (kind MoverShadow, the same box: the header's toSun extrudes it) and its lamp shadows - the
    /// range sphere of each lamp whose range reaches the box, once a frame per lamp (kind LampShadow).
    /// `voxel`: the slot is a MOVER in the voxel store (kGpuMover - and GI-visible, or hidden: its last pose may be held)
    /// - its swept box is also the next frame's REGION REBUILD in every cascade it meets (PHOTON-7 stage 8A: movers are
    /// GI geometry, by region).
    void listMover(const Ogre::Aabb &swept, bool casts, bool voxel = false);
    /// A LAMP'S EVENT (OgreScene::listLampChange): its range sphere as listed last and as it stands - the old box joined
    /// with the new (a lamp that came or went lists the one it has).
    void listLamp(bool hadSphere, const Ogre::Vector3 &oldCentre, float oldRange, bool hasSphere,
                  const Ogre::Vector3 &centre, float range);
    /// THE CLOSE, once a frame per drawn scene before the submit (OgreScene::closeGiRegions): the masks, the sun's
    /// direction, the restart test against the last close, the GPU list written, the door's copy taken, the open list
    /// emptied for the next frame.
    void closeRegions();
    const GiChangedRegions &changedRegions() const { return mRegionsClosed; }
    /// THE ONE BUFFER EVERY CONSUMER BINDS (a const buffer, std140): a header uvec4 {count, overflow bits, restart,
    /// the frame's low word} and vec4 {toSun.xyz, sun ? 1 : 0}, then per region vec4 {lo.xyz, kind's bits} and vec4
    /// {hi.xyz, cascade mask's bits}. Null before the first close. Re-written at every close.
    Ogre::ConstBufferPacked *regionBuffer() const { return mRegionBuffer; }
    /// THE LIST's CLOSES (PHOTON-7 stage 8B, B1): counted (a reader reads each close once), with the GI writer's frame
    /// at the close - a cascade's brick mask whose clear was that frame holds the changes the list's frame made.
    unsigned long long regionCloseSerial() const { return mRegionCloses; }
    unsigned long long regionCloseFrame() const { return mRegionCloseFrame; }
    /// ...and the serial of the LAST close that carried an input (its list, a live brick mask, the field at work), judged
    /// at the next close (closeRegions): a gathering view that missed draws re-rests only past one (PHOTON-7 stage 8B).
    unsigned long long lastInputCloseSerial() const { return mLastInputClose; }
    /// THE FIELD AT WORK (PHOTON-7 stage 8B, B1): its integration, empties, restarts or refinements owed - the gather's
    /// cells that read its fallback resume while it is (rq_probe_resume.comp).
    bool fieldWideWorkOwed() const;
    /// An item the GI walk has seen changed its mobility class (setNodeMovable).
    void noteMobilityFlipped() { mGiPlan.mobilityFlipped = true; }
    /// Would an invalidation now cost a rebuild? (an arm is built and none is owed yet)
    bool giArmWouldRebuild() const { return !mGiCachesDirty && (mPcc || mVctVoxelizer || mIfd); }
    void markGiCachesDirty() { mGiCachesDirty = true; }
    void releaseSurfaceCache();
    /// PHOTON_UPDATE'S WORKSPACE (the GI workspace): the component's own, whenever the scene
    /// runs Photon (a GI mode, or the cards) — right after the card capture's when there is
    /// one. Null otherwise. The monitor times it.
    Ogre::CompositorWorkspace *updateWorkspace() const { return mUpdateWs; }
    /// THE PASS, gated and recorded (registerPhotonUpdatePass): owed when the cards' frame is.
    bool updatePassOwed() const;
    void recordUpdatePass();
    void countProbeGateCrossing() { ++mProbeGateCrossings; }
    /// A material whose bound texture is still streaming: parked for settleTextureResidency
    /// (once per material; the voxel half ORs in).
    void awaitTexture(MaterialId mat, bool voxelInput) {
        for (auto &e : mMaterialsAwaitingTexture)
            if (e.first == mat) { e.second = e.second || voxelInput; return; }
        mMaterialsAwaitingTexture.push_back({ mat, voxelInput });
    }
    /// A slot composed before the store converted its datablock: converted by the next build.
    void queueMaterialSlot(uint32_t slot) const { mVctPendingMaterialSlots.push_back(slot); }
    /// The scene's outermost structure edit closed: the invalidation it collected, once.
    void structureEditClosed();
    /// THE WALK, absorbed: the record of a walk that ran (OgreScene::ensureGiWalk returned true).
    void absorbWalk(const WalkRecord &w);
    /// The walk's inputs from the component's state.
    WalkInputs walkInputs() const { return WalkInputs{ mGi.dragMoverChannel, !mVctCascades.empty() }; }
    /// The environment moved (the sky, the ambient, the fog): every brick of the chain resumes the feedback (the sky
    /// enters the store in every pass's escape) and the list's sky overflow restarts every probe of the field (its
    /// rays escape to it: markFieldFromRegions; OgreScene::noteEnvironmentChanged applies the environment first).
    void noteEnvironmentChanged() {
        mGiFeedbackForceAll = true;   // every brick of every cascade: the sky is in every pass's escape (PHOTON-7 stage 4)
        noteRegionOverflow(kGiRegionOverflowSky);   // every sky-lit cache changed: the list cannot say where (PHOTON-7 stage 3)
    }
    // --- THE STEPS the scene and the engine call by name (the scene's GI interface forwards to
    // them; stage 2's plan() / harvest() take over the per-frame ones) ---------------------------
    // ---- Global illumination (PHOTON_SPEC.md; GI_SPEC.md phases 1-3 is its
    // ---- earlier spec, history like the Rayon name) ----
    // Instant Radiosity traces rays from ONE chosen light against the scene's
    // PBR items and plants point lights (LT_VPL) where the rays bounce.
    // The VPLs live in THIS SceneManager and ride its Forward+ clustered list —
    // nothing binds to the process-wide HlmsPbs, so IR never leaks into the
    // player/asset/preview scenes. (The sample's optional IrradianceVolume WOULD
    // be such a global binding — deliberately not used.)
    // VCT voxelizes the scene's PBR items over the GI bounds and cone-traces the
    // result; the hybrid adds a parallax-corrected cubemap probe grid whose
    // reflections blend with VCT's by distance (HlmsPbs PccVctMinDistance).
    // Every scene's arms are its own: the PBS pass of a scene binds that scene's
    // PhotonVoxelLighting, field and grid, per pass (SceneGiBinding, above).
    bool setGlobalIllumination(const GiParams &p);
    bool setGiTuning(const GiParams &p);
    void refreshGlobalIllumination(GiRefreshReason reason);
    GiStatus giStatus() const;
    /// PHOTON-M3's readback: what the voxel lighting volume holds. Blocks on a
    /// flush and a whole-volume download — a test and tool path (Engine.h).
    GiVoxelStats giVoxelStats(int cascade);
    bool giFieldAtlas(GiFieldAtlas &out);
    /// `part`: 0 the whole door (Scene::giVoxelVolume), 1 the light alone (giVoxelLight), 2 the half store (giVoxelHalves), 3 the direct term alone (giVoxelDirect)
    /// `worldLo` / `worldHi` (both or neither): only the level-0 texels of the cells that world box reaches are downloaded and decoded
    bool giVoxelVolume(int cascade, GiVoxelVolume &out, int part = 0, const float *worldLo = nullptr,
                       const float *worldHi = nullptr);
    /// Scene::giHalfStoreWords: level 0 of the half light as stored (its RGBA16F words, no decode; a stalling readback).
    bool giHalfStoreWords(int cascade, std::vector<std::uint16_t> &out);
    bool giFeedbackBricks(int cascade, GiFeedbackBricks &out);
    /// AT A RAY TIER THE PROBE GRID IS NOT BUILT (PHOTON-F12-PCC; OgreGi.cpp).
    /// `probeGridByRays` is the rule — the tier's facts say its reflections
    /// are traced (GiQualityFacts::rayReflections) AND this scene traces on
    /// this machine (rayTracingResolved), the gather's own shape — and
    /// `probeGridWanted` is the one question every grid path asks: the hybrid,
    /// and not a ray tier.
    bool probeGridByRays() const;
    bool probeGridWanted() const;
    /// One probe's shadow-node bytes when this grid's captures are shadowed, else
    /// 0 (PCC-BUDGET-2: OgreEngine::probeShadowNodeBytes at the live settings).
    unsigned long long probeShadowBytes() const;
    /// ...and the grid such a tier does not build, taken down (OgreGi.cpp).
    void dropProbeGridByRays();
    /// THE LIGHTING SERIAL the gather's settled history counts from
    /// (PHOTON-GATHER-1d, OgreGi.cpp): folded from the light-write serial and
    /// from what moves when an injection LANDS (the chain's settles, each
    /// cascade's rebuilds and lattice cell).
    unsigned long long giLightingSerial() const;
    /// What breaks a reflection's rest view-wide: the lighting writes and edits its rays read, never a move
    /// (OgreRayQuery.cpp; the reflection's rest key, PHOTON-2 F5, round 2 G6).
    unsigned long long reflectionReadsKey() const;
    /// The READERS' HOLD is owed to the surface cache (SurfaceCache::restHoldOwed; R3's ruling): the gather and the
    /// reflection rest, but do not hold, until the stop's one decision and its work are done and no relight's report is
    /// still in flight (a relight's visibility is read back late: neither reader holds over an unread change).
    bool readersHoldOwed() const;
    /// The GI chain's own owed work (GiStatus::giAtRest's predicate, PhotonGi.cpp): a rebuild or re-solve pending, an
    /// injection owed, the field's integration or refinements owed.
    bool giInputsOwed() const;
    /// The chain's own owed work, the field aside (GiStatus::chainOwed; giInputsOwed = it or the field busy).
    bool chainWorkOwed() const;
    /// EVERY MATERIAL EDIT the scene's writer reports (noteMaterialChanged), counted (ENGINE-UPGRADE-U5
    /// stage 3): the ray tier re-writes its alpha table only when this, its slots or its masks moved.
    unsigned long long materialEditSerial() const { return mMaterialEditSerial; }
    /// THE WHOLE RELIGHT (PHOTON-7 stage 4): every cascade's direct term re-injected as a whole delta at the next writer
    /// point and every brick resumed (an explicit refresh with nothing to mark; a host's ask). False with no chain.
    bool refreshGiLighting();
    /// The SAME contract for the hybrid's reflection-probe arm, and the fix for
    /// SHADOW_TOOLING_SPEC.md risk R3: when the probe captures are SHADOWED,
    /// every probe workspace instantiates JahshakaProbeShadowNode too, so deleting
    /// the definition under them leaves live CompositorShadowNodes pointing at
    /// freed memory. Reproduced as a SEGV in Hlms::preparePassHashBase
    /// (tests/shadow, mode r3) before this existed. Returns true when the arm
    /// was dropped and the caller must call the recreate below.
    /// THE SHADOW-ATLAS REBUILD'S GI HALF (PHOTON_SPEC G2). Drops exactly the
    /// WORKSPACES that instantiate the probe shadow node — each PCC probe's —
    /// and nothing else. The voxels, the cascade chain and
    /// the probes' own shapes survive: a shadow atlas growing on the 3rd, 5th or
    /// 9th casting lamp is shadow bookkeeping, not a statement about the scene's
    /// geometry. Returns false when this scene holds no such workspace.
    bool dropGiForShadowRebuild();
    void recreateGiAfterShadowRebuild();
    /// A TEXTURE THAT ARRIVED LATE IS A LATE PROBE INPUT (clean-2 lane,
    /// 2026-09-13). `setPbrTexture` stales the grid when the bind happens, but
    /// a texture is only SCHEDULED there: what the probes captured that frame
    /// was the stub, and the frame the pixels actually arrive is nobody's
    /// input. Materials bound to a not-yet-resident texture are parked here and
    /// re-noted on the frame the last of their textures becomes ready. Called
    /// once a frame per scene, right after the engine's texture drain; returns
    /// immediately (one empty() test) when nothing is parked, which is every
    /// frame after a scene has finished loading.
    void settleTextureResidency();
    /// Whether the GI flush should wait for a voxel-input texture that is still
    /// streaming (BOOTVOX-1). Counts the frames it has waited, so it is not
    /// const. See the definition in OgreGi.cpp.
    bool giVoxelTexturesPending();
    bool giEnvironmentPending();
    /// The GI arms hold by-pointer state (the material store's conversions, keyed
    /// on the datablock pointer; Instant Radiosity's caches), so every
    /// geometry/material/texture destroy path calls this BEFORE the object
    /// actually dies. The rebuild
    /// still happens ONCE at frame time (bursty destroys = one rebuild); the
    /// flush tears the whole arm down and re-voxelizes from the LIVE scene — or,
    /// under a cascade chain, marks only the cascades the change reaches (G1) —
    /// so a recycled pointer can never alias.
    void invalidateGiCaches() { invalidateGiCaches(nullptr, true); }
    /// ...with the world box the edit touched, where the call site knows it:
    /// that box is what decides which cascades owe a rebuild (G1). nullptr =
    /// "somewhere in the scene". A hide or a show (DRAG-1) calls this too: the
    /// item SET changed and every build's gather reads it off the GPU scene.
    void invalidateGiCaches(const Ogre::Aabb *where) { invalidateGiCaches(where, true); }
    /// `geometryVoxelsChanged == false` says NOTHING A VOXEL HOLDS MOVED — a
    /// LIGHT left the scene. No cascade owes a RE-VOXELISATION: a light is
    /// answered by a re-injection, which is what the dirty path does when
    /// nothing geometric is marked (G1). `kind`: the box's region kind (Edit, or a coverage-keeping material swap's
    /// Material: OgreScene::setNodeMaterial).
    void invalidateGiCaches(const Ogre::Aabb *where, bool geometryVoxelsChanged,
                            GiRegionKind kind = GiRegionKind::Edit);
    /// ...and "somewhere" for the VOXELISER (the whole chain owes its rebuild, for its own reasons) while the CHANGED-
    /// REGION LIST knows where: `listed` (an attach's item, a flip's, a subtree's or a mesh's wearers' box) is its Edit
    /// box, never an overflow - the list's law: overflow only for "cannot say where" (PHOTON-7 stage 3's read F3).
    void invalidateGiCachesListed(const Ogre::Aabb &listed);
    /// Called by Engine::renderOneFrame before rendering.
    void applyPendingGi();
    /// applyPendingGi as an ASYNCHRONOUS scene runs it (ASYNC-SHADERS-1): the lighting arm's
    /// compute permutations are never compiled in the frame. Under the fork's deferred
    /// dispatch a missing one goes to the background compiler and its dispatch is skipped;
    /// the arm built that frame is then not a result, and the arm is rebuilt whole once the
    /// background compiler has drained (the frames between draw what exists). A blocking scene
    /// runs applyPendingGi unchanged.
    void applyPendingGiDeferrable();
    /// Runs `work` (a lighting-arm build) under the deferred dispatch when the scene is
    /// asynchronous; a deferral owes the arm a whole rebuild (mGiDeferralRetry).
    void giDeferrable(const std::function<void()> &work);
    /// giDeferrable's deferral without its region: the frame's record runs it inside the Compute region.
    void deferDispatches(const std::function<void()> &work);
    /// The flush proper — what applyPendingGi was before the staged machine.
    void applyPendingGiFlush();
    /// Does this scene still owe a stage of a staged arm build? Read by
    /// Engine::framePaceOwesWork.
    bool giBuildOwesWork() const;
    /// Called by Engine::renderOneFrame once the frame's GI work is decided and
    /// before it renders: records how many probes this frame re-captures
    /// (GiStatus::probeCapturesLastFrame). `drawn` = a View draws this scene
    /// this frame (an undrawn scene's dirty probes do not render).
    void latchProbeCaptures(bool drawn);
    /// Called by OgreView each frame with its camera position: the PCC probe
    /// blend tracks the viewer. No-op unless the hybrid mode is live.
    void updateGiTracking(const Ogre::Vector3 &camPos, bool driverStereo);
    /// THE GI REGION (ENGINE-UPGRADE-2B stage 3): the spans of the frame Photon's compute
    /// dispatches are made in. photonDispatch counts a dispatch outside every one. A scope type,
    /// the ONLY door (its open/close are private); nesting counts once.
    /// ITS KIND (ENGINE-UPGRADE-ASYNC-3 stage 1): COMPUTE = the GI step at engine.pre (harvest ->
    /// plan -> record: the cascade update, the field's batch, the injections, the mips, the
    /// border mirrors), the compute-legal span - bracketed in the region row only
    /// (setPhotonRegionBracketCheck, gi.region_compute_only) - nothing graphics-only may be
    /// recorded in it, and its inputs are the ones a graphics region prepared before it (the
    /// material conversions, the partitions, the geometry rows: prepareGiInputs). GRAPHICS = the
    /// arm builds (applyPendingGiDeferrable and the verb-time builds) and the cards'
    /// photon_update pass: in order on the graphics queue, never bracketed. The OUTERMOST open
    /// decides; a Graphics region opened inside a Compute one is a defect (asserted).
    enum class RegionKind { Compute, Graphics };
    struct GiRegion {
        explicit GiRegion(RegionKind kind) { beginGiRegion(kind); }
        ~GiRegion() { endGiRegion(); }
        GiRegion(const GiRegion &) = delete;
        GiRegion &operator=(const GiRegion &) = delete;
    };
    /// True while the outermost open region is a Compute one.
    static bool inComputeRegion();
    /// Did the open Compute region dispatch anything through the door yet?
    static bool computeRegionDispatched();
    /// THE FRAME'S GI, in three parts (ENGINE-UPGRADE-2B stage 2): harvest the readouts that
    /// landed; plan the frame's work (every decision: the driving profile, the camera, the
    /// walk absorbed and the cascades it marked, the field's batch, the cascade step test and
    /// the ONE re-voxelisation); record it (stage 3 records it inside photon_update).
    void harvest();
    FrameWork planFrame(const Ogre::Vector3 &camPos, bool driverStereo);
    /// The authoritative camera and the driver's profile, at the frame's head (U4 stage 3; planFrame is after the
    /// scene graph): what they owe the pending flush is owed before it runs.
    void noteGiCamera(const Ogre::Vector3 &camPos, bool driverStereo, bool still, const GiEyePose *eyes,
                      unsigned eyeCount);
    void recordFrame(const FrameWork &w);
    /// Re-derives the Forward+ clustered depth-slice range from this camera and
    /// the scene's own extent (LIGHTING_FIX fix 8 / F-F1). Rate-limited AND
    /// hysteretic — `setForwardClustered` recreates the grid buffers, so it must
    /// never run per frame.
    void updateForwardPlusRanges(const Ogre::Camera *cam);
    /// How many lights this scene holds that Forward+ has to fit into its
    /// per-cell budget, and the budget itself (F-F2). See RenderStats.
    void forwardPlusLightCensus(unsigned &lights, unsigned &budget) const;
    /// Marks every probe of the grid stale — owed a capture the budget will
    /// spend over the next frames — and records why (P1/P6/P7). Cheap: flags
    /// only; nothing renders here. A no-op without a probe grid.
    void staleProbeGrid(GiStaleReason why);
    /// P7, materials: a visible material changed — stale the probes and, when
    /// the change reaches the voxelizer's conversion, bump the material
    /// generation (see mGiMaterialGeneration).
    void noteMaterialChanged(MaterialId id, bool voxelInputsChanged);
    /// A DATABLOCK OR TEXTURE THE MATERIAL STORE HOLDS IS DYING. `PhotonVoxelMaterial`
    /// keys its conversions on the datablock POINTER and a recycled address
    /// would alias.
    /// THE BY-POINTER ALIAS GUARD (MATERIAL-SWAP-GI-1, fork ad452604a+0338ca7f2+c4c80b5f7 (was 0081)): PhotonVoxelMaterial
    /// caches conversions by raw datablock pointer across builds, so a dying
    /// datablock is EVICTED from every live voxeliser's cache — no volume is
    /// re-voxelised for a death. With a null pointer (a caller that cannot name
    /// the datablock) it falls back to marking every cascade's voxels fresh.
    void noteGiDatablockDied(Ogre::HlmsDatablock *dying = nullptr);
    /// The movement quantum for one item's world AABB (a 64th of its own
    /// largest extent), and "did this AABB move by at least that much?". Shared
    /// by giGeometryKey and walkItems so the GI scheduler and
    /// the probe round-robin can never disagree about what moved.
    static float giAabbQuantum(const Ogre::Aabb &a);
    static bool  giAabbMoved(const Ogre::Aabb &before, const Ogre::Aabb &after);
    /// ...and "did the object move INSIDE its box by at least that quantum?" (localBoxCornersMoved: the item's local
    /// box carried by the recorded and the current world transform) - a rotation the box test cannot see.
    static bool  giPoseMoved(const Ogre::Aabb &local, const Ogre::Matrix4 &before, const Ogre::Matrix4 &after,
                             const Ogre::Aabb &boxBefore, const Ogre::Aabb &boxAfter);
    /// ...and "is it off that record at all?" - past float noise (the caster half's micro-metre test, on the box and on
    /// the corners): REST IS EXACT (walkItems: an item that came to rest off its record is marked once).
    static bool  giPastNoise(const Ogre::Aabb &local, const Ogre::Aabb &recBox, const Ogre::Matrix4 &recXform,
                             const Ogre::Aabb &box, const Ogre::Matrix4 &xform);
    /// Deletes every GI object. Safe to call twice; must run BEFORE the
    /// SceneManager dies (probe workspaces, GI camera).
    void teardownGi();
    /// THE ONE GI SCHEDULER (U0 3c; OgreGi.cpp): run by the drain once per record that carries the scene's GI.
    void plan(const FrameInputScene &part, bool pushed);
    std::string photonViewRefusal(PhotonView view) const;
    /// ONCE A FRAME PER DRAWN SCENE (renderOneFrame, after updateSurfaceCache):
    /// the scene half of the view — Ogre's voxel visualizer on the finest cascade
    /// that holds the camera (Voxels), Ogre's probe visualizer on the field
    /// (Probes), the cards' quads from the cache's table (Cards) — each put up,
    /// followed and taken down as the view and the GI arms move. Free when Off
    /// and nothing is up.
    void syncPhotonView();
    /// Every drawable down (the scene's teardown, before the GI arms and the
    /// SceneManager; idempotent).
    void releasePhotonView();
    /// `presents`: a view a person watches — a window, or a headset's eye pair (an
    /// offscreen target only because the runtime copies it); an editor's shot is
    /// neither and is forgotten here.
    /// The cards' frame: the cache built, fed and updated (engine.cards, once a frame).
    void updateSurfaceCache();
    void updateSurfaceCacheFrame(bool &built);
    /// THE CACHE RAYS' LAST WORLD SHELL, metres (PHOTON-7 stage 10, 10-1): the outermost cascade's guaranteed radius.
    float rayLastShellMetres() const;
    void notePhotonView(const void *view, bool presents, const PhotonViewShape &shape);
    bool readCardTexel(NodeId node, unsigned card, float u, float v,
                       CardSample &out);
    bool readCardRadiance(std::vector<CardRadiance> &out, unsigned long long &cacheFrame);
    bool readCardFaceDemand(std::vector<CardFaceDemand> &out, unsigned long long &cacheFrame);
    bool readCardAt(const Vec3 &world, const Vec3 &normal, CardSample &out,
                    NodeId onlyNode = 0);
    bool dumpCardAtlas(const std::string &prefix, std::string &err);
    /// THE MOVERS' SHADOW ON THE CARDS (PHOTON-CARDS-4) — the scene's in-frame
    /// answers to the cache (OgreGpuScene.cpp: the traced shadow-casting movers,
    /// the frame's moved set, the still casters a transform write moved) and the
    /// ray tier's trace and timestamps (OgreRayQuery.cpp).
    bool cardMoverFrame(CardMoverFrame &out);
    /// THE SCREEN-PROBE GATHER (GATHER-1a). Both are defined in
    /// OgreRayQuery.cpp — like the tier's own members, so that not one line
    /// of the ray tier lives in a TU that does not include Vulkan — and both
    /// answer for the SCENE, not for a view: the row is the project's and the
    /// machine's, and every view of the scene that carries a prepass gathers.
    ///
    /// With the row off the tier records no dispatch, the Component allocates
    /// nothing, the Hlms listener sets no property and no pixel moves.
    bool probeGatherWanted() const;
    /// The settle's key: the discontinuities only (OgreRayQuery.cpp).
    unsigned long long gatherRestartKey() const;
    /// HARD SUN CONTACT SHADOWS (PHOTON-RAYS-1). The row is stored here and
    /// read by the view (the chain's prepass) and the ray tier (the job);
    /// `sunContactWanted` is the row resolved against the machine, defined in
    /// OgreRayQuery.cpp beside `probeGatherWanted` for the same reason.
    void setSunContact(const SunContactDesc &d);
    bool sunContactWanted() const;
private:
    // THE REGION'S OPEN AND CLOSE: GiRegion is their only caller (a scope never leaves one open).
    static void beginGiRegion(RegionKind kind);
    static void endGiRegion();
    OgreScene &mScene;
    /// photon_update's workspace and what it renders through (it never draws): a 4x4 target,
    /// the camera addWorkspace asks for, its definitions.
    Ogre::CompositorWorkspace *mUpdateWs = nullptr;
    Ogre::TextureGpu *mUpdateTarget = nullptr;
    Ogre::Camera *mUpdateCamera = nullptr;
    std::string mUpdateNodeDef, mUpdateWsDef;
    /// Builds (or rebuilds, right after a fresh capture workspace) / releases it.
    void syncUpdatePass(bool afterNewCapture);
    void releaseUpdatePass();
    Ogre::Root *const &mRoot;
    Ogre::SceneManager *const &mSceneMgr;
    OgreEngine *const &mEngine;
    std::string &mError;
    // Photon's constants.
    static const size_t kGiCascadeDirtyBoxCap = 16;
    /// HOW STILL IS STILL. Ten frames — 1/6 s, chosen from the
    /// movement quantum rather than from taste: a box counts as moved when its
    /// AABB steps a 64th of its own largest extent (giAabbQuantum), so a 1 m
    /// object dragged as slowly as 20 cm/s still records a move about every
    /// fifth frame at 60 Hz. A settle shorter than that would let a slow drag
    /// spend captures between its own steps, which is the defect. It costs a
    /// single deliberate move (a scripted setPosition) ten frames of latency
    /// before its probes start catching up — against a sweep that already
    /// takes `probes / budget` frames (18 on the Mirror Room's grid).
    static constexpr unsigned kProbeMotionSettleFrames = 10u;
    /// THE CEILING ON A DEFERRAL (DRAG-1 round 2, F4). A drag ends; a KEYFRAMED
    /// object in play, a physics body settling, or a script that moves something
    /// every frame does NOT — and without a ceiling that is one endless gesture,
    /// so the probes would hold the pre-motion room for as long as it lasts and
    /// then pay a whole sweep at the end. One capture every N frames while the
    /// deferral holds keeps a long motion LIVE at a bounded price.
    ///
    /// N = 30 is derived from what a capture costs and from the sweep it feeds,
    /// not chosen: one capture is six faces at the tier's size with the probe
    /// shadow node recalculated on each, measured at about 4.3 ms (SMOKE-41), so
    /// one every 30 frames is 0.14 ms amortised — under 1 % of a 16.7 ms frame,
    /// against the 26 % the un-deferred rate was costing. And it is COMFORTABLY
    /// ABOVE the sweep length (18 frames on the Mirror Room's grid at the
    /// shipped budget of 1), which is the other half of the requirement: a
    /// ceiling below the sweep would spend a whole grid's worth of captures
    /// inside one gesture and be back where it started.
    static constexpr unsigned kProbeDeferredCaptureEvery = 30u;
    static const unsigned kGiVoxelTextureWaitFrames = 30u;
    static const unsigned kGiEnvWaitFrames = 8u;
    /// THE PHOTON CASCADE CHAIN, innermost first. Empty when no arm is built.
    /// [0] mirrors the scene's mVctVoxelizer/mVctLighting (NOT owned through here).
    std::vector<VctCascade> mVctCascades;
    std::unique_ptr<SurfaceCache> mSurfaceCache;
    /// The item slots the cache asked to be offered this frame (SurfaceCache::takeDemand, PHOTON-7 stage 5, 5-2).
    std::vector<uint32_t> mCardSlots;
    /// THE AUTHORITATIVE VIEW'S EYES (noteGiCamera), and the cards' demand's REFERENCE: the eyes' poses at the last
    /// change in what the rays can hit (CardSceneView::demandChanged - a displacement is measured from it, never per
    /// frame, so a slow walk still reopens).
    GiEyePose mGiEyes[2];
    unsigned mGiEyeCount = 0u;
    /// An eye left its reference pose by more than one card texel or one pixel's angle (the one displacement rule), or its
    /// FRUSTUM moved an edge by more than one pixel's angle (one card texel orthographic): PHOTON-7 stage 10-3, F2.
    bool eyesLeft(const GiEyePose *ref, unsigned refCount) const;
    GiEyePose mCardDemandRef[2];
    unsigned mCardDemandRefCount = 0u;
    /// ...and the scene's completion serial then (PublishedFrame::Completeness: the frame that becomes complete is a change
    /// of what the readers read, COLD-BOOT-1 item 3).
    unsigned long long mCardDemandRefCompletion = 0ull;
    /// The closed region list the cards' plan last took (its engine frame): each is taken once.
    unsigned long long mCardsClosedTaken = ~0ull;
    Ogre::PhotonVoxelMaterial *mVctMaterialStore = nullptr;
    /// Is the view that DRIVES GI a stereo (headset) one? It picks the tier
    /// table's VR column (GiViewProfile, V1-RIG item 4) and is written by the
    /// once-a-frame driver hook.
    bool mGiDriverStereo = false;
    std::vector<CardMoverRec> mCardMovers;
    uint32_t mCardMoverSlots = 0xFFFFFFFFu;
public:
    /// The last card walk's cost (inspect::SceneEcho::cardWalk).
    double             mCardWalkMicros = 0.0;
    unsigned           mCardWalkSlots = 0;
    unsigned long long mCardWalks = 0;
private:
    std::vector<CardCasterRec> mCardCasters;
    unsigned long long mCardUploadSerialSeen = 0;
    /// The lighting arm met a permutation still building (applyPendingGiDeferrable).
    bool mGiDeferralRetry = false;
    unsigned long long mGiDeferrals = 0;
    SunContactDesc mSunContact;
    /// The near/far the probe cameras were placed with — remembered so the
    /// workspaces above can be re-created exactly as they were (G2).
    float mProbeCamNear = 0.5f, mProbeCamFar = 500.0f;
    // ---- GI internals ----
    /// THE REFLECTION-PROBE GRID'S PLACEMENT REGION (a placement heuristic
    /// pending A9, never a lighting volume): the suite's pinned region, or
    /// (min == max) the world AABB of the placement-eligible GI items plus a margin.
    bool computeProbeRegion(Ogre::Vector3 &mn, Ogre::Vector3 &mx) const;
    /// Applies kProbeGridFitMax to an AUTOMATIC fit (see the long note in
    /// OgreGi.cpp): the region's largest axis may not exceed it, and the window
    /// that survives is centred on the content rather than on the union.
    /// Never called for a pinned region.
    void clampProbeRegion(Ogre::Vector3 &mn, Ogre::Vector3 &mx) const;
    /// The mean of the CENTRES of the GI items that fit inside `maxEdge` —
    /// "everything that is not scenery". False when the scene is only scenery.
    bool giContentCentre(float maxEdge, Ogre::Vector3 &centre) const;
    /// Builds the camera-centred cascade chain from scratch and binds it to
    /// HlmsPbs (see invalidateGiCaches). Where a probe grid is wanted, also
    /// places it over computeProbeRegion.
    /// TRUE when the arm was actually (re)built (see the definition): the
    /// chain-shape debt is cleared by a BUILD, never by a call.
    bool rebuildVct();
    /// Builds the ParallaxCorrectedCubemapAuto probe grid over `region` — the
    /// scene's own fitted box — and binds it with distance-blended VCT specular
    /// (PccVctMinDistance). Every candidate probe photographs its surroundings
    /// during the placement; the ones that saw nothing within twice their own
    /// region are DROPPED, and a grid left with none is not built at all (the
    /// sky stays the reflection source). See the long note on the definition.
    void buildPcc(const Ogre::Aabb &region);
    /// Where a staged build has got to. `Idle` outside one.
    GiBuildStage mGiBuildStage = GiBuildStage::Idle;
    /// True for the duration of ONE `rebuildVct` call that is allowed to park
    /// after the cascade arm instead of running the probe stages inline.
    bool mGiStageBuild = false;
    /// True while a stage is running, so the invalidation funnel does not
    /// abandon the build the stage is making.
    bool mInGiStage = false;
    /// The volume the staged probe stages are relative to — `rebuildVct`'s
    /// `aabb`, kept because the stages run in later frames.
    Ogre::Aabb mGiStagedVolume;
    /// Spends ONE stage of a staged arm build. Returns true when the build is
    /// finished (the stage machine is back to Idle).
    bool stepStagedGiBuild();
    /// The placement guard's reading after a probe update (gi.pccPlacementLights): `lightsBefore` = the scene
    /// manager's light count when the update began; `pcc` = the placement's own PCC (the Scout's temporary one), or
    /// null for the scene's (mPcc as it stands when the update ends).
    void notePccPlacement(size_t lightsBefore, const Ogre::ParallaxCorrectedCubemapAuto *pcc);
public:
    /// ...and after the frame's dirty-probe collection (decision 16.1): the light list's count, kept while the arm is
    /// on — a static probe's recapture culls lights through its own camera, so the list then holds its lamps too.
    void noteProbeCollection();
private:
    /// ...over ONE probe-update site (every updateAllDirtyProbes this component causes: the Scout, the Fit, the
    /// Finish, the re-capture after a shadow rebuild — decision 16.3), by scope.
    struct PlacementNote {
        PhotonComponent &c;
        const Ogre::ParallaxCorrectedCubemapAuto *pcc;
        bool on;
        size_t before;
        PlacementNote(PhotonComponent &pc, const Ogre::ParallaxCorrectedCubemapAuto *p);
        ~PlacementNote() { if (on) c.notePccPlacement(before, pcc); }
        PlacementNote(const PlacementNote &) = delete;
        PlacementNote &operator=(const PlacementNote &) = delete;
    };
    /// The probe grid's three stages. Each is `buildPcc`'s corresponding block,
    /// verbatim; `buildPcc` itself is the three of them in a row.
    void buildPccScout(const Ogre::Aabb &volume);
    void buildPccFit();
    void buildPccFinish();
    /// Milliseconds since the last phase split; restarts the clock.
    double pccPhaseSplit();
    /// What the three probe stages share, because they run in three frames when
    /// the build is staged. They were locals of the one function.
    bool                 mPccStageOk = false;     ///< the scout found a buildable grid
    Ogre::uint32         mPccNumProbes[3] = { 1u, 1u, 1u };
    Ogre::uint32         mPccProbeRes = 0u;
    Ogre::PixelFormatGpu mPccProbeFormat = Ogre::PFG_RGBA8_UNORM_SRGB;
    std::string          mPccWorkspaceName;
    /// scout, placement fit, keep/drop, re-create, closing capture.
    double               mPccPhaseMs[5] = { 0.0, 0.0, 0.0, 0.0, 0.0 };
    std::chrono::steady_clock::time_point mPccPhaseClock;
    /// Rewinds a staged build to its first stage because the world moved under
    /// it. Idempotent; see the definition for why it rewinds and does not stop.
    void restartStagedProbeBuild();
    /// Unbinds (if this scene owns the binding) and deletes the probe grid.
    void destroyProbeGrid();
    /// True when this scene should have a field: the toggle resolves on AND the
    /// mode is one that produces a PhotonVoxelLighting to feed it.
    bool ddgiWanted() const;
    /// Creates + initializes the field over the CURRENT voxel volume, converges
    /// it in one dispatch, binds it to every PBS pass (SceneGiBinding, read by
    /// PhotonPassBinding) and takes the process-wide binding. No-op (and unbinds) when ddgiWanted() is false. Called at the
    /// end of rebuildVct — a VCT (re)build invalidates the
    /// field entirely, which upstream answers with re-initialize, not reset.
    void buildIrradianceField();
    /// Unbinds (if this scene owns the binding) and destroys the field. Called
    /// first in teardownVct, and by buildIrradianceField before it rebuilds.
    void teardownIrradianceField();
    /// Spends the frame's convergence budget on an in-flight re-converge.
    /// No-op when the field is converged, when there is no field, or when the
    /// update budget is 0 (paused). Called once a frame from updateGiTracking.
    /// THE FIELD'S BATCH, planned and recorded.
    void planField(FrameWork &w);
    void recordField(const FrameWork &w);
    /// Per-axis PROBE COUNTS for a field over `size`, each a power of two
    /// (upstream only ASSERTS that, and the assert is compiled out of our
    /// release engine) and together kIfdTotalProbes. Fitted from the volume's
    /// ASPECT: upstream's 32x8x32 default bands visibly on a room-shaped volume
    /// because the Y spacing is twice the X/Z one (P0 spike §9b).
    static void ifdProbeCounts(const Ogre::Vector3 &size, Ogre::uint32 outCounts[3]);
    /// The probes-per-frame a re-converge may spend, given the update budget —
    /// clamped to the engine's dispatch rule. THE CLAMP IS MANDATORY, not
    /// defensive: `numRays = ppf * depthRes^2 * raysPerPixel` under
    /// `threadsPerGroup` dispatches ZERO work groups, which throws out of
    /// HlmsCompute::compileShader and terminates the process, and the assert
    /// that would have caught it is compiled out of a release-built Ogre
    /// (P0 spike §4). Returns 0 for a paused budget, meaning "do not call
    /// update() at all".
    static Ogre::uint32 ifdProbesPerFrame(const Ogre::PhotonIrradianceFieldSettings &settings,
                                          int updateBudget, Ogre::uint32 totalProbes);
    /// Clamps every probe's fitted PARALLAX SHAPE into `region`, per axis
    /// (FIX WAVE defect A2). buildEnd's 1x1 averaged depth readback overshoots
    /// badly whenever anything stands between a probe and the wall behind it,
    /// and a parallax box larger than the free space the grid was fitted to is
    /// never right. See the long-form argument on the definition.
    void clampProbeShapesToRegion(const Ogre::Aabb &region);
    /// Re-applies Forward+ clustering with the CURRENT budgets and the given
    /// depth-slice range. One funnel, so the two call sites (the range update
    /// and the probe-budget growth) cannot drift apart in their other seven
    /// arguments — they did not, and the way to keep it that way is to have one
    /// place where the arguments are written.
    void applyForwardClustered(float minDistance, float maxDistance);
    /// Grows the Forward+ per-cell cubemap-probe budget to hold `probeCount`
    /// (kCubemapProbeSlotsDefault says why). Returns true if the budget moved —
    /// which costs one Forward+ shader recompile, so it is deliberately
    /// quantised and monotonic.
    bool ensureCubemapProbeSlots(size_t probeCount);
    /// Spends this frame's probe-update budget on STALE probes only: picks the
    /// highest-priority stale probes and raises `mDirty` on them (FIX WAVE B2;
    /// ENGINE_CACHE_POLICY_SPEC P1 — a grid with nothing stale spends nothing).
    /// Called from updateGiTracking with the AUTHORITATIVE camera position; a
    /// no-op at budget 0.
    void updateProbeBudget(const Ogre::Vector3 &camPos);
    /// P7 hooks: does any item that probes (probeSeesItem) or the voxelizer
    /// (kGiGeometryBit) can see use this material?
    bool materialSeenByGi(MaterialId id, bool &voxelized) const;
    /// A hash of the GI gather's boxes — "is this the same content the current
    /// automatic volume was fitted to?" (OgreGi.cpp, lane ENGINE-7 item 2).
    static unsigned long long giContentSignature(const std::vector<Ogre::Aabb> &boxes);
    /// The rule noteMaterialChanged applies, as a QUESTION — so the batched
    /// settle in settleTextureResidency can ask it per material and act ONCE
    /// (F5: one probe stale and one material-generation bump per frame,
    /// however many textures arrived together).
    bool giMaterialChangeEffect(MaterialId id, bool voxelInputsChanged, bool &bumpVoxels) const;
    /// Builds the whole chain around `camPos` from scratch. Returns the item
    /// count (0 = nothing built).
    size_t buildCascadeArm(const Ogre::Vector3 &camPos);
    /// The resolved cascade table (GiParams::cascadeSet, else the tier table).
    std::vector<GiParams::GiCascadeDesc> resolveCascadeTable() const;
    /// One cascade's whole re-voxelisation at its current centre: region ->
    /// build -> ambient -> light. `reason` only labels the monitor row.
    /// FALSE when the build threw: the caller must then put the placement back,
    /// because the voxeliser's region (read live by the shader) has already
    /// moved and the voxels have not (audit B4).
    /// `placementCommitted` (out, optional) is set when the rebuild FAILED but
    /// the cascade's new placement must NOT be put back: the replacement
    /// voxeliser's `build()` had already succeeded and the lighting already
    /// reads it, so the voxels on the GPU describe the NEW region and reverting
    /// the region would point the shader at the new voxels through the old box
    /// (audit B4's defect, in reverse). See the failure paths inside.
    /// `scroll`: the rebuild is the COMMIT of cascade `idx`'s scroll in flight (its last chunks,
    /// the target copied into the live volumes, the placement moved) instead of a whole build at
    /// the placement the caller set (ENGINE-UPGRADE-U5 stage 1).
    bool rebuildCascade(size_t idx, GiStaleReason reason,
                        bool *placementCommitted = nullptr, bool scroll = false);
    /// THE PER-CASCADE DIRTY PATH (PHOTON_SPEC G1). An EDIT under the cascade
    /// arm, answered without tearing the chain down: the cascades the edit can
    /// be seen from are marked `pending` and spent by `updateCascades` ONE PER
    /// FRAME, with every voxeliser, texture and mesh-buffer upload KEPT. False
    /// when the chain cannot answer at all (no chain, or nothing built yet), in
    /// which case the caller takes the from-scratch `rebuildVct`.
    bool refreshCascadesFast(bool explicitAsk);
    /// THE ONE WRITER (PHOTON-WRITER-1): the ONLY call to
    /// `PhotonVoxelLighting::update` in the engine. Cascade `i` of the chain. The
    /// environment first, then the injection at the document's own bounce count
    /// with the scene's own ray march: one answer per volume, whoever asks
    /// (DRAG-1's rule, stated once). FALSE, and nothing written, when this
    /// cascade has already been injected in this writer frame — the latch is
    /// what makes "two writers on one volume in one frame" (render audit F3)
    /// impossible rather than avoided; a refusal is counted
    /// (GiStatus::chainInjectionRefusals) and every caller that can be refused
    /// leaves its work owed rather than dropped.
    /// `commit` (PHOTON-7 stage 2): a scroll's commit light - the direct term as a delta, the passes over a region
    /// (Ogre::PhotonCommitLight); null a whole injection.
    bool injectCascade(size_t i, const Ogre::PhotonCommitLight *commit = nullptr);
    static bool markOwedCells(const VctCascade &c, std::array<int, 6> &out);
    /// THE INNER RE-MARCH'S REGION (PHOTON-7 stage 4's read R4): the boxes of inner cascade `j`'s cells whose direct
    /// visibility march can read a change of outer cascade `idx` inside the world boxes `changed` (a commit's moved
    /// faces, a whole rebuild's edit) - into `light` (a delta, its boxes) and `world` (the same boxes in the world).
    /// False when no voxel of `j` can read one: nothing to march. `reserve`: boxes the caller adds after (an own commit's
    /// slabs) - the regions fold to the injection's count less them.
    bool innerRemarchRegion(size_t idx, size_t j, const std::vector<Ogre::Aabb> &changed, Ogre::PhotonCommitLight &light,
                            std::vector<Ogre::Aabb> &world, size_t reserve = 0u);
    /// Whether cascade `i` was injected in the
    /// current writer frame.
    bool injectedThisFrame(size_t i) const;
    /// THE WRITER FRAME: Ogre's frame number, which moves inside
    /// `_updateAllRenderTargets` — after every GI entry point of a frame (the
    /// mirror's push, `updateGi`, `applyPendingGi`) and before the next frame's.
    unsigned long long giWriterFrame() const;
    /// THE FRAME'S RELIGHT AND FEEDBACK (PHOTON-7 stage 4), at the writer point after the rebuilds: the list's lamps (and
    /// the sun, a sky change, the host's whole relight) re-injected as deltas where the latch allows, then the feedback's
    /// pass over every cascade that owes one (runFeedback: outermost first, then the accumulations and the rules).
    void relightAndFeedback();
    /// A relight owed to cascade `c` (the whole volume, or `part`): starts its round when none runs, else owed to the next
    /// round - a change during a round never restarts it (PHOTON-7 stage 5's read A2). Every site that owes a relight.
    static void oweRelight(VctCascade &c, bool whole, const Ogre::Aabb *part);
    void runFeedback(bool forceAll, unsigned long long frame, size_t forceInner = ~size_t(0));
    /// THE RELIGHT'S BUDGET LAW, one text for the frame's relights and the region rebuilds that carry a slab: the count,
    /// each owed cascade's floor, the pool.
    void relightBudgetNow(unsigned long long floorOf[8], unsigned long long &budget, unsigned long long &left) const;
    struct RelightSlab {
        int lo[3] = { 0, 0, 0 }, hi[3] = { 0, 0, 0 };
        int start = 0, end = 0, cursorPlane = 0, span = 0;
        unsigned long long area = 0, credit = 0;
    };
    enum class RelightTake { Answered, Carry, ShaderWait, Pay };
    RelightTake takeRelightSlab(size_t i, unsigned long long floorHere, unsigned long long left, bool shaderHold,
                                RelightSlab &s);
    unsigned long long paidRelightSlab(size_t i, const RelightSlab &s);
    static void relightAnswered(VctCascade &c);
    /// what the frame's region rebuilds paid of the relight's pool (their injections carried the slabs)
    unsigned long long mRelightRegionFrame = ~0ull, mRelightRegionSpent = 0ull;
    /// THE REGION REBUILDS (PHOTON-7 stage 8A), at the writer point after the slots' work: the last closed list's
    /// movers and the edits whose table has come, re-voxelised in place in every cascade they meet (voxeliseRegion),
    /// then each cascade's direct term re-marched over what they changed - its own cells and every voxel whose march
    /// reads them - as one delta injection where the latch allows.
    void serviceRegions();
public:
    /// THE FRAME'S LATE GI WORK (stage 8A): after the GPU scene's commit of this frame, before the region list closes
    /// (OgreEngine): the region rebuilds, the light changes and the feedback, the drag's photographs.
    void recordLate();
private:
    /// Cascade `idx`'s cells [lo, hi) of each box (at most eight, 4-aligned) cleared and voxelised from the table, the
    /// mip chains regenerated.
    void voxeliseRegion(size_t idx, const std::vector<std::array<int, 6>> &cells);
    /// THE REGION'S OWN BOUNCE in the frame it was rebuilt (A2): at most `passes` passes over its bricks, until their own
    /// convergence (the cascade's share of the voxel sides' ring: serviceRegions).
    void regionBounce(size_t idx, const std::vector<std::array<int, 6>> &cells, unsigned passes);
    /// THE CHAIN'S FEEDBACK WORK: a relight owed, or feedbackOwed() (a mover's activations included since 8B, B1).
    bool stillFeedbackOwed() const;
    /// A region debt of the CHAIN's (an edit's region rebuild or re-march not served yet): chain work owed.
    bool stillRegionOwed() const;
    void accumulateCardIndirect(const std::vector<char> *ran);
    /// The feedback's readings that landed (harvest): each cascade's active count and books, and the chain's REST.
    void harvestFeedback();
    /// The feedback owes work: a relight owed, an activation no landed reading answered, or active bricks.
    bool feedbackOwed() const;
    bool cascadeFeedbackOwed(const VctCascade &c) const;
    /// THE FIELD'S MARKS FROM THE CHANGED-REGION LIST (PHOTON-7 stage 5, 5-4): the last closed list, once.
    void markFieldFromRegions();
    unsigned long long mFieldClosedTaken = ~0ull;
    /// Records WHERE the scene changed, for the dirty path above. `box` is the
    /// region the edit touched (a mover's old box united with its new one, or a
    /// vanishing item's last box); nullptr means "somewhere" and marks the whole
    /// chain. A no-op unless a cascade chain is live, so every call site can
    /// call it unconditionally. NOT called at all where nothing a voxel holds
    /// moved — a light leaving the scene — which is what makes that a
    /// re-injection and nothing else.
    void noteGiCascadeDirty(const Ogre::Aabb *box, const Ogre::Aabb *listed = nullptr,
                            GiRegionKind kind = GiRegionKind::Edit);
    /// Marks every cascade whose box intersects the recorded dirty region (or
    /// all of them when the region is unknown) `pending`, and clears the region.
    /// `why` is the reason the monitor row will carry. Returns how many cascades
    /// it marked.
    size_t markDirtyCascadesPending(GiStaleReason why);
    /// The end of a drag gesture (MOVER-1): every promoted mover goes back to
    /// being still world, owing one cascade box and one probe stale between
    /// them. Called once a frame from updateGiTracking; a no-op with no movers.
    void   endDragGesture();
    /// THE SCHEDULER, called once a frame from updateGiTracking with the
    /// authoritative camera. Re-quantises every cascade, queues the ones that
    /// moved, and spends AT MOST ONE cascade's work this frame, the oldest owed first (ties: innermost).
    /// THE CASCADE STAGE, planned (the step test, the one re-voxelisation) and recorded.
    void planCascades(const Ogre::Vector3 &camPos, FrameWork &w);
    void recordCascades(const FrameWork &w);
    /// Destroys cascades 1..N-1 (cascade 0 is teardownVct's own business).
    void teardownExtraCascades();
    /// THE INSTANCE BUDGET'S PICK (GiParams::cascadeInstanceCap > 0) as a bit per
    /// instance slot, for the gather to test. The ONE CPU walk left on the voxel
    /// path, and only when the opt-in budget is on: its ranking (reach, size in
    /// cells, distance) is a partial sort, and a GPU top-K was not in this lane.
    void budgetMaskFor(const VctCascade &c, const Ogre::Vector3 &centre,
                       std::vector<uint32_t> &mask) const;
    /// What one cascade's gather is asked: the level rule's terms,
    /// the budget's pick (filled into `mask` when a budget is on).
    /// `centre`: the box the budget ranks for - the live one, or a scroll's target (the slab is
    /// gathered from the TARGET box's set, filtered by the chunks).
    VoxelGatherInputs cascadeGatherInputs(const VctCascade &c, std::vector<uint32_t> &mask,
                                          const Ogre::Vector3 *centre = nullptr) const;
    /// THE INCREMENTAL SCROLL (ENGINE-UPGRADE-U5 stage 1; PHOTON-7 stage 2; VctCascade::Scroll).
    /// planScroll: the target placement toward `camPos` (the shifts the cascade's scratch holds), the
    /// entering slabs and their chunks and frames - CPU only. False when the scroll cannot take the slab
    /// path (a shift of a whole box or more on an axis: a teleport, the whole rebuild's).
    bool planScroll(size_t idx, const Ogre::Vector3 &camPos);
    /// The next frame's chunks into the scratch (cleared first, on the first frame); with `commit`,
    /// then the live store shifted in place, the slabs copied in and the region moved. Throws.
    void stepScroll(size_t idx, bool commit, bool *committed = nullptr);
    /// The scroll dropped (an edit, a failure, a chain going away): the live store was never touched.
    void abortScroll(size_t idx);
    /// A TORN CASCADE WHOSE WHOLE REBUILD FAILED TWICE (decision 14.8): its live volumes set to empty and
    /// re-injected (the light re-derived from nothing), `tornCleared` set, counted. Bounded either way:
    /// the caller stands it down whatever this manages.
    void clearTornCascade(size_t idx);
    /// A STAND-DOWN'S HOLD at the camera's step cell (VctCascade::held).
    void holdCascade(VctCascade &c, const Ogre::Vector3 &camPos);
    /// An edit's box (null = everywhere), seen while a scroll is in flight: the target box it
    /// reaches is stale. Called beside every noteGiCascadeDirty.
    void noteScrollEdit(const Ogre::Aabb *box);
    /// Builds every cascade's scroll scratch (a GRAPHICS region: texture creations; the chain's build).
    void buildScrollScratches();
    /// Destroys them (the chain's teardown); a scroll in flight ends.
    void releaseScrollScratches();
    /// ONE VOXEL BUILD, fed on the device (ATOM P4b): the gather and the voxeliser's build over
    /// what the gather wrote. In a GRAPHICS region the inputs are prepared first, in order (the
    /// table composed, the materials converted, the partitions); in the COMPUTE region they are
    /// what the last graphics region prepared and the table the last frame committed.
    bool gatherAndBuild(detail::VoxelFeed &feed, Ogre::PhotonVoxelizer *voxelizer,
                        const VoxelGatherInputs &in);
    /// ...its gather alone (the voxeliser's octants: the whole box, or a scroll's chunks).
    bool gatherFeed(detail::VoxelFeed &feed, Ogre::PhotonVoxelizer *voxelizer,
                    const VoxelGatherInputs &in);
    /// How many items carry the GI geometry channel (the arms' existence test).
    unsigned countGiItems() const;
    /// A feed's LAST LANDED reading - never a request, never a wait (giStatus is
    /// read from the UI thread between frames). `reading.gather` says which gather.
    static const detail::VoxelReading &currentReading(detail::VoxelFeed *feed);
    void serviceVoxelReadouts();
    /// Destroys a chain that never finished building (nothing is bound yet, so
    /// cascade 0 belongs to it too). Returns 0 — it is a JAH_CATCH value.
    size_t abandonCascadeChain();
    /// Re-centres one cascade's region on ITS cell lattice around `camPos` and
    /// records the camera it was placed for. Does not voxelise.
    void recentreCascade(VctCascade &c, const Ogre::Vector3 &camPos);
    /// ...at a lattice the caller decided (a scroll's commit: the shifts it carried, PHOTON-7 stage 2), its
    /// placement taken from `builtCam`.
    void recentreCascadeAt(VctCascade &c, const long long lattice[3], const Ogre::Vector3 &builtCam);
    /// The camera cascade `idx` is placed for: `eyePos`, or under a placement pin the pin's (every placement decision
    /// reads it: the step test, the jump guard, a scroll's target and a rebuild's recentre).
    Ogre::Vector3 placementCam(size_t idx, const Ogre::Vector3 &eyePos) const;
    /// The cascade already stands on the lattice the camera asks of it (a move owed and taken back: W2).
    bool placedForCamera(size_t idx, const Ogre::Vector3 &eyePos) const;
public:
    /// THE PLACEMENT PIN (Engine.h Scene::setGiPlacementPin, a measuring door).
    /// The cascades' voxel digests (GiParams.h GiVoxelDigests), word-wise: Scene::requestGiVoxelDigests' render-thread half.
    void giVoxelDigests(GiVoxelDigests &out);
    void setPlacementPin(const GiPlacementPin &pin) { mPlacementPin = pin; }
private:
    GiPlacementPin mPlacementPin;
    /// The commits' work counts that landed (PHOTON-7 stage 2, the work law's door).
    void harvestCommitCounts();
    /// The frames a scroll's commit waited for its delta injection's shader (built in the background).
    unsigned long long mCommitShaderWaits = 0;
    unsigned long long mRelightCount = 0;   ///< the relight's count at the last owed frame (GiStatus::relightCount)
    /// THE FEEDBACK'S CHAIN STATE (PHOTON-7 stage 4): a whole relight owed (refreshGiLighting), every brick of every
    /// cascade owed a pass (a sky change), the feedback owed at the last harvest, its RESTS (the frames it stopped owing:
    /// the chain's radiance finished moving - folded into the lighting serial and the cards' indirect signature, C5,
    /// until stage 5 replaces it), and an outer commit's inner cascades whose marches no moved face reaches (D4: no delta).
    bool mGiRelightAllOwed = false;
    bool mInjectingRelight = false;
    unsigned long long mForeignArmedFrame = 0u;   ///< NONDET-1: the frame gi.foreignDetect came on (0: off)
    bool mJacobiOn = false;           ///< the measuring door gi.bounceJacobi was on at the last writer point   ///< the injection in progress is a relight (its region is the list's Lamp already)
    bool mGiFeedbackForceAll = false;
    bool mGiFeedbackOwedLast = false;
    /// THE MOVERS' REGION LIST (stage 8A): the frame's voxel movers' swept boxes (listMover with `voxel`), what the
    /// frame's late GI work re-voxelises (recordLate: after the GPU scene's commit).
    std::vector<Ogre::Aabb> mMoverVoxelOpen;
    /// THE LATE WORK OWED (stage 8A, ruling (a)): the GI step ran this frame (recordCascades) and its region rebuilds,
    /// light changes and feedback wait for the frame's table (recordLate); whether the step spent its general slot.
    bool mLateOwed = false, mLateSpent = false;
    unsigned long long mGiFeedbackRests = 0;
    unsigned long long mInnerMarchesSkipped = 0;
    /// ...and those an inner cascade latched in its outer's commit frame OWES to the relight path (stage 4's read R1).
    unsigned long long mInnerMarchesOwed = 0;
    /// The irradiance field's pass-buffer block (JahIfd_piece_ps.any).
    void          pushIfdState(const Ogre::uint32 numProbes[3]);
    /// THE FIELD'S WINDOW STEPS WITH THE EYE (PHOTON-7 stage 5, 5-5; decoupled from cascade 0's commits): once a
    /// frame, before the field's work - a whole probe spacing from the window's centre on an axis, the window SCROLLS
    /// one plane that way (PhotonIrradianceField::scrollWindow: the planes that stay keep their probes, the entered
    /// plane is invalidated and integrated fresh in the GUARD BAND, the window's outer plane no reader reads); a jump
    /// of several spacings scrolls them at once; a jump of the whole grid, or cascade 0's size changed (a tier), is a
    /// RE-PLACEMENT (placeField). A placement pin holds the window where it says.
    void          stepFieldWindow(const Ogre::Vector3 &eye);
    /// THE FIELD RE-PLACED at `origin` (the authored box's corner, on the field's world lattice) over `size`: nothing
    /// kept (PhotonIrradianceField::setFieldVolume: every probe invalidated, the whole grid integrated fresh at the
    /// budget - inline when paused).
    void          placeField(const Ogre::Vector3 &origin, const Ogre::Vector3 &size, GiStaleReason reason);
    /// The field's authored corner for an eye-centred window over `size`, on the field's WORLD LATTICE (a multiple of
    /// its probe spacing per axis - so the probes stand at the same world points whatever path led there: L1).
    Ogre::Vector3 fieldOriginFor(const Ogre::Vector3 &eye, const Ogre::Vector3 &size, const Ogre::uint32 counts[3]) const;
    /// The GI items' world AABBs after the exclude flag and the extent-outlier
    /// trimming: the one place that decides which objects place the probe grid.
    std::vector<Ogre::Aabb> giItemBounds() const;
    /// The same list BEFORE the outlier trim — every GI item's world AABB as it
    /// is.
    std::vector<Ogre::Aabb> giItemBoundsRaw() const;
    /// Records (or clears) mProbeFitVolume after a placement. `fitted` is what the
    /// AUTO path resolved; a suite's pinned region clears the record instead.
    void noteProbeFitVolume(const Ogre::Aabb &fitted, bool automatic);
    /// True when a suite pinned the probe region (min != max).
    bool probeRegionPinned() const;
    /// Unbinds from HlmsPbs (when this scene owns the binding) and deletes the
    /// PCC, PhotonVoxelLighting and PhotonVoxelizer, in that order. Safe to call twice;
    /// must run BEFORE the SceneManager dies.
    void teardownVct();
    /// THE FAR-FIELD PROXY, AS APPLIED (ATOM stage 1): the scene's
    /// `GiParams::cascadeVoxelLod` met with the run-wide diagnostic latch,
    /// resolved once per `setGlobalIllumination` and reported as
    /// `GiStatus::cascadeVoxelLod`. Kept apart from `mGi` on purpose — `mGi`
    /// must keep comparing equal to what the document pushes.
    bool mCascadeVoxelLod = true;
    // VCT arm (null unless a VCT mode is live). Teardown order within the arm:
    // unbind HlmsPbs -> PCC -> PhotonVoxelLighting -> PhotonVoxelizer, all before the
    // SceneManager (probe workspaces and the GI camera live in it).
    Ogre::PhotonVoxelizer               *mVctVoxelizer = nullptr;
    Ogre::PhotonVoxelLighting                *mVctLighting  = nullptr;
    /// The scheduler's counters, reported through GiStatus. CUMULATIVE over the
    /// scene's life, which is what Types.h has always said they are: a rebuild
    /// of the arm (a settle, an edit, an atlas change) must not reset them, or
    /// any reading that spans one is a reading of nothing (audit B9). Only
    /// teardownGi — GI switched off, or the scene dying — clears them.
    unsigned long long mCascadeFullRebuilds = 0;
    unsigned long long mCascadeDeferrals = 0;
    unsigned long long mCascadeDirtyMajority = 0;
    /// Scrolls dropped before their commit (an edit reached them, or a step threw) - cumulative.
    unsigned long long mCascadeScrollAborts = 0;
    unsigned long long mCascadeTornCleared = 0;   ///< GiStatus::cascadeTornCleared
    unsigned long long mMaterialEditSerial = 0;
    /// One log line per scene for a cascade rebuild that threw (B4).
    bool mCascadeFailureLogged = false;
    /// WHERE THE SCENE CHANGED SINCE THE CHAIN LAST ANSWERED FOR IT (G1) — the
    /// union of each mover's old and new world AABB (the movement scan's own
    /// boxes) plus the box of every edit that carried one. A cascade is marked
    /// `pending` only when its own box intersects one of these, which is what
    /// makes dragging a chair in one corner cost the cascades that can see the
    /// chair and nothing else.
    ///
    /// BOUNDED BY MERGING, NOT BY GIVING UP (PHOTON audit F14, 2026-09-18). Past
    /// `kGiCascadeDirtyBoxCap` the list used to collapse into
    /// `mGiCascadeDirtyAll` — "the scene changed everywhere" — on the reasoning
    /// that a scene changing in sixteen places is one the whole chain has to
    /// answer for anyway. That reasoning is wrong for the commonest case there
    /// is: SEVENTEEN OBJECTS SETTLING IN ONE CORNER (a physics pile, an animated
    /// set, a crowd) produce seventeen SMALL boxes a metre apart, and answering
    /// "everywhere" marks every cascade out to the horizon, so the chain
    /// rebuilds one cascade per frame for as long as they keep moving — the
    /// exact cost the per-cascade path exists to avoid, reached by having TOO
    /// MUCH information rather than too little.
    ///
    /// At the cap a new box is therefore MERGED into the existing entry whose
    /// MARGIN (the sum of its extents) grows least — the R*-tree's metric, and
    /// deliberately not the volume: this engine's boxes go FLAT, a Plane's world
    /// AABB has zero height, and under a volume metric every coplanar box merges
    /// at zero growth however far apart it is (a floor of moving planes
    /// coalesces into one scene-spanning slab — conservative, never wrong, and
    /// the exact opposite of the point). See noteGiCascadeDirty. The list stays
    /// bounded, the description stays conservative in the only direction that is
    /// safe — a merged box covers everything both boxes did — and seventeen
    /// crates in a corner stay a corner. `mGiCascadeDirtyAll` survives for the
    /// one statement that really is scene-wide: a null box, i.e. "somewhere, I
    /// cannot say where".
    std::vector<Ogre::Aabb> mGiCascadeDirtyBoxes;
    /// THE RUNNING UNION of the boxes noted since the list was last emptied, the sum of the list's own volumes, and
    /// whether the list has collapsed to the union (noteGiCascadeDirty; U4 decision 12.2).
    Ogre::Aabb mGiDirtyUnion;
    double     mGiDirtySumVolume = 0.0;
    bool       mGiDirtyCollapsed = false;
    /// THE LIST HOLDS A BOX NO SINGLE NOTE MADE — the collapsed union or a cap merge (decision 22.2): the mark tests the
    /// members instead once a cascade has been re-placed since the list began.
    bool       mGiDirtyListMerged = false;
    unsigned   mGiDirtyReach = 0u;   ///< the OR of the list's members' cascade reaches (the collapse's guard)
    /// ...the reach's premise, kept for the mark (decision 16.4): the boxes the collapsed union stands for (the list
    /// at the collapse, then every box merged into it), and the cascades' placement serial when the list began — a
    /// cascade re-placed before the mark has the members tested against it, so the union never marks a cascade no
    /// member reaches.
    std::vector<Ogre::Aabb> mGiDirtyMembers;
    /// ...each member's kind, Material (a coverage-keeping swap's) or not: a marked box is a Material region only
    /// when no other member meets it (markDirtyCascadesPending); the count of the Material members
    std::vector<char> mGiDirtyMemberMaterial;
    size_t mGiDirtyMaterialMembers = 0;
    /// THE LIST EMPTIED, everywhere it is (decision 18.1): the boxes, the scene-wide flag, and the union's state and
    /// members with them — a collapsed union never outlives its list.
    void clearCascadeDirty();
    void clearCascadeDirtyUnion();
    unsigned long long      mGiDirtyPlacementSerial = 0ull;
    /// Moves whenever a cascade's placement does (recentreCascade, its revert, a rebuilt or torn-down chain).
    unsigned long long      mGiPlacementSerial = 0ull;
    bool mGiCascadeDirtyAll = false;
public:
    /// THE PLAN'S LOG (ENGINE-UPGRADE-U4 stage 3; inspect::SceneEcho::giPlan): the last planFrame's CPU, the boxes its
    /// walk handed the cascades, the cascades it marked pending (a bit per cascade), the one it rebuilds (-1: none), and
    /// how many plans ran.
    struct PlanLog {
        double micros = 0.0;
        unsigned boxes = 0u, marked = 0u;
        int rebuild = -1;
        unsigned long long plans = 0ull;
        /// The root boxes' guard (gi.rootBoxParity): marks checked; cascades the items' own boxes reach that the
        /// marks missed (0 is the law); cascades marked that no item box reaches (the union's conservative extra).
        unsigned long long rootChecks = 0ull, rootMisses = 0ull, rootExtras = 0ull;
        /// ...its parts (µs): the walk with its boxes and marks, the scheduler's pick; and the geometry signature's
        /// last pass (planGi's term, now after the scene graph too).
        double boxesMicros = 0.0, pickMicros = 0.0, signatureMicros = 0.0;
        /// THE PLACEMENT'S GUARD (gi.pccPlacementLights, U4 decision 14): stages checked, the light list's count
        /// before and after the last one, the stages that changed it, the probes checked and the largest offset of a
        /// placed probe's derived node position from the position it was set to.
        unsigned long long pccStages = 0ull, pccStagesLit = 0ull, pccLightChanges = 0ull;   ///< (Lit: a list on entry)
        unsigned pccLightsBefore = 0u, pccLightsAfter = 0u, pccProbes = 0u;
        unsigned long long pccCollections = 0ull;   ///< collections read (the arm on)
        unsigned pccCollectLights = 0u;             ///< the light list's count after the last one
        float pccProbeOffsetMax = 0.0f;
    };
    const PlanLog &planLog() const { return mPlanLog; }
private:
    PlanLog mPlanLog;
    std::vector<Ogre::Aabb> mGiItemDirtyBoxes;   ///< the guard's: the items' own boxes since the last mark
    /// The authoritative camera position the GI tracker last saw, and whether
    /// any view has ever tracked one. A cascade arm is built AROUND it, so a
    /// rebuild that arrives before the first tracked frame (every scene open:
    /// the document pushes GI before a frame renders) builds NOTHING and sets
    /// the flag below instead — building at the origin and re-centring on the
    /// first tracked frame cost a second whole-chain voxelisation per open
    /// (audit B3).
    Ogre::Vector3 mGiCamPos = Ogre::Vector3::ZERO;
    bool mGiCamPosKnown = false;
    /// Consecutive frames the authoritative camera has stood STILL (PHOTON-2 stage 2's round, H2).
    unsigned mGiCamStillFrames = 0u;
    /// The integrations the field's last recorded frame dispatched (GiStatus::ifdDispatchedLastFrame) and that frame.
    unsigned mIfdLastUnits = 0u;
    unsigned long long mIfdLastUnitsFrame = 0ull;
    unsigned mIfdGrantLastFrame = 0u;   ///< the grant the last recorded frame had (GiStatus::ifdGrantLastFrame)
    /// A cascade arm was asked for while no camera was known. The next tracking
    /// update flags the caches dirty, and that frame's own applyPendingGi
    /// builds the chain where the camera actually is.
    bool mGiCascadeAwaitingCamera = false;
    Ogre::ParallaxCorrectedCubemapAuto *mPcc        = nullptr;
    Ogre::Camera                     *mGiCamera     = nullptr;   // PCC build + tracking
    // ---- DDGI: the IrradianceField arm (GI_UNIFIED_SPEC.md §4 P1) ---------
    // Built INSIDE the VCT arm and owned by it: the field cone-traces
    // mVctLighting's volume, holds a raw pointer to it, and binds its voxel
    // textures on every update — so it lives strictly inside that pointer's
    // lifetime (P0 spike §8) and dies FIRST in teardownVct.
    /// The DDGI field, owned, null unless GiParams::ddgi resolved on over a
    /// live VCT arm. Dies BEFORE mVctLighting (it holds that pointer). The
    /// source switch, the placement and the accessors it needs are all public
    /// API since fork 822d538f5+ae2ed529f (was 0044 and 0050), so this is the engine's own type —
    /// which also retires the slicing hazard of holding a derived type through
    /// a non-~IrradianceField.
    Ogre::PhotonIrradianceField            *mIfd          = nullptr;
    /// The field's probe count, written only after a successful build (0 = none: the "built" reading).
    Ogre::uint32                      mIfdTotalProbes     = 0;
    /// THE FIELD'S LAST WRITE, as the readback sees it (ENGINE-UPGRADE-2B stage 4): the generation job's integration
    /// count last read back (up to four frames late), and the engine frame it moved on. giAtRest waits the gather's
    /// settle frames after that frame; the reflection's reads key folds the count. (The gather's rest key folds the
    /// field's DISPATCHES, counted on the CPU as they are recorded - PHOTON-2 H1.)
    unsigned long long                mIfdIntegrationsSeen = 0;
    unsigned long long                mIfdWriteFrame       = 0;
    Ogre::uint32                      mIfdProbesPerFrame  = 0;
    /// THE VOLUME THE FIELD IS PLACED OVER, as asked for (the field enlarges it
    /// by one probe block per side for itself). Recorded so the scheduler can
    /// tell a cascade-0 re-placement from a plain re-voxelisation at the same
    /// place — the first invalidates every probe in the atlas, the second does
    /// not — and so giStatus can report where the field actually is.
    Ogre::Vector3                     mIfdVolumeOrigin = Ogre::Vector3::ZERO;
    Ogre::Vector3                     mIfdVolumeSize   = Ogre::Vector3::ZERO;
    /// The field's probe counts, kept because the volume can move without a
    /// rebuild (E1).
    Ogre::uint32                      mIfdProbeCounts[3] = { 0u, 0u, 0u };
    /// How many times the field's window has moved since the last build (GiStatus::ifdFollows: its steps with the
    /// eye and its re-placements) - the honest answer to "is the field tracking the eye at all".
    unsigned long long                mIfdFollows = 0;
    /// The probes the last scroll integrated in its step frame (GiStatus::ifdScrollProbes).
    unsigned                          mIfdScrolledProbes = 0;
    /// ...and how the follows split: window scrolls (the kept probes stand) and
    /// whole re-placements (a resize or a jump of the whole grid; nothing kept).
    unsigned long long                mIfdScrolls = 0;
    unsigned long long                mIfdReplacements = 0;
    /// The chain's SHAPE (its cascade count and steps) no longer matches the
    /// table it should be built from — the driver's profile changed. The dirty
    /// BOX path cannot express it, so the flush builds the chain again.
    bool mGiChainShapeDirty = false;
    /// Which column of the tier table the LIVE chain was built from, recorded at
    /// the build (`GiStatus::cascadeProfileVr`). Not the same reading as
    /// `mGiDriverStereo`, which says who is driving NOW: the two differ for the
    /// one frame a profile change is owed, and only this one is a fact about the
    /// chain the shader is sampling.
    bool mGiChainProfileVr = false;
    bool mGiCachesDirty = false;   // mesh/texture/material died while GI live; flush at frame time
    GiParams         mGi;                                  // last applied GI state
    /// What the last (re)build ACTUALLY used, recorded rather than recomputed:
    /// giStatus() must report the volume the renderer is using, not the one the
    /// scene would resolve to if it rebuilt right now (geometry moves between
    /// rebuilds — that is the whole point of the refresh verb). Equal corners =
    /// nothing built.
    Ogre::Aabb mGiLitVolume    = Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO);
    Ogre::Aabb mGiProbeRegion  = Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO);
    /// The last region the AUTO probe fit resolved (never a pinned one), kept
    /// across rebuilds for giItemBounds' hysteresis floor — an item this box
    /// covered is never trimmed by the outlier ramp, which is what makes adding
    /// an object incapable of collapsing a live scene's probe region. Invalid
    /// until the first successful auto fit; cleared whenever a suite pins the
    /// region or GI switches off.
    Ogre::Aabb mProbeFitVolume   = Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO);
    bool       mProbeFitVolumeValid = false;
    /// How many GI items the last giItemBounds() call saw. Read by
    /// noteProbeFitVolume: a fit over fewer than two items is not a population,
    /// and must not arm the hysteresis floor.
    mutable size_t mGiLastItemCount = 0;
    /// The Forward+ depth-slice range currently in force, and the frame counter
    /// that rate-limits re-deriving it (fix 8). Seeded with the values
    /// createScene passes to setForwardClustered.
    float      mFwdPlusMin = 2.0f;
    float      mFwdPlusMax = 50.0f;
    unsigned   mFwdPlusTick = 0;
    /// The Forward+ per-cell CUBEMAP PROBE budget currently in force
    /// (kCubemapProbeSlotsDefault above says why it moves). Grows with the
    /// probe grid, never shrinks while the scene lives.
    Ogre::uint32 mCubemapProbeSlots = kCubemapProbeSlotsDefault;
    /// How many probes the region clamp had to correct at the last buildPcc —
    /// i.e. how many times the 1x1 averaged-depth shrink-fit came back with a
    /// box that was not inside the space the grid was fitted to. Reported by
    /// giStatus, because "the fit is degenerate in this scene" is a fact about
    /// the scene the author can act on (GiStatus::probesClampedToRegion).
    int mProbesClampedToRegion = 0;
    /// How many material pushes have CROSSED the reflection-probe gate
    /// (fork 36162ff37+16d8e29d4 (was 0028)'s HlmsPbsDatablock::hasZeroSpecularResponse) on this
    /// scene. A crossing flushes every renderable wearing the datablock so the
    /// shader is rebuilt with or without the per-pixel probe loop; an ordinary
    /// edit that leaves the material reflective either way costs nothing. The
    /// counter exists so BOTH halves of that are gateable
    /// (GiStatus::probeGateCrossings).
    unsigned mProbeGateCrossings = 0;
    /// THE ONE MATERIAL STORE THE WHOLE CHAIN SHARES (A5b §2) and its bracket.
    /// Created lazily before the first voxeliser, destroyed after the last.
    Ogre::PhotonVoxelMaterial *vctMaterialStore();
    void destroyVctMaterialStore();
    /// The store's temp resources (its render target and workspaces), created ONCE and kept
    /// until the store dies (ENGINE-UPGRADE-ASYNC-3: a texture creation is graphics work, and
    /// the per-build pair put one inside the GI step on every re-voxelisation). Idempotent.
    void ensureVctMaterialTemps();
    /// The voxeliser's geometry source (the GPU scene's geometry rows, as last uploaded).
    void bindGeometrySource(Ogre::PhotonVoxelizer *v);
    /// THE GI STEP'S GRAPHICS INPUTS (ENGINE-UPGRADE-ASYNC-3 stage 1), prepared in a GRAPHICS
    /// region: the owed material conversions (render passes, copies), the GPU tables, the
    /// partitions and the geometry rows on the device. The Compute region's builds read what the
    /// last preparation left: while a CONVERSION is owed no cascade re-voxelises (one frame: this
    /// empties the queue), and a cascade rebuilt while a REFRESH is owed stays pending one more frame
    /// (recordCascades) - the material reaches the voxels one build later, the protocol's own
    /// latency. A Graphics-region build calls it inline (in order).
    void prepareGiInputs();
    /// The owed store refresh, then every pending slot's datablock converted and its slot
    /// marked for re-composition (graphics work: prepareGiInputs is its only caller).
    void convertPendingMaterials();
    /// A from-scratch arm: every GI-visible slot queued for conversion (the store may
    /// not have seen any of them - GI was off, or the store is new).
    void queueAllGiMaterials();
    /// Slots whose material word is "none" because the store had not converted their
    /// datablock when the scan composed them (gpuMaterialWordFor). Mutable because the
    /// composer is const; drained by the next GI build, inside its bracket.
    mutable std::vector<uint32_t> mVctPendingMaterialSlots;
    /// A material's voxel inputs may have changed (an edit, a texture that finished
    /// streaming, a from-scratch arm): the next GI build re-reads EVERY converted
    /// datablock in place (PhotonVoxelMaterial::refreshAll) before it gathers.
    bool mVctMaterialRefreshOwed = false;
    /// THE ROWS A VOXEL-INPUT EDIT STALED WITHOUT A REFRESH (BUGS-1 item 3): an edit on a
    /// material no GI-geometry item wears (a MOVER's, which is in no voxel) bumps no
    /// generation and re-voxelises nothing — no voxel holds it — but the store keeps that
    /// datablock's row by pointer, and the re-voxelisation that follows the mover turning
    /// still read the row as it was before the edit. Each listed material's converted
    /// rows are re-written in place at the next GI build (convertPendingMaterials).
    std::vector<MaterialId> mVctStaleRows;
    /// THE PHOTON VIEW (not saved; a new scene starts Off) and what is up for it.
    PhotonView mPhotonView = PhotonView::Off;
    int mPhotonVoxelCascade = -1;
    std::unordered_map<const void *, PhotonViewShape> mPhotonViews;   ///< the presenting views only
    /// Voxels: the cascade whose lighting shows its visualizer
    /// (PhotonVoxelLighting::getDebugVisualizer) and what it was built from — a change of
    /// any of them (a rebuild that swapped the voxeliser, re-created the textures
    /// or moved the volume) rebuilds the picture.
    Ogre::PhotonVoxelLighting *mPhotonVoxelLighting = nullptr;
    const void *mPhotonVoxelSource = nullptr;
    Ogre::TextureGpu *mPhotonVoxelTex = nullptr;
    Ogre::Vector3 mPhotonVoxelOrigin = Ogre::Vector3::ZERO;
    /// Probes: the field showing its visualizer (PhotonIrradianceField::getDebugVisualizer;
    /// the fork keeps it placed through every follow).
    Ogre::PhotonIrradianceField *mPhotonIfd = nullptr;
    /// Cards: the quads, how many vertices they hold, and the cache's table
    /// generation and frame they were built at (re-uploaded only when the table
    /// moves or the age ramp's clock ticks — kPhotonCardAgeFrames).
    Ogre::ManualObject *mPhotonCards = nullptr;
    size_t mPhotonCardVerts = 0u;
    unsigned long long mPhotonCardGeneration = ~0ull, mPhotonCardFrame = 0ull;
    /// (materialId, the albedo/emissive half of noteMaterialChanged) for
    /// materials waiting on a texture — see settleTextureResidency.
    std::vector<std::pair<MaterialId, bool>> mMaterialsAwaitingTexture;
    /// getWorldAabbUpdated calls made by OUR GI code, ever (GiStatus::
    /// giAabbReads). Mutable: two of the four readers are const signatures.
    mutable unsigned long long mGiAabbReads = 0;
    /// THE FIT, MEMOISED AGAINST THE CONTENT IT WAS MADE FOR (ENGINE-7 item 2).
    /// giItemBounds is a pure function of the gathered boxes AND of the volume
    /// the last fit produced, which is what makes a re-fit non-idempotent: it
    /// would read its own output through the hysteresis floor. Computing it
    /// ONCE PER CONTENT removes both failures at once — the ratchet (a re-fit
    /// growing its own answer) and the oscillation (a later re-solve dropping a
    /// floor an earlier one granted). `mGiFitContentNow` is what the last
    /// gather saw; the rest is the answer adopted for it.
    mutable unsigned long long mGiFitContentNow = 0;
    mutable std::vector<Ogre::Aabb> mGiFitBoxes;
    mutable unsigned long long mGiFitBoxesKey = 0;
    mutable bool mGiFitBoxesValid = false;
    /// THE GI SCHEDULER'S GEOMETRY TERM (giGeometryKey), cached
    /// against the movement epoch (clean-2 lane, 2026-09-13).
    mutable unsigned long long mGeomSigEpoch = 0, mGeomSig = 0;
    /// The signature's generation (a node's term counts only in it), its full passes, and the guard's counts
    /// (the arm gi.geomSigParity: passes checked against the whole sum, and the misses).
    mutable uint32_t           mGeomSigGen = 0;
    mutable unsigned long long mGeomSigFullPasses = 0, mGeomSigChecks = 0, mGeomSigMisses = 0;
public:
    unsigned long long geomSigFullPasses() const { return mGeomSigFullPasses; }
    unsigned long long geomSigChecks() const { return mGeomSigChecks; }
    unsigned long long geomSigMisses() const { return mGeomSigMisses; }
private:
    mutable bool               mGeomSigValid = false;
    mutable GiMode             mGeomSigMode = GiMode::Off;
    /// ONE WALK FOR BOTH SIGNATURES (audit D4). They are pure functions of the
    /// same boxes and the host reads them in the same statement, so a miss on
    /// either computes both — over `mItemNodes`, never the node map.
    void computeGiGeometrySignature() const;
    unsigned long long giGeometryKey() const;   ///< the scheduler's geometry term, cached on the epoch
    /// ...and the same for the Forward+ slice walk's scene bounds, which runs
    /// one frame in thirty and read every item's updated AABB to do it.
    Ogre::Aabb         mFwdPlusBounds;
    bool               mFwdPlusBoundsValid = false;
    unsigned long long mFwdPlusBoundsEpoch = 0;
    /// Same contract for the two probe-capture options (P3a/P3b): what the last
    /// buildPcc RESOLVED, after GiToggle::Auto consulted the quality dial and
    /// after the shadow half checked that a shadow node exists to recalculate.
    bool mPccHdr      = false;
    bool mPccShadowed = false;
    /// RESOLVED probe capture size (pixels per cube face) of the live grid, 0
    /// when there is none. GiParams::probeCaptureSize is the request.
    int  mPccCaptureSize = 0;
    /// How many candidate probes the last buildPcc DROPPED because their own
    /// captured depth showed nothing within twice their region (GiStatus::
    /// probesDropped — the owner's "the sky is your first reflection asset",
    /// measured per probe instead of by measuring the scene for a room).
    /// Non-zero with no grid at all means every probe saw nothing, which is a
    /// built state; zero with no grid in the hybrid means the build failed.
    int  mProbesDropped = 0;
    /// Probes the last placement kept but cut to fit the tier's VRAM budget
    /// (PCC-BUDGET-1; GiStatus::probesOverBudget).
    int  mProbesOverBudget = 0;
    std::vector<ProbeSlot> mProbeSlots;
    /// (probe index, reason) for every probe the BUDGET dirtied this frame —
    /// the monitor's record of "this capture happened because X". Cleared by
    /// latchProbeCaptures, which is where a capture becomes a fact. Empty and
    /// never grown while the monitor is off.
    std::vector<std::pair<unsigned, GiStaleReason>> mProbeDirtiedThisFrame;
    /// The resolved per-frame budget (the request clamped to the grid) — the
    /// CEILING a frame may spend on stale probes. Reported by giStatus; what a
    /// frame actually spent is mProbeCapturesLastFrame.
    int mProbeUpdatesPerFrame = 0;
    /// THE ONE WRITER'S BOOKS (PHOTON-WRITER-1). Each cascade keeps its own
    /// latch (VctCascade::injectedFrame); the injections a latch refused (GiStatus::chainInjectionRefusals — 0 is the invariant);
    /// and the injections spent in the current writer frame and the most any one
    /// frame has spent (GiStatus::chainInjectionsPeakFrame — at most the chain's
    /// size once a tick is one sweep).
    unsigned long long mGiInjectionRefusals   = 0;
    unsigned long long mGiInjectionCountFrame = ~0ull;
    unsigned           mGiInjectionsThisFrame = 0;
    unsigned           mGiInjectionsPeak      = 0;
    bool mGiInvalidationPending = false;
    bool mGiRestartPending = false;
    void applyGiInvalidation(bool restartStagedBuild);
    /// THE CARDS' LIGHT FOLD, kept between frames (SPEED-CPU, perf audit E4):
    /// updateSurfaceCache re-walks the lights only when one of the four counters
    /// it reads moved, this frame or the last (see there).
    /// Whether the last full refresh took the chain's dirty path (G1) rather than
    /// a from-scratch build. Reported by giStatus; cleared by every such build.
    bool mGiReusedLastRefresh = false;
    /// (The GI items' last-seen world AABBs live on each Node — Node::scan,
    /// walkItems — and the boxes that moved on the most recent scan are the walk's
    /// record: mScene.giWalk().movedBoxes.)
    /// A GI item was seen for the FIRST time by a scan after the first one — a
    /// new object arrived. Not a move, but it is an input the probes must see
    /// (P1): the next budget pass stales the grid with reason Moved and clears
    /// it.
    bool mGiItemsAppeared = false;
    /// PROBE-ONLY items (P7): unlit geometry the probe faces capture
    /// (probeSeesItem) but that is not GI geometry — tracked by the same scan
    /// in their own record (Node::scan.probeBox), so they stale the probes when
    /// they move or arrive and never enter mGiMovedBoxes (the dynamic
    /// reservation) nor the scheduler's geometry term (the voxel re-solve).
    bool mProbeOnlyChanged = false;
    /// FRAMES SINCE THE LAST FRAME THAT SAW A MOVED BOX (DRAG-1, REFLECT F3).
    /// A probe capture is a 512-square six-face HDR photograph of the room with
    /// the probe shadow node recalculated on every face; a photograph of a box
    /// that is still moving is wrong before it is displayed, and the next
    /// frame's move stales it again — so during a drag the budget bought one
    /// such photograph per frame and threw every one of them away. The capture
    /// is DEFERRED to the settle instead: the staleness stays recorded (every
    /// slot keeps `sweepPending`, and `framesSinceUpdate` keeps counting, so
    /// the sweep guarantee is unchanged in shape — it is measured from the
    /// frame the content stopped moving rather than from the frame it started).
    /// Counts up from 0 on every frame that records a moved box.
    unsigned mProbeMotionQuietFrames = 0;
    /// CONSECUTIVE frames that recorded a moved box, and whether those add up
    /// to a GESTURE yet. A single deliberate move — a scripted setPosition, a
    /// nudge, a paste — is NOT "still moving" and must reach the probes in the
    /// frame it happens: at the moment of the first move nothing can know
    /// whether a second is coming, and spending one capture to find out is a
    /// capture, not a drag. The deferral therefore starts on the SECOND
    /// consecutive moving frame, which costs a gesture exactly one wasted
    /// photograph instead of one per frame.
    unsigned mProbeMotionRun = 0;
    bool     mProbeDragActive = false;
    // ---- THE MOVER CHANNEL FOR A DRAGGED STILL (MOVER-1) ------------------
    /// The nodes currently riding the mover channel for a gesture, in
    /// promotion order. Small by construction — it is what the user has hold of.
    std::vector<NodeId> mDragMovers;
    /// Gestures that have ended (a cumulative reading for gi.drag_mover and
    /// world.giStatus: one per drag, never one per frame).
    unsigned long long mDragMoverGestures = 0;
    /// A GESTURE THAT ENDED OWES THE PROBE GRID ITS PHOTOGRAPHS, taken once its re-voxelisations have drained and the
    /// feedback has converged (recordCascades): a capture photographs the room as the voxels light it, so a sweep spent
    /// while the chain is still being rebuilt stores the room WITHOUT the object that came to rest (161,318 px at up to
    /// 32/255 on the Mirror Room's dragged torus). (The whole at-rest light tick the gesture also owed, LAMPREST-2's
    /// latch, is the feedback's now: the rebuilt bricks resume and converge - PHOTON-7 stage 4.)
    bool     mDragSettleOwed = false;
    GiPlan mGiPlan;
    /// Frames since the deferral last let a capture through. Reset when the
    /// gesture ends, so a NEW gesture never inherits a nearly-expired counter.
    unsigned mProbeDeferredRun = 0;
    /// A NON-MOTION INPUT IS OUTSTANDING (a light, a material, the sky, the fog
    /// or an explicit refresh staled the grid). Motion defers only the captures
    /// MOTION asked for: a lamp switched on while something is being dragged
    /// must still reach the probes. Cleared when no slot is pending any more.
    bool mProbeStaleBeyondMotion = false;
    /// THE MATERIAL GENERATION (ENGINE_CACHE_POLICY_SPEC P7). Bumped when a
    /// parameter the VOXELIZER reads (albedo, emissive, alpha, workflow, the
    /// albedo/emissive maps) changes on a material that GI geometry uses.
    /// A voxel input on a material a GI item wears changed. The bump marks the
    /// shared store's in-place refresh owed (PhotonVoxelMaterial::refreshAll re-reads every
    /// row and re-copies the texture pool), and the cascades that hold a WEARER re-run their SAME voxelisers over
    /// its box (mGiMaterialEdits, below; PHOTON-7 stage 3 deleted the whole-chain dirty). Reported as its
    /// own term (the material generation), so the GI scheduler coalesces a
    /// slider drag into one re-voxelize when it stops WITHOUT running the
    /// light re-inject cadence a material cannot need.
    unsigned long long mGiMaterialGeneration      = 0;
    /// ...and the materials whose voxel inputs moved it since the last refresh: their wearers' boxes are what the
    /// refresh dirties (PHOTON-7 stage 3: the whole-chain dirty, AB A19, deleted).
    std::vector<MaterialId> mGiMaterialEdits;
    unsigned long long mTextureArrivals           = 0;   ///< textureArrivals()
    /// BOOTVOX-1: how many consecutive frames the GI flush has waited for a
    /// voxel-input texture, and the cap past which it builds anyway. One frame
    /// or two is the normal case (the default scene's ground tile); the cap
    /// exists so a decode that never completes cannot park GI for ever.
    unsigned           mGiVoxelTextureWaitFrames  = 0u;
    /// ...and whether the wait for THIS pending set has already been given up
    /// on, so a texture that never becomes ready costs thirty deferrals ONCE
    /// and not thirty per rebuild for the life of the scene. Cleared the moment
    /// no voxel input is in flight.
    bool               mGiVoxelTextureWaitGaveUp  = false;
    /// Deferrals of a first arm waiting for its sky (giEnvironmentPending); the
    /// capture, convolution and SH read land within three drawn frames, so eight
    /// is a bound for a scene that is never drawn, not a budget.
    unsigned           mGiEnvWaitFrames = 0u;
    unsigned long long mGiBuiltMaterialGeneration = 0;
    /// THE PROBE CACHE's bookkeeping (ENGINE_CACHE_POLICY_SPEC P1). See
    /// staleProbeGrid and GiStatus: why the grid was last staled, a serial per
    /// stale event, the captures the last rendered frame actually made, the
    /// captures a from-scratch placement made this frame (they bypass mDirty),
    /// and how many from-scratch builds the scene has had.
    GiStaleReason      mLastStaleReason = GiStaleReason::None;
    unsigned long long mStaleSerial = 0;
    int                mProbeCapturesLastFrame = 0;
    /// FRAMES THE MOTION DEFERRAL HELD THE BUDGET (DRAG-1). Monotonic for the
    /// life of the scene; `GiStatus::probeCapturesDeferred` reports it, which
    /// is what lets a suite assert "the drag spent nothing" from outside.
    unsigned long long mProbeCapturesDeferred = 0;
    int                mPlacementCapturesThisFrame = 0;
    /// Cumulative over the scene's life (GiStatus::probePlacements /
    /// probeCapturesTotal): scouts started, and probe captures rendered.
    unsigned           mProbePlacements = 0;
    unsigned           mProbeReplacements = 0;   // GiStatus::probeReplacements
    unsigned long long mProbeCapturesTotal = 0;
    unsigned long long mGiRebuilds = 0;
    /// THE CHANGED-REGION LIST'S STATE (PHOTON-7 stage 3): the open list the producers append to, its overflow bits and
    /// merges, the lamps whose shadow sphere it already holds; the list as it last closed (the door's copy); the sun's
    /// and the sky's peak channels at the last close (the restart test; negative = not yet read); the closes; the GPU
    /// buffer and its CPU image.
    struct RegionEntry {
        Ogre::Aabb box;
        GiRegionKind kind = GiRegionKind::Edit;
        uint32_t mask = 0u;
        /// a region rebuild's re-voxelised cells (stage 8A): listed, never an activation by itself - its cells are
        /// 4-aligned in its cascade's (a coarse cascade's are metres wide), and the occlusion reach grows with the box,
        /// so the bricks are activated from the boxes that CHANGED (mRegionActivations)
        bool listedOnly = false;
    };
    /// THE FRAME'S REGION-REBUILD ACTIVATIONS (stage 8A): each changed box once (a mover's swept box, an edit's box) as
    /// it was told, cut to the cascade that re-voxelised it - what runFeedback grows by the occlusion reach (an Edit's;
    /// a Material's activates its box alone).
    struct RegionActivation { Ogre::Aabb box; GiRegionKind kind = GiRegionKind::Edit; };
    std::vector<RegionActivation> mRegionActivations;
    std::vector<RegionEntry> mRegionsOpen;
    uint32_t mRegionOverflowOpen = 0u;
    uint32_t mRegionMergesOpen = 0u;
    /// The lamps whose shadow sphere this frame's list already holds (a SET: listMover asks it once per lamp per mover,
    /// and a linear search made a 500-lamp world's mover frame quadratic - scale.cpu_walks, PHOTON-7 10-3).
    std::unordered_set<const Ogre::Light *> mRegionLampShadows;
    bool mRegionLampsAll = false;   ///< ...holding every lamp the list walked (the walk owes nothing more this frame)
    bool mRegionSunSeen = false;    ///< ...and that walk saw a directional (a mover's sun shadow region)
    GiChangedRegions mRegionsClosed;
    float mRegionSunPeak = -1.0f, mRegionSkyPeak = -1.0f;
    unsigned long long mRegionCloses = 0, mRegionClosesListing = 0;
    unsigned long long mRegionCloseFrame = 0ull;   ///< regionCloseFrame
    unsigned long long mLastInputClose = 0ull;     ///< lastInputCloseSerial
    Ogre::ConstBufferPacked *mRegionBuffer = nullptr;
    std::vector<float> mRegionCpu;
    /// The GPU list goes with the scene's GI objects (teardownGi; the close makes it again).
    void releaseRegionBuffer();
    /// The lighting showing the Voxels picture is still one of the chain's and
    /// still shows it (checked by pointer before any dereference).
    bool photonVoxelLive() const;
    void photonVoxelsOff();
    void photonProbesOff();
    void photonCardsOff();
};

}  // namespace detail
}  // namespace engine
}  // namespace jahshaka

#endif  // JAHSHAKA_ENGINE_PHOTONCOMPONENT_H
