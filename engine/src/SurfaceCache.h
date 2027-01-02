// SURFACE-CACHE phase 2 — THE CAPTURE COMPONENT (SURFACE-CACHE-1b, 2026-09-21).
//
// WHAT THIS IS. `jahshaka::engine::SurfaceCache` is an Ogre-Next COMPONENT in
// the shape `PhotonVoxelLighting`, `IrradianceField` and `ParallaxCorrectedCubemap` are
// built in (SPECS/SURFACE_CACHE_ASSESSMENT.md §6): a C++ class using only the
// public engine API — `TextureGpuManager::createTexture`, a
// `CompositorWorkspace` of its own, `Camera`s in the scene it serves — with its
// shader half as Hlms media under `media/Hlms/Jahshaka/`. It owns:
//
//   * THE ATLAS, from day one and for the life of the cache: five `Type2D`
//     layers at 2048 square, RESIDENT, never created or destroyed around a
//     capture (the 0071 lesson — residency churn on a large target is what cost
//     this engine an Xid).
//   * THE PAGE ALLOCATOR: a 128-texel page grid over the atlas. A card wider
//     than a page is SPLIT across several; a card smaller than a page is
//     SUB-ALLOCATED inside one, with the half-texel inset that keeps a filtered
//     fetch off its neighbour's texels (Lumen's rule).
//   * RESIDENCY BY THE READERS' DEMAND (PHOTON-7 stage 5, 5-2): a card is
//     resident because a ray's hit read it, and a face because a hit there
//     found no card; the least recently read card is evicted first when an
//     arrival needs its room (never by distance: the sphere is deleted).
//   * THE CAPTURE, in THE VIEW'S OWN SceneManager (below).
//   * INVALIDATION on the three signatures the voxel side already keeps — the
//     transform epoch, the material generation, the light write serial.
//   * A PER-FRAME TEXEL BUDGET with Lumen's priority, `lastRead - lastUpdated`.
//   * THE CARD RECT TABLE and its SSBO, indexed by the item slot the TLAS
//     already carries as `instanceCustomIndex` — the key the reflection
//     trace's card read (rq_reflect.comp, jah_rq_card.glsl) looks a hit up by.
//
// WHY THE CAPTURE IS IN THE REAL SCENE MANAGER, and it is the whole reason this
// lane exists rather than an extension of the spike's shape. SURFACE-CACHE-0
// captured through a SCRATCH SceneManager holding one Item, and measured two
// facts that condemn it:
//
//   1. `Root::renderOneFrame` walks EVERY REGISTERED SceneManager's
//      `updateSceneGraph()` before any workspace runs (OgreRoot.cpp:1104-1110),
//      so a live scratch manager costs a graph walk and its barrier every frame
//      for as long as it EXISTS, capturing or not. A thousand card sets would
//      be a thousand managers walked per frame.
//   2. A one-item scene can only ever SELF-shadow, and a card's shadow term is
//      occlusion by OTHER objects. The spike's cards read shadow = 1.0
//      everywhere: the prepass's constant branch, not a measurement.
//
// So the capture runs in the scene it is caching, and bounds its cull to one
// object the only way Ogre's ANY-BIT visibility test allows — an INCLUDE
// channel: `kCardSubjectBit` is granted to the subject Item for the duration of
// its own capture passes and to nothing else, and the capture pass's visibility
// mask is that bit alone. The shadow term is not the capture's at all
// (ATOM-S3-CARDCAP): it is TRACED, one ray per card texel towards the sun
// against the still world's casters (the ray tier's TLAS, kRayMaskStillCaster),
// so the whole still world occludes the card while exactly one object is shaded
// into it — occlusion by other objects, and `gi.card_shadow` holds it to a
// reference trace from the same texel. (It was the card shadow node's PSSM, one
// fit and three caster passes per card: 77 % of a capture's cost, deleted.)
//
// WHY A SCRATCH TARGET AND A COPY, rather than rendering straight into the
// atlas page. Vulkan's render-pass `renderArea` in this pin is the WHOLE
// attachment — `OgreVulkanRenderPassDescriptor.cpp:945-948` sets it from
// `mTargetWidth/mTargetHeight` and never from the viewport — so a
// `LoadAction::Clear` on a pass whose viewport is one page CLEARS THE WHOLE
// 2048-square atlas, wiping every other card. The alternatives are all worse
// than one copy: a page-sized `Type2DArray` slice per card makes the clear
// exact but forbids sub-allocation (a slice's clear wipes its co-tenants), and
// no clear at all leaves a card's empty texels holding the previous card's
// depth, which is precisely the value the read depth-tests against. So each
// card is captured into a page-sized scratch RTT that IS cleared whole, and
// `TextureGpu::copyTo` moves it into its rect of the atlas: five
// `vkCmdCopyImage` of at most 128 square per card, against a 2048-square clear
// avoided.
#pragma once

#include "jahshaka/engine/PhotonStatus.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Mesh.h"
#include "GpuUploadDelta.h"

#include <Compositor/OgreCompositorWorkspaceListener.h>
#include <Math/Simple/OgreAabb.h>
#include <OgreQuaternion.h>
#include <OgreVector3.h>

#include <chrono>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <OgrePixelFormatGpu.h>
#include <OgreSharedPtr.h>
#include <Vao/OgreAsyncTicket.h>

namespace Ogre {
class Camera;
class CompositorWorkspace;
class UavBufferPacked;
class Item;
class Light;
class HlmsComputeJob;
class PhotonVoxelLighting;
class CompositorPassSceneDef;
class Node;
class SceneManager;
class TextureGpu;
}   // namespace Ogre

namespace jahshaka {
namespace engine {

/// THE SIX CAPTURED LAYERS, and the order every table here is in. (The lit
/// layers — `Radiance`, `Indirect`, `Flat` — are not captured: the
/// `Jahshaka/CardLight` job writes them from these six and the scene's lights;
/// they are their own members.)
enum class CardLayer : unsigned {
    Albedo = 0,       ///< RGBA8_UNORM — kD, the datablock's diffuse ALREADY divided by pi
    Normal = 1,       ///< RGBA8_UNORM — the shading normal in the card's view space, *0.5+0.5
    Depth = 2,        ///< R16_FLOAT  — world units from the card's near plane
    Emissive = 3,     ///< RGB9E5 (or R11G11B10F — see emissiveFormatName) — radiance
    ShadowRough = 4,  ///< RG16_UNORM — x = the shadow term, y = the GGX alpha (16 bits: the read's lobe, PHOTON-3)
    /// RGBA8_UNORM — THE SPECULAR LOBE (ENGINE-POLISH-PHOTON-1 stage 3): the voxel
    /// store's encoding (Voxelizer_piece_cs.any), rgb = ( F0 - 0.04 ) kS / 0.96 and
    /// a = kS, so F0 kS = 0.04 a + 0.96 rgb and a dielectric's 0.04 is exact; zero
    /// for the specular workflows, as in the store.
    Specular = 5,
    Count = 6
};
constexpr unsigned kCardLayers = 6u;

/// THE PAGE, in texels a side. Lumen's number, and the one the tier budgets are
/// arithmetic on (a 128-texel card is 16,384 texels; a 327,680-texel budget is
/// twenty of them).
constexpr unsigned kCardPageSize = 128u;
/// The atlas, in texels a side. 2048 = 256 pages = about forty six-card sets at
/// full size. Phase 5 (SURFACE-CACHE-2) is where this grows a page table and a
/// feedback loop and stops being a fixed number.
constexpr unsigned kCardAtlasSize = 2048u;
/// THE CARD'S LAMP TABLE's size (PHOTON-7 10-4 R9 (3), the lead's ruling: 48 lamps exact a texel, the SunVis texel's
/// 48-bit mask - jah_card_sunvis.glsl): the lamps past it share the fractional byte (on the review list).
constexpr unsigned kCardLampTable = 48u;
/// THE SMALLEST CARD THE ALLOCATOR WILL CUT, and it is 16 because the
/// sub-allocation mask says so: a page that cuts cards of side S holds
/// (128/S)^2 slots, the free-slot mask is ONE uint64, and S = 16 is exactly 64
/// slots. At 8 it would be 256 — `1ull << s` for s >= 64 is undefined
/// behaviour, and on x86 the masked shift aliases slots 64..255 onto 0..63, so
/// three quarters of every 8-texel page would read as permanently taken while
/// every later allocation scanned all 256 pages looking for room. Any card
/// under about 12.5 cm reaches that path. A smaller floor needs a wider mask,
/// not a smaller constant.
constexpr unsigned kCardMinSize = 16u;
/// THE BATCH: how many cards ONE capture-workspace update carries — one
/// PASS_SCENE, one camera and one scratch slice each (CARD-BATCH-1). Eight
/// because the batch is gated by the workspace's execution mask, one bit a
/// pass, and Ogre's execution mask is a uint8.
constexpr unsigned kCaptureBatch = 8u;
/// The `CompositorPassDef::mIdentifier` of pass b of the batch is this + b —
/// how the per-pass listener knows which card a pass is capturing.
constexpr unsigned kCardPassIdentifier = 0x4A434300u;   // 'JCC\0'


/// A footprint in the plane normal to the sun: the projected rectangle, and the top along the sun (OgreSurfaceCache.cpp,
/// "The movers' shadow"). Here rather than in the TU so the trace's scratch can be the cache's own (U4 stage 3).
struct CardSunFootprint {
    float a0 = 0.0f, a1 = 0.0f, b0 = 0.0f, b1 = 0.0f, top = 0.0f;
};

/// THE CARDS' SUN-SPACE GRID (ENGINE-UPGRADE-U4 stage 2; OgreSurfaceCache.cpp, "The cards' sun-space grid"): the
/// landed cards bucketed by their footprint's rectangle in the plane normal to the sun, built per traceSun call, so a
/// footprint (a moved caster's, a mover's) visits only the cards whose cells it covers. Scratch kept between calls.
struct CardSunGrid {
    float a0 = 0.0f, b0 = 0.0f, inv = 0.0f;   ///< the grid's origin in the sun frame and 1 / its cell side
    float a1 = 0.0f, b1 = 0.0f;               ///< the filed cards' far bounds (a query beyond them meets no cell)
    /// EVERY card's rectangle the grid was given (filed and wide), bounded — false where one is not finite: a search
    /// outside it meets no card at all.
    bool allBounded = false;
    float ua0 = 0.0f, ua1 = 0.0f, ub0 = 0.0f, ub1 = 0.0f;
    int nx = 0, ny = 0;
    std::vector<unsigned> start;               ///< per cell, its first entry in `items` (nx * ny + 1)
    std::vector<unsigned> items;               ///< card indices, cell by cell
    std::vector<unsigned> wide;                ///< cards no cell list holds (a footprint wider than the cells' bound,
                                               ///< or not finite): every query visits them
    std::vector<unsigned> stamp;               ///< per card, the last query that visited it
    unsigned query = 0u;
    std::vector<float> scratch;
    bool empty() const { return items.empty() && wide.empty(); }
};

/// ONE CARD, ALLOCATED AND (perhaps) CAPTURED.
///
/// The rectangle is in WORLD space: the instance's transform is applied when
/// the card is allocated, which is what lets phase 4's read project a world hit
/// into a card with three dot products and no per-instance matrix — and what
/// makes a MOVED instance's cards stale, which is exactly the invalidation
/// rule.
struct CardRec {
    unsigned instance = 0u;      ///< index into SurfaceCache::mInstances
    unsigned char axis = 0u;
    unsigned char lodLevel = 0u;
    /// THE CAPTURED LEVEL'S MEASURED BOUND, world metres (READ_A finding 3): the mesh's baked two-sided distance of
    /// `lodLevel` from level 0 (MeshData::lodBounds; 0 at level 0) times the instance's largest axis scale - how far
    /// the surface this card captured may lie from the level-0 surface every sun ray traces (sunLiftOf).
    float levelBound = 0.0f;
    Ogre::Vector3 centre;        ///< the card box's centre, world
    Ogre::Vector3 u, v, d;       ///< the world axis frame (d = outward)
    float halfU = 0.0f, halfV = 0.0f, halfDepth = 0.0f;   ///< world metres
    /// Where it lives in the atlas, in texels, and how big it is.
    unsigned atlasX = 0u, atlasY = 0u, size = 0u;
    /// ITS PLACE IN ITS INSTANCE'S LAYOUT (every card the mesh's list cuts, resident or not: PHOTON-7 stage 5, 5-2 -
    /// an instance holds the faces its readers read) and the FACE BUCKET its outward axis falls in (the axis of its
    /// largest component and its sign, jah_rq_card.glsl's jahCardBucket) - the key every hit marks (F3: the rest set).
    unsigned short index = 0u;
    unsigned char bucket = 0u;
    /// ITS GRID (GT1-CARDINDEX, CardGrid.h): the layout index of its MeshCardDesc's first card and that desc's split -
    /// layoutCards cuts each desc into splitU x splitV cards of one rectangle, so its cell is index - gridFirst.
    unsigned short gridFirst = 0u;
    unsigned char splitU = 1u, splitV = 1u;
    /// Lumen's priority pair. `lastRead` is THE READERS' (the newest frame a ray's hit read the card, from the GPU's
    /// demand stamps; its admission's frame until then) - `readBy` the same per reader (0 the reflection, 1 the gather:
    /// each counts its window on its own clock); `lastUpdated` is the frame its capture landed. `since` is the frame it
    /// took its atlas cell: a stamp older than that is the cell's previous card's.
    unsigned long long lastRead = 0ull;
    unsigned long long readBy[2] = { 0ull, 0ull };
    /// THE CARD'S LAMP TABLE (PHOTON-7 stage 5, 5-3): the world ids (SceneLightList::documentId) of the lamps its last
    /// relight shaded, up to kCardLampTable (48) - in the scene's one world order, the 48 with the largest share of the
    /// card's direct when more reach it - each texel's lamp bit j the traced visibility of lamp j (the SunVis texel's
    /// 48-bit mask); carried in the card's GPU record so every reader maps its own lamps to the bits by id.
    unsigned lampIds[kCardLampTable] = {};
    unsigned lampCount = 0u;
    /// ...and the lamps its last relight took through the FRACTIONAL byte (the SunVis layer's blue: the 5-3 fix): the
    /// area lights that reach it (never in the table) and the lamps past the table.
    unsigned areaLampCount = 0u, fractionalCount = 0u;
    unsigned long long lastUpdated = 0ull;
    unsigned long long since = 0ull;
    bool queued = false;         ///< waiting for a capture
    /// THE LIT CARD: its radiance is stale (captured since it was relit, or a
    /// light's radiance signature moved), and the frame it was last relit.
    bool relight = false;
    unsigned long long lastRelit = 0ull;
    /// ...and its INDIRECT half: stale (captured since, or the chain
    /// re-injected), present at all in the cached layer, and when last marched.
    bool relightIndirect = false;
    bool indirectValid = false;
    /// Its radiance is its direct light alone, relit since its capture with every lamp traced (setDirectOnly).
    bool directValid = false;
    /// THE BOUNCE: its mean's visits since it last started (0: the next sample replaces what it holds: a scene change met the
    /// card, SurfaceCache::staleSet), whether the Indirect layer holds a value of this capture's, and the last visit's frame.
    unsigned bounceVisits = 0u;
    unsigned bounceSince = 0u;   ///< its visits since the last change of any card (mBounceChanges); kSinceNew: it has just arrived
    unsigned bounceDraw = 0u;   ///< the next visit's draw (cards::nextDraw), from 0 with the mean
    bool bounceHeld = false;
    unsigned long long lastBounce = 0ull;
    /// The newest frame a ray of the cards' bounce read it (the new Photon's third reader, ranked after the views').
    unsigned long long readByBounce = 0ull;
    /// The frame its direct work was last charged to the budget, and the sun rays charged with it (1 the still, 2 the movers').
    unsigned long long chargedAt = 0ull;
    unsigned char chargedRays = 0u;
    /// THE RELIGHT's CAUSE (PHOTON-7 stage 8B, (A), the lead's ruling): its next relight is a SCENE change's first round -
    /// a lamp's or the sun's write reached its direct half (the stale set's LAMP / LampShadow region or the sun's
    /// overflow; an Edit that a lamp reaches), or a material edit queued its recapture. That relight lists its instance as
    /// CardScene (the readers resume at once: the world changed, carried through the cache); cleared when it is relit,
    /// so the rounds after it (the card-to-card convergence relights) list as Card (an estimate converging: the slew).
    bool sceneCause = false;
    /// THE e = 0 COUNTER PER CARD (PHOTON-7 stage 10): the sky rays of its last TLAS gather, as read back (-1 none yet).
    long long gatherSky = -1;
    /// ...and THE TRACE CALLS of that gather (RELIGHT-A: the relight budget's unit), as read back (-1 none yet)
    long long gatherTraces = -1;
    unsigned long long lastIndirect = 0ull;
    /// THE MOVERS' TERM (PHOTON-CARDS-4): the card's rect in the mover-visibility
    /// layer holds a trace the relight must multiply in (`moverTraced`), and the
    /// card waits for a trace past the frame's budget (`moverPending`, since the
    /// frame `moverPendingSince` — the age the trace order serves oldest first).
    bool moverTraced = false;
    bool moverPending = false;
    unsigned long long moverPendingSince = 0ull;
    /// THE STILL WORLD'S SUN TERM (ATOM-S3-CARDCAP): stale and waiting for a
    /// trace past the frame's budget (since `stillPendingSince`), and the lift
    /// its last trace started at (CardSample::sunLift).
    bool stillPending = false;
    /// THE OPEN LAYER HOLDS THIS CAPTURE'S (PHOTON-7 11-2 (5)): false from the capture until its still trace lands - every
    /// reader then reads the texel open (f 1, no offset), never the atlas slot's previous occupant's
    bool openValid = false;
    bool openStale = false;   ///< a still caster moved by it since: its next still trace makes the open layer again
    bool tracesOpen() const { return !openValid || openStale; }
    unsigned long long stillPendingSince = 0ull;
    float sunLift = 0.0f;
    /// THE ROOTS OF ITS PENDING WORK (PHOTON-7 stage 10, R3 (c), the lead's ruling: each round names its parent move):
    /// the moves it traces to, as bits of the cache's root ring (SurfaceCache::mRoots: an arrival, the rest's one
    /// decision, a region or any other cause), and its ROUND - 0 its root's own capture, n listed card to card by a move
    /// of round n - 1. Cleared once its work is done (both halves relit).
    unsigned long long roots = 0ull;
    unsigned round = 0u;
};

/// WHAT THE CACHE IS HANDED EACH FRAME, and the reason it is handed anything at
/// all. SURFACE-CACHE-0 made its card set a `friend` of `OgreScene` so it could
/// reach the item table and the SceneManager, and recorded that as debt: "a
/// Component takes what it needs as arguments". This is that argument. The
/// scene owns the walk (it already walks its items every frame for GI and for
/// the caster scan) and hands over the candidates; the Component owns the
/// atlas, the allocation, the queue and the capture, and knows nothing about
/// how a scene stores a node.
struct CardSceneView {
    Ogre::SceneManager *sceneMgr = nullptr;
    /// The authoritative view's tracked position — the same number the cascade
    /// chain centres on, for the same reason.
    Ogre::Vector3 viewerPos;
    /// THE EYES (the new Photon's order: the nearest one's distance) and its one budget, trace calls a frame.
    Ogre::Vector3 eyes[2] = { Ogre::Vector3::ZERO, Ogre::Vector3::ZERO };
    unsigned eyeCount = 1u;
    unsigned traceCalls = 0u;
    unsigned budgetTexels = 0u;
    /// THE SCENE'S ITEM SLOTS (the TLAS's custom indices): the instance table covers every one, so a hit on an item
    /// that holds no card can mark the face it wanted (PHOTON-7 stage 5, 5-2).
    unsigned itemSlots = 0u;
    /// THE CARD FEED's FILINGS so far (OgreScene::CardFeed::filings: the slots newly filed as candidates). A slot whose
    /// item is filed AFTER the request-only slot's round walked it is a new item to that round (REDS-C2: the startup
    /// gate's fresh create kept its item slots; its first frame walked them before the floor was filed, the round went
    /// idle for the owed period, and the editor's first capture built the floor's permutation in its frame).
    unsigned long long cardFilings = 0ull;
    /// THE MEASURING ARM "cards.demandCount": the readers count their carded and uncarded hits.
    bool demandCount = false;
    /// THE TEST DOOR "cards.gatherLate" (N): the gather's stamps within N frames of a demand change dropped (takeDemand).
    unsigned demandGatherLate = 0u;
    /// THE DEMAND'S CHANGE (PHOTON-7 stage 5, 5-2): what the readers' rays can hit changed this frame - an eye moved
    /// a card texel or turned a pixel's angle from the pose at the last change, geometry changed (an Edit, a Mover, a
    /// change with no box) or the cache was built (PhotonComponent::updateSurfaceCacheFrame). The demand stays OPEN
    /// for `demandSettleFrames` READING frames after it (GiQualityFacts::cardDemandSettleFrames), counted by EACH READER
    /// from its own first stamp after the change - so a reader that first reads within the settle keeps it open for its
    /// own S, and one that never reads holds nothing (OgreSurfaceCache.cpp's demand open); closed, the resident
    /// set holds (a moved instance's own cards excepted): at a still pose over a still world the demand was sampled for
    /// the settle and a later grazing hit is that sampling's noise, never new demand - every capture breaks the
    /// reflection's rest view-wide (reflectionReadsKey), and a face first grazed 500 frames into a still pose broke
    /// photon-glass's (gi.walk).
    bool demandChanged = false;
    unsigned demandSettleFrames = 10u;
    /// THE VIEW READERS' REST DEMAND COMPLETE (PHOTON-7 stage 10, R3 (b); OgreScene::cardReadersRestComplete): every
    /// reader of the cards that can rest has finished its rest sample sequence (a frame late). With the demand closed
    /// the cache takes its rest's ONE residency decision then - once per change.
    bool readersRestComplete = true;
    /// THE FRAME IS INCOMPLETE (OgreScene::frameIncomplete, PublishedFrame::Completeness): no rest decision is SCHEDULED
    /// (readersRestComplete holds it) nor FIRES on it - a frame that turns incomplete inside the due takes none; the frame
    /// that becomes complete is a demand change, which reopens the window (COLD-BOOT-1's leftover L2).
    bool frameIncomplete = false;
    /// ...and each reader's rest length so far, reader frames (0 the reflection, 1 the gather; 0: it has no rest): its
    /// rest sequence's start, whose stamps the decision reads.
    unsigned readerRestFrames[2] = { 0u, 0u };
    /// ...and whether each reader RECORDED lately (ScreenProbeGather::kReaderStaleFrames): a reader that went stale makes
    /// no demand - its stamps count for nothing at the decision (the empty-demand rule).
    bool readerActive[2] = { true, true };
    /// A CARD READER's ROUTE IS OWED (SHADER-SYSTEM-1 stage 7, item 2 (A); OgreScene::cardReaderOwed): the reflection's or
    /// the gather's consumer refused last frame (its build in flight or its set not built). The landing that completes
    /// the frame opens the demand window (the completion serial: PhotonGi's demand change) and the first cards are
    /// captured then - so while a reader is owed the capture pass's permutations are ASKED FOR NOW, in the ahead class
    /// (SurfaceCache::planRequestOnly), over the items below. A LANDED reader is owed too while the frame is INCOMPLETE
    /// (REDS-C2: a route never gates again once landed - RayQueryTier::routeSetBuilt - so the startup gate's world, created
    /// afresh after its readers landed, never asked its floor's capture permutation and the editor's first capture built
    /// it in its frame); a complete frame ends it, so a scene at rest pays nothing.
    bool readerOwed = false;
    /// THE TEST DOOR "cards.force": one card held resident (`forcedCardMode` +1) or absent (-1), by its node and its index
    /// in the instance's layout (0: none).
    NodeId forcedCardNode = 0;
    unsigned forcedCardIndex = 0u;
    int forcedCardMode = 0;
    /// THE STALE SET FROM THE CHANGED-REGION LIST (PHOTON-7 stage 5, 5-1; L2: change drives work, never a serial): the
    /// frame's LAMP regions (a lamp's old and new spheres: a card whose box meets one has a stale DIRECT half - the
    /// lamp's light is exact by its range, JahCardLight_cs.glsl), its SLAB regions (a commit's entering and leaving
    /// slabs: a card in one reads another cascade now, its INDIRECT half is stale - a box sliding over a card leaves the
    /// store bit-identical, so no brick says so), and the overflow (the sun or the cloud sheet: every card's direct; the
    /// sky, a change with no box or a cascade injected whole: every card's indirect). The indirect's other changes are
    /// the GPU's accumulation (accumulateIndirect). `frame` is the engine's (the report's lag is counted in it).
    std::vector<Ogre::Aabb> directBoxes, indirectBoxes;
    unsigned farVisits = 0u;   ///< the far cache's probes a frame at this tier
    bool allDirect = false, allIndirect = false;
    /// ...and where the NEW PHOTON's bounce starts its mean again beside those of the direct half: an edit's, a material's and a
    /// mover's swept box; `allRestart` the sky, or a change with no box.
    std::vector<Ogre::Aabb> restartBoxes;
    bool allRestart = false;
    /// ...and its casting movers' swept boxes: a card a lamp's shadow of one can reach has a stale direct half.
    std::vector<Ogre::Aabb> casters;
    unsigned long long frame = 0ull;
    /// The relight budget, texels a frame (GiQualityFacts::cardLightTexels).
    unsigned lightBudgetTexels = 0u;
    /// An area light's strata a side on the cards' lamp trace (GiQualityFacts::cardAreaStrata).
    unsigned areaStrata = 8u;
    /// THE INDIRECT HALF: the chain the march reads (the scene's cascade-0
    /// PhotonVoxelLighting — the same object the pixel's pass buffer is filled from;
    /// null when GI is not the voxel arm, and the indirect is then zero), and its own budget.
    Ogre::PhotonVoxelLighting *vct = nullptr;
    /// THE CLOUD LAYER'S SHADOW (CLOUDS-2D-2): the field and its mapping the
    /// pixel's direct sun is darkened by (JahCloudShadow's cloudMap / cloudSun),
    /// null when no layer shades the sun. Its change is the list's sun overflow.
    Ogre::TextureGpu *cloudField = nullptr;
    float cloudMap[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float cloudSun[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    unsigned indirectBudgetTexels = 0u;
    /// THE INDIRECT HALF'S RAYS (PHOTON-7 stage 10, 10-1): how many a texel (GiQualityFacts::cardIndirectRays), and the
    /// last cascade's WORLD SHELL in metres - the outermost cascade's guaranteed radius (GiStatus::CascadeStatus): a ray
    /// that has read that far from its start unhit has left every placement's world, and is the sky's.
    unsigned indirectRays = 16u;
    float rayLastShell = 0.0f;
    /// THE AMBIENT AT GI OFF (PHOTON-CARDS-5): the scene's own SH, 27 floats in
    /// world axes (Scene::setAmbientSh's order: the sky's SH x the Sky Light's
    /// gain, exactly what the engine pushes to HlmsPbs). With no chain the
    /// relight's environment half is this at the texel's normal; with one, the
    /// chain hands the same coefficients over and this is not read.
    const float *ambientSh = nullptr;

    /// ONE CANDIDATE — an item that may hold cards. The
    /// scene's own predicate decides membership (still-world GI geometry,
    /// shown, with a baked card list); the cache decides residency.
    struct Candidate {
        NodeId node = 0;
        /// The slot the TLAS carries as `instanceCustomIndex` — phase 4's key.
        size_t itemSlot = size_t(-1);
        Ogre::Item *item = nullptr;
        Ogre::Node *sceneNode = nullptr;
        MaterialId material = 0;
        const std::vector<MeshCardDesc> *cards = nullptr;
        /// The mesh's baked LOD BOUNDS. Carried for the cache's own diagnostics
        /// and for a future consumer; the CARD'S LEVEL is not derived from it —
        /// the bake owns that number (AT-CARDLOD, see OgreSurfaceCache.cpp).
        const std::vector<float> *lodBounds = nullptr;
        /// ITS WORLD BOX, measured by the scene this frame (the recomputing read:
        /// the cache plans before the frame's scene-graph update). The transform
        /// signature and the arrivals' order read it here.
        Ogre::Aabb box;
    };
    /// THE ITEMS THE CACHE ASKED FOR (SurfaceCache::takeDemand: its resident instances and the items whose faces the
    /// readers marked within the window) that CAN hold cards - never the whole scene (ATOM-CPU-WALKS-1).
    std::vector<Candidate> candidates;
    /// ...AND THE REQUEST-ONLY SLOT's OFFER (OgreScene::cardRequestCandidates, only while a reader is owed and the slot's
    /// round is open): the items that CAN hold cards among a BOUNDED span of item slots from the slot's cursor - never the
    /// whole scene in a frame - and how many slots that span walked (`requestWalked`: the cursor's step).
    std::vector<Candidate> requestCandidates;
    unsigned requestWalked = 0u;
};

/// THE SUN ON THE CARDS (PHOTON-CARDS-4; ATOM-S3-CARDCAP) — what the scene tells the
/// cache INSIDE the frame (after the scene graph and the GPU scene's update, so
/// every box and the moved set are this frame's), and the trace the ray tier
/// records for it. A card's sun visibility is the STILL world's term times the
/// MOVERS' term, both traced one ray per texel; see OgreSurfaceCache.cpp, "The sun
/// on the cards".
struct CardMoverBox {
    NodeId node = 0;
    Ogre::Vector3 min, max;      ///< the world AABB
};
struct CardCasterMove {
    NodeId node = 0;
    Ogre::Vector3 oldMin, oldMax;   ///< the world AABB at the previous transform
    Ogre::Vector3 newMin, newMax;
};
struct CardMoverFrame {
    /// Every traced SHADOW-CASTING mover of the scene (the TLAS's
    /// kRayMaskMoverCaster set), and whether the list changed this frame (a
    /// mover moved, arrived, left, or changed its class).
    std::vector<CardMoverBox> movers;
    bool moversChanged = false;
    /// The movers in the frame's moved set (a transform write — a walk without
    /// a pose change moves the node and counts — a flags change, a birth).
    std::vector<NodeId> moved;
    /// The STILL casters whose shadow this frame changed: a transform,
    /// visibility, caster-bit or class change, or a deletion (which names its
    /// one box as both old and new).
    std::vector<CardCasterMove> casterMoves;
};
struct CardMoverTrace {
    /// `count` records of 20 floats, the relight's own layout (the still mode's
    /// lift in float 3).
    const float *records = nullptr;
    unsigned count = 0u;
    /// `vis` = the R8 mover layer, `shadowRough` = the RG16 ShadowRough layer: both
    /// bound in either mode; `still` picks the one written (rq_card_movers.comp).
    Ogre::TextureGpu *depth = nullptr, *normal = nullptr, *vis = nullptr, *shadowRough = nullptr;
    /// ...the relight's light list and the SunVis layer (RG8: the sun's in r, the lamps' in g), bound in every mode;
    /// `lamps` (PHOTON-7 stage 5, 5-3) writes the lamps' traced visibility (the records' float 3 the lift, as the
    /// still mode's).
    Ogre::UavBufferPacked *lights = nullptr;
    Ogre::TextureGpu *sunVis = nullptr;
    /// ...THE OPEN FRACTION (PHOTON-7 11-2 (5), jah_card_open.glsl): written by the still mode, read by the other two
    Ogre::TextureGpu *open = nullptr;
    /// ...THE SPECULAR LAYER (MATERIAL-ENERGY-1 stage 4): the lamps mode's diffuse shape reads the coupled lobe's light
    /// factor from the texel's F0 kS and kS; bound in every mode
    Ogre::TextureGpu *specular = nullptr;
    Ogre::Vector3 toSun;
    float range = 0.0f;
    bool still = false;
    bool lamps = false;
    /// ...the lamps mode's area light strata a side (n: n^2 rays a texel an area light).
    unsigned areaStrata = 8u;
    unsigned long long frame = 0ull;   ///< the cache's frame: its count's (CardCallCount)
};
/// What one job of the cards' rays counted of the cache's frame `frame`, as read back: its trace calls, and of them the lamps',
/// the open fraction's and the texels that was judged at.
struct CardCallCount { unsigned long long frame = 0ull, calls = 0ull, lampCalls = 0ull, openCalls = 0ull, openTexels = 0ull; };
/// THE CARDS' INDIRECT BY TLAS RAYS (PHOTON-7 stage 10, 10-2a; rq_card_gather.comp): the cards the relight re-gathers
/// this frame (`count` records of the relight's 36 floats, the still trace's lift in float 3), the rays a texel and the
/// reach (the outermost cascade's guaranteed radius: a miss there is the sky's), into `gather` (RGBA16F, the atlas's
/// size). The ray tier's answer (CardGatherResult): TRACED (the relight reads the layer) or WAIT (the structure is not
/// there this frame: the cards' indirect stays owed).
/// THE READ LISTS' BLOCK (10-2c): a card slot's 1 + 2 x 32 words (rq_card_gather.comp kCardReadsBlock).
constexpr unsigned kCardReadsBlock = 65u;
/// THE CARDS' BOUNCE, one frame's visits (photon/gather/PhotonGather.h recordCards): `visits` six vec4s a card
/// (jah_photon_cards.glsl PhotonCardVisit), `side` the largest card's, the layers the fold writes and the open one it reads.
/// A `count` of 0 makes no visit: the jobs of one are asked of the background compiler (true: all built).
struct CardBounceTrace {
    const float *visits = nullptr;
    unsigned count = 0u, maxCount = 0u, maxSamples = 0u, side = 0u;
    unsigned long long frame = 0ull;   ///< the cache's frame: its count's (CardCallCount)
    Ogre::TextureGpu *open = nullptr, *indirect = nullptr, *moments = nullptr, *albedo = nullptr;
    float area = 0.0f;     ///< the visited cards', square metres
    unsigned cards = 0u;   ///< those a whole round visits
};
/// THE FAR CACHE's FRAME (PhotonGather::recordFar): the eyes its lattice stands about.
struct FarTrace {
    Ogre::Vector3 eyes[2] = { Ogre::Vector3::ZERO, Ogre::Vector3::ZERO };
    unsigned eyeCount = 0u;
    unsigned visits = 0u;   ///< the frame's at most, charged before the cards' work
    /// The scene changes since the last call: the boxes whose probes start their means again, or every probe's; a count that moves
    /// with every change of the light the cards hold.
    const std::vector<Ogre::Aabb> *restart = nullptr;
    bool restartAll = false;
    unsigned long long changes = 0ull;
};
struct CardGatherTrace {
    const float *records = nullptr;
    unsigned count = 0u;
    unsigned rays = 16u;
    float reach = 0.0f;
    Ogre::TextureGpu *gather = nullptr;
    /// ...and THE READ LISTS (10-2c): the cards each gathered card's rays read, its blocks zeroed and rewritten.
    Ogre::UavBufferPacked *reads = nullptr;
    /// ...and THE OPEN FRACTION (PHOTON-7 11-2 (5)): the gather starts at each texel's open centroid
    Ogre::TextureGpu *open = nullptr;
};
enum class CardGatherResult : unsigned { Traced, Wait };
/// ONE CARD's LAST TLAS GATHER as the ray tier read it back (rq_card_gather.comp's per-record words): its atlas slot, the
/// rays that escaped to the sky (the e = 0 counter) and the TRACE CALLS it made (RELIGHT-A: every ray query started)
struct CardGatherReading {
    unsigned slot = 0u, sky = 0u, traces = 0u;
};

struct CardMoverHooks {
    std::function<bool(CardMoverFrame &)> frame;
    std::function<bool(const CardMoverTrace &)> trace;
    /// THE CARDS' TLAS GATHER (CardGatherTrace) and its counts as the ray tier last read them back (the life of the
    /// scene's).
    std::function<CardGatherResult(const CardGatherTrace &)> gather;
    /// THE NEW PHOTON's BOUNCE (true: the visits were made) and its counts.
    std::function<bool(const CardBounceTrace &)> bounce;
    std::function<void(CardCacheStatus::BounceCounts &)> bounceCounts;
    /// ...and the far cache's frame, before the cards' visits.
    std::function<void(const FarTrace &)> far;
    /// ...and every job's count of the cards' trace calls that landed since the last call (called once a frame).
    std::function<void(std::vector<CardCallCount> &)> callCounts;
    std::function<void(CardCacheStatus::GatherCounts &)> gatherCounts;
    /// ...and each gathered card's own readings since the last call (its sky rays, its trace calls)
    std::function<void(std::vector<CardGatherReading> &)> gatherReadings;
    /// The ray tier can trace the cards at all (open, its pipeline not refused): a refused trace while it can WAITS.
    std::function<bool()> present;
    /// The ray tier's two traces' last GPU milliseconds — the movers' and the
    /// still world's monitor rows ("cards.movers" / "cards.still"; -1 outside a
    /// capture). The relight's own row ("cards.relight") is this cache's.
    std::function<void(float &, float &)> readTimes;
};

/// ONE CARD AS THE PHOTON VIEW DRAWS IT (PHOTON-VIEW-1, PhotonView::Cards): the
/// card's world rectangle as it was cut (the centre of the box face the capture
/// looks through, the two HALF-extent vectors along its u and v, the outward
/// normal), whether it HOLDS a capture, and how
/// many cache frames ago that capture landed.
struct PhotonCardQuad {
    Ogre::Vector3 centre, halfU, halfV, normal;
    bool held = false;
    unsigned long long age = 0ull;
};

class SurfaceCache final : public Ogre::CompositorWorkspaceListener {
public:
    /// THE CACHE NEVER WAITS FOR A SHADER WHILE ITS SCENE'S VIEWS DO NOT (ASYNC-SHADERS-1;
    /// View::setAsyncShaders, pushed by the scene every frame). On: the capture workspace
    /// compiles in the background and a batch that drew a placeholder or skipped a draw is
    /// DISCARDED, its cards left queued (a card is captured the moment its object appears,
    /// and a blocking capture waited for a brand-new material's compile on the UI thread —
    /// measured); the card relight skips while its permutation builds, the cards keeping
    /// their radiance and staying owed. Off (every offscreen and test scene): as before.
    void setAsyncShaders(bool on);
    /// THE REQUEST-ONLY SLOT's ROUND (planRequestOnly): open while some capture key it has offered has not drawn with
    /// nothing missing; the item slot its next offer starts at (OgreScene::cardRequestCandidates reads both).
    bool requestRoundOpen() const { return !mRequestRoundIdle; }
    size_t requestCursor() const { return mRequestCursor; }
    SurfaceCache();
    ~SurfaceCache();

    SurfaceCache(const SurfaceCache &) = delete;
    SurfaceCache &operator=(const SurfaceCache &) = delete;

    /// Allocates the atlas and the capture workspace in `sceneMgr`. Idempotent;
    /// false with `err` set when the device cannot render the formats the cache
    /// wants.
    bool build(Ogre::SceneManager *sceneMgr, std::string &err);
    /// Frees everything, in the order the pin requires (workspace, then
    /// definitions, then textures, then cameras).
    void destroyAll();
    bool built() const { return mBuilt; }

    /// THE PER-FRAME PASS, called from the scene's own frame hook while a frame
    /// is being prepared. It does four things in this order: reconciles the
    /// residency set against `view.candidates`, re-checks the three
    /// invalidation signatures, sorts the queue by Lumen's priority, and
    /// captures until the texel budget is spent.
    void update(const CardSceneView &view);
    /// THE READERS' DEMAND, TAKEN (PHOTON-7 stage 5, 5-2), before the frame's candidates are asked for: the read-backs
    /// that landed (a fixed lag of the cache's frames) folded into each card's `lastRead` and the face marks, and the
    /// item slots the cache wants offered - its resident instances' and every slot a reader marked within the window.
    void takeDemand(std::vector<uint32_t> &slots, const CardSceneView &view);
    /// THE GI FREEZE (PHOTON-2 round 2, M1's measuring arm): this frame captures, relights and traces nothing.
    void freezeFrame();
    /// THE CHANGED-REGION LIST'S CARD PRODUCER (PHOTON-7 stage 3; 8B B1): the world box of every instance a card of which
    /// LEFT the cache this frame (refreshResidency's departures) or MOVED in the atlas (the compaction) - the voxels answer
    /// its hits until the card is captured again (empty after a freeze). The plan's relights are not listed here.
    const std::vector<Ogre::Aabb> &relitInstanceBoxes() const { return mRelitBoxes; }
    /// A RELIT INSTANCE's BOX as the list takes it: `scene` = a relight a scene change caused (CardRec::sceneCause) -
    /// listed CardScene, else Card
    struct RelitBox {
        Ogre::Aabb box;
        bool scene = false;
    };
    /// ...and the instances whose cards the frame's own sun and mover trace added to the relight AFTER the plan (inside
    /// photon_update, after the list closed): taken by the next frame's plan, which lists them (the frame their light
    /// is first read in).
    void takeLateRelitBoxes(std::vector<RelitBox> &out) { out.swap(mLateRelitBoxes); mLateRelitBoxes.clear(); }

    /// THE INDIRECT HALF'S ACCUMULATION (PHOTON-7 stage 5, 5-1; JahCardIndirect_cs.glsl): one cascade's moves this
    /// frame - its passed bricks' (state word 4, the passed bit) and its injections' (word 7) - into every resident card's
    /// would-move, each weighted by a bound of the share of the card's gather it can fill, the card's sensitivity its
    /// darkest lit texel's code; a card at a code is listed. Called per cascade that moved (after its pass, before its
    /// stop and resume rules clear the passed bits), `finer` the next finer cascade's box (its bricks are skipped inside
    /// it); the frame's first call clears the list. endIndirectFrame reads the list back (a ring, a fixed lag of host
    /// frames); the cards it names relight their indirect half (planRelights).
    void accumulateIndirect(Ogre::UavBufferPacked *brickState, const unsigned dims[3], const Ogre::Vector3 &corner,
                            float brickSide, const Ogre::Aabb *finer, unsigned long long frame);
    void endIndirectFrame(unsigned long long frame);

    /// Everything a host, a monitor or a suite can see.
    void fillStatus(CardCacheStatus &out) const;
    /// THE READERS' HOLD IS OWED TO THE REST'S DECISION (PHOTON-7 stage 10, R3's ruling: "the readers' hold waits on that
    /// decision's work"): true while the stop's one rest decision is not taken yet, or its work - a capture queued, a
    /// relight owed, a card-to-card report still in flight - is pending. A view may REST (count its rest frames: the
    /// decision's demand is their first N) but never HOLD while it is: the first hold is the last (lab.stillness_control).
    bool restHoldOwed() const;
    /// THE PHOTON VIEW'S TABLE (PHOTON-VIEW-1): every allocated card of every
    /// resident instance, held (a capture landed) or waiting for its first.
    void photonQuads(std::vector<PhotonCardQuad> &out) const;
    /// ...and ITS GENERATION: moves whenever what photonQuads answers can change —
    /// a card allocated or released (an arrival, a departure, a moved instance's
    /// re-cut, a rebuild) or a capture landing (its age restarts). The view
    /// re-uploads its quads on a move (and on the age ramp's own clock, frame()).
    unsigned long long photonGeneration() const { return mPhotonGeneration; }
    /// The cache's frame counter (a card's age is counted in it).
    unsigned long long frame() const { return mFrame; }
    /// TEST AND TOOL: one card texel, all five layers, through an
    /// AsyncTextureTicket (flushCommands first).
    bool readTexel(NodeId node, unsigned card, float u, float v, CardSample &out) const;
    /// TEST AND TOOL: every resident card's lit radiance, whole (Scene::readCardRadiance): one download of the Radiance
    /// layer (flushCommands first), sliced per card.
    bool readRadiance(std::vector<CardRadiance> &out, unsigned long long &cacheFrame) const;
    /// TEST AND TOOL: every face's demand under the measuring arm cards.demandCount (Scene::readCardFaceDemand).
    bool readFaceDemand(std::vector<CardFaceDemand> &out, unsigned long long &cacheFrame) const;
    /// TEST AND TOOL: what the cache holds AT A WORLD POINT on a surface whose
    /// outward normal is `normal` — the question the ray job's read asks at a
    /// hit (jah_rq_card.glsl, the GPU port), answered here on the CPU as its
    /// reference (gi.card_read_parity).
    ///
    /// It is Lumen's own order: take the cards whose outward
    /// axis faces the normal, project the point into each with three dot
    /// products (the cards are captured in WORLD space, so there is no
    /// per-instance matrix), reject a card the point falls outside, reject one
    /// whose stored depth disagrees with the point's own distance from the card
    /// plane by more than a texel or two (this is what stops a card being read
    /// THROUGH a wall), and keep the one that faces the normal most squarely.
    /// `onlyNode` (0 = every card) restricts the pick to one instance's cards —
    /// the scope the ray job's read has (it knows the hit instance). The ray
    /// job's port is rayquery/include/jah_rq_card.glsl; this stays as its test
    /// reference (gi.card_read_parity).
    bool readAt(const Ogre::Vector3 &world, const Ogre::Vector3 &normal, CardSample &out,
                NodeId onlyNode = 0) const;
    /// TEST AND TOOL: every resident card's every layer as a PNG.
    bool dump(const std::string &prefix, std::string &err) const;

    /// THE ONE INVALIDATION DOOR the rest of the engine knocks on. It THROWS
    /// THE AFFECTED CARDS BACK ON THE QUEUE and nothing else — never a rebuild,
    /// never a reallocation, so a hover preview costs the cache the cards of
    /// the object under the mouse and not one texel more.
    ///
    /// (Everything ELSE the cache must notice arrives through the per-frame
    /// candidate list: an item that was destroyed, hidden, made a mover or
    /// re-classified simply stops being offered, and an item that MOVED fails
    /// the transform test. There is no "the node went away" door to forget to
    /// call, which is the shape a cache beside four others wants.)
    /// A material changed: the cards of every instance WEARING it go back on
    /// the queue, and nothing else does. Precise rather than generation-wide,
    /// because "a hover preview costs the object under the mouse" is the whole
    /// point of the model MATERIAL-SWAP-GI-1 built.
    void noteMaterialChanged(MaterialId material);
    /// The scene's in-frame answers and the ray tier's trace (PHOTON-CARDS-4,
    /// ATOM-S3-CARDCAP); set once by the scene that owns the cache, which exists
    /// only where rays run (OgreScene::updateSurfaceCache).
    void setMoverHooks(const CardMoverHooks &hooks) { mMoverHooks = hooks; }

    Ogre::CompositorWorkspace *workspace() const { return mWs; }
    /// THE TWO BUFFERS THE RAY JOB'S CARD READ BINDS (rq_reflect.comp through
    /// jah_rq_card.glsl; see `syncBuffers`). `cardBuffer` holds one 80-byte
    /// record per allocated card, in the exact layout the shader reads;
    /// `instanceBuffer` is indexed by the ITEM SLOT the TLAS already carries as
    /// `instanceCustomIndex`, and each entry is (its first face grid's entry, its grid count, 0, 0) - the grids after
    /// the demand region (CardGrid.h, jah_rq_card_bindings.glsl).
    Ogre::UavBufferPacked *cardBuffer() const { return mCardBuffer; }
    Ogre::UavBufferPacked *instanceBuffer() const { return mInstanceBuffer; }
    /// How many card records the buffer currently describes, and how many
    /// instance slots the instance table holds.
    unsigned cardRecords() const { return mCardRecords; }
    unsigned instanceSlots() const { return mInstanceSlots; }
    /// ...and the two atlas layers the read samples: the captured Depth (the
    /// through-the-wall test) and the lit Radiance.
    Ogre::TextureGpu *depthLayer() const { return mAtlas[unsigned(CardLayer::Depth)]; }
    Ogre::TextureGpu *radianceLayer() const { return mRadiance; }
    /// THE VIEW TERM'S FIVE (PHOTON-CARDS-5, jah_card_view.glsl): what the read
    /// needs besides the Radiance to restore the diffuse lobe's view term at a
    /// ray's own direction — the Indirect layer (the cached irradiance, the
    /// diffuse indirect half kD pi ( 1 - Es-bar ) times it) and the FLAT layer (what is the
    /// same from every direction: the emissive and the specular lobe's
    /// re-emission, ENGINE-POLISH-PHOTON-1 stage 3 — outside the diffuse view
    /// restore), the ShadowRough layer (the roughness), and the Albedo and
    /// Normal layers (the stored normal, and in their alpha the texel's mean
    /// light direction the relight writes), and the SPECULAR layer (F0 and kS:
    /// the movers' gate cuts the lobe's indirect share with it, which the Flat
    /// term holds, and the lights' lobe reads it), and the SUNVIS layer (the sun's visibility
    /// the read's specular lobe of the sun takes, PHOTON-3). In the order
    /// jah_rq_card_bindings.glsl declares them from JAH_CARD_VIEW_BINDING_BASE.
    static constexpr unsigned kViewLayers = 7u;
    /// ...the SunVis layer's place among them (RGBA32_UINT: its binding is a usampler).
    static constexpr unsigned kViewSunVis = 6u;
    void viewLayers(Ogre::TextureGpu *out[kViewLayers]) const {
        out[0] = mIndirect;
        out[1] = mFlat;
        out[2] = mAtlas[unsigned(CardLayer::ShadowRough)];
        out[3] = mAtlas[unsigned(CardLayer::Albedo)];
        out[4] = mAtlas[unsigned(CardLayer::Normal)];
        out[5] = mAtlas[unsigned(CardLayer::Specular)];
        out[kViewSunVis] = mSunVis;
    }
    /// The item slot of a node's instance, or -1 when it holds no cards.
    long itemSlotOf(NodeId node) const;
    /// THE SUN THE CARDS STORE THE VISIBILITY OF (cardSun: the first visible shadow-casting
    /// directional light): the ray tier flags it in its light table, so the card read's specular
    /// lobe of the sun takes the texel's SunVis term (PHOTON-3).
    const Ogre::Light *readersSun() const { return cardSun(); }
    /// Is a capture executing right now? The Hlms listener's pass property
    /// (`jah_card_capture`) is set from this and from nothing else.
    static bool capturing();
    /// THE DEMAND'S DUE (R3 (b)): the frames from a reader's rest frame to the read-back that carries its stamps - the
    /// read-back's period (kDemandReadEvery) + the ring's lag (the dynamic buffer multiplier + 1) + the issue frame's one.
    /// A reader's DEMAND SPAN is its rest indices [1, L] with L = N + this (PHOTON-7 stage 10, the per-reader snapshot).
    static unsigned demandDueFrames();
    /// THE DEMAND WINDOW, ONE FORMULA (PHOTON-7 stage 5's read W3, stage 10's empty demand, stage 10-3's liveness fix):
    /// open at cache frame `frame` after the change at `change` while no reader has stamped since it and the frame is
    /// within S + the period + `lag` of it, or while a reader r's first stamp since it fell within S + the period of the
    /// change, its newest has not passed that first by S and the frame is within S + the period + `lag` of that first.
    /// refreshResidency decides by it; tests/support/owed_rows.py's judge mirrors it line for line on the published
    /// inputs (CardCacheStatus::demandChangeFrame, demandFirst, demandNewest, demandOpenLag, demandReadEvery).
    static bool demandWindowOpen(unsigned long long frame, unsigned long long change, const unsigned long long first[2],
                                 const unsigned long long newest[2], unsigned long long settleS,
                                 unsigned long long every, unsigned long long lag);

    /// THE BATCH'S HOOKS (OgreSurfaceCache.cpp, "The batch, as Ogre's frame
    /// executes it"): the frame-head flag reset, the timing, the per-pass
    /// subject grant, and the copies after the last pass.
    void allWorkspacesBeforeBeginUpdate() override;
    void workspacePreUpdate(Ogre::CompositorWorkspace *) override;
    void passPreExecute(Ogre::CompositorPass *) override;
    void passPosExecute(Ogre::CompositorPass *) override;
    void workspacePosUpdate(Ogre::CompositorWorkspace *) override;
    /// PHOTON_UPDATE (photon/PhotonComponent.h): the frame's card work after the capture
    /// workspace — the batch's movers term and the still sun trace (traceSun), the
    /// batch's close, the relight and the table — recorded by the component's photon_update
    /// pass (the GI workspace that follows the capture's). Nothing on a frame the capture
    /// workspace did not finish (a capture that threw).
    void photonUpdate();
    bool photonUpdateOwed() const { return mPosUpdated; }
    /// THE SUN TRACE'S CPU (ENGINE-UPGRADE-U4 stage 1, premise P1; inspect::SceneEcho::traceSun): the last traceSun
    /// call's whole time on the render thread, the still casters' moves it took, the cards it held, the frame it ran
    /// in and how many calls ran.
    struct TraceSunCost {
        double micros = 0.0;
        unsigned casterMoves = 0u, cards = 0u;
        unsigned long long frame = 0ull, calls = 0ull;
        /// THE STILL CASTERS' HIT SET of the call (step 1): the cards a moved still caster's old or new footprint
        /// shades, as a count and a digest of the per-card mask (FNV-1a over the card indices in order) — what a
        /// faster search must reproduce exactly.
        unsigned casterHits = 0u;
        unsigned long long casterHitDigest = 0ull;
        /// THE GRID'S GUARD (the arm "cards.sunGridParity", gi.trace_sun_cost): calls checked against the exhaustive
        /// search of every footprint against every card, and the cards whose result differed (0 is the law).
        unsigned long long parityChecks = 0ull, parityMisses = 0ull;
        /// ...of `micros`: the scene's moves frame (the hook: PhotonComponent::cardMoverFrame, the producer of the
        /// moves and the movers) and step 1 (the still casters' search, their footprints included).
        double hookMicros = 0.0, stepOneMicros = 0.0;
        /// ...and the movers' searches: step 3 (the changed footprints' cards, with the grid they build) and step 3b
        /// (the pending cards a current footprint reaches); the rest is the step-2 bookkeeping, the trace's records and
        /// the relight hand-off.
        double step3Micros = 0.0, step3bMicros = 0.0;
        /// ...and the rest, named (U4 decision 12.3): step 1b (the still trace of the stale cards the hits made pending
        /// — the per-hit term), step 2 (the movers' changed boxes), step 4 (the trace list's order and the budget's pick)
        /// and the movers' trace job (recorded, with the relight hand-off).
        double stillMicros = 0.0, step2Micros = 0.0, step4Micros = 0.0, traceJobMicros = 0.0;
        /// The cards the call's grids held apart (`wide`: wider than the cells' bound, or not finite) — the most of
        /// its grids, so a row can say its wide path ran.
        unsigned wideCards = 0u;
    };
    const TraceSunCost &traceSunCost() const { return mTraceSunCost; }

private:
    struct InstanceRec {
        NodeId node = 0;
        size_t itemSlot = size_t(-1);
        Ogre::Item *item = nullptr;
        MaterialId material = 0;    ///< what it WEARS, for the material hook
        bool seen = false;          ///< present in this frame's candidate list
        unsigned firstCard = 0u, cardCount = 0u;
        /// THE TRANSFORM SIGNATURE, whole: the world box AND the frame the
        /// cards were cut in. A turn leaves the box alone and moves every card.
        Ogre::Vector3 centre;
        Ogre::Vector3 halfSize;
        Ogre::Quaternion rotation;
        Ogre::Vector3 scale{ 1.0f, 1.0f, 1.0f };
    };

    // ---- the atlas + the page allocator -----------------------------------
    bool makeAtlas(std::string &err);
    bool makeWorkspace(std::string &err);
    /// One card, one (u, v) in [0, 1], five layers, through an
    /// AsyncTextureTicket. The one place a card parameter becomes an atlas
    /// texel — see its body for the v flip, which lives there and nowhere else.
    bool sampleCard(const CardRec &card, float u, float v, CardSample &out) const;
    /// Cuts `size` square texels out of the atlas. The allocator is a free list
    /// of PAGES plus a free list per sub-page size, which is the whole of
    /// Lumen's rule at this phase: a full page for anything at `kCardPageSize`,
    /// a quadtree split inside one page for anything smaller.
    bool allocRect(unsigned size, unsigned &x, unsigned &y);
    void freeRect(unsigned x, unsigned y, unsigned size);

    // ---- residency + capture ----------------------------------------------
    void refreshResidency(const CardSceneView &view);
    void releaseInstance(size_t idx);
    /// THE INSTANCE'S LAYOUT: every card its mesh's list cuts, in WORLD space at the candidate's transform (`index` its
    /// place, `bucket` its face), none allocated.
    void layoutCards(const CardSceneView::Candidate &cand, std::vector<CardRec> &out) const;
    /// THE ATLAS MADE TO FIT (5-2's compaction): the least-used sub-cut page whose cards the other pages cutting its
    /// size can hold is emptied into them (each moved card re-captured where it lands), so a set whose page demand fits
    /// fits. False when no page can be freed that way.
    bool compactOnePage(std::vector<std::vector<CardRec>> &cards, unsigned long long roots);
    /// Can an arrival be given room this frame without an eviction (a free slot, or a page compaction could empty)?
    bool atlasHasRoom() const;
    /// The demand read-back: issued every kDemandReadEvery frames, taken a fixed lag later; and the head (the frame's
    /// stamp, the count arm) uploaded every frame.
    void issueDemandRead();
    void uploadDemandHead();
    /// Aims batch slot `slot`'s camera at `card` (the pass bound to it runs
    /// later this frame, inside Ogre's own workspace update) and fits the
    /// pass's viewport to the card's texels.
    void aimCamera(const CardRec &card, unsigned slot);
    /// THE LIT CARD: plans this frame's relight list under the light budget
    /// (update), and records the job over it (workspacePosUpdate, after the
    /// capture's copies, with the frame's lights).
    void planRelights(const CardSceneView &view);
    /// THE REQUEST-ONLY CAPTURE SLOT (SHADER-SYSTEM-1 stage 7, item 2 (A)): with no real batch, while a card reader is
    /// owed, in a scene whose captures compile in the background, ONE item a frame from the scene's offer
    /// (CardSceneView::requestCandidates) whose capture key (its sub-items' Hlms hashes) has not yet drawn with nothing
    /// missing: its first card's capture is drawn so its permutations are asked for, in the ahead class; nothing is
    /// copied, no card is marked, no residency moves.
    void planRequestOnly(const CardSceneView &view);
    void relightCards();
    /// THE RELIGHT's TWO JOBS BOUND (SHADER-REDS: one binding for the relight's dispatch and its request ahead): CardLight's
    /// properties (the cascades, the gather layer, the cloud field), its textures, UAVs and constant buffer, and
    /// CardSensitivity's slots (`sensBound`: the job found) - what their permutations and descriptor sets read; the
    /// counts a dispatch owes are its caller's. releaseRelightJobs unbinds them.
    void bindRelightJobs(unsigned numCascades, bool &gatherBound, bool &sensBound);
    void releaseRelightJobs(bool gatherBound, bool sensBound);
    /// THE RELIGHT's JOBS ASKED AHEAD (SHADER-REDS, the lead's ruling 2026-11-30; planRequestOnly's pattern): a cache
    /// whose captures compile in the background and whose cards were never relit asks the background compiler for the
    /// relight's two jobs and the card-to-card accumulation at the scene's properties now, nothing dispatched - asked
    /// again only while a request is pending or when the key (the cascades, the gather layer, the cloud field) moves.
    void requestRelightJobs(unsigned numCascades);
    unsigned mAskedRelightKey = ~0u;   ///< the key whose three jobs were all built (~0u: none)
    /// THE SUN ON THE CARDS, in the frame after the capture's copies and before the
    /// relight: the still world's term (the batch just captured, and the cards a
    /// sun change or a moved still caster made stale) and the movers' (the cards
    /// their sun-projected footprints reach) — records both traces and hands the
    /// traced and the retired cards to the relight.
    void traceSun();
    /// The still trace's lift for `card`: its level's bound + its depth quantum (CardSample::sunLift).
    float sunLiftOf(const CardRec &card) const;
    /// The first visible shadow-casting directional light of the scene's one light
    /// list (SceneLightList.h; the relight's sun, the traces' direction), or null.
    const Ogre::Light *cardSun() const;
    /// Rebuilds the two GPU tables from `mCards` / `mInstances` and uploads
    /// them. Called only when the ALLOCATION changed — never per capture.
    /// True when the TABLES were written (the allocation changed); false when only the frame's demand stamp was (the
    /// at-rest constant) - the monitor's cards.tables rows file on the first (PHOTON-7's naming step).
    bool syncBuffers();
    /// The tables need no write this frame (nothing dirty, the slots covered): syncBuffers would only stamp the demand.
    bool tablesCurrent() const;

    Ogre::SceneManager *mSceneMgr = nullptr;
    bool mBuilt = false;

    Ogre::TextureGpu *mAtlas[kCardLayers] = {};
    Ogre::TextureGpu *mScratch[kCardLayers] = {};
    Ogre::TextureGpu *mScratchDepth = nullptr;
    /// THE RADIANCE: written by the `Jahshaka/CardLight` job (a UAV,
    /// never a render target, never a copy destination).
    Ogre::TextureGpu *mRadiance = nullptr;
    std::string mRadianceFormatName;
    /// The relight job and its two per-frame tables: the cards to relight
    /// (272 bytes each) and the frame's lights in world space (a 16-byte count, each
    /// relight slot's own list, then 144 bytes a light: OgreSurfaceCache.cpp kListWords).
    Ogre::HlmsComputeJob *mLightJob = nullptr;
    Ogre::UavBufferPacked *mRelightBuffer = nullptr;
    Ogre::UavBufferPacked *mLightBuffer = nullptr;
    unsigned mLightCapacity = 0u;            ///< the light records mLightBuffer holds (it grows to a frame's slots)
    std::vector<unsigned> mRelight;          ///< this frame's relight list: indices into mCards
    std::vector<Ogre::Aabb> mRelitBoxes;     ///< relitInstanceBoxes(): the departed and compacted cards' instances
    std::vector<unsigned> mRelitInstances;   ///< ...their instance indices (the late relights' filter)
    std::vector<RelitBox> mLateRelitBoxes;   ///< takeLateRelitBoxes()
    /// ...and each entry's mode (JahCardLight_cs.glsl): 1 march the indirect,
    /// 0 read it back, 2 none yet.
    std::vector<unsigned> mRelightMode;
    /// THE CACHED INDIRECT HALF (a UAV, RGBA16F like the radiance - REDS-1), per channel:
    /// the diffuse half where the channel has a diffuse albedo, the specular lobe's
    /// indirect share where it has none (kD = 0: a metal) - so a relight recovers the
    /// irradiance and re-emits both lobes from it (ENGINE-POLISH-PHOTON-1 stage 3);
    /// the chain's parameter block, and this frame's chain.
    Ogre::TextureGpu *mIndirect = nullptr;
    /// THE FLAT TERM (a UAV, the radiance's format, ENGINE-POLISH-PHOTON-1 stage 3):
    /// the emissive plus the specular lobe's re-emission of the GATHERED light (its
    /// hemispherical integral) - what a texel sends the same way to every direction. The
    /// lights' lobe is evaluated at the read, toward each ray (PHOTON-3). The read adds
    /// it outside the diffuse view restore; the Radiance holds it too. +16 MB at 2048 square.
    Ogre::TextureGpu *mFlat = nullptr;
    /// THE SUN'S VISIBILITY AT THE TEXEL (PHOTON-3 stage 2; a UAV, R8): the still world's traced
    /// term times the movers' and the cloud sheet's, as the relight shades the texel - the weight
    /// the read's specular lobe of the sun takes (every light's lobe is evaluated at the read,
    /// toward its own ray: jah_rq_card_lights.glsl). +4 MB at 2048 square.
    Ogre::TextureGpu *mSunVis = nullptr;
    /// THE MOVERS' VISIBILITY (PHOTON-CARDS-4): R8 over the atlas, written by the
    /// ray tier's trace (rq_card_movers.comp), read by the relight where the card
    /// is `moverTraced`. +4 MB at 2048 square.
    Ogre::TextureGpu *mMoverVis = nullptr;
    /// THE OPEN FRACTION (PHOTON-7 11-2 (5), jah_card_open.glsl): RGBA8 over the atlas - ( 1 - f, the open centroid's
    /// offset u, v, written ) - the still trace writes it at each capture, the traces, the gather and the relight read it
    Ogre::TextureGpu *mOpen = nullptr;
    /// THE GATHER LAYER (PHOTON-7 stage 10, 10-2a): the cards' indirect irradiance by TLAS rays (rq_card_gather.comp),
    /// RGBA16F at the atlas's size, made the first time the ray tier gathers, and read by the relight's mode bit 4.
    Ogre::TextureGpu *mGather = nullptr;
    /// THE BOUNCE's MOMENTS (RG16F, 16 MB, once for both eyes): a texel's visits and its samples' deviation; made with the
    /// first visit, or as its jobs are asked ahead.
    Ogre::TextureGpu *mBounceMoments = nullptr;
    bool mBounceAsked = false;   ///< the jobs of a visit, asked ahead of the first, were all built
    unsigned long long mBounceVisits = 0ull, mBounceRestarts = 0ull, mBounceWork = 0ull;
    unsigned long long mBounceMet = 0ull, mBounceChanges = 0ull;   ///< cards a scene change met; the changes at the last visits
    unsigned mAreaLights = 0u;   ///< the scene's, as a visit is charged for them (cards::callsARay)
    unsigned long long largestVisit() const;   ///< the charge of the largest resident card's visit (0: no card)
    unsigned mBounceAtCap = 0u;   ///< frames every resident card has had a whole cap of visits since the last change
    unsigned leastBounceVisits() const, leastSinceChange() const;
    std::vector<float> mVisitCpu;
    void bounceCards();
    bool ensureGatherLayer();
    std::vector<float> mGatherCpu;
    unsigned long long mGatherWaits = 0ull;
    /// the indirect listings card to card (10-2c), and those an overflowed read list's geometric bound took part in
    unsigned long long mIndirectByCards = 0ull, mIndirectByBound = 0ull;
    /// ...and the listings a later march had answered already (R3: dropped, never a re-march)
    unsigned long long mIndirectAnswered = 0ull, mReportsDropped = 0ull;
    /// THE FRAME'S ONE REPORT (PHOTON-7 stage 10, the stranded listings): every accumulation of a frame (the voxels' and
    /// the card-to-card) writes into the one report, and endIndirectFrame only marks it PENDING; flushReport issues its
    /// read-back once - before the next frame's clear, or at the cache's next frame - so a frame takes one ring slot,
    /// never two (two a frame filled the ring and dropped reports, and a dropped report STRANDS its listed cards: their
    /// GPU flag stays set until their next march, so no later frame lists them again - gi.card_lamp_shadow (2)).
    bool mReportPending = false;
    unsigned long long mReportPendingHost = 0ull, mReportPendingCache = 0ull;
    void flushReport();
    /// THE READERS' THRESHOLD (PHOTON-7 stage 10, R3 (a) applied to every reader): the relight frames that moved a texel
    /// by a code since its last report (JahCardLight_cs.glsl's frame word, read back with the report) or could not be
    /// measured (counted at once: a relight with no gather layer bound, a report not issued) - `mVisibleRelights`; those
    /// whose every texel stayed under a code - `mSubQuantumRelights`; the newest reading's largest move in codes (-1 a
    /// non-finite move) and its cache frame. `mRelitMeasured`: this frame's relight wrote the words (the gather layer
    /// bound); `mMovesOwed`: the frame's report ticket is to carry them.
    unsigned long long mVisibleRelights = 0ull, mSubQuantumRelights = 0ull, mUnmeasuredRelights = 0ull;
    /// The last rest decision's room and arrivals (CardCacheStatus::decision*).
    unsigned long long mDecisionUsed = 0ull, mDecisionFree = 0ull;
    unsigned mDecisionAdmitted = 0u, mDecisionRefused = 0u;
    std::vector<CardCacheStatus::Refused> mDecisionRefusedCards;
    float mMoveCodesLast = 0.0f;
    unsigned long long mMoveCodesFrame = 0ull;
    bool mRelitMeasured = false, mMovesOwed = false;
    /// the cards the rest's drain removed (10-2d: read by no view reader at the pose; R3 (b): at the rest's one decision)
    unsigned long long mRestDrained = 0ull;
    /// THE REST'S ONE DECISION (PHOTON-7 stage 10, R3 (b)): taken for the current demand change, and how many were taken.
    bool mRestDecided = false;
    unsigned long long mRestDecisions = 0ull;
    /// THE REST DEMAND'S WINDOW: each reader's rest start in cache frames (0: since the change) and the frame its stamps
    /// have landed by (a read-back's period + lag + 1 past the rest's completion; 0: not complete yet).
    unsigned long long mRestStart[2] = { 0ull, 0ull }, mRestDue = 0ull;
    unsigned mDecisionReaders = 0u;   ///< the readers active when the rest decision armed (CardCacheStatus::decisionReaders)
    /// THE WINDOW'S ONE DRAIN (R3, the lead's Q2): taken for the current change (the cards no reader read in the S-frame
    /// window leave once, when it closes), and how many drained a card.
    bool mWindowDrained = false;
    unsigned long long mWindowDrains = 0ull;
    /// A CARD LEFT since the cards were last all re-marched (an eviction or a drain): its readers read the voxels there
    /// now, so at the window's drain and at the rest's decision every resident card's indirect is re-marched once.
    bool mDeparted = false;
    /// THE ROOT RING (R3 (c)): the moves the cards' work traces to - kind ('a' an arrival, 'd' the rest's decision, 'v' the
    /// voxel store's move, 'r' a region, an overflow, a material or any other cause) and the cache frame it was born at. A card holds a bit per
    /// root; a slot is reborn after 64 births (the roots name the work for the judge - the monitor's - and decide
    /// nothing). Each plan frame's relit cards' roots and deepest round are kept for the accumulation that reads their
    /// moves (harvestIndirectReports: a fixed lag later), and the last plan's are published (CardCacheStatus::workRoots).
    struct Root { char kind = 0; unsigned long long frame = 0ull; };
    Root mRoots[64];
    unsigned mRootNext = 0u;
    unsigned rootBit(char kind, unsigned long long frame);
    struct FrameRoots { unsigned long long frame = ~0ull, roots = 0ull; unsigned round = 0u; };
    FrameRoots mFrameRoots[512];
    unsigned long long mPlanRoots = 0ull;
    unsigned mPlanRound = 0u;
    CardMoverHooks mMoverHooks;
    /// Each mover's footprint box as last traced (its OLD footprint when it
    /// moves), by node.
    std::unordered_map<NodeId, std::pair<Ogre::Vector3, Ogre::Vector3>> mMoverLast;
    std::vector<CardMoverBox> mMovers;
    Ogre::Vector3 mMoverSun = Ogre::Vector3::ZERO;
    Ogre::Vector3 mViewerPos = Ogre::Vector3::ZERO;
    std::vector<float> mMoverCpu;
    /// This frame's relight additions from the movers (card index, mode).
    unsigned mMoverTracedLastFrame = 0u, mMoverTexelsLastFrame = 0u, mMoverPending = 0u,
             mMoverPendingAge = 0u;
    unsigned long long mMoverTraces = 0ull, mMoverRetired = 0ull;
    /// THE STILL TERM (ATOM-S3-CARDCAP): the sun it was last traced towards (ZERO =
    /// no sun), whether the sun moved last frame (`invalidSun` counts gestures),
    /// the records, and the counters CardCacheStatus names.
    Ogre::Vector3 mStillSun = Ogre::Vector3::ZERO;
    bool mStillSunKnown = false;
    bool mSunMovingLastFrame = false;
    std::vector<float> mStillCpu;
    float mStillCpuMs = 0.0f;   ///< the still trace's CPU this frame (in captureMs with a batch)
    TraceSunCost mTraceSunCost;
    CardSunGrid mSunGrid;
    /// THE TRACE'S SCRATCH (U4 stage 3, decision 11 e): every per-call list traceSun builds, kept between calls and
    /// cleared, never re-allocated (the grid's own storage already is).
    struct TraceScratch {
        std::vector<CardSunFootprint> cardFp, reach;
        std::vector<char> cardFpHave, hit, inside, reachedBy;
        std::vector<unsigned> landedCards, filedCards;
    } mTrace;
    /// The arms "cards.sunGridParity" and "cards.nullMove" as the frame latched them (the owner sets them before each
    /// trace).
    bool mSunGridParity = false, mNullMove = false, mDirectOnly = false, mFixedDirections = false;
public:
    void setSunGridParity(bool on) { mSunGridParity = on; }
    void setNullMove(bool on) { mNullMove = on; }
    /// THE NEW PHOTON's CARDS (photon/PhotonModule.h on; set before update): every relight stores the DIRECT half alone, no
    /// indirect is gathered, and a card so relit since its capture carries kGpuCardDirect, the new read's validity.
    void setDirectOnly(bool on) { mDirectOnly = on; }
private:
    /// THE NEW PHOTON's SCHEDULE (photon/cards/CardSchedule.h): the direct work of the frame - captures, relights, sun traces -
    /// chosen before it (scheduleDirect: mBatch and mPlanned); what the frame's own regions add after it (chargeDirect, false:
    /// no room); the visits in what is left (bounceCards).
    void staleSet(const CardSceneView &view);
    void scheduleDirect();
    bool visitOwed(const CardRec &c) const { return c.size && c.directValid && !c.queued; }
    bool chargeDirect(unsigned idx, unsigned sunRays, bool force = false);
    unsigned long long directCallsOf(const CardRec &c, unsigned sunRays) const;
    float eyeDistance(const CardRec &c) const;
    unsigned mostBounceWait() const;
    void noteCharge(unsigned long long calls);
    /// THE CHARGE AGAINST THE GPU's COUNT: each of the last frames' charge and what its jobs counted, judged once all have landed.
    void readCallCounts();
    /// ...and `debited` what it added to mCallDebt, the calls past their charges the direct work still owes; mCallPay this frame's part.
    struct FrameCalls { unsigned long long frame = 0ull, charge = 0ull, calls = 0ull, budget = 0ull, openTexels = 0ull, debited = 0ull, visitExcess = 0ull; };
    unsigned long long mCallDebt = 0ull, mCallPay = 0ull, mVisitExcess = 0ull;   ///< ...the last: what the frame's visits may cost past their charge
    static constexpr unsigned kCallFrames = 8u;
    FrameCalls mFrameCalls[kCallFrames];
    std::vector<CardCallCount> mCallsLanded;
    CardCacheStatus::CallCounts mCallCounts;
    std::vector<unsigned> mPlanned;
    Ogre::Vector3 mEyes[2] = { Ogre::Vector3::ZERO, Ogre::Vector3::ZERO };
    unsigned mFarVisits = 0u;                 ///< the far cache's a frame (FarTrace)
    std::vector<Ogre::Aabb> mFarRestart;
    bool mFarRestartAll = false;
    unsigned mEyeCount = 1u, mTraceBudget = 0u;
    unsigned long long mDirectBudget = 0ull;   ///< the budget less the visits' floor (cards::directBudget) and the debt paid
    unsigned long long mCharge = 0ull, mChargeMax = 0ull, mChargeCardMax = 0ull;
    /// The bounce's marks of each slot's six faces, the newest and the one before, its clock, and a round of visits in frames.
    std::vector<unsigned long long> mBounceMarks, mBouncePrev;
    unsigned long long mBounceNewest = 0ull;
    unsigned mBounceRound = 1u, mDirectRound = 1u;
    unsigned bounceWindow() const { return mDemandWindow + 2u * mBounceRound; }
    /// A stamp that still wants its card: within `window` frames of its reader's clock, and on the new Photon any since the last
    /// change of the pose or the scene - its readers draw for ever, and a face read once in a hundred frames would come and go.
    bool wantedStamp(unsigned long long stamp, unsigned long long newest, unsigned long long window) const {
        return stamp && (stamp + window >= newest || (mDirectOnly && stamp > mDemandChangeFrame));
    }
    bool mAtlasOver = false, mDemandLanded = false;   ///< the cards wanted are more than the pages hold; a read-back landed this frame
public:
    void setFixedDirections(bool on) { mFixedDirections = on; }   ///< the arm "cards.fixedDirections"
private:
    unsigned mStillTracedLastFrame = 0u, mStillTexelsLastFrame = 0u, mStillPending = 0u;
    unsigned long long mPaidUntraced = 0ull;
    unsigned long long mStillTraces = 0ull, mInvalidSun = 0ull, mCasterRetraces = 0ull;
    Ogre::UavBufferPacked *mGiBuffer = nullptr;
    std::vector<float> mGiCpu;
    Ogre::PhotonVoxelLighting *mVct = nullptr;
    unsigned mIndirectRays = 16u;   // CardSceneView::indirectRays
    float mRayLastShell = 0.0f;     // CardSceneView::rayLastShell, metres
    /// This frame's cloud shadow (CardSceneView's), for the relight.
    Ogre::TextureGpu *mCloudField = nullptr;
    float mCloudMap[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    float mCloudSun[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    /// The scene's SH for the GI-off environment half (CardSceneView::ambientSh).
    float mAmbientSh[27] = {};
    bool mIndirectMovingLastFrame = false;
    unsigned mIndirectBudget = 0u;
    unsigned mIndirectLastFrame = 0u, mIndirectTexelsLastFrame = 0u;
    unsigned long long mIndirectRelights = 0ull;
    unsigned long long mInvalidIndirect = 0ull;
    bool mIndirectOnLastRelight = false;
    /// The lights reaching the last relight's cards, the most one card's list could not hold (past
    /// cardlights::kCardLights) over the cache's life, and whether the cache has said so.
    unsigned mLightsInRange = 0u;
    unsigned mLightsDropped = 0u;
    bool mLightsDroppedLogged = false;
    std::vector<float> mRelightCpu, mLightCpu;
    bool mRadianceMovingLastFrame = false;
    /// THE INDIRECT HALF'S STALE SET (accumulateIndirect): the resident cards' boxes and slots (two vec4 a record, synced
    /// with the table), the per-slot state (4 words a 16-texel cell of the atlas), the report (its count, then slots),
    /// its read-backs (a ring at a fixed lag of host frames), the two jobs, the frame the report was cleared in, and the
    /// slot each card holds (the report's map back).
    Ogre::UavBufferPacked *mCardBoxBuffer = nullptr;
    Ogre::UavBufferPacked *mCardSlotState = nullptr;
    Ogre::UavBufferPacked *mCardReport = nullptr;
    Ogre::UavBufferPacked *mCardCluster = nullptr;   ///< a cascade's clusters' largest moves (the reduce's output)
    /// THE CARD-TO-CARD RE-LISTING (PHOTON-7 stage 10, 10-2c): per atlas slot the largest change of the card's radiance
    /// at this frame's relight and the frame's largest past the last slot (JahCardLight_cs.glsl writes them, the
    /// accumulation's mode 3 reads them, its mode 4 clears them: a move is one frame's) - and, at the ray tier, THE READ
    /// LISTS: per slot the cards its last TLAS gather read and the largest share of a texel's rays each answered
    /// (rq_card_gather.comp's blocks of kCardReadsBlock words).
    Ogre::UavBufferPacked *mCardMoves = nullptr;
    Ogre::UavBufferPacked *mCardReads = nullptr;
    /// THE FRAME the plan ran in (CardSceneView::frame): the accumulation's report is cleared once a frame by it.
    unsigned long long mPlanFrame = 0ull;
    /// this frame's captures, kept from the plan for the relight (the arrivals: the accumulation's mode 3 takes eight)
    std::vector<unsigned> mFreshCards;
    static_assert(kCaptureBatch <= 8u, "the card-to-card accumulation takes a frame's arrivals eight at most");
    /// The card-to-card accumulation could not run (its job building): every card's indirect listed (the overflow rule).
    void cardToCardMoves(bool shaderReadyRelight);
    /// THE CARD-TO-CARD ACCUMULATION's BUFFERS BOUND (one binding for its dispatch and the relight's request ahead);
    /// releaseAccumJob unbinds the job's five buffers (every caller's).
    void bindCardToCard(bool cardsRead);
    void releaseAccumJob();
    std::vector<float> mCardBoxCpu;
    struct ReportTicket {
        Ogre::AsyncTicketPtr ticket;
        unsigned long long frame = 0ull;
        unsigned long long cacheFrame = 0ull;   ///< the cache's own frame of the issue (the roots' clock, R3 (c))
        bool carriesMoves = false;              ///< it carries its frame's relight move words (the readers' threshold)
        /// ...and the instances those relights lit (PHOTON-7 stage 8B, B1): listed as the changed-region list's Card kind
        /// when the report reads them VISIBLE (a texel moved a code), dropped when every texel stayed under one
        std::vector<RelitBox> boxes;
    };
    /// THE RELIT INSTANCES WHOSE VISIBILITY IS STILL OWED (PHOTON-7 stage 8B, B1; R3 (a)'s display quantum applied to the
    /// gather's cells): the plan's relit boxes wait for the report that measures their moves; listed at once wherever no
    /// report will measure them (unmeasured, dropped) - listPendingRelits.
    std::vector<RelitBox> mPendingRelitBoxes;
    void listPendingRelits() {
        mLateRelitBoxes.insert(mLateRelitBoxes.end(), mPendingRelitBoxes.begin(), mPendingRelitBoxes.end());
        mPendingRelitBoxes.clear();
    }
    static constexpr unsigned kReportSlots = 8u;
    ReportTicket mReportReadings[kReportSlots];
    unsigned mReportNextIssue = 0u, mReportNextTake = 0u;
    Ogre::HlmsComputeJob *mAccumJob = nullptr;
    Ogre::HlmsComputeJob *mSensJob = nullptr;
    unsigned long long mAccumClearFrame = ~0ull;
    bool mAccumRan = false;
    std::vector<int> mSlotCard;
    unsigned long long mIndirectReported = 0ull, mIndirectByRegion = 0ull, mIndirectOverflows = 0ull;
    bool ensureIndirectBuffers();
    /// The relight's light buffer, made (empty) before a trace binds it (rq_card_movers.comp binds it in every mode),
    /// and grown to hold `lights` records (the relight's frame slots).
    Ogre::UavBufferPacked *ensureLightBuffer(unsigned lights = 0u);
    /// THE LAMPS' TRACE (PHOTON-7 stage 5, 5-3): its records (the relight's, the lift in float 3), and its counts.
    std::vector<float> mLampCpu;
    unsigned long long mLampTraces = 0ull;
    unsigned mLampTracedLastFrame = 0u;
    /// The most lamps that reached one relit card, and the largest share of a card's direct its table could not hold
    /// (past its 16), since the cache was built.
    unsigned mCardLampsMax = 0u;
    float mLampOverflowShareMax = 0.0f;
    unsigned mCardAreaLampsMax = 0u;
    unsigned long long mLampRaysLastTrace = 0ull;
    unsigned mAreaStrata = 8u;
    void harvestIndirectReports(unsigned long long frame);
    unsigned mLightBudget = 0u;
    unsigned mRelitLastFrame = 0u, mRelitTexelsLastFrame = 0u;
    unsigned long long mRelights = 0ull, mFirstRelights = 0ull;   ///< ...of them, the first of a card that arrived
    static constexpr unsigned kSinceNew = ~0u - 1u;
    /// A count that moves with every change of the light the cards hold, none for a card that arrives or leaves for room: its hits are
    /// shaded from the surface's material before and after, by the same light (a mesh that goes is a scene change, and meets the cards).
    unsigned long long lightChanges() const { return mBounceMet + (mRelights - mFirstRelights); }
    unsigned long long mInvalidRadiance = 0ull;
    float mLightMs = 0.0f;
    /// The batch's pass definitions (ours), for the per-card viewport.
    Ogre::CompositorPassSceneDef *mPassDef[kCaptureBatch] = {};
    Ogre::PixelFormatGpu mEmissiveFormat;
    std::string mEmissiveFormatName;

    Ogre::UavBufferPacked *mCardBuffer = nullptr;
    Ogre::UavBufferPacked *mInstanceBuffer = nullptr;
    unsigned mCardRecords = 0u;
    unsigned mInstanceSlots = 0u;
    /// THE TABLE, AS THE GPU WILL READ IT — kept CPU-side and uploaded when it
    /// changes, so the buffers are allocated once and never churn.
    std::vector<float> mCardBufferCpu;      ///< 24 floats a record
    std::vector<unsigned> mInstanceBufferCpu;
    /// THE TABLES' CHANGED ROWS ONLY (PHOTON-7's walk hitch): what each table last received, so an allocation change
    /// uploads the records it moved, never the 590 KB card table, the 128 KB box table and the instance table whole.
    detail::DeltaUpload mCardDelta, mCardBoxDelta, mInstanceDelta;
    bool mTableDirty = false;

    /// ONE capture camera per pass of the batch, bound for life.
    Ogre::Camera *mCam[kCaptureBatch] = {};
    /// THIS FRAME'S BATCH: indices into mCards, slot i = pass i. Planned by
    /// `update()`, executed by Ogre's frame, consumed by `workspacePosUpdate`.
    std::vector<unsigned> mBatch;
    /// THE GI FREEZE's frame (freezeFrame): photonUpdate does nothing.
    bool mFrozen = false;
    /// The compositor frame the batch was planned for — a batch never runs in
    /// any other frame.
    size_t mBatchFrame = size_t(-1);
    std::chrono::steady_clock::time_point mBatchStart;
    /// The view's placeholder draws + pending skips when this batch began (ASYNC-SHADERS-1):
    /// a batch that moved them drew a placeholder or a hole and is discarded.
    /// See setAsyncShaders.
    bool mAsyncShaders = false;
    unsigned long long mBatchPlaceholderAt = 0u;
    unsigned long long mBatchSkipsAt = 0u;
    /// The subject's flags and LOD as they were before its pass.
    Ogre::uint32 mSubjectFlags = 0u;
    unsigned char mSubjectLod = 0u;
    Ogre::CompositorWorkspace *mWs = nullptr;
    std::string mNodeDef, mWsDef;
    /// The capture workspace finished this frame (its workspacePosUpdate ran), and
    /// copied a batch photon_update closes.
    bool mPosUpdated = false;
    bool mBatchCopied = false;
    /// THE REQUEST-ONLY SLOT's state (planRequestOnly): this frame's capture is one; its subject and the card it aims at;
    /// its key; the keys drawn with nothing missing; the offer's cursor (an item slot); the slots walked since the last ask
    /// (a whole circle of them with nothing to ask = the round idle); the item slots and the card feed's filings at the
    /// round's start (a new item, or a slot newly filed, re-opens the round, as a reader no longer owed does); the passes
    /// run.
    bool mRequestOnly = false;
    Ogre::Item *mRequestItem = nullptr;
    unsigned char mRequestLod = 0u;
    uint64_t mRequestKey = 0u;
    std::unordered_set<uint64_t> mRequestBuilt;
    size_t mRequestCursor = 0u;
    size_t mRequestWalkedIdle = 0u;
    bool mRequestRoundIdle = false;
    unsigned mRequestItemSlots = 0u;
    unsigned long long mRequestFilings = 0ull;
    unsigned long long mRequestPasses = 0ull;

    std::vector<InstanceRec> mInstances;
    std::vector<CardRec> mCards;
    std::unordered_map<NodeId, size_t> mByNode;
    /// The capture queue: indices into mCards, rebuilt and sorted each frame.
    std::vector<unsigned> mQueue;

    /// The page grid. `mPageUsed[p]` is 0 for free, kCardPageSize for a whole
    /// card, or the sub-allocation size in use inside it.
    std::vector<unsigned char> mPageOwner;   ///< 0 free, 1 whole, 2 sub-allocated
    std::vector<unsigned char> mPageSubSize; ///< the sub-card size this page cuts
    std::vector<unsigned char> mPageSubUsed; ///< how many sub-slots are taken
    std::vector<unsigned long long> mPageSubMask;  ///< which ones (64 slots exactly at kCardMinSize)
    /// Counted once a frame, not once per arrival, and published as-is.
    unsigned mPagesUsed = 0u;

    unsigned long long mFrame = 0ull;
    unsigned long long mPhotonGeneration = 0ull;   ///< photonGeneration()
    unsigned long long mCaptures = 0ull;
    unsigned mCapturesLastFrame = 0u;
    unsigned mTexelsLastFrame = 0u;
    float    mCaptureMs = 0.0f;
    float    mWsMs = 0.0f, mCopyMs = 0.0f;
    unsigned mBudget = 0u;
    unsigned long long mInvalidTransform = 0ull;
    unsigned long long mInvalidMaterial = 0ull;
    /// THE READERS' DEMAND (PHOTON-7 stage 5, 5-2; jah_rq_card_bindings.glsl's layout after the instance table): the
    /// scene's item slots (the table covers them all), the count arm, the read-backs in flight (the cache frame each
    /// was issued in and the table's slot count then), the face marks (per item slot, 8 words: the newest frame a hit
    /// there found no card, per face bucket), and the counters.
    unsigned mItemSlots = 0u;
    bool mDemandCount = false;
    struct DemandTicket {
        Ogre::AsyncTicketPtr ticket;
        unsigned long long frame = 0ull;
        unsigned slots = 0u;
    };
    static constexpr unsigned kDemandSlots = 4u;
    DemandTicket mDemandReadings[kDemandSlots];
    unsigned mDemandNextIssue = 0u, mDemandNextTake = 0u;
    std::vector<unsigned long long> mFaceMarks;   ///< 16 a slot: 8 per reader, the 6 buckets
    /// ...THE SLOTS ANY OF WHICH WAS EVER MARKED (scale.cpu_walks, PHOTON-7 10-3): takeDemand's offer reads these, never
    /// every slot of the table each frame (16 marks x 10k slots a frame was the still frame's 1.6 ms of a 10k world).
    std::vector<uint32_t> mMarkedSlots;
    std::vector<unsigned char> mSlotMarked;
    std::vector<unsigned long long> mFacePrev;    ///< ...and each one's mark before (a demand that persists: two)
    /// THE REST SPAN's INDEX MASKS (HISTORY-1 stage 3, the lead's rulings 2026-11-29: way (1), the epoch word): per
    /// reader, per slot, per bucket, the REST INDICES at which a hit marked the face (bit i - 1 for index i) and the
    /// epoch of that rest (the cache frame of its index 1), as the last read-back landed - the decision ranks a face by
    /// their popcount, a function of the rest indices alone, never of the read-back phase (the ring of read-backs that
    /// carried a new mark it replaced counted a face by where the rest began mod 4). Reader-major:
    /// [reader][slot][bucket][epoch, mask]; mRestMaskSlots the read's slot count.
    std::vector<uint32_t> mRestMasks;
    unsigned mRestMaskSlots = 0u;
    /// ...a face's mask when its epoch is of the rest the decision reads (at or after mRestStart[r]), else 0
    uint32_t restMaskOf(unsigned r, size_t slot, unsigned bucket) const;
    /// ...and each reader's rest index THIS frame (0 none; the head's .z / .w): its rest frames as of its last record
    /// + 1 while it is active, none past kRestMaskIndices
    unsigned mReaderRestIndex[2] = { 0u, 0u };
    /// THE MEASURING ARM cards.demandCount: each face's hits (the marks' layout), cumulative - and the GPU's last word,
    /// whose moves they add; and the node at each item slot (the candidates', the faces' identity while none is resident)
    std::vector<unsigned long long> mFaceHits;
    std::vector<unsigned> mFaceHitsGpu;
    std::vector<NodeId> mSlotNode;
    /// THE READERS' CLOCKS: per reader, the newest stamp a read-back held (its window counts in it: a reader at rest
    /// reads nothing, and nothing it read goes stale while it rests); and the cache frame of the last change in what
    /// the rays can hit (CardSceneView::demandChanged) - the demand is open until a reader's harvested stamp passes it
    /// by the settle.
    unsigned long long mDemandNewest[2] = { 0ull, 0ull };
    unsigned long long mDemandChangeFrame = 0ull;
    /// THE DEMAND'S WINDOW in reader frames (takeDemand: the settle's S, GiQualityFacts::cardDemandSettleFrames).
    unsigned long long mDemandWindow = 10ull;
    /// Each reader's FIRST stamp after the last demand change (0: it has not read since): its own settle's start.
    unsigned long long mDemandFirst[2] = { 0ull, 0ull };
    unsigned mDemandOpenLag = 0u;   ///< the lag demandWindowOpen's closing counted last (CardCacheStatus::demandOpenLag)
    unsigned mDemandGatherLate = 0u;   // the test door cards.gatherLate
    unsigned long long mAdmitted = 0ull, mEvicted = 0ull, mCompactionMoves = 0ull;
    unsigned long long mArrivalMarkNewest = 0ull;   ///< the newest face mark among the last update's arrivals
    unsigned long long mDemandHits[4] = { 0ull, 0ull, 0ull, 0ull };
};

}   // namespace engine
}   // namespace jahshaka
