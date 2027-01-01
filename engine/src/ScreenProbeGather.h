// THE SCREEN-PROBE GATHER — a Component of ours, beside PhotonVoxelLighting and
// IrradianceField (GATHER-1a, 2026-09-21; SPECS/SCREEN_PROBE_GATHER_SPEC.md
// section 9, phase 1).
//
// WHAT IT IS, in one sentence: one probe per N x N pixels of a view traces a
// hemisphere of hardware rays into the scene's acceleration structure and the
// pixels of its cell read the integral back at the diffuse-GI slot of the PBS
// shader — so the integral is estimated once per cell with RAYS instead of once
// per pixel with six voxel cones.
//
// WHY IT IS A COMPONENT AND NOT MORE CODE IN THE RAY TIER (the owner's rule,
// 2026-09-21: full use of Ogre-Next's own extension shape, never a band-aid
// around it). The tier owns the DEVICE and the structures: the TLAS, the
// allocator with the retire window fork b028638c1 (was 0067) taught it, the frame's command
// buffer, the black stand-ins every empty descriptor takes. The gather owns an
// ALGORITHM: where probes go, what they trace, what an atlas holds, what a
// pixel reads. Those are two lifetimes and two rates of change — phases 2 and 3
// added a filter, an SH record and a pixel history, none of which the tier has
// an opinion about — so they are two objects, and what
// passes between them is this file: a small service interface (`Host`) and a
// per-frame input record the tier fills from the scene it is friends with.
//
// WHAT IT DOES SINCE PHASE 2 (PHOTON-GATHER-1b): the trace's map is FILTERED
// in probe space (the 3x3 neighbourhood, weighted by plane and hit-distance
// agreement), projected onto SH9 per probe, and every pixel reads its four grid
// probes and its cell's adaptive twin weighted by the plane test, each
// evaluated at the pixel's own normal. SINCE PHASE 3 (PHOTON-GATHER-1c): a
// full-resolution pixel HISTORY behind the integrate (reprojected through the
// previous camera, validated on distance and normal, the count-in-history
// running mean). The trace stays the stratified sampler: reprojected importance
// sampling was measured and refused (spikes/photon-gather-1c). SINCE
// PHOTON-GATHER-1d: a hit reads its surface CARD first (the reflection's own
// `jahHitRadianceStore`, GA-1e), and the row is ON BY TIER — `GiToggle::Auto`
// resolves through the tier table's gather row (Photon.h `GiGatherFacts`: High
// and Epic on, Medium at 36 rays, Low off). SINCE PHOTON-GA-VR: STEREO — a
// two-eye target gathers per EYE in the same four dispatches (each eye its own
// layer and its own probe grid, LAYERED-STEREO-1; each eye reconstructs and
// reprojects through its own basis — the reflection's REFLECT-VR-1 rule), and the pixel
// history is ONE PACKED 8-byte texel (16 B a pixel for the pair, every view).
#pragma once

#include "photon/PhotonHost.h"

namespace Ogre {
class CompositorPass;
class RenderSystem;
class SceneManager;
class TextureGpu;
class UavBufferPacked;
}   // namespace Ogre

namespace jahshaka {
namespace engine {

namespace detail {
class OgreScene;
}

/// The Component.
/// THE REST'S LENGTH (OgreScreenProbeGather.cpp settleFramesOf): N — the frames a step of kGatherSettleCodes codes takes
/// to fall under one code through an EMA of `historyFrames` frames, ceil(ln(1/D) / ln(1 - 1/h)); the gather's rest mean
/// is that long at its 10-frame history (16), and the reflection's (rq_reflect_temporal.comp, PHOTON-2 fix F1) at its
/// 32-frame history (51). One function, so the diffuse and the specular rests are one rule.
unsigned gatherSettleFramesOf(unsigned historyFrames);

class ScreenProbeGather {
public:
    explicit ScreenProbeGather(GatherHost &host) : mHost(host) {}
    ~ScreenProbeGather();

    /// Every Vulkan object released. Called by the tier's own close(), and it
    /// also takes every shader REGISTRATION away — a pass that binds a texture
    /// this object owned after it is gone is the D1 defect GATHER-0 recorded.
    void close();

    /// One view's frame, recorded into the frame's command buffer at the
    /// reflection listener's hook (after the prepass, before the opaque pass
    /// that shades). `key` identifies the view's listener and nothing else.
    void record(const void *key, const GatherInputs &in);
    /// THE PIPELINES, BUILT AHEAD (COLD-BOOT-1 stage 4; the tier's kAheadGather): every layout, module, pipeline and the
    /// pool, on the tier's builder thread - Vulkan objects of this object's own, nothing logged. True when made.
    bool buildPipelines(std::string &err) { return makePipelines(err); }
    /// The ahead build failed: the gather is off on this device, said ONCE (record() then returns at its head).
    void notePipelinesFailed(const std::string &err);
    /// THE SECOND HALF of a frame (PHOTON-HIT-SHADE-1): `record` places and
    /// TRACES (in front of the hit decode pass, whose records the traces append
    /// to); this runs the filter, the SH, the integrate and the pass-scoped
    /// registration in front of the opaque pass — after the write-back has put
    /// the decoded radiance into the atlas. A held frame's re-bind happens here
    /// too. A no-op when `record` did not run for the key this frame.
    void finish(const void *key);
    /// The atlas the key's trace wrote THIS frame (the write-back's gather
    /// destination), or null.
    VkImageView tracedAtlas(const void *key) const;
    /// The pass this key registered for is over: the Hlms binding is
    /// PASS-scoped and is taken away here (GATHER-0's D2).
    void releaseBinding(const void *key);
    /// THE CAPTURE'S BINDING (CLOSE-SHOT-2): a second workspace of the same view,
    /// drawn after the view's own in the same frame, is handed the irradiance THIS
    /// frame already produced — re-registered, nothing recorded, no history stepped.
    /// False when the view recorded nothing this frame.
    bool rebindThisFrame(const void *key);
    /// THE SKY VISIBILITY the blended pass reads (PHOTON-7 10-4 R11): the view's, once the integrate has written it
    /// (null before, or with no view under `key`).
    Ogre::TextureGpu *skyVisOf(const void *key) const;
    /// A FRAME THE VIEW'S GATHER DECLINED (PHOTON-7 stage 7's read, F3: no TLAS, a missing prepass texture, the
    /// pipelines failed): the LAST irradiance and rough specular it produced are registered for the pass - the
    /// target's size and layers, nothing recorded, no history stepped. False when it has none of that shape or
    /// recorded this frame.
    bool holdLast(const void *key, unsigned w, unsigned h, unsigned layers);
    /// A view's listener is going away, or its scene has disarmed.
    /// `fold`: the view is an offscreen picture's (a shot) - its last counts are kept as the last shot's (mForgotten).
    void forget(const void *key, bool fold = false);
    /// The last frame's numbers for a scene.
    /// `restKey` / `restartKey` are the scene's CURRENT keys: a view whose last
    /// frame saw another restart key has not begun the settle its picture owes
    /// (a light write between two frames), and one that saw another rest key has
    /// not begun its rest.
    /// THE REST'S DEMAND COMPLETE (PHOTON-7 stage 10, R3 (b)): every view of `scene` that drew the latest frame and CAN
    /// rest has traced its rest mean's N frames under the rest key - its rest sample sequence done, the frame it would
    /// hold. A view that cannot rest (stereo, the rest off, no temporal history) has no rest sequence and waits on
    /// nothing; no view, nothing to wait for.
    /// `restFrames`: the completed rest's length so far (the least over those views; 0 with none that can rest);
    /// `restLength`: the rest sequence's N (the longest over those views; the default tuning's with none).
    /// A reader view that has not recorded for more than this many of ITS SCENE'S DRAWS (OgreScene::drawSerial - never
    /// engine frames the scene missed) makes no rest demand (restDemandComplete; RayQueryTier::cardReadersRestComplete
    /// the reflection's): the frames in flight (3) + the cache's one frame late.
    static constexpr uint32_t kReaderStaleFrames = 4u;
    /// ...complete once each of its views has traced its demand span, its rest indices [1, N + `due`] (the per-reader
    /// snapshot, PHOTON-7 stage 10); `active`: a view recorded lately (a stale one makes no demand).
    bool restDemandComplete(const detail::OgreScene *scene, unsigned &restFrames, unsigned &restLength, unsigned due,
                            bool &active) const;
    /// The rest sequence's N at the shipped tuning (the cards' readers' demand length where no gather runs).
    static unsigned shippedRestLength();
    void statsInto(const detail::OgreScene *scene, unsigned long long restartKey, GatherStatus &out) const;
    /// The shot-view fold's numbers alone (statsInto calls it; also with no live view of the scene).
    void shotInto(const detail::OgreScene *scene, GatherStatus &out) const;
    /// ...and its entry's end, with the scene (RayQueryTier::forgetScene).
    void forgetScene(const detail::OgreScene *scene);
    /// Is anything at all held for this key?
    bool holds(const void *key) const { return mViews.count(key) != 0; }
    /// Did the view of `key` HOLD its last frame (GatherStatus::held)? False with no such view.
    bool heldFor(const void *key) const {
        auto it = mViews.find(key);
        return it != mViews.end() && it->second.heldLast;
    }
    /// Will this frame's second half run the integrate for `key` (a frame recorded
    /// and not held)? The photon view's overlay is written exactly then.
    bool integrates(const void *key) const {
        auto it = mViews.find(key);
        return it != mViews.end() && it->second.finishPending && !it->second.finishHold;
    }

private:
    /// One view's resident state. The atlas and the records are RAW Vulkan
    /// objects this file owns outright — nothing but these three compute jobs
    /// ever touches them, they are never render targets, and handing them to
    /// the compositor would put a per-frame race inside a graph that rebuilds.
    /// The full-resolution irradiance IS an Ogre texture, because HlmsPbs binds
    /// it through the listener's extra-texture slot and HlmsPbs speaks
    /// TextureGpu.
    struct View {
        VkDescriptorSet placeSets[3] = {};
        VkDescriptorSet traceSets[3] = {};
        VkDescriptorSet filterSets[3] = {};
        VkDescriptorSet integrateSets[3] = {};
        VkBuffer params[3] = {};
        VkDeviceMemory paramsMemory[3] = {};
        void *paramsMapped[3] = {};
        /// THE PER-SLOT GEOMETRY ROW TABLE, a copy per frame in flight (the
        /// scene's vector moves under a later frame) — GA-1e's card pick.
        VkBuffer geomRowOfSlot[3] = {};
        VkDeviceMemory geomRowOfSlotMemory[3] = {};
        void *geomRowOfSlotMapped[3] = {};
        VkDeviceSize geomRowOfSlotBytes[3] = {};

        VkBuffer records = VK_NULL_HANDLE;
        VkDeviceMemory recordsMemory = VK_NULL_HANDLE;
        VkBuffer counter = VK_NULL_HANDLE;
        VkDeviceMemory counterMemory = VK_NULL_HANDLE;
        VkBuffer args = VK_NULL_HANDLE;
        VkDeviceMemory argsMemory = VK_NULL_HANDLE;
        /// HOW MANY ADAPTIVE PROBES THE FRAME APPENDED, copied out of the
        /// device-local counter into host memory and read back several frames
        /// late — never mapped for the GPU to increment directly: an atomic in
        /// host-visible memory crosses the bus once per appending cell, and
        /// there can be thousands of them.
        VkBuffer readback = VK_NULL_HANDLE;
        VkDeviceMemory readbackMemory = VK_NULL_HANDLE;
        void *readbackMapped = nullptr;

        VkImage atlas = VK_NULL_HANDLE;
        VkDeviceMemory atlasMemory = VK_NULL_HANDLE;
        VkImageView atlasView = VK_NULL_HANDLE;
        /// THE PIXEL HISTORY (PHOTON-GATHER-1c), full resolution, ping-ponged:
        /// ONE rg32ui texel a pixel (PHOTON-GA-VR — the premultiplied mean E/pi
        /// as a shared-exponent word; the distance, normal, count and mean
        /// coverage as the other) — rq_probe_integrate.comp says what each bit is.
        VkImage history[2] = {};
        VkDeviceMemory historyMemory[2] = {};
        VkImageView historyView[2] = {};
        /// THE HISTORY's VALIDITY STREAK (PHOTON-7 stage 8B, the lead's ruling): R8 at the history's resolution, a
        /// ping-pong pair like it - the frames each pixel's history has been carried unbroken (/ 255), 0 none. The count in
        /// the history word is the blend's N (B5's fast update stores N'), never this.
        VkImage streak[2] = {};
        VkDeviceMemory streakMemory[2] = {};
        VkImageView streakView[2] = {};
        /// Which of the pair is THIS frame's.
        unsigned flip = 0u;
        /// THE VIEW'S AGE: consecutive frames the history has been written
        /// (0 = the previous images hold nothing and are never read).
        unsigned age = 0u;
        /// THE REST, PER CELL (PHOTON-7 stage 8B, B1; jah_probe_rest.glsl): the rest clock K as the host knows it
        /// (restKnown: the read-back's, extended by the frames since where no input could reach a cell; a frame with
        /// inputs since makes it the frames since the last such frame - a lower bound until its read-back lands).
        unsigned restFrames = 0u;
        /// ...the cells' buffers (device-local): their state (two words a cell: the state bits, the ring bit), their
        /// distance store (130 words a cell: 520 B), the clock (eight words), the brick pyramids (sized by the masks)
        VkBuffer cellState = VK_NULL_HANDLE, cellStore = VK_NULL_HANDLE, clock = VK_NULL_HANDLE, pyramid = VK_NULL_HANDLE;
        VkDeviceMemory cellStateMemory = VK_NULL_HANDLE, cellStoreMemory = VK_NULL_HANDLE, clockMemory = VK_NULL_HANDLE,
                       pyramidMemory = VK_NULL_HANDLE;
        VkDeviceSize pyramidBytes = 0u;
        /// ...made this size, and zeroed on the device yet (every cell active, the clock at 0)
        bool cellsCleared = false;
        /// ...the resume's parameter block and set per ring slot
        VkBuffer restParams[3] = {};
        VkDeviceMemory restParamsMemory[3] = {};
        void *restParamsMapped[3] = {};
        VkDescriptorSet resumeSets[3] = {};
        /// ...the changed-region list's close this view read last (a close is read once)
        unsigned long long regionSerialSeen = 0ull;
        /// ...the gather frame of the last frame that had a resume input or moved, and of the last that moved (the
        /// clock's 0 for certain: a retired clock older than it says nothing of this rest)
        unsigned lastInputFrame = 0u, lastMovedFrame = 0u;
        /// ...the latest retired clock: its gather frame, K, and the cells reached / held / active / ring then, and
        /// the frames that resumed (cumulative); `restLog` the last retired records (GatherStatus::restLog)
        bool clockKnown = false;
        unsigned clockFrame = 0u, clockK = 0u, cellsReached = 0u, cellsHeld = 0u, cellsActive = 0u, cellsRing = 0u;
        unsigned long long resumes = 0ull;
        std::vector<GatherRestRecord> restLog;
        /// THE CAMERA CUTS this view detected (N3: isCameraCut) - each one a history restart.
        unsigned cameraCuts = 0u;
        /// PHOTON-2 L8: the pixels whose history the foliage rule ALONE accepted (between the 1 % and 3 % depth
        /// bounds), summed over the retired frames.
        unsigned long long foliageRuleAccepts = 0ull;
        /// RLH1-S4: the pixels whose history the own-surface test started again, summed over the retired frames.
        unsigned long long ownSurfaceRestarts = 0ull;
        /// PHOTON-7 stage 10-3: the pixels that reached the hold with no rest sample (NO SAMPLE there), the diffuse's and
        /// the rough specular's, the last traced frame's
        unsigned starvedDiffuse = 0u, starvedRough = 0u;
        /// ...and whether it HELD its last frame (GatherStatus::held)
        bool heldLast = false;
        /// THE SETTLE (the fix round's split): frames drawn since the history's
        /// last RESTART — its birth, a resize, a scene bind, the lever, an
        /// estimator-changing tuning, or a move of the scene's restart key.
        /// `settled` is this >= N; the hold above is the stronger rest.
        unsigned sinceRestart = 0u;
        unsigned long long restartKey = 0ull;
        unsigned long long chainKey = 0ull;   // GatherInputs::chainKey, the frame before
        /// THE REST MEAN, full resolution (rq_probe_integrate.comp): a true mean
        /// of the rest frames, premultiplied by coverage. One image — at rest a
        /// pixel reads and writes only itself.
        VkImage restMean = VK_NULL_HANDLE;
        VkDeviceMemory restMeanMemory = VK_NULL_HANDLE;
        VkImageView restMeanView = VK_NULL_HANDLE;
        /// THE PREFILTERED MAPS (PHOTON-7 stage 7, 7-3; the split sum on the probes): the filtered map convolved with
        /// the GGX lobe at each of kRoughSpecLevels roughnesses, one layer a level, at the raw atlas' addressing,
        /// R11G11B10 - what the integrate's rough specular reads (rq_probe_filter.comp's job 3).
        VkImage prefiltered = VK_NULL_HANDLE;
        VkDeviceMemory prefilteredMemory = VK_NULL_HANDLE;
        VkImageView prefilteredView = VK_NULL_HANDLE;
        /// THE ROUGH SPECULAR'S HISTORY (7-3), full resolution, ping-ponged with the diffuse's pair (the same flip): ONE
        /// r32ui word a pixel, the lobe's mean as a shared-exponent word - validated by the diffuse's texel at the same
        /// coordinate (rq_probe_integrate.comp) - and its REST MEAN (rgba16f; a 1 x 1 stand-in for a stereo view).
        VkImage roughHistory[2] = {};
        VkDeviceMemory roughHistoryMemory[2] = {};
        VkImageView roughHistoryView[2] = {};
        /// ...AND THE SURFACE IT WAS MADE ON (ROUGH-LOBE-HISTORY-1 2A): the G-buffer's roughness byte, r8ui, the same flip.
        VkImage roughSurf[2] = {};
        VkDeviceMemory roughSurfMemory[2] = {};
        VkImageView roughSurfView[2] = {};
        VkImage roughRest = VK_NULL_HANDLE;
        VkDeviceMemory roughRestMemory = VK_NULL_HANDLE;
        VkImageView roughRestView = VK_NULL_HANDLE;
        /// The history's EMA floor in frames, as the last frame ran it.
        unsigned historyFramesLast = 10u;
        /// Ogre's frame number of the last frame this view recorded — which of
        /// a scene's views drew the LATEST frame (statsInto reports those).
        uint32_t recordedFrame = 0u;
        /// ...and its scene's draw count then (OgreScene::drawSerial): the reader's clock, which staleness is timed on.
        uint32_t recordedDraw = 0u;
        /// ...and what makes it restart besides new targets: the history
        /// switched back on, or a GatherTuning field that changes the estimator.
        bool temporalLast = false;
        /// THE PHOTON VIEW's overlay generation the discs were written into last
        /// frame (0: none asked, PHOTON-VIEW-1): a change — on, off, or a new texture
        /// after a resize — breaks the REST (never the history) so the integrate
        /// runs and the overlay is written; a held view dispatches nothing.
        unsigned photonLast = 0u;
        GatherTuning tuningLast;
        /// What the last recorded frame ran with (GatherStatus).
        bool lastTemporal = false;
        /// The view CAN rest (temporal, not stereo, the rest not off: its still predicate's standing half), at its last
        /// record - restDemandComplete waits only on a view that can.
        bool restableLast = false;
        /// THE PREVIOUS FRAME'S CAMERA, in the five vectors the shaders invert
        /// (the left eye's under stereo), and the right eye's beside it.
        float prevCamPos[4] = {}, prevRayTL[4] = {}, prevRayRight[4] = {}, prevRayDown[4] = {},
              prevFwd[4] = {};
        float prevCamPos2[4] = {}, prevRayTL2[4] = {}, prevRayRight2[4] = {},
              prevRayDown2[4] = {}, prevFwd2[4] = {};
        Ogre::TextureGpu *irradiance = nullptr;
        /// THE ROUGH SPECULAR (7-3), `jahRoughSpec`: an Ogre texture for the same reason as the irradiance.
        Ogre::TextureGpu *roughSpec = nullptr;
        /// THE SKY VISIBILITY (PHOTON-7 10-4 R11), `jahSkyVis`: R8, the integrate's (rq_probe_integrate.comp binding 18).
        Ogre::TextureGpu *skyVis = nullptr;
        /// The prefiltered image's layers as made: the levels, and one more under the quadrature door (the filtered
        /// map itself).
        unsigned prefilteredLayers = 0u;

        const detail::OgreScene *scene = nullptr;
        NodeId sceneId = 0u;   ///< the scene's ONE identity (OgreScene::historyId): what a stored view compares
        Ogre::SceneManager *sceneMgr = nullptr;
        unsigned w = 0u, h = 0u, stride = 0u, octRes = 0u;
        /// The placement counter's per-row words (one per eye and grid row).
        unsigned placeRows = 0u;
        unsigned gridW = 0u, gridH = 0u, uniformProbes = 0u, adaptiveCap = 0u, atlasCols = 0u;
        /// THE TARGET'S SHAPE (PHOTON-GA-VR, LAYERED-STEREO-1): two eyes, one per
        /// LAYER of every screen image (`layers` = 2), each `eyeW` pixels and
        /// `eyeGridW` probe columns wide; the probe LIST holds the two grids side
        /// by side (gridW = 2 x eyeGridW). One eye = one layer and the whole grid.
        bool stereo = false;
        unsigned layers = 1u;
        unsigned eyeW = 0u, eyeGridW = 0u;
        unsigned atlasW = 0u, atlasH = 0u;
        bool targetsReady = false;
        bool atlasNeedsClear = false;
        unsigned frame = 0u;             ///< the sample sequence's input (its MOVING index: `moving`, below)
        /// the moving sample index: `frame` since the view's last scene bind or size change (MovingSample.h, URGENT #157)
        ::jahshaka::engine::detail::MovingSequence moving;
        unsigned adaptiveLast = 0u;      ///< read back from the counter, a frame late
        unsigned adaptiveAsked = 0u;     ///< ...before the cap clamped it
        unsigned long long vramBytes = 0ull;
        /// ...of which the pixel history's pair (GatherStatus::historyBytes).
        unsigned long long historyBytes = 0ull;

        /// THE IRRADIANCE READBACK (GatherTuning::readback): a host-visible
        /// ring of kFramesInFlight full-resolution copies, allocated on the first
        /// frame that asks and freed with the view, and the last retired copy
        /// decoded to floats for GatherStatus.
        /// ...and the uniform cells' records of the same frames (their twin links,
        /// GatherStatus::adaptiveCells), decoded beside the irradiance.
        VkBuffer recReadback = VK_NULL_HANDLE;
        VkDeviceMemory recReadbackMemory = VK_NULL_HANDLE;
        void *recReadbackMapped = nullptr;
        std::vector<unsigned char> adaptiveHost;
        VkBuffer irrReadback = VK_NULL_HANDLE;
        VkDeviceMemory irrReadbackMemory = VK_NULL_HANDLE;
        void *irrReadbackMapped = nullptr;
        std::vector<float> irrHost;
        unsigned irrHostFrame = 0u;
        /// THE HISTORY-COUNT READBACK (GatherTuning::historyReadback, PHOTON-2 stage 0): the same ring shape
        /// over the pixel history the integrate wrote, its count decoded for GatherStatus::historyCount.
        VkBuffer histReadback = VK_NULL_HANDLE;
        VkDeviceMemory histReadbackMemory = VK_NULL_HANDLE;
        void *histReadbackMapped = nullptr;
        std::vector<unsigned char> histHost;
        std::vector<unsigned char> histClassHost;   ///< ...its class bit (bit 21), the same layout
        std::vector<float> histDistHost;            ///< ...its view distance (bits 0-20), the same layout
        std::vector<unsigned char> histStreakHost;  ///< ...and its validity streak (the streak pair), the same layout
        unsigned histHostFrame = 0u;
        /// THE GATHER-HITS READBACK (FAR-SUN-1): the trace's per-ray records (device, one
        /// uvec4 per ray of every uniform probe), a host ring of them and of the atlas rows the
        /// uniform probes occupy (the radiance each ray returned, after the decode's write-back),
        /// allocated on the first frame the arm asks and freed with the view; the last retired
        /// copy decoded for GatherStatus::rays.
        VkBuffer rays = VK_NULL_HANDLE;
        VkDeviceMemory raysMemory = VK_NULL_HANDLE;
        VkBuffer raysReadback = VK_NULL_HANDLE;
        VkDeviceMemory raysReadbackMemory = VK_NULL_HANDLE;
        void *raysReadbackMapped = nullptr;
        VkBuffer raysAtlasReadback = VK_NULL_HANDLE;
        VkDeviceMemory raysAtlasReadbackMemory = VK_NULL_HANDLE;
        void *raysAtlasReadbackMapped = nullptr;
        std::vector<GatherRay> raysHost;
        unsigned raysHostFrame = 0u;
        /// The bytes of one ring slot of each (the uniform probes' records - TWO uvec4 a ray, the second the hit's position
        /// and distance as floats: REDS-1, a reader must name the texel a hit answered from; their atlas rows).
        VkDeviceSize raysSlotBytes() const { return VkDeviceSize(uniformProbes) * 64u * 32u; }
        unsigned raysAtlasRows() const { return ((uniformProbes + atlasCols - 1u) / std::max(atlasCols, 1u)) * 8u; }
        VkDeviceSize raysAtlasSlotBytes() const { return VkDeviceSize(atlasW) * raysAtlasRows() * 8u; }

        struct Pending {
            uint32_t frame = 0u;
            bool live = false;
            bool irradiance = false;     ///< this slot of the readback ring was written
            bool rays = false;           ///< ...and of the gather-hits ring (FAR-SUN-1)
            bool history = false;        ///< ...and of the history-count ring (PHOTON-2 stage 0)
            unsigned gatherFrame = 0u;   ///< ...by this gather frame
            /// A HELD frame (the rest, PHOTON-GATHER-1d): only the readback was
            /// recorded — no counter copy to read back.
            bool held = false;
        };
        Pending pending[3];
        /// The four jobs' GPU times are the monitor's rows "gather.place" /
        /// "gather.trace" / "gather.filter" / "gather.integrate" (owner = the
        /// view's key; lane TEST-1) — -1 outside a capture.
        float cpuMs = -1.0f;
        /// THE FRAME BETWEEN ITS TWO HALVES (record -> finish, PHOTON-HIT-SHADE-1):
        /// what the second half needs of the first.
        bool finishPending = false;
        bool finishHold = false;
        bool finishTraced = false;
        GatherInputs finishIn;
        unsigned finishRing = 0u;
        bool finishTemporal = false;
        double finishCpuMs = 0.0;
    };

    bool makePipelines(std::string &err);
    /// The rest clock K as the host knows it (statsInto, restDemandComplete; OgreScreenProbeGather.cpp says how).
    static unsigned restKnownOf(const View &v);
    static bool everyCellHeldOf(const View &v, unsigned restN);
    bool ensureTargets(View &v, const GatherInputs &in, unsigned stride, unsigned octRes,
                       unsigned adaptiveCap, std::string &err);
    void drop(View &v);
    /// The adaptive count (and the irradiance readback) of the frames that have retired.
    void readPending(View &v);
    /// A HELD frame (PHOTON-GATHER-1d): the view has been at rest for N frames,
    /// its answer IS the rest mean, and nothing is dispatched — the irradiance
    /// is re-bound (and copied out when the readback door asks).
    void hold(View &v, const GatherInputs &in, bool temporal);
    void clearAtlas(View &v, VkCommandBuffer cmd);

    GatherHost &mHost;
    std::unordered_map<const void *, View> mViews;
    /// THE SHOT-VIEW FOLD (PHOTON-7 stage 10-3): a screenshot's shot view is destroyed right after its pixel readback,
    /// before its last traced frame's counter slot retires - `forget` folds that slot (the device finished it: the
    /// readback waited) and keeps its starved counts here, per scene, with the frame the view last recorded. statsInto
    /// reports them as THE LAST SHOT's (GatherStatus::shotStarved*, never merged into the live views' numbers), and the
    /// entry dies with the scene (forgetScene: no new scene reads a dead one's at its address).
    struct ForgottenView {
        unsigned starvedDiffuse = 0u, starvedRough = 0u;
    };
    std::unordered_map<const detail::OgreScene *, ForgottenView> mForgotten;

    VkDescriptorSetLayout mPlaceLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout mTraceLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout mFilterLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout mIntegrateLayout = VK_NULL_HANDLE;
    VkPipelineLayout mPlacePipeLayout = VK_NULL_HANDLE;
    VkPipelineLayout mTracePipeLayout = VK_NULL_HANDLE;
    VkPipelineLayout mFilterPipeLayout = VK_NULL_HANDLE;
    VkPipelineLayout mIntegratePipeLayout = VK_NULL_HANDLE;
    VkPipeline mPlacePipeline = VK_NULL_HANDLE;
    /// THE PLACEMENT'S SECOND PASS (PHOTON-VIEW-NOISE-1): the same source built with
    /// JAH_PLACE_SELECT, on the placement's layout — the budget's winners in a fixed order.
    VkPipelineLayout mPlaceSelectPipeLayout = VK_NULL_HANDLE;
    VkPipeline mPlaceSelectPipeline = VK_NULL_HANDLE;
    VkShaderModule mPlaceSelectModule = VK_NULL_HANDLE;
    VkPipeline mTracePipeline = VK_NULL_HANDLE;
    VkPipeline mFilterPipeline = VK_NULL_HANDLE;
    VkPipeline mIntegratePipeline = VK_NULL_HANDLE;
    VkShaderModule mPlaceModule = VK_NULL_HANDLE;
    VkShaderModule mTraceModule = VK_NULL_HANDLE;
    VkShaderModule mFilterModule = VK_NULL_HANDLE;
    VkShaderModule mIntegrateModule = VK_NULL_HANDLE;
    /// THE RESUME's FIVE JOBS (PHOTON-7 stage 8B, B1; rq_probe_resume.comp): the test, the brick pyramids, the clock,
    /// the finalize and the ring - one layout, a pipeline each.
    static constexpr unsigned kResumeJobs = 5u;
    enum ResumeJob : unsigned { kResumeTest = 0u, kResumePyramid = 1u, kResumeClock = 2u, kResumeFinal = 3u, kResumeRing = 4u };
    VkDescriptorSetLayout mResumeLayout = VK_NULL_HANDLE;
    VkPipelineLayout mResumePipeLayout[kResumeJobs] = {};
    VkShaderModule mResumeModule[kResumeJobs] = {};
    VkPipeline mResumePipeline[kResumeJobs] = {};
    VkDescriptorPool mPool = VK_NULL_HANDLE;
    /// The pipelines could not be made on this device: say so ONCE and take the
    /// fallback picture (the cones and the field) for the rest of the process.
    /// A failed ALLOCATION does not latch — see `record`.
    bool mFailed = false;
    /// The "gather is on" line said (record(), the first frame its pipelines are there).
    bool mAnnounced = false;
    /// ...and why, for `GiStatus::gather.error`: a row that silently does
    /// nothing is the worst of the three outcomes.
    std::string mLastError;
    /// This device's guaranteed work-group ceiling on X (0 until the pipelines
    /// are made), and whether the clamp has been said once.
    uint32_t mMaxWorkGroupX = 0u;
    /// ...and its largest 2D image side (the atlas' height grows with the
    /// adaptive cap; an image past it is not an allocation failure, it is a lost
    /// device — found by vr.gather_stereo's first draft, whose uncapped tuning
    /// asked for a 131,072-texel-tall atlas: Xid 69).
    uint32_t mMaxImageDim = 0u;
    bool mSaidWorkGroupClamp = false;
};


}   // namespace engine
}   // namespace jahshaka
