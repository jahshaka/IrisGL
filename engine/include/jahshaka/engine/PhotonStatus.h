// WHAT PHOTON PUBLISHES - engine-neutral values, one subject: a view's converged answer, the dispatch and binding counts, the
// gather's, the cards', the far cache's and the scene's GI status, the changed regions. First:
// PHOTON'S DISPATCH COUNT — the test door of ENGINE-UPGRADE-2B stage 3 (ONE GI REGION: every Photon
// compute dispatch is made inside PhotonComponent's GI region; its Compute span is compute-legal).
// Counters only, process-wide (the dispatch sites are the voxel classes, which know no scene).
#ifndef JAHSHAKA_ENGINE_PHOTONSTATUS_H
#define JAHSHAKA_ENGINE_PHOTONSTATUS_H

#include <cstdint>
#include <string>
#include <vector>
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Math.h"
#include "jahshaka/engine/Photon.h"

namespace jahshaka {
namespace engine {

/// A VIEW HAS CONVERGED (ViewFrames::converged): a statement for a shot and for a test; it stops no work. True when its frame was
/// complete; its gather and its reflection are at their caps since the last change of the scene or of the view; every resident card
/// and every far probe the rays read has had `visitsAsked` visits since the last change of the light, which leaves at most
/// 1 / 255 of a bounce old; and a smoothed SMAA has drawn its own count of frames since.
struct ConvergedStatus {
    bool converged = false;
    /// What is still owed: bit 0 the frame, 1 the gather, 2 the reflection, 3 the cards, 4 the far probes, 5 the SMAA.
    unsigned owed = 1u;
    unsigned still = 0u;             ///< the view's frames since the last change
    unsigned visitsLeast = 0u, visitsAsked = 0u;
    float    staleShare = 1.0f;      ///< the old light left in the bounce, at most
    float    reflectance = -1.0f;    ///< the light a bounce returns: the cards' mean diffuse, by area (-1: not read yet)
    unsigned bound = 0u;             ///< the frames from a change of the scene by which it is due (0: not known yet)
};

struct PhotonDispatchStatus {
    /// Photon compute dispatches made inside the GI region, ever.
    unsigned long long inRegion = 0;
    /// ...and outside every region (an event, a tool, a path the region does not cover): the bar is 0.
    unsigned long long outsideRegion = 0;
    /// The mip chains' dispatches (ENGINE-UPGRADE-ASYNC-3 stage 1: one a level, through the door), ever.
    unsigned long long mipDispatches = 0;
    /// The mip jobs ever pooled (one per format, volume size and level: a rebuild adds none).
    unsigned long long mipJobs = 0;
    /// Brackets the region check opened (setPhotonRegionBracketCheck), ever.
    unsigned long long regionBrackets = 0;
    /// THE COMPUTE REGION'S TWO COUNTS (ENGINE-UPGRADE-ASYNC-3 stage 1): the door's dispatches made
    /// while a Compute region was open, and the RENDER SYSTEM's own dispatches recorded in the same
    /// spans (the fork's VulkanRenderSystem count) - equal when nothing dispatches around the door.
    unsigned long long doorInCompute = 0;
    unsigned long long renderSystemInCompute = 0;
};
PhotonDispatchStatus photonDispatchStatus();

/// THE REGION'S BRACKET CHECK (ENGINE-UPGRADE-ASYNC-3 stage 1) — stage 1's acceptance instrument for
/// gi.region_compute_only, the row's door and not a shipped path (nothing in the product sets it): while on, the
/// outermost open of every GI region opens the fork's async compute bracket on its IN-ORDER arm (the
/// graphics queue still records; the queue's async arm is switched off while the check runs) and its
/// close ends it. The fork refuses every graphics-only command inside a bracket in either arm (an
/// Ogre exception naming it, logged), so a region that records one is seen. Off restores the arm.
void setPhotonRegionBracketCheck(bool on);

/// THE GI BINDING BY READER (ENGINE-UPGRADE-ASYNC-3 stage 2): a scene's GI (its voxel volumes, its
/// field) is bound only on the passes that sample it. Counts of the PBS/Atom pass preparations, ever,
/// for a pass whose scene HAS a GI binding: on a reader pass (bound) and on a pass marked as sampling
/// none (the G-buffer prepasses, the card capture, the overlays: not bound).
struct PhotonBindingStatus {
    unsigned long long readerPrepares = 0;
    unsigned long long nonReaderPrepares = 0;
};
PhotonBindingStatus photonBindingStatus();

/// THE OPAQUE PASSES' PHOTON BINDINGS (PHOTON-7 stage 7, 7-1; L4: the opaque passes read ONLY screen-space products,
/// all made before them; the world caches feed the traces only). One record per (pass, host) the listener prepared:
/// every Photon texture the pass binds, by the register name its pieces declare it at. The WORLD CACHES are listed per
/// register family with their count (`vctProbes x4` - the voxel cascades' ten light volumes a cascade; `ifdColour`,
/// `ifdDepth` - the irradiance field); the SCREEN PRODUCTS by their one name (photonScreenProducts()). A pass whose
/// scene has no Photon binding at all lists nothing. Process-wide, written on the render thread at each colour pass's
/// preparation (the newest preparation of a pass replaces its record), read under a lock.
struct PhotonPassBindingRecord {
    /// The compositor pass's profiling id ("Jahshaka opaque", "Jahshaka atom decode", "Jahshaka refractives",
    /// "Jahshaka hit decode", ...): the chain names every pass it builds.
    std::string pass;
    /// The Hlms host that prepared it: "HlmsPbs" or "HlmsAtom".
    std::string host;
    /// Root's frame number at that preparation.
    unsigned long long frame = 0;
    /// Every Photon texture bound, in binding order.
    std::vector<std::string> bound;
};
std::vector<PhotonPassBindingRecord> photonPassBindings();
/// Forget every record (a row reads the frames after it).
void resetPhotonPassBindings();
/// L4's allowed list: the five SCREEN products an opaque pass may read (the diffuse, the rough specular, the
/// reflection, the sun contact, the area lights' visibility), by the names photonPassBindings()
/// lists them under.
const std::vector<std::string> &photonScreenProducts();

class Scene;
/// THE IRRADIANCE FIELD'S VARIANCE STOP (ENGINE-UPGRADE-2B stage 4): the generation job's own
/// counts, read back from the GPU (lagging a few frames). Zero when the scene has no field.
struct PhotonFieldStatus {
    bool field = false;
    unsigned probes = 0;
    /// Probes integrations made, ever (the job's own count: a stopped or converged probe a
    /// refinement skips is not one).
    unsigned long long integrations = 0;
    /// Probes stopped by the variance stop, by the last reading, less those restarted after it (the per-slot ledger).
    unsigned probesStopped = 0;
    /// The stop's rule: the fewest samples (0: the stop is off) and the precision (the 95 % Student-t interval / mean).
    unsigned stopMinSamples = 0;
    float stopPrecision = 0.0f;
};
PhotonFieldStatus photonFieldStatus(const Scene &scene);

/// ONE GATHER RAY, AS THE GATHER-HITS INSTRUMENT READ IT (FAR-SUN-1; GatherStatus::rays).
struct GatherRay {
    /// What answered it (GatherRay::Source), and for the voxels the FINEST cascade that did.
    enum Source : unsigned char { None = 0, Card = 1, Voxel = 2, Sky = 3, Decode = 4, DecodeFar = 5,
                                  Dropped = 6 };
    unsigned char source = None;
    unsigned char cascade = 0;
    /// Its uniform probe's cell (the probe's screen block is cell x stride) and its octahedral
    /// texel (y x octRes + x).
    unsigned short cellX = 0, cellY = 0;
    unsigned char ray = 0;
    /// The radiance the ray RETURNED, read from the probe's atlas after the decode's write-back
    /// (so a decode record's answer is in it; a dropped one reads 0) — the rgb the probe's SH
    /// is projected from, before any filter.
    float radiance[3] = { 0.0f, 0.0f, 0.0f };
    /// The hit: its distance (-1 = the sky), its world point (half precision) and its geometric
    /// normal (snorm8 per component; ZERO for a far hit, which names no triangle), and THE SUN'S VISIBILITY THERE — the hit's own sun ray against
    /// the shadow casters, whatever answered the ray: with the normal's cosine to the sun, the
    /// truth a source's radiance is held against (a chair's side as much as the street).
    float distance = -1.0f;
    float hitPos[3] = { 0.0f, 0.0f, 0.0f };
    float hitNormal[3] = { 0.0f, 0.0f, 0.0f };
    float sunVisibility = 0.0f;
    /// The ray's quadrature re-weight (what the probe's projection weighs its radiance by).
    float weight = 0.0f;
};

/// What the gather did on the last drawn frame of this scene.
/// ONE RETIRED GATHER FRAME's REST (PHOTON-7 stage 8B, B1; GatherStatus::restLog): its gather frame (GatherStatus::frame's
/// count before it advanced: the frame it traced), its rest clock K, the cells an input reached, held and active after
/// it, and whether every cell held.
struct GatherRestRecord {
    unsigned frame = 0u;
    unsigned restK = 0u;
    unsigned reached = 0u, held = 0u, active = 0u;
    bool everyHeld = false;
    /// THE FAST UPDATE (PHOTON-7 stage 8B, B5): the probes that frame with a ray whose hit moved, and those whose own
    /// amount F passed one half (rq_probe_gather.comp's instrument)
    unsigned movingProbes = 0u, fastProbes = 0u;
    /// ...and B3's hand-over: the longest a held cell's picture began to walk that frame, in frames (M = ceil(delta /
    /// one code)); 0 none began
    unsigned handoverM = 0u;
    /// ...and B3's refinement: a card region re-rested a held cell in the background that frame (its rest restarted, its
    /// picture held - the hold waits for its rest and its hand-over)
    bool refined = false;
};

struct GatherStatus {
    /// The scene's row resolved ON: `GiParams::gather` is On and this machine
    /// traces (a ray-capable device, the project's ray row not Off).
    bool on = false;
    /// ...and a view actually dispatched it. False with `on` true means no view
    /// of this scene carries the prepass the probes read their surface from.
    bool running = false;
    unsigned stride = 0u, octRes = 0u, raysPerProbe = 0u;
    /// THE NEW MODULE's RAYS (the arm photon.module; 0 with it off): the last finished frame's rays, those that hit, and those of
    /// them that returned no light: that met no valid card; that met the back of a one-sided surface. ...and the hits' shadow rays.
    unsigned photonRays = 0u, photonHits = 0u, photonHitsNoCard = 0u, photonHitsBack = 0u, photonShadowRays = 0u, photonHitsRefused = 0u;
    unsigned photonReflectRays = 0u, photonReflectCalls = 0u, photonReflectFramesAtCap = 0u; float photonReflectSe = -1.0f;   ///< ...and its reflection's: the pixels that sent a ray; all its trace calls; the frames since its memory was full; its error as shown, relative
    /// ...the frames in its diffuse mean (at most 10, 512 once the view has converged); its frames at the cap (0 inside a cap after an input moved: the view, a mover, a light, a card), the pixels
    /// its last finished frame left BLACK (newly seen, no probe on their surface), those lit by the far cache at their own point, its error relative to the light (-1: none yet).
    unsigned photonFramesAtCap = 0u, photonMeanFrames = 0u, photonUnlit = 0u, photonFarPixels = 0u;
    float photonSe = -1.0f, photonRoughSe = -1.0f /* its rough lobe's */; bool photonRan = false;   ///< (its job ran in a view of this scene)
    /// ...its FAR CACHE: the pool's probes held (of 8,192), those read lately, the cells asked for that found no place; the newest
    /// finished frame's rays and trace calls; the probes' visits made; the means' relative standard error (-1: none yet).
    /// `farVisitsLeast`: the fewest visits since the last change of the light of a probe the rays still read; `farFramesAtCap` the
    /// frames that has been a whole mean's.
    unsigned farProbes = 0u, farInUse = 0u, farVisitsLeast = 0u, farFramesAtCap = 0u, farUnplaced = 0u, farRays = 0u, farCalls = 0u;
    unsigned farRound = 0u;   ///< the frames a round of the visits of those read takes
    unsigned long long farVisits = 0ull;
    float farSe = -1.0f;
    /// The uniform grid, in probes.
    unsigned probesX = 0u, probesY = 0u, probes = 0u;
    /// ...and the adaptive probes the last frame appended, against its cap.
    unsigned adaptive = 0u, adaptiveCap = 0u;
    /// WHAT THE PLACEMENT JOB ASKED FOR, before the cap. `adaptive` is
    /// `min(requested, cap)`, so a test that asserts `adaptive <= cap` asserts
    /// an arithmetic identity and a test that asserts `adaptive == 0` under a
    /// cap of 0 asserts another (the lead's read). This is the number the cap
    /// is doing something TO: requested above cap is a frame that wanted more
    /// probes than it was allowed.
    unsigned adaptiveRequested = 0u;
    unsigned long long raysPerFrame = 0ull;
    /// The view the numbers below were measured on.
    unsigned targetW = 0u, targetH = 0u;
    /// A TWO-EYE TARGET (PHOTON-GA-VR): the probe list is two grids, one per
    /// eye's layer, `eyeProbesX` columns each (probesX = 2 x eyeProbesX); with
    /// one eye `eyeProbesX` = probesX. `targetW` is the eye PAIR's width.
    bool stereo = false;
    unsigned eyeProbesX = 0u;
    /// THE VIEW'S RESIDENT VRAM, in bytes (PHOTON-GA-VR): the octahedral
    /// radiance + hit-distance atlas, the probe records, the full-resolution
    /// irradiance target (8 B a pixel), the pixel history and the rest mean
    /// (8 B a pixel; none for a stereo view, which never rests) — and of it,
    /// `historyBytes`: the history's two packed halves, 16 B a pixel (8 B a
    /// texel each; the rgba16f + r32ui pairs before it were 24).
    unsigned long long vramBytes = 0ull;
    unsigned long long historyBytes = 0ull;
    /// GPU milliseconds per stage — each the frame monitor's row for its job
    /// ("gather.place" ... "gather.integrate"; one GPU-timing facility, lane
    /// TEST-1): -1 unless a capture is running (no query pool exists outside
    /// one) and until the first answer comes back, several frames later — and
    /// the CPU cost of RECORDING them on the thread that draws.
    float placeMs = -1.0f;
    float traceMs = -1.0f;
    float integrateMs = -1.0f;
    float cpuMs = -1.0f;
    /// ...and the FILTER in probe space (PHOTON-GATHER-1b), its own dispatch.
    float filterMs = -1.0f;
    /// THE PIXEL HISTORY (PHOTON-GATHER-1c): whether it ran on the last frame
    /// (false with the arm "gather.temporal" at 0) and the view's age
    /// (consecutive frames it has been written; 0 on a first frame, a resize, a
    /// scene bind, a tuning change).
    bool temporal = false;
    unsigned historyAge = 0u;
    /// THE SETTLED HISTORY (PHOTON-GATHER-1d; the term `GiStatus::giAtRest`
    /// carries). `restFrames` = the consecutive gathered frames at REST: the
    /// camera unmoved, the scene's lighting unchanged (a light write, an
    /// injection landing — a chain settle, a cascade rebuild or step, the single
    /// volume's own), the scene's geometry unmoved and the surface cache idle,
    /// the estimator unchanged; `settleFrames` = N, the frames a step of
    /// `kGatherSettleCodes` display codes takes to fall under one code through the
    /// history's EMA, N = ceil( ln(1/D) / ln(1 - 1/historyFrames) ) (16 at the
    /// shipped 10 frames), and the length of the REST MEAN: at rest the answer is
    /// handed over from the EMA to a true mean of the rest frames alone over N
    /// frames, IS that mean at the N-th and is then HELD (nothing is dispatched)
    /// — so a still picture is a function of the scene and the camera and not of
    /// its history or of how long it was waited for, and two screenshots of it
    /// agree byte for byte. The held picture is ONE N-sample mean: where a probe's
    /// estimate is noisy (a small bright source at a grazing angle) it keeps that
    /// draw's error until something moves. The pixel history is written with the
    /// handed-over value, so a camera that starts moving again continues from the
    /// rest mean without a pop. THE REST IS NOT THE SETTLE (the fix round):
    /// `sinceRestart` = the frames the history has drawn since its last RESTART
    /// — its birth, a resize, a scene bind, the lever, an estimator-changing
    /// tuning, or a DISCONTINUITY of the scene (a light, sky or material write,
    /// an injection landing; OgreScene::gatherRestartKey). A continuous transform
    /// write (an animation, a socket rider, a mover) is not a restart — the
    /// reprojection follows it per pixel — and it never lets the scene REST. So
    /// `settled` = sinceRestart >= N (true when the history does not run): a
    /// still scene is settled on the frame its rest mean is complete (the two
    /// counts agree), and a scene with a per-frame writer is settled on the N-th
    /// frame of its EMA — a picture that is not byte-stable by nature. A YOUNG
    /// VIEW (a two-frame screenshot) is NOT settled: it shows the raw estimate —
    /// up to 9/255 of probe noise on a Showroom-shaped room.
    unsigned restFrames = 0u;
    unsigned sinceRestart = 0u;
    unsigned settleFrames = 0u;
    /// THE HISTORY's FLOOR h AND THE REST MEAN's LENGTH R (ROUGH-LOBE-HISTORY-1): a true mean for h frames, then an EMA at
    /// 1/h (kHistoryFrames, or the arm gather.historyFrames); R = restLengthOf (the settle, or gather.restFrames when set);
    /// each the latest views' largest, as settleFrames is (= settleFramesOf(historyFrames)). 0 = no view gathered.
    unsigned historyFrames = 0u, restLength = 0u;
    bool settled = true;
    /// THE HOLD ITSELF: EVERY CELL of every latest view of the scene holds (PHOTON-7 stage 8B, B1: the rest is per
    /// screen cell - a cell an input reached resumes, every other cell keeps its rest picture; the view's rest clock
    /// past N means every cell holds).
    bool held = false;
    /// THE CELLS (PHOTON-7 stage 8B, B1), the latest retired frame's (a few frames late): the cells an input reached
    /// that frame, those held and those active after it, those traced as the ring of an active cell; and the frames
    /// any cell resumed on (cumulative).
    unsigned cellsReached = 0u, cellsHeld = 0u, cellsActive = 0u, cellsRing = 0u;
    unsigned long long resumes = 0ull;
    /// ...AND THE RETIRED FRAMES' OWN RECORDS (the last 32, oldest first), by the gather frame each one traced (`frame`
    /// counts them: a record names the frame it belongs to, so a reader attributes it there and not to the frame it
    /// arrived in): its rest clock, the cells reached, held and active, and whether every cell held after it.
    std::vector<GatherRestRecord> restLog;
    /// THE CAMERA CUTS (PHOTON-2 round 2, N3): the frames a view of the gather detected a cut on (a view axis turned
    /// more than 75 degrees or the eye moved more than 100 m between two frames - Lumen's rule) and restarted its
    /// history; the most any view counted.
    unsigned cameraCuts = 0u;
    /// THE FOLIAGE RULE'S OWN ACCEPTS (PHOTON-2 L8, K5's guard): the pixels whose history only the foliage class's
    /// looser test accepted (a depth delta between the 1 % and the 3 % bounds), summed over the gathered frames since
    /// the view began (a few frames late). 0 under gather.classOff by construction.
    unsigned long long foliageRuleAccepts = 0ull;
    /// THE RESTARTS (RLH1-S4): the pixels whose history began again (rq_probe_integrate.comp's own-surface test; with
    /// photon.module on, PhotonGather's), summed over the view's frames (a few frames late); gi.walk_rough.nm_starts.
    unsigned long long ownSurfaceRestarts = 0ull;
    /// THE STARVED PIXELS AT THE HOLD (PHOTON-7 stage 10-3; L8 R2): the pixels whose rest took no sample by the hold - the
    /// diffuse's (the field's fallback answers them) and the rough specular's (the probe or the sky answers them) - the
    /// latest views' last traced frame, the most any view counted. A one-pixel sliver is the typical one.
    unsigned starvedDiffuse = 0u, starvedRough = 0u;
    /// ...AND THE LAST SHOT's (the shot-view fold, PHOTON-7 stage 10-3): a screenshot's shot view is destroyed right after
    /// its readback, before its last traced frame's counters retire, so its own counts are read at its destruction (the
    /// device finished that frame: the readback waited) and kept here for the scene until its next shot. shotValid
    /// false = no shot of this scene has been destroyed yet.
    bool shotValid = false;
    unsigned shotStarvedDiffuse = 0u, shotStarvedRough = 0u;
    /// THE READBACK (`GatherTuning::readback`): the last retired frame's
    /// `probeIrradiance`, row-major, four floats per pixel (rgb = E/pi, the
    /// mean radiance over the cosine-weighted hemisphere of the pixel's own
    /// normal; w = 1 where probes answered, 0 where the fallback owns the
    /// pixel). Empty without the readback, and until a frame has retired.
    std::vector<float> irradiance;
    unsigned irradianceW = 0u, irradianceH = 0u;
    /// Which gather frame the readback is of (the view's frame counter), so a
    /// suite can tell a fresh copy from a repeat.
    unsigned irradianceFrame = 0u;
    /// ...and the view's frame counter NOW: the next frame the gather records
    /// carries this number (GATHER-NOISE-1), so a suite that moves the camera
    /// every frame knows which readback is which pose.
    unsigned frame = 0u;
    /// THE PIXEL HISTORY'S COUNT (GatherTuning::historyReadback; PHOTON-2 stage 0): per pixel, row-major
    /// (historyCountW x historyCountH, the eye pair side by side like `irradiance`), the count the integrate wrote
    /// on gather frame `historyCountFrame` (0..15: 1 = no usable history that frame, n = n - 1 frames carried).
    /// Empty with the arm off and until a frame recorded under it has retired; a HELD frame writes no history and
    /// copies none.
    std::vector<unsigned char> historyCount;
    /// ...and per pixel the SURFACE CLASS the integrate wrote with it (PHOTON-2 K5: 1 = foliage, the cut-out
    /// class of the prepass's normals alpha - written under GatherTuning::classOff too), the same layout.
    std::vector<unsigned char> historyClass;
    /// ...and per pixel the VIEW DISTANCE the integrate wrote (the history word's bits 0-20: linear depth along the
    /// view axis; 0 = no surface), the same layout (PHOTON-2 round 2, M1's moving window).
    std::vector<float> historyDist;
    /// ...and per pixel the history's VALIDITY STREAK (PHOTON-7 stage 8B): the frames its history has been carried
    /// unbroken (0..255; 1 = none usable this frame) - what "the gather saw it before the stop" means (the stillness
    /// door's mask); `historyCount` is the BLEND's N (B5's fast update stores the shortened N'), never an age.
    std::vector<unsigned char> historyStreak;
    unsigned historyCountW = 0u, historyCountH = 0u;
    unsigned historyCountFrame = 0u;
    /// THE GATHER-HITS READBACK (FAR-SUN-1; the arm "gather.hitsReadback"): what answered EVERY
    /// RAY of every uniform probe of the last retired traced frame, row-major over the probe
    /// grid (probesX x probesY) and, inside a probe, by ray (raysPerProbe each). Empty with the
    /// arm off and until a frame that traced under it has retired; a view that holds its rest
    /// traces nothing, so the arm keeps the view tracing.
    std::vector<GatherRay> rays;
    /// ...which gather frame it is of (GatherStatus::frame's counter).
    unsigned raysFrame = 0u;
    /// ...and THE SAME FRAME'S ADAPTIVE TWINS (the readback door too; PHOTON-II-1 F3): per
    /// uniform cell, row-major over the probe grid (probesX x probesY), 1 where the cell got
    /// its second probe that frame. How a suite proves the budget's ranking starves no cell.
    std::vector<unsigned char> adaptiveCells;
    /// WHY IT IS NOT RUNNING, when `on` is true and `running` is false and the
    /// reason is the engine's rather than the view's (no ray device, no
    /// pipelines on this driver, no room for the atlas). Empty is "nothing went
    /// wrong" — a row that silently does nothing is the worst of the three
    /// outcomes.
    std::string error;
};

/// What the contact job did on the last drawn frame of this scene.
struct SunContactStatus {
    /// The row resolved ON: enabled, and this scene traces on this machine.
    bool on = false;
    /// ...and a view dispatched it on its last frame (false with `on` true: no
    /// view of the scene carries the prepass, the view is stereo, or the pass'
    /// shadow node holds no directional caster — `reason` says which).
    bool running = false;
    /// The texture the pixel read, in texels, and the target it covers.
    unsigned width = 0u, height = 0u, targetW = 0u, targetH = 0u;
    /// 1 = one ray per pixel, 2 = one per 2x2 block.
    unsigned divisor = 0u;
    unsigned long long rays = 0ull;
    /// The range the rays were cast to, and the world-space direction they were
    /// cast along (towards the sun: the first directional shadow caster's).
    float range = 0.0f;
    float toSun[3] = { 0.0f, 0.0f, 0.0f };
    /// GPU milliseconds of the dispatch ("sun.contact", the frame monitor's row:
    /// -1 unless a capture is running, lane TEST-1), and the CPU cost of recording it.
    float gpuMs = -1.0f;
    float cpuMs = -1.0f;
    /// Why it is not running when `on` is true; empty when nothing declined.
    std::string reason;
};

/// THE PIXEL'S AREA LIGHT VISIBILITY (PHOTON-7 stage 7, 7-A; ScenePublished::areaVis): the ray tier's trace of each
/// forward LTC light's visible share of its form factor - the ratio over n x n strata of its rectangle, the cards' law
/// (one text, jah_area_strata.glsl), diffuse-weighted and specular-weighted - into the screen product `jahAreaVis` the
/// shading pass multiplies the light's LTC diffuse and specular by (the fork's hook in DoAreaLtcLights). Mono views only
/// (a stereo view declines: its area lights unshadowed).
struct AreaVisStatus {
    /// A view of the scene traced it (or held it) on its last frame.
    bool running = false;
    /// The forward LTC lights it traced (HlmsPbs's order, at most four) and the strata a side (the tier's
    /// GiQualityFacts::cardAreaStrata: the cards' n).
    unsigned lights = 0u, strata = 0u;
    /// The trace grid and the target it covers.
    unsigned traceW = 0u, traceH = 0u, targetW = 0u, targetH = 0u;
    /// Consecutive rest frames; past n^2 of them the view HOLDS (nothing dispatched, the visibility as it is).
    unsigned restFrames = 0u;
    bool held = false;
    unsigned long long rays = 0ull;
    /// GPU milliseconds of the trace and the resolve (the monitor's rows "area.vis" and "area.resolve": -1 outside a
    /// capture) and the CPU cost of recording them.
    float traceMs = -1.0f, resolveMs = -1.0f, cpuMs = -1.0f;
    /// The view's resident VRAM: the two sums' ping-pong and their rest means at the trace's size, the surface words,
    /// the full-resolution RG32_UINT product (eight bytes a pixel).
    unsigned long long vramBytes = 0ull;
    /// Why it is not running, empty when nothing declined (no LTC light in the forward set is the free case).
    std::string reason;
    /// THE READBACK (a test door, the arm area.visReadback): a recent retired frame's `jahAreaVis`, row-major, EIGHT bytes
    /// a pixel - bytes 0-3 the diffuse-weighted visibility of lights 0-3 (unorm8), bytes 4-7 the specular-weighted - the
    /// target's size; empty without the arm.
    std::vector<unsigned char> vis;
    unsigned visW = 0u, visH = 0u;
};

// ---- SURFACE-CACHE phase 2: the capture cache's status and its knobs -------
//
// THE STATE THE CACHE PUBLISHES. SURFACE-CACHE-0's `SurfaceCardSpikeDesc` /
// `Result` / `Action` are DELETED with the spike they measured (their three
// numbers are banked in spikes/surface-cache-0/FINDINGS.md): a measurement
// surface on the public boundary for one test's benefit is exactly the debt
// that lane recorded against itself. What replaces it is a STATUS — the same
// shape every other engine cache publishes — plus the knobs on GiParams.

/// ONE SAMPLE OF ONE CARD TEXEL, read back through an AsyncTextureTicket.
///
/// A TEST AND TOOL PATH, never a per-frame one: it flushes the render system's
/// commands and downloads five one-texel boxes (CLAUDE.md's AsyncTextureTicket
/// rule — a ticket taken over a target the open command buffer has only
/// RECORDED into reads recycled VRAM). It is how a suite asks the one question
/// a picture cannot answer about a card — "is this texel's shadow term
/// occlusion by ANOTHER object" — and how the atlas is read channel by channel
/// when a capture looks wrong.
/// ONE RESIDENT CARD'S LIT RADIANCE, WHOLE (PHOTON-7 stage 5's oracle door, Scene::readCardRadiance): the node and its
/// mesh card's index, the card's side in texels, the cache frames it was last relit (both halves) and last marched (its
/// indirect half) in, and its radiance texel by texel (rgb, row-major, the atlas's rows: row 0 the card's +v side).
struct CardRadiance {
    NodeId node = 0;
    unsigned card = 0u;     ///< its place in the instance's layout (every card the mesh's list cuts)
    unsigned bucket = 0u;   ///< its face: the outward axis's largest component, 2 x axis + (negative)
    unsigned size = 0u;
    unsigned long long lastRelit = 0ull, lastIndirect = 0ull;
    /// The newest cache frame a reader read it (or its admission's).
    unsigned long long lastRead = 0ull;
    std::vector<float> rgb;
};

/// ONE FACE'S DEMAND (PHOTON-7 stage 7, Scene::readCardFaceDemand; the measuring arm cards.demandCount): an item's face
/// bucket (2 x axis + (negative), the hit's facing), every READ of it by each reader (0 the reflection, 1 the gather) -
/// its card's or, none resident, the hit that marked it - cumulative since the arm was set (the settle law's lambda,
/// GiQualityFacts::cardDemandHitFloor, is this count's rate), each reader's newest harvested no-card mark, and the
/// cards of the face resident now. Listed while the arm is on, for every face that was read, marked or is resident.
struct CardFaceDemand {
    NodeId node = 0;
    unsigned bucket = 0u;
    unsigned long long hits[2] = { 0ull, 0ull };
    unsigned long long mark[2] = { 0ull, 0ull };
    unsigned resident = 0u;
};

struct CardSample {
    bool  ok = false;
    float albedo[3] = { 0, 0, 0 };      ///< kD, i.e. the datablock's diffuse ALREADY divided by pi
    float normal[3] = { 0, 0, 0 };      ///< the shading normal in the CARD's own view space
    float emissive[3] = { 0, 0, 0 };    ///< radiance
    float depth = 0.0f;                 ///< world units from the card's near plane; 0 = nothing captured there
    float shadow = 0.0f;                ///< the still world's sun term: 1 lit, 0 occluded (one traced ray)
    float roughness = 0.0f;             ///< the GGX ALPHA (perceptual squared), through fork 16d8e29d4 (was 0043)'s range
    /// THE LIT CARD (the sixth layer, `Jahshaka/CardLight`): the texel's
    /// outgoing diffuse radiance — direct from the scene's lights (the sun
    /// through `shadow`) plus the indirect below plus the emissive. 0 until
    /// the card has been relit.
    float radiance[3] = { 0, 0, 0 };
    /// ...and its cached INDIRECT diffuse half alone (the voxel march from the texel x
    /// kD x pi x the lobe's hemispherical albedo — BRDF_EnvMap's arithmetic); 0 until
    /// the card's indirect has been marched, and 0 in a channel with no diffuse albedo.
    float indirect[3] = { 0, 0, 0 };
    /// THE NEW PHOTON's BOUNCE (photon.module 1; the three above are 0 there): the mean radiance over the texel's cosine
    /// hemisphere (its irradiance / pi, no albedo), the visits since its mean started (0: none yet) and the mean's standard error (of
    /// the three channels' mean; -1 under two visits). `radiance` is then the direct light alone.
    float bounce[3] = { 0, 0, 0 };
    float bounceVisits = 0.0f, bounceSe = -1.0f;
    /// THE INDIRECT LAYER AS STORED (ENGINE-POLISH-PHOTON-1 stage 3): `indirect` where the
    /// channel has a diffuse albedo, the specular lobe's indirect share where it has none.
    float indirectStored[3] = { 0, 0, 0 };
    /// THE SPECULAR LOBE the capture stored (the Specular layer): F0 x kS
    /// (lerp( 0.04, base, metalness ) x kS; 0 for the specular workflows, as in the
    /// voxel store) and the Fresnel-90 weight kS.
    float specularF0[3] = { 0, 0, 0 };
    float specularWeight = 0.0f;
    /// THE FLAT TERM (the relight's, ENGINE-POLISH-PHOTON-1 stage 3): the emissive plus the specular lobe's re-emission -
    /// what the texel sends the same way to every direction; inside `radiance` too.
    float flat[3] = { 0, 0, 0 };
    float open = 1.0f;   ///< THE OPEN FRACTION f (jah_card_open.glsl, the still mode's word); 1 where none of this capture's
    /// THE LAMPS' TRACED VISIBILITY AT THE TEXEL (PHOTON-7 stage 5, 5-3; 48 lamps since 10-4 R9): bit j of `lampMask`
    /// = lamp j of the card's table (`lampIds`, world ids: SceneLightList::documentId's 31 bits), `lampOverflowVis` the
    /// lamps past it (and the area lights); bit j of `lampThroughMask` = lamp j reached through panes (the one read's F3),
    /// which reads `lampThroughVis` (the transmitted lamps' share-weighted visibility); a lamp in neither mask is blocked.
    unsigned long long lampMask = 0ull;
    float lampOverflowVis = 1.0f;
    unsigned long long lampThroughMask = 0ull;
    float lampThroughVis = 1.0f;
    unsigned lampIds[48] = {};
    unsigned lampCount = 0u;
    /// WHICH card and WHICH atlas texel answered (Scene::readCardAt; -1 from
    /// readCardTexel), and whether its radiance carries a marched indirect
    /// half — what gi.card_read_parity holds the ray job's own pick to.
    int      card = -1;
    unsigned texelX = 0u, texelY = 0u;
    bool     lit = false;
    /// THE TEXEL'S OWN SURFACE (ATOM-S3-CARDCAP): the world point and world normal
    /// the sun trace reconstructs from the texel's depth and normal (the relight's
    /// arithmetic), and the lift along the normal its still-world ray started at
    /// (0 until traced) — what gi.card_shadow's reference trace repeats.
    float position[3] = { 0, 0, 0 };
    float worldNormal[3] = { 0, 0, 0 };
    float sunLift = 0.0f;
    /// THE GATHER LAYER AT THE TEXEL (PHOTON-7 stage 10, 10-2a; rq_card_gather.comp): its last TLAS gather's
    /// envColourD (rgb) and the radiance it last REPORTED (a: the card-to-card re-listing's reference, 10-2c). All 0
    /// where the ray tier never gathered (no layer).
    float gather[4] = { 0, 0, 0, 0 };
    /// ...and THE e = 0 COUNTER of the answering card: its last TLAS gather's rays that escaped to the sky (0 for every
    /// card inside a watertight room) and its TRACE CALLS (RELIGHT-A: the relight budget's charge); -1: none read back
    long long gatherSky = -1, gatherTraces = -1;
};

/// THE LAWS ASKED OF A SHIPPED SHADER FUNCTION DIRECTLY (Engine::giLaw; BISTRO-REST-1), each its own test-only job:
/// Share - THE HIT READ's BOUNCE SHARE (gi.share_law, rq_share_law.comp says the modes): mode 0 THE SWEEP - q = (T, D,
/// k, lod): the share and the answer the shipped jah_rq_hit.glsl hands back for a pick holding T and D at coverage k,
/// its read rad = T / k; mode 1 THE LOOP - q = (S, F, rho, k): two halves of one cell reading each other under the
/// Jacobi door from out of phase, u[1] steps, each rounded to the store's half float.
/// Card - A CARD TEXEL's STORED TERMS, ITS READ AND ITS MOVE (gi.card_law, rq_card_law.comp says the modes).
/// Lobe - THE COUPLED DIFFUSE LOBE AS THE RAY JOBS COMPILE IT (gi.lobe_parity, rq_lobe_law.comp says the question):
/// q = (mu_l, mu_v, r, kS), u[1..3] F0 as float bits; a.xyz the pixel's lobe, b.xyz the card store's and read's.
enum class GiLaw : unsigned { Share = 0u, Card = 1u, Lobe = 2u };
struct GiLawQuestion {
    float q[4] = { 0.f, 0.f, 0.f, 0.f };
    unsigned u[4] = { 0u, 0u, 0u, 0u };   ///< u[0] the mode; the rest the law's (its job's head)
};
/// ...its answer: Share mode 0 a = (share, answer, rad, -), mode 1 a = X and b = Y at the last four iterates; Card: its job's head.
struct GiLawAnswer {
    float a[4] = { 0.f, 0.f, 0.f, 0.f };
    float b[4] = { 0.f, 0.f, 0.f, 0.f };
};

/// ONE QUESTION FOR THE RAY JOB'S CARD READ (Engine::cardReadParity): a world
/// point on `node`'s surface and the direction the read treats as "facing"
/// (the ray job passes the reversed ray direction — jah_rq_card.glsl says why).
struct CardReadQuery {
    Vec3   position;
    Vec3   facing;
    NodeId node = 0;
    /// A TRACED question: `position` is a ray's origin and `facing` its
    /// direction; the job traces the scene's TLAS (near copies, as the
    /// reflection does), takes the instance from the hit and the facing from
    /// the hit triangle's geometric normal — the reflection's hit path whole
    /// but the lighting. `node` is ignored.
    bool   trace = false;
};
/// ...and the ray job's answer: the card and texel its GLSL picked, whether the
/// card was lit, and the radiance it would return (0 when not `ok`).
struct CardReadPick {
    bool     ok = false;
    bool     lit = false;
    int      card = -1;
    unsigned texelX = 0u, texelY = 0u;
    float    radiance[3] = { 0, 0, 0 };
    /// A traced question's hit: whether the ray hit, where, and the geometric
    /// normal the job rebuilt there (the facing it asked the pick with).
    bool     hit = false;
    float    hitPoint[3] = { 0, 0, 0 };
    float    hitNormal[3] = { 0, 0, 0 };
    /// ...and the radiance the read sends TOWARDS ITS VIEWER (PHOTON-CARDS-5,
    /// jah_card_view.glsl: the diffuse lobe's view term restored) — a traced
    /// question's ray origin, an untraced one's facing direction (head-on).
    /// `radiance` above is the texel as stored.
    float    viewed[3] = { 0, 0, 0 };
};

/// THE SURFACE CACHE'S OWN STATUS (GiStatus::cards). Every counter is the model
/// `gi.material_swap` set for the voxel side: a suite drives an edit and asserts
/// what the renderer SPENT, not what it looks like.
struct CardCacheStatus {
    bool     built = false;             ///< the atlas exists
    /// The atlas as built: `pages` pages of `pageSize` texels a side across the
    /// five layers, `bytes` of VRAM, `bytesPerTexel` the deliberate format sum.
    unsigned pageSize = 0u;
    unsigned pages = 0u;
    unsigned pagesUsed = 0u;
    unsigned bytesPerTexel = 0u;
    unsigned long long bytes = 0ull;
    /// The emissive layer's format NAME, because it is chosen at runtime from
    /// what the device can render to (RGB9E5 where it is a colour attachment,
    /// R11G11B10F where it is not) and the choice must be visible.
    std::string emissiveFormat;
    /// Residency: the instances holding pages, and their cards.
    unsigned instancesResident = 0u;
    unsigned cardsResident = 0u;
    /// WHICH cards are resident (PHOTON-7 stage 10-3, the resize row): FNV-1a 64 over the resident cards' (node id, card
    /// index) pairs, sorted - equal fingerprints are the same resident set, whatever order it arrived in; 0 with none.
    unsigned long long residentHash = 0ull;
    /// RESIDENCY BY THE READERS' DEMAND (PHOTON-7 stage 5, 5-2): the cards admitted (a face a hit marked, a read
    /// card's re-admission after a move), evicted (unread for the window, an arrival needing the room) and moved by the
    /// atlas's compaction (each re-captured where it lands), cumulative; and under the measuring arm
    /// "cards.demandCount", the readers' hits ( the reflection's that found a card, that found none, the gather's
    /// found, none ).
    unsigned long long admitted = 0ull, evicted = 0ull, compactionMoves = 0ull;
    /// THE REQUEST-ONLY CAPTURE SLOT (SHADER-SYSTEM-1 stage 7, item 2 (A); SurfaceCache::planRequestOnly): the slot passes
    /// run (one item's capture drawn to ask for its permutations, nothing copied), cumulative - 0 at rest - and the
    /// distinct capture keys it has seen drawn with nothing missing.
    unsigned long long requestOnlyPasses = 0ull;
    unsigned requestOnlyKeysBuilt = 0u;
    /// ...THE ARRIVALS' STAMPS (PHOTON-7 stage 5, 5-5: what a law after a stop attributes a capture to): the cache's own
    /// frame (`cacheFrame`, the stamps' clock), the newest face mark among its LAST update's arrivals (`arrivalMarkNewest`,
    /// 0 with none), and the demand read-back's period and lag in those frames (OgreSurfaceCache.cpp's kDemandReadEvery;
    /// a reading is taken once the frame is past its own by the VaoManager's dynamic buffer multiplier: that + 1) - a face
    /// a reader marked by frame s arrives by s + demandReadEvery + demandReadLag.
    unsigned long long cacheFrame = 0ull, arrivalMarkNewest = 0ull;
    unsigned demandReadEvery = 0u, demandReadLag = 0u;
    /// THE DEMAND WINDOW's INPUTS (PHOTON-7 stage 10-3, the exact judge): the last demand change's cache frame, each
    /// reader's FIRST and NEWEST counted stamp since it (0 the reflection, 1 the gather; 0: none), and the lag the window's
    /// closing counts (the read-back's, plus the issue frame's one) - SurfaceCache::demandWindowOpen reads exactly these,
    /// and a law after a stop (tests/support/owed_rows.py) applies that one formula to them.
    unsigned long long demandChangeFrame = 0ull, demandFirst[2] = { 0ull, 0ull }, demandNewest[2] = { 0ull, 0ull };
    unsigned demandOpenLag = 0u;
    /// THE LAMPS' TRACE (PHOTON-7 stage 5, 5-3): the relights whose cards were traced toward their lamps (cumulative)
    /// and the cards traced the last frame.
    unsigned long long lampTraces = 0ull;
    unsigned lampTracedLastFrame = 0u;
    /// ...the most POINT AND SPOT lamps that reached one relit card (its table holds 16), and the largest share of a
    /// card's direct past them (the lamps the table could not hold), since the cache was built.
    unsigned cardLampsMax = 0u;
    float lampOverflowShareMax = 0.0f;
    /// THE FRACTIONAL BYTE (the 5-3 fix): the area lights (never in the table: each one's visibility fractional) and
    /// the lamps past the table share the SunVis layer's blue, weighted by their shares - exact for ONE such lamp a card.
    /// The most area lights that reached one relit card since the build, and the resident cards now with two or more
    /// area lights / with two or more lamps in the byte (area lights and the overflow): where the byte is a mix.
    unsigned cardAreaLampsMax = 0u;
    unsigned cardsMultiArea = 0u, cardsSharedFractional = 0u;
    /// The last lamp trace's rays, at most (its cards' texels x one a point or spot lamp in range of the card and the
    /// strata's n^2 an area light), and n (GiQualityFacts::cardAreaStrata).
    unsigned long long lampRaysLastTrace = 0ull;
    unsigned areaStrata = 0u;
    /// THE INDIRECT HALF BY TLAS RAYS (PHOTON-7 stage 10, 10-2a; rq_card_gather.comp): at the ray tier the relight's
    /// diffuse GI is gathered by the TLAS, its own pass before the relight, into the cache's Gather layer. `gather` is
    /// the life of the cache's counts, read back by the ray tier a fixed number of frames after each dispatch: the
    /// dispatches, the rays traced and what answered each - a card, a cascade, a back face (0), no sample (neither
    /// could shade the hit), the sky (a miss out to the reach) - and the texels gathered, those with no sample at all.
    /// THE e = 0 COUNTER: inside a watertight room `sky` stays 0 (the sealed box, gi.sealed_sky law (6)).
    /// `gatherWaits` = relights whose indirect waited for the ray tier's structure (re-listed: never the voxel rays at
    /// the ray tier).
    struct GatherCounts {
        unsigned long long dispatches = 0ull, rays = 0ull, card = 0ull, voxel = 0ull, backFaces = 0ull,
                           noSample = 0ull, sky = 0ull, texels = 0ull, emptyTexels = 0ull;
        /// ...and the texels whose reads overflowed their card's read list (10-2c: the card then takes the frame's
        /// largest move whole)
        unsigned long long readsOverflowed = 0ull;
        /// ...and the BURIED texels (PHOTON-7 stage 10-3: jahRayOriginBuried - the texel's lift crosses a front face: they
        /// gather nothing), THE TRACE CALLS (RELIGHT-A: every query started) and their sum over the cards' words (equal)
        unsigned long long buried = 0ull, traces = 0ull, tracesByCard = 0ull;
    } gather;
    /// THE NEW PHOTON's CARDS' BOUNCE (photon.module 1), added up over the dispatches read back: its rays (traced), those that
    /// hit, met no valid card, left to the sky, met a one-sided surface's back, asked the far copies; the trace calls; the
    /// texels gathered and those wholly covered. `bounceVisits` the cards' visits made.
    struct BounceCounts {
        unsigned long long dispatches = 0ull, traced = 0ull, hits = 0ull, noCard = 0ull, sky = 0ull, back = 0ull,
                           farRays = 0ull, calls = 0ull, texels = 0ull, covered = 0ull, refused = 0ull;
        /// the newest dispatch's texels of two visits or more: their mean's relative standard error, averaged (-1: none)
        float se = -1.0f;
        /// the visited cards' diffuse reflectance, its largest channel, weighted by area over the last whole round (-1: none yet)
        float reflectance = -1.0f;
    } bounce;
    unsigned long long bounceVisits = 0ull;
    /// ...the means started again (a scene change met the card), the fewest visits a resident card has had
    /// since the last change of any card, the frames that has stood at a whole cap (0: under it), a round's trace calls, and the most frames a card a view reads has waited.
    unsigned long long bounceRestarts = 0ull, bounceWork = 0ull;
    unsigned bounceVisitsLeast = 0u, bounceFramesAtCap = 0u, bounceWaitMost = 0u;
    /// ...the frames a round of visits takes; those in which every card's direct light is traced again, at most; and the fewest visits
    /// since the last change of the light, a card that arrived after it counted with the others (its samples are all later: no old light).
    unsigned bounceRound = 0u, directRound = 0u, bounceSinceLeast = 0u;
    /// THE NEW PHOTON's SCHEDULE: the budget in trace calls a frame, the last frame's charge, the largest of any frame's, and the
    /// largest one card's (a frame may exceed the budget by one card alone).
    unsigned long long traceBudget = 0ull, traceCharge = 0ull, traceChargeMax = 0ull, traceCardMax = 0ull;
    /// ...and WHAT THE GPU COUNTED of it, a few frames late: the frames whose every job's count was read, those of them that
    /// started more than the budget and the open fraction's dearest texels allow; the newest one's calls, charge and texels judged
    /// open (`openTexelsLast`), the most calls of any; added up, the lamps' calls, the open fraction's and its texels.
    struct CallCounts {
        unsigned long long frames = 0ull, over = 0ull, calls = 0ull, charge = 0ull, callsMost = 0ull,
                           lampCalls = 0ull, openCalls = 0ull, openTexels = 0ull, openTexelsLast = 0ull;
    } traceCalls;
    unsigned long long gatherWaits = 0ull;
    /// THE CARD-TO-CARD RE-LISTING (10-2c): the indirect listings a moved card read by the listed one made, and those an
    /// overflowed read list's geometric bound took part in (both inside indirectReported).
    unsigned long long indirectByCards = 0ull, indirectByBound = 0ull;
    /// THE READERS' THRESHOLD (PHOTON-7 stage 10, R3 (a) applied to every reader): the relight frames that moved a card
    /// texel by at least a display code since its last report, or could not be measured (counted as such: `unmeasured`
    /// of them) - `visibleRelights`, what a reader's rest key folds - and those whose every texel stayed under a code
    /// (`subQuantumRelights`). The newest reading's largest move IN CODES (-1: a non-finite move) and the cache frame it
    /// was relit at (a reading arrives at the report's fixed lag).
    unsigned long long visibleRelights = 0ull, subQuantumRelights = 0ull, unmeasuredRelights = 0ull;
    /// THE READERS' HOLD IS OWED (SurfaceCache::restHoldOwed; PhotonComponent::readersHoldOwed): the stop's one decision
    /// not yet taken, its captures, relights or card-to-card rounds still to run, or a report in flight - neither reader
    /// holds, and GiStatus::giAtRest is false, while it is.
    bool readersHoldOwed = false;
    float moveCodesLast = 0.0f;
    unsigned long long moveCodesFrame = 0ull;
    /// THE REST'S DRAIN (10-2d): cards removed because no view reader read them at the pose (inside `evicted`) - at the
    /// rest's one decision (R3 (b)), counted in `restDecisions` (one a demand change, at most).
    unsigned long long restDrained = 0ull, restDecisions = 0ull;
    /// THE LAST REST DECISION's ROOM (PHOTON-7 stage 10, the residency diagnosis): the atlas texels in use and free when
    /// its arrivals were placed, and its arrivals - admitted, and REFUSED for want of free room (non-persistent arrivals
    /// never evict) - each refused one by its node, card index, size and mark (the frame its face was last marked).
    unsigned long long decisionUsedTexels = 0ull, decisionFreeTexels = 0ull;
    unsigned decisionAdmitted = 0u, decisionRefused = 0u;
    /// ...and the READERS the last decision armed with (PHOTON-7 stage 10-3, F1): bit 0 the reflection, bit 1 the
    /// gather - a reader that counted as stale when the decision armed makes no demand, so its bit is clear (3 = both).
    unsigned decisionReaders = 0u;
    struct Refused { NodeId node = 0; unsigned index = 0u, size = 0u; unsigned long long mark = 0ull; };
    std::vector<Refused> decisionRefusedCards;
    /// ...and the window's one drain a change (R3, the lead's Q2: the cards no reader read in the S-frame window leave
    /// once when it closes), counted when it drained a card.
    unsigned long long windowDrains = 0ull;
    /// THE ROOTS OF THE LAST PLAN'S WORK (PHOTON-7 stage 10, R3 (c): each round names its parent move): the moves the
    /// frame's relights trace to - `kind` 'a' a demand arrival, 'd' the rest's one decision, 'w' the window's one drain
    /// (its re-march of every resident card when one left), 'f' the cards.force door's departure (that re-march, at once),
    /// 'v' the voxel store's move (a card listed by the bricks it reads), 'h' moves older than the root ring (born at its
    /// horizon: older still), 'r' a region, an overflow, a material or a relight no root named - each by the cache frame
    /// it was born at, and the deepest round among them (0: a root's own captures; n: listed card to card by a round
    /// n - 1 move).
    struct WorkRoot { char kind = 0; unsigned long long frame = 0ull; };
    std::vector<WorkRoot> workRoots;
    unsigned workRound = 0u;
    unsigned long long demandHits[4] = { 0ull, 0ull, 0ull, 0ull };
    /// The queue: cards waiting for a capture, and the texel budget a frame
    /// spends on them.
    unsigned queueLength = 0u;
    unsigned budgetTexels = 0u;
    /// What the LAST rendered frame spent: cards captured and texels written.
    unsigned capturesLastFrame = 0u;
    unsigned texelsLastFrame = 0u;
    /// ...and the life of the cache, so a suite can difference across an edit.
    unsigned long long captures = 0ull;
    /// Why cards were thrown back on the queue, counted for the life of the
    /// cache: a moved instance, a material edit. (No light re-queues a capture: a
    /// capture holds no light quantity — the sun term is traced, below.)
    unsigned long long invalidTransform = 0ull;
    unsigned long long invalidMaterial = 0ull;
    /// CPU milliseconds the last frame's captures cost, measured around the
    /// capture workspace's own update.
    float captureMs = 0.0f;
    /// ...split, because the two halves are different kinds of work and a lane
    /// that wants to make a capture cheaper has to know which one it is: the
    /// compositor workspace's own update (the pass set-up, the cull, the Hlms
    /// pass buffer, the raster) against the five `vkCmdCopyImage` that move the
    /// page into the atlas.
    float captureWorkspaceMs = 0.0f;
    float captureCopyMs = 0.0f;
    /// ...and the CPU of recording the still world's sun trace (ATOM-S3-CARDCAP):
    /// part of a capture, since a card is not readable before its sun term.
    float captureTraceMs = 0.0f;
    /// THE RAY READ'S TABLES, as they stand: how many card records the GPU
    /// buffer describes, and how many item slots the instance buffer is indexed
    /// over — what the reflection trace's card read (jah_rq_card.glsl) binds.
    unsigned cardRecords = 0u;
    unsigned instanceSlots = 0u;
    /// THE LIT CARD (PHOTON-CARDS-1): the Radiance layer's format name (chosen
    /// from what the device can store to from a compute job — R11G11B10F, else
    /// RGBA16F), the relight budget in texels a frame, what the last frame
    /// relit (cards, texels), the relights for the life of the cache, the light
    /// writes that changed only a card's RADIANCE (a colour, an intensity — no
    /// recapture), and the CPU milliseconds the last frame's relight dispatch
    /// cost to record.
    std::string radianceFormat;
    unsigned lightBudgetTexels = 0u;
    unsigned relitLastFrame = 0u;
    unsigned relitTexelsLastFrame = 0u;
    unsigned long long relights = 0ull;
    unsigned long long invalidRadiance = 0ull;
    float lightMs = 0.0f;
    /// THE INDIRECT HALF's own budget and counters: cards and texels whose
    /// voxel march ran last frame, marches for the life of the cache, the
    /// re-injections that staled the resident set's indirect (one per burst),
    /// and whether the last relight had a chain to march at all.
    unsigned indirectBudgetTexels = 0u;
    unsigned indirectLastFrame = 0u;
    unsigned indirectTexelsLastFrame = 0u;
    unsigned long long indirectRelights = 0ull;
    unsigned long long invalidIndirect = 0ull;
    /// THE INDIRECT HALF'S STALE SET (PHOTON-7 stage 5, 5-1): the cards the GPU's accumulation listed (the light they
    /// gather moved a code since their march; read back a fixed lag of frames late), and those a SLAB region met (a
    /// commit's entering or leaving slab), cumulative; and the frames whose moves could not be measured (the job not
    /// built yet, or a cascade past the cluster table), each of which listed every card.
    unsigned long long indirectReported = 0ull, indirectByRegion = 0ull, indirectOverflows = 0ull;
    /// ...the listings skipped as ANSWERED (older than the listed card's own last march, R3), and the reports never
    /// read because every read-back slot was in flight (PHOTON-7 stage 10, the listing diagnosis): a listed card's GPU
    /// flag stays set until its next march, so a report never read can strand it
    unsigned long long indirectAnswered = 0ull, reportsDropped = 0ull;
    bool indirectOn = false;
    /// THE RELIGHT'S LIGHTS (P1C-LIGHT-LIST), selected from the scene's one light
    /// list at the last relight: the directional, point, spot and area lights whose
    /// range reaches the box of the cards it relit (`lightsInRange`), and the most
    /// lights ONE relit card's own list of 256 could not hold over the cache's life, the
    /// smallest shares at it (`lightsDropped`, GT1-LAMPS; logged once per cache).
    unsigned lightsInRange = 0u;
    unsigned lightsDropped = 0u;
    /// THE STILL WORLD'S SUN TERM (ATOM-S3-CARDCAP): one ray per card texel towards
    /// the sun against the still world's shadow casters (`kRayMaskStillCaster`),
    /// into the ShadowRough layer's x — every card the frame it is captured, and
    /// every card whose term went stale: the sun turned (every resident card) or a
    /// still caster moved (the cards of its old and new sun-projected footprints),
    /// oldest first under the relight's budget. `invalidSun` = sun changes (one per
    /// gesture, the leading edge); `stillTraces` = cards traced for the life of
    /// the cache; the last frame's cards and texels; `stillPending` = stale cards
    /// past the budget; `stillGpuMs` = the job's GPU milliseconds on the last
    /// frame that ran it (the monitor's "cards.still" row: -1 outside a capture). `casterRetraces` = cards a still
    /// caster's change made stale (a transform write, a show/hide, its caster
    /// bit, a change of class, its deletion). `paidUntraced` = cards the new Photon's budget charged a sun trace not made: 0.
    unsigned long long invalidSun = 0ull;
    unsigned long long stillTraces = 0ull;
    unsigned stillTracedLastFrame = 0u;
    unsigned stillTexelsLastFrame = 0u;
    unsigned stillPending = 0u;
    float stillGpuMs = -1.0f;
    unsigned long long casterRetraces = 0ull, paidUntraced = 0ull;
    /// THE MOVERS' SHADOW ON THE CARDS (PHOTON-CARDS-4). A card's sun visibility
    /// is the still term (above) TIMES a traced term for the movers: a transform write of a shadow-casting mover traces sun rays
    /// against the movers alone (`kRayMaskMoverCaster`) from every texel of the
    /// cards inside its sun-projected footprint, old and new, and relights them
    /// in the same frame. `moverCasters` = the traced shadow-casting movers the
    /// last evaluation saw; the last frame's traced cards and texels and the
    /// lifetime count; `moverRetired` = cards whose mover term was dropped because
    /// no footprint reaches them any more (relit, not traced); `moverPending` =
    /// cards past the frame's budget, carried to the next frame (oldest pending
    /// first, nearest among equals — every pending card is traced within
    /// ceil(pending / the cards the budget holds) frames while movers keep moving).
    /// The budget is the relight's own number (`lightBudgetTexels`), spent a
    /// second time on the mover term. `moverGpuMs` / `relightGpuMs` = the trace
    /// job's and the relight job's GPU milliseconds on the last frame that ran
    /// them (the monitor's "cards.movers" / "cards.relight" rows: -1 outside a capture).
    unsigned moverCasters = 0u;
    unsigned moverTracedLastFrame = 0u;
    unsigned moverTexelsLastFrame = 0u;
    unsigned long long moverTraces = 0ull;
    unsigned long long moverRetired = 0ull;
    unsigned moverPending = 0u;
    /// ...and how many frames the OLDEST of them has waited since it went
    /// pending (0 when none waits) — the starvation reading: under the oldest-
    /// first order it stays below ceil(pending / the cards the budget holds).
    unsigned moverPendingAge = 0u;
    float moverGpuMs = -1.0f;
    float relightGpuMs = -1.0f;
};

// ---------------------------------------------------------------------------
// THE CHANGED-REGION LIST (PHOTON-7 stage 3, AB S1; law L2: change drives work). ONE list a frame per scene says WHERE
// the world changed: the producers APPEND at their four points of the frame (the drain, the GI step, the cards' plan,
// the GPU scene's commit and the skin pass) and the list CLOSES before the frame's submit, into the one buffer every
// consumer binds (PhotonComponent::regionBuffer) and this door. Its consumers are re-pointed onto it in the stages that
// move them (4, 5, 6, 8); until then nothing reads it but the door.
// ---------------------------------------------------------------------------
/// WHAT CHANGED IN A LISTED BOX. The value is the kind's word in the GPU list.
enum class GiRegionKind : uint32_t {
    /// a scroll's commit: the cells whose light it re-injected (the entering slab and its band - the faces the shift
    /// moved), or the whole box of a cascade placed anew (a whole build, a jump) or re-injected as a delta inside a
    /// committed one
    Slab = 1,
    Card = 2,          ///< a relit card's instance box (the cards' plan), one per instance however many of its cards
    Edit = 3,          ///< the dirty path's box: geometry or a voxel input changed there (a move, an arrival, an edit)
    Mover = 4,         ///< a moved or skin-posed ray-tier slot's SWEPT box: its bounds this frame joined with last frame's
    /// ...a shadow-casting mover's swept box again, as the occluder of the SUN: its shadow lies along -toSun from it
    /// (GiChangedRegions::toSun) - an AABB of the extrusion would inflate by up to the shadow's 60 m length
    MoverShadow = 5,
    LampShadow = 6,    ///< the range sphere's box of a lamp whose range meets a casting mover (its shadow cannot leave it)
    Lamp = 7,          ///< a lamp's old range sphere joined with its new one (its pose, colour or range changed; it came or went)
    /// ...a relit card's instance box whose relight a SCENE change caused - its first round after a lamp's, the sun's or
    /// a material edit's write (SurfaceCache CardRec::sceneCause; PHOTON-7 8B (A), the lead's ruling): the world changed,
    /// carried through the cache - its readers resume at once. Card (2) is the cache refining (a capture, an eviction,
    /// a convergence round): an estimate converging, the readers' slew.
    CardScene = 8,
    /// a same-mesh material swap's item box whose two materials cover alike (OgreScene::setNodeMaterial): its voxels'
    /// light changed, no occluder moved - only its own bricks wake (MATERIAL-SWAP-1 stage 4, ruling 4)
    Material = 9,
};
constexpr unsigned kGiRegionKindCount = 10u;   ///< indexed by the kind's value (0 unused)
constexpr unsigned kGiRegionCap = 128u;       ///< regions a list holds; past it boxes MERGE (never an overflow)
/// "CANNOT SAY WHERE" (GiChangedRegions::overflow, bits): the sun changed (a directional light, the cloud layer's
/// shadow on it) or the sky did (the environment, the ambient, the fog) - every sun- or sky-lit cache changed - or a
/// change came with no box (a texture's death, a null dirty box).
constexpr uint32_t kGiRegionOverflowSun = 1u;
constexpr uint32_t kGiRegionOverflowSky = 2u;
constexpr uint32_t kGiRegionOverflowSomewhere = 4u;
/// ONE REGION: a world AABB, its kind, and the cascades whose light it may have changed (bit i = cascade i: a box test
/// against each cascade's box at the close; a Slab's own cascade).
struct GiChangedRegion {
    Vec3 lo, hi;
    GiRegionKind kind = GiRegionKind::Edit;
    uint32_t cascadeMask = 0u;
};
/// THE LIST AS IT CLOSED (Scene::giChangedRegions): the last frame that drew the scene.
struct GiChangedRegions {
    bool available = false;          ///< a list has closed since the scene was made
    unsigned long long frame = 0;    ///< the engine frame it closed in
    uint32_t overflow = 0u;          ///< kGiRegionOverflow* bits
    /// THE LIGHTING RESTART (Lumen's only one, LR §2.9): the peak channel of the sun (the first directional light of the
    /// scene's order, colour x power) or of the sky (the ambient's constant band) moved by more than 4x or under 1/4
    /// since the last close. Always with an overflow.
    bool restart = false;
    bool sun = false;                ///< the scene has a sun: `toSun` is its direction
    Vec3 toSun;                      ///< the unit vector from a surface toward the sun, at the close
    uint32_t merges = 0u;            ///< boxes merged into another of their kind at the cap (the dirty path's metric)
    std::vector<GiChangedRegion> regions;   ///< <= kGiRegionCap, in append order
};

/// ONE CASCADE'S BRICK MASK (PHOTON-7 stage 3; Scene::takeGiBrickMask): per 8^3 brick of the cascade's cells, what its
/// LIGHT PASSES changed, in CODES (one code = 1 % of the voxel's own radiance, per channel; the absolute floor is the
/// float store's quantum: kGiBrickFloor), the most over the readings landed since the last take - `direct`: the
/// frame's injections' change of the direct term (exact: the store's own bits compared); `bounce`: how far the frame's
/// FEEDBACK pass moved the total (PHOTON-7 stage 4: the store's own read-back, so a brick at its fixed point reads 0 -
/// the per-brick change the cards' and the field's staleness read in stage 5). Read back a few
/// frames late, never waited on. Bricks x fastest, `dims` per axis, at the box corner `origin` the readings were taken
/// at (a cascade that moved between two readings starts a new mask).
struct GiBrickMask {
    bool available = false;
    int cascade = -1;
    int dims[3] = { 0, 0, 0 };
    Vec3 origin;
    float brickMetres = 0.0f;
    std::vector<float> direct;
    std::vector<float> bounce;
    unsigned readings = 0;           ///< landed readings folded in since the last take
};
/// The brick mask's absolute floor (radiance): the float store's subnormal step (2^-24) is one code (1 %) here, so a
/// change the store can hold is never read below its quantum (R3).
constexpr float kGiBrickFloor = 5.9604645e-08f / 0.01f;

/// What GI is ACHIEVING, as opposed to what GiParams requested — the same
/// "the renderer beats the request" contract as View::sampleCount().
/// Read it after setGlobalIllumination to assert what actually armed.
struct GiStatus {
    /// The mode currently in force (what the scene last accepted).
    GiMode mode = GiMode::Off;
    /// GiParams::updateBudget AS THE SCENE TOOK IT, in every mode (SCRIPT-IN-ENGINE-1 E0): 0 = GI PAUSED - the one route
    /// word the published record carried nowhere (the fields derived from the budget read 0 in other modes too:
    /// ifdProbesPerFrame). Its default is GiParams': a record no frame filled is not paused.
    int    updateBudget = 1;
    /// Whether THIS scene's passes sample its VCT lighting.
    bool   vctBound = false;
    /// THE LIT VOLUME — the OUTERMOST cascade's box, i.e. where the voxels
    /// reach around the camera. Equal corners mean "no volume" (GI off, or
    /// nothing built yet).
    Vec3   boundsMin;
    Vec3   boundsMax;
    /// METRES PER VOXEL of the volume `boundsMin/Max` describe — and UNDER A
    /// CASCADE CHAIN THAT IS THE OUTERMOST, COARSEST CASCADE'S CELL, because
    /// that is the volume those corners describe (render audit I-10).
    ///
    /// There is no single voxel size under a chain, so this scalar is the
    /// COARSEST one; `cascades[i].cell` is every one of them, and the innermost
    /// is what the eye is usually looking at. 0 when there is no
    /// volume. It is the number that says whether GI in a scene means anything
    /// at all — a kilometre-wide volume at 128^3 is computing a constant.
    float  voxelMetres = 0.0f;
    /// How many material edits on this scene have CROSSED the reflection-probe
    /// gate — the point at which a material stops (or starts) being able to
    /// reflect anything, and its shader has to be rebuilt with or without the
    /// per-pixel probe loop (fork 36162ff37+16d8e29d4 (was 0028)). An ordinary parameter push is
    /// free; a crossing is a `flushRenderables` over every renderable wearing
    /// that datablock. The only workflow that crosses repeatedly is a user
    /// dragging Specular Color down through black and back, which crosses
    /// exactly twice; a monotonically rising count on a still scene is a
    /// defect. Cumulative, never reset.
    unsigned probeGateCrossings = 0;
    /// Whether the LAST full refresh re-used the existing voxel arm instead of
    /// tearing it down and building a new one (FIX WAVE B4). False after a
    /// from-scratch build, which is what every mode change, quality change and
    /// post-destruction flush still does. Exposed because the difference is a
    /// factor of several in refresh cost and is otherwise invisible.
    bool   reusedLastRefresh = false;

    // ---- DDGI / IrradianceField (GI_UNIFIED_SPEC.md §4 P1) ----------------
    // Same "what it ACHIEVED" contract as vctBound above: `GiParams::ddgi` is
    // the request, and it can be refused for reasons the caller cannot see (no
    // VCT volume to feed the field, no IFD media staged, a construction that
    // threw). These four are what the shader is actually doing.

    /// THIS scene's passes sample its irradiance field.
    bool   ifdBound = false;
    /// Probes in the field (the product of the three per-axis counts). 0 when
    /// there is no field.
    int    ifdProbes = 0;
    /// Probes the field integrates per frame while a pass is in flight - the
    /// resolved figure, `GiParams::updateBudget` x the field / 8 frames, rounded
    /// up to a power of two (OgreGi.cpp ifdProbesPerFrame). 0 when the budget is 0
    /// (paused: nothing progresses; every event's own pass runs inline) or when
    /// there is no field.
    int    ifdProbesPerFrame = 0;
    /// WHERE THE FIELD IS: the corners of the volume its probe grid spans, as
    /// the engine placed it (the field enlarges that volume by one probe block
    /// per side for its own borders; this is the volume it was given). Equal
    /// corners = no field.
    ///
    /// It is a box of CASCADE 0's size, CENTRED ON THE EYE: its window steps with
    /// the eye one probe plane at a time (PHOTON-7 stage 5, 5-5), which is the only
    /// way to see, from outside, where the leak-free diffuse actually is.
    Vec3 ifdMin;
    Vec3 ifdMax;
    /// How many times the field's window has moved since the last build (ifdScrolls + ifdReplacements, below): 0 on a
    /// still camera, one per probe spacing the eye walks (5-5: the window steps with the eye). Reset by a build.
    unsigned long long ifdFollows = 0;
    /// THE FIELD SCROLLS (PHOTON-WRITER-1): how many probes the LAST step entered -
    /// the planes that entered the window, not the field (0 before any scroll; a
    /// re-placement's whole convergence does not count here).
    unsigned ifdScrollProbes = 0;
    /// How the follows split (PHOTON-WRITER-1): `ifdScrolls` moved the window and
    /// kept every probe that stayed in it; `ifdReplacements` re-placed the whole
    /// field (a resize, or a jump of the whole grid or more - nothing to keep).
    /// ifdFollows = ifdScrolls + ifdReplacements. A re-placement counts ONCE,
    /// however many frames its slabs take (PHOTON-FIELD-ROTATE-1: they are the
    /// "ifd.replace" monitor rows). Reset by a build.
    unsigned long long ifdScrolls = 0;
    unsigned long long ifdReplacements = 0;
    /// THE FIELD'S ESTIMATOR (PHOTON-FIELD-ROTATE-1): a probe's value is the mean of
    /// its integrations, each under a fresh random rotation of its ray set, until it
    /// holds `ifdTargetSamples` or the variance stop ends it. THE FIELD REFINES ONLY WHAT
    /// CHANGED (PHOTON-7 stage 5, 5-4): a probe is MARKED when what its rays read moved a
    /// code of its own irradiance (the GPU's accumulation of the bricks' absolute moves -
    /// `ifdMarkedByMoves` - or an EDIT's box it stands in - `ifdMarkedByRegion`; the sky or
    /// a change with no box marks every probe, `ifdMarkAlls` calls; a SLAB marks nothing, its
    /// moves do - the lead's ruling, PhotonGi.cpp markFieldFromRegions) and
    /// RESTARTS (keep 0, four samples deep: `ifdRestarts`, cumulative since the build); the
    /// rest keep. `ifdOwedRestarts` are marked and not restarted yet, `ifdOwedRefines` below
    /// the target and not stopped, and `ifdWorking` a pass of the field's own window running
    /// (a build, a re-placement, a scroll's entered planes): all zero
    /// = converged, the field costs nothing until the next mark. A PAUSED field (budget 0)
    /// has a target of 1: its restarts run inline and nothing is owed after them.
    unsigned ifdTargetSamples = 0;
    /// ...a restart's (and a fresh integration's) depth in samples (kIfdChangeSamples), and the marks' read-back lag in
    /// frames (a reading is taken once the frame is past its own by the VaoManager's dynamic buffer multiplier: that + 1) -
    /// the constants a law on the field's last write is made of (PHOTON-7 stage 5, 5-5: never a literal in a row).
    unsigned ifdRestartDepth = 0, ifdMarkLag = 0;
    unsigned ifdOwedRestarts = 0, ifdOwedRefines = 0;
    unsigned long long ifdOwedIntegrations = 0;   ///< at most: each restart deep and to the target, each refine to it
    bool ifdWorking = false;
    unsigned long long ifdMarkedByMoves = 0, ifdMarkedByRegion = 0, ifdMarkAlls = 0, ifdRestarts = 0;
    /// The marks' reports a FULL read-back ring could not ticket, KEPT for the next ticket (never dropped; stage 5's read
    /// B3), cumulative: 0 in the shipped ring (the multiplier + 2), non-zero under the test door gi.fieldMarkRingFull.
    unsigned long long ifdReportsKept = 0;
    /// The probe integrations the field's last recorded frame dispatched (its rows' units: the budget's spend, an
    /// upper bound of the GPU's - a stopped probe's group exits early), and THE GRANT it had (the field's integrations a
    /// frame, the same at rest as in motion: 0 = nothing owed).
    unsigned ifdDispatchedLastFrame = 0;
    unsigned ifdGrantLastFrame = 0;
    /// THE READ REGION'S EMPTY PROBES this frame, after its work (PHOTON-7 stage 5, 5-5): the probes of the window less
    /// its guard band (its outer plane) that hold no sample - each one a probe a reader gives no say, a cage weight below
    /// whole. 0 while the band keeps up with the eye (a re-placement, a build or a jump fills in at the budget).
    unsigned ifdReadUnheld = 0;
    /// THE GPU'S OWN COUNT (PHOTON-2 L6): every probe integration the generation job has made since the field's build,
    /// as its last readback found it (four frames late) - differenced over a window, the true integrations a per-
    /// integration price divides by (a skipped or stopped probe's group exits without one).
    unsigned long long ifdIntegrations = 0;
    /// GI IS AT REST = THE SCENE IS HELD: NOTHING THE USER SEES CHANGES AFTER IT READS TRUE (the settle rebuild's
    /// arbiter, OgreScene::stepSettle - its one home; DECISION-settle-rebuild.md 6). It is the arbiter's `settled`:
    /// every stage below at its rest, in order, each read only while every lower one is (settleStage == 4). THE one
    /// settle predicate: a screenshot, the selftest's poses and every "the picture has stopped moving" check wait on it,
    /// in frames - and nothing in the product BLOCKS on it but the screenshot path (THE EDITOR NEVER FREEZES). GI off:
    /// no store or gather owes, and the frame's completeness, a reflection reader's hold and the screen's filter count.
    bool giAtRest = true;
    /// THE ARBITER's STAGE: how many of its four stages are at rest, in order (giAtRest = 4). 0 the STORES owe work (the
    /// chain, the field, the cards' decision and its work - PhotonComponent::giInputsOwed / readersHoldOwed - or the
    /// frame is incomplete); 1 the GATHER moves (its history short of N, a cell not held, or the field's last write
    /// under its settle frames); 2 a REFLECTION reader view does not hold (a texel still taking samples); 3 the SCREEN's
    /// own filter is converging (the smoothed SMAA's weights, JahSmaaSmooth_ps.glsl); 4 held. A stage's stop windows
    /// are open only at a stage at least its own (the reflection's at 2).
    unsigned settleStage = 4;
    /// THE CHAIN STILL OWES VOXEL WORK (PHOTON-7 stage 1's voxel door): a rebuild, a re-voxelisation, a cascade step or an
    /// injection (a light tick, a settle step, a bounce series being measured) - giAtRest's predicate without the
    /// irradiance field's integration. A readback of the voxels (giVoxelVolume, giVoxelStats) taken while it is false
    /// reads the chain's answer for the placements it stands at. False with GI off.
    bool chainOwed = false;
    /// THE CHANGED-REGION LIST (PHOTON-7 stage 3) as it last CLOSED (GiChangedRegions; the regions themselves:
    /// Scene::giChangedRegions): the frame, its regions and their count per kind (by the kind's value), its overflow
    /// bits and restart flag, the merges its cap made; over the scene's life the closes and those that listed anything
    /// (a region or a flag).
    unsigned long long regionFrame = 0;
    unsigned regionCount = 0;
    unsigned regionsByKind[kGiRegionKindCount] = {};
    uint32_t regionOverflow = 0u;
    bool regionRestart = false;
    unsigned regionMerges = 0;
    unsigned long long regionCloses = 0, regionClosesListing = 0;
    /// SSAO IS REFUSED IN THIS SCENE (SSAO-DOUBLE-1; giCarriesOcclusion): true
    /// whenever the mode is not Off — every view that draws this scene builds its
    /// chain without the SSAO passes, whatever its PostFxDesc::ssao asks — with
    /// `ssaoSuppressedReason` saying why (empty when false). False with GI off,
    /// where a view's SSAO runs as asked.
    bool ssaoSuppressed = false;
    std::string ssaoSuppressedReason;

    /// The input that last marked the grid stale, and a serial that moves each
    /// time something does (so a reader can tell two events with the same
    /// reason apart).
    GiStaleReason lastStaleReason = GiStaleReason::None;
    unsigned long long staleSerial = 0;
    /// FROM-SCRATCH GI builds (the VCT arm or an Instant Radiosity re-trace
    /// from setGlobalIllumination or a post-destruction flush) since the scene
    /// was created. A page return, a refresh and an idle frame must never move
    /// it; a mode, quality, grid or bounds change and a destroyed object do.
    unsigned long long rebuilds = 0;

    /// THE MOVEMENT SCAN'S OWN COST (clean-2 lane, 2026-09-13). The renderer
    /// cannot be told that a document node moved — the document writes into the
    /// shared scene graph directly — so it walks every item's world AABB to
    /// find out. That walk used to run on EVERY frame of every probe-lit scene,
    /// still or not (392 / 1961 / 4328 us at 1k / 5k / 10k nodes); it now runs
    /// only on frames where a write was NAMED — the frame's ChangeSet or the
    /// engine's own seams — and re-reads only the named items (U0 3b).
    ///
    /// `giScans` is cumulative and is the assertable half: the delta over N
    /// STILL frames must be 0, and over N frames with something moving, N.
    /// `giScanMicros` is what the last scan that actually ran cost — 0 on a
    /// skipped frame, which is the whole point.
    unsigned long long giScans = 0;
    /// ...of them, the FULL ones (every item re-read: the first, an incomplete change set, a nodeless input). The
    /// rest re-read only the items the frame's change set and the engine's seams named (U0 3b).
    unsigned long long giScansFull = 0;
    double             giScanMicros = 0.0;
    /// EVERY `getWorldAabbUpdated` THIS ENGINE'S OWN GI CODE HAS ASKED FOR,
    /// cumulative. That call walks the node's parent chain and recomputes the
    /// node's whole SIMD block, and there were three separate per-frame walks
    /// making it per item: the movement scan and the two signatures the host
    /// reads to decide whether to re-solve (plus the Forward+ slice walk one
    /// frame in thirty). The acceptance for all four is this counter: its
    /// delta over a STILL frame is 0.
    unsigned long long giAabbReads = 0;

    // ---- PHOTON cascades (PHOTON_SPEC P0) ----------------------------------
    /// ONE live cascade, as BUILT — the counterpart of GiParams::GiCascadeDesc.
    struct CascadeStatus {
        /// Half-extent in metres of the box this cascade covers.
        float halfSize = 0.0f;
        /// Voxel resolution per axis.
        int   resolution = 0;
        /// Metres per voxel (halfSize * 2 / resolution) — the number that says
        /// what this cascade can actually resolve.
        float cell = 0.0f;
        /// Metres of camera travel between re-centres (stepCells * cell).
        float step = 0.0f;
        /// THE NEAR-FIELD RADIUS THIS CASCADE GUARANTEES, in metres:
        /// `halfSize - step - cell` (Types.h's giCascadeGuaranteedRadius and
        /// the rule above it). Inside it the near field is VOXELISED BY THIS
        /// cascade at every moment of any walk — its box always covers that
        /// radius — so the bounce a walker stands in is built at this cell size
        /// and not at the coarser cascade's. It is not a claim about every cone
        /// SAMPLE: a cone aimed outward leaves the box and hands over to the
        /// coarser cascade by construction. Negative means the cascade
        /// guarantees NOTHING — the camera can be outside the box before it
        /// re-centres, which is what every tier but Low did before
        /// CASCADE-STEP-1. The STILL-CAMERA bound: the motion terms are bought
        /// with a cell of slack in the step instead (see the rule). The
        /// assertable form (gi.cascades cases 16a and 16b, and
        /// scripting.e2e.world_modes over both columns).
        float guaranteedRadius = 0.0f;
        /// THE HIT READ'S LEVEL RADIUS (10-2e, giHitLevelRadius): a TLAS hit reads this cascade within it of the GI
        /// camera (max-norm); the guaranteed radius less GiStatus::hitLevelMarginCells of its cells (the outermost reads
        /// by its box).
        float hitLevelRadius = 0.0f;
        /// The world-space centre it is currently built at (quantised to its
        /// own lattice, so it is NOT the camera position).
        Vec3  centre;
        /// The camera position that placement was TAKEN from (the cascade's last re-centre: its lattice cell and the
        /// hysteresis of its next step both read it) — what a placement pin restores (GiPlacementPin, PHOTON-2).
        Vec3  builtCam;
        /// How many times this cascade has been (re)voxelised since the arm was
        /// built. At rest it does not move: a still camera scrolls nothing.
        unsigned long long rebuilds = 0;
        /// This cascade is BEHIND the camera and owes a rebuild it has not been
        /// given a frame for (at most one cascade is rebuilt per frame).
        /// A FLAG, not a queue: a rebuild always happens at the CURRENT camera,
        /// so owing two is the same as owing one. Non-zero only while the
        /// camera is outrunning the scheduler.
        int   pending = 0;
        /// THE INCREMENTAL SCROLL (ENGINE-UPGRADE-U5 stage 1). A camera scroll keeps the voxels the
        /// new box shares with the old one and voxelises only the entering slab, spread over frames
        /// by a per-frame GPU budget; the cascade's placement moves when the slab is complete.
        /// `scrolls` counts the scrolls committed that way (each is also one of `rebuilds`),
        /// `scrollFrames` the frames spent building their slabs, `scrolling` a scroll in flight now.
        unsigned long long scrolls = 0;
        unsigned long long scrollFrames = 0;
        bool  scrolling = false;
        /// TORN, THEN CLEARED (ENGINE-UPGRADE-U5 decision 14.8): a scroll's commit failed half way (the
        /// store part new box, part old), and the whole rebuild that is its only repair failed twice -
        /// so its volumes were set to EMPTY and the cascade stood down: missing bounce, never a wrong
        /// one. Cleared by the next rebuild that succeeds (the camera moving, an edit).
        bool  tornCleared = false;
        /// THE SHELLS' ENDS this cascade's last light injection marched (PHOTON-7 stage 1, L1; its read F1): D_0 ..
        /// D_{n-2} in metres from the march's start - shell j of a voxel's visibility march runs on cascade j's cells
        /// over [D_{j-1}, D_j) - the sum of 8 cells of every cascade of the chain up to j, so EVERY cascade of a chain
        /// reads the same list. Empty before the first injection.
        std::vector<float> shellEnds;
        /// THE WORK LAW'S DOOR (PHOTON-7 stage 2): over every scroll commit of this cascade, cumulative - the voxels its
        /// delta injections LIT (wrote: their direct changed) inside the entering slabs (`commitLitSlab`) and outside
        /// them (`commitLitBand`: the changed direct set), read back a few frames late (`commitCounted` = the commits
        /// whose counts landed; a commit of a cascade INSIDE a committed one, re-injected as a delta, counts too); the
        /// slabs' cells (`commitSlabCells`) and the cells the commit's direct term was COMPUTED over (`commitInjectCells`:
        /// the faces the shift moved, within the cascade's own-cell march). The old commit lit and re-solved the whole
        /// cascade, resolution^3 a commit. `deltaMarched` (PHOTON-7 stage 4): the voxels EVERY delta injection of this
        /// cascade MARCHED, read back - changed or not: its commits', its re-marches inside an outer commit (only the
        /// voxels whose march reaches the outer's moved faces, stage 2's read D4), its lamps'.
        unsigned long long commitLitSlab = 0, commitLitBand = 0, commitSlabCells = 0, commitInjectCells = 0,
                           commitCounted = 0, deltaMarched = 0;
        /// THE FEEDBACK (PHOTON-7 stage 4): the bounces converge by a pass a frame over this cascade's ACTIVE 8^3 bricks -
        /// the bricks of its newest landed reading still active after its frame (`feedbackActive`), whether it owes work
        /// (an activation no landed reading answered yet, or active bricks), and cumulatively the frames it ran a pass,
        /// the bricks those passes ran, the bricks that STOPPED (the tail of their series under a code) and RESUMED (what
        /// their gather could see moved them a code), the bricks whose pass count reached 255 (a door, never a stop) and the
        /// readings that landed.
        unsigned feedbackActive = 0;
        /// ...and of that reading, the bricks STOPPED ON THE OPERATOR'S BOUND: their contraction was never measured from
        /// two real moves, so they resume and stop by the most they re-emit (PHOTON-7 stage 5's read A2) - a door.
        unsigned feedbackOnPrior = 0;
        bool feedbackOwed = false;
        unsigned long long feedbackPasses = 0, feedbackBricksRan = 0, feedbackStops = 0, feedbackResumes = 0,
                           feedbackSaturated = 0, feedbackReadings = 0;
        /// ...THE BUDGET'S CARRY (GiQualityFacts::lightWorkFrames): the active bricks the frames' budgets carried to a
        /// later frame (summed over the readings), and the frames this cascade's owed relight was carried unfinished.
        unsigned long long feedbackCarried = 0, relightCarried = 0;
        /// ...THE WAKES REFUSED (MATERIAL-SWAP-1 stage 1): the stopped bricks a region or a whole activation met and left
        /// stopped because they cannot move - no voxel re-emitted at their last pass (cumulative; a door).
        unsigned long long feedbackRefused = 0;
        /// ...THE STORE's REST BAND B in codes (MATERIAL-SWAP-1 stage 4; the rest law (A), FeedbackRestLaw.h bandCodes):
        /// 2 q + h / (1 - r) at r = the largest operator bound a' its passes met since the cascade's last whole build -
        /// a resting cell sits within B of its fixed point, two histories within 2 B. 0 = no pass landed yet.
        double bandCodes = 0.0;
        /// ...and the relight's rounds completed: its sweep went round the owed box once (cumulative).
        unsigned long long relightRounds = 0;
        /// ...THE RELIGHT'S SPEND (stage 5's read B1): the voxels the spread relit (cumulative), and the cap of its
        /// floor credit at its last owed frame - one 4-plane slab of the owed box or one floor, the larger (a frame
        /// relights at most its credit plus the frame's pool, under GiStatus::relightCount).
        unsigned long long relightVoxels = 0, relightSlab = 0;
        /// THE REGION REBUILDS (PHOTON-7 stage 8A): the region rebuilds served (an edit's box or a mover's, re-voxelised
        /// in place - an edit's also counts in `rebuilds`, the movers' never), the movers' alone, the cells they
        /// re-voxelised (cumulative), and the cascade's debt left (boxes owed to its geometry, to its direct term).
        unsigned long long regionRebuilds = 0, moverRegionRebuilds = 0, regionCells = 0;
        unsigned regionOwed = 0, marchOwed = 0;
        /// THE REGION'S OWN BOUNCE (A2): the passes its rebuilds ran in their frames before their own convergence stopped
        /// them (read back with the feedback's readings; cumulative, and the last frame's - at most 32 a rebuild).
        unsigned long long regionBouncePasses = 0;
        unsigned regionBounceLast = 0;
        /// ...and the region rebuilds that RAN those in-frame passes, counted on the host when they are recorded (the
        /// reading above is a frame's, lost when its cascade ends no feedback that frame; a Material region runs none:
        /// MATERIAL-SWAP-1 stage 5).
        unsigned long long regionBounceRuns = 0;
        /// THE LAG (PHOTON-7 stage 2): the frames from the frame the camera's step test first owed this cascade a
        /// move to the rebuild (a scroll's commit, or a whole rebuild) that placed it for the camera - the last one
        /// and the most since the chain was built.
        unsigned long long lagLast = 0, lagMax = 0;
        /// THE READINGS BELOW ARE THE DEVICE'S OWN COUNTS (ATOM P4b, A5b §3): the
        /// gather that writes the voxeliser's records on the GPU counts as it
        /// writes, into a small readout collected without a stall and read here.
        /// Nothing on the CPU walks the scene to produce them.
        ///
        /// How many GI items this cascade's LAST GATHER put into its box: the
        /// ones with at least one partition inside it — so it follows the
        /// cascade as it scrolls, and reads 0 for one standing in empty space.
        /// Every size is kept at every cascade (a small object by its coverage).
        int   items = 0;
        /// How many GI items passed every predicate of that gather — the attach
        /// set: the GI channel and, with an instance budget
        /// (`GiParams::cascadeInstanceCap` > 0), the budget's pick. Without a
        /// budget that is the whole GI scene and `items` is the part
        /// of it this cascade's box reached.
        int   attached = 0;
        /// CPU milliseconds of that same rebuild (the submission cost on the
        /// frame's own thread). The GPU half is NOT here and cannot be: a
        /// timestamp pair is read back once the GPU has finished the frame, so
        /// it is reported where a late number belongs — the monitor's `vct.cascadeN`
        /// cacheWork rows (fork 1a81f866a+1bccc3f93 (was 0027)).
        float lastCpuMs = -1.0f;
        /// WHICH MESH LOD LEVELS THE ATTACH SET TOOK (ATOM stage 1's hand-off,
        /// ATOM P4 / AT-A10): `voxelLevels[L]` = SUBMESH PARTITIONS at level L,
        /// index 0 the authored geometry, trailing zeros trimmed. A partition is
        /// a 2,001-index run of a level (the voxeliser rejects a whole partition
        /// by its AABB), so a mesh over 667 triangles contributes several
        /// entries for one item; for a scene of meshes with no baked chain it is
        /// `{N}` at level 0.
        ///
        /// The level is decided by THIS CASCADE'S CELL and the mesh's baked
        /// error, never by the camera: the LOD bias (Scene::setLodBias) moves
        /// what is DRAWN and must not move this. (`lodLevels`, the CPU's REQUEST
        /// histogram in items, is DELETED: nothing on the CPU decides a level.)
        std::vector<int> voxelLevels;
        /// HOW MANY TRIANGLES THE ATTACH SET HANDS THIS CASCADE at those levels
        /// — the currency of a voxelisation, since the raster dispatch is sized
        /// by the index count and not by the object count. It is the attach set
        /// and not the enclosed set, so it is the pair of `attached` rather than
        /// of `items`, and it is the number the far-field proxy moves: the same
        /// cascade with the LOD chain off reads the authored total.
        long long voxelTriangles = 0;
        /// HOW MANY COMPUTE DISPATCHES THE LAST BUILD ISSUED (fork ad452604a+155a56bf8+0338ca7f2+c4c80b5f7 (was 0065)):
        /// one per material pool of the chain's shared store per octant, each
        /// sized by the whole volume however few records the pool holds (the
        /// count is a loop bound read on the device). So this says whether a
        /// cascade is paying for the MATERIAL COUNT rather than its geometry: a
        /// scene that shares materials reads a handful whatever its size.
        /// `voxelTriangles` is the geometry half of the same bill. 0 when the
        /// build only cleared the volume (no instance source).
        long long voxelDispatches = 0;
        /// THE RECORDS THE GATHER WROTE for this cascade: one per (instance,
        /// partition) whose world box reaches the cascade's box - what the
        /// voxelise dispatches loop over. The per-partition cull is the device's.
        long long voxelRecords = 0;
        /// Records the gather DROPPED for want of capacity. Must be 0: the
        /// capacity is a bound (every instance at its finest level's partition
        /// count), so a non-zero here is a defect, and it is logged critically.
        long long voxelOverflow = 0;
        /// WHEN THE NUMBERS ABOVE WERE TAKEN (VOXEL-READOUT-1). `items`, `attached`,
        /// `voxelLevels`, `voxelTriangles`, `voxelRecords` and `voxelOverflow` are a
        /// READ-BACK of the gather, and a read-back lands a few frames after the
        /// gather it reads (up to Ogre's mDynamicBufferMultiplier frames in flight):
        /// nothing waits for the device.
        /// `voxelGathers` counts the gathers this cascade has run and
        /// `voxelReadingGather` is the one the numbers describe, so equal = the
        /// newest; a caller that needs that renders frames until they agree.
        long long voxelGathers = 0;
        long long voxelReadingGather = 0;
        /// THE NO-DRAIN SENTRY: read-back requests that SUBMITTED the queue mid-frame
        /// (a submit is where a Vulkan read-back used to wait for the whole GPU).
        /// Cumulative; 0 is the invariant (gi.readout_async).
        long long voxelReadoutFlushes = 0;
        /// THE CASCADE'S LIGHTS (P1C-LIGHT-LIST; PHOTON-7 stage 1), as its last light injection selected
        /// them from the scene's one light list, in its ONE ORDER (peak intensity x range^2, a
        /// directional first): the lights whose range reaches its box (a directional always does; a
        /// point/spot/area light whose range sphere misses the box lights nothing in it and is not
        /// counted), how many of those took one of the 128 slots (the rest - `lightsOverBudget`, the
        /// last of the order - missing from this cascade's voxels; the engine log says so once a
        /// cascade), and `lightCapacity` = the lights A VOXEL takes, the first of the order that reach
        /// it (PhotonVoxelLighting::lightBudgetFor, 16 at 128^3, 128 at 64^3).
        int lightsInRange = 0;
        int lightsInjected = 0;
        int lightCapacity = 0;
        int lightsOverBudget = 0;
        /// THE BOX OVER ITS LIGHT SLOTS (PHOTON-7 stage 1's read F4), over the cascade's life: the most lights in range
        /// of its box at any injection, and the injections whose box held more than its 128 slots - there a coarse
        /// voxel (64^3: its budget IS the slots) takes the box's first 128 rather than its own first K, so the light
        /// it holds depends on the box (L1 broken there). Measured on the three Bistros: at most 5 lights in a model.
        int lightsInRangeMax = 0;
        unsigned long long injectionsOverSlots = 0;
        /// THE BRICK MASK (PHOTON-7 stage 3; GiBrickMask): the cascade's 8^3 bricks; of the LAST landed reading, the
        /// bricks whose direct term changed by at least one code, whose frame's feedback pass moved the total by one,
        /// and either; over the cascade's life the frames that wrote a mask, the readings that landed and the frames
        /// whose reading was skipped (every read-back slot in flight).
        unsigned bricks = 0;
        unsigned bricksDirectLast = 0, bricksBounceLast = 0, bricksActiveLast = 0;
        unsigned long long brickUpdates = 0, brickReadings = 0, brickReadingsSkipped = 0;
        /// NONDET-1's DETECTOR (the measuring arm gi.foreignDetect = N codes; 0 = off, every field 0): over the landed
        /// readings of the frames since the arm came on, the largest word 0 (the injection's relative change of a brick's
        /// direct term) and word 1 (the bounce's of its total), in codes (1 % relative), and the FIRST reading over N - its
        /// light frame (0 = none), word (0 direct, 1 bounce; 0 when both cross), its LARGEST brick in that reading, its value,
        /// the bricks over N in it, and the cascade's skipped readings by then; each word's largest over the record with
        /// its brick; and THE SIGN BAR (word 0 over 100 codes: an old and a new direct term of opposite signs, READ-9):
        /// the readings that held one, and the first - its frame, largest brick, value and the bricks over 100.
        /// A word is written by the pass that CHANGES the store: a value written into the direct term by anything else
        /// shows only when the next injection of that voxel reads it as its old term.
        float foreignDirectMax = 0.0f, foreignBounceMax = 0.0f;
        unsigned foreignDirectMaxBrick = 0, foreignBounceMaxBrick = 0;
        unsigned long long foreignReadings = 0, foreignFirstFrame = 0, foreignFirstSkipped = 0;
        unsigned foreignFirstBrick = 0, foreignFirstWord = 0, foreignFirstCount = 0;
        float foreignFirstCodes = 0.0f;
        unsigned long long signReadings = 0, signFirstFrame = 0;
        unsigned signFirstBrick = 0, signFirstCount = 0;
        float signFirstCodes = 0.0f;
    };
    /// The live cascade chain, innermost first — the voxels of every Vct scene. Empty while GI is off or the chain waits for a camera
    /// (cascadesAwaitingCamera).
    std::vector<CascadeStatus> cascades;
    /// THE FAR-FIELD PROXY, AS APPLIED: whether the cascades are voxelising the
    /// baked LOD levels (`GiParams::cascadeVoxelLod`). It is here so the arm a
    /// measurement is on has a NAME — a switch nothing can report is a switch
    /// nobody can trust. True is the default and the shipped arm.
    bool cascadeVoxelLod = true;
    /// The chain is WANTED but has not been built, because no view has tracked a
    /// camera yet — a camera-centred arm is built around the camera and there is
    /// no honest place to put it before one exists. Distinguishes "no view yet"
    /// from "the build failed", which both read as an empty `cascades` list.
    bool cascadesAwaitingCamera = false;
    /// The arm is WANTED but has not been built because an ALBEDO or EMISSIVE
    /// texture it would voxelise is still streaming (BOOTVOX-1). The voxeliser
    /// copies exactly those two slots into its texture pool, so building now
    /// stores the wrong colours and buys a second, full re-voxelisation the
    /// moment the pixels land — which is what the shipped default scene paid on
    /// every boot. The build happens on the frame the last one is resident, and
    /// the wait is BOUNDED (30 deferrals) so a decode that never completes
    /// cannot park GI: after that the arm is built without them and this reads
    /// false again. The other half of `cascadesAwaitingCamera`'s question —
    /// "the chain is empty, why?".
    bool awaitingVoxelTextures = false;
    /// WHICH COLUMN OF THE TIER TABLE THIS CHAIN WAS BUILT FROM (V1-RIG item 4):
    /// true when the view driving GI is the HEADSET'S, so the chain is the VR
    /// profile's (see GiViewProfile). It is a reading and not a request: the
    /// profile follows the driver, and entering or leaving a session rebuilds
    /// the chain once because the table changed under it.
    bool cascadeProfileVr = false;
    /// How many whole-chain rebuilds the two DIRTY_ALL guards have forced — a
    /// teleport, or a jump longer than a cascade. Cumulative over the scene's
    /// life: a re-solve of the arm does not reset it, only GI going off does.
    unsigned long long cascadeFullRebuilds = 0;
    /// Cascade rebuilds SKIPPED because the frame's budget (one per frame) was
    /// already spent. Cumulative; it is the queue pressure reading.
    unsigned long long cascadeDeferrals = 0;
    /// THE FEEDBACK'S RESTS (PHOTON-7 stage 4): the frames the chain's feedback stopped owing work - its radiance
    /// finished moving (cumulative over the scene's life) - and whether it owes work now (a relight, an unanswered
    /// activation, active bricks: giAtRest waits for it). The post-rebuild settle it replaces (LAMPREST-3) is deleted.
    unsigned long long feedbackRests = 0;
    bool feedbackOwed = false;
    /// THE ONE WRITER (PHOTON-WRITER-1). Every write to a voxel volume's light
    /// goes through one engine function, and a volume is injected AT MOST ONCE
    /// per frame. `chainInjectionRefusals` counts the second injections that
    /// latch refused over the scene's life (the work is left owed, never
    /// dropped) — 0 is the invariant, and a non-zero reading names a path
    /// that asked twice. `chainInjectionsPeakFrame` is the most injections any
    /// ONE frame has spent: at most the chain's size (a from-scratch build or
    /// an at-rest tick injects every cascade once).
    unsigned long long chainInjectionRefusals = 0;
    unsigned chainInjectionsPeakFrame = 0;
    /// HOW MANY OBJECTS ARE RIDING THE MOVER CHANNEL BECAUSE THEY ARE BEING
    /// DRAGGED right now (MOVER-1, GiParams::dragMoverChannel). 0 in a still
    /// scene, 0 for ever with the rule off, and normally 1 during a drag — it
    /// is what the user has hold of. They are NOT in `mobility.movableItems`:
    /// that is what the DOCUMENT resolved, and this is what the gesture
    /// borrowed.
    int dragMovers = 0;
    /// ...and how many gestures have ENDED that way over the scene's life: one
    /// per drag, never one per frame. With `dragMovers` it is the whole reading
    /// — a number that climbs while nothing is being dragged is a defect, and a
    /// drag that never ends is a promotion that never paid its re-voxelisation.
    unsigned long long dragMoverGestures = 0;
    // ---- THE ONE GI SCHEDULER (ENGINE-UPGRADE-1 U0 3c) --------------------------
    // What decides WHEN the scene's GI answers a change — moved over from the mirror's debounce, run once per
    // drained record that carries the scene's GI (an environment frame). Cumulative counts, and the live state.
    unsigned long long schedulerPushes = 0;          ///< configurations applied (a from-scratch answer each)
    unsigned long long schedulerResolves = 0;        ///< re-solves: settles + explicit refreshes
    // ---- THE SETTLE (USAGE-STATS-1 stage 3) -------------------------------------
    // The published frames from the LAST frame that broke the rest (a view's gather restart or moved frame, the
    // field's write, the rest's true -> false edge: each moves the start, so a drag's frames are never inside it) to the
    // frame `giAtRest` went false -> true. Cumulative over the scene's life (a boundary read loses nothing); GI off: 0.
    unsigned long long settles = 0;                  ///< rests reached after a break
    unsigned long long settleFramesLast = 0;         ///< the last settle's frames
    unsigned long long settleFramesTotal = 0;        ///< every settle's frames, summed
    unsigned long long settleFramesMax = 0;          ///< the longest settle's frames
    bool               settlePending = false;        ///< a change waits for the stability window
    unsigned           settleStableFrames = 0;       ///< environment frames it has held still so far
    bool               gestureActive = false;        ///< the drained record's gesture (FrameInputScene::gesture)
    /// Scrolls where MORE THAN HALF of the cascade's volume was new — the
    /// second DIRTY_ALL guard, counted: such a scroll still takes the slab path
    /// (ENGINE-UPGRADE-U5), but its slab is most of the volume, so it is the
    /// reading that says how much of the walking cost the copy is NOT saving.
    unsigned long long cascadeDirtyMajority = 0;
    /// Incremental scrolls dropped before their commit (ENGINE-UPGRADE-U5 stage 1): an edit
    /// reached the scroll's target box while its slab was being built, or a step threw. The
    /// cascade then rebuilds (an edit of its live box) or scrolls again from where it stands.
    unsigned long long cascadeScrollAborts = 0;
    /// Frames a scroll's commit waited for its delta injection's shader, built in the background (PHOTON-7 stage 2:
    /// never compiled in the commit's frame of an ASYNCHRONOUS scene - View::setAsyncShaders - on a frame that owes no
    /// complete picture; 0 in every other scene, which compiles it in its frame: the selftest asserts it, read D3).
    unsigned long long cascadeCommitShaderWaits = 0;
    /// THE RELIGHT'S COUNT A FRAME (GiQualityFacts::lightWorkFrames: the chain's voxels over that many frames) at the
    /// last owed frame: the pool plus the owed cascades' floors (stage 5's read B1; CascadeStatus::relightSlab caps a
    /// cascade's banked floor credit).
    unsigned long long relightCount = 0;
    /// Torn cascades stood down with their volumes cleared (decision 14.8; CascadeStatus::tornCleared).
    unsigned long long cascadeTornCleared = 0;
    /// THE SCREEN-PROBE GATHER's own reading (see GatherStatus). `on` false is
    /// the shipped state and every number below it is zero.
    GatherStatus gather;
    /// THE SURFACE CACHE (SURFACE-CACHE-1b). Zeroed when no cache exists, which
    /// is every scene with `GiParams::cards` off.
    CardCacheStatus cards;
    /// THE VOXEL SIDES' GATHER BY TLAS RAYS (PHOTON-7 stage 10, 10-2b; rq_voxel_sides.comp): the life of the scene's
    /// counts, read back a fixed number of frames after each dispatch - the dispatches (a cascade's pass each), the rays
    /// and what answered each (a card, a cascade, a back face, no sample, the sky), the sides gathered and those with no
    /// sample; `waits` = passes whose structure was not there (each wrote nothing: the store keeps its last value). THE e = 0 COUNTER at the ray tier:
    /// inside a watertight room `sky` stays 0.
    struct VoxelSideCounts {
        unsigned long long dispatches = 0ull, rays = 0ull, card = 0ull, voxel = 0ull, backFaces = 0ull,
                           noSample = 0ull, sky = 0ull, sides = 0ull, emptySides = 0ull, waits = 0ull;
        /// THE BURIED SIDES (PHOTON-7 stage 10-3: jahRayOriginBuried - the side's lift crosses a front face, its origin
        /// inside a solid, a two-sided cell's back at a wall's corner or a contact face): they gather nothing
        unsigned long long buried = 0ull;
        /// THE RING's ORDER (MATERIAL-SWAP-1 stage 5): of `waits`, the mark judge's and the frame's own feedback passes'
        /// (the region rebuilds' in-frame passes are the rest) - both 0 on a warm drag: those two classes are served first
        unsigned long long judgeWaits = 0ull, feedbackWaits = 0ull;
    } voxelSides;
};

}  // namespace engine
}  // namespace jahshaka

#endif  // JAHSHAKA_ENGINE_PHOTONSTATUS_H
