// PhotonHost.h - WHAT A RAY JOB OF PHOTON IS GIVEN: the ray tier's services (GatherHost), a hit's inputs and their binding (the
// hit set), one frame's inputs of the screen gather, and the camera's cut. The ray tier fills them; each job binds them.
#pragma once

#include "jahshaka/engine/PhotonStatus.h"
#include "jahshaka/engine/Photon.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Mesh.h"
#include "SurfaceCache.h"   // kViewLayers: the card read's view-term layers (PHOTON-CARDS-5)
#include "MovingSample.h"   // the moving sample index's one rule (TEST-STREAMLINE-1 3c)
#include "RayQueryViewCache.h"   // the ray tier's views of Ogre textures (GATHER-HANG-1)

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <vector>

#    include <vulkan/vulkan.h>
#    include <OgreResourceTransition.h>   // the hit set's transitions (hitSetTransitions)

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

/// A CAMERA CUT (PHOTON-2 round 2, N3 - Lumen's IsLargeCameraMovement, adopted as is): between two frames' bases one of
/// the view's axes (right, down, forward - each normalised here: the ray basis carries the field of view in its length)
/// turned more than kCameraCutDegrees, or the eye moved more than kCameraCutMetres. A view's histories RESTART on it
/// (the gather's age 0, the reflection's images cleared): a teleport across the map or a snap turn would otherwise
/// ghost through whatever pixels the reprojection's tests happened to accept. Under that a move is a walk, followed by
/// the reprojection pixel by pixel.
constexpr float kCameraCutDegrees = 75.0f, kCameraCutMetres = 100.0f;
inline bool isCameraCut(const float *prevPos, const float *prevRight, const float *prevDown, const float *prevFwd,
                        const float *pos, const float *right, const float *down, const float *fwd)
{
    const auto dot3 = [](const float *a, const float *b) { return double(a[0]) * b[0] + double(a[1]) * b[1] + double(a[2]) * b[2]; };
    const double cosCut = std::cos(double(kCameraCutDegrees) * 3.14159265358979323846 / 180.0);
    const float *was[3] = { prevRight, prevDown, prevFwd }, *now[3] = { right, down, fwd };
    for (int i = 0; i < 3; ++i) {
        const double la = std::sqrt(dot3(was[i], was[i])), lb = std::sqrt(dot3(now[i], now[i]));
        if (!(la > 0.0) || !(lb > 0.0)) continue;
        if (dot3(was[i], now[i]) / (la * lb) < cosCut) return true;
    }
    const float d[3] = { pos[0] - prevPos[0], pos[1] - prevPos[1], pos[2] - prevPos[2] };
    return dot3(d, d) > double(kCameraCutMetres) * kCameraCutMetres;
}


/// HOW MANY CASCADES THE HIT SHADING READS — the shaders' `kMaxCascades`, and
/// the two must agree.
constexpr unsigned kGatherMaxCascades = 4u;

/// The volumes per cascade the trace binds (the reflection's kRayVoxelKinds' order): the half store (VOXEL-R13), X, Y, Z,
/// coverage +/-, position +/-, the half store's direct terms, the direct directional level 0 (three: BISTRO-REST-1).
constexpr unsigned kGatherVoxelKinds = 12u;
/// The octahedral probe map is at most 8x8, because one ray is one thread of
/// the trace's 8x8 workgroup (the shaders' `kOctResMax`).
constexpr unsigned kGatherOctResMax = 8u;

/// THE VULKAN SERVICES THE GATHER BORROWS from the ray tier. Every one of them
/// is a rule the tier already owns and the gather must not re-decide: which
/// memory type a buffer takes, WHEN a freed object may actually be freed (the
/// 0067 retire window — a block handed back one frame early is the Xid 109
/// class), which command buffer this frame is recording into, and what a
/// descriptor slot with nothing to bind gets instead.
class GatherHost {
public:
    virtual ~GatherHost() = default;

    virtual VkDevice gatherDevice() const = 0;
    virtual Ogre::RenderSystem *gatherRenderSystem() const = 0;
    /// Ogre's own frame counter and in-flight depth — never a counter of ours
    /// (the tier's finding 3: a per-call counter runs at N times the frame rate
    /// with N drawn scenes, and every "wait for the frames in flight" guard
    /// then waits a fraction of what it promised).
    virtual uint32_t gatherFrameNow() const = 0;
    virtual uint32_t gatherFramesInFlight() const = 0;
    /// The measurement arm "gather.temporal" (lane TEST-1): the pixel history on.
    virtual bool gatherTemporalArm() const = 0;
    /// The measurement arm "gather.decodeHits" (SPECKLE-FIX-1): every hit decoded.
    virtual bool gatherDecodeHitsArm() const = 0;
    /// Outside every encoder, ready for compute and barriers.
    virtual VkCommandBuffer gatherFrameCmd() = 0;
    /// THE MATERIAL TABLE AT A HIT (jah_photon_material.glsl), this frame's: the texture table's set, the rows' device address,
    /// a pool's slots. False: no table yet. The set's layout stands from the tier's open.
    struct MaterialTableAt { VkDescriptorSet set = VK_NULL_HANDLE; uint64_t rows = 0u; uint32_t slots = 0u; float refuse = 0.0f, arms = 0.0f; };   // refuse: photon.refuseHits; arms: PhotonView's reach.w
    virtual bool gatherMaterials(MaterialTableAt &out) = 0;
    virtual VkDescriptorSetLayout gatherMaterialsLayout() const = 0;

    virtual bool gatherMakeBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible,
                                  VkBuffer &buffer, VkDeviceMemory &memory, void **mapped,
                                  std::string &err) = 0;
    /// `layers` 0 = a plain 2D image (the probe atlas); n >= 1 = a SCREEN image of
    /// n layers, one per eye, with a 2D_ARRAY view (LAYERED-STEREO-1).
    virtual bool gatherMakeImage(unsigned w, unsigned h, unsigned layers, VkFormat fmt,
                                 VkImage &image, VkDeviceMemory &memory, VkImageView &view,
                                 std::string &err) = 0;
    /// THE VIEW OF AN OGRE TEXTURE, out of the tier's one cache (RayQueryViewCache.h, GATHER-HANG-1): made once per
    /// (texture, kind) on the image it is built on, retired by the tier when that image goes - never by the caller.
    /// The layer kinds are the 2D_ARRAY views of every layer the gather's screen shaders declare. Null for a null
    /// texture or one with no image.
    virtual VkImageView gatherView(Ogre::TextureGpu *t, detail::RayViewKind kind) = 0;
    /// THE GUARD (RayInputGuard.h, GATHER-HANG-1 stage 2): true when every view is made; else the job refuses its
    /// dispatch this frame - the tier counts it, logs the first refusal of `job`, and the frame is INCOMPLETE
    /// (PublishedFrame::Completeness term bit 5). One call is one refusal, however many of its views are null.
    virtual bool gatherInputsMade(const char *job, const VkImageView *views, size_t count) = 0;
    bool gatherInputsMade(const char *job, std::initializer_list<VkImageView> views) {
        return gatherInputsMade(job, views.begin(), views.size());
    }

    /// THE RETIRE WINDOW for what the gather made itself (its buffers, images, sets and Ogre textures) - never for a
    /// gatherView view, which the tier's cache retires.
    virtual void gatherRetireBuffer(VkBuffer buffer, VkDeviceMemory memory) = 0;
    virtual void gatherRetireImage(VkImage image, VkDeviceMemory memory, VkImageView view) = 0;
    virtual void gatherRetireSet(VkDescriptorSet set, VkDescriptorPool pool) = 0;
    virtual void gatherRetireTexture(Ogre::TextureGpu *texture) = 0;

    /// The black stand-ins for the voxel volumes and the sky cube a scene may
    /// legitimately not have, the 2D one the card layers take in a scene with no
    /// surface cache, and the zeroed storage buffer its two tables and the
    /// geometry rows take there (GA-1e). Recorded (cleared once) by the tier.
    virtual bool gatherDummies(VkImageView &cube, VkImageView &volume, VkImageView &flat,
                               VkBuffer &storage, std::string &err) = 0;
    /// ...and the transition that takes them out of UNDEFINED, which only the
    /// FIRST pass to bind them can order (see the tier's note).
    virtual void gatherClearDummies(VkCommandBuffer cmd) = 0;
    virtual VkSampler gatherPointSampler() const = 0;
    /// A compute pipeline THROUGH THE DEVICE'S PIPELINE CACHE (PHOTON-II-1 item 12): the
    /// tier's own builder (persisted with the shader cache, counted and named in
    /// ShaderCacheStats) — never a pipeline of the gather's own outside it.
    virtual VkResult gatherCreatePipeline(const VkComputePipelineCreateInfo &cpi, VkPipeline *out,
                                          const char *name) = 0;
    virtual VkSampler gatherLinearSampler() const = 0;
    /// FAR-SUN-2: the wrapped trilinear sampler (a hit's material maps, the cloud field) and
    /// the flat stand-in as a one-layer 2D array (the texture pool's binding when none).
    virtual VkSampler gatherWrapSampler() const = 0;
    virtual VkImageView gatherDummyFlatArray() const = 0;
    /// ...and an UNSIGNED 2D stand-in, for a usampler (the cards' SunVis layer, RGBA32_UINT: the one read's F3); valid
    /// after gatherDummies.
    virtual VkImageView gatherDummyUint() const = 0;
};

/// EVERYTHING ONE FRAME OF ONE VIEW NEEDS, gathered by the tier from the scene
/// and the compositor pass. The gather takes what it needs as ARGUMENTS and is
/// friends with nothing — the debt `SurfaceCardSpike.h` names for a spike, paid
/// here because this one ships.
/// THE HIT LIST a ray job appends to (PHOTON-HIT-SHADE-1; the ray tier owns it,
/// rayquery/include/jah_rq_hit_record.glsl says what a record is): the two
/// images' storage views, the list's buffer (counters + each record's aux), the GPU scene's instance table (the flags
/// a hit reads), the list's shape and the sun ray's parameters. `on` false binds
/// the tier's stand-ins and appends nothing (a hit no cache shades then keeps
/// the write-back's "unshaded" answer).
struct HitListBinding {
    bool on = false;
    VkImageView ids = VK_NULL_HANDLE, dest = VK_NULL_HANDLE;
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceSize bufOffset = 0, bufRange = 0;
    VkBuffer instances = VK_NULL_HANDLE;
    VkDeviceSize instancesOffset = 0, instancesRange = 0;
    uint32_t instanceEntries = 0u;
    uint32_t capacity = 0u, width = 0u;
    bool sun = false;
    float toSun[3] = { 0.0f, 1.0f, 0.0f };
    uint32_t sunMask = 0u;
    /// farLift: a FAR copy's hit's sun-leg surface term (farOverlap, the drift law's gap); a near hit has
    /// none (it is ON level 0) - the one origin law, jah_ray_origin.glsl.
    float sunRange = 0.0f, farLift = 0.0f;
};

/// THE HIT SET (PHOTON-7 stage 10, 10-2a; the lead's ruling: ONE function writes it, never a copy a job): every input
/// the hit read takes - jahHitRadianceStore (jah_rq_hit_radiance.glsl) and its halves: the card read (jah_rq_card.glsl,
/// the tables and the layers), the voxel read (jah_rq_hit.glsl, every cascade's twelve volumes), the hit's geometric
/// normal (jah_rq_geom.glsl), the record a hit no cache shades appends (jah_rq_hit_record.glsl), the hit's own surface
/// (jah_rq_hit_direct.glsl) - and the TLAS the rays trace. THE TIER COLLECTS IT (RayQueryTier::hitSetOf: the scene's
/// cascades, its environment, its surface cache, its GPU scene's rows, its hit table and surface), each ray job that
/// reads hits - the reflection (rq_reflect.comp), the gather (rq_probe_gather.comp), the cards' gather - lays it out
/// (hitSetLayout), writes it (HitSetWrite) and orders it (hitSetTransitions) at ITS OWN binding numbers (HitSetSlots).
struct HitSetSources {
    VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
    /// The cascade chain's light volumes: [cascade][kind], the kinds in kGatherVoxelKinds' order - 0 the half store
    /// (level 0's six half lights, VOXEL-R13), 1..3 the directional chains, 4/5 the coverage per half-axis (+a, -a), 6/7
    /// the surface position per half (RQ-COV-SLOT-1 / PHOTON-VOXEL-4), 8 the half store's direct terms (MOVER-OCCLUSION-1's
    /// share), 9..11 the DIRECT directional chains (BISTRO-REST-1: the bounce read's second read). Innermost first; past
/// `cascadeCount` the slots bind
    /// the last cascade's (a shader indexes kGatherMaxCascades).
    Ogre::TextureGpu *voxel[kGatherMaxCascades][kGatherVoxelKinds] = {};
    /// THE WORLD's BOX (PHOTON-7 10-3 R4; L9: "ran out of distance" is not a miss): the union of the traced instances'
    /// world AABBs - where a ray EXITS the world, the only place the sky is. `worldOn` false: no instance.
    float worldMin[3] = {}, worldMax[3] = {};
    bool worldOn = false;
    float voxelOrigin[kGatherMaxCascades][3] = {};
    float voxelSize[kGatherMaxCascades][3] = {};
    /// ...each cascade's cell, its largest side (metres).
    float voxelCell[kGatherMaxCascades] = {};
    unsigned cascadeCount = 0u;
    /// THE LEVEL BY THE CAMERA (PHOTON-7 stage 10, 10-2e, the lead's ruling): a hit reads cascade c only within
    /// `levelRadius[c]` of the GI camera (max-norm, metres) - its guaranteed radius less the margin - blending out over
    /// `levelBand[c]` below it; the outermost by its box. `levelOn` false: no camera known (the box rule alone).
    float levelCam[3] = {};
    float levelRadius[kGatherMaxCascades] = {};
    float levelBand[kGatherMaxCascades] = {};
    bool levelOn = false;
    /// THE ONE ENVIRONMENT (PHOTON-ENV-1, OgreScene::rayEnvironment): the sky's captured cube (null: the flat colour).
    Ogre::TextureGpu *sky = nullptr;
    float skyColour[3] = { 0.0f, 0.0f, 0.0f };
    /// THE SURFACE CACHE THE HITS READ FIRST (PHOTON-CARDS-2, GA-1e): the card table, the instance table, the Depth
    /// and Radiance layers and the view term's seven (SurfaceCache::viewLayers) - all set or all null (the stand-ins
    /// with zero slots: every hit reads the voxels). Bound whenever the cache is built with an instance slot, no card
    /// resident too (PHOTON-7 stage 5, 5-2: the hits' demand stamps are what makes a card resident).
    Ogre::UavBufferPacked *cardTable = nullptr;
    Ogre::UavBufferPacked *cardInstances = nullptr;
    Ogre::TextureGpu *cardDepth = nullptr;
    Ogre::TextureGpu *cardRadiance = nullptr;
    Ogre::TextureGpu *cardView[SurfaceCache::kViewLayers] = {};
    unsigned cardSlots = 0u, cardRecords = 0u;
    bool cardsBound() const { return cardSlots > 0u; }
    /// THE CACHE UNBOUND (the stand-ins, zero slots: every hit reads the voxels) - a reader the cards themselves read
    /// (the voxel sides' TLAS gather, PHOTON-7 stage 10 R1) never reads a card: one order, no loop
    void withoutCards() {
        cardTable = nullptr;
        cardInstances = nullptr;
        cardDepth = nullptr;
        cardRadiance = nullptr;
        for (Ogre::TextureGpu *&t : cardView) t = nullptr;
        cardSlots = cardRecords = 0u;
    }
    /// THE HIT'S GEOMETRIC NORMAL: the per-slot geometry-row table the scene's TLAS was written with (a job copies it
    /// per frame in flight into its own buffer) and the GPU scene's rows, FLUSHED by the tier this frame (a row staged
    /// but not uploaded is a zero address: the trap file's GPU SCENE TABLES rule). Null = none: the card pick faces
    /// the reversed ray.
    const std::vector<uint32_t> *geomRowOfSlot = nullptr;
    Ogre::UavBufferPacked *geomRows = nullptr;
    /// THE HIT'S OWN SURFACE (FAR-SUN-2, jah_rq_hit_direct.glsl): the hit table's device address (0 = none: the hit
    /// reads the store whole), the voxeliser's texture pool the rows sample and the cloud layer's shadow (field, map,
    /// sun; null = none).
    uint64_t hitTable = 0u;
    /// ...and the light records its BUFFER can hold (the count's absolute ceiling: HitSetParams worldMax[3])
    uint32_t hitTableLightsMax = 0u;
    Ogre::TextureGpu *hitPool = nullptr;
    Ogre::TextureGpu *cloudField = nullptr;
    float cloudMap[4] = {};
    float cloudSun[4] = {};
    /// THE ALPHA TABLE's device address (REFLECT-MOVERS-2, jah_rq_alpha.glsl): a cut-out's candidates; 0 = none.
    uint64_t alphaTable = 0u;
    /// THE TIER'S COUNTERS' device address (jah_rq_alpha.glsl's JahTierCounters: [0] the reading rays' pane-list
    /// overflows - the one read's F4; [1] the deepest ray query loop published - THE BOUND); 0 = none.
    uint64_t tierCounters = 0u;
    /// THE RAY QUERY LOOPS' TEST DOORS (jah_rq_alpha.glsl THE BOUND, GATHER-HANG-1 stage 2; both 0 shipped): the publishing
    /// threshold (0 = the law; rayquery.proceedPublishAll makes it 1) and a lowered bound (0 = kRayQueryStepBound;
    /// rayquery.stepBound) - packed into the loop word, HitSetParams::counts[3]'s bits (rayLoopWord). The host writes 0
    /// for both unless a test arm is set.
    uint32_t stepsPublishFrom = 0u;
    uint32_t stepBound = 0u;
    /// ...and the NaN door (rayquery.nanRay: invocation 0 traces from a NaN origin, which JAH_RQ_INIT refuses)
    bool nanRay = false;
    /// THE HIT LIST (PHOTON-HIT-SHADE-1): where a hit no cache can shade is appended for the decode - the job's own
    /// (the reflection's and the gather's); `on` false binds the stand-ins and appends nothing.
    HitListBinding hit;
};

/// THE HIT SET'S UNIFORMS (PHOTON-7 stage 10, 10-2; the lead's ruling: one text, the bindings' rule) - the C++ mirror of
/// rayquery/include/jah_rq_hit_params.glsl's JahHitParams (std140, vec4s), one member of every hit-reading job's
/// uniform block, filled by the one function hitSetParams.
struct HitSetParams {
    float voxelOrigin[kGatherMaxCascades][4] = {};
    float voxelInvSize[kGatherMaxCascades][4] = {};
    float counts[4] = {};      ///< the cascades, the sky cube on, the per-slot geometry rows, the LOOP WORD (its bits,
                               ///< never a float: rayLoopWord)
    float skyColour[4] = {};
    float cards[4] = {};       ///< the card slots, the card records, the reader's demand stamps on (z; its demand span)
    float hitList[4] = {};     ///< the list's capacity, width, instance entries, on
    float hitSun[4] = {};      ///< toward the sun, a sun
    float hitSun2[4] = {};     ///< the hit's sun-ray mask, 0, its length, a far copy's lift
    float tables[4] = {};      ///< the alpha table's address, the hit table's (float bits)
    float surface[4] = {};     ///< the texture pool bound, the cloud field bound, the tier's counters' address (zw bits)
    float cloudMap[4] = {};
    float cloudSun[4] = {};
    float levelCam[4] = {};                          ///< the GI camera (xyz), the level rule (w: HitReader's code)
    float level[kGatherMaxCascades][4] = {};         ///< per cascade: its level radius, its band (metres), its K
    float worldMin[4] = {};    ///< THE WORLD's BOX (PHOTON-7 10-3 R4): its corner (xyz), w 1 = known
    float worldMax[4] = {};    ///< ...its far corner (xyz); w the hit table's light capacity (its count's ceiling)
};
static_assert(sizeof(HitSetParams) == 25u * 16u, "JahHitParams is twenty-five vec4s");
/// THE BOUND OF THE RAY QUERY LOOPS (GATHER-HANG-1 stage 2): jah_rq_alpha.glsl's kJahRqStepLaw and kJahRqStepBound, mirrored
/// for the host's reading of the counter (source.ray_loops_bounded holds the two equal)
constexpr uint32_t kRayQueryStepLaw = 1024u;
constexpr uint32_t kRayQueryStepBound = 4u * kRayQueryStepLaw;
/// THE LOOP WORD (jah_rq_alpha.glsl): bits 0-12 the publishing threshold, bits 13-25 a lowered bound, each clamped to the
/// bound, bit 26 the NaN door; 0 = the shipped picture (the host writes 0 unless a test arm is set). Its bits ride
/// HitSetParams::counts[3]: the shader reads it by floatBitsToUint, never as a float.
constexpr uint32_t rayLoopWord(uint32_t publishFrom, uint32_t bound, bool nanRay) {
    return (publishFrom < kRayQueryStepBound ? publishFrom : kRayQueryStepBound) |
           ((bound < kRayQueryStepBound ? bound : kRayQueryStepBound) << 13u) | (nanRay ? 1u << 26u : 0u);
}
/// WHO READS THE HITS (PHOTON-7 stage 10-3, the lead's ruling on the teleport window): the level a hit is read at.
///  - View: a VIEW reader (the gather, the reflection) reads the level by the GI CAMERA (10-2e): its picture may depend
///    on its pose, and two placements the engine can reach at one pose read one level (levelCam.w = 1; 0 without a
///    camera: the box rule).
///  - Cache: a CACHE's rays (the cards' gather, the voxel sides) read a level that is CAMERA-INDEPENDENT - the finest
///    box holding the hit, its edge blend (levelCam.w = 0; every hit reads its own level-0 half, BISTRO-REST-1). A cache's
///    store is a world function: under the camera's level it was a function of where the camera stood (the sealed
///    box's c1 cells inside held 0.040 at the outside pose and 0.0029 at the inside rest) and a teleport read the stale
///    part through the walls for a hundred frames (gi.sealed_sky (8)).
enum class HitReader { View, Cache };
/// Fills `out` from the hit set for `reader`; `geomSlots` = the per-slot row entries the job's own copy holds this frame
/// (0: none).
void hitSetParams(const HitSetSources &src, unsigned geomSlots, HitSetParams &out, HitReader reader);

/// WHERE A JOB'S SET HOLDS THE HIT SET: the binding of each input (its shader's layout). Every one is bound.
struct HitSetSlots {
    uint32_t tlas = 0u;
    uint32_t voxel[kGatherVoxelKinds] = {};   ///< an array of kGatherMaxCascades each
    uint32_t sky = 0u;
    uint32_t card[4] = {};                    ///< the card table, the instance table, the Depth layer, the Radiance layer
    uint32_t cardView = 0u;                   ///< the first of SurfaceCache::kViewLayers consecutive bindings
    uint32_t geom[2] = {};                    ///< the per-slot row table, the GPU scene's rows
    uint32_t hit[4] = {};                     ///< the GPU scene's instances, the list's records, its destinations, its buffer
    uint32_t pool = 0u, cloud = 0u;
};
/// The hit set's bindings: the TLAS, the volumes, the sky, the card read's four and its view term's, the geometric
/// normal's two, the record's four, the hit surface's two.
constexpr unsigned kHitSetBindings = 1u + kGatherVoxelKinds + 1u + 4u + SurfaceCache::kViewLayers + 2u + 4u + 2u;

/// THE HIT SET's LAYOUT: its bindings' types and counts written into `b`, indexed by binding (the caller's own
/// bindings are its own).
void hitSetLayout(const HitSetSlots &slots, VkDescriptorSetLayoutBinding *b);

/// THE HIT SET's WRITE: the descriptor infos live in this object until the caller's vkUpdateDescriptorSets.
class HitSetWrite {
public:
    /// Writes the hit set's kHitSetBindings entries of `w` (indexed by binding; sType, dstSet, dstBinding, type, count
    /// and info), every one valid - the tier's stand-ins where a source is absent. `rowOfSlot` = the job's own copy of
    /// the per-slot row table for this frame in flight, or null (the stand-in). False with `err` where a view could
    /// not be made: the job declines its frame.
    bool write(GatherHost &host, VkDescriptorSet set, const HitSetSlots &slots, const HitSetSources &src,
               VkBuffer rowOfSlot, VkWriteDescriptorSet *w, std::string &err);
    /// THE VOLUMES ALONE (the probe integrate's voxel rays, PHOTON-7 10-3 R3 (b)): kind k written at `binding[k]`
    /// (kNoBinding: not bound), `w` indexed by binding - the same views and stand-ins `write` gives the hit set.
    static constexpr uint32_t kNoBinding = 0xFFFFFFFFu;
    bool writeVolumes(GatherHost &host, VkDescriptorSet set, const uint32_t (&binding)[kGatherVoxelKinds],
                      const HitSetSources &src, VkWriteDescriptorSet *w, std::string &err);

private:
    VkWriteDescriptorSetAccelerationStructureKHR mAs{};
    VkDescriptorImageInfo mVolumes[kGatherVoxelKinds][kGatherMaxCascades] = {};
    VkDescriptorImageInfo mSky{}, mCardImgs[2] = {}, mCardView[SurfaceCache::kViewLayers] = {}, mHitImgs[2] = {};
    VkDescriptorImageInfo mPool{}, mCloud{};
    VkDescriptorBufferInfo mCardBufs[2] = {}, mGeomBufs[2] = {}, mHitBufs[2] = {};
};

/// THE HIT SET's ORDER: every input it reads resolved for a compute read (the card instance table read AND written:
/// the hits' demand stamps), into the caller's transitions before its command buffer is taken.
void hitSetTransitions(Ogre::BarrierSolver &solver, Ogre::ResourceTransitionArray &trans, const HitSetSources &src);
/// THE HIT SET's INPUTS BEFORE A JOB's STATE (GATHER-HANG-1 stage 2): the views `write` binds of the sources - the
/// volumes, the sky, the card layers and view term, the hit list's two, the hit surface's two; never a stand-in - looked
/// up through the guard (GatherHost::gatherInputsMade) as ONE refusal of `job`. A job calls it before anything it
/// advances; `write` keeps its own checks.
bool hitSetInputsMade(GatherHost &host, const char *job, const HitSetSources &src);
struct GatherRestInputs;
/// THE BRICK MASKS a raw reader binds (the rest's inputs): read by the compute stage after the light pass that wrote them.
void brickMaskTransitions(Ogre::BarrierSolver &solver, Ogre::ResourceTransitionArray &trans, const GatherRestInputs &rest);

/// THE GATHER'S RESUME INPUTS (PHOTON-7 stage 8B, B1; RayQueryTier::gatherFrame fills them, rq_probe_resume.comp reads
/// them): the frame's CHANGED-REGION LIST (PhotonComponent's one buffer, closed before the render), each cascade's BRICK
/// MASK where this frame's light work wrote it (in the frame: no read-back), and whether the irradiance field is at work.
struct GatherRestInputs {
    static constexpr unsigned kCascades = 4u;
    /// The list's buffer (null: none closed yet) and the close it holds (PhotonComponent::regionCloseSerial: a view
    /// reads each close once), its region count, its overflow bits and its restart.
    VkBuffer regions = VK_NULL_HANDLE;
    VkDeviceSize regionsOffset = 0u, regionsRange = 0u;
    unsigned long long regionSerial = 0ull;
    /// ...and the last close that carried an input (PhotonComponent::lastInputCloseSerial): a view that missed draws re-rests
    /// whole only when a close it missed carried one.
    unsigned long long lastInputClose = 0ull;
    unsigned regionCount = 0u;
    uint32_t overflow = 0u;
    bool restart = false;
    /// One cascade's mask, in the hit set's order: its buffer (two words a brick), its bricks, its grid's corner, a
    /// brick in metres, and whether THIS frame's light work wrote it (`live`; a stale mask is no change).
    struct Bricks {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceSize offset = 0u, range = 0u;
        /// ...the same buffer as Ogre's (Photon's Hlms light passes write it): every raw reader names it to the
        /// solver (brickMaskTransitions), never ordered by another resource's barrier (DETERMINISM-1)
        Ogre::UavBufferPacked *mask = nullptr;
        uint32_t dims[3] = { 0u, 0u, 0u };
        float origin[3] = { 0.0f, 0.0f, 0.0f };
        float brickMetres = 0.0f;
        bool live = false;
    } bricks[kCascades];
    /// THE FIELD AT WORK (PhotonComponent::fieldWideWorkOwed: its integration, empties, restarts or refinements): every
    /// cell a pixel of which read the field's fallback since the camera stopped resumes.
    bool fieldBusy = false;
    /// THE SCENE'S DRAW at this record (OgreScene::drawSerial): a view that missed one of its scene's lists re-rests whole.
    uint32_t drawSerial = 0u;
    /// Anything at all this frame (a region, an overflow, a live mask, a field box): with none the cells' tests are
    /// skipped and a view past N + 1 such frames holds whole.
    bool any() const {
        if (regionCount || overflow || restart || fieldBusy) return true;
        for (const Bricks &b : bricks)
            if (b.live) return true;
        return false;
    }
};

struct GatherInputs {
    const detail::OgreScene *scene = nullptr;
    Ogre::SceneManager *sceneMgr = nullptr;
    /// THE HIT SET (the TLAS, the cascades, the sky, the surface cache, the geometric normal, the hit's own surface,
    /// the alpha table and the hit list): the tier's one collection (RayQueryTier::hitSetOf), bound
    /// by the trace through the one writer (HitSetWrite).
    HitSetSources hits;

    /// The prepass' G-buffers, by the names the chain declares them under: the normals, the depth, and the shadow /
    /// roughness pair (`jahSsrShadowRough`: the rough specular's roughness, PHOTON-7 stage 7, 7-3), and the material's
    /// OWN roughness (`jahOwnRough`, RLH1-S4: the byte before the geometric specular AA widens it - the surface word's
    /// identity, rq_probe_integrate.comp).
    Ogre::TextureGpu *normals = nullptr;
    Ogre::TextureGpu *depth = nullptr;
    Ogre::TextureGpu *shadowRough = nullptr;
    Ogre::TextureGpu *ownRough = nullptr;
    /// THE ROUGH SPECULAR'S GATE (PHOTON-7 stage 7, 7-3), in perceptual roughness: the TRACED REFLECTION's hand-over
    /// (kRayReflectHandover) less its feather - where the probes' lobe is the environment term whole (below it the reflection owns
    /// the lobe and its warm-up hands over to the material's cube) - and the gate's ramp below it; a view with no
    /// traced reflection: -1, the lobe everywhere.
    float roughGateFull = -1.0f;
    float roughGateRamp = 0.1f;
    /// THE QUADRATURE DOOR gather.roughQuadrature (7-3; a test door): 1 the filtered map kept beside the levels and the
    /// shipped read, 2 the lobe by brute force over it.
    unsigned roughQuadrature = 0u;

    /// The camera's basis, in the five vectors the shaders reconstruct with.
    /// Under STEREO these are the LEFT eye's, over its own layer as a 0..1 image.
    float camPos[4] = { 0, 0, 0, 1 };
    float rayTL[3] = {}, rayRight[3] = {}, rayDown[3] = {}, fwd[3] = {};
    /// A TWO-EYE TARGET (PHOTON-GA-VR, LAYERED-STEREO-1): every screen texture is
    /// a two-layer array, one eye per layer (`width` is ONE eye's), and the RIGHT
    /// eye's basis is in the second five vectors. The ray tier fills it
    /// from the session's located eyes exactly as the reflection trace does.
    bool stereo = false;
    float camPos2[4] = { 0, 0, 0, 1 };
    float rayTL2[3] = {}, rayRight2[3] = {}, rayDown2[3] = {}, fwd2[3] = {};
    float viewAxisX[3] = {}, viewAxisY[3] = {}, viewAxisZ[3] = {};
    float projA = 0.0f, projB = 0.0f, farClip = 0.0f;
    /// THE FAR QUERY'S HAND-OVER WIDTH (world units, ATOM-FARBLAS-1 audit F2):
    /// the widest gap between a traced mesh's coarsest level and its fine one,
    /// at its instance's scale. The far query starts that far before the near
    /// length.
    float farOverlap = 0.0f;
    /// THE DRAWN SURFACE'S BOUND against level 0, in full-resolution sample footprints (PHOTON-7 stage 6, READ_A W2,
    /// READ_B F3: the origin law, Mesh.h rayOriginDrawnFootprints) - the probe sits on the drawn surface while its
    /// rays trace level 0. The host sets it every frame; 0 is the rays.originCut control.
    float drawnCutFootprints = rayOriginDrawnFootprints(kLodBudgetPixels, 0.0f);
    /// THE DEPTH-REBUILT POINT'S TERM (READ_B F5 (b), jah_ray_origin.glsl jahDepthPointError): the rasteriser's
    /// sub-pixel snap in pixels, found at the placement with the probe's depth; 0 = the term off (rays.originPoint 0).
    float pointSnapPx = float(1.4142135623730951 / 512.0);
    /// THE IRRADIANCE FIELD, THE FALLBACK OF THE PIXELS NO PROBE ANSWERS (PHOTON-7 stage 7, 7-2): composed into the
    /// gather's texture after its temporal mean (rq_probe_integrate.comp), so the texture's w is 1 (the pass that reads
    /// it binds no field, 7-5). Its two atlases (null = no field: the pixels no probe answers keep no diffuse), its
    /// render block for an identity view (PhotonIrradianceField::fillConstBufferData), the window word and the Y / Z
    /// counts; and the environment's SH, the field's own fallback (world axes, C0 .. C8).
    Ogre::TextureGpu *fieldIrradiance = nullptr;
    Ogre::TextureGpu *fieldDepth = nullptr;
    float field[24] = {};
    float fieldWin[3] = {};
    float envSh[9][3] = {};

    unsigned width = 0u, height = 0u;

    /// THE NEW PHOTON's TRACED REFLECTION: the pixels across one of its rays stands for (0: the view traces none, and the probes' lobe is
    /// whole), whether its pipeline stands, and the media along it (OgreScene::fogAlong; the air's table and its view, the stand-in's for none).
    unsigned reflect = 0u;
    bool reflectReady = false;
    float reflectFog[8][4] = {};
    Ogre::TextureGpu *reflectAir = nullptr;
    VkImageView reflectAirView = VK_NULL_HANDLE;
    /// ...and the view's last picture with the depth it was drawn at, both null where the chain keeps none (ChainDesc::screenSources); 1 asks it,
    /// 2 with no vouch (reflect.screenEverywhere), 0 not (reflect.screenOff); `reflectStill`: the arm reflect.motion at 0.
    Ogre::TextureGpu *lastPicture = nullptr, *lastDepth = nullptr;
    float reflectScreen = 1.0f;
    bool reflectStill = false;
    bool converged = false;   ///< the view's last published frame read `converged` (ConvergedStatus)

    /// THE TIER TABLE'S GATHER ROW for this scene (Photon.h `GiGatherFacts`,
    /// through `giQualityFacts` — the quality dial and the document's Epic
    /// tier): the stride, the octahedral resolution and the adaptive cap. Never
    /// the view's SSR row (GA-TIERROW). ...and the test door's overrides.
    GiGatherFacts facts;
    GatherTuning tuning;
    /// WHAT CHANGED THIS FRAME, WHERE (PHOTON-7 stage 8B, B1): the resume's inputs - the cells they reach resume, every
    /// other cell keeps its rest (rq_probe_resume.comp). The view-wide rest key, the inputs-busy and the hold-owed
    /// gates are DELETED with it: a write lands somewhere, and its cells resume when it lands.
    GatherRestInputs rest;
    /// THE FAST UPDATE's skin (PHOTON-7 stage 8B, B5): a skinned item was posed this frame (the skin pass's posed slots at
    /// this frame) - a ray hitting a skinned slot then counts as moving (rq_probe_gather.comp's fastRayMoving)
    bool fastSkinPosed = false;
    /// THE DEMAND'S DUE (SurfaceCache::demandDueFrames; 0: no span, stamp always): the view stamps the cards it reads at
    /// its rest indices [1, N + this] alone - its demand span (PHOTON-7 stage 10, the per-reader snapshot).
    unsigned demandDue = 0u;
    /// THE SCENE'S RESTART KEY (OgreScene::gatherRestartKey, PHOTON-GATHER-1d fix
    /// round): moves only on a DISCONTINUITY the history cannot follow per pixel
    /// — a light, sky or material write, an injection landing. A continuous
    /// transform write (an animation, a rider, a mover) is NOT one: reprojection
    /// follows it. It decides the SETTLED term (GatherStatus::settled), never the
    /// hold, which keeps `restKey`.
    unsigned long long restartKey = 0ull;
    /// THE VIEW'S CHAIN PARAMETERS THE ESTIMATE DEPENDS ON (PHOTON-7 stage 7, L2: a settings change is a change): the
    /// rough specular's gate against the view's traced reflection (roughGateFull / roughGateRamp, from the engine's
    /// hand-over) and the quadrature door. A move RESTARTS the view's settle and breaks its rest and hold (the
    /// held texel was gated by the old hand-over) - folded beside the scene's keys, never into them (it is the view's).
    unsigned long long chainKey = 0ull;

    /// THE PHOTON VIEW'S ScreenProbes OVERLAY (PHOTON-VIEW-1): the view's overlay
    /// texture (RGBA16F, the target's size) the integrate writes its probe discs
    /// into, or null (the view is not ScreenProbes: nothing is written).
    Ogre::TextureGpu *photonOverlay = nullptr;
    /// ...and which one (OgreView::photonOverlayGeneration: a re-created overlay
    /// may recycle the pointer).
    unsigned photonOverlayGeneration = 0u;
    /// ...and WHOSE picture it is: false = the integrate's ScreenProbes discs, true = the
    /// trace's GatherHits view (FAR-SUN-1: every probe's cell painted ray by ray).
    bool photonOverlayGatherHits = false;
    /// THE GATHER-HITS READBACK (FAR-SUN-1, the arm "gather.hitsReadback"): every uniform
    /// probe's rays recorded and read back (GatherStatus::rays); the view never holds.
    bool hitsReadback = false;
};

}   // namespace engine
}   // namespace jahshaka
