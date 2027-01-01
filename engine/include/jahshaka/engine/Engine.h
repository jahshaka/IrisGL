#pragma once
// Jahshaka's engine abstraction.
//
// This is THE boundary between the application and the 3D engine. Studio talks
// only to these types. No Ogre type, header or symbol appears here — swapping the
// backend must not touch a single file under src/.
//
// Interface derived from what Studio DOES, not from what any engine offers.
//
// THREAD AFFINITY — the rule U3 (the render thread) builds on, written while both halves still run on one thread
// (ENGINE-UPGRADE-U2; ENGINE_UPGRADE_SPEC §1):
//
//   * THE ENGINE THREAD is the thread that called Engine::create(). It owns Ogre's Root, the device and every Scene,
//     View and Ogre object behind them, and DRAINS the frame record at the top of each frame (renderOneFrame).
//     Every call on Engine, Scene and View, destruction included, happens on it. The backend is not internally
//     synchronised.
//   * THE DOCUMENT THREAD builds the frame's record and hands it over with ONE entry point, submitFrame(); it reads
//     what the engine computed only from the PUBLISHED per-frame snapshot (Engine::published(), each
//     Scene::published()) — never waiting —
//     and files every GPU->CPU read as a request with a fence (the picture service).
//   * THE SNAPSHOT IS A WHOLE-FRAME SWAP: the engine writes each frame's PublishedFrame into the buffer the reader is
//     NOT holding and then flips one index (release); published() returns the last whole frame (acquire). Two
//     buffers: a reference taken from published() is never written by the publish that follows it — it stays one
//     whole frame until the SECOND publish after it was taken. A reader copies what it keeps longer than a frame.
//   * EVERY OTHER Engine/Scene/View call the document thread makes is a COMMAND or one of three kinds of read
//     (ENGINE-UPGRADE-U3 stage 2):
//       - THE HOST'S OWN RECORD: what the host set, kept on its side of the boundary and never a read of the engine
//         — the boundary's identities (Scene/View name, Scene::engine, View::isOffscreen, Engine::isHeadless), its
//         bindings (View::scene, Engine::vrView / vrMirrorView, listViews), what the host pushed (View::pushed*,
//         Engine::vsync / frameMonitor / shadowFilter / shadowResolution / vrPolicy /
//         shadowMeshOptimization / texture loader config, hasEnabledViews over them) and the device's constants
//         fixed when the device was made (deviceInfo, rayQueryAvailable, rayQueryWhy). The echo getters the host never needs
//         are gone; the fixtures read the engine's own record through EngineInspect.h.
//       - THE SNAPSHOT: Engine::published() and each Scene::published(), the last closed frame's state.
//       - THE COUNTED GETTERS that stay (host.sync_getters; Engine::syncGetters lists them): the request-shaped ones
//         stage 3 makes requests (objectLods, dumpMaterial, memoryStats, measuredExposureScale, ...), the state the
//         ENGINE mutates by itself that the host still reads (sharesSkeleton, boneAttachment, clipNames,
//         nodePlanarReflector) and the snapshot-shaped ones only the fixtures read in lockstep. The editor's frame
//         reads none of them (host.sync_getters).
//     The mirror's direct commands (createDocumentNode, attachMesh, materials, lights, decals, sockets) become
//     record messages in stage 3.
//
// Background work (thumbnails, imports) posts to the engine thread; it never calls in directly. A DOCUMENT may be
// built on any thread: since U2 it holds no engine object at all (iris::graph is the document's own store).
//
// ERRORS: no backend exception ever escapes this boundary. A failing call returns
// null/false and the reason is available from Engine::lastError() until the next
// failing call overwrites it.
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "jahshaka/engine/Math.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Config.h"
#include "jahshaka/engine/PostFx.h"
#include "jahshaka/engine/Camera.h"
#include "jahshaka/engine/Overlay.h"
#include "jahshaka/engine/Lights.h"
#include "jahshaka/engine/Particles.h"
#include "jahshaka/engine/Fwd.h"

namespace jahshaka { namespace engine {

class Engine;
class Scene;
class View;

/// THE ENGINE's SHADER IDENTITY WITH NO DEVICE (SHADER-SYSTEM-1 stage 6a): no engine, no window, no GPU - a stateless
/// boundary function over this build's own terms (ShaderIdentity says what). The startup pass keys on it and
/// `Jahshaka --print-shader-identity` prints it: the harness reads the engine, never a re-derivation.
ShaderIdentity shaderIdentity();
/// THE ENGINE's MEDIA BY CONTENT (SHADER-SYSTEM-1 stage 6a; it was Studio's startuppass::mediaDigest): every regular file
/// under `dir` (an executable's media/: the Hlms templates and pieces, the compute media, the low-level material scripts
/// and compositors the shaders are made from), by its path RELATIVE to `dir` ('/'-separated) and its bytes, in sorted
/// path order; a symlinked directory is not followed. Never a tree's path (#154: two trees at one content read one
/// digest), never a file's time. Hex (the cache's own 128-bit hash, as every key of it); "none" for no directory.
std::string mediaDigest(const std::string &dir);
/// THE IDENTITY ANY EXECUTABLE THAT LINKS THE ENGINE PRINTS (`--print-shader-identity`; WARM-SHARE-1's reader): the lines
/// `shader-identity 1`, `layer.pipeline|microcode|hlms|compute`, `cache`, `engine`, `ray-spirv`, `media` and
/// `engine-identity engine=<engine>|ray=<ray-spirv>|media=<media>|cache=<cache>`, one `<name> <value>` each, `media` the
/// caller's mediaDigest of its media/. An executable adds its own lines after them (the app: `pass-code`, `identity`).
std::string shaderIdentityText(const std::string &mediaDigest);
/// THE CACHE MERGE (WARM-SHARE-1 call 7; `jahlab --merge-shader-cache <into> <from>`): no engine, no device. `from`'s
/// entries join `into`'s - the union of the SPIR-V, the Hlms recipes (of one template checksum; another's: the newer
/// file whole) and the compute records, the newer cache's pipeline blob (the manifests' saved stamps) - and `into` holds
/// the merged generation. REFUSED, nothing written: an input that is no cache, a file that fails its manifest or does not
/// parse whole (CORRUPT), a layer both hold at another key (FOREIGN IDENTITY), `into`'s writer lock held by a process.
ShaderCacheMerge mergeShaderCache(const std::string &into, const std::string &from);

/// WHO ASKED FOR A GI REFRESH (SPECS/OPEN_COVER_SPEC.md §2 A, fix round item 4).
/// `Explicit` is a person or a script — `world.refreshGi()`, a quality change,
/// a suite asserting on the next frame — and is promised the WHOLE answer, so a
/// staged arm build is finished on the spot. `Settle` is the mirror noticing
/// the scene stopped moving; it is worth the cheapest correct step and nothing
/// more, because draining a staged build there would put the whole block back
/// into one frame (~700 ms on Grand Showroom 2) for a drag that ended inside
/// the streaming window.
enum class GiRefreshReason { Explicit, Settle };

/// A renderable scene. Views draw it; several Views may share one, or each may own one.
/// Owned by the Engine: destroy with Engine::destroyScene().
class Scene {
public:
    virtual ~Scene() = default;
    /// THE SCENE'S IDENTITY (ENGINE-UPGRADE-U3 stage 2): its name and its engine, fixed when the engine creates it and
    /// never a read of the engine's state — the engine is where a host submits the scene's part of a frame
    /// (Engine::submitFrame).
    const std::string &name() const { return mIdentityName; }
    Engine *engine() const { return mIdentityEngine; }
    /// ITS SERIAL (SCRIPT-IN-ENGINE-1 E0): a process-wide count of the scenes made, taken when the scene object is made
    /// and never reused - a scene's identity where its address is not (a scene made after another is destroyed may
    /// reuse its address): Engine::scenePresence asks pointer AND serial. (A view's is View::id().)
    unsigned long long serial() const { return mIdentitySerial; }
    /// Ambient light as a hemisphere pair: `upper` is what a surface facing +Y
    /// receives, `lower` what a surface facing -Y receives. Kept as the simple
    /// entry point (previews, thumbnails, tests); it is expressed EXACTLY in the
    /// spherical harmonics setAmbientSh() takes — see the note there about the
    /// scale of a flat (upper == lower) ambient.
    virtual void        setAmbient(const Colour &upper, const Colour &lower) = 0;
    /// Ambient light as 9 spherical-harmonic coefficients per channel, the form
    /// a real sky integrates to (a hemisphere pair can only ever say "up" and
    /// "down"). Layout: 9 groups of 3 floats (r, g, b), in the basis order
    ///     1, y, z, x, x*y, y*z, 3z^2 - 1, z*x, x^2 - y^2
    /// over WORLD axes, evaluated for the shading normal. The value the sum
    /// produces is a MEAN INCIDENT RADIANCE (irradiance / pi), the same unit the
    /// two hemisphere colours above are in, so a uniform white environment of
    /// radiance L is sh[0..2] = L and the rest zero.
    /// This is the only ambient path the backend has: setAmbient() converts.
    virtual void        setAmbientSh(const float sh[27]) = 0;
    /// THE SKY LIGHT: ONE GAIN ON THE SKY ITSELF (PHOTON-7 10-3 R5 - the sky
    /// emits what it shows). Per channel (a Sky Light's intensity times its
    /// linear tint; 1 with none), it scales the DRAWN sky where its picture is
    /// formed: an image sky's material, the atmosphere's scattered light (its
    /// sky, its aerial in-scatter), the cloud sheet. The sun disc is a light and
    /// is not in it. The environment is the capture of that picture, so the
    /// ambient SH, the reflection cube and every escape that reads them (the
    /// voxel cones', the rays' miss, the bounce injection's, the field's, the
    /// cards') hold sky x gain BY CONSTRUCTION: nothing downstream scales
    /// anything. A gain change is a sky change - one recapture; the previous
    /// environment stays bound until the new one has landed. 0 is a black sky
    /// that lights nothing.
    ///
    /// WHO WRITES THE AMBIENT is the last of the two calls: this one hands it
    /// to the engine (the capture's SH, or 27 zeros with no sky), setAmbient /
    /// setAmbientSh take it back for a host that lights its scene with a colour
    /// of its own (a sky capture then leaves it alone). 1.0 is the default, and
    /// the value is clamped at zero.
    virtual void        setEnvironmentLight(const Colour &gain) = 0;
    /// WHAT THE ENVIRONMENT IS MADE OF (EnvironmentDesc; PHOTON-7 10-3 R5b): the drawn sky (the default) or an invisible
    /// dome cubemap - photographed at the setEnvironmentLight gain; the camera's sky is
    /// SkyDesc's either way. A change is one recapture. False (lastError) for unknown or unequal faces: the source in
    /// force stays.
    virtual bool        setEnvironment(const EnvironmentDesc &) = 0;
    /// Exponential distance fog (+ optional height layer) on lit (PBR) surfaces —
    /// see FogDesc for the model. Unlit overlays (gizmos, wires, billboards) and
    /// the sky are never fogged. Off by default, and OFF IS EXACT: a disabled
    /// FogDesc leaves the scene rendering the very same pixels it did before fog
    /// was ever mentioned. Cheap to call every frame while enabled; the enabled
    /// EDGE costs a shader rebuild (fog is a shader variant, not a uniform).
    virtual void        setFog(const FogDesc &) = 0;
    /// THE EXPONENTIAL HEIGHT FOG (HeightFogDesc: the world's medium, beyond a
    /// start distance, over the sky's pixels too). Off by default and OFF IS
    /// EXACT: no shader carries its code. The enabled edge is a shader variant.
    virtual void        setHeightFog(const HeightFogDesc &) = 0;
    /// THE SCENE'S SKY, as one description — SkyDesc carries the whole model
    /// (modes, face order, and why the flat colour and the CPU-baked skies are
    /// not in it). Its ENVIRONMENT (the reflection cube, the ambient SH) is the
    /// capture of the sky as drawn, for every mode (PHOTON-7 10-3 R5).
    ///
    /// IDEMPOTENT: a description equal to the live one does nothing — no
    /// upload, no cube rebuild, no IBL reconvolution — and the sky, its sun
    /// disc and its cloud layer are compared separately, so a disc or a cloud
    /// edit never tears the sky down. Hosts may therefore push every frame and
    /// let SkyDesc's `operator==` be the change guard, instead of keeping "what
    /// did I push last" bookkeeping of their own.
    ///
    /// False (see lastError()) leaves the scene's sky exactly as it was: an
    /// unknown texture id, six faces that are not all the same size, or a
    /// compressed face format.
    virtual bool        setSky(const SkyDesc &) = 0;
    /// THE SHADER-DRAWN EDITOR GRID (GridDesc). One quad per scene, drawn
    /// analytically from the camera ray, a helper (never in probes, shadows,
    /// reflectors, the Player or the Scene grade). IDEMPOTENT: an equal
    /// description does nothing; a disabled one hides the quad. False (see
    /// lastError()) when the grid material is not staged.
    virtual bool        setGrid(const GridDesc &) = 0;
    // THE SKY'S OWN AMBIENT, as the same 9x3 spherical harmonics setAmbientSh
    // takes, integrated from the sky the backend just drew (SKY-GPU).
    //
    // The backend captures whatever sky is bound into a small cubemap on the
    // GPU and integrates THAT — so a photograph, a gradient, a picked colour
    // and the analytic sky all answer the same question the same way, and no
    // host needs an image decoder, a scattering model or a sphere-integral of
    // its own. Returns false while no sky has been captured yet (no sky at
    // all, or the capture has not run: it happens inside the next rendered
    // frame, like the IBL convolution).
    //
    // THE ENVIRONMENT IS ONE SET (PHOTON-SKY-TRANSIENT-1): this answer, the
    // reflection cube every datablock samples and the Sky Light gain change
    // TOGETHER. A sky change keeps the previous set bound until the next
    // capture, its convolution and its SH have all landed, then swaps the cube
    // and these coefficients in one step — never a cube nothing has written,
    // never a cube of one sky with the SH of another; the scene's ambient is
    // set to this answer in the same step. When that lands:
    //
    //   * A LONE sky change lands INSIDE the frame that captured it (the
    //     capture, the convolution and a synchronous SH read all run before
    //     that frame draws): its first frame already shows the whole new set.
    //   * A GESTURE — a second capture within a couple of drawn frames of the
    //     previous one, i.e. a sun being dragged — DEFERS its SH readback: the
    //     download is issued without a flush and read at the top of the NEXT
    //     frame, where the set lands; the previous set is drawn meanwhile. In
    //     exchange the capture frame does not block on the GPU (measured
    //     0.94 ms of flush and wait per change, i.e. per frame of a drag).
    //
    // AS DRAWN: this is the sky's mean incident radiance at its
    // setEnvironmentLight gain (the capture photographs the sky as drawn: R5) -
    // the ambient the engine applies. Read-only for a host: a status readout,
    // never a value to push back.
    // -> Scene::published().skyAmbientSh / skyAmbientShValid (ENGINE-UPGRADE-U3 stage 2b: the getter is deleted).
    // THE CLOUD LAYER'S LIVE STATE (SkyDesc::clouds; CloudStatus says what each
    // field means). A scene that never enabled the layer answers "off".
    // -> Scene::published().clouds (U3 stage 2b).
    /// THE SKY AS A PICTURE (CLOUDS-2D-1's export bake): renders the bound sky
    /// AND its cloud layer — exactly what the environment capture renders — into
    /// a `faceSize`^2 cube and resamples it into a `width` x `height` lat-long
    /// image, row 0 at the zenith, u = 0 at -X going through -Z (the viewer's
    /// equirect convention, gltfexporter's stitchCubemapToEquirect), as
    /// sRGB-encoded RGBA8 of the linear radiance times `exposure`, clamped.
    /// Synchronous — a GPU wait; an export-time call, never a frame-time one.
    /// False with no sky bound (or headless).
    virtual bool        renderSkyEquirect(unsigned width, unsigned height, unsigned faceSize,
                                          float exposure, std::vector<unsigned char> &rgba) = 0;
    /// THE CLOUD FIELD AS NUMBERS (CLOUDS-2D-3's suites): the baked tile of the
    /// layer's VERTICAL optical depth, `size` x `size` floats, row-major, row 0
    /// at tile v = 0, covering one tile of `tileMetres` (a world point (x, z)
    /// reads the tile at ((x, z) + the scroll) / tileMetres, wrapped). Bakes a
    /// pending field first. Synchronous — a GPU wait; a test-time call, never a
    /// frame-time one. False with no layer drawn (or headless).
    virtual bool        cloudField(std::vector<float> &tau, unsigned &size, float &tileMetres) = 0;
    // THE ATMOSPHERE'S TABLES, counted (AtmosphereStatus). A scene without
    // the planet's atmosphere answers `on` false and zeros.
    // -> Scene::published().atmosphereStatus (U3 stage 2b).
    /// THE MEASURING DOOR OF THE FOG ALONG A REFLECTION (PHOTON-I-1; a tool's A/B,
    /// never a mode, not saved): open (the default) the ray jobs and the screen
    /// reflection's resolve carry the fog law along a reflection's own path
    /// (jah_fog_along.glsl); shut, they fog nothing there — gi.reflect_fog's paired
    /// cost arm, both in one process. The colour pass and the voxel march's share
    /// keep the law either way (it is compiled into their shaders).
    virtual void setReflectionFogEnabled(bool on) = 0;
    /// THIS SCENE'S SHADOW REQUEST — ShadowDesc says what the shape means and
    /// why it exists (the backend's filter and atlas are global; this hides
    /// that rather than pretending otherwise). Idempotent, and cheap when
    /// unchanged, so hosts push it per frame rather than guarding two global
    /// Engine setters by hand.
    virtual void        setShadowSettings(const ShadowDesc &) = 0;
    /// Removes a node and everything it uniquely owns (mesh, material). Unknown or
    /// already-removed ids are ignored and return false. Children are NOT removed;
    /// they are re-parented to the scene root.
    virtual bool        removeNode(NodeId) = 0;

    // ---- Hierarchy and transforms (VIEWPORT_MIGRATION_PLAN.md step 2) ----
    /// An empty transform node under `parent` (0 = the scene root).
    virtual NodeId      createNode(NodeId parent = 0, NodeId id = 0) = 0; ///< `id` reserved by the host (U3 stage 3; 0 = the engine reserves)
    /// A node the DOCUMENT drives (SceneMirror, ENGINE-UPGRADE-U2): an empty node under `parent` (0 = the scene
    /// root) whose LOCAL transform, parent and graph class (SCENE_STATIC) arrive through the frame record
    /// (FrameInputScene::nodes, NodeRecord) and are applied at the top of the frame, before the change set. Everything
    /// else on this interface (attachMesh, setLight, decals, clips, particles, sockets) works on it as on any node;
    /// setNodeTransform on it is REFUSED — the record is its one writer. Its document children are
    /// the document's: the visibility cascade does not descend into them (their host pushes each, parent-first).
    /// removeNode() destroys it; its children are re-parented to the scene root.
    virtual NodeId      createDocumentNode(NodeId id, NodeId parent = 0) = 0;   ///< `id` = the document's (reserveNodeId); refused when 0 or taken
    /// WHAT THIS SCENE PUBLISHED for the frame the engine last drew (PublishedFrame): read without asking.
    virtual const PublishedFrame &published() const = 0;
    /// Absolute LOCAL transform (relative to the parent). The document owns the
    /// numbers; the engine composes the hierarchy.
    virtual void        setNodeTransform(NodeId, const Vec3 &position, const Quat &rotation,
                                         const Vec3 &scale) = 0;
    /// The node's OWN visibility. A node is drawn iff it and every ancestor
    /// were told visible: hiding a node hides its subtree (geometry, lights,
    /// decals, particles, and GI — a hidden subtree neither bounces light nor
    /// shapes the automatic volume), and showing it again restores each
    /// descendant to what that descendant was told, never to visible
    /// wholesale. A host whose hierarchy differs from the engine's (a socket
    /// rider hangs off a bone) pushes its own effective state per node.
    virtual void        setNodeVisible(NodeId, bool) = 0;
    /// The same push from a host that walks its tree PARENT-FIRST and therefore
    /// already knows the parent's effective state (SceneMirror::visit). It is
    /// the only difference: `setNodeVisible` derives that state by walking up
    /// to the nearest registered ancestor — one registry lookup per push, which
    /// on a first sync is one per document node on top of the one `createDocumentNode`
    /// already paid, for an answer the caller computed a line earlier.
    /// `parentShown` is what the host would have found (true at the root of the
    /// pushed walk, and for a node whose engine parent is not in the document's
    /// tree at all — a socket rider on a bone — which is why a host pushes the
    /// EFFECTIVE state of those itself).
    virtual void        setNodeVisibleUnder(NodeId, bool visible, bool parentShown) = 0;

    // ---- Meshes and materials (step 3/4) ----
    /// Uploads geometry. Returns 0 on invalid data (lastError()).
    virtual MeshId      createMesh(const MeshData &, MeshId id = 0) = 0; ///< `id` reserved by the host (U3 stage 3; 0 = the engine reserves)
    virtual bool        destroyMesh(MeshId) = 0;
    /// Rewrites the vertex positions (and, when non-empty, normals) of a mesh
    /// created with MeshData::dynamic — the CPU-skinning path: the host computes
    /// skinned vertices per frame and pushes them here. positions is xyz per
    /// vertex and must match the mesh's vertex count; normals likewise or empty
    /// to keep the current ones. Tangents and uvs keep their created values.
    /// Bounds are recomputed so culling stays correct. False (lastError()) for
    /// unknown or non-dynamic meshes or size mismatches.
    virtual bool        updateMeshVertices(MeshId, const std::vector<float> &positions,
                                           const std::vector<float> &normals) = 0;
    virtual MaterialId  createPbrMaterial(const PbrParams &, MaterialId id = 0) = 0; ///< `id` reserved by the host (U3 stage 3; 0 = the engine reserves)
    /// Re-applies every parameter EXCEPT the shading model — see
    /// setShadingModel for why that one is a separate, atomic call.
    virtual bool        setPbrMaterial(MaterialId, const PbrParams &) = 0;
    /// Moves a material between the LIT and UNLIT shading families
    /// (HLMS_ADOPTION P4a). See ShadingModel in Materials.h for what Unlit costs.
    ///
    /// ATOMIC, and it has to be: the two families are different backend
    /// material types, so this destroys the backend material, builds a new one
    /// in the other family from the parameters and textures already pushed, and
    /// RE-ATTACHES every renderable that referenced it. The MaterialId is
    /// preserved on purpose — the host's own material identity is referenced by
    /// every node, and a switch that minted a new id would be a rewrite of the
    /// host's scene rather than a property change.
    ///
    /// REFUSES (lastError(), nothing changed) when the material is used by any
    /// node carrying a rig: the Unlit family cannot skin, and an unlit rigged
    /// mesh renders welded to its bind pose while the character animates away
    /// from it — silently. Idempotent: setting the model it already has
    /// succeeds and touches nothing.
    virtual bool        setShadingModel(MaterialId, ShadingModel) = 0;
    virtual bool        destroyMaterial(MaterialId) = 0;
    /// Binds a GENERATED shader piece to one material (HLMS_ADOPTION P5).
    /// `path` is an absolute path to a piece file; its directory is registered
    /// with the backend's resource system on first use. An EMPTY path clears
    /// the binding for that stage. Returns false (lastError()) for an unknown
    /// material, an unreadable file, or a material in the Unlit family.
    ///
    /// FILE FORM ONLY, and that is a decision rather than an omission: the
    /// backend's from-memory form cannot be disk-cached (it cannot prove the
    /// cached shader still matches the source), so a from-memory piece would
    /// recompile every material on every launch. Callers must therefore write
    /// the piece to disk first — and should name it by a hash OF ITS CONTENT,
    /// because the backend treats "same filename, different content" as a hard
    /// error, and content-addressed names make that impossible by construction.
    ///
    /// The material keeps the binding across a shading-model switch or a
    /// parameter push; only an empty path (or destroying the material) removes
    /// it. A material with no piece bound generates BYTE-IDENTICAL shader
    /// source to one from a build where this verb did not exist — the backend
    /// only sets the piece property when a piece id is non-zero.
    virtual bool        setMaterialCustomPiece(MaterialId, const std::string &path,
                                               CustomPieceStage) = 0;
    /// THE SHADER CLOCK this scene's generated pieces read (HLMS_ADOPTION P5).
    /// Seconds, and the HOST owns it: a paused editor, a scrubbed timeline and
    /// a deterministic test each render exactly the frame they ask for, because
    /// nothing in the engine advances this by itself.
    ///
    /// Scene-wide rather than per-material for two reasons, one of them
    /// structural: the vertex shader has NO material buffer in this backend's
    /// PBR template, so a per-material clock could never reach a vertex piece;
    /// and "time" is the same number for every material in a frame anyway. It
    /// costs one float in the pass constant buffer and one write per pass — no
    /// shader is ever rebuilt by it.
    ///
    /// Materials with no generated piece do not read it and are unaffected.
    virtual void        setShaderTime(float seconds) = 0;
    /// ATOM stage 1 (SPECS/NANITE_SPEC.md §7): the scene-wide LOD dial. 1 is the
    /// reference — every mesh switches level where its baked geometric error
    /// covers ONE PIXEL of the pass that is drawing it, at that pass's live lens
    /// and its render target's height (Mesh.h, `kLodBudgetPixels`), so the same
    /// object switches at the same SIZE ON SCREEN in the viewport, in a
    /// thumbnail and in a headset eye rather than at one distance for all three.
    /// The dial is a multiplier on that pixel budget: larger swaps earlier
    /// (coarser); 0 PINS every object at level 0, which is how a pixel test
    /// asserts one level at a time and how a user turns the whole thing off.
    /// Applies immediately to meshes that already exist: the thresholds are
    /// re-derived in place and every Item reads them through a pointer. Meshes
    /// with no baked chain are unaffected by any value.
    virtual void        setLodBias(float bias) = 0;
    /// ATOM-3 stage 1: THE VIEW'S PIXEL-ERROR THRESHOLD, in pixels — the World Mode's
    /// `atomPixelError` row (Low 4, Medium 3, High 2, Epic 1; the mirror pushes it as
    /// FrameInputScene::pixelTolerance). Every VIEW of the scene affords this many pixels of
    /// geometric deviation, times the LOD bias: the id pass's cluster cut and the stock
    /// chain's level walk (through the view camera's own LOD factor). A shadow map keeps one
    /// texel — its texel is already the tier's lever — so the maps do not move with it.
    /// A new scene draws at kLodBudgetPixels (1). Values below 0.0625 clamp there.
    virtual void        setPixelTolerance(float pixels) = 0;
    /// DIAGNOSTIC: the SHAPE of a mesh's LOD and shadow VAO lists (ATOM P1's
    /// AT-A11). `levels` is how many LOD levels the mesh has and
    /// `shadowIndependent` how many of its shadow VAOs are NOT aliases of the
    /// corresponding normal one — i.e. how many shrunk position-only VAOs this
    /// mesh pays for. The shape the engine builds is `levels` (every level shrunk,
    /// all over ONE vertex buffer) or 0 (nothing to optimize, everything aliased)
    /// — never a mix: Ogre builds a pass's pipeline from the first VAO's vertex
    /// layout, so a list mixing layouts draws its other levels as garbage
    /// (PHOTON-SCENE-SWITCH-1). False for an unknown mesh. Exists because that shape is Ogre-internal, it
    /// is VRAM per mesh forever, and a suite has to be able to see it.
    virtual bool        meshVaoShape(MeshId mesh, unsigned &levels,
                                     unsigned &shadowIndependent) const = 0;
    /// WHICH LEVEL EVERY DRAWN OBJECT IS ON (ATOM P1's readout). One row per node
    /// that carries an Item, in node order; see `ObjectLodDesc` for what `level`
    /// means and for the one thing it cannot promise. Cheap: it reads a byte and
    /// a VAO's primitive count per object and allocates the vector.
    virtual void        objectLods(std::vector<ObjectLodDesc> &out) const = 0;
    /// DIAGNOSTIC: what the backend datablock actually ends up holding, as
    /// text. Empty (lastError()) for an unknown material.
    ///
    /// "What did the datablock actually end up holding?" has been the hardest
    /// question in every material bug so far — the document says one thing, the
    /// mirror pushes another, the backend clamps or ignores a third, and
    /// nothing between them was inspectable without a debugger. This answers it
    /// from a script, in a running app. It pairs with the shader dump
    /// (JAHSHAKA_HLMS_DEBUG_DIR), which answers "and what shader did that
    /// produce".
    ///
    /// The format is the BACKEND'S, and it is a DIAGNOSTIC ONLY. It is not a
    /// material format and must never become one: the document is the truth,
    /// and it holds asset guids, a node graph, baked maps, our alpha-mode
    /// vocabulary and roughness remap bounds — none of which a datablock has a
    /// home for. Do not parse this.
    virtual std::string dumpMaterial(MaterialId) const = 0;
    /// Makes the node render `mesh` with `material`. A node renders at most one mesh;
    /// attaching again replaces it. Mesh and material may be shared across nodes and
    /// survive the node.
    virtual bool        attachMesh(NodeId, MeshId, MaterialId) = 0;
    /// A MATERIAL SWAP ON A LIVE ITEM (MATERIAL-SWAP-GI-1): the node keeps its
    /// mesh, its Item and its rig; only the material changes, in place. What a
    /// material decides for the Item (its render queue, its visibility family,
    /// its shadow shape) is re-derived, and the GI caches are invalidated for
    /// the ITEM'S BOX with nothing died — under a cascade chain only the
    /// cascades that box reaches re-voxelise, where attachMesh (detach + create)
    /// re-voxelises every cascade. False, with lastError(), when the swap
    /// crosses a family the Item cannot carry in place (Lit <-> Unlit /
    /// Distortion), when the node carries no mesh, or when the new material
    /// binds a normal map the mesh has no tangents for — attachMesh is the
    /// answer to every refusal. Idempotent for the material already worn.
    virtual bool        setNodeMaterial(NodeId, MaterialId) = 0;
    /// THE STATED DRAW ORDER OF COINCIDENT ON-TOP PARTS (GIZMO-ORDER-1). Two on-top parts
    /// at the same depth (a gizmo's shared legs) show the one drawn LAST, and without
    /// this the draw order is the allocator's (a count of every vertex array the process
    /// made), so the picture would depend on what was created before it. `order` 0..6:
    /// the higher draws later and wins a tie; it outlives a re-attach. Its scope is the
    /// ON-TOP parts (an unlit material made with depthTest false) and it widens when
    /// another queue needs a stated order. A blended on-top part is ordered by depth,
    /// after every opaque one. False, with lastError(), for an unknown node, an order
    /// past 6, a node that carries no on-top part, and a blended one.
    virtual bool        setNodeDrawOrder(NodeId, unsigned order) = 0;
    virtual bool        detachMesh(NodeId) = 0;
    /// How many renderables this node actually carries right now.
    ///
    /// The invariant is ONE (a node renders at most one mesh) and this is how a
    /// suite can say so: an attach path that created an Item and then lost its
    /// bookkeeping would leave the old one attached to the same scene node,
    /// drawing a second copy of the object with nothing in the host's model
    /// saying so. Counts the engine node's own attachments only — an outline
    /// shell lives on a node of its own and never shows up here.
    virtual size_t      itemCount(NodeId) const = 0;

    // ---- Rigs: GPU skinning (GPU_SKINNING_SPEC) ----
    /// Like attachMesh, but the mesh deforms on the GPU: the host pushes bone
    /// poses (setBonePoses) instead of vertices, and the vertex shader skins
    /// position, normal AND tangent.
    ///
    /// SEPARATE entry point on purpose — the backend must know the mesh is
    /// skinned BEFORE the renderable exists, so attaching first and skinning
    /// later would silently produce an unskinned object.
    ///
    /// The mesh must have been created with MeshData::hasSkinData(); its blend
    /// indices name bones of `rig`. Several nodes may attach the same mesh and
    /// the same rig and still pose independently — one rig instance per node.
    /// Refuses (lastError()) a mesh with no skin data, a rig whose bones do not
    /// cover the mesh's blend indices, an empty rig, a rig whose parent indices
    /// are out of range or cyclic, or a rig with more than 256 bones (which is
    /// attached UNSKINNED at bind pose, with a warning, rather than crashing).
    /// Bone ORDER is free — the index is what the vertex data names.
    ///
    /// `blendToRig` is the PER-PIECE REMAP (AVATAR_RIG_PERF_SPEC §3.1): entry
    /// `i` is the rig bone the mesh's blend index `i` names. Null (the default)
    /// means the identity — the mesh's blend indices ARE rig indices, which is
    /// what a single-piece character has and what every caller did before the
    /// union rig existed, byte for byte. A character whose pieces are SUBSETS
    /// of one rig passes a map per piece: the piece keeps its own compact blend
    /// indices, every piece binds the SAME rig (the precondition for sharing a
    /// SkeletonInstance at all), and the backend streams only the mapped bones
    /// per draw instead of the whole rig per piece.
    ///
    /// The map lives on the MESH, so two nodes sharing a mesh asset must pass
    /// the same map; a different one is refused (lastError()). Entries must
    /// name bones of `rig`, and the mesh's blend indices must fall inside the
    /// map.
    virtual bool        attachSkinnedMesh(NodeId, MeshId, MaterialId, const SkeletonDesc &,
                                          const unsigned short *blendToRig = nullptr,
                                          size_t blendToRigCount = 0) = 0;
    /// The node's pose: `count` entries, index-parallel to the rig's bones, each
    /// LOCAL to its parent bone. This is the per-frame call — everything else on
    /// the rig surface is event-driven. False (lastError()) when the node has no
    /// rig or `count` does not match the rig's bone count.
    virtual bool        setBonePoses(NodeId, const BonePose *poses, size_t count) = 0;
    /// Reads back the bone matrices the vertex shader is actually handed for this
    /// node: `count` bones in rig order, each a ROW-MAJOR 3x4 (12 floats, so
    /// `out` holds count*12), WORLD-relative — the node's own transform is folded
    /// in, because a skinned vertex is never multiplied by a world matrix
    /// separately. Resolved as of the last rendered frame. False (lastError())
    /// when the node has no rig or `count` misses the rig's bone count.
    /// The read-back surface for the pose: what proves GPU and CPU skinning agree.
    virtual bool        boneMatrices(NodeId, float *out, size_t count) const = 0;
    // How many bone matrices HlmsPbs streams for this node PER PASS: the
    // length of the renderable's blend-index map, which is the whole rig while
    // the map is the identity and only the piece's own bones once it is
    // compacted (AVATAR_RIG_PERF_SPEC §1 row 4). 0 when the node has no rig.
    //
    // A read of the real Ogre state, not of our intent: the map IS what the
    // shader is handed, so a remap that silently failed to land reads as the
    // old number here.
    // -> Scene::published().streamedBonesOf(node) (U3 stage 2b).
    // What this scene's rigs cost right now (RigStats). The measurement
    // surface the rig-perf bench and its gates read; cheap enough to call per
    // frame, but nothing on the frame path calls it.
    // -> Scene::published().rigs (U3 stage 3: the getter is deleted; the running totals publish every frame).
    // What this scene's structural edits cost so far, in counts (SceneChangeStats).
    // -> Scene::published().changes (U3 stage 2b).
    /// ONE STRUCTURAL EDIT, MANY NODES (ENGINE-UPGRADE-1 stage 2). Between begin and end (nestable) the
    /// GI side of every node removed, attached or re-meshed is COLLECTED: the cascades still get each
    /// changed box, but the caches are invalidated and a staged probe build rewound ONCE, at end — so a
    /// host that releases and re-adopts 500 nodes in one sync asks for one rebuild, not 1,000. Nothing
    /// outside the pair can see the difference: at end the scene is exactly as if each edit had asked.
    virtual void beginStructureEdit() = 0;
    virtual void endStructureEdit() = 0;

    // ---- Clips (ANIMATION_ENGINE_MIGRATION_SPEC) ----
    /// Attaches clips to a node that already carries a rig. IDEMPOTENT per clip
    /// id: attaching a clip whose id is already on the node is a no-op.
    ///
    /// EVERY clip a node will use must be attached BEFORE any of them is
    /// enabled. This is not a style preference: the engine's own
    /// addAnimationsFromSkeleton push_backs into the vector its list of ACTIVE
    /// animations holds raw pointers into, and it does not fix that list up —
    /// so attaching while something plays dangles every active clip. The call
    /// therefore REFUSES (lastError()) while any clip on the node is enabled.
    ///
    /// Attaching the first clip also takes the node OUT of manual-bone mode:
    /// a manual bone is not reset to the bind pose before a clip accumulates,
    /// so an enabled clip would ADD to whatever setBonePoses last wrote. Bones
    /// explicitly marked by setBoneManual keep their override.
    ///
    /// Refuses: a node with no rig; a track naming a bone the rig does not
    /// have; unsorted, duplicated or empty key times; a clip with no tracks.
    /// A clip whose length is <= 0 is PADDED to a minimum length and reported
    /// in the log, never refused.
    virtual bool attachClips(NodeId, const ClipDesc *clips, size_t count) = 0;
    // The node's clip names, in attach order — including any uniquifying
    // suffix the backend added for a collision. Empty when it has no rig.
    // -> Scene::published().factsBlock().clipsOf(node) — content id and engine name, in attach order (U3 stage 3); a host names a clip it pushes with clipNameFor (FrameInput.h), the engine's own rule.

    /// THE per-frame clip call. Absolute times only. Clips the array does not
    /// name are disabled. Weights are raw intent; the backend normalizes them
    /// PER BONE and honours manual-bone overrides (a manual bone gets zero
    /// weight from every clip, so the override really overrides).
    ///
    /// NOTE, and it must be designed for rather than discovered: with NO clip
    /// enabled the engine does not reset to the bind pose at all — the pose
    /// FREEZES wherever it was. "Stop" means one clip enabled at t = 0, or a
    /// setBonePoses write, never an empty state array.
    virtual bool setClipStates(NodeId, const ClipState *states, size_t count) = 0;

    /// Per-bone override channel. A manual bone keeps whatever setBonePoses
    /// wrote and is excluded from every clip's weighting.
    virtual bool setBoneManual(NodeId, const std::string &bone, bool manual) = 0;

    /// Reads back the EVALUATED pose: `count` bones in rig order, each LOCAL to
    /// its parent bone (a root bone: local to the mesh node) — the same frame
    /// setBonePoses writes in. Resolved as of the last rendered frame.
    /// PUBLISH THIS RIG'S POSES in every frame's snapshot (PublishedFrame::bonePoses, ENGINE-UPGRADE-U3 stage 2) — the
    /// host's way to read a drawn pose without asking (the mirror's socketed rigs). Off by default; false for a node
    /// with no rig. A removed node leaves the list.
    virtual bool publishBonePoses(NodeId node, bool on) = 0;
    virtual bool bonePoses(NodeId, BonePose *out, size_t count) const = 0;

    /// The effective per-bone weight the backend applied for `clip`, in rig
    /// bone order (0 for a bone the clip does not animate). The test and
    /// diagnostic surface for the normalization rule; empty on any error.
    virtual std::vector<float> clipBoneWeights(NodeId, const std::string &clip) const = 0;

    // ---- Textures (step 4b): image files on disk, shared across materials ----
    /// Loads an image file (png/jpg/tga/dds...). `srgb` for colour maps (albedo,
    /// emissive); false for data maps (normal, roughness, metalness). Every load answers its OWN id: the same
    /// path loaded twice is two ids of ONE image, refcounted (a destroy releases its own). 0 on failure (lastError()).
    virtual TextureId   loadTexture(const std::string &path, bool srgb, TextureId id = 0) = 0; ///< `id` reserved by the host (U3 stage 3; 0 = the engine reserves)
    /// A texture from RGBA8 pixels in memory (top-left origin, width*height*4 bytes).
    ///
    /// `mipmaps` builds the whole chain (box-filtered on the CPU, at upload
    /// time) instead of the single level these textures used to get. Ask for it
    /// whenever the image will be seen MINIFIED: a light icon's source glyph is
    /// 640x640 and lands on ~30 screen pixels, and with one level the sampler
    /// point-samples 1 texel in 400 — which is the sparkling, broken-edged
    /// "blurred" glyph of the 2026-09-08 owner report. Costs a third more
    /// memory and a few hundred microseconds, once, per icon.
    virtual TextureId   createTexture(unsigned width, unsigned height, const unsigned char *rgba,
                                      bool srgb, bool mipmaps = false, TextureId id = 0) = 0; ///< `id` reserved by the host (U3 stage 3; 0 = the engine reserves)
    /// A CUBEMAP from six square, same-size, same-format face textures, in
    /// WORLD-AXIS order (+X, -X, +Y, -Y, +Z, -Z) with image row 0 at the top —
    /// exactly what SkyDesc::faces takes, and built by the SAME code, so the
    /// left-handed remap the backend's cubemap lookups need is applied once and
    /// in one place (the 2026-09-03 fact: getting this wrong silently mirrors
    /// every reflection). Returns a TextureId the caller owns and destroys.
    ///
    /// Its use today is a per-material reflection override (ADDENDUM A-5):
    /// `setPbrTexture(mat, PbrTextureSlot::Reflection, id)`.
    virtual TextureId   createCubemap(const TextureId faces[6], TextureId id = 0) = 0; ///< `id` reserved by the host (U3 stage 3; 0 = the engine reserves)
    /// REPLACE the pixels of an existing texture, same size, same format
    /// (ADDENDUM A-1). The upload path createTexture already is, re-run — the
    /// staging texture comes from and returns to a pool, so a per-frame call is
    /// not an allocation.
    ///
    /// createTexture-BORN IDS ONLY. A file-loaded texture takes its format, mip
    /// count and colour space from the file and is POOLED, so writing into one
    /// would change every material that loaded that path; a decal-atlas slice is
    /// shared process-wide and refcounted, which is worse. Both are refused by
    /// name. A different size is refused too — a Vulkan texture cannot resize;
    /// destroy and create.
    ///
    /// ORDERING: the upload records into the OPEN command buffer, ahead of this
    /// frame's draws, so the new pixels RENDER with no flush. `flushCommands()`
    /// is required only before READING this texture back in the same frame.
    virtual bool        updateTexture(TextureId, unsigned width, unsigned height,
                                      const unsigned char *rgba) = 0;
    virtual bool        destroyTexture(TextureId) = 0;
    /// How many mip levels the texture actually has (1 = base only, 0 = no such
    /// texture). The diagnostic half of `mipmaps` above: a chain that silently
    /// stopped being built is invisible in a still frame and obvious here.
    virtual unsigned    textureMipmaps(TextureId) const = 0;
    /// Binds (or, with 0, clears) a texture slot on a PBR material.
    virtual bool        setPbrTexture(MaterialId, PbrTextureSlot, TextureId) = 0;

    // ---- Overlay primitives (step 8): gizmos, light wires, animation paths ----
    /// Flat colour, unlit. With depthTest=false it draws on top of everything —
    /// what gizmo handles need. Alpha < 1 blends.
    /// `wireframe` draws only the triangle edges — the selection outline uses it.
    virtual MaterialId  createUnlitMaterial(const Colour &, bool depthTest, bool wireframe = false,
                                            MaterialId id = 0) = 0; ///< `id` reserved by the host (U3 stage 3; 0 = the engine reserves)
    /// The colour, LIVE — and the alpha with it (GIZMO-2 item 4). Passing an
    /// alpha below 1 to a material created opaque turns it into a blended one
    /// (and back): whether a surface blends is rasterizer state rather than a
    /// shader constant, so the engine swaps that state here instead of
    /// silently ignoring the alpha. A blended overlay is drawn after the opaque
    /// ones of its own render queue, back to front, by Ogre's own sort — the
    /// host passes a Colour and nothing else changes. Depth behaviour is NOT
    /// touched: an on-top overlay already has depth write off, and a
    /// depth-tested one keeps what it was created with.
    virtual bool        setUnlitMaterial(MaterialId, const Colour &) = 0;
    /// Selection silhouette: unlit colour drawn on BACK faces only, so a copy of the
    /// mesh scaled up slightly (~4%) renders as a clean outline band around the
    /// original (inverted hull). Depth-tested, so occluders still hide it.
    ///
    /// `skinnable` picks the variant a SKINNED character needs. HlmsUnlit has no
    /// skeletal path at all in this engine (`hlms_skeleton` lives only in the Pbs
    /// templates), so an unlit hull over a rigged mesh draws the BIND POSE
    /// forever: the moment the character animates, its "outline" peels off and
    /// stands there as a solid selection-coloured twin (found 2026-09-06 on a
    /// Mixamo character — it read as "the character renders twice"). The
    /// skinnable variant is the same silhouette built on HlmsPbs with black
    /// diffuse/specular and the colour as EMISSIVE, which is unlit in effect and
    /// skins; pair it with shareSkeleton so the shell rides the character's own
    /// pose instead of a second, un-posed skeleton.
    virtual MaterialId  createOutlineMaterial(const Colour &, bool skinnable = false, MaterialId id = 0) = 0; ///< `id` reserved by the host (U3 stage 3; 0 = the engine reserves)
    /// Makes `follower`'s renderable copy `source`'s POSE every frame — the
    /// selection silhouette over an animating character, and anything else that
    /// needs a second renderable of the same rig to move with the first.
    ///
    /// A COPY, not Ogre's Item::useSkeletonInstanceFrom: a shared instance
    /// carries the source's WORLD transforms in its bone matrices, so the
    /// follower renders exactly where the source is and its own scene node stops
    /// meaning anything — which is fatal for a silhouette, whose whole existence
    /// is a few percent of scale on that node. Copying the LOCAL bone transforms
    /// keeps each renderable's own node in charge of where it lands.
    ///
    /// The copy happens after each rendered frame, so the follower rides ONE
    /// FRAME behind. That is deliberate: the alternative is forcing a second
    /// skeleton update per frame before rendering, and a selection band 16 ms
    /// behind the character is not visible while a second full animation pass is
    /// measurable. Both rigs must have the same bone count.
    ///
    /// The pairing is REMEMBERED across re-attaches on either end, and drops
    /// itself when either node goes away. Passing source = 0 stops following.
    virtual bool        followSkeleton(NodeId follower, NodeId source) = 0;
    /// SHARING, which is the other thing entirely (AVATAR_RIG_PERF_SPEC §3.2):
    /// `follower` renders from `source`'s SkeletonInstance — Ogre's
    /// Item::useSkeletonInstanceFrom — so the pose is evaluated ONCE for both,
    /// clips are pushed once, and a character made of five skinned pieces costs
    /// one animation update instead of five.
    ///
    /// THE PRICE, and it is not negotiable: the shared bones carry the SOURCE's
    /// node transform, so the follower renders WHERE THE SOURCE IS. Its own
    /// scene node still decides its culling AABB and nothing else. Share only
    /// pieces whose world transform equals the source's — the caller keeps them
    /// equal, or does not share.
    ///
    /// Both ends must be rigged to the SAME rig (Ogre throws on a skeleton-name
    /// mismatch; this refuses before it does). Also refused: a node sharing with
    /// itself, a source that is itself a follower, a follower that has followers
    /// of its own, and an unrigged end.
    ///
    /// `source = 0` stops sharing: the follower gets its own instance back,
    /// carrying the pose it was rendering, re-attached to its own node.
    ///
    /// The share is LIVE STATE, not an intent: any re-attach on either end
    /// (a material swap, a mesh swap) drops it — safely, in the one order that
    /// does not hand the master's rig a null parent node — and the host re-arms
    /// it on the next sync.
    virtual bool        shareSkeleton(NodeId follower, NodeId source) = 0;
    // True when this node's Item is rendering from another node's instance. STAYS A COUNTED GETTER (host.sync_getters;
    // ENGINE-UPGRADE-U3 stage 2): the ENGINE drops a share by itself (an Item re-created, a skeleton replaced), so it
    // is not the host's own shadow — the mirror's sync guards against exactly that.
    // -> Scene::published().factsBlock().sharesSkeleton(node) / shareSourceOf (ENGINE-UPGRADE-U3 stage 3: the facts block).

    // ---- Bone attachments: engine TAG POINTS (AVATAR_RIG_PERF_SPEC §4) ----
    /// Hangs `rider`'s node off `owner`'s bone, through an engine TagPoint whose
    /// local transform is `offset` (position/rotation/scale, in BONE space).
    ///
    /// ZERO LAG, which is the whole point: Ogre resolves tag points INSIDE the
    /// threaded scene update, after the skeletons it reads
    /// (updateAllTransforms -> updateAllAnimations -> updateAllTagPoints), so a
    /// camera or a sword on a bone is in the right place in the frame that
    /// renders it. The host's alternative — read the pose back, run FK, write
    /// world transforms — is one frame late by construction and costs a
    /// read-back per rigged node per frame.
    ///
    /// The rider keeps its OWN local transform, now RELATIVE TO THE SOCKET: the
    /// tag is the socket, and the node under it is where the user nudged the
    /// sword.
    ///
    /// Refuses: an owner with no rig, a bone the rig has not, a rider that is
    /// the owner, and a rider that is an ANCESTOR of the owner (a circular
    /// dependency, which Ogre calls "undefined, probably very wonky").
    ///
    /// NOTE for readers between frames: a tag point's world transform is the one
    /// the LAST RENDERED FRAME produced (Ogre cannot resolve a tag on demand —
    /// TagPoint::updateFromParentImpl is `assert(false)`). The scene PUBLISHES it
    /// per rider at the close of each frame (PublishedFrame::riderTags); the
    /// document composes the rider under it (iris::graph::setRiderTag) — one
    /// frame of latency on the bone, while the RENDER is exact.
    virtual bool attachToBone(NodeId rider, NodeId owner, const std::string &bone,
                              const Vec3 &position, const Quat &rotation, const Vec3 &scale) = 0;
    /// Takes the rider off its bone and puts it back under `parent` (0 = the
    /// scene root), keeping the world transform it had at the last rendered
    /// frame — the fail-soft path when a socket, a bone or an owner goes away.
    virtual bool detachFromBone(NodeId rider, NodeId parent) = 0;
    /// Re-writes the tag's local transform — the socket was edited.
    virtual bool setBoneAttachmentOffset(NodeId rider, const Vec3 &position,
                                         const Quat &rotation, const Vec3 &scale) = 0;
    // The owner this rider is attached to, or 0 — and the bone, through `bone`. STAYS A COUNTED GETTER (U3 stage 2):
    // the engine frees a tag by itself whenever the owner's skeleton is replaced — not the host's shadow.
    // -> Scene::published().boneAttachmentOf(rider, &bone) (U3 stage 3: the rider's tag carries its owner and bone).
    /// A line list (pairs of points) or, with `strip`, a connected polyline.
    /// Attach with attachMesh like any mesh. One pixel wide.
    virtual MeshId      createLineMesh(const std::vector<Vec3> &points, bool strip, MeshId id = 0) = 0; ///< `id` reserved by the host (U3 stage 3; 0 = the engine reserves)

    // ---- Particles: externally-simulated particles drawn as camera-facing quads.
    // The set rides on a node for ownership (removeNode frees it) but instance
    // positions are WORLD-space — the document simulates in world space.
    /// Creates (or replaces) the node's billboard set: up to `capacity` quads,
    /// textured by `texture` (0 = untextured white), additive (src-alpha, one) or
    /// alpha-blended.
    ///
    /// `layer` decides WHERE in the frame it lands (BillboardLayer):
    ///   * Scene   — depth test on, depth write off, drawn with the opaques and
    ///               graded by every post effect. What an emitter wants.
    ///   * Overlay — no depth test, drawn in the on-top overlay pass AFTER the
    ///               post chain. What an editor helper (the light icons) wants.
    virtual bool createBillboardSet(NodeId, TextureId texture, bool additiveBlend,
                                    unsigned capacity,
                                    BillboardLayer layer = BillboardLayer::Scene) = 0;
    /// Replaces the set's instances each frame; count above capacity is clamped.
    virtual bool setBillboards(NodeId, const BillboardInstance *, size_t count) = 0;
    /// Removes the node's billboard set (removeNode does this too). KEPT as the
    /// explicit counterpart of createBillboardSet: the document turns a particle
    /// system off without destroying its node, and tests/particles pins that.
    virtual bool destroyBillboardSet(NodeId) = 0;

    // ---- Particles (PARTICLES_FX2_SPEC.md): the engine SIMULATES these ----
    // Unlike billboard sets, the host pushes PARAMETERS, not particles: emission,
    // forces, colour-over-life and spin run inside the engine (SIMD, on worker
    // threads) and advance on every renderOneFrame. The document owns the
    // authoring values and its own clock scalar; it never integrates anything.
    //
    // One node = one particle-system DEFINITION. The definition carries the quota,
    // the material and the visibility flag, so two emitters in a scene are fully
    // independent. Definitions cannot be individually destroyed by the backend
    // (there is no such API), so the engine keeps each node's topology FROZEN —
    // one emitter of the chosen shape plus a fixed, defaults-neutral affector set —
    // and recycles abandoned definitions through a per-scene pool.

    /// Creates or updates the node's particle system. Scalar changes (rate,
    /// velocity, colour keys, forces...) are applied in place. A TOPOLOGY change —
    /// emitter shape or count, affector kinds, quota bucket, orientation, blend
    /// mode or texture — rebuilds the definition and recycles the old one.
    /// The system rides on the node: it moves with it, hides with it, and
    /// removeNode frees it. False with lastError() set; never throws.
    /// A REFUSAL IS FINAL AND ATOMIC (SCRIPT-IN-ENGINE-1 2e e1): a colour ramp whose image is not there refuses the
    /// call before anything of the system changes, and it is refused again while the file is missing (no memo: each
    /// call looks) - a host does not retry it, it pushes again when its value changes (the mirror pushes the emitter
    /// once more with the ramp dropped: a missing ramp must not take the whole emitter down). A ramp affector with no
    /// image path yet is accepted (dropped).
    virtual bool setParticleSystem(NodeId, const ParticleSystemDesc &) = 0;
    /// KEPT as the explicit counterpart of setParticleSystem: a node may stop
    /// being an emitter without being removed. Live particles vanish with it.
    virtual bool removeParticleSystem(NodeId) = 0;
    // How many particles are currently alive in the node's system, for tests and
    // the properties panel. 0 when the node has no system. SIMD-rounded up.
    // -> Scene::published().particlesOf(node) (U3 stage 2b).
    // DIAGNOSTIC: how many particle definitions this Scene has ever created.
    // Definitions cannot be destroyed before the Scene is, so this number never
    // falls — it is the leak the recycling pool exists to bound, and the
    // particle suites assert on it. Never call it from UI code.
    // -> Scene::published().particleDefinitionsCreated (U3 stage 2b).

    // ---- Lights (step 5): a node may carry one light. Directional and spot lights
    // shine down the node's -Y (the document's convention: identity = straight down).
    /// Creates or updates the node's light. A REFUSAL IS FINAL AND ATOMIC (SCRIPT-IN-ENGINE-1 2e e1): an IES profile
    /// that cannot be assigned (a spot or point light's file not there: lastError names it) refuses the call before
    /// anything of the light changes, and this VALUE is refused again in the same words (the node remembers the
    /// failing path without looking again: another path, or a new node, is looked for afresh) - a host does not retry
    /// it, it pushes again when its value changes (the mirror pushes the lamp once more with the profile dropped: the
    /// lamp drawn, no lobe). A directional or area light reads no profile; an empty path is none.
    virtual bool        setLight(NodeId, const LightDesc &) = 0;
    /// KEPT as the explicit counterpart of setLight: a node may stop being a light
    /// without being removed (the document changes a node's type in place).
    virtual bool        removeLight(NodeId) = 0;
    // THE LIGHT SERIAL: setLight (a set or a change) advances it - a REMOVE does not (removeLight counts in the
    // scene's unpublished lights-removed count, OgreScene.cpp removeLight) - and so does a frame whose ChangeSet
    // moved a light (U0 3b — a lamp dragged, carried by a parent or animated writes no light verb at all; the
    // mirror's set names the written node and the drain finds the light under it). Monotonic, only ever compared
    // for equality; what the voxel light injection keys "have the lights changed since I injected?" on.
    // DIAGNOSTIC — the suites assert that a lamp that moved advanced it.
    // -> Scene::published().lightWriteSerial (U3 stage 2b).

    // ---- Decals (DECALS_SPEC.md): a node may carry one projected-texture decal.
    // A decal is an oriented box that overwrites base colour / roughness /
    // metalness on the surfaces inside it, projecting down the node's -Y (the
    // same convention as lights). It draws nothing itself: the PBR shader
    // consumes it through the Forward+ clustered list.
    /// Creates or updates the node's decal. False (lastError()) when the desc
    /// carries no diffuse texture, or one that did not come from
    /// loadDecalTexture().
    virtual bool        setDecal(NodeId, const DecalDesc &) = 0;
    /// KEPT as the explicit counterpart of setDecal: a node may stop being a
    /// decal without being removed (the document changes a node's type, or the
    /// user clears the image).
    virtual bool        removeDecal(NodeId) = 0;
    /// Loads an image into the DEDICATED, fixed-geometry decal atlas for `kind`
    /// and returns a texture id usable in DecalDesc. Images are resampled into
    /// the atlas geometry (aspect preserved, padded with transparent pixels —
    /// alpha is the decal mask, so padding is invisible).
    ///
    /// NOT interchangeable with loadTexture(): decals sample one Type2DArray
    /// per channel and carry a slice index into it, so every decal image must
    /// share one resolution/format/mip-count pool. loadTexture() puts images in
    /// pool 0 alongside ordinary PBR maps (wrong slices) and its grayscale
    /// branch produces a non-batched texture the backend refuses outright.
    ///
    /// Returns 0 with a clear lastError() when the atlas is FULL — never a
    /// silent fallback: an overflowing decal would sample another decal's image
    /// with no warning at all.
    virtual TextureId   loadDecalTexture(const std::string &path, DecalMap kind, TextureId id = 0) = 0; ///< `id` reserved by the host (U3 stage 3; 0 = the engine reserves)
    // How many slices the `kind` atlas has, and how many are already taken.
    // The UI surfaces "decal image budget full" from this rather than guessing.
    // -> Scene::published().decalAtlasCapacity / decalAtlasUsed[kind] (U3 stage 2b).
    // (the used slices: Scene::published().decalAtlasUsed[DecalMap])

    // ---- Global illumination (GI_SPEC.md). Scene-level, like fog and sky. ----
    /// Applies the GI state and BUILDS IT FROM SCRATCH — voxels, the probe grid
    /// (placement captures every probe) and the irradiance field — every call,
    /// equal params included: that is the explicit "rebuild now", and suites
    /// use it as such. Hosts therefore push on CHANGE only (SceneMirror
    /// compares GiParams by value) and re-solve through refreshGlobalIllumination.
    /// A scene's arms are its own: every pass of this scene binds them, every
    /// pass of another scene binds that scene's (per pass — nothing to take back
    /// after another scene built GI). GiMode::Off tears everything down. Modes the
    /// backend has not implemented yet degrade to Off (true is still returned so a
    /// document saved with a future mode keeps loading).
    virtual bool        setGlobalIllumination(const GiParams &) = 0;
    /// THE TUNING PUSH — the GI values that take effect WITHOUT a rebuild
    /// (PHOTON_SPEC §7 E2 (8), audit A F6). The gather's and the card cache's rows
    /// are read per frame, so moving one is a constant write and not a re-solve — and they are
    /// deliberately OUT of `GiParams::operator==` so that a host comparing by
    /// value does not see a slider tick as a configuration change. Before this,
    /// every tick of those three sliders tore the whole arm down and
    /// re-voxelised the scene (under a cascade chain, N times).
    ///
    /// Every OTHER field in GiParams still belongs to setGlobalIllumination.
    ///
    /// No-op with GI off or nothing built. Returns false only on an engine
    /// error.
    virtual bool        setGiTuning(const GiParams &) = 0;
    /// Re-runs the active GI solution against the scene's current state (a light
    /// moved, geometry changed). No-op when GI is off. The engine picks the
    /// cheapest correct arm for what actually changed — under a cascade chain an
    /// edit costs the cascades that can see it, one per frame — so callers may
    /// invoke this per edit.
    virtual void        refreshGlobalIllumination(
        GiRefreshReason reason = GiRefreshReason::Explicit) = 0;

    // ---- a world that is not on screen yet (OPEN_COVER_SPEC §2 A) ---------
    /// THE LOAD IS A STRETCH, NOT A FRAME. While this is true the scene starts
    /// no FIRST-TIME global-illumination build at all: the request stays armed
    /// in the usual way and the first frame the user can actually see takes it.
    /// A build already standing is untouched, and every cheap path (the
    /// per-cascade dirty queue, a re-injection) runs exactly as it does
    /// normally — what is refused is the from-scratch arm, which is the single
    /// longest thing this engine does on the UI thread.
    ///
    /// WHY IT IS STICKY AND NOT A FRAME FLAG: a load draws frames from half a
    /// dozen places — the open runner's slice boundaries, the loading cover's
    /// inline presents, the shader warm-up's 4x4 target, the project tile's
    /// offscreen shot — and ONE of them left at `FramePace::Complete` builds
    /// the whole arm in the middle of the load (measured: it was the frame
    /// after the warm-up set was recorded).
    ///
    /// The host raises it when a world starts arriving and lowers it when that
    /// world is on screen. Default false, so an engine nobody tells is an
    /// engine that behaves exactly as it always did.
    virtual void        setLoading(bool loading) = 0;
    /// THE WHOLE RELIGHT (PHOTON-7 stage 4): every voxel cascade's direct term re-injected over the EXISTING voxels as a
    /// delta (a voxel whose direct did not change keeps every bit) at the next frame's writer point, and every brick of
    /// the voxel store resumes the bounces' feedback - the store converges to the fixed point of the scene's current
    /// inputs over the next frames (GiStatus::giAtRest waits for it). No re-voxelisation, no probe re-render. A host
    /// never needs it for a light: a lamp's change is the changed-region list's, relit over its spheres by the engine.
    /// Returns false when there is no voxel chain.
    virtual bool        refreshGiLighting() = 0;
    // What GI actually ACHIEVED, as opposed to what was requested — probe
    // count and whether the probe/VCT bindings are live on this scene. The
    // hybrid can degrade to plain VCT (a missing probe workspace definition);
    // without this nothing, not even a pixel test, could tell the difference.
    // Cheap: reads live pointers, renders nothing.
    // -> Scene::published().gi (U3 stage 2b).
    // WHAT THE RAY-QUERY TIER HOLDS FOR THIS SCENE (PHOTON_SPEC §7 R1) — the
    // acceleration structures, their size, and what the last frame's update
    // cost. The same "what it ACHIEVED, not what was asked for" contract as
    // giStatus() above, and it is reported beside it (`world.giStatus()
    // .rayQuery`). Cheap: reads counters, renders nothing.
    //
    // NOT part of GiStatus itself on purpose: the tier is not global
    // illumination — it is a geometry service GI happens to be the first
    // consumer of.
    // -> Scene::published().rayQuery (U3 stage 2b).
    /// THE VISIBILITY BUFFER'S SPLIT AND BUCKETS (ATOM S3-DRAW): which items the
    /// id pass draws, which stay on stock PBS and why, and how many decode draws
    /// the atom items' materials need (AtomDrawStatus). Computes the bucket keys
    /// (no shader is compiled); a tool and test read, not a per-frame one.
    virtual AtomDrawStatus atomDrawStatus() = 0;
    /// ...its `on` alone (BUGS-1 item 10): the split is live here - the GPU scene exists, this device runs the id
    /// pass and the measurement door is open - without the status walk (every item's route and bucket key, the cut's
    /// and the density's reads) a verb that answers only `on` used to pay.
    virtual bool atomDrawOn() const;
    /// THE CUT PROBE (ATOM-2 stage 1; AtomCutProbe — a measuring door, never a frame's path): arms the NEXT frame of
    /// the first view of this scene that carries the id pass to record every group decision of its cut, the clusters
    /// it drew and its visible Atom pixels per object; false where nothing can record it (no id pass). `atomCutProbe`
    /// then reads that frame back (a synchronous read) and disarms: true with `out.valid` once the armed frame has
    /// been drawn and no later frame has overwritten it, false while it is still owed (render a frame and ask again).
    virtual bool armAtomCutProbe() = 0;
    virtual bool atomCutProbe(AtomCutProbe &out) = 0;
    /// ...and the arming taken back (BUGS-1 item 7): a caller that gave up waiting for the armed frame disarms, so no
    /// LATER frame records a probe nobody reads (and a later read answers "not armed").
    virtual void disarmAtomCutProbe() = 0;
    /// THE SUN MAPS' CONTENT (ShadowMapDigest; a test door: a synchronous read of the first view's
    /// shadow atlas). False without a view or an atlas.
    virtual bool shadowMapDigests(std::vector<ShadowMapDigest> &out) = 0;
    /// THE SUN MAPS' CASTERS BY ROUTE (ShadowRouteShare; a measuring door). False without a view or a sun.
    virtual bool shadowCasterRoutes(std::vector<ShadowRouteShare> &out) = 0;
    /// THE COVERAGE A/B (CoverageCompare; a measuring door, ENGINE-POLISH-ATOM-1 stage 3's silhouette bound): a
    /// synchronous read of the first view's final depth and of its sun maps into snapshot `slot` (0 or 1), and the
    /// two snapshots compared. False without a view.
    virtual bool coverageSnapshot(unsigned slot) = 0;
    virtual bool coverageCompare(float viewRelDepth, float mapDepthTexels, bool maskedOnly, CoverageCompare &out) = 0;
    /// THE MEASUREMENT DOOR of the visibility buffer (a tool's A/B, never a mode):
    /// off, every item draws through PBS and every view's chain is rebuilt without
    /// the id pass. On by default.
    virtual void setAtomDrawEnabled(bool on) = 0;
    /// THE MEASURING DOOR OF THE ID PASS'S OCCLUSION (ATOM-OCCLUSION-1; a tool's A/B,
    /// never a mode, not saved): on (the default) every view that carries the id pass
    /// culls the Atom queue against the depth pyramid in the two-pass form — the
    /// previous frame's pyramid first, then the rejected set again against this
    /// frame's — and draws exactly the same picture; off, every chain is rebuilt
    /// frustum-only (no pyramid, no late pass). AtomDrawStatus::occluded and
    /// ::disoccluded count what it does.
    virtual void setAtomOcclusionEnabled(bool on) = 0;
    /// THE MEASURING DOOR OF THE SUN MAPS' RECEIVER TEST (ENGINE-UPGRADE-U5 stage 4b; a tool's A/B and the parity
    /// arm, never a mode, not saved): on (the default) a sun map's caster cut draws only the clusters whose shadow
    /// can fall on a surface the camera sees; off, every cluster the light's frustum and depth keep.
    virtual void setShadowReceiverCull(bool on) = 0;
    /// A TEST DOOR (ATOM-BLACK-FRAMES-1's coverage trace; never a mode, not saved): every
    /// view of this scene re-creates its id pass's cut buffers at `indices` of stream on
    /// its next frame — smaller than the need, the overflow path runs (the root cut from
    /// the reserve, the stats ring's report, the budget's growth), exactly as
    /// GpuCull::setCutBudgetForTest does for an engine suite.
    virtual void setAtomCutBudgetForTest(unsigned indices) = 0;
    /// THE ATOM VIEW (AtomView, Overlay.h): the false-colour picture of the
    /// visibility buffer over every view of this scene that carries the id pass.
    /// Switching it rebuilds nothing (the chain's pass is gated by the workspace's
    /// execution mask); Off is byte-identical to a scene that never had it.
    virtual void setAtomView(AtomView view) = 0;
    // Whether the view can paint (the split is live AND every windowed view carries the id pass) is
    // PublishedFrame::atomViewPaintable — hosts refuse a mode other than Off when it is false.
    /// THE PHOTON VIEW (PhotonView, Overlay.h): the lighting's debug pictures over
    /// every view of this scene that draws the post chain. Switching it rebuilds
    /// nothing; Off is byte-identical to a scene that never had it.
    virtual void setPhotonView(PhotonView view);
    // WHY a mode cannot paint right now ("" = it can; Off always can) is PublishedFrame::photonViewRefusals[view] —
    // hosts refuse a mode with a reason.
    /// WHICH CASCADE the Voxels picture shows: -1 (the default) the finest that
    /// holds the scene's whole lit content (the outermost when none does), n the
    /// chain's cascade n (clamped to the chain). Not saved.
    virtual void setPhotonVoxelCascade(int cascade) = 0;
    // THE GPU SCENE'S TEST AND TOOL DOOR (A3 slice). `gpuSceneStatus` is
    // counters and costs nothing; `gpuSceneEntry` reads the CPU mirror (the
    // authoritative copy); `gpuSceneDeviceEntry` DOWNLOADS the device table,
    // which flushes the render system's recorded commands first and is
    // therefore a suite's verb and never a frame's.
    // -> Scene::published().gpuScene (U3 stage 2b).
    virtual bool gpuSceneEntry(unsigned slot, GpuSceneEntry &out) const = 0;
    virtual bool gpuSceneDeviceEntries(unsigned first, unsigned count,
                                       std::vector<GpuSceneEntry> &out) = 0;
    /// Runs the dirty scan NOW and records its cost in
    /// `GpuSceneStatus::lastScanMicros`. A suite's verb: the scan is
    /// epoch-gated and idempotent, so this measures the same walk a frame
    /// would run, with the timing that a frame deliberately does not pay.
    virtual void measureGpuSceneScan(bool graphIsCurrent) = 0;
    /// SURFACE-CACHE phase 2 — the card cache's TEST AND TOOL readbacks.
    ///
    /// The cache itself has no verb: it is configured through
    /// `GiParams::cards` / `cardBudgetTexels` (its residency is the readers' demand) and it
    /// reports through `GiStatus::cards`, like every other engine cache. What
    /// needs a door of its own is READING a captured texel, because the one
    /// question a picture cannot answer about a card — "is this texel's shadow
    /// term occlusion by ANOTHER object?" — is answered by a number in the
    /// atlas and by nothing else.
    ///
    /// `card` is an index into the node's mesh's card list; (u, v) are the
    /// card's own parameters in [0, 1]. Both readbacks flush the render
    /// system's commands first (the AsyncTextureTicket rule) and block.
    virtual bool readCardTexel(NodeId, unsigned /*card*/, float /*u*/, float /*v*/,
                               CardSample &out) = 0;
    /// ...and the question a ray's hit asks, answered on the CPU: what does
    /// the cache hold at this WORLD POINT, on a surface facing this way?
    /// Lumen's own order — the cards facing the normal, projected with three
    /// dot products, depth-tested against their own stored depth, the squarest
    /// one wins. False when no card covers the point, which is the answer that
    /// hands a hit back to the voxels. `onlyNode` (0 = every card) restricts
    /// the pick to one instance's cards, the ray job's own scope. The ray job's
    /// GPU port of this read is held to it by gi.card_read_parity.
    virtual bool readCardAt(const Vec3 & /*world*/, const Vec3 & /*normal*/, CardSample &out,
                            NodeId /*onlyNode*/ = 0) = 0;
    /// EVERY RESIDENT CARD'S RADIANCE, WHOLE (PHOTON-7 stage 5's oracle door): one download of the lit atlas, sliced per
    /// card, with each card's relight frames (`cacheFrame` the cache's frame now). Flushes the commands and blocks.
    virtual bool readCardRadiance(std::vector<CardRadiance> &out, unsigned long long &cacheFrame) = 0;
    /// EVERY FACE'S DEMAND (PHOTON-7 stage 7; PhotonStatus.h's CardFaceDemand): under the measuring arm cards.demandCount, each
    /// face the readers read, resident or not - the read rate the residency's settle law is stated in (`cacheFrame` the
    /// cache's frame now). Empty with the arm off.
    virtual bool readCardFaceDemand(std::vector<CardFaceDemand> &out, unsigned long long &cacheFrame) = 0;
    /// Writes every layer of every RESIDENT card to `<prefix>-<layer><n>.png`.
    /// A tool path for reading a capture channel by channel.
    virtual bool dumpCardAtlas(const std::string & /*prefix*/, std::string &err) = 0;
    /// THE SCREEN-PROBE GATHER'S TUNING -- TEST AND TOOL ONLY
    /// (SPECS/SCREEN_PROBE_GATHER_SPEC.md; the switch is `GiParams::gather`,
    /// pushed with the rest of the GI configuration).
    ///
    /// Every zero of `GatherTuning` means "what the tier derives", so the
    /// default is the shipped configuration and a suite overrides one knob at a
    /// time -- the probe stride, the ray count, the adaptive budget, the
    /// determinism arm that holds the frame index, the ray length. It is not
    /// a document row and never reaches a panel: a person tunes the TIER.
    virtual void setGatherTuning(const GatherTuning &);
    /// THE GI PLACEMENT PIN (Photon.h GiPlacementPin; PHOTON-2's stillness door) — a MEASURING DOOR: the cascades'
    /// and the field's placements taken from a recorded state at their next re-placement, until a pin with `on`
    /// false. A message: it applies at the next frame's drain.
    virtual void setGiPlacementPin(const GiPlacementPin &) = 0;
    /// THE CASCADES' VOXEL DIGESTS WITHOUT A WAIT (Photon.h GiVoxelDigests; the stillness door's path check, PHOTON-2
    /// stage 2's round H5): a MESSAGE - the render thread fills `out` at its next frame's drain and sets `ready`; the
    /// host renders on and polls. (giVoxelStats answers the same digests with every statistic, synchronously: a host
    /// waits for its downloads.)
    virtual void requestGiVoxelDigests(const std::shared_ptr<GiVoxelDigests> &out) = 0;

    /// HARD SUN CONTACT SHADOWS (Photon.h `SunContactDesc`; PHOTON P5 RY-R3).
    /// The project's row, pushed by the host from the document like the ray
    /// row: storing it builds nothing; a view whose scene resolves it on gains
    /// the prepass the rays start from on its next frame. Off by default.
    virtual void setSunContact(const SunContactDesc &) = 0;
    // What the job did on the last drawn frame (PhotonStatus.h `SunContactStatus`).
    // -> Scene::published().sunContact (U3 stage 2b).

    /// WHAT THE VOXEL LIGHTING VOLUME HOLDS (PHOTON-M3) — a TEST AND TOOL
    /// readback of one cascade's light volume: its peak, its mean over lit
    /// voxels and how many voxels sit on the storage format's top bin.
    ///
    /// It exists because the bounce's fixed point L = D + rho * G(L) is a
    /// PHYSICAL quantity kept in a FIXED-RANGE store, and whether it fits
    /// cannot be read from the picture — a clipped voxel draws a picture that
    /// is merely dimmer, which is indistinguishable from a scene with less
    /// bounce in it (the mechanism PHOTON-M2's F1 read as a "contraction").
    /// So the guard that the store has headroom is a readback, and this is it.
    ///
    /// NOT a per-frame path, ever: it flushes the render system's commands and
    /// BLOCKS on a download of the whole volume (8 MB at 128^3), exactly like
    /// `traceRays` above. Answers `available = false` — and nothing else —
    /// without a VCT arm, without that cascade, or on a device that refuses
    /// the download.
    virtual GiVoxelStats giVoxelStats(int cascade) = 0;
    /// THE IRRADIANCE FIELD'S ATLASES (PHOTON-WRITER-1) — a TEST AND TOOL readback
    /// (flushes and BLOCKS on a download of both atlases, never a frame path):
    /// the proof that a scrolled field kept the probes that stayed in its window
    /// byte for byte. False without a bound field.
    virtual bool giFieldAtlas(GiFieldAtlas &out) = 0;
    /// ONE CASCADE'S VOXELS, WHOLE (PHOTON-VOXEL-3) — a TEST AND TOOL readback
    /// (flushes and BLOCKS on three whole-volume downloads): mip 0 of the total
    /// light, the albedo and the per-axis coverage volume, decoded (Types.h
    /// GiVoxelVolume). False
    /// without a VCT arm or that cascade.
    virtual bool giVoxelVolume(int cascade, GiVoxelVolume &out) = 0;
    /// ...ITS LIGHT ALONE (PHOTON-7 stage 4) - the same TEST AND TOOL readback (flushes and BLOCKS): the half store as
    /// stored (`halfLight`, VOXEL-R13), `light` the cell's light derived from its six halves (Types.h
    /// GiVoxelVolume::light), and the placement
    /// (`width`/`height`/`depth`, `origin`, `cell`, `available`); every other member left empty. For a law that reads the light of several cascades and arms (the
    /// whole door decodes a dozen volumes and every directional level).
    /// `worldLo` / `worldHi` (both or neither, world metres): THE CELLS THAT BOX REACHES alone, as giVoxelHalves' box (its
    /// own `width` / `height` / `depth`, `origin` its first cell's corner) - and only those rows downloaded.
    virtual bool giVoxelLight(int cascade, GiVoxelVolume &out, const float *worldLo = nullptr, const float *worldHi = nullptr) = 0;
    /// ...ITS HALF STORE AS STORED (BISTRO-REST-1; a TEST readback, flushes and BLOCKS): level 0 of the half light, the
    /// texture's own RGBA16F words in its texel order (GiVoxels.h GiVoxelVolume::halfLight's layout, four words a texel), NO
    /// decode - for a law that compares the store word for word (a rest that writes nothing: the same words). False
    /// without that cascade.
    virtual bool giHalfStoreWords(int cascade, std::vector<std::uint16_t> &out) = 0;
    /// ...ITS DIRECT TERM ALONE (BISTRO-REST-1; jahlab's `voxels <c> direct`, gi.light_is_world) - the same TEST AND TOOL
    /// readback (flushes and BLOCKS): the half store's direct terms (`halfDirect`), `direct` the cell's direct derived from
    /// its six halves as `light` is (GiVoxels.h GiVoxelVolume::direct), and the placement; every other member left empty.
    /// One volume, where the whole door decodes some twenty-five (the half store, every voxeliser volume, the albedo's
    /// levels and every directional level): about two seconds a dump in Debug since VOXEL-R13. False where the cascade
    /// keeps no direct term (no bounce).
    virtual bool giVoxelDirect(int cascade, GiVoxelVolume &out) = 0;
    /// ...ITS HALF STORE (VOXEL-R13 stage 1) - the same TEST AND TOOL readback (flushes and BLOCKS): `halfLight` and
    /// `halfDirect` (the six half lights and their direct terms), the halves' own faces (`halfSide`, `halfNormal`), the
    /// coverage and the surface position per half, and the placement; every other member empty.
    /// `worldLo` / `worldHi` (both or neither, world metres): the volume returned is THE CELLS THAT BOX REACHES alone -
    /// `width` / `height` / `depth` its own, `origin` its first cell's corner - a law over one room reads that room (the
    /// whole cascade decoded in Debug cost a fixture about a second and a half a cascade); only the box's rows and
    /// slices are downloaded (BISTRO-REST-1: twelve whole volumes a read before).
    virtual bool giVoxelHalves(int cascade, GiVoxelVolume &out, const float *worldLo = nullptr,
                               const float *worldHi = nullptr) = 0;
    /// THE VOXEL SIDES' ESCAPE SHARES of cascade 0 (GiVoxelSideShares; PHOTON-7 11-2 (6)) as the ray tier's last sides'
    /// gathers left them - a host-visible copy, read without a stall (a few frames behind the GPU). False without the ray
    /// tier's sides' gather or before its first cascade-0 pass.
    virtual bool giVoxelSideShares(GiVoxelSideShares &out) = 0;
    /// THE FEEDBACK'S BRICK STATE of one cascade as it stands (GiFeedbackBricks; a stalling readback - a law's instrument:
    /// the store's rounding orbits against their bricks' bounds). False without a built cascade there.
    virtual bool giFeedbackBricks(int cascade, GiFeedbackBricks &out) = 0;
    /// THE CHANGED-REGION LIST AS IT LAST CLOSED (PHOTON-7 stage 3; PhotonStatus.h GiChangedRegions) - the CPU copy of the
    /// one buffer the consumers bind, no GPU read. False before a list has closed (no frame has drawn the scene).
    virtual bool giChangedRegions(GiChangedRegions &out) = 0;
    /// ONE CASCADE'S BRICK MASK (PHOTON-7 stage 3; PhotonStatus.h GiBrickMask), TAKEN: the brick-wise most of the readings
    /// landed since the last take, in codes; the fold starts again. No GPU wait (the readings land a few frames late).
    /// False without that cascade or before a reading landed.
    virtual bool takeGiBrickMask(int cascade, GiBrickMask &out) = 0;
    /// TRACE A BATCH OF RAYS against this scene's acceleration structure and
    /// wait for the answer — a TEST AND TOOL path, never a per-frame one.
    ///
    /// It exists because the honest proof that a ray tier works is a ray whose
    /// hit distance can be compared with the analytic answer, and because R2's
    /// probe-visibility array is this call with a different set of directions.
    /// The product consumers (R3's sun contact, R5's reflections) will trace
    /// from a compute pass INSIDE the frame instead and never come through
    /// here; this one submits its own command buffer and BLOCKS on a fence.
    ///
    /// `rays` is 12 floats per ray — origin.xyz, tMin, direction.xyz, tMax,
    /// instance mask (Types.h `kRayMask*`: bit 0 casters, bit 1 movers, bit 2
    /// still world, bit 3 every near copy, bit 4 the FAR copies over each mesh's
    /// coarsest level), and three unused. A ray traces ONE field: the far copies
    /// when its mask names bit 4 and none of bits 0-3, otherwise the near
    /// copies under `mask & kRayMaskNearField` (so 0xFF = the whole near
    /// field). `hits` comes back as 4 floats per ray:
    /// distance to the first hit (< 0 = miss), the hit node's index in the
    /// scene's item order, the hit triangle's index, and 1 or 0. A ray cut at
    /// the ray query loops' bound (more than 4096 non-opaque candidates:
    /// GATHER-HANG-1) answers as BLOCKED: its tMax, node -1, triangle -1, 1.
    ///
    /// False when the tier is off, unavailable, or the scene has no structure
    /// yet (render one frame first).
    virtual bool traceRays(const std::vector<float> &rays, std::vector<float> &hits) = 0;

    /// THE REFERENCE (PHOTON-REBUILD S0, jahshaka/engine/Reference.h): a plain progressive path tracer over this scene's
    /// own acceleration structure, materials and lights - the converged truth every GI estimate is judged against. A TEST
    /// AND TOOL path like traceRays: it blocks on every batch, never in a frame. True with `answer` filled - refused by
    /// name (answer.refusals) when the scene holds what it cannot evaluate exactly; false (lastError) when the question is
    /// out of range or the tier cannot trace (render one frame first).
    virtual bool reference(const ReferenceQuestion &question, ReferenceAnswer &answer) = 0;

    /// THE MATERIAL TABLE's PARITY (PHOTON-S1 c, engine.material_table_parity): material `material` as the ray tier's
    /// material table holds it - its row read back from the table's PUBLISHED buffer (the one the ray jobs read by device
    /// address), decoded (MaterialTable.h) - and as the reference derives it on its own (ReferenceTables, from the
    /// material's PbrParams). A TEST path: two independent derivations of one material. An Unlit
    /// material's reference is its colour as emission alone. False (lastError) for an unknown material or one with no row, a closed tier, or a row not uploaded yet (render a frame first).
    virtual bool materialTableParity(MaterialId material, MaterialRowFields &table, MaterialRowFields &reference) = 0;
    /// THE TABLE AT A HIT (gi.hit_reads_table): `asks` traced through the scene's own structure, each hit's material as the
    /// new module's rays read it (jah_photon_material.glsl); `refused` the card's count of the hits it refused. `unwritten`
    /// (0 none): that material's maps read as NOT WRITTEN in the bound set for this call. A TEST path like traceRays, which
    /// blocks. False (lastError) where it cannot trace, or where the card's written ids are not the host's.
    virtual bool hitMaterials(const std::vector<HitMaterialAsk> &asks, MaterialId unwritten,
                              std::vector<HitMaterialAnswer> &answers, unsigned &refused) = 0;
    /// THE PERMUTATION SETTERS SCHEDULE AN UPLOAD (PHOTON-S1 d, the fork's commit; engine.material_table_frame): calls
    /// ONE of PBS's five permutation-only setters - `setter` 0 the workflow, 1 the alpha test's compare, 2 a map's uv
    /// set, 3 the diffuse map as grayscale, 4 the emissive map as a lightmap - with a value the material does not hold,
    /// and says whether its datablock then waits for an upload (`scheduled`). A TEST path (the value stays set). False
    /// (lastError) for an unknown or non-PBS material, a setter past 4, or a datablock already waiting.
    virtual bool materialSetterSchedules(MaterialId material, unsigned setter, bool &scheduled) = 0;

    /// "This node is an EDITOR HELPER" (REFLECTIONS_ADOPTION_SPEC.md P1b): the
    /// ground grid, light icons, range wires, camera helpers — geometry the
    /// user must see in the viewport and a reflection probe must never capture.
    /// It renders in the main view exactly as before; it is excluded from
    /// reflection-probe captures, and from any future pass that opts into the
    /// same channel. Applies to the node's mesh, billboards and particles, and
    /// takes effect immediately whether it is set before or after they attach.
    /// Not inherited: set it on each node that carries helper geometry.
    virtual void        setNodeHelper(NodeId, bool) = 0;

    /// "This node is a BACKDROP" — a helper that is part of the PICTURE.
    ///
    /// Same exclusions as setNodeHelper (no reflection-probe capture, no shadow
    /// map, no GI geometry), and it IMPLIES setNodeHelper — but a view that
    /// hides the editor's furniture (View::setHelpersVisible(false), what the
    /// Player page is) still draws it. The case it exists for is the editor's
    /// 4 km Ground plane widget: real picture, and nothing that size may ever
    /// size a shadow atlas or a voxel volume.
    ///
    /// setNodeHelper(id, false) clears it too — one flag pair, one meaning.
    /// Not inherited; may be set before the geometry arrives.
    virtual void        setNodeBackdrop(NodeId, bool) = 0;

    /// "THIS HELPER IS DRAWN IN THE HEADSET TOO" (SPECS/VR_SPEC.md §5 phase 4).
    ///
    /// Editor furniture comes in two kinds once the editor's scene is being
    /// worn, and the split is about WHOSE furniture it is rather than what kind
    /// of object it is. Most of it belongs to the DESK — the ground grid, the
    /// light and camera icons, the mouse gizmo, the SELECTION OUTLINE, the GI
    /// volume boxes — and a VR eye draws all of that or none of it according to
    /// the host's mode (the editor's preview opens the desk's channel because
    /// watching the editor work is the mode's whole purpose; the Player opens
    /// none of it, exactly as the desktop Player shows none).
    ///
    /// What THIS flag marks is the WEARER'S own furniture: the two CONTROLLER
    /// PROXIES today, and phase 4b's controller ray and hit marker. Every VR
    /// eye draws those, in BOTH modes — a player needs to see their own hands
    /// as much as an author does — and so does the desktop editor viewport, so
    /// the person at the desk can see where the wearer is reaching. It is
    /// ADDITIVE, never instead-of: a node that sets it is drawn by the desktop
    /// AND by the VR session's view.
    ///
    /// Only meaningful on a node that is already a helper; every capture
    /// (probes, shadow maps, GI, the planar mirrors) excludes it exactly as it
    /// excludes an ordinary helper, and a view that opens NEITHER channel — the
    /// Player, a thumbnail, a preview, the offscreen view a user's screenshot
    /// renders through — draws none of it.
    ///
    /// THE TWO CHANNELS ARE INDEPENDENT (corrected 2026-09-17, VR-4-FIX's
    /// second read): `View::setHelpersVisible(false)` drops kHelperBit ALONE
    /// and `View::setVrHelpersVisible(false)` drops this bit alone
    /// (`helperBitsToDrop`, OgreChain.cpp). A node carrying both — which the
    /// controller proxies and the ray do — is therefore drawn by a view that
    /// keeps EITHER, and kept out of a picture only by a view that opens
    /// neither. The VR channel is off by default on every view, which is what
    /// keeps a screenshot clean; it is not a consequence of the desk switch.
    virtual void        setNodeVrHelper(NodeId, bool) = 0;

    /// THE WEARER'S CONTROLLER PROXIES, BY NODE (SPECS/VR_SPEC.md §5 phase 4).
    ///
    /// The host CREATES the two markers — they are its geometry, its materials
    /// and its visibility, and nothing here changes any of that — and names
    /// them once. A running VR session then PLACES them inside the frame,
    /// immediately after it has located the wearer's hands, so a proxy is drawn
    /// at the pose that same frame renders.
    ///
    /// WHY THE ENGINE AND NOT THE HOST. The poses do not exist until
    /// xrWaitFrame has returned, which happens inside renderOneFrame — after
    /// every host tick of that frame has run. A host pushing them itself can
    /// therefore only push what it knew before the frame began: measured at two
    /// frames of lag (~22 ms at 90 Hz), which on a hand is visible.
    ///
    /// 0 for either id unregisters it. Pass the LEFT hand's node first.
    virtual void        setVrProxyNodes(NodeId left, NodeId right) = 0;

    /// THE CONTROLLER'S RAY AND ITS HIT MARKER, BY NODE (VR_INPUT_SPEC §3,
    /// phase 4b stage 1) — the same arrangement as the proxies above, for the
    /// same reason.
    ///
    /// The host makes both nodes (the mirror does: a unit line down -Z and a
    /// small cross, on kHelperBit | kVrHelperBit) and names them once. A
    /// running session then places them INSIDE its frame from the state the
    /// host pushed with `Engine::setVrRay` — because a ray drawn from a pose
    /// the host knew before the frame began leaves the wearer's own hand.
    ///
    /// WHAT "PLACES" MEANS, EXACTLY (VR-INPUT-1E-FIX finding 2): the marker
    /// stands at `VrRayState::hitPoint` — the place in the world the pick
    /// found, which has not moved — and the LINE runs from THIS frame's aim
    /// pose to that point, so both of its ends are true. With nothing hit the
    /// line runs this frame's aim direction for `length` (0 = ten metres), and
    /// with no ray at all both nodes are hidden.
    ///
    /// AND THE RAY IS NOT A HAND MARKER. It is the pointing tool, so it is
    /// INDEPENDENT of the host's own controller-proxy switch
    /// (`SceneMirror::setVrProxies` / the `vr.proxies` verb): a wearer who
    /// turns the wands off still has to see what they are about to select.
    /// Its nodes are built once and HIDDEN at the session's end (they live for the scene).
    ///
    /// 0 for either id unregisters it. Pass the LINE first.
    virtual void        setVrRayNodes(NodeId line, NodeId marker) = 0;

    /// THE WEARER'S OWN HAND, BONE BY BONE (VR_INPUT_SPEC §7, phase 4b stage
    /// 3) — the third arrangement of the same shape, for the third time for the
    /// same reason: the host makes the nodes and owns their mesh, their
    /// material and their visibility, and a running session PLACES them inside
    /// the frame that draws them, because a tracked hand's joints do not exist
    /// until xrWaitFrame has returned.
    ///
    /// `count` nodes for one hand, in the order of `kVrHandBones` (24 of them):
    /// each is a UNIT SEGMENT down -Z that the writer stands at one joint,
    /// turns onto the next and scales to the distance between them
    /// (`vrBoneTransform`, the one definition both writers call). A hand the
    /// runtime is not tracking has every one of its bones HIDDEN, and so has a
    /// hand that is holding a controller — the controller model is then the
    /// honest drawing, and the two never show at once.
    ///
    /// Passing `count` 0 (or a null list) unregisters that hand's bones.
    virtual void        setVrHandBoneNodes(unsigned hand, const NodeId *nodes,
                                          unsigned count) = 0;
    /// How many bone nodes that hand has registered, written into `out` (up to
    /// `count`). 0 = none registered.
    virtual unsigned    vrHandBoneNodes(unsigned hand, NodeId *out,
                                        unsigned count) const = 0;

    /// DOES THIS SCENE HOLD IT NOW (SCRIPT-IN-ENGINE-1: the script host's handle check - a dead or foreign id FAILS by
    /// name before a command runs): a node, a mesh, a material or a texture by its id. The engine's own lookups (the ones
    /// setNodeTransform and attachMesh make), no copy. A LOCKSTEP read: while a render thread owns the engine
    /// (EngineConfig::hostRecords) the maps are the render side's and the read is UNANSWERED - the host's door there is
    /// the published record or a request, not served until the editor is a script client (P3). ONE READ PER KIND
    /// (SCRIPT-IN-ENGINE-1 E0): a texture of loadTexture / createTexture is PRESENT to texturePresence only, a decal
    /// image of loadDecalTexture (its own pool: a slice of a process-wide atlas) to decalTexturePresence only.
    enum class Presence { Absent, Present, Unanswered };
    virtual Presence    nodePresence(NodeId) const = 0;
    virtual Presence    meshPresence(MeshId) const = 0;
    virtual Presence    materialPresence(MaterialId) const = 0;
    virtual Presence    texturePresence(TextureId) const = 0;
    virtual Presence    decalTexturePresence(TextureId) const = 0;

    /// WHERE A NODE IS RIGHT NOW, in WORLD space, as the graph holds it.
    ///
    /// The read half of setNodeTransform, for the things a host cannot compute
    /// back: a node the ENGINE moved (the controller proxies above), or one
    /// whose parent chain the host does not own. Forces the derived transform
    /// up to date, so the answer is this frame's rather than the last frame the
    /// scene manager happened to walk.
    ///
    /// False (and the outputs untouched) for an unknown id.
    virtual bool        nodeWorldPose(NodeId, Vec3 &position, Quat &rotation) const = 0;
    /// WHERE THE LAST FRAME DREW IT: the scene manager's CACHED derived transform, not forced up to date — for a
    /// static node, what its static pass last derived (ENGINE-UPGRADE-1 stage 2b: a static subtree moved under a
    /// new parent must be re-derived, or it draws at its old world pose). False for an unknown id.
    virtual bool        nodeWorldPoseDrawn(NodeId, Vec3 &position, Quat &rotation) const = 0;

    /// "DOES THIS THING MOVE?" — the document's resolved MOBILITY for one node
    /// (SPECS/REALTIME_REFLECTIONS_SPEC.md §3.3). The host decides it
    /// PREDICTIVELY (a physics body, an avatar, a socket rider, a playing clip,
    /// a rig with a clip, a particle emitter, or anything whose parent moves)
    /// and pushes it on CHANGE.
    ///
    /// WHAT IT BUYS: a movable object leaves the STILL-WORLD layer of CAPTURES -
    /// it is not photographed by the reflection probes, it holds no cards, it is
    /// in none of the still world's signatures and it renders no probe-kind
    /// shadow map - while the view, the planar mirrors, SSR and the view/reflect
    /// shadow maps keep drawing it every frame, in the frame it moves. It STAYS
    /// GI GEOMETRY (PHOTON-7 stage 8A: it occludes and bounces like any surface):
    /// the voxel store re-voxelises its swept box by region each frame it moves.
    /// So a flip costs no GI rebuild, whenever it is pushed.
    virtual void        setNodeMovable(NodeId, bool) = 0;
    // How many nodes this scene has been told are movable, split by what they
    // carry. A pure read of the records — no walk of the graph, no allocation.
    // -> Scene::published().mobility (U3 stage 3: the getter is deleted).

    /// LIGHTING CHANNELS, object side (LightDesc::lightMask is the light side).
    ///
    /// A light lights an object when `light.lightMask & object.lightMask` is
    /// non-zero. Both are born 0xFFFFFFFF, so by default every light lights
    /// every object and nothing here costs anything. There are NO reserved bits
    /// — all 32 are the host's to spend (unlike the visibility/query flags,
    /// where the engine owns specific bits).
    ///
    /// WHAT IT DOES AND DOES NOT COVER, at this engine pin:
    ///   * it filters DIRECT lighting from every light path — directional,
    ///     shadow-casting, Forward+ clustered point/spot, and both area kinds;
    ///   * it does NOT filter SHADOW CASTING. A masked-off object still renders
    ///     into that light's shadow map and therefore still casts a shadow onto
    ///     objects the light does light. The shadow map is one texture shared by
    ///     every receiver, so the caster pass has no receiver to compare a mask
    ///     against; `setNodeCastShadow` below is the escape hatch that DOES
    ///     work, and lights.masks case 6 is the measurement;
    ///   * it does NOT filter INDIRECT light. GI (Instant Radiosity VPLs, VCT)
    ///     bakes/propagates before the mask is consulted, so a masked-off object
    ///     still receives that light's bounce.
    ///   * it applies to the node's ITEM (mesh geometry). Billboards and
    ///     particle systems are not masked: PFX2 definitions are POOLED and
    ///     shared between nodes, so a per-node mask on a def would leak.
    ///
    /// Applies immediately, survives an Item rebuild (the engine re-applies it
    /// on attach), and is remembered for a node whose geometry has not arrived
    /// yet. Not inherited: set it on every node that carries geometry.
    virtual void        setNodeLightMask(NodeId, unsigned mask) = 0;

    /// PER-OBJECT SHADOW CASTING (Unreal's `Cast Shadow` tick).
    ///
    /// False takes this node's geometry out of EVERY shadow map — the sun's
    /// PSSM splits, every lamp's focused map, the planar mirrors' and the
    /// probes' — while leaving it fully lit and fully visible. True (the
    /// default) is Ogre's own. It is the escape hatch for the things that
    /// should not darken a room: a ground plane, a sky dome, a backdrop, a
    /// decorative interior shell.
    ///
    /// Ogre stores it as the LAYER_SHADOW_CASTER visibility bit, which our own
    /// setVisibilityFlags calls do not touch — so it survives a helper/movable
    /// reclassification. It does NOT survive an Item rebuild (a material swap
    /// destroys and recreates the Item), so the engine remembers it per node
    /// and re-applies it on attach, exactly as it does for the light mask, and
    /// it may be set before any geometry has arrived. Not inherited: set it on
    /// every node that carries geometry. Cached lamp maps that could see the
    /// node re-render in the frame it changes.
    virtual void        setNodeCastShadow(NodeId, bool) = 0;

    /// PER-OBJECT FACE CULL (CULL-MODE-2; the document's MeshNode::faceCullingMode).
    /// `FaceCull::Material` (the default) wears the material as authored; any other
    /// value culls THIS node's faces that way whatever its material says. A node whose
    /// cull differs from its material's wears the material's CULL TWIN: one datablock
    /// per (material, cull) actually worn, differing from the material's in the cull
    /// and the two-sided lighting only, made on first use, kept in step with every
    /// later edit of the material (params, maps, pieces, the reflection slot) and
    /// destroyed once nothing wears it. Same shape as setNodeCastShadow: applies
    /// immediately, survives an Item rebuild, may be set before geometry arrives.
    virtual void        setNodeFaceCull(NodeId, FaceCull) = 0;
    // Cull twins alive in this scene right now (a diagnostic: mirror.cull_twin).
    // -> Scene::published().cullTwins (U3 stage 2b).
    // Twins waiting for the sweep (a diagnostic: mirror.cull_twin) — never more
    // than the twins alive, drawn or not.
    // -> Scene::published().cullTwinCandidates (U3 stage 2b).

    // ---- Planar reflections (PLANAR_REFLECTIONS_SPEC.md). Scene-level, like GI. ----
    /// Applies the reflection state idempotently. Pushing the same params twice is
    /// free; a CHANGE rebuilds the whole arm (render targets, cameras, private
    /// workspaces) and a budget change additionally recompiles PBS shaders, so
    /// hosts may call this every frame but must not animate the values.
    /// `budget == 0` tears everything down and costs nothing.
    ///
    /// Only ONE scene per process can have reflections at a time: the receiving
    /// half lives on the process-wide HlmsPbs, exactly like VCT/PCC. The last
    /// scene to enable owns the binding; enabling on a second scene disables the
    /// first (which is why the host arms this on the editor scene only).
    virtual bool        setPlanarReflections(const PlanarReflectionParams &) = 0;
    /// Makes (or un-makes) a node a reflection plane. The node must already have
    /// a mesh attached, and that mesh must be PLATE-LIKE — its thinnest local
    /// extent no more than a tenth of the next — because the plane, its size and
    /// its normal are all derived from the mesh's own bounds. A sphere or a cube
    /// is refused (false, lastError()); the 20-degree matching rule would make it
    /// look broken rather than merely wrong.
    ///
    /// The plane's normal is the node's thin axis in the POSITIVE direction: the
    /// top of a floor reflects, the underside does not. The reflector is excluded
    /// from its own reflection render, so a mirror never contains itself.
    /// Reflectors survive `setPlanarReflections` changes; the flag is remembered
    /// even while the budget is 0.
    virtual bool        setNodePlanarReflector(NodeId, bool) = 0;
    // Is the node an ARMED reflector? STAYS A COUNTED GETTER (U3 stage 2): the ENGINE decides it — a flag asked for
    // on a document node is measured at its landed pose in the drain (armDeferredReflectors) and refused when the
    // geometry is not plate-like — not the host's own shadow.
    // -> Scene::published().factsBlock().isPlanarReflector(node) (U3 stage 3).
    // How many reflection planes actually rendered last frame — the "achieved"
    // number against the requested budget (planes off screen do not render).
    // 0 when reflections are off or nothing has rendered yet.
    // -> Scene::published().activePlanarReflectors (U3 stage 2b).
    // Reflectors ARMED (an Ogre actor made) since the scene was created — a diagnostic counter of the engine's
    // (engine.planar): an edit that does not move a mirror-relevant state re-arms nothing.
    // -> Scene::published().factsBlock().reflectorArms (U3 stage 3).

    // ---- Hardware ray tracing (NO-RAY-CUT-1: the one lighting method) -----
    /// THE ONE PREDICATE EVERY RAY-CONSUMING STAGE READS: does THIS scene trace?
    /// = the device answered ray query (Engine::rayQueryAvailable). There is no
    /// switch: a machine without ray query is refused at its first view's
    /// device (Engine::prepareDevice, Engine::rayQueryWhy); false only in a
    /// headless (NULL render system) engine, which renders nothing.
    virtual bool           rayTracingResolved() const = 0;
protected:
    std::string mIdentityName;
    Engine     *mIdentityEngine = nullptr;
    unsigned long long mIdentitySerial = 0;
};

/// A view onto a Scene, rendering into a native window supplied by the host or
/// into an offscreen texture. Owned by the Engine: destroy with Engine::destroyView().
class View {
public:
    virtual ~View() = default;
    /// THE VIEW'S IDENTITY AND ITS BINDING (ENGINE-UPGRADE-U3 stage 2): its name and whether it is offscreen, fixed
    /// when the engine creates it, and the Scene the host bound with setScene (null = none) — what the host itself
    /// set, never a read of the engine's state.
    const std::string &name() const { return mIdentityName; }
    bool isOffscreen() const { return mIdentityOffscreen; }
    /// THE ONE PREDICATE OF "PRESENTED" (TEST-STREAMLINE-1 3a, item 2b): an on-screen view, or an offscreen one declared
    /// OffscreenContract::PresentedStandIn (the headless host's editor view) - every engine branch that treats a
    /// presented view differently from an offscreen picture reads THIS, never isOffscreen() (the post chain, the overlay,
    /// the PiP, the LOD band, the photon view's present, the GI driver's on-screen pass, the reflection's fold, the
    /// frame monitor's on-screen frame, the mirror's sample count). isOffscreen() stays the TARGET's fact (a texture:
    /// its readback, its RTT). Fixed at creation, like isOffscreen().
    bool presentsAsWindow() const { return !mIdentityOffscreen || mIdentityStandIn; }
    Scene *scene() const { return mBoundScene; }
    /// The view's id (ENGINE-UPGRADE-U3 stage 3): reserved when the engine made it, never reused — its snapshot row's key.
    NodeId id() const { return mIdentityId; }
    /// WHAT THIS VIEW DREW at the frame the engine last closed (ENGINE-UPGRADE-U3 stage 2b; decisions 21 / 23): its row
    /// of Engine::published().views, BY VALUE (one lookup, by id; nothing points into the double-buffered frame) — the
    /// achieved target size and sample count, the frames presented, the generations. A default row (id 0) before the
    /// view's first frame.
    virtual ViewFrames published() const = 0;
    /// WHAT THE HOST LAST PUSHED for this view (ENGINE-UPGRADE-U3 stage 2 — the host's own shadow, F5): the chain, the
    /// clear colour, the shadows flag, the enable, the overlay and the picture-in-picture, each as the host last set it, by a setter or by a view part of a
    /// submitted record (its merge, on the submitting side). NEVER the engine's applied state — a record's part lands
    /// a frame later — and never written by the engine: a host building a part on top of what it already pushed
    /// reads these.
    const PostFxDesc &pushedPostFx() const { return mPushedPostFx; }
    const Colour &pushedBackground() const { return mPushedBackground; }
    bool pushedShadows() const { return mPushedShadows; }
    bool pushedEnabled() const { return mPushedEnabled; }
    const ViewOverlayDesc &pushedOverlay() const { return mPushedOverlay; }
    const ViewPipDesc &pushedPip() const { return mPushedPip; }
    /// Binds a Scene to this View. Call after createScene(); a View renders nothing
    /// until a Scene is attached. A View holds at most one Scene: binding a second
    /// while one is attached fails (false, lastError()). Pass null to detach.
    virtual bool setScene(Scene *) = 0;
    /// Full camera state in one call (step 5). The document camera is pushed
    /// through this every frame. This is the ONLY way to move a View's camera.
    virtual void setCamera(const CameraDesc &) = 0;
    /// Where a STEREO view's head and its two eyes are (Engine::createStereoView), from the next frame on; setCamera's clip
    /// planes stay. False (lastError) for a mono view.
    virtual bool setEyePair(const EyePair &) = 0;
    /// Rides the view's camera ON a scene node, instead of positioning it from
    /// the pushed CameraDesc (AVATAR_RIG_PERF_SPEC §4.6, phase P2b).
    ///
    /// WHY IT EXISTS. A CameraDesc is filled from the camera node's world
    /// transform read BEFORE the frame, so a camera on a socket is one frame
    /// behind the bone it rides even though the rider NODE is exact — the tag
    /// point resolves inside the frame, the desc was read outside it. Attaching
    /// Ogre's camera to that node closes the gap: the camera derives its
    /// transform from the node hierarchy, tag points included, in the frame that
    /// renders.
    ///
    /// While a camera node is set, setCamera's POSITION and ORIENTATION are
    /// ignored (the node is the pose); every other field — the lens, the clip
    /// planes, the projection, the letterbox, the shift — still applies.
    /// `node = 0` returns the camera to the pushed pose. The node must belong to
    /// this view's scene.
    virtual bool setCameraNode(NodeId node) = 0;
    /// ONE WRITER PER FIELD (U0 3a; the 3a read, D): on a view a mirror feeds, the background, the post chain, the
    /// shadows switch, the sample count and the camera are FrameInput fields, and the drain applies a field only when
    /// the RECORD's value changes — a host writing one of them here on the spot is no longer corrected next frame.
    /// So a host writes these directly only where no record carries them: at the view's creation, before its first
    /// drain (the viewport's shadows, the shader gate's views, the previews' shadows), on a view whose record part
    /// leaves the field out (the material preview's grade, set at creation), or on a view about to be re-bound (the viewport's
    /// grey on a world close — the next world's mirror re-asserts, FrameInputScene::reassert).
    /// Clear colour behind the scene (the document's flat sky colour). Cheap to
    /// call with the same value; a change rebuilds the view's compositor workspace.
    virtual void setBackground(const Colour &) = 0;
    /// Shadow maps for this view (PSSM for directional, focused for point/spot;
    /// lights opt in with LightDesc::castShadows). Off by default; toggling rebuilds
    /// the view's workspace.
    virtual void setShadows(bool) = 0;
    /// A disabled View is skipped by renderOneFrame(). Hidden viewports MUST be
    /// disabled — the backend otherwise keeps drawing them at full cost.
    virtual void setEnabled(bool) = 0;
    /// Asks for a new size in LOGICAL POINTS (see Engine::createView on units).
    /// Cheap and idempotent: for an on-screen View this only records the request
    /// — it is applied once, at frame time, by the next renderOneFrame(), so a
    /// layout burst costs one swapchain rebuild rather than one per event. An
    /// offscreen View's texture is replaced immediately (an RTT cannot resize in
    /// place), which also drops whatever was rendered into it.
    virtual void resize(unsigned width, unsigned height) = 0;
    // The render target's ACTUAL size, in PIXELS — not what resize() was last
    // asked for. Exactly like sampleCount() reports the ACHIEVED sample count:
    // a swapchain follows the native window (on X11 the surface's currentExtent
    // wins outright), a request made this frame lands at the next frame, and a
    // window manager may never grant it at all. Hosts that need to know what is
    // really being drawn — and every test that asserts a resize took — must read
    // these, not their own request.
    // -> View::published().width / .height (ENGINE-UPGRADE-U3 stage 2b: the getters are deleted).
    // (the height: View::published().height)
    /// Hardware anti-aliasing (MSAA) for this view's render target: 1 = off,
    /// 2/4/8 typical (values are rounded down to a power of two and clamped).
    /// NOT cheap on change: the render target is recreated — on-screen at the
    /// next frame (the resize path), offscreen immediately. Calling again with
    /// the value already requested is free, so hosts may push it per frame.
    /// The driver may clamp the request (Vulkan only guarantees 1 and 4);
    /// sampleCount() reports the ACHIEVED count once the target exists.
    virtual void setSampleCount(unsigned samples) = 0;
    // -> View::published().sampleCount (U3 stage 2b).

    /// The post-processing chain for this View (POST_CHAIN_SPEC.md): HDR +
    /// filmic tonemap, bloom, SSAO, SMAA, SSR, refractive glass.
    ///
    /// IGNORED ON OFFSCREEN VIEWS, always and by construction — postFx() then
    /// reports what was asked for, and the chain stays the simple one. That is
    /// what keeps thumbnails, material previews and every pixel suite exact.
    ///
    /// Cheap to call with an unchanged value. A
    /// change to an ENABLE flag rebuilds the workspace; a change to a tuning
    /// value is a uniform and rebuilds nothing. A RECORD FIELD on a mirrored view (see setBackground: one writer).
    virtual void setPostFx(const PostFxDesc &) = 0;

    /// CUT THE EXPOSURE INSTEAD OF FADING IT (CAMERA_LENS_SPEC §4).
    ///
    /// The HDR chain's automatic exposure is a TEMPORAL filter: a 1x1 history
    /// texture that converges on the measured luminance at ~75% per second, so
    /// a cut from one camera to another with a different exposure re-adapts
    /// over a visible one to two seconds. That is right for a light coming on
    /// and wrong for a CUT — a camera change is a new shot, not a new lighting
    /// condition, and even a MANUAL exposure fades across one (the clamp pins
    /// what the chain measures, not what the history holds).
    ///
    /// This re-seeds that history from the view's CURRENT exposure setting, so
    /// the next frame starts at the new grade instead of arriving at it. Call
    /// it AFTER pushing the new camera's post description, and only on a cut:
    /// calling it while a slider moves would turn a ramp into a series of
    /// steps.
    ///
    /// A NO-OP unless this view's chain has the automatic HDR exposure — no
    /// HDR, a fixed tonemap, an offscreen view with no chain, or no workspace
    /// yet: nothing to re-seed, no error.
    virtual void resetExposureHistory() = 0;

    /// THE SAME RE-SEED, TO A KNOWN VALUE (lane PLAYER-1). `scale` is the
    /// tonemapper's own multiplier — i.e. exactly what measuredExposureScale()
    /// reports — and 0 means "the descriptor's own seed", which is what
    /// resetExposureHistory() is.
    ///
    /// WHAT IT IS FOR: a SECOND on-screen view of the same scene taking the
    /// screen. The adaptation history is per view by design (two views may be
    /// pointed at different parts of a world), but a view that has never
    /// presented starts from the authored exposure midpoint and walks to the
    /// scene's real luminance over the next second — visibly, on the frame the
    /// user switched pages. Seeding it from the view that was just showing
    /// removes that walk without making the two views share a history.
    ///
    /// IT SURVIVES A CHAIN THAT CANNOT TAKE IT YET, which is the case it exists
    /// for: a view that has not been shown carries the PASSTHROUGH chain, which
    /// has no seed pass at all, and its HDR chain is built a moment later by
    /// the host's first world push. A value handed over in that window is
    /// REMEMBERED and spent on the chain the view next builds, before that
    /// chain has rendered anything — exactly once; a build with no automatic
    /// exposure drops it rather than holding a stale value for some later
    /// rebuild. `scale` <= 0 (or non-finite) clears anything remembered and
    /// means "the descriptor's own seed", which is resetExposureHistory().
    ///
    /// Otherwise it takes effect on the next rendered frame (the seed is a
    /// clear pass).
    virtual void seedExposureHistory(float scale) = 0;

    /// DOES THIS VIEW DRAW THE EDITOR'S FURNITURE? (lane PLAYER-1.)
    ///
    /// The grid, the light/camera/decal wires and icons, the gizmo, the
    /// selection shell, the GI volume boxes — everything a host marked with
    /// Scene::setNodeHelper. True by default; false is what the Player page
    /// asks for, because the Player is a second View on the EDITOR'S scene and
    /// the furniture is in that scene.
    ///
    /// It is a per-pass visibility mask, so it costs nothing per frame and
    /// cannot desynchronise from the scene — but it IS graph shape, so setting
    /// it rebuilds this view's workspace (and restarts its adaptation history:
    /// see seedExposureHistory). Set it once, when the view is created.
    ///
    /// NOT affected: backdrops (Scene::setNodeBackdrop — the Ground plane widget),
    /// the sun disc, and every piece of real scene content.
    virtual void setHelpersVisible(bool) = 0;

    /// ...AND DOES IT DRAW THE VR CHANNEL? (SPECS/VR_SPEC.md §5 phase 4; owner
    /// 2026-09-17.)
    ///
    /// A SECOND, INDEPENDENT helper channel (Scene::setNodeVrHelper) for the
    /// furniture that belongs to the WEARER rather than to the desk: the
    /// controller proxies today, and phase 4b's controller ray, hit marker and
    /// in-VR gizmo. Every VR eye draws it in BOTH modes — a player needs to see
    /// their own hands as much as an author does — and so does the desktop
    /// EDITOR viewport, so a person at the desk can see where the wearer is
    /// reaching.
    ///
    /// Off by default, which is what keeps it out of everything else: a
    /// thumbnail, a preview, the Player's desktop window and the offscreen view
    /// a user's screenshot renders through never open it. Same mechanics as
    /// setHelpersVisible — a per-pass mask, graph shape, set it once at view
    /// creation.
    virtual void setVrHelpersVisible(bool) = 0;

    /// DOES THIS OFFSCREEN VIEW GET THE LOD SWITCH BAND? (fork 5230c9390+8282f6d70 (was 0075),
    /// ATOM-3; lane ENGINE-SMALL-A's LOD-LATCH-1, 2026-09-18.)
    ///
    /// The band (`ChainDesc::lodHysteresis`) holds an object's LOD level across
    /// a window of the switch distance so a camera dithering on a threshold does
    /// not pop, and it belongs to a picture somebody WATCHES OVER TIME: it is on
    /// for every ON-SCREEN view and for the VR session's view (offscreen only
    /// because both eyes share one texture), and OFF for every thumbnail,
    /// preview, screenshot and pixel suite, which must take the level their own
    /// value asks for so one pose is always one set of pixels.
    ///
    /// This is the deliberate exception, per view, and it is here because
    /// `View::readPixels` refuses an on-screen view (its target is a swapchain)
    /// — so the one kind of view whose pixels a test can READ is the one kind
    /// that has no band, and a suite that wants to see what the band does has no
    /// reachable subject without it. It replaces the process-wide env latch
    /// `JAHSHAKA_LOD_HYSTERESIS_OFFSCREEN`, which is DELETED: an environment
    /// variable read once per process could not be scoped to a view, could not
    /// be set by a host at all, and was invisible in the description of the
    /// picture it changed — the same reason the post chain, the overlay and the
    /// PiP each carry their own `allowOffscreen`.
    ///
    /// False by default, and nothing in Studio sets it. GRAPH SHAPE (the band is
    /// written onto the pass definitions), so setting it rebuilds this view's
    /// workspace and restarts its adaptation history — set it once, when the
    /// view is created. Ignored on an on-screen view, which has the band anyway.
    virtual void setLodHysteresisOffscreen(bool) = 0;

    /// WHAT AN OFFSCREEN VIEW'S PICTURE IS: whether it has a HISTORY. An
    /// offscreen view DECLARES one of two contracts, and there is no third:
    ///   * StillPicture — a screenshot, a thumbnail, a stored preview shot: a
    ///     picture alone - the exposure meter keys on the frame alone (no
    ///     history), and the CALLER waits for GiStatus::giAtRest before it
    ///     reads the pixels (the screenshot verbs' rule, one predicate);
    ///   * Live — a view drawn every frame for a person (a preview widget, an
    ///     eye control), or any picture that is not a settled still (a test's
    ///     fixed-frame render): a frame of a sequence, the meter adapting over
    ///     the presented time.
    /// It never decides the GI route (ROUTE-ROWS-1 stage 0): every view of a
    /// ray scene gathers, one diffuse producer per world. It is declared at
    /// creation (Engine::createOffscreenView's required parameter); this setter
    /// CHANGES it - a view that switches purpose, and the host's posted value
    /// applied by the render thread's drain. Ignored on an on-screen view. No
    /// graph shape follows it.
    virtual void setOffscreenContract(OffscreenContract) = 0;

    /// WHAT THIS VIEW'S AUTOMATIC EXPOSURE HAS ACTUALLY CONVERGED ON, as the
    /// tonemapper's own multiplier (SS1, 2026-09-13) — the number the shader
    /// samples as `fInvLumAvg`, read back off the GPU's 1x1 adaptation history.
    ///
    /// WHAT IT IS FOR. A one-shot offscreen view (a screenshot, an export
    /// frame) lives about two frames and can therefore NEVER converge: its own
    /// automatic exposure would grade at whatever it was seeded with. Handing
    /// it this value through `PostFxDesc::exposureScale` + `tonemapFixed` makes
    /// the shot grade exactly like the view the user is looking at, and makes
    /// it deterministic while it is at it, because by then it is a constant.
    ///
    /// COSTS A GPU STALL (a 1x1 download with accurate tracking). Call it once
    /// per picture, never per frame.
    ///
    /// 0 means there is nothing to read: no HDR in this view's chain, the fixed
    /// (already-constant) form, an offscreen view with no chain, or a view whose
    /// CURRENT workspace has not presented a frame yet — a rebuild (any post-fx
    /// SHAPE change: switching SSR or SSAO off, resizing) destroys and recreates
    /// the adaptation history, so "has drawn a frame" is asked of the graph, not
    /// of the view. 0 is not an error, and a caller should fall back to the
    /// grade it would have used anyway.
    virtual float measuredExposureScale() const = 0;

    /// The engine-drawn overlay for this View (STATS_OVERLAY_SPEC.md §5.1):
    /// a corner stats readout and/or a full-view loading cover.
    ///
    /// IGNORED ON OFFSCREEN VIEWS unless ViewOverlayDesc::allowOffscreen — the
    /// same guarantee, in the same one place, as setPostFx. overlay() still
    /// reports what the host asked for.
    ///
    /// Cheap to call with an unchanged value, and cheap to TOGGLE: showing or
    /// hiding the overlay is element state, never a workspace rebuild
    /// (workspaceGeneration does not move). Only a change to `allowOffscreen`
    /// on an offscreen view changes the graph.
    ///
    /// The captions are recomposed once per frame from the ENABLED view's desc:
    /// Ogre's overlay set is process-wide, so two on-screen Views cannot show
    /// different text simultaneously (see ViewOverlayDesc's constraint note).
    virtual void setOverlay(const ViewOverlayDesc &) = 0;

    /// The picture-in-picture inset for this View (CAMERAS_SPEC §7.7): a second
    /// camera's view of the SAME scene, composited into a rectangle of this
    /// View's target. See ViewPipDesc for the mechanism and every rule it obeys.
    ///
    /// This is the spec's `setPipCamera(CameraDesc|null, rect)` in this
    /// boundary's own idiom: the camera, the rect, the inset's background and
    /// the offscreen opt-in travel together in one value, exactly like
    /// setPostFx and setOverlay — "null" is `ViewPipDesc::enabled = false`.
    ///
    /// IGNORED ON OFFSCREEN VIEWS unless ViewPipDesc::allowOffscreen — the same
    /// guarantee, in the same one place, as setPostFx and setOverlay. pip()
    /// still reports what the host asked for.
    ///
    /// Cheap to call with an unchanged value (hosts may push per frame), and
    /// cheap to MOVE: changing only the rect's POSITION, the camera or the
    /// exposure is a live viewport modifier / camera / clear-colour write,
    /// never a workspace rebuild (neither workspaceGeneration nor
    /// pipGeneration moves). Three things are structural, and only three:
    /// turning the inset on or off, flipping `tonemap`, and RESIZING the rect
    /// (Route C's local texture is sized from it — see ViewPipDesc).
    ///
    /// THE REQUEST BELONGS TO THE SCENE IT WAS MADE ON: detaching the scene
    /// (setScene(nullptr)) resets it to a default ViewPipDesc (enabled = false),
    /// so binding the next scene never rebuilds an inset nobody asked for on
    /// it (VIEWS-XID-1). A host that wants one there calls setPip again.
    virtual void setPip(const ViewPipDesc &) = 0;
    // How many times the INSET's own workspace has been created — the
    // counterpart of workspaceGeneration for the second workspace, and the
    // number that proves a steady inset costs nothing structural per frame.
    // It moves when the inset is switched on, when its local texture has to
    // be re-sized (a rect resize or a `tonemap` flip), and each time the main
    // workspace is rebuilt (the inset must be re-appended to stay LAST on the
    // target — there is no reorder API). Never on a rect MOVE, a camera move
    // or an exposure change. 0 while there is no inset.
    // -> View::published().pipGeneration (U3 stage 2b).
    // How many times this View has (re)built its compositor workspace — the
    // structurally expensive operation behind setShadows(), setBackground(),
    // resize(), setSampleCount() and the engine's shadow-atlas rebuild. Starts
    // at 0 and reaches 1 when a Scene is first bound. Hosts use it to verify
    // that a per-frame push really was free; tests use it to pin the fact that
    // there is exactly ONE place a workspace is created (POST_CHAIN_SPEC.md).
    // -> View::published().workspaceGeneration (U3 stage 2b).
    // How many frames this View has actually drawn AND presented since its
    // current Scene was bound — the honest "are there real pixels in that
    // window yet?" signal. A frame counts only when the View was enabled, had
    // a live workspace and a bound Scene while Engine::renderOneFrame ran, so
    // a hidden, scene-less or workspace-less View never inflates it. Binding a
    // Scene (or detaching one) resets it to 0; a workspace REBUILD does not —
    // the pixels of the previous frame are still on screen.
    //
    // Hosts use it to know when the window stopped showing stale pixels: the
    // editor's loading cover (src/viewport/viewportcover.h) is on screen until
    // this passes its threshold.
    // -> View::published().presented (U3 stage 2b).
    // THE OTHER HALF OF THAT QUESTION (lane STALE-VIEW-1): how many frames this
    // View has drawn AND presented with NO SCENE BOUND — its background cleared
    // and whatever the host asked the HUD to draw over it, and nothing else.
    //
    // A View with no scene used to present NOTHING, so a window kept the last
    // frame it was given — the world that had just been torn down — and the
    // "No world open" panel a host raises over an empty viewport changed not
    // one pixel. A View whose scene has been TAKEN AWAY now owns a clear-only
    // workspace, and this counts what it puts on screen. (Taken away, not
    // "never bound": a view that has never had a scene has no workspace at
    // all, which is what makes a thumbnail's first frame its own — see
    // chain::buildBlank in the engine.)
    //
    // Monotonic for the life of the View (a scene bind does NOT reset it — the
    // question a caller asks across a load is "did the teardown reach the
    // screen", which is a difference across the load, not a state). It is the
    // number that says a load in place never showed the previous world.
    // -> View::published().blank (U3 stage 2b).
    // How many times a view's chain pushed its per-view globals is PublishedEngineFrame's per-view `globalsPushes`
    // (counted, not inferred: a view whose count does not climb renders with another view's process-wide values).
    /// Reads this View's rendered pixels back to the CPU. Offscreen Views only —
    /// returns false for on-screen windows. This is the thumbnail path, and what
    /// makes the engine testable without a window.
    virtual bool readPixels(Image &out) = 0;
    /// Reads this View's SCENE RADIANCE back in float (HDR-READBACK-1): the
    /// linear value the scene passes wrote, before the tonemap, the exposure,
    /// the bloom composite and the 8-bit store — the currency every closed
    /// form is stated in. Offscreen Views that asked for it only
    /// (PostFxDesc::hdrReadback); false otherwise, with lastError saying which.
    /// Reads the frame most recently rendered, exactly like readPixels. A suite
    /// that measures the DISPLAY (a grade, a dither, a look, a hash) stays on
    /// readPixels.
    virtual bool readPixelsHdr(ImageF &out) = 0;
    /// THE REFERENCE's CAMERA OF THIS VIEW (PHOTON-REBUILD S0 a5; jahshaka/engine/Reference.h): the pinhole the view's
    /// camera drew its last frame with - its derived pose and its projection (lens shift and letterbox included) as
    /// the reference's ray, so Scene::reference sees exactly the pixels readPixelsHdr reads (`eye` 1: a stereo view's right
    /// half). THE LAST DRAWN FRAME's: a camera set since is not in it. A TEST AND TOOL read. False (lastError) for an
    /// orthographic camera, a mono view's eye 1, or a stereo view that has drawn no pair.
    virtual bool referenceCamera(ReferenceCamera &out, unsigned eye = 0) = 0;
    /// Reads this View's REFLECTION texture back in float — the one HlmsPbs
    /// composites into the specular environment term (`envColourS = lerp(
    /// envColourS, rgb, a )`): rgb = the screen-space / ray-traced reflected
    /// radiance, a = the WEIGHT the composite gives it (0 = the probe/sky
    /// answers the pixel). A measurement surface for the reflection lanes (the
    /// SSR rim, the letterbox, the environment match) — offscreen views whose
    /// chain has the SSR stage only; false otherwise, lastError says which.
    virtual bool readReflectionHdr(ImageF &out) = 0;

    /// THE FRAME THIS VIEW PRESENTS, READ BACK (CLOSE-SHOT-2) — the picture the
    /// user is looking at, with no second render and no settle: the view's own
    /// settled GI, its own grade, its own exposure.
    ///
    /// ONE SHOT, AND THE PRESENTED FRAME NEVER CHANGES BECAUSE OF IT.
    /// `requestFrameCapture` arms the NEXT frame this view renders (an enabled view
    /// with a scene bound; a disabled view waits until it renders).
    ///   * keepHelpers — the frame exactly as presented: the window's final image
    ///     (Ogre-Next's own window-readback route: `Window::setWantsToDownload` +
    ///     an AsyncTextureTicket before the present), HUD and furniture included.
    ///   * clean (the default) — the SAME frame without the editor's furniture.
    ///     The furniture is drawn inside the scene passes (the grid and the outline
    ///     shells before the post chain), so no copy point of the presented chain
    ///     has the picture without it: the view's chain is instanced a second time
    ///     for that one frame, into a target of the window's size and format, after
    ///     the view's own workspace — the frame's camera, settled GI, caches and
    ///     histories (the exposure and SSR histories handed over), both helper
    ///     channels cleared from its scene passes, the HUD and the Atom/Photon
    ///     viewing aids off in it. One extra render of the chain on that frame;
    ///     nothing presented differs.
    /// Either copy carries its own fence. A PiP inset is not in the clean picture.
    /// NOTHING BLOCKS: `frameCaptureState` polls the fence (InFlight -> Ready);
    /// `takeFrameCapture(out, false)` answers once Ready and is false before.
    /// `wait = true` blocks on the fence of a frame already rendered (about one
    /// frame — the shutdown path); it cannot render the frame itself, so an Armed
    /// capture answers false until the host renders one. A STEREO view (the VR
    /// session's layered target) answers the LEFT eye (layer 0) at one eye's size.
    /// The picture is opaque RGBA8 in the window's own encoding (the bytes on
    /// screen). A new request supersedes an unread one; detaching the scene or
    /// destroying the view drops it (state Idle).
    /// `alsoPresented` (a clean capture only) reads the SAME frame as presented too,
    /// handed back through takeFrameCapture's `presented` — the proof that the
    /// capture left the presented frame alone, and the comparison a test needs.
    virtual bool requestFrameCapture(bool keepHelpers = false, bool alsoPresented = false) = 0;
    virtual FrameCaptureState frameCaptureState() = 0;
    virtual bool takeFrameCapture(Image &out, bool wait, Image *presented = nullptr) = 0;
    /// Drops whatever capture is armed or in flight (state Idle).
    virtual void cancelFrameCapture() = 0;

    /// THE VIDEO READBACK (VIDEO-REC-1) — this view's picture, every frame a host
    /// asks for, converted to NV12 ON THE GPU and read back without the caller
    /// ever waiting (a recorder's frames; VideoFrameNv12 states the colour).
    ///
    /// OFFSCREEN VIEWS ONLY, and the target must be a multiple of 4 wide and 2
    /// high. `setVideoReadback(true)` allocates the conversion target (1.5 bytes
    /// a pixel, never the 4 of RGBA) and a RING OF THREE AsyncTextureTickets;
    /// false (and destroying the view) waits out what is in flight and frees it.
    ///
    /// `armVideoFrame(tag)` marks the NEXT frame this view renders: at the end of
    /// its workspace one compute dispatch converts the final target into the
    /// NV12 target and one copy fills a free ticket. A frame armed while all
    /// three slots are still pending is not read back and is counted `dropped`
    /// (the taker has fallen three frames behind). Arming twice before a render
    /// keeps the later tag.
    ///
    /// `takeVideoFrame(out, false)` hands back the OLDEST finished frame, in
    /// render order, and is false while none has finished — a poll, never a
    /// stall. `wait = true` waits for the oldest pending frame's copy (a drain at
    /// the end of a recording: at most the frames already submitted).
    virtual bool setVideoReadback(bool on) = 0;
    virtual void armVideoFrame(unsigned long long tag) = 0;
    virtual bool takeVideoFrame(VideoFrameNv12 &out, bool wait) = 0;
    virtual VideoReadbackStatus videoReadbackStatus() const = 0;

    /// ASYNCHRONOUS SHADERS (ASYNC-SHADERS-1). On: a permutation this view needs and the
    /// engine has not built yet is built by the engine's background compile service while
    /// the view keeps drawing — the object shows the neutral placeholder until it lands
    /// (AsyncShaderStats). Off (the default): the frame compiles what it needs before it
    /// presents, as it always did. Applies to this view's own frames and its planar
    /// mirrors, never to a capture, a probe or a thumbnail (those render once and must
    /// not keep a placeholder). No-op while the service is not running. Survives a
    /// workspace rebuild.
    virtual void setAsyncShaders(bool on) = 0;
protected:
    NodeId mIdentityId = 0;
    std::string mIdentityName;
    bool        mIdentityOffscreen = false;
    bool        mIdentityStandIn = false;   ///< OffscreenContract::PresentedStandIn at creation (presentsAsWindow)
    bool        mIdentitySingleShot = false;   ///< PictureHistory::SingleShot at creation (its AA: plain SMAA)
    Scene      *mBoundScene = nullptr;
    PostFxDesc  mPushedPostFx;
    Colour      mPushedBackground;
    bool        mPushedShadows = false;
    bool        mPushedEnabled = true;
    ViewOverlayDesc mPushedOverlay;
    ViewPipDesc     mPushedPip;
};

/// Owns the device and every Scene and View.
///
/// ONE PER PROCESS. The backend is a process-wide singleton; create() refuses to
/// make a second Engine while one is alive (returns null + error). Destroying it
/// and creating another later is supported (tests/engine/test_engine_recreate) —
/// this needs the Ogre-Next patch recorded in OGRE_PLATFORM_DEPS.md.
///
/// LIFETIME CONTRACT: every View and Scene pointer handed out is owned by the
/// Engine and dies with it. Hosts that cache a View* (e.g. a widget) must call
/// destroyView() before the Engine is destroyed, or must check the Engine is still
/// alive before touching the pointer — see EngineViewWidget for the pattern.
class Engine {
public:
    // ---- THE HOST'S OWN RECORD (ENGINE-UPGRADE-U3 stage 2, F5) ---------------------------------------------------
    // What the host itself set — never a read of the engine's state, which U3 moves to its own thread: the monitor
    // level it asked for, the views the engine made for
    // it and whether one of them (or a VR session, whose loop IS its heartbeat) has anything to draw.
    MonitorLevel frameMonitor() const { return mHostMonitorLevel; }
    /// Is there anything to draw? A VR session always (its frame loop is the session's heartbeat), else any view
    /// enabled as the host (or, for its own view, the session) last set it — View::pushedEnabled.
    bool hasEnabledViews() const {
        if (vrSessionLive()) return true;   // the record and the snapshot (a session the runtime ended draws nothing)
        std::lock_guard<std::mutex> lock(mHostViewsLock);   // the render thread re-makes the list (U3 stage 4b)
        for (const View *v : mHostViews) if (v->pushedEnabled()) return true;
        return false;
    }
    /// Every live View, in creation order.
    void listViews(std::vector<View *> &out) const {
        std::lock_guard<std::mutex> lock(mHostViewsLock);
        out = mHostViews;
    }
    /// Created with the NULL render system (EngineConfig::headless) — fixed at creation.
    bool isHeadless() const { return mIdentityHeadless; }
    /// The VR session's own eye-pair View while a session runs (null otherwise): the host's record of what
    /// beginVrSession made, cleared when the session ends (the host's endVrSession, or the engine ending a lost one).
    View *vrView() const { return vrSessionLive() ? mHostVrView : nullptr; }
    /// Is a VR session running? The host's record of beginVrSession / endVrSession — and of the engine ending a
    /// session the runtime took away, at the close of the frame that saw it (VrStatus::active as the next frame
    /// reads it).
    /// The host's record AND the snapshot (decision 45, D5): a session the runtime ended is gone for the host too.
    bool vrSessionLive() const;
    /// THE DEVICE'S CONSTANTS, fixed the moment the device exists (the first view, or a scene before any view —
    /// prepareDevice): its identity and whether it can trace rays. Defaults (an empty name, false) before.
    DeviceInfo deviceInfo() const { return mDeviceInfo; }
    bool rayQueryAvailable() const { return mDeviceRayQuery; }
    /// ...and WHY NOT (RayPredicate.h's rayQueryAnswer): empty when it traces, "headless" on the NULL render system,
    /// else the one start-up sentence naming the first device fact it fails (every device-making path refuses with it).
    /// "no device yet" before the device exists.
    const std::string &rayQueryWhy() const { return mDeviceRayQueryWhy; }
    virtual ~Engine() = default;

    /// Creates the engine. Returns null on failure and fills `error`.
    static std::unique_ptr<Engine> create(const EngineConfig &, std::string &error);
    /// True while an Engine exists in this process - AND while an exit-only teardown keeps Ogre's Root after the
    /// Engine object is gone (Engine::create refuses a second engine until then).
    static bool isAlive();
    /// THE LIVENESS READS (SCRIPT-IN-ENGINE-1 E0: the script host's guard of what it holds - its engine, and the scenes
    /// and views its owner handed in). AN ENGINE's IDENTITY IS ITS SERIAL, never its address: each Engine takes the
    /// next of a process-wide count of the engines CREATED (1, 2, ...) at create; isLive(serial) is true only while
    /// THAT engine exists - false once it is destroyed, whatever a later engine's address is, and false while an
    /// exit-only teardown keeps Root (where isAlive() is still true). A holder of an Engine* stores its serial.
    unsigned long long serial() const { return mSerial; }
    static bool isLive(unsigned long long serial);
    /// Does this engine hold the scene / the view NOW (made here, not yet destroyed; a scene whose destroy a frame
    /// deferred is Absent) - by its pointer AND its identity (Scene::serial, View::id: taken while it lived), so a
    /// scene or view made later at a dead one's address is not it; the pointer is compared, never read. A LOCKSTEP
    /// read, as Scene::nodePresence: UNANSWERED while a render thread owns the engine (EngineConfig::hostRecords).
    virtual Scene::Presence scenePresence(const Scene *scene, unsigned long long serial) const = 0;
    virtual Scene::Presence viewPresence(const View *view, NodeId id) const = 0;
    /// Program loads that FAILED to compile in this process, every engine's (the fork's GpuProgram::getJahCompileErrors:
    /// AsyncShaderStats::compileErrors' source), readable with no engine alive - the fixtures' exit check
    /// (tests/support/enginetesthelpers.h, URGENT #83's law for the fixtures).
    static unsigned long long processShaderCompileErrors();

    /// ORDER MATTERS. A View must be created before any Scene: the underlying engine
    /// only starts its material and buffer systems when the first render target
    /// exists, and creating a Scene before that dereferences null.
    ///   createView(...)  ->  createScene(...)  ->  view->setScene(scene)
    /// Names must be unique among live Views; a duplicate returns null (lastError()).
    ///
    /// UNITS (the contract for every size that crosses this boundary, in or out):
    /// `width`/`height` here — and every later View::resize() — are LOGICAL
    /// POINTS, the units the host's toolkit lays out in (Qt's QWidget::width()).
    /// The window backend converts: on X11 at the current pin the conversion is
    /// the identity, on macOS the Metal window multiplies by the layer's
    /// contentsScale. What comes BACK — the snapshot's ViewFrames::width/height (View::published, the host's door;
    /// U3 decision 46) — is the render target's real size in PIXELS, which is why it can differ from what was
    /// pushed. Points == pixels on every unscaled display, so
    /// the two only diverge on HiDPI, which is its own program and not handled
    /// anywhere in this tree yet (deep audit area 7 F4).
    ///
    /// `samples`: the window's MSAA count AT BIRTH (0 = EngineConfig::sampleCount). A host that knows the count of the
    /// picture the window will show gives it, so the window is never recreated for it (Vulkan has no runtime setFsaa: a
    /// later View::setSampleCount recreates the window and its swapchain) and draws no frame at a shape it does not keep.
    virtual View  *createView(const std::string &name,
                              NativeWindowHandle, unsigned width, unsigned height,
                              const Colour &background, unsigned samples = 0) = 0;
    /// An offscreen View: renders to a texture instead of a window. Needs no native
    /// handle, so it works headless. Used for thumbnails, asset previews and tests.
    /// `contract` (View::setOffscreenContract: StillPicture or Live) is REQUIRED and is the view's from its first
    /// frame (PHOTON-7 stage 10-3: the view is adopted by the render thread through a MESSAGE and a later setter's
    /// value travels as a frame FIELD, so a frame could draw the view between the two on a thread race - its meter
    /// then started with the wrong history).
    /// `format`: the target's pixel format (RGBA8 by default) - a host drawing what a WINDOW will draw gives the
    /// window's (windowTargetShape), so the final passes' pipelines it builds are the window's. readPixels answers
    /// RGBA in every format.
    /// `history`: SingleShot for a view that takes ONE picture (PictureHistory's note); fixed at birth.
    virtual View  *createOffscreenView(const std::string &name,
                                       unsigned width, unsigned height,
                                       const Colour &background, OffscreenContract contract,
                                       TargetFormat format = TargetFormat::Rgba8Unorm,
                                       PictureHistory history = PictureHistory::Frames) = 0;
    /// An offscreen view of TWO EYES with no headset: a layer an eye, each eyeWidth x eyeHeight, both drawn in every pass;
    /// its width() and its readbacks are the pair's, side by side. It draws the pair of View::setEyePair.
    virtual View  *createStereoView(const std::string &name, unsigned eyeWidth, unsigned eyeHeight,
                                    const Colour &background, OffscreenContract contract) = 0;
    /// THE SHAPE A WINDOW's FINAL TARGET WILL HAVE, before any view is created on it (SHADER-SYSTEM-1 stage 7a, R4
    /// (A)): a TEMPORARY surface on `window` (the host's display connection, the one createView uses), the
    /// swapchain's own choice of format and its own validation of `requestedSamples` applied to it, the surface
    /// destroyed before the call returns. The startup gate draws its final-target frames into an offscreen target of
    /// this shape, so the editor's window builds no final-pass pipeline of its own. False + lastError() when there is
    /// no such window here (headless, no display, a platform without the query yet).
    virtual bool   windowTargetShape(NativeWindowHandle window, unsigned requestedSamples,
                                     WindowTargetShape &out) = 0;
    /// Releases the View's window/texture and camera. Any Scene it showed survives.
    /// Null or unknown pointers are ignored.
    virtual void   destroyView(View *) = 0;

    /// Returns null if called before the first createView()/createOffscreenView(),
    /// or if the name is already in use (lastError()).
    ///
    /// `workerThreads` sizes THIS SCENE'S OWN worker pool — the threads the
    /// backend forks culling, render-queue building and object updates across.
    /// Every scene gets its own pool (they are not shared), so the number is a
    /// per-scene decision and not a global one: the on-screen editor scene
    /// wants the machine, a 128x128 thumbnail scene wants one thread and no
    /// barriers. 0 means "the backend's default" (2), which is what every
    /// caller that does not care should pass. Clamped to [1, 32].
    ///
    /// MORE IS NOT FREE. The pool synchronises through a barrier per parallel
    /// pass, so at small scene sizes the barrier cost outweighs the split work
    /// — measure before raising it (tests/benchmarks/bench_scenegraph has a
    /// `--threads` flag for exactly this).
    ///
    /// AND LESS THAN ONE IS A REAL ANSWER: pass `kSceneMainThreadOnly`
    /// (Types.h) for a scene that should have NO worker threads at all
    /// (SPECS/THREADING_ADOPTION_SPEC.md P5). That is a different mode, not a
    /// smaller pool — the backend spawns nothing and every parallel pass runs
    /// inline with no barrier, instead of waking one thread and paying two
    /// barrier syncs to do the same serial work. It is what a staging scene
    /// manager (which is never drawn) and a 128x128 thumbnail scene actually
    /// want. It cannot be spelled `0`, because 0 has always meant "I do not
    /// care, give me the default".
    ///
    /// NOT FOR A SCENE THAT COMPILES SHADERS: parallel Hlms and warm-up compile
    /// need more than one worker (OgreRenderQueue.cpp:588), and 0 and 1 are
    /// equally serial there. The startup warm-up scene is the worked example —
    /// see the note on Tier::Utility in src/bridge/sceneworkerthreads.h.
    virtual Scene *createScene(const std::string &name, unsigned workerThreads = 0) = 0;

    /// True when this engine was created with EngineConfig::headless — the NULL
    /// render system, no display, no device, and no View of any kind. Hosts
    /// that decide what to show read it instead of guessing from a failed
    /// createView().
    /// Destroys the Scene and every node, mesh and material it owns. Views bound to
    /// it are detached first (they stay alive, showing nothing).
    ///
    /// CALLED FROM INSIDE A FRAME IT IS DEFERRED to that frame's tail
    /// (VR-INPUT-1E-FIX finding 5) — a VR session bound to the scene cannot be
    /// ended between its own xrBeginFrame and xrEndFrame, and the render system
    /// is holding the scene's buffers for the frame in flight. Nothing in this
    /// tree does it; a host that does may treat the Scene as gone the moment it
    /// has asked, which is why the call is honoured late rather than refused.
    virtual void   destroyScene(Scene *) = 0;

    /// Draws every enabled View once. The host owns the loop and calls this.
    ///
    /// EVERY EXIT FROM IT CLOSES THE FRAME (lane FRAME-CATCH-1): a frame that
    /// throws still ends the OpenXR frame it opened (releasing the eye
    /// swapchain images it acquired), still closes the monitor's record, still
    /// ends a session the runtime has taken away, still latches a lost device
    /// and still honours a `destroyScene` asked for from inside it. A host
    /// therefore never has to guess whether a frame that answered
    /// `lastError()` left something open.
    ///
    /// THE SEAM (ENGINE-UPGRADE-U3 stage 1): the frame belongs to the engine's RENDER LOOP (a private object that will
    /// own the render thread from stage 4). This call runs ONE turn of that loop on the caller's thread: the HAND-OVER
    /// (the record accumulated since the last turn, stamped with its serial), the frame, and the PUBLISH (published(),
    /// each Scene::published()). Every test drives it in LOCKSTEP: one turn, one hand-over, one frame.
    virtual void renderOneFrame() = 0;
    /// THE OWNER'S MODE (ENGINE-UPGRADE-U3 stage 5): the render thread draws on its own — every display frame the
    /// newest record, interpolated between its two grid states, paced by the present and the display period
    /// (setDisplayPeriod) — while the host only submits. Off (the default, every test): frames only on request.
    /// Without a render thread it does nothing (the host's renderOneFrame is the only frame).
    virtual void setFreeRunning(bool on) = 0;
    /// THE HOST'S LATCH (stage 5): from here to the next latch the host's reads of published() — the engine's and every
    /// scene's — see one snapshot, however many frames the render thread publishes meanwhile (the driver latches at
    /// its tick's head; a lockstep task latches when it returns). A door.
    virtual void latchSnapshot() = 0;
    /// THE PRESENT'S BEAT (ENGINE-UPGRADE-U3 decision 60): `hook` runs ON THE RENDER THREAD after every frame it
    /// publishes on its own (free-running) — the host's way to pace its tick by the present. It must only post (a
    /// queued event) and return. Empty = none; set and cleared by the host while the engine lives.
    virtual void setFramePublishedHook(std::function<void()> hook) = 0;
    /// THE FRAME IN FLIGHT (U3 decision 63): the steady-clock time (ns since its epoch) the render thread began the
    /// free frame it is drawing now, 0 when none is in flight — the host attributes a late record to a frame that
    /// overran (never a wait: an atomic read).
    virtual long long frameInFlightSinceNs() const = 0;
    /// THE LAST FREE FRAME'S WORK (ns, hand-over to its publish at the split — no block counted: neither the runtime's
    /// wait nor the pad nor a blocking present): over a display period, the frame overran it, and the tick it posted
    /// had no block to land in (U3 decision 66's pad shape).
    virtual long long lastFrameWorkNs() const = 0;
    /// THE FRAME'S INPUT (FrameInput, ENGINE-UPGRADE-1 U0 3a): handed over now, applied ONCE at the top of the
    /// next renderOneFrame — never on the spot. Several submits before one frame merge (see FrameInput): the
    /// merge builds the ONE record the next hand-over takes and stamps with its serial (U3 F1). A frame with no
    /// submit is an EMPTY hand-over: it drains nothing, keeps every value as it was and carries the last serial
    /// (U3 F2). The scenes and views a record names must belong to this engine; one destroyed before the drain
    /// is skipped.
    virtual void submitFrame(FrameInput input) = 0;   ///< by value: a host that moves its record in copies nothing (U3 stage 3)
    /// ONE DOOR PER MESSAGE (U3 stage 3 fix round, decision 35): appends a structural message to `scene`'s part of the
    /// pending record under the slot's lock — no record built per message. The order is the order of the calls, across
    /// every host and every submitFrame (the drain applies a scene's messages in the order they arrived).
    virtual void post(Scene *scene, SceneMessage &&message) = 0;
    /// What the submits did (FrameSubmitStatus) — the game side's half of the record's status (U3 F4).
    virtual FrameSubmitStatus frameSubmitStatus() const = 0;
    // What the drain did (FrameInputStatus) — the counts the U0 rows read. The render side's half (U3 F4); the same
    // numbers are in published().input as the last frame closed them.
    // -> Engine::published().input (ENGINE-UPGRADE-U3 stage 2b: the getter is deleted).
    /// WHAT THE ENGINE PUBLISHED for the frame it last closed (PublishedEngineFrame, ENGINE-UPGRADE-U3): read without
    /// asking. A whole-frame swap like Scene::published() (THE SNAPSHOT, above): a reference stays one whole frame
    /// until the SECOND publish after it was taken. Before the first frame every field is its default.
    virtual const PublishedEngineFrame &published() const = 0;
    /// THE DISPLAY'S PERIOD the host draws at, seconds (ENGINE-UPGRADE-U3: a display property, not a record — set on
    /// change by the render driver). Never read by a scene's clock (trap 7: that is its part's `stepSerial`);
    /// stage 5's interpolation weight divides by it. 0 = unknown.
    virtual void setDisplayPeriod(float seconds) = 0;
    /// THE DOOR, COUNTED (host.sync_getters, ENGINE-UPGRADE-U3 stage 2): every synchronous getter that stays, with
    /// its calls from the host's side (SyncGetterCount). Process-wide; not itself counted.
    virtual std::vector<SyncGetterCount> syncGetters() const = 0;
    /// Will the next drain apply a NEW GI configuration to `scene` (the pending record's `gi` differs from what the
    /// scene last applied)? The engine's own compare, asked by a host that must know before the frame — a shot whose
    /// record changes the GI draws that frame before it waits for giAtRest (U0 3c: the host keeps no copy of it).
    virtual bool pendingGiConfiguration(const Scene *scene) const = 0;

    /// TEST-FACING: MAKE THE NEXT `frames` FRAMES FAULT (`FrameFault`, lane
    /// FRAME-CATCH-1, 2026-09-18).
    ///
    /// The one thing in the engine no legal call can produce and no suite can
    /// assert without: a frame that THROWS. The fault is raised inside
    /// `renderOneFrame`, after the frame has rendered and before anything
    /// closes, which is where a device loss surfaces; `lastError()` afterwards
    /// carries the fault's own message, so a suite can prove the fault really
    /// fired rather than passing vacuously.
    ///
    /// `FrameFault::None` (or `frames` 0) disarms. Nothing in Studio calls
    /// this — it exists for `engine.frame_catch`, `engine.oom_is_not_loss` and
    /// `vr.session`.
    virtual void setFrameFault(FrameFault fault, unsigned frames) = 0;

    // THE GPU IS GONE AND THIS PROCESS CANNOT COME BACK FROM IT (lane XID-2,
    // 2026-09-17). True once the render system has reported a lost device — on
    // this driver that is an `NVRM: Xid` in the kernel log and a
    // `VK_ERROR_DEVICE_LOST` from a fence wait. Nothing renders again after it:
    // the render system vetoes every frame from then on.
    //
    // A HOST THAT SEES THIS MUST SAY SO AND END THE PROCESS WITHOUT AN ORDERLY
    // TEARDOWN. `vkDestroyDevice` on a device whose channel the driver has not
    // reclaimed does not return (measured: it spins at 100 % of a core for
    // ever), so running destructors is how an application FREEZES instead of
    // ending — which is what the owner saw. Log, tell the user, `_exit`.
    // -> Engine::published().deviceLost (U3 stage 2b).

    // THE FATAL GPU FAULT, IF ANY (`GpuFault`, lane FORK-OOM-1). `DeviceLost`
    // exactly when `deviceLost()`; `OutOfMemoryInFrame` once a Vulkan OOM hit
    // a frame's work — from then on `renderOneFrame` does nothing and
    // `lastError()` reads "GPU out of memory (VK_ERROR_OUT_OF_DEVICE_MEMORY;
    // the device is NOT lost — <the pool>) ...". Either way the host ends the
    // process as it does for a loss (no orderly teardown), saying which.
    // -> Engine::published().gpuFault (U3 stage 2b).

    // A TEST DOOR (VOXEL-READOUT-1; never a mode): the renderer's CURRENT command
    // buffer, as an opaque tag. It changes exactly when the queue SUBMITS (a new
    // command buffer begins), so a tag unchanged across a call proves the call
    // neither submitted nor committed a command buffer - in no time unit. It does
    // NOT prove the call never waited: a blocking map of a ticket whose fence was
    // already submitted waits without moving the tag (gi.readout_async covers that
    // with its flush sentry and its landed-reading check, not with this tag).
    // Valid between frames too (Ogre opens the next command buffer at every submit);
    // 0 = cannot tell (not the Vulkan renderer, or a lost device).
    // -> jahshaka::engine::inspect::engine(e)->queueSubmissionTag() (U3 stage 3: a between-frames test probe, off the boundary — EngineInspect.h).

    /// ADVANCES THE RENDERER'S RESOURCE BOOKKEEPING WITHOUT DRAWING ANYTHING
    /// (lane OPEN-FRAMES-1, 2026-09-15).
    ///
    /// A FRAME IS NOT ONLY PIXELS. Every mesh upload, every texture and every
    /// buffer this engine frees is handed back through per-frame machinery that
    /// only a frame turns: the texture manager's worker command buffer and its
    /// staging recycle, and the buffer manager's frame counter, which is what
    /// releases the blocks a destroyed mesh left behind. The host's render tick
    /// is the only thing that calls it.
    ///
    /// SO A HOST THAT DOES GPU WORK WITHOUT RENDERING IS ACCUMULATING IT. An
    /// install that runs over many event-loop turns — Studio's threaded project
    /// open — can upload a whole world and destroy the previous one while a
    /// chain of posted events starves the render timer, and NOTHING advances
    /// until the backend's own emergency threshold trips inside an allocation.
    /// (Measured by the diagnosis: 33 crashes in 59 runs of a scripted open
    /// that renders no frame, 0 in 24 with one frame per turn; by the lane on
    /// its own build: 9/12 base, 6/12 with THIS advance alone, 0/12 with a
    /// frame per slice — so the advance is the primitive, the frame the cure.)
    /// NOTE: the backend commits only every SECOND bare call (see OgreEngine.cpp).
    ///
    /// THIS IS THAT ADVANCE, AND NOTHING ELSE. It updates no scene graph,
    /// culls nothing, submits no draw and presents no window; it does not wait
    /// for a texture to finish streaming (`waitForTextureLoads` is that call).
    /// It is what the frame does with the resources and none of what the frame
    /// does with the picture, so it is safe at any point a frame would be safe
    /// and costs microseconds when there is nothing outstanding.
    ///
    /// Call it at the boundaries of work that allocates or frees GPU
    /// resources outside the render loop. A no-op before the render system
    /// exists (a headless engine, or between Root and initialise).
    virtual void advanceResources() = 0;

    // ---- VR (SPECS/VR_SPEC.md v3 phase 2) ---------------------------------
    /// MAY THIS PROCESS ATTEMPT A VR SESSION? (VR-START-1) True when the policy
    /// enables VR, the build has OpenXR and the engine renders (not headless).
    /// It says nothing about a headset: that is the session's (or vrProbe's)
    /// answer, in vrInfo(). VR is NOT fixed at boot any more — every engine
    /// runs on its own device with the interop extensions, and each session
    /// connects afresh.
    bool vrAvailable() const { return mHostVrPolicy.enabled && !mIdentityHeadless && mHostVrBuilt; }   ///< the host's record (U3 stage 2)
    /// The process's VR policy (VrPolicy). Takes effect at the next connection;
    /// a running session is not touched.
    virtual void setVrPolicy(const VrPolicy &policy) = 0;
    const VrPolicy &vrPolicy() const { return mHostVrPolicy; }   ///< as the host last set it (U3 stage 2)
    /// CONNECT, ASK, DISCONNECT: does a runtime the policy allows answer with a
    /// head-mounted display right now? Fills vrInfo() (failure + reason on no)
    /// and creates no session. With a policy that names runtimes, a
    /// non-matching active runtime is refused BEFORE the loader is opened.
    /// Never throws; returns quickly when nothing answers.
    virtual bool vrProbe() = 0;
    /// The last connection's runtime and what it wants, or why it failed
    /// (VrInfo::failure / reason). Always safe to read.
    virtual const VrInfo &vrInfo() const = 0;
    /// Begins ONE session on `scene` (there is one per engine, like Root).
    ///
    /// What it creates: a CONNECTION (a fresh XrInstance and system, bound
    /// through XR_KHR_vulkan_enable to the engine's own Vulkan device — the
    /// policy's runtime check first), an XrSession, a reference space (STAGE where the runtime offers one — a FLOOR
    /// origin, VR_SPEC §0's phase-1b lesson — LOCAL otherwise), one swapchain
    /// per eye, a both-eyes render target of 2w x h, and a View of `scene`
    /// drawn with INSTANCED STEREO into it (one scene pass, two eyes). The
    /// session's View becomes the scene's GI driver for as long as it runs, so
    /// the cascades follow the HEAD and not some other camera.
    ///
    /// From the next frame on, `renderOneFrame()` is PACED BY THE RUNTIME: it
    /// blocks in xrWaitFrame at the top, draws both eyes, copies each into the
    /// runtime's swapchain image and submits one projection layer. A host's
    /// timer should go to zero interval and its mirror window's vsync off
    /// (Engine::setVsync) for the duration; nothing breaks if it does not,
    /// the loop simply paces to the slower of the two.
    ///
    /// False = no runtime, no headset, a session already running, no such
    /// scene, or the runtime refused; `lastError()` says which and
    /// `vrInfo().failure` classifies it. Never throws, never hangs. A false
    /// leaves no connection behind, so trying again after connecting a headset
    /// is simply calling this again.
    virtual bool beginVrSession(Scene *scene, const VrConfig &cfg) = 0;
    /// Ends the session and puts everything back: the mirror, the View, the
    /// target, the swapchains, the frame's pacing and the render profile the
    /// session imposed — and the connection (its XrInstance) with it, so the
    /// next session connects afresh (a headset reconnect is just that). A
    /// session the runtime or the headset dropped leaves
    /// `vrInfo().failure == ConnectionLost`. Safe when none is running.
    virtual void endVrSession() = 0;
    /// THE OPEN's COVER IN THE HEADSET (SHADER-SYSTEM-1 7.6, a named VR difference): while on, the session draws NO
    /// eye and ends every XR frame with NO layer - the runtime's black at the headset's rate - so an open's world
    /// builds on the shader service behind it and the wearer never sees a frame wait on a compile. The host's open
    /// owns it: on at the open's step start (the session begun there), off at THE REVEAL. Counted in
    /// VrStatus::framesCovered. No session: a no-op; a new session starts uncovered.
    virtual void setVrLoadCover(bool on) = 0;
    /// The runtime's lifecycle state (VrState::Unavailable when no session).
    virtual VrState vrState() const = 0;
    /// Everything a caller can ask about the live session without an Ogre or
    /// OpenXR type crossing the boundary.
    ///
    /// AN INJECTED HAND READS BACK IMMEDIATELY, WITH OR WITHOUT A SESSION
    /// (VR-INPUT-1E-FIX, the lead's item): `input[]` and `hands[]` carry the
    /// injection store's sample as soon as `vrInjectInput` has taken it, not
    /// from the next rendered frame. With a session the frame is still where
    /// the runtime's own answer is REPLACED (readInput, so the proxies and the
    /// ray follow) — but a host that injects a gesture and reads the state back
    /// between frames must see what it just wrote, or every headless gesture
    /// test has to render a frame it does not otherwise need. A hand whose
    /// runtime has bound a real profile is NOT overlaid: the refusal rule is
    /// the same here as everywhere (see vrInjectInput).
    virtual const VrStatus &vrStatus() const = 0;   ///< valid until the host's next latch (U3 decision 61)
    /// The View the session draws into — the both-eyes target. Null when no
    /// session runs. Hosts use it for nothing but introspection; the session
    /// owns its lifetime.
    /// WHERE THE WEARER IS STANDING, IN THE WORLD (phase 3, the Player's VR
    /// mode). The reference space the session took is a ROOM — a floor origin
    /// (STAGE) with the wearer somewhere on it — and until this is called that
    /// room sits at the world origin, facing down -Z. This places it: `position`
    /// is the world point the room's origin occupies and `yawDegrees` is the
    /// room's heading about +Y, so a wearer who walks a metre north in the room
    /// walks a metre along the rotated north of the world.
    ///
    /// POSITION AND YAW ONLY, and that is physics rather than economy: a room
    /// has a floor and gravity, so pitching or rolling the rig would tilt the
    /// horizon under a standing person, which is the one thing a VR renderer
    /// must never do. Locomotion belongs to the HOST (the Player's fly moves
    /// this); the engine only composes what it is given with the runtime's
    /// pose, and `vrStatus()` reports both halves back.
    ///
    /// Takes effect on the next located frame. A NO-OP WITH NO SESSION, and
    /// not remembered either: where the wearer stands is a property of the RUN
    /// a host started, so a call made BEFORE `beginVrSession` is dropped
    /// rather than inherited by whatever session comes next (a host sets it
    /// right after beginVrSession, and reads it back from `vrStatus().origin`
    /// — the engine's rig is the one truth).
    virtual void setVrOrigin(const Vec3 &position, float yawDegrees) = 0;
    /// Which on-screen (or offscreen) View shows the mirror. Null clears it.
    /// Takes effect on the next frame; the View keeps its own picture
    /// underneath and the mirror is copied over it (VR_SPEC §4.3).
    virtual void setVrMirrorView(View *view) = 0;
    /// Which View the mirror is currently pointed at (null = none). A host with
    /// several pages needs to know whether the mirror is on the one it is about
    /// to hide — a mirror is a workspace of its OWN over that view's target and
    /// does not stop when the view does.
    View *vrMirrorView() const { return mHostVrMirrorView; }   ///< as the host last set it (U3 stage 2)
    /// ONE EYE OF THE RUNNING SESSION, RENDERED MONO AND READ BACK — the
    /// picture that eye is seeing, at the eye's own size, through the eye's own
    /// pose and projection.
    ///
    /// Two uses, and the second is why it is worth its weight. It is the VR
    /// SCREENSHOT (what did I see in there), and it is the one place where the
    /// stereo path's arithmetic is checked against the engine's ordinary one:
    /// the eyes are drawn from a `VrData` pair the session converts by hand,
    /// this is drawn through `Camera`'s own projection path, and a session that
    /// ever stops converting produces two pictures that disagree about DEPTH.
    ///
    /// It RENDERS FRAMES (a fresh chain has to settle before it can be read),
    /// so it is a tool and a test call, not something to put in a loop. False
    /// when no session is running or the eyes have not been located yet;
    /// `lastError()` says which.
    virtual bool vrEyeScreenshot(unsigned eye, Image &out) = 0;

    // ---- VR INPUT (SPECS/VR_INPUT_SPEC.md §2.4, phase 4b stage 1) ---------
    /// TEST-FACING: WRITE ONE HAND'S SAMPLE AS IF THE RUNTIME HAD REPORTED IT.
    ///
    /// This is the backbone of every gesture test in the tree, and it exists
    /// because the interaction logic is arithmetic on two poses and four
    /// booleans: given this hook it runs — and is asserted — with no headset,
    /// no controller and no runtime at all, which is the only way a VR editor
    /// gets tested on a box in a rack.
    ///
    /// WHAT IT REPLACES. The whole `VrHandState` for that hand, poses
    /// included, from the moment it is called until the next call or until
    /// `vrInjectInput(hand, VrHandState())` clears it (a default state — `valid`
    /// false — is the "stop injecting" spelling). The injected poses are
    /// already in WORLD space, i.e. in the frame `vrStatus()` reports: the rig
    /// is NOT applied to them a second time. A hand under injection is also
    /// the hand `VrStatus::hands[i]` and the controller proxy follow, so a
    /// script can put a wand anywhere and watch what the wearer would see.
    ///
    /// THE REFUSAL RULE, and it is not optional: while a session is running
    /// AND the runtime has bound a real interaction profile for that hand
    /// (`VrStatus::profile`), this REFUSES (false, lastError says so) unless
    /// the process was started with `JAHSHAKA_VR_TEST_INJECT=1`. A smoke in a
    /// headset can therefore never be fooled by a stale injection left behind
    /// by a script — the wearer's own hardware always wins.
    ///
    /// AND THE RULE IS A GUARANTEE, NOT A CHECK ON ONE CODE PATH
    /// (VR-INPUT-1E-FIX finding 1). Three things hold it up:
    ///
    ///   * a WITHDRAWAL (a default state) is NEVER refused — taking a fake
    ///     hand away cannot fool anybody, and refusing it meant the safe
    ///     direction was the one that needed permission;
    ///   * a sample written while nothing was bound (with no session at all,
    ///     or in a session's first frames before the runtime answers) is
    ///     IGNORED AND FORGOTTEN the moment a real profile arrives for that
    ///     hand — with one line in the log — rather than standing in for the
    ///     wearer's hand for the life of the session;
    ///   * the store is EMPTIED at both ends of a session: none inherits a
    ///     script's leftovers and none leaves its own behind.
    ///
    /// With no session and no profile an injection is always accepted and
    /// reported through `vrStatus().input[]` with `fromInjection` true. That is
    /// the headless backbone and it is load-bearing for the Studio side.
    ///
    /// `hand` is VrHandLeft or VrHandRight; anything else is false.
    virtual bool vrInjectInput(int hand, const VrHandState &state) = 0;
    /// TEST-FACING: THE INPUT FOCUS AN INJECTED SESSION HAS
    /// (`VrStatus::inputFocused`; VR-INPUT-1E-FIX).
    ///
    /// Focus is the SESSION's, not a hand's — a runtime takes it away for the
    /// whole application — so this is one bit for the process and not a field
    /// on a sample. It is what `inputFocused` reports while ANY hand is
    /// injected, with a session or without one, and it is how the focus-loss
    /// rule (a gesture in flight is cancelled, never committed) is driven with
    /// no dashboard to raise.
    ///
    /// True by default, and reset to true whenever the store is emptied (both
    /// ends of a session): a test that says nothing about focus means "the
    /// wearer was there", and a `false` cannot outlive the session it was
    /// written for.
    virtual void vrInjectFocus(bool focused) = 0;
    /// WHERE ONE HAND'S JOINTS ARE, in WORLD space through the rig (stage 3,
    /// `XR_EXT_hand_tracking`). Writes up to `count` poses in the extension's
    /// own joint order (see `kVrHandJointCount`) and returns how many it wrote:
    /// 0 when that hand is not being tracked this frame, which is the normal
    /// answer for a wearer holding controllers and for every runtime that has
    /// no hand tracking at all.
    ///
    /// NOT ON `VrStatus`, deliberately: fifty-two poses is two kilobytes on a
    /// value every host copies several times a frame, for an answer only a
    /// drawer and a test ever want. `VrHandState::jointsTracked` is the cheap
    /// bit that says whether asking is worth it.
    ///
    /// Each pose carries its own `valid` (a runtime locates a hand joint by
    /// joint, and a half-occluded hand really does report some and not others).
    virtual unsigned vrHandJoints(int hand, VrPose *out, unsigned count) const = 0;
    /// TEST-FACING: STAND IN FOR A TRACKED HAND'S JOINTS (`vr.inject`'s
    /// `joints`), on the same terms as `vrInjectInput` — this box's simulated
    /// runtime has no hands at all (Monado: `hand_tracking_supported = false`),
    /// so the wearer's own skeleton is the one thing in stage 3 that cannot be
    /// driven by any runtime we can gate on.
    ///
    /// `count` poses in the extension's joint order, up to `kVrHandJointCount`;
    /// `count` 0 (or a null list) stops injecting that hand's joints. THE
    /// WEARER'S HARDWARE WINS, exactly as it does for the controls: a hand the
    /// runtime is really tracking ignores the injection unless
    /// JAHSHAKA_VR_TEST_INJECT is set.
    virtual bool vrInjectJoints(int hand, const VrPose *joints, unsigned count) = 0;
    /// EVERY SUGGESTED-BINDING BLOCK AND WHAT THE RUNTIME DID WITH IT
    /// (`VrBindingBlock`; stage 3's fix round). Writes up to `count` blocks in
    /// the order they were offered and returns how many there are — 0 with no
    /// session, and 0 for a session whose runtime refused the action set.
    ///
    /// Bulk introspection rather than a field on `VrStatus`, for the same
    /// reason the hand joints are: only a report and a suite ever ask, and the
    /// status is copied several times a frame.
    virtual unsigned vrBindingBlocks(VrBindingBlock *out, unsigned count) const = 0;
    /// THE ONE OUTPUT: buzz a controller (product, not a test hook).
    ///
    /// `amplitude01` is clamped to 0..1 and `seconds` to a sane pulse; the
    /// runtime decides what that feels like. False when no session is running,
    /// when the hand is not a hand, or when the runtime refused the call —
    /// NOT when nothing buzzed: a profile with no haptic output (hand
    /// tracking, Monado's simulated controllers) takes the call and does
    /// nothing, which is a supported controller rather than an error.
    virtual bool vrHaptic(int hand, float amplitude01, float seconds) = 0;
    /// THE CONTROLLER'S RAY, AS THE HOST COMPUTED IT (VrRayState) — pushed
    /// every frame while a gesture is live and pushed once with `visible` false
    /// when it is not. The engine only DRAWS it, into the two nodes
    /// `Scene::setVrRayNodes` named, inside the frame; the pick behind
    /// `hitPoint` is the document's and stays the host's business.
    ///
    /// Safe with no session and with no nodes registered (it is then a store).
    virtual void setVrRay(const VrRayState &ray) = 0;
    /// What the engine last stored (introspection, and what the suite asserts).
    virtual const VrRayState &vrRay() const = 0;

    /// RESOLVES ONE SCENE'S GRAPH WITHOUT DRAWING ANYTHING — transforms,
    /// skeletal animations, tag points, bounds and the light list, exactly the
    /// pass `renderOneFrame` runs for the scenes it draws.
    ///
    /// WHY THIS EXISTS (SPECS/THREADING_ADOPTION_SPEC.md P3). Bone transforms,
    /// world AABBs and derived transforms are resolved by the scene-graph
    /// update, which is part of a FRAME. Until P3 the frame updated every scene
    /// manager in the process, so a host that wanted a pose resolved could get
    /// one by calling `renderOneFrame()` with every view disabled — a frame
    /// that drew nothing and updated everything. That is no longer true: the
    /// frame now updates only the scenes an enabled View draws. Hosts that need
    /// a resolved graph WITHOUT pixels — reading a bone after setting a clip
    /// time is the real case — say so here instead.
    ///
    /// Strictly cheaper than the old trick (one scene, no render system work at
    /// all) and correct whether or not the scene's page is on screen.
    /// `clearFrameData` runs with it, so repeated calls do not accumulate the
    /// global light list.
    ///
    /// False = no such scene, or the backend refused; `lastError()` says which.
    virtual bool updateScene(Scene *scene) = 0;

    /// True while at least one View is enabled (View::setEnabled) — i.e. while
    /// renderOneFrame() has anything at all to draw.
    ///
    /// The host's render loop asks this BEFORE calling renderOneFrame, and skips
    /// the frame entirely when the answer is false (deep audit area 7 F8). A
    /// frame with nothing enabled is not free: it still walks every scene, runs
    /// the per-frame interlocks, submits a command buffer and takes a slot in
    /// the present queue — ~62 of them a second while the user sits on a page
    /// that shows no viewport at all. Asking is O(views) and allocates nothing.
    ///
    /// Only View::setEnabled moves this, so nothing else has to change to stay
    /// correct: the tick after a viewport is shown sees `true` and renders.

    /// Every live View, in creation order (the vector is cleared first).
    ///
    /// Hosts need this for the ONE thing hasEnabledViews() cannot express:
    /// temporarily quieting the on-screen views around an offscreen render.
    /// A thumbnail or screenshot readback calls renderOneFrame() twice, and
    /// renderOneFrame draws EVERY enabled View — so each readback also redraws
    /// the whole editor twice and burns two vsync presents on frames nobody
    /// asked for (fps audit F5; a thumbnail queue paced this way holds the
    /// editor at ~20 fps). Disabling the on-screen views for the duration is
    /// the whole fix, and it needs the list.
    ///
    /// The pointers are the Engine's and die with it — hold them for the
    /// duration of a call, never across one that could destroy a View.

    // ---- Texture streaming (SPECS/THREADING_ADOPTION_SPEC.md P2) -----------
    //
    // WHAT CHANGED, in one sentence: `loadTexture` used to block the calling
    // thread until that ONE texture was read, decoded and uploaded; now it only
    // SCHEDULES the load, and the wait happens ONCE, at the frame edge, inside
    // renderOneFrame(). N textures therefore decode concurrently instead of one
    // at a time, and the frame that draws them still sees every one of them
    // resident — which is what keeps the pixel suites byte-exact (decision
    // D-C(1); option (2), "do not wait for the on-screen view either", is a
    // visible-quality decision that was deliberately NOT taken here).
    //
    // A HOST NEEDS THESE THREE ONLY FOR ONE-SHOT RENDERS. Anything that draws
    // through the ordinary loop is already covered by renderOneFrame's own
    // wait. What is NOT covered is a caller that renders a fixed number of
    // frames and then reads the pixels back — a thumbnail, an asset snapshot, a
    // screenshot — because a texture whose load request arrives DURING that
    // frame is resident only for the next one. Upstream's own recipe for that
    // (OgreTextureGpuManager.h:849-868) is: wait, snapshot the request counter,
    // render, and if the counter moved, wait and render again.

    /// True when nothing is queued or in flight in the streaming worker(s).
    /// Cheap — one flag and a queue size behind a mutex.
    virtual bool texturesDoneStreaming() const = 0;

    /// Blocks until texturesDoneStreaming() is true, pumping the streaming
    /// worker's completion queue while it waits. Returns the milliseconds spent
    /// waiting (0.0 when there was nothing to wait for), which is the number the
    /// A/B harness reports and the only honest way to say what a "batched" open
    /// actually cost.
    ///
    /// NOT NEEDED before a normal frame — renderOneFrame does it. It is here for
    /// one-shot renders and for scripts that want a provably complete image.
    virtual double waitForTextureLoads() = 0;

    /// THE SAME WAIT, ONE STEP A CALL (WAIT-TEXTURE-LOADS-1): one pass of the bounded drain - the streaming
    /// worker's completions collected, the staging advanced on the drain's cadence - and NO wait. 0 = the queues
    /// are empty, 1 = still streaming (call again; a host waits BETWEEN the calls, so the render thread is never
    /// held by the wait), 2 = the no-progress budget expired (logged, textureWaitTimeouts counts it). The drain's
    /// budget and cadence are waitForTextureLoads' own: the same wait, its sleeps on the caller's side.
    virtual int pumpTextureLoads() = 0;

    /// A monotonic count of texture LOAD REQUESTS this process has made. Only
    /// differences mean anything: snapshot it, render, compare. It moving across
    /// a render is exactly the condition upstream's double-render guard tests.
    virtual unsigned long long textureLoadRequests() const = 0;

    /// How many threads the multiload pool has (0 = the feature is off and
    /// loading is the single background streaming thread). Set once at engine
    /// init from the machine's core count, overridable with JAH_TEXTURE_MULTILOAD
    /// for measurement — see the A/B protocol in THREADING_ADOPTION_SPEC G2-c.
    unsigned textureMultiLoadThreads() const { return mHostMultiLoadThreads; }   ///< fixed at creation (U3 stage 2)

    // ---- The texture wait's watchdog (defect 2026-09-08) ------------------
    //
    // THE CONTRACT OF THE WAIT, stated where hosts can read it: waiting for
    // texture streaming CANNOT block the caller indefinitely. The backend's own
    // `waitForStreamingCompletion` can and did — a load request that no worker
    // will ever complete parked a UI thread for twelve minutes — so both wait
    // paths here (`waitForTextureLoads` and the one at the head of
    // `renderOneFrame`) run a bounded drain instead: they keep draining while
    // the pending set SHRINKS, and give up when it has not moved for
    // `textureWaitBudgetMs`. Giving up is loud (the pending textures are logged
    // by name) and it is remembered — a host or a suite can assert on it.
    //
    // A HEALTHY RUN NEVER TRIPS THIS. The budget is a no-progress budget, so a
    // slow disk or a hundred-texture scene extends it indefinitely; only a
    // stalled queue expires it.

    /// How many times a bounded wait gave up. MUST be 0 in a healthy process:
    /// any non-zero value means textures were left unfinished and at least one
    /// frame was drawn without them.
    virtual unsigned textureWaitTimeouts() const = 0;

    /// HOW MANY TIMES THE DRAIN ADVANCED THE RENDERER'S RESOURCE BOOKKEEPING
    /// (lane ENGINE-SMALL-A / DRAIN-1, audit ON-17). Monotonic, never reset.
    ///
    /// The drain polls the texture manager every millisecond and, on a cadence
    /// of one frame's worth of time, calls `VaoManager::_update()` — which
    /// retires staging buffers, semaphores and delayed blocks, and whose
    /// COMMIT is a pair: a bare `_update` outside a frame commits at the top of
    /// the call and only when the previous one left the fence unflushed (the
    /// pin's issue #433), so the first advance of a drain ARMS and the second —
    /// one cadence later — commits and advances the frame index. It used to be
    /// called on EVERY poll, which is an empty command buffer plus a fence per
    /// millisecond of waiting (up to ~1,000/s while a scene loads). Only
    /// differences mean anything; it is here so a suite can assert the cadence
    /// rather than trusting it.
    virtual unsigned long long textureWaitAdvances() const = 0;

    /// The longest single bounded wait this process has performed, in ms.
    /// A timing observation, not a budget — useful for a suite that wants to
    /// say "the import path never blocked the UI for more than N ms".
    virtual double textureWaitWorstMs() const = 0;

    /// The resolved no-progress budget (ms). Set once at engine init from
    /// JAH_TEXTURE_WAIT_MS, default 8000. 0 means the wait is disabled
    /// entirely, which is a measurement mode and not a supported one.
    unsigned textureWaitBudgetMs() const { return mHostTextureWaitBudgetMs; }   ///< fixed at creation (U3 stage 2)

    /// Rows in the backend's texture METADATA cache (P2 item 6): resolution,
    /// format, mipmaps and pool per texture path, remembered across launches so
    /// the main thread can reserve the right pool slice before the worker has
    /// decoded anything. Derived data with the same delete-and-rebuild contract
    /// as the shader cache, in the same directory. Not free to ask — the backend
    /// exposes no size() and this exports the map to count it.
    virtual unsigned textureMetadataCacheEntries() const = 0;

    /// Rows in OUR channel sidecar (P2 item 7, decision D-D(b)): path ->
    /// {numComponents, compressed}, remembered so that asking "is this file
    /// single-channel?" — which used to mean fully decoding every image on the
    /// calling thread and throwing the result away — costs a map lookup. Free to
    /// ask: it is a container size.
    virtual unsigned textureChannelCacheEntries() const = 0;

    /// Serializes the texture cache (metadata + the channel sidecar) now and
    /// hands the file write to the shader cache's writer thread —
    /// flushShaderCache() waits for it. Called on clean shutdown beside
    /// saveShaderCache(); a no-op when the cache is off or nothing changed.
    virtual bool saveTextureCache() = 0;

    // ---- Presentation pacing (fps audit F1) --------------------------------
    /// Vertical sync for every ON-SCREEN View, now and for every window created
    /// afterwards (a window rebuilt by an MSAA change or a resize keeps it).
    /// Offscreen Views never present and are unaffected.
    ///
    /// ON (the default, EngineConfig::vsync) the backend presents in a
    /// vsync-respecting mode and the swapchain acquire BLOCKS until the display
    /// releases an image — which, combined with a host loop that ticks on a
    /// timer, is why the frame rate steps to refresh/n rather than sliding.
    /// OFF asks for an immediate (tearing) present mode: frames go out as fast
    /// as the loop produces them, which is what "unlimited" means and the only
    /// honest way to see what the renderer can actually do.
    ///
    /// NOT FREE TO TOGGLE: each on-screen View's swapchain is destroyed and
    /// rebuilt, exactly as a resize does. Call it on a user's change of mind,
    /// never per frame. A no-op when the value is unchanged.
    virtual void setVsync(bool) = 0;
    bool vsync() const { return mHostVsync; }   ///< as the host last set it (U3 stage 2)

    // ---- The hardware ray-query tier (PHOTON_SPEC §7 R1) -------------------
    /// rayQueryAvailable() (above) is the DEVICE's answer, once and for all: were the extensions and features
    /// enabled at vkCreateDevice? False on macOS, on a pre-RTX GPU, on
    /// lavapipe builds without ray query, and in a headless (NULL render
    /// system) engine.
    ///
    /// ASK IT AFTER THE FIRST VIEW EXISTS. Ogre creates the VkDevice with the
    /// first render target, not with Root — the same startup-order law that
    /// makes a render window a prerequisite for registerHlms() and
    /// createSceneManager() — so between Engine::create() and the first
    /// createView()/createOffscreenView() there is no device to ask and this
    /// reads false on hardware that has rays.

    // ---- Simulation clock (PARTICLES_FX2_SPEC.md; ENGINEERING_DEBT_SPEC A4.2; ONE-FRAME-1) ----
    // The engine advances its own simulations inside renderOneFrame — each scene's particle systems, the HDR meter
    // and the looks of every view showing it, its cloud clock, its interpolation — by time it never measures itself:
    // THE DOCUMENT'S CLOCK IS THE ONLY CLOCK, and it is PER SCENE (documents are plural). A scene's mirror stamps its
    // part with the document's lifetime step serial (FrameInputScene::stepSerial), and a frame advances the scene by
    // the steps that serial moved since the last — once, and 0 for a frame nobody stepped it. There is no wall-clock
    // mode and no host-written delta.

    /// Shadow filter quality for EVERY shadowed light in EVERY scene — the
    /// backend's PBR pipeline has one global filter, not a per-light one
    /// (Hard = PCF 2x2, Soft = PCF 4x4, VerySoft = PCF 6x6). Callers with
    /// per-light document settings push the strongest requested quality.
    /// Cheap: takes effect next frame, no material rebuild. Default: Soft.
    virtual void setShadowFilter(ShadowFilter) = 0;
    ShadowFilter shadowFilter() const { return mHostShadowFilter; }   ///< as the host last set it (U3 stage 2)

    /// Shadow-map resolution for EVERY shadowed light in EVERY scene — global,
    /// like the filter: the backend renders all shadow maps into one fixed atlas
    /// (PSSM splits + two focused maps) whose sizes derive from this base value
    /// (split 0 and the focused maps at `pixels`, further splits at half).
    /// Callers with per-light document settings push the LARGEST requested size.
    /// NOT cheap: changing it tears down and rebuilds the shadow node and every
    /// workspace that references it — call on change only, never per frame.
    /// Clamped to [256, 8192]. Default: 2048.
    virtual void setShadowResolution(unsigned pixels) = 0;
    unsigned shadowResolution() const { return mHostShadowResolution; }   ///< the atlas the host's last setting built (U3 stage 2)

    /// HOW MANY POINT/SPOT LIGHTS MAY HAVE A SHADOW MAP AT ONCE
    /// (SPECS/SHADOW_TOOLING_SPEC.md §4.1). The atlas holds one PSSM block for
    /// the closest directional light plus N focused maps, and Ogre fills those
    /// N slots with the casters closest to the camera and silently drops the
    /// rest — so before this existed, a scene with three shadow-casting lamps
    /// had one lamp with no shadow, and WHICH lamp changed as the camera moved.
    ///
    /// This is a CEILING, not an allocation: the engine derives the count from
    /// the scenes it draws, steps it {2, 4, 8, 16} and only grows (VRAM is
    /// returned when the process ends, and a rebuild costs every workspace that
    /// names the shadow node). Empty maps cost no shader permutation — Ogre
    /// counts ACTIVE casters — so head-room is free until a light fills it.
    ///
    /// Clamped to [2, 16], and clamped again by the resolution: 16 maps at a
    /// 4096 base do not fit inside the 16384 texture limit. `shadowStatus()`
    /// reports what survived both clamps. Default 8.
    virtual void setShadowMapBudget(unsigned maps) = 0;

    /// WHAT THE SHADOW ATLAS ACTUALLY IS — its layout, which light holds which map, which shadow-casting lights got
    /// none — is PublishedEngineFrame::shadow, every frame; ITS PASS COUNTERS ARE BY SUBSCRIPTION (ENGINE-UPGRADE-U3
    /// stage 3, decision 17): measured for the next `frames` frames (a callback per compositor pass) and for exactly
    /// that span; 0 ends it now. A reader that keeps reading renews it — the
    /// World panel while it refreshes, world.shadowStatus at each call. The first frame of a span reports
    /// countersMeasured = false (nothing was armed before it); `live == false` on a headless engine.
    virtual void publishShadowStatus(unsigned frames) = 0;

    /// Re-render EVERY cached point/spot shadow map in every scene, once, on
    /// the next frame — the "I do not know what changed" button, and the shadow
    /// twin of refreshGi(). The engine re-renders a lamp's map by itself when
    /// the lamp moves or changes reach, and when a caster inside its reach
    /// moves, appears, disappears or changes shape (ENGINE_CACHE_POLICY_SPEC
    /// P3); this is for what it cannot see. Returns false when there is
    /// nothing to refresh.
    virtual bool refreshShadows() = 0;

    /// Shadow-caster geometry optimization — see EngineConfig::optimizeShadowMeshes.
    /// PROCESS-WIDE and consumed when a mesh is BUILT: changing it re-decides the
    /// question for meshes created afterwards and leaves existing ones alone.
    /// That is why it is an application preference, not a per-scene setting.
    virtual void setShadowMeshOptimization(bool on) = 0;
    bool shadowMeshOptimization() const { return mHostShadowMeshOptimization; }   ///< as the host last set it (U3 stage 2)

    // ---- Persistent shader cache (SHADER_CACHE_SPEC.md) ----
    // Three layers behind one fingerprinted container: the Vulkan pipeline
    // cache (driver ISA), the microcode cache (SPIR-V), and the Hlms disk cache
    // (preprocessed shader source). All of it is DERIVED DATA: on any doubt the
    // backend deletes the directory and starts cold rather than feed a
    // half-written blob to a driver.
    //
    // The cache is loaded once, inside the first createView() — nothing here
    // needs calling to make it work. These verbs exist so the application can
    // SHOW what it did and let a user throw it away.

    /// What is on disk and what happened this run. Cheap enough to call from a
    /// settings page; it stats a handful of files.
    virtual ShaderCacheStats shaderCacheStats() const = 0;
    /// THE COMPILE REPORT (Shaders.h CompileReport): every compile of this process with its driver ms, outcome,
    /// layer and reason, the exact totals, and each cache layer's read at boot. Any thread; it copies a bounded store.
    virtual CompileReport compileReport() const = 0;

    // ---- The engine's own log, forwarded (SESSION_LOG_SPEC fork F3-B) ----
    //
    // Ogre writes thousands of LML_NORMAL lines per boot into its OWN
    // per-session file, and folding all of that into the application's session
    // log would destroy exactly the signal-to-noise the log exists for. What
    // the application DOES want is the criticals — the ~55 in OgreMain and the
    // 15 in the Vulkan render system, which include every Vulkan validation
    // error — where a human will actually see them.
    //
    // THREE RULES the sink must obey, all of them properties of Ogre's Log:
    //   1. It is called UNDER Ogre's log mutex, from whatever thread logged
    //      (including the background streaming and texture threads). It must be
    //      thread-safe.
    //   2. It must NEVER call back into Ogre. That is a deadlock, not a risk.
    //   3. It must not block: a slow sink slows every log line in the process.
    //
    // `level` is 0 for ordinary messages and 1 for LML_CRITICAL. Ogre's own
    // file and console output are untouched — the listener never sets
    // skipThisMessage.
    using LogSink = EngineLogSink;
    virtual void setLogSink(LogSink sink) = 0;

    /// Which GPU, which driver, which API version — filled once the render
    /// system has a device. Empty strings before that, and under the NULL
    /// render system everything but `renderSystem` is legitimately empty.
    /// THE BACKEND'S ONE-TIME PREPARATION, on demand: the render target a device and a scene manager cannot exist
    /// without (a headless engine's own 1x1 window; a rendering one's surfaceless window when no View exists yet) and
    /// the Hlms/resource registration. createScene does it itself; a host that needs the device's answers before its
    /// first View (EngineHost's device block: deviceInfo, the media backend named from the adapter) asks for it.
    /// Idempotent; false (lastError) when the backend cannot prepare.
    virtual bool prepareDevice() = 0;

    /// WHAT THE RENDERER MEASURED (STATS_OVERLAY_SPEC.md §4) is PublishedEngineFrame::render, every frame; ITS
    /// GEOMETRY COUNTING IS BY SUBSCRIPTION (ENGINE-UPGRADE-U3 stage 3, decision 17): the backend's integer add per
    /// draw call (OFF by default) runs for the next `frames` frames and for exactly that span — or while the HUD's
    /// stats overlay shows or a capture runs; 0 ends it now. The first frame of a span reports metricsRecording =
    /// false with zeroed counters; every frame after it the real numbers. Nothing that never asks pays.
    virtual void publishRenderStats(unsigned frames) = 0;

    /// What the renderer is HOLDING (see ObjectCounts). The companion to
    /// renderStats: that one answers "what did the frame cost", this one
    /// answers "what is alive", which is the question a slow leak makes
    /// people ask an hour too late.
    ///
    /// Not lazy and not measured — every field is a container size() plus one
    /// walk of the (tiny) view and scene vectors, so it is safe to call every
    /// frame and costs nothing when nobody does.
    ///
    /// Returns false only when there is no backend to ask; `out` is then left
    /// default-constructed.
    virtual bool objectCounts(ObjectCounts &out) const = 0;

    /// WHAT THE ENGINE IS THREADING (see EngineThreading;
    /// SPECS/THREADING_ADOPTION_SPEC.md P1). Reads the backend's own capability
    /// answer and the live per-scene worker counts — no measurement, no state.
    ///
    /// The reason this is a verb rather than a build-time constant: the
    /// multithreaded-shader-compilation flag lives in the ENGINE INSTALL, not
    /// in Studio, so the only honest way to know whether this binary is talking
    /// to a mode-2 engine is to ask the render system at run time. A tree that
    /// forgot to re-run `irisgl/scripts/build-ogre.sh` reports false here and
    /// nowhere else.
    ///
    /// Returns false only when there is no backend to ask.
    virtual bool threading(EngineThreading &out) const = 0;

    /// The renderer's memory pools right now (MemoryStats says what each row
    /// is and who owns it). Cheap: reads the pool tables, renders nothing.
    virtual bool memoryStats(MemoryStats &out) const = 0;
    /// Every texture the renderer's texture manager knows, one entry each,
    /// UNSORTED (the host orders). The attribution behind
    /// MemoryStats::gpuPoolCapacityBytes on Vulkan, where textures share the
    /// pools: a default scene boots at ~3.2 GB of pool capacity and this is
    /// how to see what (shadow atlases, GI volumes, the samples' images).
    /// Cheap: walks the entry table, renders nothing. False only without a
    /// backend.
    virtual bool textureMemory(std::vector<TextureMemoryEntry> &out) const = 0;
    /// RECLAIM (riders lane R4): shrinks every scene manager's SIMD pools to
    /// what is live (SceneManager::shrinkToFitMemoryPools — the pools never
    /// shrink by themselves, they hold the high-water mark of nodes ever
    /// alive). The right moments are after a large REMOVAL — a project close,
    /// an undone import — never after growth, which it cannot help. Safe
    /// between frames; slots are relocated through Ogre's rebase listener, and
    /// no host holds a slot index. The GPU pools need no call: the Vulkan
    /// VaoManager frees a pool that emptied by itself (see MemoryStats).
    /// `before`/`after` are filled when given, so a caller can log the delta.
    virtual bool reclaimMemory(MemoryStats *before = nullptr, MemoryStats *after = nullptr) = 0;
    // ---- THE RENDER-LOOP MONITOR (SPECS/RENDER_LOOP_MONITOR_SPEC.md) ----
    //
    // A DATA COLLECTOR for the lead's engine reviews, and nothing else: it
    // records what each frame did and WHY, judges none of it, and never draws.
    // It replaced an opt-in pass profiler that is GONE from this boundary
    // (`EngineConfig::profile`, `setProfiling`/`profiling` and the Studio
    // `app.profiling` verb were all deleted with it): it measured one number
    // per profiling id, mis-nested every scene pass that owned a shadow node
    // (a single start time, overwritten by each nested pass) and logged every
    // C++-built shadow pass as "(unnamed pass)".
    //
    // OFF BY DEFAULT AND FREE WHEN OFF. At `MonitorLevel::Off` nothing is
    // attached to any workspace, no clock is read, the ring is freed and no GPU
    // query pool exists. `monitorStatus()` reports each of those four so a test
    // can assert it rather than trust it.
    //
    // FORWARD ONLY. Turning the monitor on starts recording from that frame;
    // there is no background history, by the owner's decision.

    /// Switch the monitor on (Review) or off. Attaches/detaches every listener
    /// on every live workspace — the view's, each planar mirror's and each
    /// reflection probe's — and allocates/frees the frame ring. Idempotent.
    /// Listeners ride the workspace seams, so they survive an atlas rebuild, a
    /// GI rebuild and a workspace recreation.
    virtual void setFrameMonitor(MonitorLevel level) = 0;

    // ---- THE ARM REGISTRY (lane TEST-1; Monitor.h ArmInfo) -------------------
    /// Sets a measurement arm by name. The value is LATCHED at the start of the
    /// next frame (a frame never reads two values of one arm). False, with
    /// lastError(), for a name the registry does not hold or a value outside the
    /// arm's range — nothing changes then.
    virtual bool setArm(const std::string &name, double value) = 0;
    /// Every registered arm: its name, the value the current frame reads, its
    /// default, its range and what it changes.
    virtual std::vector<ArmInfo> arms() const = 0;

    // ---- THE VALIDATION LAYER'S PROOF (TESTING-CLEANUP-2 H4; Monitor.h ValidationStatus) ----
    /// Read now: was the Khronos validation layer asked for, is it live on this engine's
    /// device, and which layer libraries did the loader load. Every row that runs under the
    /// layer asserts `requested && active` — a layered row whose layer never loaded is
    /// otherwise indistinguishable from a clean one.
    virtual ValidationStatus validation() const = 0;
    // What the monitor is doing, including the four zero-cost assertions and
    // the state of both GPU-timing off-switches.
    // -> Engine::published().monitor (U3 stage 2b).

    /// THE MONITOR'S DOOR (FRAME-MONITOR-DOOR-1): POPS every finished record
    /// into `out` (appending, oldest first) and returns how many moved — 0 when
    /// none is queued. A POP, NEVER A REQUEST: it touches only the engine's
    /// hand-back queue, under its lock, and never waits on a frame, so it is
    /// safe on a per-tick path in free-running (a request there waits for the
    /// frame in flight while the next one pushes the next record — the measured
    /// drain livelock). The host's call (any thread; Studio pops on the UI
    /// thread). The queue holds the ring's size; a host that does not pop
    /// loses the OLDEST, counted by `MonitorStatus::framesDropped`.
    ///
    /// TWO THINGS TO KNOW, both consequences of GPU timing:
    ///  * A frame is not published the instant it ends. GPU samples come back
    ///    when the GPU has finished the frame (at most Ogre's frames in flight
    ///    + 1 later), so a record waits for them; pop across frames, never
    ///    "render one frame, expect one record".
    ///  * STOPPING the monitor flushes everything still waiting into the queue,
    ///    and the NEXT pop returns it even though the monitor is off. That makes
    ///    the natural host order — stop the capture, then pop — lossless. The
    ///    pop after that returns 0; the storage goes with the pop.
    virtual unsigned popMonitorRecords(std::vector<MonitorRecord> &out) = 0;
    /// THE MONITOR'S TEE (PHOTON-2 F7): a SECOND READER of the finished records that never competes with the host's
    /// pop. `openMonitorTee` returns a tee id (never 0); from then every record the engine hands back is ALSO copied
    /// into the tee's own queue (bounded like the host's: a tee that is not popped loses its oldest), and
    /// `popMonitorTee` pops that queue alone — the host's queue, and so Studio's frame-monitor recording, is
    /// untouched. A measuring instrument (the stillness door, Stillness.h) reads its frames through a tee while the
    /// host records. Any thread, never waits on a frame (the host queue's lock); `closeMonitorTee` drops the queue.
    virtual unsigned openMonitorTee() = 0;
    virtual unsigned popMonitorTee(unsigned tee, std::vector<MonitorRecord> &out) = 0;
    virtual void closeMonitorTee(unsigned tee) = 0;
    /// The same for discrete events (GI rebuilds, atlas changes, compiles,
    /// texture loads, VRAM flushes, device-lost, and the host's own); the
    /// queue holds kEventCapacity and a full one drops the NEW event, counted
    /// by `MonitorStatus::eventsDropped`.
    virtual unsigned popMonitorEvents(std::vector<MonitorEvent> &out) = 0;
    /// THE HOST'S HOOK. Page switches, UI-thread gaps, script marks, toast
    /// lifetimes — anything the host knows and the engine cannot. Ignored when
    /// the monitor is off, so a caller never has to check first. `frame` and
    /// `startMs` are filled in by the engine when left at 0.
    virtual void noteMonitorEvent(const MonitorEvent &event) = 0;
    /// A host stage (tick, mirror sub-stages, UI gap) folded into the NEXT
    /// frame record's stage list, so `frames.jsonl` carries one stage tree per
    /// frame. Ignored when the monitor is off.
    virtual void noteHostStage(const std::string &name, float ms) = 0;
    // (Why the next frame renders is FrameInput::cause: the driver's tick, a
    // script's `editor.frame`, an offscreen readback, the Player. Drained
    // by the next renderOneFrame and reset to Driver.)

    // ---- streaming a world in (SPECS/OPEN_COVER_SPEC.md §2.1) -------------
    /// WHAT THE NEXT FRAMES MAY PUT OFF (`FramePace`; ENGINE-UPGRADE-U3 stage 2 read F3 — a DRIVER property, not a
    /// record field, like setDisplayPeriod): in force for every frame until set again. The render driver raises
    /// `Streaming` for its own frame of an arriving world and lowers it right after; every other frame (a scripted
    /// one, a cover's inline present, a readback) renders `Complete`, as a host that sets nothing always did.
    virtual void setFramePace(FramePace pace) = 0;

    // ---- THE REQUEST DOOR (ENGINE-UPGRADE-U3 stage 3, decisions 14 / 17) ---------------------------------------------
    /// A QUESTION THAT WALKS OGRE OR THE GPU IS ASKED, NEVER READ: `question` runs ON THE ENGINE'S SIDE — where the
    /// counted getters it calls (objectLods, dumpMaterial, itemCount, bone matrices and poses, clip weights, texture
    /// mips, GPU-scene entries, node world poses, memoryStats, textureMemory, objectCounts, threading, fillCullView,
    /// hzbStatus, measuredExposureScale, shaderCacheStats, validation, the texture streaming counters) are the
    /// engine's own reads — and `done` runs once it has answered. Served INLINE today (one thread: the question runs
    /// now, then `done`); stage 4 serves it on the render thread between frames and delivers `done` on the host's.
    /// A getter of that list called outside a request is a synchronous read (host.sync_getters counts it).
    virtual void request(std::function<void(Engine &)> question, std::function<void()> done = {}) = 0;
    // Does any scene feeding an enabled view still owe first-time work that a
    // `Streaming` frame would take a step of? The host reads it to decide how
    // long to keep asking (and, in phase 2b, to draw the indicator).
    // -> Engine::published().paceOwesWork (U3 stage 2b).
    // WHAT THE WORLD STILL OWES (the loading indicator, §2.1 / §3) is PublishedEngineFrame::streaming.

    /// THE ENGINE, AT ONE INSTANT (§4.8) — every GI parameter and what it
    /// resolved to, the probe grid, the shadow setup with per-light cache
    /// state, the light list, the object/VRAM/Hlms census, the texture
    /// streaming queue and THE COMPOSITOR GRAPH (every live workspace, its
    /// nodes and passes, and which scene each renders).
    ///
    /// `scene` null = the scene of the first enabled on-screen view. Works with
    /// the monitor off (it renders nothing and allocates nothing persistent) —
    /// the host takes one at the start of a capture and one at the end.
    ///
    /// ASKED, NEVER CALLED (FRAME-MONITOR-DOOR-1 stage 3): it walks Ogre — the
    /// views, the scenes, the texture census, the compositor graph — so a host
    /// takes it inside ONE `Engine::request` (between two frames on the render
    /// thread); a direct call from the host trips the affinity assert under
    /// JAH_DEBUG. Once per capture at each end, never on a per-tick path.
    /// `frame` is the engine's frame counter when the request ran: the last
    /// frame that CLOSED before it, numbered as MonitorRecord::frame — and every
    /// field is read live, that frame's close included (it is not the published
    /// snapshot, whose close-side fields are one frame behind in free-running).
    virtual bool captureSnapshot(EngineSnapshot &out, const std::string &label,
                                 Scene *scene = nullptr) const = 0;

    // ---- PHOTON SHARED INFRASTRUCTURE (SPECS/NANITE_SPEC.md §4.2-§4.3) ----

    /// ATOM P3: RUNS THE GENERIC CULL over a scene's GPU table and reports what
    /// the GPU decided (`GpuCullRequest` / `GpuCullResult` carry the contract).
    ///
    /// `view` supplies the depth pyramid when the request asks for one, and the
    /// pyramid it binds is THE ONE THAT IS THERE — which, called before a frame,
    /// is the PREVIOUS frame's (the seed rewrites mip 0 in the frame's own
    /// compositor graph, so until it runs the texture still holds the last
    /// completed frame's pyramid). That ordering IS the design's
    /// previous-frame contract; the request's `viewProj` must be the matrix that
    /// pyramid was built with.
    ///
    /// `readBack` fills the result's vectors, which flushes the command buffer
    /// and stalls on the copies: a suite and a spike path, never a frame.
    ///
    /// False means no compute (`out.supported` false) or a failure whose reason
    /// is in `takeLastError()`. It allocates its result buffers once per scene
    /// and grows them with the table, never per call.
    virtual bool gpuCull(Scene *scene, View *view, const GpuCullRequest &request,
                         bool readBack, GpuCullResult &out) = 0;

    /// FILLS THE VIEW HALF OF A CULL REQUEST from a view's live camera: the
    /// row-major view-projection, the six frustum planes, the eye, the two terms
    /// of the quality currency (proj[1][1] and the target height) and the depth
    /// pyramid's level count when the view builds one. The consumer sets the
    /// predicates, the tolerance and the mode; everything here is a CONVENTION —
    /// which projection carries the depth buffer's own z range, which sign a
    /// plane's normal has, which way a Vulkan viewport's height points — and a
    /// host has no business re-deriving any of it. False when the view has no
    /// camera or no viewport yet.
    virtual bool fillCullView(View *view, GpuCullRequest &out) const = 0;

    /// What pyramid `view` is building, if any (HzbStatus). Cheap: reads the
    /// live texture's shape, renders nothing. False when the view has none.
    virtual bool hzbStatus(View *view, HzbStatus &out) const = 0;

    /// Reads one mip level of `view`'s pyramid back to the CPU, row-major, one
    /// float per texel (the raw depth value in the engine's own convention —
    /// see HzbStatus::reverseDepth). A MEASUREMENT: it flushes the command
    /// buffer and stalls on the copy, so it belongs in a suite or a spike, never
    /// in a frame. False when there is no pyramid or no such level.
    virtual bool readHzbLevel(View *view, unsigned level, std::vector<float> &out,
                              unsigned &width, unsigned &height) = 0;

    /// Reads `view`'s VISIBILITY-BUFFER ID IMAGE back (ATOM-OCCLUSION-1): two words a
    /// pixel, row-major — the id pass's x (slot | the cluster's depth << 24) and y
    /// (cluster << 8 | triangle); where it drew nothing x = 0xFFFFFFFF (AtomId::kEmpty)
    /// and y = 0 (so coverage is read from x: a y of 0 is also cluster 0's triangle 0). A MEASUREMENT (a
    /// flush and a stall, like readHzbLevel): the occlusion's pixel-exact proofs compare
    /// it with the door open and shut. False when the view's chain carries no id pass.
    virtual bool readAtomIds(View *view, std::vector<uint32_t> &words, unsigned &width, unsigned &height) = 0;

    /// Serializes the cache now and writes it OFF THE CALLING THREAD. Called on
    /// clean shutdown and once a compile burst has settled; safe (and a no-op)
    /// when the cache is disabled or nothing is dirty.
    ///
    /// WHAT "NOW" MEANS (FSYNC-1). Serializing is the engine's half and happens
    /// before this returns — it reads Ogre's caches, so it can happen nowhere
    /// else. The FILE half (about a megabyte, an `fsync` and an atomic rename)
    /// is handed to the engine's writer thread, because that fsync waits behind
    /// every other dirty page the filesystem is holding: 17 ms on an idle disk,
    /// 403 ms measured with a stream of writeback in front of it — on the UI
    /// thread, in the middle of an archive the user was watching.
    ///
    /// True therefore means "serialized and handed over", not "on the disk".
    /// flushShaderCache() is how a caller that needs the second thing waits for
    /// it; the engine's own destructor waits too, so a clean quit never loses a
    /// save. False means nothing was handed over (disabled, nothing dirty, or
    /// the serialization failed) — the previous cache, if any, is untouched.
    virtual bool saveShaderCache() = 0;
    /// Waits up to `budgetMs` for the write saveShaderCache() handed off. True
    /// when the writer is idle (nothing in flight, or it finished); false on
    /// timeout, with the write still running. A no-op when nothing is in
    /// flight.
    virtual bool flushShaderCache(unsigned budgetMs) = 0;
    /// Deletes every cached file. The next launch is cold. Always safe: the
    /// running process keeps its in-memory shaders.
    virtual bool clearShaderCache() = 0;
    /// THE BACKGROUND COMPILE SERVICE (ASYNC-SHADERS-1): see AsyncShaderStats and
    /// View::setAsyncShaders. `setAsyncShaderThreads(0)` stops it (everything pending is
    /// dropped and rebuilt by whoever needs it next); the engine starts it with
    /// EngineConfig::asyncShaderThreads.
    virtual void setAsyncShaderThreads(unsigned threads) = 0;
    /// While on, an asynchronous view's waiting objects request only the PLACEHOLDER for
    /// the pass they are drawn in, never their own permutation (the startup gate's tier
    /// sweep: every pass's placeholders built, nobody's material paid for in every pass).
    virtual void setAsyncShaderPlaceholdersOnly(bool on) = 0;
    // -> Engine::published().shaders (U3 stage 2b).
    /// Blocks until nothing is pending, publishing as jobs land. For tests and for a
    /// caller that must hand over a finished picture; never on an interactive path.
    virtual void waitForAsyncShaders() = 0;
    /// THE RAY PIPELINES, STARTED NOW (COLD-BOOT-1 stage 4): every ray-tier pipeline the editor's frames can need is
    /// handed to its build worker at once, the reflection's first - its cold driver compile is two thirds of a first
    /// launch (spikes/cold-boot-1/S1b: reflect 50.5 s, reflect-compact 49.9 s). Nothing waits: each build counts in
    /// published().shaders.pending until it is joined, and a frame of an asynchronous scene takes its own "not this
    /// frame" path meanwhile. The startup gate calls it at its first frame. A no-op without the ray tier (no ray query,
    /// headless).
    virtual void prepareRayPipelines() = 0;

    /// The startup progress counter's source: shaders compiled so far, shaders
    /// served from the cache so far, and how many the last saved run needed in
    /// total (0 = never saved, so no denominator exists yet). Two atomic reads;
    /// no disk, safe to poll on a timer.
    virtual void shaderBuildProgress(unsigned &compiled, unsigned &fromCache,
                                     unsigned &expected) const = 0;

    /// Reason for the most recent failing CALL; empty if none.
    ///
    /// A FRAME'S FAILURE IS NOT HERE (ENGINE-UPGRADE-U3 F3, stage 1): whatever renderOneFrame's frame — its drain, its
    /// work, its close (a device loss, an out-of-memory, an injected fault) — fails at is the frame's error, published
    /// in published().frameError / frameErrors; the sink holds what it held before the frame, untouched by it.
    ///
    /// NOTE this is a PEEK: the sink is never cleared on success, so a stale
    /// reason outlives the call that set it. Callers that check a specific
    /// verb's return value read this immediately and are fine; anything that
    /// POLLS must use takeLastError() instead, or it cannot tell a fresh
    /// failure from one that happened at startup.
    virtual const std::string &lastError() const = 0;

    /// Reason for the most recent failure, AND clears the sink — so the next
    /// call reports only what has failed since. Empty when nothing has.
    ///
    /// This exists because the backend swallows failures by design: every
    /// backend virtual is wrapped in a try/catch that records the reason here
    /// and returns a refusal value, and most callers (SceneMirror above all)
    /// ignore that value. Nothing ever read the sink, so ~86 catch sites had no
    /// reader at all — a mesh with no tangents, a texture that will not decode,
    /// a full decal atlas all produced a wrong picture and ZERO log lines.
    /// Draining this once a frame is what turns them back into diagnostics
    /// (src/services/engineerrorpump.h).
    ///
    /// There is ONE sink per process: every Scene and View holds a reference to
    /// the Engine's string, so this drains all of them.
    virtual std::string takeLastError() = 0;

    /// THE ONE VOXEL READER'S PARITY HARNESS (PHOTON-READER-1). Marches `cones`
    /// through `scene`'s bound cascade chain TWICE - in a FRAGMENT shader and in
    /// a COMPUTE job, both built from the one reader's source files
    /// (jah_voxel_{sample,march,parity}.glsl) - and returns both answers. The
    /// pixel shader's cones are a fragment stage and the irradiance field's
    /// probe rays a compute stage; identical answers here are what "the field
    /// and the cones read one radiance field the same way" means at the bit
    /// level. At most 64 cones and the chain's first four cascades.
    ///
    /// A MEASUREMENT: it renders a quad, dispatches a job, flushes the command
    /// buffer and stalls on both readbacks - a suite, never a frame. False when
    /// the scene has no voxel lighting bound or the harness media is missing
    /// (the reason in takeLastError()).
    virtual bool voxelReaderParity(Scene *scene, const std::vector<VoxelReaderCone> &cones,
                                   std::vector<VoxelReaderAnswer> &fragment,
                                   std::vector<VoxelReaderAnswer> &compute) = 0;

    /// THE RAY JOB'S CARD READ, ASKED DIRECTLY (PHOTON-CARDS-2,
    /// gi.card_read_parity). The reflection trace reads a hit's radiance from
    /// the surface cache first (rayquery/include/jah_rq_card.glsl); this runs
    /// that same read, through the same bindings, in a test-only compute job at
    /// each query's point, facing and instance, and returns the card and atlas
    /// texel it picked — which a suite holds against `Scene::readCardAt`, the
    /// CPU reference. A MEASUREMENT (flush, dispatch, stall) — a suite, never a
    /// frame. False without a ray-query device or a built surface cache (the
    /// reason in takeLastError()).
    virtual bool cardReadParity(Scene *scene, const std::vector<CardReadQuery> &queries,
                                std::vector<CardReadPick> &out) = 0;

    /// A SHIPPED SHADER FUNCTION'S LAW, ASKED DIRECTLY (BISTRO-REST-1): GiLaw::Share the hit read's bounce share
    /// (rayquery/include/jah_rq_hit.glsl jahVoxelRadiance) over a fixture store (rq_share_law.comp, gi.share_law);
    /// GiLaw::Card a card texel's stored terms, read and move (jah_card_view.glsl, rq_card_law.comp, gi.card_law);
    /// GiLaw::Lobe the coupled diffuse lobe as the ray jobs compile it (rq_lobe_law.comp, gi.lobe_parity) - each a
    /// test-only compute job. A MEASUREMENT (dispatch, stall) - a suite, never a frame. False without a ray-query device
    /// (the reason in takeLastError()).
    virtual bool giLaw(GiLaw law, const std::vector<GiLawQuestion> &questions, std::vector<GiLawAnswer> &out) = 0;

    /// THE BINDLESS LAW (PHOTON-S1 a, engine.bindless_nonuniform): ONE unsized, partially bound, variable-count binding
    /// of sampled R32_SFLOAT texture arrays read by a non-uniform index (rq_bindless_law.comp through the one bindless
    /// read, jah_bindless.glsl; a test-only job). Array k holds `arrayCodes[k]` in every texel of every slice; the set is
    /// allocated ONE entry past the arrays, never written (partially bound); lane i reads array (i mod arrays) and
    /// `laneCodes[i]` is the code it read, for `lanes` lanes. A MEASUREMENT (dispatch, stall) - a suite, never a frame.
    /// False without a ray-query device, with no array or more than 15, or with no lane (the reason in takeLastError()).
    virtual bool bindlessLaw(const std::vector<float> &arrayCodes, unsigned lanes, std::vector<float> &laneCodes) = 0;
protected:
    MonitorLevel        mHostMonitorLevel = MonitorLevel::Off;
    bool                mHostVrSessionLive = false;
    std::vector<View *> mHostViews;
    bool                mHostRecordsMode = false;   ///< EngineConfig::hostRecords (the snapshot backs the VR records)
    mutable std::mutex  mHostViewsLock;   ///< guards mHostViews: written on the render thread, read on the host's
    bool                mIdentityHeadless = false;
    unsigned long long  mSerial = 0;   ///< serial(): taken at create, never changed
    View               *mHostVrView = nullptr;
    DeviceInfo          mDeviceInfo;
    bool                mDeviceRayQuery = false;
    std::string         mDeviceRayQueryWhy = "no device yet";
    VrPolicy            mHostVrPolicy;
    bool                mHostVrBuilt = false;          ///< the engine has a Root AND was built with JAH_VR (set only under JAH_VR)
    View               *mHostVrMirrorView = nullptr;
    unsigned            mHostMultiLoadThreads = 0;
    unsigned            mHostTextureWaitBudgetMs = 8000u;
    bool                mHostVsync = true;
    ShadowFilter        mHostShadowFilter = ShadowFilter::Soft;
    unsigned            mHostShadowResolution = 2048;
    bool                mHostShadowMeshOptimization = true;
};

}}  // namespace jahshaka::engine
