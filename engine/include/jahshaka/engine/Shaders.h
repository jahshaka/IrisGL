#pragma once
// THE ENGINE's SHADERS TYPES - engine-neutral values, one subject (ENGINE-HEADERS-1: split from Types.h by
// declaration name). NOTHING here may reference Ogre, Qt or GL; a new subject is a new header, never an append here.
#include <string>
#include <vector>

namespace jahshaka { namespace engine {

/// THE BACKGROUND SHADER COMPILER (ASYNC-SHADERS-1). After a project is open no
/// compile may freeze the window: a view in asynchronous mode (View::setAsyncShaders)
/// hands a permutation it has not built yet to the engine's compile service, which
/// builds it on its own threads OUTSIDE the frame, and draws the object with a neutral
/// grey placeholder (its own geometry, lit like the scene; shadows too) until it lands.
/// Everything here is process-wide and cheap (atomic reads and a few sums).
struct AsyncShaderStats {
    /// The service is running (EngineConfig / setAsyncShaderThreads) and with how many
    /// threads. 0 threads = every view compiles inside the frame, as before.
    bool               running = false;
    unsigned           threads = 0;
    /// The test door Engine::setAsyncShaderPlaceholdersOnly as the COMPILER holds it (never the host's wish): an
    /// asynchronous view's waiting objects request only their placeholders while it is on.
    bool               placeholdersOnly = false;
    /// Permutations submitted and not landed yet (queued + building + built and waiting
    /// for the next frame to publish them). The status bar's "Compiling shaders (N)".
    unsigned           pending = 0;
    /// Running totals for the process: jobs that finished building, jobs that failed
    /// (the log names the permutation; the object keeps its placeholder).
    unsigned long long completed = 0;
    unsigned long long failed = 0;
    /// Draws made with the placeholder / skipped because not even the placeholder was
    /// built yet — running totals summed over every scene. A warm selftest reads 0 and 0.
    unsigned long long placeholderDraws = 0;
    unsigned long long pendingSkips = 0;
    /// Draws inside the surface cache's captures that met a shader still building — those
    /// capture batches are discarded and retried (the atlas never holds a grey card).
    unsigned long long captureDeferredDraws = 0;
    /// Shaders compiled ON THE SERVICE'S THREADS (running total). Subtract it from
    /// `shaderBuildProgress`'s `compiled` and what remains is every compile a frame
    /// waited for — the live-compile sentry's number (SHADER-WARM-2).
    unsigned           compiledInBackground = 0;
    /// Shaders compiled on any OTHER thread (a frame waited): one counter, read in one load
    /// (the host's live-compile sentry reads this, never compiled - compiledInBackground).
    unsigned           compiledInForeground = 0;
    /// Compute dispatches REFUSED because a pipeline's parameters did not fit its program
    /// (the fork's HlmsCompute::getJahParamsMisfits, checked at a pipeline's first dispatch):
    /// 0 on a sound build - shader.async_after_open asserts it (PHOTON-7 stage 5: two compile
    /// threads built one shared program's parameter definitions at once, and a dispatch read
    /// past its parameters until the GPU lost its context).
    unsigned long long paramsMisfits = 0;
    /// Program loads that FAILED with a compile error, every program of the process (a running total: the fork's
    /// GpuProgram::getJahCompileErrors). Ogre catches and logs a failed load and never throws it, so a compute job
    /// whose shader does not compile never dispatches and the picture is merely wrong: 0 on a sound build - the
    /// engine selftest's verdict (URGENT #83: a piece left out of the light injection's list killed the job silently).
    unsigned long long compileErrors = 0;
    /// WHAT A FRAME BUILT, AND WHAT THE COMPILERS COST (COLD-BOOT-1 stage 3; the lead's ruling 8: counters in the published
    /// status, never log scrapes). Running totals for the process, fed by the fork (its HlmsCompute and its Vulkan render
    /// system, SHADER-SYSTEM-1 3F):
    ///   computeParsedInFrame - compute permutations whose TEMPLATE PARSE ran inside a frame (a compute record's hit
    ///                          skips it: a warm launch's frames read 0);
    ///   computePsoInFrame    - compute pipelines built inside a frame, any path (a parse, a record's hit, a clone);
    ///   computeDestroyWaits / computeDestroyWaitMs - a compute job destroyed while its permutation was COMPILING: the
    ///                          frame waited for that compile to end (a clone's teardown), and how long in all;
    ///   computeJoins / computeJoinMs - a compute dispatch that JOINED its permutation's in-flight background build
    ///                          (a frame that owes its picture waited for the service's result: SHADER-SYSTEM-1 7a R2;
    ///                          stage 7 brings the joins on the frame thread to 0), and how long in all;
    ///   glslangMs            - the time in glslang (source to SPIR-V), every thread summed, and its count;
    ///   graphicsPsoMs / computePsoMs - the time in the driver's pipeline creation (vkCreateGraphicsPipelines /
    ///                          vkCreateComputePipelines through Ogre), every thread summed, and their counts.
    /// (The stage-1 table these replace: spikes/cold-boot-1/S1b, read there by an LD_PRELOAD probe.)
    unsigned long long computeParsedInFrame = 0;
    unsigned long long computePsoInFrame = 0;
    unsigned long long computeDestroyWaits = 0;
    double             computeDestroyWaitMs = 0.0;
    unsigned long long computeJoins = 0;
    double             computeJoinMs = 0.0;
    unsigned long long glslangCompiles = 0;
    double             glslangMs = 0.0;
    unsigned long long graphicsPsos = 0;
    double             graphicsPsoMs = 0.0;
    unsigned long long computePsos = 0;
    double             computePsoMs = 0.0;
    /// WHAT A FRAME BUILT, GRAPHICS AND LOW-LEVEL (SHADER-SYSTEM-1 stage 7a; the fork's Hlms::getJahBuiltInFrame /
    /// getJahCompiledInFrame and HlmsLowLevel::getJahLowLevelBuiltInFrame), running totals for the process:
    ///   graphicsBuiltInFrame    - Hlms permutations built in a frame (the main thread or a blocking pass's compile
    ///                             worker, while the background compiler runs): a pipeline the frame waited for;
    ///   graphicsCompiledInFrame - of them, those whose shader COMPILED in the frame (the rest: a PSO from cached code);
    ///   lowLevelBuiltInFrame    - low-level material pipelines (the post chain's quads - SMAA, the tonemap - and the
    ///                             /Multiview clones): always built in the frame that first draws them.
    /// After the startup gate the editor's frames move none of them: the gate draws what the editor draws.
    unsigned long long graphicsBuiltInFrame = 0;
    unsigned long long graphicsCompiledInFrame = 0;
    unsigned long long lowLevelBuiltInFrame = 0;
    /// THE GATE's LAW (COLD-BOOT-1 stage 4): joins of a ray pipeline build that was NOT finished - a frame or a wait that
    /// blocked on a driver compile (a running total; the teardown's joins are not counted). After the startup gate and
    /// in every editor frame it reads 0: the gate waits on `pending`, never on a join.
    unsigned long long rayBuildsJoinedWaiting = 0;
    /// Of `pending`, the ray pipeline builds in flight (the rest is the background compiler's): the startup gate's
    /// world phases wait for these before their consumers' frames (COLD-BOOT-1 stage 4).
    unsigned           rayBuildsInFlight = 0;
    /// Compute dispatches DEFERRED because their permutation was building in the background (a running total, the
    /// fork's HlmsCompute::getNumDeferredDispatches): a frame that moved it did not do all its work.
    unsigned long long computeDeferred = 0;
    /// THE RAY PIPELINE BUILDS THAT LANDED (SHADER-SYSTEM-1 stage 7): ahead builds joined, a failure included (a running
    /// total; the teardown's joins are not counted). Launched = rayBuildsLanded + rayBuildsInFlight.
    unsigned long long rayBuildsLanded = 0;
    /// THE BACKGROUND COMPILER's REQUESTS (SHADER-SYSTEM-1 stage 7, P3): jobs ever submitted (resolved + outstanding: the
    /// fork's HlmsAsyncCompiler) - a frame that moved it asked for a permutation (a running total).
    unsigned long long submitted = 0;
    /// THE AHEAD PASSES (P3): colour passes the live scenes' render queues prepared AHEAD of a ray route's landing (the
    /// fork's RenderQueue::getNumAheadPasses; a running total) - 0 at rest: no route owed, no ahead hash.
    unsigned long long aheadPasses = 0;
    /// THE AHEAD CLASS (SHADER-SYSTEM-1 stage 7; the owner: faster loading over correctness): the background compiler
    /// serves a frame's OWN requests first and an ahead request (a pass as it will be after a route lands: the ahead
    /// pass, the request-only hit decode) only when the frame's own queue is empty. `aheadRun` - ahead-class jobs the
    /// service took; `aheadPromoted` - ahead jobs a pass drawing NOW asked for, moved to the frame's own queue (the
    /// fork's HlmsAsyncCompiler::getJahAheadRun / getJahPromoted; running totals).
    unsigned long long aheadRun = 0;
    unsigned long long aheadPromoted = 0;
    /// THE ORDER's COUNT: ahead-class jobs the service took while the frame's own queue still held a job (the fork's
    /// HlmsAsyncCompiler::getJahAheadOverOwn, counted under its queue's lock: exact). The class's law reads 0.
    unsigned long long aheadOverOwn = 0;
    /// The permutations a GRAPHICS pass asked of the background compiler, ever (the fork's
    /// HlmsAsyncCompiler::getJahSubmittedGraphics; `submitted` counts the compute jobs too).
    unsigned long long submittedGraphics = 0;
    /// THE COUNTS BY CLASS (SHADER-SYSTEM-1 7.E; the fork's HlmsAsyncCompiler::getJahRequests / getJahResolved, running
    /// totals): a REQUEST is an entry into a class - a submit, or an ahead or replay job moved to the frame's own queue
    /// (promoted, boosted or waited for) - and a resolve is counted in the class the job is in when it is published or
    /// discarded. Requests of the four minus the moves = the submits; the four resolves = the jobs resolved (a moved job
    /// resolves in its frame class). The REPLAY class (7.5): the recorded compute programs a warm boot replays, taken
    /// after every other class, at most the fork's kReplayRunning at once (`replayRunningMax`, the most ever: exact);
    /// `boosted` the replay jobs a frame needed and moved to the front of its own queue.
    unsigned long long frameGraphicsRequests = 0;
    unsigned long long frameComputeRequests = 0;
    unsigned long long aheadRequests = 0;
    unsigned long long replayRequests = 0;
    unsigned long long frameGraphicsResolved = 0;
    unsigned long long frameComputeResolved = 0;
    unsigned long long aheadResolved = 0;
    unsigned long long replayResolved = 0;
    unsigned long long boosted = 0;
    unsigned           replayRunningMax = 0;
    /// THE SETS' COUNTS, "n of m" (SHADER-SYSTEM-1 stage 7.4a; the notice's ONE fact, every host reads it - the app's
    /// toast, jahlab's overlay and LAB BUILDING lines, the headset's surround; engine/src/BuildSets.h). FIVE sets, in this
    /// order: "Materials" (the frame-graphics class's jobs), "Lighting" (the frame-compute class's jobs), "Ray tracing"
    /// (the ray pipelines the ahead builds create), "Textures" (materials awaiting a texture, summed over the scenes) and
    /// "Lighting the world" (the first lighting arm's stages left; the last two from a level: a rise requests, a fall
    /// lands). The ahead class is in NO set (a job moved to a frame class counts there). A BATCH takes in its set's
    /// requests while its intake is open; kQuietFramesToClose publishes with no new request close it and FIX its total;
    /// a later request opens the NEXT batch. `landed` counts its landings (a failure is one; the set's landings fill its
    /// batches oldest first) and NEVER FALLS, nor does `total`. `inFlight` = the set's work not landed yet - queued,
    /// running or awaiting its publish (a ray build's pipelines until its join) - so THE BAR NEVER READS ZERO WHILE WORK
    /// REMAINS: a batch's remaining is max(total - landed, inFlight), DONE only with its intake closed and that 0.
    /// `batches[0]` is the newest, `batches[1]` the one before. `building`: the ray set's longest-running driver
    /// create, by name ("" when none runs; the other sets name none).
    struct BuildSet {
        struct Batch {
            unsigned landed = 0;
            unsigned total = 0;
            unsigned inFlight = 0;
            bool     intakeOpen = false;
        };
        std::string name;
        Batch       batches[2];
        std::string building;
    };
    BuildSet sets[5];
    /// THE RAY TABLE's PROOF (SHADER-SYSTEM-1 stage 7.4a): ahead builds whose pipelines at their join differed from
    /// their kAheadPipelines entry (the engine logs "FAIL: kAheadPipelines[<id>] = n, the build created m"; a running
    /// total, 0 on a sound build).
    unsigned long long rayTableMisfits = 0;
    /// THE CAPTURE's BOUND (SHADER-SYSTEM-1 stage 7.1): captures of an asynchronous scene TAKEN although their frame
    /// closed incomplete (a placeholder drawn, a draw skipped or a material awaiting its texture) because they had
    /// been re-armed kCaptureCompleteFrames times; a running total, 0 when every capture landed at a complete frame.
    unsigned long long capturesTakenIncomplete = 0;
};

/// THE NOTICE's ROWS: ONE RULE FOR EVERY READER (SHADER-SYSTEM-1 stage 7.4b-1) - app.buildProgress(), the open's dialog,
/// the toast and jahlab's LAB BUILDING lines all call buildProgressRows() over the published sets. A row is one batch
/// (`batch` 0 the set's newest; 1 the one before, shown only while not done); `remaining` = max(total - landed, inFlight),
/// so it never reads 0 while the set's work is in flight; done = intake closed and remaining 0. A set with no work is
/// hidden; a set with nothing open is shown done ONE more answer (when `prev`, the CALLER's previous answer, still showed
/// it working), then omitted. Pure and stateless: each caller keeps its own `prev`.
struct BuildProgressRow {
    std::string name;
    unsigned    batch = 0, landed = 0, total = 0, remaining = 0;
    bool        intakeOpen = false;
    std::string building;
    bool done() const { return !intakeOpen && remaining == 0; }
};
std::vector<BuildProgressRow> buildProgressRows(const AsyncShaderStats &now, const std::vector<BuildProgressRow> &prev);

/// THE ENGINE's SHADER IDENTITY, NO DEVICE (SHADER-SYSTEM-1 stage 6a; WARM-SHARE-1's one source, shaderIdentity() in
/// Engine.h): what the shader cache keys on that THE BUILD decides - each layer's key over its build terms only (the GPU's
/// join at the first view's load and are the cache's own: a layer they move is dropped there and named in
/// ShaderCacheStats::layersNotLoaded) - and the engine's two content ids. Equal on every box that runs one build.
struct ShaderIdentity {
    std::string pipelineKey, microcodeKey, hlmsKey, computeKey;   ///< hex: each layer's key over its build terms
    std::string fingerprint;     ///< hex: the four composed (ShaderCacheStats::fingerprint before the GPU's terms join)
    std::string engineBuildId;   ///< JAHSHAKA_ENGINE_BUILD_ID: the engine's C++ and public headers
    std::string raySpirvId;      ///< JAHSHAKA_RAY_SPIRV_ID: the ray tier's SPIR-V ("none": the tier compiled out)
};

/// WHAT A CACHE MERGE DID (mergeShaderCache, Engine.h): `merged` false = REFUSED, `refusal` naming the input and its
/// fault, the target untouched (or, past every check, the file the disk would not take); else each union layer's
/// entries after the merge and, of them, those `from` added.
struct ShaderCacheMerge {
    bool        merged = false;
    std::string refusal;
    unsigned    microcode = 0, microcodeAdded = 0;   ///< SPIR-V blobs, by Ogre's microcode hash
    unsigned    recipes = 0, recipesAdded = 0;       ///< Hlms recipes, every hlms.N.bin, by their content key
    unsigned    compute = 0, computeAdded = 0;       ///< compute records, by their input key (7.7)
};

/// What the persistent shader cache did this run, and what is on disk
/// (SHADER_CACHE_SPEC.md §4.5). `app.shaderCache()` is this struct.
struct ShaderCacheStats {
    /// False when EngineConfig::shaderCacheDir was empty — every other field is
    /// then either zero or still meaningful for the CURRENT RUN (compiled/loaded
    /// count shaders regardless of whether anything is persisted).
    bool               enabled = false;
    /// The resolved directory, whether or not it exists yet.
    std::string        dir;
    /// The composite key (§4.2) as printable hex. A cache written under a
    /// different fingerprint is deleted, never read.
    std::string        fingerprint;
    unsigned long long sizeBytes = 0;
    unsigned           files = 0;
    /// The cap a save is held to (EngineConfig::shaderCacheMaxBytes).
    unsigned long long maxBytes = 0;

    // ---- what was loaded, per layer ----
    bool     pipelineCacheLoaded = false;   ///< VkPipelineCache blob accepted by the driver
    /// WHY pipelineCacheLoaded reads the way it does — the honest per-layer
    /// report the caching audit (F7) asked for. `loadPipelineCache` is void and
    /// the driver's verdict exists only as a log line, so this is scraped from
    /// the render system's own sentences and is the difference between "there
    /// was no blob" and "the driver threw yours away":
    ///   "absent"          nothing on disk to offer
    ///   "accepted"        loaded, N bytes
    ///   "outdated"        header mismatch (device/driver/UUID/hash) — the
    ///                     normal cost of a driver update
    ///   "rejected"        vkCreatePipelineCache refused it
    ///   "silent"          the render system said nothing at all: the PowerVR
    ///                     broken-pipeline-cache workaround makes load and save
    ///                     no-ops (OgreVulkanDevice.cpp), and every launch on
    ///                     such a device pays full PSO creation
    ///   "guard"           the driver died loading the blob last launch (its
    ///                     marker, pipeline.cache.loading, was found): the
    ///                     layer was dropped alone and starts cold once; the
    ///                     other layers stood
    std::string pipelineCacheReason = "absent";
    bool     microcodeLoaded = false;       ///< SPIR-V microcode map read back (the directory's layer or the seed's)
    unsigned microcodeEntries = 0;          ///< entries in the live microcode map
    /// microcode entries USED since the map was loaded - a draw's or a dispatch's find or add; a cache's replay marks
    /// none (its recipe's first find by a draw marks its programs): what the cache's next write stamps as used
    unsigned microcodeUsedThisRun = 0;
    /// THE SEED (EngineConfig::shaderCacheSeedDir), resolved whether or not it exists; empty = no seed.
    std::string seedDir;
    /// What the load did with the seed:
    ///   "off"      no seed configured (or the cache is off)
    ///   "unused"   the directory's own microcode layer loaded; the seed was not read
    ///   "absent"   no manifest in the seed directory
    ///   "loaded"   the microcode map came from the seed (seedEntries entries)
    ///   "stale"    its microcode key is not this build's — not read, a miss
    ///   "corrupt"  a malformed manifest, no microcode line, or a length/checksum mismatch — not read
    ///   "rejected" Ogre threw while reading it
    std::string seedState = "off";
    unsigned    seedEntries = 0;            ///< entries the seed's map held, when "loaded"
    unsigned hlmsCachesLoaded = 0;          ///< Hlms disk caches applied (0..2: PBS, Unlit)
    /// THE COMPUTE LAYER (compute.bin, COLD-BOOT-1 stage 3): the records the load kept (their code compiled off the frame
    /// once the async compiler runs), those REJECTED (the stored source does not hash to its program key: another
    /// compiler's, or damaged) and those dropped STALE (a file they read - the template, a piece - changed).
    unsigned computeRecordsLoaded = 0;
    unsigned computeRecordsRejected = 0;
    unsigned computeRecordsStale = 0;
    /// THE LAYERS THIS LAUNCH's LOAD LEFT EMPTY (SHADER-SYSTEM-1 stage 6a), of "pipeline", "microcode", "hlms" and
    /// "compute", whatever the reason: the layer's key moved (another driver or card: the pipeline and hlms keys hold the
    /// GPU's terms), its file absent or damaged, the driver refusing the pipeline blob (outdated, rejected, or silent on a
    /// device whose pipeline cache is a no-op), every compute record stale. Empty with the cache off. The startup pass runs
    /// while it is not empty: the pass's key is the device-free identity (shaderIdentity()), so a driver change is seen
    /// HERE - its recipes regenerate from a whole microcode layer and compile nothing a count would show.
    std::vector<std::string> layersNotLoaded;

    // ---- shader accounting for THIS process ----
    /// Shaders the compiler actually built this run (GLSL -> SPIR-V).
    unsigned  compiledThisRun = 0;
    /// Shaders served straight out of the microcode cache — glslang never ran.
    /// Counts IN-PROCESS hits too (two shaders generated from byte-identical
    /// source share one microcode entry; the SMAA materials do it three times
    /// every launch), so a genuinely cold run reports a small non-zero value.
    /// "Did the disk cache work" is answered by microcodeLoaded, not by this.
    unsigned  loadedThisRun = 0;
    /// How many shaders the last saved run needed in total. 0 = unknown (no
    /// cache has ever been written). The startup progress counter's denominator.
    unsigned  expectedShaders = 0;
    /// Wall-clock of the last successful save, ms since the Unix epoch; 0 = never.
    long long lastSavedUnixMs = 0;
    /// THE SAVE'S RENDER-THREAD SIDE, this process (FRAME-MONITOR-DOOR-1 stage 4): the saves whose chunked copy
    /// completed and was handed to the writer, the frame messages those copies took, the longest message (the bar:
    /// <= 2 ms) and the longest NON-final step (a chunk of at most 20 entries: <= 1 ms); and the writes the writer
    /// finished ("saved N files").
    unsigned savesCopied = 0;
    unsigned copyMessages = 0;
    double   copyWorstMs = 0.0;
    double   copyChunkWorstMs = 0.0;
    unsigned copyChunkMaxEntries = 0;   ///< the most entries one chunked message took (the guard: <= copyChunkEntries)
    unsigned copyChunkEntries = 0;      ///< K, the chunk's count
    /// The free frames that carried a save step, and those of them whose work exceeded the display period (the
    /// driver's frame-overrun attribution on exactly the save's frames: the guard is 0).
    unsigned copyFrames = 0;
    unsigned copyFrameOverruns = 0;
    unsigned savesWritten = 0;
    /// A SAVE IS IN FLIGHT (SHADER-SYSTEM-1 stage 7a): its chunked copy still continuing on the frames, or its write
    /// on the writer. The startup gate's own save is waited for on it (frames flowing): a launch killed after the gate
    /// keeps what the gate compiled. False after a no-op save and after a failed one alike.
    bool saveInFlight = false;
    // (The engine's own pipelines - the ray tier's, the Atom's - are the compile report's entries: CompileReport.)

    // ---- the two caches the shader HASH addresses (HLMSBITS-1) -------------
    /// THE NUMBER THAT CRASHED THE EDITOR ON 2026-09-14, now readable while the
    /// session is alive. Every shader is looked up by a 32-bit hash built from a
    /// PASS index and a RENDERABLE index; both caches grow for the life of the
    /// process and neither is ever evicted, so "how full are they" is a real
    /// health reading — and past the field's capacity the indices used to spill
    /// into each other silently. Reported as the WORST Hlms (the largest of PBS,
    /// Unlit, low-level), because one full cache is the problem whichever it is.
    unsigned passCacheEntries = 0;
    unsigned passCacheCapacity = 0;        ///< what the hash's pass field addresses
    unsigned renderableCacheEntries = 0;
    unsigned renderableCacheCapacity = 0;  ///< what the hash's renderable field addresses
};

/// THE COMPILE REPORT (SHADER-SYSTEM-1 stage 8; Engine::compileReport): every compile of this PROCESS - a shader
/// (glslang), an Hlms parse, a driver pipeline (graphics, compute, ray, atom) - and every cache layer the boot read.
/// A pipeline's ms is the DRIVER's (VK_EXT_pipeline_creation_feedback), never our clock; without it "unknown".
struct CompileEntry {
    std::string name;
    std::string kind;      ///< "shader" | "parse" | "graphics" | "compute" | "ray" | "atom"
    std::string outcome;   ///< compileOutcome(): "miss" | "hit" | "shared" | "deferred" | "failed" | "unknown"
    std::string layer;     ///< the cache layer that would have served it: "microcode" | "hlms" | "pipeline"
    std::string reason;    ///< compileReason(): a miss's "cold" | "dropped" | "new"; else the outcome
    std::string thread;    ///< "render" | "frameGraphics" | "frameCompute" | "ahead" | "replay" | "rayWorker"
    bool   inFrame = false;   ///< a frame waited on it (the in-frame line's condition)
    double ms = -1.0;         ///< the driver's ms for a pipeline (-1: unknown), our own for a shader or a parse
    double hostMs = 0.0;      ///< our bracket around the call
    double startMs = 0.0;     ///< when it began, ms since the report's epoch
    int    aheadId = -1;      ///< a ray worker's build, else -1
    std::string vsKey;        ///< a graphics create's programs (hex of their microcode keys' hash; "" none)
    std::string psKey;
};
/// One cache layer's read at boot (ShaderCache::load): 0 bytes = nothing on disk
struct CompileLayerRead {
    std::string layer;                 ///< "pipeline" | "microcode" | "hlms" | "compute"
    unsigned long long bytes = 0;      ///< bytes read from disk (verified), as stored (7.10: compressed)
    double readMs = 0.0;               ///< the read + verify + decompress
    double loadMs = 0.0;               ///< Ogre's load / the hlms apply / the compute records' parse
    bool   loaded = false;             ///< the layer stood (ShaderCacheStats::layersNotLoaded's complement)
};
/// The exact totals by kind and outcome, every compile counted (past the entries' cap too)
struct CompileTotal {
    std::string kind;
    std::string outcome;
    unsigned long long count = 0;
    double ms = 0.0;        ///< the driver's ms summed (the entries that have it)
    double hostMs = 0.0;
};
struct CompileReport {
    bool     feedback = false;        ///< a create chained VK_EXT_pipeline_creation_feedback (the device has it)
    unsigned cap = 0;                 ///< the most entries the report keeps
    unsigned long long dropped = 0;   ///< compiles past the cap (in the totals, not the entries)
    std::vector<CompileEntry>     entries;
    std::vector<CompileTotal>     totals;
    std::vector<CompileLayerRead> layers;
};
/// THE CLASSIFIERS (pure; engine.compile_reasons). The raw facts are the fork's (OgreRenderSystem.h
/// JahCompileKind, JahCreateResult, JahFeedbackBits): kind 0 shader, 1 parse, 2 graphics, 3 compute, 4 ray, 5 atom;
/// result 0 made, 1 deferred, 2 failed, 3 shared; feedback bits 1 on, 2 valid, 4 cache hit.
const char *compileKindName(unsigned kind);
const char *compileOutcome(unsigned kind, unsigned result, unsigned feedbackBits);
const char *compileLayerOf(unsigned kind);
/// A miss's reason from its layer's read: loaded -> "new"; nothing on disk -> "cold"; else "dropped"
const char *compileReason(const std::string &outcome, bool layerLoaded, unsigned long long layerBytes);

}}  // namespace jahshaka::engine
