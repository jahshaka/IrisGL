// ATOM P3's SUBSTRATE — the cull's own device buffers (the result half of
// SPECS/atom/A4_SUBSTRATE_CULL_DESIGN.md section 1.1).
//
// WHY IT IS A CLASS AND NOT THREE LOCALS. The job never allocates per frame:
// every buffer here is sized to the GPU scene's slot CAPACITY — the quantity
// that DOUBLES (64, 128, 256...) and then stands still, never the slot COUNT,
// which moves on every attach — so a cull in a frame costs one small upload and
// three dispatches and no Vulkan allocation at all, and a grow happens as often
// as the table's own does. The probe this replaces created and destroyed five
// buffers per call, which was right for a proof and wrong for a substrate.
//
// NO VULKAN HERE EITHER (the same rule the GPU scene keeps): the results are
// Ogre `UavBufferPacked`s, which an `HlmsComputeJob` binds as SSBOs and Vulkan
// creates with INDIRECT_BUFFER_BIT already set — so the same buffer is legal as
// `vkCmdDispatchIndirect`'s argument (fork 1bccc3f93+a98e2b0af (was 0032)'s path, used here) and as a
// `vkCmdDrawIndexedIndirect` source for stage 3's own pass, with no patch and no
// `IndirectBufferPacked` (which Vulkan emulates in system memory at this pin and
// which therefore has no VkBuffer at all — the stage-0 spike's finding 7.2).
#ifndef JAHSHAKA_ENGINE_GPUCULL_H
#define JAHSHAKA_ENGINE_GPUCULL_H

#include <algorithm>
#include <cstdint>
#include <string>

namespace Ogre {
class UavBufferPacked;
class VaoManager;
}  // namespace Ogre

namespace jahshaka {
namespace engine {
namespace detail {

/// THE REQUEST, as the shaders read it: std430, all lanes vec4-sized
/// so C++ and GLSL agree with no padding rule to remember. The rows of the
/// view-projection are ROWS (row i in element i) for the same reason the
/// instance table's world transform is — a GLSL matrix in std430 is
/// column-major and a transposed read is silently right for a translation.
struct GpuCullParams {
    float    planes[24] = {};      ///< 6 x (a, b, c, d), inward, normalised
    float    viewProjRow[16] = {}; ///< row-major
    float    eye[4] = {};          ///< xyz the camera, w the LOD switch band (0 = none)
    float    lod[4] = {};          ///< x tolerance, y proj[1][1], z viewport height, w 1 = orthographic
    uint32_t counts[4] = {};       ///< x instances, y flagsRequired, z flagsForbidden, w mode
    uint32_t hzb[4] = {};          ///< x levels, y width, z height, w reverseZ
    /// THE CUT'S BUDGET (mode 3, ATOM-CLUSTER-CUT): x = the compacted index stream's
    /// capacity in indices, y = the drawn-cluster record capacity, z = where the stream's
    /// COARSE RESERVE begins (the main region is [0, z)), w = the first command of the
    /// TWO-SIDED RANGE (ATOM-TWO-SIDED-1, GpuCull::rangeFirst(1); 0 = none: every
    /// survivor's command is written at its survivor index).
    uint32_t cut[4] = {};
    /// THE VIEWPORT'S RECTANGLE IN THE PYRAMID'S MIP 0 (ATOM-OCCLUSION-1): x0, y0, width,
    /// height in texels — NDC spans the pass's viewport, which is a letterboxed view's
    /// inset and not its whole target. Width 0 = the whole pyramid. Read by the depth
    /// test alone; the jobs that declare a shorter struct read its prefix.
    uint32_t hzbRect[4] = {};
    /// THE PER-CLUSTER OCCLUSION (ATOM-8 stage 1; JahCullCut_cs.glsl, JahCullCutLate_cs.glsl): THIS frame's cull
    /// matrix (row-major; the pixel-centre test - viewProjRow is the PYRAMID's, last frame's in a first list), the
    /// pass's viewport in its target's pixels (x0, y0, w, h; w 0 = no pixel-centre test), and x = the per-cluster
    /// depth test on, y = the pixel-centre cull on, z = the rejected list's budget (entries), w = 1 a FIRST list
    /// (the hidden clusters are appended to its rejected list), 0 a late one (they are dropped).
    float    viewProjNowRow[16] = {};
    uint32_t viewRect[4] = {};
    uint32_t occl[4] = {};
    /// THE CUT'S OWN VIEW TERMS (Mesh.h ClusterCutView): xyz the view's forward axis (unit, world space), w the picture's
    /// height over the pass's. Read by the cut job alone.
    float    axis[4] = {};
};
static_assert(sizeof(GpuCullParams) == 368, "the cull request's layout is a shader contract");

class GpuCull {
public:
    ~GpuCull();
    /// Creates (or grows) the result buffers for `slotCapacity` instances.
    /// Refuses where there is no VaoManager — the headless boot, where every
    /// consumer keeps its CPU path.
    bool ensure(Ogre::VaoManager *vao, uint32_t slotCapacity, std::string &err);
    void destroy();
    bool live() const { return mParams != nullptr; }
    uint32_t capacity() const { return mCapacity; }

    Ogre::UavBufferPacked *params() const { return mParams; }
    Ogre::UavBufferPacked *visible() const { return mVisible; }
    Ogre::UavBufferPacked *levels() const { return mLevels; }
    Ogre::UavBufferPacked *survivors() const { return mSurvivors; }
    Ogre::UavBufferPacked *count() const { return mCount; }
    /// THE TEST'S AND THE COMPACT'S GROUP COUNT, an indirect dispatch's three words (BUGS-7): uploaded with each
    /// request. A group count set on the job is one of its PERMUTATION's properties (Ogre's num_thread_groups_x), so a
    /// scene that grew by one group needed a new compute permutation — under the background compiler a deferred cull,
    /// every frame of a load that kept adding instances (BUGS-7: 1,779 deferred tests over a 60-s Bistro
    /// stream-in), each one a frame with a hole.
    Ogre::UavBufferPacked *groups() const { return mGroups; }
    /// The draw commands: `capacity()` of them at the survivors' indices, then (the
    /// cut, mode 3) THE TWO-SIDED RANGE — `capacity()` more from `rangeFirst(1)`,
    /// count[17] of them written: the commands of the survivors flagged kGpuTwoSided
    /// (their command at the survivor index draws nothing), which the id pass and the
    /// caster cut draw with their no-cull pipeline (ATOM-TWO-SIDED-1); then the two MASKED
    /// ranges (rangeFirst).
    Ogre::UavBufferPacked *draws() const { return mDraws; }
    /// THE CUT'S RANGES (ENGINE-POLISH-ATOM-1 stage 3): range r's first command (0 the survivors', 1 two-sided,
    /// 2 MASKED - a cut-out's command, drawn by the passes' masked pipelines -, 3 masked two-sided), `capacity()`
    /// each; range r >= 1 counts its commands in count[16 + r] (rangeCountOffsetBytes).
    static constexpr uint32_t kRanges = 4u;
    uint32_t rangeFirst(uint32_t r) const { return r * mCapacity; }
    static constexpr uint32_t rangeCountOffsetBytes(uint32_t r) { return (16u + r) * 4u; }
    /// THE BAND'S DIRECTION STATE (fork 5230c9390+8282f6d70 (was 0075)'s `mHysteresisLod`, per list):
    /// three words a slot — the last level a BANDED request chose, and the node id
    /// and mesh it was chosen for (a slot renumbered by a removal, or a mesh swap,
    /// starts with no band). The only buffer that carries state between requests —
    /// a grow starts it over.
    Ogre::UavBufferPacked *held() const { return mHeld; }

    // ---- THE CUT (mode 3, ATOM-CLUSTER-CUT; SPECS/v2/CLUSTER_CUT_DESIGN.md D1/D2) --
    /// Makes the cut's per-frame buffers exist at the current budget: the larger of
    /// this list's own (grown when a cut it recorded reported an overflow —
    /// `noteCutOverflow`) and `sceneNeed`, the SCENE's high-water mark of the indices a
    /// cut asked for (OgreScene::cutIndexNeed) — so a view born into a heavy scene (a
    /// screenshot, a thumbnail: two frames of life) starts at the size the scene needs.
    /// THE COARSE RESERVE (ATOM-8, R8): `rootCutReserve` = the scene's ROOT CUTS summed over its attached slots
    /// (GpuScene::rootCutIndices: what every object drawn at its coarsest asks for at once - the honest upper bound of
    /// the overflow arm's need), and the budget grows until the main region holds `sceneNeed` beside it.
    bool ensureCut(Ogre::VaoManager *vao, std::string &err, uint32_t sceneNeed = 0u, uint32_t rootCutReserve = 0u);
    /// THE COMPACTED INDEX STREAM: the drawn clusters' corners, mesh-local vertex
    /// indices (32-bit), each surviving instance's run contiguous; the id pass binds
    /// it as its index buffer (the identity buffer it replaced is deleted).
    Ogre::UavBufferPacked *cutStream() const { return mCutStream; }
    /// Per stream TRIANGLE, the id image's y word (`cluster << 8 | local triangle`)
    /// and the cluster's DAG depth (the x word's top byte): two words a triangle.
    Ogre::UavBufferPacked *cutTriWords() const { return mCutTriWords; }
    /// One uvec4 per DRAWN CLUSTER: (slot, the cluster's global index, its first
    /// index in the stream, its depth) — the emit job's work list.
    Ogre::UavBufferPacked *cutRecords() const { return mCutRecords; }
    /// Per SLOT: the instance's first TRIANGLE in the stream (the id pass's fragment
    /// adds gl_PrimitiveID to it).
    Ogre::UavBufferPacked *cutSlotBase() const { return mCutSlotBase; }
    uint32_t cutIndexBudget() const { return mCutIndexBudget; }
    // ---- THE PER-CLUSTER OCCLUSION (ATOM-8 stage 1) -------------------------------
    /// A FIRST list's REJECTED CLUSTERS (uvec4 slot, global cluster, depth, 0 an entry) and a LATE list's per-cluster
    /// draws (kRanges x budget commands: one per cluster drawn late, firstInstance = the entry) and their IDENTITY
    /// TABLE (uvec2 slot, first stream triangle, at the entry) - made by ensureOcclusion, at the list's budget.
    Ogre::UavBufferPacked *rejected() const { return mRejected; }
    Ogre::UavBufferPacked *clusterDraws() const { return mClusterDraws; }
    Ogre::UavBufferPacked *clusterIds() const { return mClusterIds; }
    uint32_t rejectedBudget() const { return mRejectedBudget; }
    /// A late list's per-cluster ranges' stride (commands a range): the first list's rejected budget its request
    /// read (JahCullCutLate_cs.glsl places range r's commands from r x the stride).
    uint32_t clusterStride() const { return mClusterStride; }
    void setClusterStride(uint32_t n) { mClusterStride = n; }
    /// `late` false: the rejected list; true: the per-cluster draws and the identity table. Sized to the budget the
    /// list wants (65,536 entries first; doubled from an overflow read back, noteRejectedOverflow, to 1 M).
    bool ensureOcclusion(Ogre::VaoManager *vao, bool late, std::string &err);
    void noteRejectedOverflow(uint32_t overflowed, uint32_t asked);
    /// The late list follows the first's rejected budget (it draws what the first rejected).
    void followRejectedBudget(const GpuCull &first) { mRejectedWant = std::max(mRejectedWant, first.mRejectedWant); }
    static constexpr uint32_t kRejectedBudgetFirst = 65536u;
    static constexpr uint32_t kRejectedBudgetCeiling = 1024u * 1024u;
    /// THE VAOMANAGER FRAME the list last recorded a request in (OgreScene::recordGpuCull): a reader of its buffers
    /// later in a frame (the density instruments, OgreAtomDensity.cpp) knows whether they hold THIS frame's cut.
    uint32_t recordedFrame() const { return mRecordedFrame; }
    void noteRecorded(uint32_t frame) { mRecordedFrame = frame; }
    uint32_t cutRecordBudget() const { return mCutRecordBudget; }
    /// Where the coarse reserve begins: the stream less the reserve (ATOM-8 R8: the scene's root cuts, never more than
    /// half a budget - the budget doubles until it holds the main need beside it, to the ceiling).
    uint32_t cutMainBudget() const { return mCutIndexBudget - reserveFor(mCutIndexBudget); }
    uint32_t reserveFor(uint32_t budget) const { return std::min(mRootCutReserve, budget / 2u); }
    /// A TEST DOOR (the overflow's proof): the next budget is `indices`, the scene's
    /// high-water mark is ignored by this list, and overflows still double it.
    void setCutBudgetForTest(uint32_t indices) {
        mCutWantBudget = indices;
        mCutIgnoreScene = true;
        mCutForceCreate = true;
    }
    /// THE OVERFLOW, as the stats ring read it back: the budget doubles (to the
    /// ceiling) before the next cut. The frames in flight lose no object — an instance
    /// that does not fit draws its ROOT CUT from the coarse reserve (JahCullCut_cs) —
    /// unless even the reserve is full, which is counted apart.
    void noteCutOverflow(uint32_t overflowedInstances, uint32_t indicesAsked, uint32_t recordsAsked);
    /// THE LATE LIST FOLLOWS THE FIRST (ATOM-OCCLUSION-1, the Fable read's F1): the
    /// disocclusion pass can hold the whole frame the frame after a cut, so its next budget
    /// is at least the first list's — one seed for both lists, whatever either one learnt
    /// (the scene's high-water mark, an overflow, a test door) — before it records.
    void followCutBudget(const GpuCull &first) {
        const uint32_t want = std::max(first.mCutWantBudget, first.mCutIndexBudget);
        if (want > mCutWantBudget) {
            mCutWantBudget = want;
            if (mCutIndexBudget < want) mCutForceCreate = true;
        }
    }
    /// The first budget and the ceiling (indices): 2 M (700 k triangles; 8 MB of stream
    /// + 5.3 MB of triangle words + 1.3 MB of records = ~15 MB a view) growing from what
    /// was asked to 32 M; a view of a scene that has needed more starts at the scene's
    /// high-water mark. NOT 8 M (the fix round's ask): with 8 M a view the selftest's
    /// fixture B flipped two pixels at the gizmo's Z handle in 5 of 7 runs (0 of 12 at
    /// 2 M, same code) — a layout-sensitive read somewhere, owner not found; reported.
    static constexpr uint32_t kCutIndexBudgetFirst = 2u * 1024u * 1024u;
    static constexpr uint32_t kCutIndexBudgetCeiling = 32u * 1024u * 1024u;
    /// Records per index of budget: one record per 24 indices (8 triangles).
    static constexpr uint32_t kCutIndicesPerRecord = 24u;

    /// Elements of the count buffer. [0] is the survivor count (a draw's
    /// drawCount); [1..3] are job 3's thread-group counts, which is where
    /// fork 1bccc3f93+a98e2b0af (was 0032)'s indirect dispatch reads them from — hence the offset below;
    /// [4] the triangles the commands draw (the stats). THE CUT'S (mode 3):
    /// [5..7] the cut job's groups (one per survivor), [8..10] the emit job's
    /// groups (one per drawn-cluster record, [8] = records written), [11] the
    /// stream's cursor (indices reserved), [12] instances that did not fit the
    /// budget (drawn nothing this frame), [13] the indices they asked for, [14] the
    /// (instance, cluster) pairs the rule evaluated, [15] the coarse reserve's cursor.
    /// (Since the fix round: [12] = instances drawn COARSE — their root cut, from the
    /// reserve — and [13] = instances drawn NOTHING, neither fitting.)
    /// THE DEPTH TEST'S (ATOM-OCCLUSION-1): [16] the instances the pyramid REJECTED
    /// (the test's visibility word 2 — the set the disocclusion pass tests again);
    /// [17] THE TWO-SIDED RANGE'S command count (ATOM-TWO-SIDED-1: the draw count of
    /// the no-cull draw, from `rangeFirst(1)`); [18..19] THE MASKED RANGES' (ENGINE-POLISH-ATOM-1 stage 3:
    /// the masked and the masked two-sided commands, from rangeFirst(2) and rangeFirst(3)).
    /// ATOM-8 (the per-cluster occlusion): [20..22] the LATE CUT's dispatch (x = ceil(entries reserved / 64), 1, 1),
    /// [23] the rejected-cluster entries the first cut wrote, [24] the rejected clusters past the list's budget that
    /// it drew instead (never dropped), [25] the clusters the pixel-centre test culled (their rectangle covers no pixel centre),
    /// [26..28] THE DRAWN REDUCE's dispatch (the density instruments, OgreAtomDensity.cpp: x = ceil(records / 64),
    /// kept by the cut's lane 0 beside the record cursor [8]), [29..32] the late list's PER-CLUSTER ranges' command
    /// counts (range r at 29 + r: the survivors', two-sided, masked, masked two-sided), [33] the clusters the depth
    /// test kept although the sphere's CENTRE lies behind the occluders (the sphere's depth slack) and [34] their
    /// triangles, [35] the clusters a LATE test found behind this frame's depth and dropped, [36] the clusters the
    /// depth test kept with the FAR PLANE under their rectangle (the sky class) and [37] their triangles, [38] the
    /// rejected list's CURSOR (entries reserved: [23] is the accepted count, [24] the overflowed-and-drawn).
    static constexpr uint32_t kCountElements = 39u;
    static constexpr uint32_t clusterRangeCountOffsetBytes(uint32_t r) { return (29u + r) * 4u; }
    static constexpr uint32_t kIndirectOffsetBytes = 4u;
    static constexpr uint32_t kCutIndirectOffsetBytes = 5u * 4u;
    static constexpr uint32_t kEmitIndirectOffsetBytes = 8u * 4u;
    static constexpr uint32_t kLateCutIndirectOffsetBytes = 20u * 4u;
    static constexpr uint32_t kDrawnIndirectOffsetBytes = 26u * 4u;
    /// Threads per group of all three jobs (JahshakaCompute.material.json) and
    /// the width of the compaction's shared-memory scan.
    static constexpr uint32_t kThreadsPerGroup = 64u;
    static constexpr uint32_t kDrawWords = 5u;   ///< a VkDrawIndexedIndirectCommand

private:
    Ogre::VaoManager *mVao = nullptr;
    Ogre::UavBufferPacked *mParams = nullptr;
    Ogre::UavBufferPacked *mVisible = nullptr;
    Ogre::UavBufferPacked *mLevels = nullptr;
    Ogre::UavBufferPacked *mSurvivors = nullptr;
    Ogre::UavBufferPacked *mCount = nullptr;
    Ogre::UavBufferPacked *mDraws = nullptr;
    Ogre::UavBufferPacked *mHeld = nullptr;
    Ogre::UavBufferPacked *mGroups = nullptr;
    uint32_t mCapacity = 0u;
    Ogre::UavBufferPacked *mCutStream = nullptr;
    Ogre::UavBufferPacked *mCutTriWords = nullptr;
    Ogre::UavBufferPacked *mCutRecords = nullptr;
    Ogre::UavBufferPacked *mCutSlotBase = nullptr;
    uint32_t mCutIndexBudget = 0u, mCutRecordBudget = 0u, mCutSlotCapacity = 0u;
    uint32_t mCutWantBudget = kCutIndexBudgetFirst;
    bool mCutIgnoreScene = false;
    uint32_t mRecordedFrame = ~0u;
    uint32_t mRootCutReserve = 0u;
    Ogre::UavBufferPacked *mRejected = nullptr;
    Ogre::UavBufferPacked *mClusterDraws = nullptr;
    Ogre::UavBufferPacked *mClusterIds = nullptr;
    uint32_t mRejectedBudget = 0u, mRejectedWant = kRejectedBudgetFirst, mClusterStride = 0u;
    bool mCutForceCreate = false;   ///< the test door's budget may be SMALLER than the current one
};

}  // namespace detail
}  // namespace engine
}  // namespace jahshaka

#endif  // JAHSHAKA_ENGINE_GPUCULL_H
