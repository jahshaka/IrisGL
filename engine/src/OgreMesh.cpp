// Mesh creation, update and destruction, plus the v2 geometry builder.
#include "EnginePrivate.h"
#include "GpuScene.h"
#include "SkinCache.h"
#include <OgreItem.h>
#include <OgreSubItem.h>
#include <OgreSubMesh2.h>

#include <OgreLodStrategy.h>
#include <OgreLodStrategyManager.h>
#include <OgreViewport.h>
#include <OgreLodStrategyPrivate.inl>
#include "photon/voxel/PhotonVoxelizer.h"

#include <cstring>
#include <string>
#include <algorithm>
#include <unordered_map>
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Math.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Stats.h"

namespace jahshaka { namespace engine { namespace detail {

// ---- ATOM stage 1: THE VIEW'S LOD RULE, EVALUATED PER PASS ------------------
//
// THE STRATEGY IS OURS BECAUSE THE QUANTITY IS OURS. Ogre ships four: two
// distance strategies, whose per-object value carries no projection term at
// all, and two pixel-count ones, whose value is a projected AREA. Ours is the
// only one that speaks the currency the bake produces — a world-space DEVIATION
// — so the mesh's thresholds can be the BAKED ERRORS THEMSELVES and the level
// the renderer picks is `lodLevelForWorldError` (Mesh.h) evaluated by Ogre's
// own four-wide SoA loop:
//
//     value = (distance(centre, eye) - radius) * 2 * budget / (proj[1][1] * H)
//
// i.e. the world-space error that covers `budget` pixels at THIS pass's camera
// and THIS pass's render target. Every pass evaluates its own: the view, a
// planar reflector's virtual camera, a probe cube face, a 256-pixel thumbnail,
// and each eye of a headset. A 2160x2376 VR eye gets the same PIXEL error as
// the desktop window, which is the whole point (the reference-projection
// version got twice it).
//
// WHAT WE DO NOT DO, and why it is not a workaround: nothing here reaches into
// the pin. `LodStrategy` is the engine's documented extension point,
// `LodStrategy::lodSet` is public and is the ONE function MovableObject grants
// friendship to, and `LodStrategyManager::addStrategy` takes ownership exactly
// as it does for upstream's four. The only pin change this lane makes is
// fork 5230c9390+8282f6d70 (was 0075), which adds the hysteresis band `lodSet` has no way to
// express (the switch is a step in both directions otherwise).
//
// AT 1080 LINES AND 45 DEGREES THIS IS ARITHMETICALLY THE OLD RULE: the stage-1
// thresholds were `error * proj11 * 0.5 * 1080 / budget` and the strategy's
// value was `distance - radius`, so the comparison is the same one multiplied
// through by the same constant. Every rig picture at 1920x1080 is therefore
// byte-identical; an OFFSCREEN shot at 640x360 is NOT, and correctly so — a
// third of the lines is a third of the pixels an error covers.
namespace {

/// THE MESH's TRUE BOUNDING RADIUS (GATHER-TRUTH-1 stage 4, the lead's ruling on the false premise): the farthest of
/// `count` xyz positions from the box's centre - Mesh::getBoundingSphereRadius() holds this, never the box's
/// half-diagonal (sqrt(3) r for a sphere). Nothing of Ogre culls by it (Item's local radius is its box's, OgreItem.cpp);
/// the gather's emitter targets read it (RayQueryTier::updateEmitterTable), centred on the box's centre.
float trueRadius(const float *xyz, size_t count, const Ogre::Aabb &box) {
    float r2 = 0.0f;
    for (size_t v = 0; v < count; ++v)
        r2 = std::max(r2, (Ogre::Vector3(xyz[3 * v], xyz[3 * v + 1], xyz[3 * v + 2]) - box.mCenter).squaredLength());
    return std::sqrt(r2);
}

class JahWorldErrorLodStrategy final : public Ogre::LodStrategy
{
public:
    JahWorldErrorLodStrategy() : Ogre::LodStrategy("jah_world_error") {}

    /// The finest level's threshold: no view can afford a negative deviation.
    Ogre::Real getBaseValue() const override { return Ogre::Real(0); }

    /// The value is multiplied by the bias, so a factor passes through: larger
    /// affords more error, i.e. swaps to a coarser level sooner.
    Ogre::Real transformBias(Ogre::Real factor) const override { return factor; }

    Ogre::Real getValueImpl(const Ogre::MovableObject *object,
                            const Ogre::Camera *camera) const override
    {
        const Ogre::Real perPixel = worldPerPixel(camera) * camera->_getLodBiasInverse();
        const Ogre::Real meshUnits = meshUnitsPerWorldUnit(object->getLocalRadius(),
                                                           object->getWorldRadius());
        if (camera->getProjectionType() == Ogre::PT_ORTHOGRAPHIC) return perPixel * meshUnits;
        const Ogre::Real d = object->getWorldAabb().mCenter.distance(camera->getDerivedPosition()) -
                             object->getWorldRadius();
        return std::max(d, Ogre::Real(0)) * perPixel * meshUnits;
    }

    /// `padding` is the object memory manager's dummy, the owner of every unused slot of
    /// the range (fork LOD-RACE-1): `lodSet` skips it, so no two SceneManager workers ever
    /// write the one object their ranges' padding shares.
    void lodUpdateImpl(const size_t numNodes, Ogre::ObjectData objData,
                       const Ogre::Camera *camera, Ogre::Real bias,
                       Ogre::Real hysteresis, const Ogre::MovableObject *padding) const override
    {
        OGRE_ALIGNED_DECL(Ogre::Real, lodValues[ARRAY_PACKED_REALS], OGRE_SIMD_ALIGNMENT);
        const Ogre::Real perPixel = worldPerPixel(camera) * camera->_getLodBiasInverse() * bias;

        // THE INSTANCE'S SCALE, PACK BY PACK (ATOM-RESUMES-1 item 1). Ogre's
        // `advanceLodPack()` carries the owner, the world AABB and the WORLD
        // radius and NOT the local one (Math/Array/OgreObjectData.h) — no
        // upstream strategy ever needed a mesh-space quantity — so this walk
        // advances that one pointer itself. It is valid and in step with the
        // rest: `SceneManager::updateAllLodsThread` fills the whole ObjectData
        // from the memory manager and advances EVERY pointer together
        // (`advancePack`) before handing the range over, and `objData` arrives
        // BY VALUE, so this is our own copy of a public member of a public
        // struct — nothing private is reached into and no pin change is owed.
        const Ogre::Real *RESTRICT_ALIAS localRadiusPtr = objData.mLocalRadius;

        // ORTHOGRAPHIC: one pixel is the same world length everywhere in the
        // frustum, so the allowed error does not depend on the object's
        // DISTANCE at all and that term must NOT enter — an orthographic view
        // that simplified what is far from the camera would be a plain defect.
        // It does depend on the object's SCALE, like every other pass: the
        // thresholds are mesh units.
        if (camera->getProjectionType() == Ogre::PT_ORTHOGRAPHIC) {
            const Ogre::ArrayReal flat(Ogre::Mathlib::SetAll(perPixel));
            for (size_t i = 0; i < numNodes; i += ARRAY_PACKED_REALS) {
                const Ogre::ArrayReal *RESTRICT_ALIAS localRadius =
                    reinterpret_cast<const Ogre::ArrayReal * RESTRICT_ALIAS>(localRadiusPtr);
                const Ogre::ArrayReal *RESTRICT_ALIAS worldRadius =
                    reinterpret_cast<const Ogre::ArrayReal * RESTRICT_ALIAS>(objData.mWorldRadius);
                const Ogre::ArrayReal v = flat * meshUnitsPerWorldUnit(*localRadius, *worldRadius);
                CastArrayToReal(lodValues, v);
                lodSet(objData, lodValues, hysteresis, padding);
                objData.advanceLodPack();
                localRadiusPtr += ARRAY_PACKED_REALS;
            }
            return;
        }

        Ogre::ArrayVector3 cameraPos;
        cameraPos.setAll(camera->_getCachedDerivedPosition());
        const Ogre::ArrayReal scale(Ogre::Mathlib::SetAll(perPixel));
        const Ogre::ArrayReal zero(Ogre::Mathlib::SetAll(Ogre::Real(0)));

        for (size_t i = 0; i < numNodes; i += ARRAY_PACKED_REALS) {
            Ogre::ArrayReal *RESTRICT_ALIAS worldRadius =
                reinterpret_cast<Ogre::ArrayReal * RESTRICT_ALIAS>(objData.mWorldRadius);
            const Ogre::ArrayReal *RESTRICT_ALIAS localRadius =
                reinterpret_cast<const Ogre::ArrayReal * RESTRICT_ALIAS>(localRadiusPtr);
            // The SAME quantity the distance strategy computes — the distance
            // from the bounding SPHERE — turned into a world error by one
            // scalar the whole pass shares, and then into the MESH's own units
            // by this instance's scale, because that is what the thresholds are
            // measured in (`applyLodValues`, below).
            Ogre::ArrayReal v = objData.mWorldAabb->mCenter.distance(cameraPos) - (*worldRadius);
            v = Ogre::Mathlib::Max(v, zero) * scale * meshUnitsPerWorldUnit(*localRadius, *worldRadius);
            CastArrayToReal(lodValues, v);
            // The band is THIS PASS'S (fork 5230c9390+8282f6d70 (was 0075)): the value is the same
            // arithmetic for every pass, the band is not.
            lodSet(objData, lodValues, hysteresis, padding);
            objData.advanceLodPack();
            localRadiusPtr += ARRAY_PACKED_REALS;
        }
    }

private:
    /// MESH UNITS PER WORLD UNIT for one instance — the `meshToWorldScale`
    /// divisor of the quality currency (`allowedWorldError`, Mesh.h), read
    /// straight off the bounds Ogre already maintains.
    ///
    /// `mWorldRadius = mLocalRadius * max(derivedScale.x, .y, .z)` — verified in
    /// the pin at `MovableObject::updateAllBounds` (OgreMovableObject.cpp:418-422,
    /// `*worldRadius = (*localRadius) * parentScale.getMaxComponent()`) and at
    /// its single-object twin `updateSingleWorldRadius` (:356-362) — so this
    /// ratio IS 1 / (largest axis scale), which is exactly the quantity the GPU
    /// cull derives from the longest row of its 3x4 world matrix
    /// (JahCullTest_cs.glsl) and the cascade passes to `allowedWorldError`.
    /// Reading it off the radii costs one divide per PACK and needs no transform.
    ///
    /// A zero world radius (a point object, or one whose bounds have never been
    /// updated) answers 1: there is no scale to read, and the alternative is an
    /// infinity that would pin every such object to the coarsest level.
    static Ogre::Real meshUnitsPerWorldUnit(Ogre::Real localRadius, Ogre::Real worldRadius)
    {
        return worldRadius > Ogre::Real(1e-6) ? localRadius / worldRadius : Ogre::Real(1);
    }

#if ARRAY_PACKED_REALS > 1
    /// The packed form of the same expression. The divisor is FLOORED before
    /// the divide, so no lane can produce an infinity of its own, and the
    /// select is `CmovRobust` (a true bitwise select) and NOT `Cmov4`: THE
    /// PADDING LANES OF A PACK CARRY WHATEVER THE ARRAY MEMORY MANAGER LEFT
    /// THERE (measured: a 500-instance scene aborted this suite on Cmov4's
    /// "Passing NaN values" assertion in a Debug engine), and a select that
    /// arithmetics its two arguments together — which is what Cmov4 does,
    /// `arg2 + ((arg1 - arg2) & mask)` — spreads one lane's NaN over the whole
    /// register. A padding lane's value is meaningless either way: its owner is
    /// a dummy object whose level nothing draws.
    static Ogre::ArrayReal meshUnitsPerWorldUnit(Ogre::ArrayReal localRadius,
                                                 Ogre::ArrayReal worldRadius)
    {
        const Ogre::ArrayReal safe = Ogre::Mathlib::Max(worldRadius, Ogre::Mathlib::fEpsilon);
        return Ogre::Mathlib::CmovRobust(
            localRadius / safe, Ogre::Mathlib::ONE,
            Ogre::Mathlib::CompareGreater(worldRadius, Ogre::Mathlib::fEpsilon));
    }
#endif

    /// The world-space error one metre of view distance can hide at this
    /// camera's projection and its render target's height (a length per metre
    /// of distance); for an orthographic camera, the world length of one pixel
    /// outright. Constant across a pass, so it is computed once per
    /// `lodUpdateImpl` rather than per object.
    ///
    /// THE ARITHMETIC IS THE QUALITY CURRENCY'S (Types.h, SUB-ERROR): one
    /// sample's world footprint at one metre, times the budget in samples. It
    /// used to be spelled out here; the spelling is now shared with the
    /// cascade, the card and the GPU cull, and `engine.lod_rule_parity` holds
    /// the GLSL copy to it.
    ///
    /// IT CARRIES NO `meshToWorldScale` AND IT MUST NOT: the divisor is the
    /// INSTANCE'S, not the pass's, so it is applied per object in the loops
    /// above (`meshUnitsPerWorldUnit`). Ogre's LOD values are per MESH
    /// (`applyLodValues`, which writes `MeshData::lodBounds` straight in) and
    /// this value is a WORLD length, so a 10x-scaled instance compared against
    /// a bound measured in mesh units used to take a level whose real deviation
    /// was ten times what it asked for — the cascade's rule (the voxel gather,
    /// `OgreScene::cascadeGatherInputs`) and the GPU cull always divided by the
    /// instance's scale and the strategy did not (ATOM-SUBSTRATE-1 finding,
    /// 2026-09-22; fixed by ATOM-RESUMES-1 item 1, which also made the strategy
    /// the third copy under `engine.lod_rule_parity`; the scale is the longest
    /// COLUMN everywhere since ATOM-VOXEL-2 — `worldMaxAxisScale`). A scaled
    /// instance's picture MOVES with the fix, and correctly so: an unscaled
    /// one's does not, because the ratio is exactly 1 there.
    ///
    /// THE THRESHOLD IS THE CAMERA'S (ATOM-3 stage 1): this is ONE pixel's world error; the
    /// callers multiply it by the camera's own LOD factor (`_getLodBiasInverse`), which a VIEW
    /// camera carries as the World Mode's pixel-error row (OgreView::syncLodTolerance: Low 4 ..
    /// Epic 1) and a SHADOW MAP's camera — the pass walks the map's own camera, SHADOW-LOD-1 —
    /// keeps at Ogre's 1: the view/map split is which camera walks, never a flag here.
    static Ogre::Real worldPerPixel(const Ogre::Camera *camera)
    {
        // A pass whose camera has never been given a viewport cannot be
        // measured; the pin's own pixel strategies dereference it blind. The
        // reference height keeps such a pass on the stage-1 numbers instead of
        // crashing, and there is no such pass in this engine today.
        const Ogre::Viewport *vp = camera->getLastViewport();
        const Ogre::Real height = vp ? Ogre::Real(vp->getActualHeight()) : Ogre::Real(1080);
        if (!(height > 0.0f)) return Ogre::Real(0);
        if (camera->getProjectionType() == Ogre::PT_ORTHOGRAPHIC) {
            const Ogre::Real orthoH = camera->getOrthoWindowHeight();
            return allowedWorldError(kLodBudgetPixels,
                                     sampleFootprintOrtho(float(orthoH), float(height)));
        }
        const Ogre::Matrix4 &proj = camera->getProjectionMatrix();
        const Ogre::Real p11 = proj[1][1];
        // One metre of distance: the per-object value multiplies this by its own.
        return allowedWorldError(
            kLodBudgetPixels, sampleFootprintPerspective(1.0f, float(p11), float(height)));
    }
};

}   // namespace

// THE SWITCH HYSTERESIS (ATOM-3 A7, fork 5230c9390+8282f6d70 (was 0075)), as a fraction of the
// threshold being crossed. Upstream's `lodSet` flips at the exact threshold in
// both directions, so an object parked on one changes level every frame the
// camera dithers — 71 pops in 600 frames on a camera oscillating by 2 % of the
// switch distance; 0 with this band, and every real transition kept at 20 %
// (spikes/atom-3/FINDINGS.md §4). 0.10 holds the level across a 10 % window of
// the switch distance, which is ~0.6 m of dolly travel at the measured pose and
// is bounded by construction: a value genuinely past the band switches on the
// frame it gets there.
//
// IT IS A PER-PASS NUMBER (ATOM-3-FIX; fork 5230c9390+8282f6d70 (was 0075) amended): it reaches
// `lodSet` from the PASS DEFINITION that asked for the LOD update, so the
// watched view carries it and a planar reflector's mirrored camera, a PiP
// inset, a probe cube face and a thumbnail do not (they take the exact level
// their own value asks for, which is what keeps a capture assertable). The
// route is `ChainDesc::lodHysteresis` -> `chain::build`'s sweep over the
// view's own scene passes -> `CompositorPassSceneDef::mLodHysteresis`. The
// first version of the band was process-wide state on the strategy, which made
// the direction state one slot per OBJECT shared by every camera in the frame
// — see the patch header.
static const float kLodHysteresis = 0.10f;

// What a WATCHED view's scene passes get. Zero everywhere else, by construction.
float jahLodHysteresis()
{
    return kLodHysteresis;
}

// (THE SUITE'S WAY IN IS NO LONGER HERE — LOD-LATCH-1, 2026-09-18. A band is
// only ever given to a view a person watches over time, and `View::readPixels`
// refuses an on-screen view, so the suite that reads what the band does needs an
// offscreen view WITH a band. That used to be a process-wide env latch,
// `JAHSHAKA_LOD_HYSTERESIS_OFFSCREEN`, read once by a function-local static; it
// is now `View::setLodHysteresisOffscreen`, a per-view field beside PostFx's,
// the overlay's and the PiP's own `allowOffscreen` — one picture's property, in
// the description of that picture, settable by a host. Unset it still is
// everywhere else: every thumbnail, preview, screenshot and pixel suite takes
// the exact level, frame after frame.)

// Registered once per process, before any mesh's LOD values are written
// (`applyLodValues` reads the default strategy's base value) and before any
// Item exists (`Item::_initialise` caches the value array's address). The
// manager OWNS what it is given, exactly as it owns upstream's four.
void installJahLodStrategy()
{
    Ogre::LodStrategyManager &mgr = Ogre::LodStrategyManager::getSingleton();
    if (mgr.getStrategy("jah_world_error") == nullptr)
        mgr.addStrategy(OGRE_NEW JahWorldErrorLodStrategy());
    mgr.setDefaultStrategy("jah_world_error");
}

// ---- Meshes ----
MeshId OgreScene::createMesh(const MeshData &data, MeshId id) {
    if (hostPosts()) {   // THE HOST'S CREATE (U3 4a): an id it reserves, the create a message owning the data
        const MeshId mid = id ? id : reserveMeshId();
        // ONE COPY, SHARED (decision 46): the host's data copied once into a shared block the message carries.
        auto shared = std::make_shared<const MeshData>(data);
        postScene([shared, mid](OgreScene &s) { return s.createMesh(*shared, mid) != 0; });
        return mid;
    }
    if (id && mMeshes.count(id)) { mError = "createMesh: the id is already a mesh of this scene"; return 0; }
    if (data.positions.empty() || data.positions.size() % 3 != 0) { mError = "createMesh: positions must be xyz triples"; return 0; }
    if (data.indices.empty() || data.indices.size() % 3 != 0)     { mError = "createMesh: indices must be triangles"; return 0; }
    const size_t nv = data.vertexCount();
    for (unsigned i : data.indices) if (i >= nv) { mError = "createMesh: index out of range"; return 0; }
    // THE LOD LEVELS ARE VALIDATED HERE AND NOWHERE ELSE (ATOM inventory row
    // AT-DUP as amended by the lane's audit). `buildMeshV2` used to re-walk every
    // index of every level and silently END THE CHAIN at the first bad one; 1.7
    // deleted that because the BAKE is the validator and a bake cannot deliver a
    // malformed level (`MeshBake::readMesh` refuses the blob). But `createMesh` is
    // a PUBLIC boundary and three suites hand-build `lodIndices`, so the deletion
    // left a hand-built level going straight to the GPU as an out-of-range index
    // buffer — a driver fault, not a message. One O(indices) pass per upload, the
    // same price level 0 already pays, and the answer is a REFUSAL with a reason.
    for (size_t L = 0; L < data.lodIndices.size(); ++L) {
        const std::vector<unsigned> &level = data.lodIndices[L];
        if (level.empty() || level.size() % 3 != 0) {
            mError = "createMesh: LOD level " + std::to_string(L + 1) +
                     " is not a positive whole number of triangles";
            return 0;
        }
        for (unsigned i : level)
            if (i >= nv) {
                mError = "createMesh: LOD level " + std::to_string(L + 1) +
                         " names vertex " + std::to_string(i) + " of " + std::to_string(nv);
                return 0;
            }
    }
    if (!data.lodBounds.empty() && data.lodBounds.size() != data.lodIndices.size()) {
        mError = "createMesh: one bound per LOD level, or none at all";
        return 0;
    }
    // ATOM stage 2: THE CLUSTER DAG, validated here for the chain's reason — this
    // is the public boundary, and a cluster range outside its stream, an index
    // past the vertices or a link to a group that does not exist would reach the
    // GPU as a fault (stage 3) instead of a refusal with a reason. All three
    // tables are present together or not at all.
    if (!data.clusters.empty() || !data.clusterGroups.empty() || !data.clusterIndices.empty()) {
        if (data.clusters.empty() || data.clusterGroups.empty() || data.clusterIndices.empty() ||
            data.clusterIndices.size() % 3 != 0) {
            mError = "createMesh: a cluster DAG needs clusters, groups and a whole-triangle stream";
            return 0;
        }
        for (unsigned i : data.clusterIndices)
            if (i >= nv) { mError = "createMesh: the cluster stream names vertex " + std::to_string(i); return 0; }
        const long long groups = (long long)data.clusterGroups.size();
        for (size_t c = 0; c < data.clusters.size(); ++c) {
            const MeshCluster &cl = data.clusters[c];
            if (cl.indexCount == 0 || cl.indexCount % 3 != 0 ||
                (unsigned long long)cl.firstIndex + cl.indexCount > data.clusterIndices.size() ||
                cl.group < 0 || cl.group >= groups || cl.refined < -1 || cl.refined >= groups) {
                mError = "createMesh: cluster " + std::to_string(c) + " is out of its tables";
                return 0;
            }
        }
    }
    // EVERY LEVEL A CARD NAMES IS A LEVEL OF THE CHAIN (DAG-CHAIN-VALIDATE-1). A card's
    // `lodLevel` is a capture DECISION the surface cache spends on the Item
    // (SurfaceCache::passPreExecute -> Item::_setCurrentMeshLod), and the render queue
    // indexes the Item's VAO lists with it — a level past the chain reads past the
    // list's end. ATOM-SHADOWS-1's F1 was that input: a BAKED MeshData with its chain
    // stripped (lodIndices / lodErrors / lodBounds cleared) and its cards kept crashed
    // Ogre's caster queue (RenderQueue::addRenderable, RQ 10, the capture's shadow node
    // then). NOT the DAG's depth: a product bake's DAG is routinely deeper than its
    // chain (atom.dag_chain_validate prints both) and nothing indexes a VAO list by it.
    // THE CHAIN THAT IS BUILT, not the one handed in: the upload keeps the coarser
    // levels only for a static mesh whose every level carries a bound (buildMeshV2's
    // `accepted`) — otherwise level 0 alone, and a card at level 1 walks past it.
    {
        const size_t builtLevels =
            1u + ((!data.dynamic && data.lodBounds.size() == data.lodIndices.size()) ? data.lodIndices.size() : 0u);
        for (size_t c = 0; c < data.cards.size(); ++c)
            if (size_t(data.cards[c].lodLevel) >= builtLevels) {
                mError = "createMesh: card " + std::to_string(c) + " captures LOD level " +
                         std::to_string(unsigned(data.cards[c].lodLevel)) + " but the chain builds " +
                         std::to_string(builtLevels) + " level(s)";
                return 0;
            }
    }
    if (!data.normals.empty() && data.normals.size() != data.positions.size()) { mError = "createMesh: normals count mismatch"; return 0; }
    if (!data.uvs.empty() && data.uvs.size() != nv * 2) { mError = "createMesh: uv count mismatch"; return 0; }
    if (!data.blendIndices.empty() && !data.hasSkinData()) {
        mError = "createMesh: blend indices/weights must be 4 per vertex, both present";
        return 0;
    }
    JAH_TRY {
        MeshRec rec; rec.name = processUniqueName("mesh");
        rec.dynamic = data.dynamic;
        rec.hasSkinData = data.hasSkinData();
        for (unsigned char b : data.blendIndices)
            rec.maxBlendIndex = std::max(rec.maxBlendIndex, unsigned(b));
        Ogre::IndexBufferPacked *clusterStream = nullptr;
        rec.mesh = buildMeshV2(rec.name, data, data.dynamic ? &rec.interleaved : nullptr,
                               &clusterStream);
        if (clusterStream) {
            rec.clusterStream = std::unique_ptr<Ogre::IndexBufferPacked, IndexBufferRelease>(
                clusterStream, IndexBufferRelease(mRoot->getRenderSystem()->getVaoManager()));
            rec.clusters = data.clusters;
            rec.clusterGroups = data.clusterGroups;
        }
        // THE CLUSTERS' OWN BOXES (ATOM-8 stage 2; the per-cluster depth test's bound): the AABB of the positions each
        // cluster's triangles index - the DAG's clusters over the cluster stream, or level 0's flat runs.
        {
            const auto boxOf = [&](const std::vector<unsigned> &idx, size_t first, size_t count) {
                float b[6] = { 3.4e38f, 3.4e38f, 3.4e38f, -3.4e38f, -3.4e38f, -3.4e38f };
                for (size_t i = first; i < first + count && i < idx.size(); ++i) {
                    const size_t v = size_t(idx[i]) * 3u;
                    if (v + 2u >= data.positions.size()) continue;
                    for (int k = 0; k < 3; ++k) {
                        b[k] = std::min(b[k], data.positions[v + size_t(k)]);
                        b[3 + k] = std::max(b[3 + k], data.positions[v + size_t(k)]);
                    }
                }
                if (b[0] > b[3]) for (float &f : b) f = 0.0f;
                rec.clusterBoxes.insert(rec.clusterBoxes.end(), b, b + 6);
            };
            if (clusterStream && !data.clusters.empty()) {
                for (const MeshCluster &c : data.clusters) boxOf(data.clusterIndices, c.firstIndex, c.indexCount);
            } else if (!data.dynamic && data.indices.size() >= 3u) {
                rec.clusterBoxesFlat = true;
                const size_t run = size_t(detail::GpuScene::kFlatClusterTriangles) * 3u;
                for (size_t first = 0; first + 3u <= data.indices.size(); first += run)
                    boxOf(data.indices, first, std::min(run, (data.indices.size() - first) / 3u * 3u));
            }
        }
        // ATOM stage 1: kept so a LOD-bias change can re-derive the switch
        // distances. Exactly as many entries as the mesh got extra VAOs — which
        // is every level it was given, since the levels were validated above and
        // `buildMeshV2` no longer drops any.
        if (!data.lodBounds.empty() && rec.mesh && rec.mesh->getNumSubMeshes() > 0) {
            const size_t levels = rec.mesh->getSubMesh(0)->mVao[Ogre::VpNormal].size();
            if (levels > 1)
                rec.lodBounds.assign(data.lodBounds.begin(),
                                     data.lodBounds.begin() + ptrdiff_t(std::min(levels - 1, data.lodBounds.size())));
        }
        // SURFACE-CACHE phase 1 -> 2: the same index for the mesh's CARDS. The
        // list is the bake's, in mesh space, and it is stored whole — the cache
        // is the only consumer and it re-derives everything world-side per
        // instance, so nothing here is transformed or filtered.
        if (!data.cards.empty() && rec.mesh) mCardsByMesh[rec.mesh.get()] = data.cards;
        // ...and the by-Ogre-mesh INDEX, which is how a consumer holding only an
        // `Ogre::Item *` — the cascade voxeliser — reaches the record (ATOM stage
        // 1). An index and not a copy of the bounds (AT-DUP), which is why it is
        // filled after the record is in the map.
        const bool chained = !rec.lodBounds.empty() && rec.mesh;
        Ogre::Mesh *const ogreMesh = rec.mesh.get();
        if (!id) ++mChangeStats.engineAssignedIds;
        const MeshId mid = id ? id : reserveMeshId();   // reserved by the host or here (U3 stage 3)
        mMeshes[mid] = std::move(rec);
        if (chained) mMeshIdByOgreMesh[ogreMesh] = mid;
        return mid;
    } JAH_CATCH(mError, 0);
}

bool OgreScene::updateMeshVertices(MeshId id, const std::vector<float> &positions,
                                   const std::vector<float> &normals) {
    if (postScene([=](OgreScene &s) { return s.updateMeshVertices(id, positions, normals); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::updateMeshVertices");
    auto it = mMeshes.find(id);
    if (it == mMeshes.end()) { mError = "updateMeshVertices: unknown mesh"; return false; }
    MeshRec &rec = it->second;
    if (!rec.dynamic) { mError = "updateMeshVertices: mesh was not created with MeshData::dynamic"; return false; }
    const size_t nv = rec.interleaved.size() / 12;
    if (positions.size() != nv * 3) { mError = "updateMeshVertices: positions count mismatch"; return false; }
    if (!normals.empty() && normals.size() != nv * 3) { mError = "updateMeshVertices: normals count mismatch"; return false; }
    JAH_TRY {
        Ogre::Vector3 mn(1e30f, 1e30f, 1e30f), mx(-1e30f, -1e30f, -1e30f);
        for (size_t v = 0; v < nv; ++v) {
            float *dst = &rec.interleaved[v * 12];
            dst[0] = positions[v*3]; dst[1] = positions[v*3+1]; dst[2] = positions[v*3+2];
            if (!normals.empty()) { dst[3] = normals[v*3]; dst[4] = normals[v*3+1]; dst[5] = normals[v*3+2]; }
            mn.makeFloor(Ogre::Vector3(dst[0], dst[1], dst[2]));
            mx.makeCeil(Ogre::Vector3(dst[0], dst[1], dst[2]));
        }
        // BT_DEFAULT buffers upload through a staging buffer — correct on Vulkan
        // (Ogre inserts the transfer + barriers); no mapping, no frame coupling.
        Ogre::VertexArrayObject *vao = rec.mesh->getSubMesh(0)->mVao[Ogre::VpNormal][0];
        Ogre::VertexBufferPacked *vbuf = vao->getVertexBuffers()[0];
        vbuf->upload(rec.interleaved.data(), 0, Ogre::uint32(nv));
        // Culling reads bounds cached per Item, not the mesh's: refresh both.
        const Ogre::Aabb aabb = Ogre::Aabb::newFromExtents(mn, mx);
        rec.mesh->_setBounds(aabb, false);
        rec.mesh->_setBoundingSphereRadius(trueRadius(positions.data(), nv, aabb));
        for (auto &kv : mNodes)
            if (kv.second.meshRef == id && kv.second.item) {
                kv.second.item->setLocalAabb(aabb);
                // New vertex data is a new caster shape even when the bounds did
                // not move (lamp-map cache): its lamps re-render in the frame it
                // lands — flagged in the walk this function already makes.
                markShadowShapeDirty(kv.second);
            }
        return true;
    } JAH_CATCH(mError, false);
}

bool OgreScene::destroyMesh(MeshId id) {
    if (postScene([=](OgreScene &s) { return s.destroyMesh(id); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::destroyMesh");
    auto it = mMeshes.find(id);
    if (it == mMeshes.end()) return false;
    JAH_TRY {
        // a request (frees nothing): at once, or once at the end of an open structure edit - the list gets the wearers'
        // box, the voxeliser "somewhere" (PHOTON-7 stage 3's read F3)
        {
            Ogre::Aabb wearers = Ogre::Aabb::BOX_NULL;
            for (const auto &kv : mNodes)
                if (kv.second.meshRef == id && kv.second.item) wearers.merge(kv.second.item->getWorldAabbUpdated());
            invalidateGiCachesListed(wearers);
        }
        for (auto &kv : mNodes) if (kv.second.meshRef == id) detachItem(kv.first, kv.second);
        if (it->second.mesh) { mMeshIdByOgreMesh.erase(it->second.mesh.get()); mCardsByMesh.erase(it->second.mesh.get()); }
        it->second.mesh.reset();
        Ogre::MeshManager &mm = Ogre::MeshManager::getSingleton();
        if (mm.resourceExists(it->second.name)) mm.remove(it->second.name);
        mMeshes.erase(it);
        return true;
    } JAH_CATCH(mError, false);
}

MeshId OgreScene::createLineMesh(const std::vector<Vec3> &points, bool strip, MeshId id) {
    if (hostPosts()) {   // U3 4a: the create a message under an id the host reserves
        const MeshId rid = id ? id : reserveMeshId();
        postScene([=](OgreScene &s) { return s.createLineMesh(points, strip, rid) != 0; });
        return rid;
    }
    JAH_HOST_CALL("Scene::createLineMesh");
    if (id && mMeshes.count(id)) { mError = "createLineMesh: the id is already a mesh of this scene"; return 0; }
    if (points.size() < 2) { mError = "createLineMesh: need at least 2 points"; return 0; }
    JAH_TRY {
        MeshRec rec; rec.name = processUniqueName("lines");
        // LINE MESHES CARRY NO TANGENTS (position/normal/uv only, below). They
        // are overlay geometry — grid, wires, gizmos — and never wear a
        // normal-mapped PBR material, but attachMesh's I-6 refusal reads this
        // flag rather than assuming, so it has to be honest.
        rec.hasTangents = false;
        const size_t nv = points.size();
        struct V { float px = 0.f, py = 0.f, pz = 0.f, nx = 0.f, ny = 0.f, nz = 0.f,
                         u = 0.f, v = 0.f; };
        V *verts = reinterpret_cast<V *>(OGRE_MALLOC_SIMD(sizeof(V) * nv, Ogre::MEMCATEGORY_GEOMETRY));
        Ogre::Vector3 mn(1e30f, 1e30f, 1e30f), mx(-1e30f, -1e30f, -1e30f);
        for (size_t i = 0; i < nv; ++i) {
            verts[i] = { points[i].x, points[i].y, points[i].z, 0, 1, 0, 0, 0 };
            mn.makeFloor(toOgre(points[i])); mx.makeCeil(toOgre(points[i]));
        }
        Ogre::VaoManager *vaoMgr = mRoot->getRenderSystem()->getVaoManager();
        Ogre::VertexElement2Vec decl;
        decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
        decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
        decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));
        Ogre::VertexBufferPacked *vbuf = vaoMgr->createVertexBuffer(decl, Ogre::uint32(nv), Ogre::BT_IMMUTABLE, verts, true);
        Ogre::VertexBufferPackedVec vbufs; vbufs.push_back(vbuf);
        Ogre::VertexArrayObject *vao = vaoMgr->createVertexArrayObject(
            vbufs, nullptr, strip ? Ogre::OT_LINE_STRIP : Ogre::OT_LINE_LIST);
        rec.mesh = Ogre::MeshManager::getSingleton().createManual(rec.name, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
        Ogre::SubMesh *sub = rec.mesh->createSubMesh();
        sub->mVao[Ogre::VpNormal].push_back(vao);
        sub->mVao[Ogre::VpShadow].push_back(vao);
        const Ogre::Aabb aabb = Ogre::Aabb::newFromExtents(mn, mx);
        rec.mesh->_setBounds(aabb, false);
        static_assert(sizeof(Vec3) == 3 * sizeof(float), "the points are xyz triples");
        rec.mesh->_setBoundingSphereRadius(std::max(trueRadius(&points[0].x, nv, aabb), 0.001f));
        if (!id) ++mChangeStats.engineAssignedIds;
        const MeshId mid = id ? id : reserveMeshId();
        mMeshes[mid] = std::move(rec);
        return mid;
    } JAH_CATCH(mError, 0);
}

bool OgreScene::appendSubmesh(MeshId into, MeshId from) {
    auto a = mMeshes.find(into), b = mMeshes.find(from);
    if (a == mMeshes.end() || b == mMeshes.end() || into == from) { mError = "appendSubmesh: unknown mesh"; return false; }
    for (const auto &kv : mNodes)
        if (kv.second.meshRef == into || kv.second.meshRef == from) {
            mError = "appendSubmesh: a mesh is attached";
            return false;
        }
    Ogre::Mesh *ma = a->second.mesh.get(), *mb = b->second.mesh.get();
    if (!ma || !mb || mb->getNumSubMeshes() != 1u || !ma->getNumSubMeshes()) { mError = "appendSubmesh: no submesh"; return false; }
    Ogre::SubMesh *src = mb->getSubMesh(0);
    if (src->mVao[Ogre::VpNormal].size() != ma->getSubMesh(0)->mVao[Ogre::VpNormal].size()) {
        mError = "appendSubmesh: the LOD counts differ";
        return false;
    }
    JAH_TRY {
        Ogre::SubMesh *dst = ma->createSubMesh();
        for (int vp = 0; vp < Ogre::NumVertexPass; ++vp) {
            dst->mVao[vp] = src->mVao[vp];
            src->mVao[vp].clear();
        }
        Ogre::Aabb box = ma->getAabb();
        box.merge(mb->getAabb());
        // (each part's true sphere about its own box's centre, carried to the merged box's: a bounding sphere of both)
        const float r = std::max(ma->getAabb().mCenter.distance(box.mCenter) + ma->getBoundingSphereRadius(),
                                 mb->getAabb().mCenter.distance(box.mCenter) + mb->getBoundingSphereRadius());
        ma->_setBounds(box, false);
        ma->_setBoundingSphereRadius(std::max(r, 0.001f));
        return true;
    } JAH_CATCH(mError, false);
}

bool OgreScene::setSubItemMaterial(NodeId id, unsigned subItem, MaterialId matId) {
    auto nit = mNodes.find(id);
    auto tit = mMaterials.find(matId);
    if (nit == mNodes.end() || tit == mMaterials.end() || !nit->second.item ||
        subItem >= nit->second.item->getNumSubItems()) {
        mError = "setSubItemMaterial: unknown node, material or sub-item";
        return false;
    }
    JAH_TRY {
        MaterialRec &rec = tit->second;
        noteRasterChange();   // (REDS-C8 ruling 17'' (b): a sub-item's material swapped)
        // The NODE'S cull picks the master or its twin (CULL-MODE-2).
        wearDatablock(nit->second.item->getSubItem(subItem), wornDatablock(nit->second, rec));
        markShadowShapeDirty(nit->second);
        markGpuSlotDirty(nit->second);   // its flags word (the cut-out bit is any sub-item's)
        return true;
    } JAH_CATCH(mError, false);
}

namespace {

/// The shadow-caster VAO (POST_CHAIN_SPEC §11), built in O(n).
///
/// Ogre's own VertexShadowMapHelper does this by reading the finished vertex and
/// index buffers back from the GPU and comparing EVERY vertex against every other
/// one (OgreVertexShadowMapHelper.cpp:302-315). We still hold the source arrays,
/// so the same job is a hash pass: build the position-only (plus blend
/// indices/weights) vertex, look it up, keep the first occurrence, remap the
/// indices. Same output, no readback, linear.
///
/// Returns null when there is nothing to gain (the caller then aliases the main
/// VAO, which is Ogre's "useSameVaos" fallback).
/// The optimized shadow VAOs: ONE position-only (plus blend indices/weights)
/// vertex buffer with duplicate vertices merged, and one VAO PER LOD LEVEL over it
/// (each with its own remapped index buffer). An EMPTY return means "no optimized
/// form", and the caller aliases the normal VAOs for every level instead.
///
/// EVERY LEVEL, NEVER A MIXED LIST (PHOTON-SCENE-SWITCH-1, measured). Ogre builds
/// ONE pipeline per renderable per pass and takes its vertex layout from the FIRST
/// VAO of the pass's list (`Hlms::createShaderCacheEntry`, OgreHlms.cpp:2939-2942 —
/// upstream's own TODO: "Should we allow Vaos with different vertex formats on
/// LODs?"). A list holding the shrunk VAO at level 0 and the NORMAL VAOs above it
/// (the ATOM AT-A11 shape) therefore drew every coarse level into the shadow map
/// through a 12-byte position-only layout over a 48-byte vertex buffer: garbage
/// caster geometry whose shape depended on where the buffer landed in the pool.
/// `gi.sun_contact_both` measured it — the sphere lattice's map cast 37,777
/// darkened px in its own process, 9 px after another scene had drawn, and 22,090
/// (the true shadow, every level's own triangles) with the shadow optimisation
/// off. All levels shrunk is also upstream's shape
/// (`VertexShadowMapHelper::optimizeForShadowMapping`: one independent VAO per
/// level), and `SubMesh::destroyVaos` destroys a vertex buffer shared by several
/// VAOs once. The price is one index buffer per coarse level, each a fraction of
/// level 0's.
std::vector<Ogre::VertexArrayObject *> buildShadowVaos(
    Ogre::VaoManager *vaoMgr, const MeshData &data, const std::vector<float> &blendW,
    bool skinned, const std::vector<const std::vector<unsigned> *> &levels) {
    const size_t nv = data.vertexCount(), ni = data.indices.size();
    if (nv == 0 || ni == 0 || levels.empty()) return {};

    // Element ORDER matches Ogre's: POSITION, BLEND_INDICES, BLEND_WEIGHTS.
    Ogre::VertexElement2Vec decl;
    decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
    if (skinned) {
        decl.push_back(Ogre::VertexElement2(Ogre::VET_UBYTE4, Ogre::VES_BLEND_INDICES));
        decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_BLEND_WEIGHTS));
    }
    const size_t stride = Ogre::VaoManager::calculateVertexSize(decl);

    // One scratch vertex, then the compacted buffer. Both are plain bytes: the
    // dedup key IS the byte pattern, exactly as Ogre's memcmp compares it.
    std::vector<unsigned char> packed(stride * nv);
    for (size_t v = 0; v < nv; ++v) {
        unsigned char *dst = &packed[v * stride];
        std::memcpy(dst, &data.positions[v * 3], sizeof(float) * 3);
        if (skinned) {
            std::memcpy(dst + 12, &data.blendIndices[v * 4], 4);
            std::memcpy(dst + 16, &blendW[v * 4], sizeof(float) * 4);
        }
    }

    // hash -> candidate vertex indices (collisions resolved by memcmp).
    std::unordered_multimap<size_t, unsigned> seen;
    seen.reserve(nv);
    std::vector<unsigned> remap(nv, 0);
    std::vector<unsigned char> unique;
    unique.reserve(stride * nv);
    unsigned uniqueCount = 0;
    for (size_t v = 0; v < nv; ++v) {
        const unsigned char *src = &packed[v * stride];
        size_t h = 1469598103934665603ull;                    // FNV-1a
        for (size_t b = 0; b < stride; ++b) { h ^= src[b]; h *= 1099511628211ull; }
        unsigned hit = 0xFFFFFFFFu;
        auto range = seen.equal_range(h);
        for (auto it = range.first; it != range.second; ++it) {
            if (std::memcmp(&unique[size_t(it->second) * stride], src, stride) == 0) {
                hit = it->second;
                break;
            }
        }
        if (hit == 0xFFFFFFFFu) {
            hit = uniqueCount++;
            unique.insert(unique.end(), src, src + stride);
            seen.emplace(h, hit);
        }
        remap[v] = hit;
    }

    // Nothing merged AND nothing narrower to stream: only true when the mesh is
    // already position-only, which our layout never is — keep the guard anyway.
    if (uniqueCount == 0) return {};

    unsigned char *vertexData = reinterpret_cast<unsigned char *>(
        OGRE_MALLOC_SIMD(stride * uniqueCount, Ogre::MEMCATEGORY_GEOMETRY));
    std::memcpy(vertexData, unique.data(), stride * uniqueCount);

    Ogre::VertexBufferPacked *vbuf = nullptr;
    try {
        vbuf = vaoMgr->createVertexBuffer(decl, Ogre::uint32(uniqueCount), Ogre::BT_IMMUTABLE,
                                          vertexData, true);
    } catch (...) {
        // On failure the buffer never took ownership — free it and fall back to
        // the aliased VAO rather than losing the mesh.
        OGRE_FREE_SIMD(vertexData, Ogre::MEMCATEGORY_GEOMETRY);
        return {};
    }

    // The index type follows the SHADOW vertex count, which can only shrink.
    // One VAO per level, every one over the same shrunk vertex buffer.
    std::vector<Ogre::VertexArrayObject *> out;
    Ogre::VertexBufferPackedVec shadowVbufs;
    shadowVbufs.push_back(vbuf);
    for (const std::vector<unsigned> *level : levels) {
        const size_t count = level->size();
        Ogre::IndexBufferPacked *ibuf = nullptr;
        if (uniqueCount <= 65535u) {
            Ogre::uint16 *idx = reinterpret_cast<Ogre::uint16 *>(
                OGRE_MALLOC_SIMD(sizeof(Ogre::uint16) * count, Ogre::MEMCATEGORY_GEOMETRY));
            for (size_t i = 0; i < count; ++i) idx[i] = Ogre::uint16(remap[(*level)[i]]);
            ibuf = vaoMgr->createIndexBuffer(Ogre::IndexBufferPacked::IT_16BIT, Ogre::uint32(count),
                                             Ogre::BT_IMMUTABLE, idx, true);
        } else {
            Ogre::uint32 *idx = reinterpret_cast<Ogre::uint32 *>(
                OGRE_MALLOC_SIMD(sizeof(Ogre::uint32) * count, Ogre::MEMCATEGORY_GEOMETRY));
            for (size_t i = 0; i < count; ++i) idx[i] = remap[(*level)[i]];
            ibuf = vaoMgr->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, Ogre::uint32(count),
                                             Ogre::BT_IMMUTABLE, idx, true);
        }
        out.push_back(vaoMgr->createVertexArrayObject(shadowVbufs, ibuf, Ogre::OT_TRIANGLE_LIST));
    }
    return out;
}

}   // namespace

void OgreScene::applyLodValues(const Ogre::MeshPtr &mesh, const std::vector<float> &bounds) const {
    // THE THRESHOLDS ARE THE BAKED BOUNDS THEMSELVES (ATOM-3 A1, and the bound
    // rather than the simplifier's error since ATOM-BAKE-1's AT-A5). The
    // strategy's per-object value is the world-space deviation that view can
    // afford (JahWorldErrorLodStrategy, above), so `lodSet`'s `lower_bound - 1`
    // over this array IS `lodLevelForWorldError` — one rule, no second copy of
    // it, and no reference projection baked into a distance.
    //
    // THE BIAS DIVIDES THEM, which is the same dial it always was seen from the
    // other side: a bias above 1 shrinks every threshold, so a given view
    // affords a coarser level sooner. 0 means NEVER swap, and the only way to
    // say that in an ascending array is a threshold nothing can reach.
    //
    // Ascending with the strategy's base value first — what LodStrategy::lodSet
    // binary-searches. fork 5230c9390 (was 0059) is what makes this expressible at all:
    // Mesh::mLodValues is protected and _setLodInfo's body is commented out
    // upstream.
    Ogre::Mesh::LodValueArray values;
    values.push_back(Ogre::LodStrategyManager::getSingleton().getDefaultStrategy()->getBaseValue());
    float previous = values[0];
    for (float error : bounds) {
        // Monotonic by construction (the bake accumulates), but a blob that is
        // not strictly increasing would make a level unreachable rather than
        // wrong — nudge instead of trusting.
        float v = (mLodBias > 0.0f && error > 0.0f && std::isfinite(error))
                      ? error / mLodBias
                      : std::numeric_limits<float>::max();
        if (!(v > previous)) v = std::nextafter(previous, std::numeric_limits<float>::max());
        values.push_back(v);
        previous = v;
    }
    mesh->_setLodValues(values);
}

// WHICH LEVEL EVERY DRAWN OBJECT IS ON (ATOM P1's readout — the gap OWN-TRI left).
// `mCurrentMeshLod` is the byte the render queue indexes the VAO list with, so this
// reads the DECISION and not a re-derivation of it: there is no camera here, no
// threshold walk and no bias — asking the strategy again from outside would be a
// second answer that could disagree with the picture.
void OgreScene::objectLods(std::vector<ObjectLodDesc> &out) const {
    JAH_SYNC_GETTER("Scene::objectLods");
    out.clear();
    out.reserve(mNodes.size());
    for (const auto &kv : mNodes) {
        const Ogre::Item *item = kv.second.item;
        if (!item) continue;
        const Ogre::Mesh *mesh = item->getMesh().get();
        if (!mesh || mesh->getNumSubMeshes() == 0) continue;
        ObjectLodDesc d;
        d.node = kv.first;
        d.name = item->getName();
        // THE ATOM QUEUE'S ITEMS HAVE NO VIEW LEVEL (ObjectLodDesc::cut): the id
        // pass draws their cluster cut and no view pass walks their level.
        d.cut = item->getRenderQueueGroup() == kAtomRenderQueue;
        d.level = d.cut ? 0u : unsigned(item->getCurrentMeshLod());
        d.levels = unsigned(mesh->getSubMesh(0)->mVao[Ogre::VpNormal].size());
        if (d.levels == 0) d.levels = 1;
        for (unsigned si = 0; si < mesh->getNumSubMeshes(); ++si) {
            const auto &vaos = mesh->getSubMesh(si)->mVao[Ogre::VpNormal];
            if (vaos.empty()) continue;
            // The clamp is the render queue's own: a level past the end of a
            // sub-mesh's list draws its coarsest.
            const size_t pick = std::min(size_t(d.level), vaos.size() - 1u);
            d.triangles += (unsigned long long)(vaos[pick]->getPrimitiveCount() / 3u);
        }
        out.push_back(d);
    }
}

// The VAO-list SHAPE (AT-A11; PHOTON-SCENE-SWITCH-1). Counting the shadow entries
// that are NOT in the normal list gives the number of shadow VAOs and index buffers
// the mesh really owns — the ones Ogre's SubMesh::destroyShadowMappingVaos destroys
// (upstream's per-list alias test: the host builds only the two pure shapes, all
// aliased or all independent, D6-FORK-TOOLING deleted the per-entry variant).
bool OgreScene::meshVaoShape(MeshId mesh, unsigned &levels, unsigned &shadowIndependent) const {
    levels = 0;
    shadowIndependent = 0;
    const auto it = mMeshes.find(mesh);
    if (it == mMeshes.end() || !it->second.mesh || it->second.mesh->getNumSubMeshes() == 0)
        return false;
    const Ogre::SubMesh *sub = it->second.mesh->getSubMesh(0);
    levels = unsigned(sub->mVao[Ogre::VpNormal].size());
    for (Ogre::VertexArrayObject *v : sub->mVao[Ogre::VpShadow]) {
        const auto &normal = sub->mVao[Ogre::VpNormal];
        if (std::find(normal.begin(), normal.end(), v) == normal.end()) ++shadowIndependent;
    }
    return true;
}

bool OgreScene::clusterStreamOf(MeshId mesh, ClusterStreamView &out) const {
    out = ClusterStreamView();
    const auto it = mMeshes.find(mesh);
    if (it == mMeshes.end()) return false;
    out.mesh = it->second.mesh.get();
    out.stream = it->second.clusterStream.get();
    out.clusters = &it->second.clusters;
    out.groups = &it->second.clusterGroups;
    return true;
}

void OgreScene::setLodBias(float bias) {
    // THE HOST'S CALL IS A MESSAGE (U3 stage 4a, decision 39), applied at the drain; JAH_HOST_CALL counts a direct one.
    if (postScene([=](OgreScene &s) { s.setLodBias(bias); return true; })) return;
    JAH_HOST_CALL("Scene::setLodBias");
    if (!(bias >= 0.0f)) bias = 0.0f;
    if (bias == mLodBias) return;
    mLodBias = bias;
    // Every Item holds a POINTER to its mesh's value array (Item::_initialise),
    // so rewriting the arrays in place moves every instance in the scene with
    // no rebuild and no re-attach. The array LENGTH never changes here.
    for (auto &kv : mMeshes) {
        if (kv.second.lodBounds.empty() || !kv.second.mesh) continue;
        applyLodValues(kv.second.mesh, kv.second.lodBounds);
    }
}

void OgreScene::setPixelTolerance(float pixels) {
    if (postScene([=](OgreScene &s) { s.setPixelTolerance(pixels); return true; })) return;
    JAH_HOST_CALL("Scene::setPixelTolerance");
    // Not a threshold rewrite (setLodBias's): the tolerance is a per-VIEW quantity, so it rides
    // each view camera's LOD factor (OgreView::syncLodTolerance, every frame) and the id pass's
    // request — a shadow map's camera is never given it.
    if (!(pixels >= 0.0625f)) pixels = 0.0625f;
    mPixelTolerance = pixels;
}

void IndexBufferRelease::operator()(Ogre::IndexBufferPacked *b) const {
    if (b && vaoManager) vaoManager->destroyIndexBuffer(b);
}

Ogre::MeshPtr OgreScene::buildMeshV2(const std::string &name, const MeshData &data,
                                     std::vector<float> *interleavedOut,
                                     Ogre::IndexBufferPacked **clusterStreamOut) {
    if (clusterStreamOut) *clusterStreamOut = nullptr;
    const size_t nv = data.vertexCount(), ni = data.indices.size();
    std::vector<float> normals = data.normals;
    if (normals.empty()) {
        // Smooth normals from face normals — enough for a lit preview.
        normals.assign(nv * 3, 0.0f);
        for (size_t t = 0; t + 2 < ni; t += 3) {
            const unsigned a = data.indices[t], b = data.indices[t+1], c = data.indices[t+2];
            const float *pa = &data.positions[a*3], *pb = &data.positions[b*3], *pc = &data.positions[c*3];
            const float e1[3] = { pb[0]-pa[0], pb[1]-pa[1], pb[2]-pa[2] };
            const float e2[3] = { pc[0]-pa[0], pc[1]-pa[1], pc[2]-pa[2] };
            const float n[3] = { e1[1]*e2[2]-e1[2]*e2[1], e1[2]*e2[0]-e1[0]*e2[2], e1[0]*e2[1]-e1[1]*e2[0] };
            for (unsigned v : { a, b, c }) for (int k = 0; k < 3; ++k) normals[v*3+k] += n[k];
        }
        for (size_t v = 0; v < nv; ++v) {
            float *n = &normals[v*3];
            const float len = std::sqrt(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
            if (len > 1e-8f) { n[0] /= len; n[1] /= len; n[2] /= len; } else { n[1] = 1.0f; }
        }
    }
    std::vector<float> tangents = data.tangents;
    if (tangents.size() != nv * 4) {
        // Lengyel accumulation from uvs; a fixed frame when there are no uvs
        // (normal maps are meaningless without uvs anyway).
        tangents.assign(nv * 4, 0.0f);
        std::vector<float> bitan(nv * 3, 0.0f);
        if (!data.uvs.empty()) {
            for (size_t t = 0; t + 2 < ni; t += 3) {
                const unsigned a = data.indices[t], b = data.indices[t+1], c = data.indices[t+2];
                const float *pa = &data.positions[a*3], *pb = &data.positions[b*3], *pc = &data.positions[c*3];
                const float *ua = &data.uvs[a*2], *ub = &data.uvs[b*2], *uc = &data.uvs[c*2];
                const float e1[3] = { pb[0]-pa[0], pb[1]-pa[1], pb[2]-pa[2] };
                const float e2[3] = { pc[0]-pa[0], pc[1]-pa[1], pc[2]-pa[2] };
                const float s1 = ub[0]-ua[0], t1 = ub[1]-ua[1], s2 = uc[0]-ua[0], t2 = uc[1]-ua[1];
                const float det = s1*t2 - s2*t1;
                if (std::fabs(det) < 1e-12f) continue;
                const float r = 1.0f / det;
                const float T[3] = { (t2*e1[0]-t1*e2[0])*r, (t2*e1[1]-t1*e2[1])*r, (t2*e1[2]-t1*e2[2])*r };
                const float B[3] = { (s1*e2[0]-s2*e1[0])*r, (s1*e2[1]-s2*e1[1])*r, (s1*e2[2]-s2*e1[2])*r };
                for (unsigned v : { a, b, c }) for (int k = 0; k < 3; ++k) {
                    tangents[v*4+k] += T[k]; bitan[v*3+k] += B[k];
                }
            }
        }
        for (size_t v = 0; v < nv; ++v) {
            const float *n = &normals[v*3];
            float *t = &tangents[v*4];
            // Gram-Schmidt against the normal, then normalize.
            const float ndt = n[0]*t[0] + n[1]*t[1] + n[2]*t[2];
            float tx = t[0]-n[0]*ndt, ty = t[1]-n[1]*ndt, tz = t[2]-n[2]*ndt;
            const float len = std::sqrt(tx*tx + ty*ty + tz*tz);
            if (len > 1e-8f) { tx /= len; ty /= len; tz /= len; }
            else { // any unit vector orthogonal to n
                if (std::fabs(n[0]) < 0.9f) { tx = 1.0f-n[0]*n[0]; ty = -n[0]*n[1]; tz = -n[0]*n[2]; }
                else                        { tx = -n[1]*n[0]; ty = 1.0f-n[1]*n[1]; tz = -n[1]*n[2]; }
                const float l2 = std::sqrt(tx*tx + ty*ty + tz*tz);
                tx /= l2; ty /= l2; tz /= l2;
            }
            const float cx = n[1]*tz - n[2]*ty, cy = n[2]*tx - n[0]*tz, cz = n[0]*ty - n[1]*tx;
            const float *b = &bitan[v*3];
            t[0] = tx; t[1] = ty; t[2] = tz;
            t[3] = (cx*b[0] + cy*b[1] + cz*b[2]) < 0.0f ? -1.0f : 1.0f;
        }
    }
    // GPU skinning (GPU_SKINNING_SPEC R8): blend indices and weights are REAL
    // vertex elements, appended after the uvs exactly where
    // SubMesh::_compileBoneAssignments would have put them — built once, here,
    // with no readback and no second buffer. The shader reads
    // `uvec4 blendIndices` (VET_UBYTE4 maps to R8G8B8A8_UINT on Vulkan, not a
    // normalized format) and `vec4 blendWeights`; the influence count comes from
    // the WEIGHTS element's type count (OgreHlms.cpp:3066-3067), so FLOAT4 is
    // what makes hlms_bones_per_vertex 4.
    const bool skinned = data.hasSkinData();
    // Ogre's vertex shader does a plain weighted sum with NO renormalisation
    // (800.VertexShader_piece_vs.any:97-127), and our importer stores assimp's
    // weights raw. Weights that don't sum to 1 shrink or inflate the character,
    // so normalise here, once, at upload.
    std::vector<float> blendW;
    if (skinned) {
        blendW = data.blendWeights;
        for (size_t v = 0; v < nv; ++v) {
            float *w = &blendW[v*4];
            const float sum = w[0] + w[1] + w[2] + w[3];
            if (sum > 1e-6f) { for (int k = 0; k < 4; ++k) w[k] /= sum; }
            else { w[0] = 1.0f; w[1] = w[2] = w[3] = 0.0f; }   // unweighted: ride bone 0
        }
    }
    struct V { float px = 0.f, py = 0.f, pz = 0.f, nx = 0.f, ny = 0.f, nz = 0.f,
                     tx = 0.f, ty = 0.f, tz = 0.f, tw = 0.f, u = 0.f, v = 0.f; };
    struct VS { V base; unsigned char bi[4] = {}; float bw[4] = {}; };
    const size_t vertexBytes = skinned ? sizeof(VS) : sizeof(V);
    unsigned char *raw = reinterpret_cast<unsigned char *>(
        OGRE_MALLOC_SIMD(vertexBytes * nv, Ogre::MEMCATEGORY_GEOMETRY));
    Ogre::Vector3 mn(1e30f, 1e30f, 1e30f), mx(-1e30f, -1e30f, -1e30f);
    for (size_t v = 0; v < nv; ++v) {
        const float *p = &data.positions[v*3];
        const float *n = &normals[v*3];
        const float *t = &tangents[v*4];
        V base = { p[0], p[1], p[2], n[0], n[1], n[2], t[0], t[1], t[2], t[3],
                   data.uvs.empty() ? 0.0f : data.uvs[v*2], data.uvs.empty() ? 0.0f : data.uvs[v*2+1] };
        if (skinned) {
            VS *dst = reinterpret_cast<VS *>(raw + v * sizeof(VS));
            dst->base = base;
            for (int k = 0; k < 4; ++k) { dst->bi[k] = data.blendIndices[v*4+k]; dst->bw[k] = blendW[v*4+k]; }
        } else {
            *reinterpret_cast<V *>(raw + v * sizeof(V)) = base;
        }
        mn.makeFloor(Ogre::Vector3(p[0], p[1], p[2])); mx.makeCeil(Ogre::Vector3(p[0], p[1], p[2]));
    }
    if (interleavedOut) {
        // The CPU-skinning cache only exists for non-skinned dynamic meshes
        // (updateMeshVertices indexes a 12-float stride).
        interleavedOut->resize(nv * 12);
        for (size_t v = 0; v < nv; ++v)
            std::memcpy(&(*interleavedOut)[v * 12], raw + v * vertexBytes, sizeof(V));
    }
    Ogre::VaoManager *vaoMgr = mRoot->getRenderSystem()->getVaoManager();
    Ogre::VertexElement2Vec decl;
    decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
    decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
    decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
    decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));
    if (skinned) {
        decl.push_back(Ogre::VertexElement2(Ogre::VET_UBYTE4, Ogre::VES_BLEND_INDICES));
        decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_BLEND_WEIGHTS));
    }
    // Dynamic (CPU-skinned) meshes get BT_DEFAULT: BufferPacked::upload() then
    // rewrites it through a staging buffer, fully synchronised on Vulkan.
    // BT_DYNAMIC_* was deliberately NOT used: those buffers cycle through
    // triple-buffered sections and must be re-mapped and re-filled EVERY frame
    // or a stale section shows; a mesh whose pose pauses would flicker back
    // N frames. Index buffer stays immutable either way.
    Ogre::VertexBufferPacked *vbuf = vaoMgr->createVertexBuffer(
        decl, Ogre::uint32(nv), data.dynamic ? Ogre::BT_DEFAULT : Ogre::BT_IMMUTABLE, raw, true);
    Ogre::IndexBufferPacked *ibuf = nullptr;
    if (nv <= 65535u) {
        Ogre::uint16 *idx = reinterpret_cast<Ogre::uint16 *>(OGRE_MALLOC_SIMD(sizeof(Ogre::uint16) * ni, Ogre::MEMCATEGORY_GEOMETRY));
        for (size_t i = 0; i < ni; ++i) idx[i] = Ogre::uint16(data.indices[i]);
        ibuf = vaoMgr->createIndexBuffer(Ogre::IndexBufferPacked::IT_16BIT, Ogre::uint32(ni), Ogre::BT_IMMUTABLE, idx, true);
    } else {
        Ogre::uint32 *idx = reinterpret_cast<Ogre::uint32 *>(OGRE_MALLOC_SIMD(sizeof(Ogre::uint32) * ni, Ogre::MEMCATEGORY_GEOMETRY));
        for (size_t i = 0; i < ni; ++i) idx[i] = data.indices[i];
        ibuf = vaoMgr->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT, Ogre::uint32(ni), Ogre::BT_IMMUTABLE, idx, true);
    }
    Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().createManual(name, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
    Ogre::SubMesh *sub = mesh->createSubMesh();
    Ogre::VertexBufferPackedVec vbufs; vbufs.push_back(vbuf);
    Ogre::VertexArrayObject *vao = vaoMgr->createVertexArrayObject(vbufs, ibuf, Ogre::OT_TRIANGLE_LIST);
    sub->mVao[Ogre::VpNormal].push_back(vao);

    // ---- ATOM stage 1: the LOD chain (SPECS/NANITE_SPEC.md §7) -------------
    //
    // One index buffer and one VAO per extra level, all from the SAME `vbuf`.
    // That is what keeps the levels inside one draw call: VaoManager::findVao
    // matches on {opType, indexBufferVbo, indexType, vertexBuffers}, so levels
    // built back to back out of the same index pool share a vaoName, and
    // RenderQueue::render then advances `drawCmd->numDraws` instead of emitting
    // a second draw command (finding B). The index TYPE follows the same
    // vertex-count test as level 0 for the same reason — a 32-bit level beside
    // a 16-bit one would be a different vaoName by itself.
    //
    // A DYNAMIC (CPU-skinned) mesh never gets levels: updateMeshVertices
    // rewrites mVao[VpNormal][0]'s buffer alone, so a coarser level would keep
    // drawing the bind pose. The bake builds no chain for a skinned mesh
    // either; this is the second lock on the same door.
    //
    // `accepted` is the ONE list both VAO lists are built from — the two lists
    // must not disagree about how long the chain is: the render queue indexes
    // both with one mCurrentMeshLod.
    //
    // THE LEVELS ARE NOT VALIDATED HERE (ATOM inventory row AT-DUP). There is ONE
    // validator on this path and it is `createMesh`, at the public boundary, where
    // a malformed level becomes a refusal with a reason instead of a driver fault.
    // This function used to walk every index of every level AGAIN and silently end
    // the chain at the first bad one — a second validator, with a different
    // remedy, over data the first one has already refused. What is still asserted
    // is the one thing this function owns: that the chain's LENGTH matches the
    // number of bounds it will publish as switch thresholds.
    std::vector<const std::vector<unsigned> *> accepted;
    accepted.push_back(&data.indices);
    if (!data.dynamic && data.lodBounds.size() == data.lodIndices.size())
        for (const std::vector<unsigned> &level : data.lodIndices)
            accepted.push_back(&level);
    for (size_t L = 1; L < accepted.size(); ++L) {
        const std::vector<unsigned> &level = *accepted[L];
        Ogre::IndexBufferPacked *lodIbuf = nullptr;
        if (nv <= 65535u) {
            Ogre::uint16 *idx = reinterpret_cast<Ogre::uint16 *>(
                OGRE_MALLOC_SIMD(sizeof(Ogre::uint16) * level.size(), Ogre::MEMCATEGORY_GEOMETRY));
            for (size_t i = 0; i < level.size(); ++i) idx[i] = Ogre::uint16(level[i]);
            lodIbuf = vaoMgr->createIndexBuffer(Ogre::IndexBufferPacked::IT_16BIT,
                                                Ogre::uint32(level.size()), Ogre::BT_IMMUTABLE, idx, true);
        } else {
            Ogre::uint32 *idx = reinterpret_cast<Ogre::uint32 *>(
                OGRE_MALLOC_SIMD(sizeof(Ogre::uint32) * level.size(), Ogre::MEMCATEGORY_GEOMETRY));
            for (size_t i = 0; i < level.size(); ++i) idx[i] = level[i];
            lodIbuf = vaoMgr->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT,
                                                Ogre::uint32(level.size()), Ogre::BT_IMMUTABLE, idx, true);
        }
        sub->mVao[Ogre::VpNormal].push_back(
            vaoMgr->createVertexArrayObject(vbufs, lodIbuf, Ogre::OT_TRIANGLE_LIST));
    }

    // ---- ATOM stage 2: the CLUSTER STREAM ----------------------------------
    //
    // ONE extra index buffer per mesh: every cluster of the DAG, triangles
    // concatenated in cluster order, so a cluster is a contiguous
    // [firstIndex, indexCount) range of it (MeshData::clusterIndices, expanded
    // from the bake's meshlet-local form by the mirror). SAME vertex buffer, SAME
    // index type as level 0 — the rule the chain's levels follow, and for the
    // same reason: stage 3's GPU cut draws cluster ranges out of this buffer
    // against `vbuf`, and one vertex buffer + one index type is what lets those
    // draws share the levels' vaoName. The meshlet-local form (a vertex base plus
    // 8-bit corners) is what the BAKE keeps on disk; an index buffer cannot hold
    // it, so the stream is expanded here and the choice is stated: the expanded
    // form is what an indexed draw reads, which is what stage 3's cut issues.
    //
    // Not for a dynamic (CPU-skinned) mesh — the bake gives such a mesh no DAG,
    // and this is the second lock on that door, as for the levels.
    if (clusterStreamOut && !data.dynamic && !data.clusterIndices.empty()) {
        const std::vector<unsigned> &stream = data.clusterIndices;
        if (nv <= 65535u) {
            Ogre::uint16 *idx = reinterpret_cast<Ogre::uint16 *>(
                OGRE_MALLOC_SIMD(sizeof(Ogre::uint16) * stream.size(), Ogre::MEMCATEGORY_GEOMETRY));
            for (size_t i = 0; i < stream.size(); ++i) idx[i] = Ogre::uint16(stream[i]);
            *clusterStreamOut = vaoMgr->createIndexBuffer(Ogre::IndexBufferPacked::IT_16BIT,
                                                          Ogre::uint32(stream.size()), Ogre::BT_IMMUTABLE, idx, true);
        } else {
            Ogre::uint32 *idx = reinterpret_cast<Ogre::uint32 *>(
                OGRE_MALLOC_SIMD(sizeof(Ogre::uint32) * stream.size(), Ogre::MEMCATEGORY_GEOMETRY));
            for (size_t i = 0; i < stream.size(); ++i) idx[i] = stream[i];
            *clusterStreamOut = vaoMgr->createIndexBuffer(Ogre::IndexBufferPacked::IT_32BIT,
                                                          Ogre::uint32(stream.size()), Ogre::BT_IMMUTABLE, idx, true);
        }
    }

    // Shadow-caster VAO optimization (POST_CHAIN_SPEC.md §11). Aliasing the SAME
    // vao into both slots is what Ogre calls "useSameVaos": shadow passes then
    // stream the full 48-byte vertex (68 skinned) when they need 12 (+8). The
    // optimized form is a position-only (plus blend indices/weights) buffer with
    // duplicate vertices merged — extra VRAM per mesh, cheaper shadow passes.
    //
    // WE BUILD IT OURSELVES instead of calling Mesh::prepareForShadowMapping():
    // Ogre's VertexShadowMapHelper::shrinkVertexBuffer finds duplicates with a
    // NESTED LOOP over every vertex pair (OgreVertexShadowMapHelper.cpp:302-315,
    // O(n^2) memcmp), and it reads the vertex and index buffers back from the GPU
    // through AsyncTickets to do it. Measured on the Matcaps sample's 89k-vertex
    // Stanford Dragon: 10.2 SECONDS inside one createMesh — 82% of a 12.5 s scene
    // open, and the reason "opening a scene takes forever" (lane-openasync,
    // 2026-09-03). The same de-duplication with a hash is linear and needs no
    // readback: we still hold the source data. ~10.2 s -> ~40 ms for that mesh.
    //
    // NEVER for `data.dynamic` (CPU-skinned) meshes: updateMeshVertices uploads
    // the new pose into mVao[VpNormal][0]'s buffer ONLY. While VpShadow aliases
    // it, CPU-skinned shadows follow the deformation for free; give those meshes
    // an independent optimized shadow VAO and their shadows freeze at the pose
    // the mesh was built with — silent and visually confusing. GPU-skinned
    // meshes are fine: they deform in the vertex shader, which the optimized
    // buffer keeps the blend indices/weights for.
    std::vector<Ogre::VertexArrayObject *> shadowVaos;
    if (Ogre::Mesh::msOptimizeForShadowMapping && !data.dynamic)
        shadowVaos = buildShadowVaos(vaoMgr, data, blendW, skinned, accepted);
    if (!shadowVaos.empty()) {
        // THE SHRUNK LIST: one VAO per level, every one in the position-only
        // layout the caster pipeline is built from (buildShadowVaos' note) —
        // a shadow pass at level k draws level k's triangles through it.
        for (Ogre::VertexArrayObject *v : shadowVaos) sub->mVao[Ogre::VpShadow].push_back(v);
    } else {
        // ALL-ALIASED, when there is no optimized form to build at all.
        for (Ogre::VertexArrayObject *v : sub->mVao[Ogre::VpNormal])
            sub->mVao[Ogre::VpShadow].push_back(v);
    }

    // The LOD VALUE array: what LodStrategy::lodSet binary-searches every frame.
    // `distance_sphere` is the process-wide strategy (Mesh2::mLodStrategyName is
    // stored and never consulted — SceneManager::updateAllLodsThread asks
    // LodStrategyManager for the DEFAULT), and its SoA path sets the value to
    // (distance(worldAabbCentre, eye) - worldRadius) * bias, so the values are
    // switch DISTANCES, ascending, with 0 first. Set before any Item exists:
    // Item::_initialise caches this array's address.
    if (accepted.size() > 1) {
        std::vector<float> bounds(data.lodBounds.begin(),
                                  data.lodBounds.begin() + ptrdiff_t(accepted.size() - 1));
        applyLodValues(mesh, bounds);
    }
    const Ogre::Aabb aabb = Ogre::Aabb::newFromExtents(mn, mx);
    mesh->_setBounds(aabb, false);
    mesh->_setBoundingSphereRadius(trueRadius(data.positions.data(), nv, aabb));
    return mesh;
}


// ---------------------------------------------------------------------------
// THE GPU SKIN CACHE's BUFFER (PHOTON-SKIN-1; SkinCache.h has the design). It
// lives here because it is the second half of what `buildMeshV2` made: the same
// vertex count, the raster's own layout without the blend elements, device-local
// and addressable — the cache the `Jahshaka/SkinCache` job writes and the ray
// tier builds the item's bottom-level structure from.
namespace {
/// The level-0 VAO of submesh 0 — the one buildMeshV2 builds for a skinned mesh
/// and the one Ogre's vertex shader skins.
Ogre::VertexArrayObject *skinSourceVao(const Ogre::Item *item) {
    if (!item || !item->getMesh() || item->getMesh()->getNumSubMeshes() != 1u) return nullptr;
    const Ogre::VertexArrayObjectArray &vaos =
        item->getMesh()->getSubMesh(0)->mVao[Ogre::VpNormal];
    return vaos.empty() ? nullptr : vaos[0];
}
}  // namespace

bool createSkinCacheBuffer(Ogre::VaoManager *vao, const Ogre::Item *item, SkinCacheBuffer &out,
                           std::string &err) {
    out = SkinCacheBuffer();
    if (!vao || !vao->supportsBufferDeviceAddress()) {
        err = "skin cache: this device has no buffer device addresses";
        return false;
    }
    Ogre::VertexArrayObject *src = skinSourceVao(item);
    if (!src || src->getVertexBuffers().size() != 1u || !src->getIndexBuffer()) {
        err = "skin cache: the item is not one submesh with one vertex buffer";
        return false;
    }
    size_t s = 0, posOffset = 0, biOffset = 0, bwOffset = 0, tanOffset = 0;
    const Ogre::VertexElement2 *pos = src->findBySemantic(Ogre::VES_POSITION, s, posOffset);
    const Ogre::VertexElement2 *bi = src->findBySemantic(Ogre::VES_BLEND_INDICES, s, biOffset);
    const Ogre::VertexElement2 *bw = src->findBySemantic(Ogre::VES_BLEND_WEIGHTS, s, bwOffset);
    const Ogre::VertexElement2 *tan = src->findBySemantic(Ogre::VES_TANGENT, s, tanOffset);
    size_t nrmOffset = 0, uvOffset = 0;
    const Ogre::VertexElement2 *nrm = src->findBySemantic(Ogre::VES_NORMAL, s, nrmOffset);
    const Ogre::VertexElement2 *uv =
        src->findBySemantic(Ogre::VES_TEXTURE_COORDINATES, s, uvOffset);
    if (!pos || pos->mType != Ogre::VET_FLOAT3 || !bi || bi->mType != Ogre::VET_UBYTE4 || !bw ||
        bw->mType != Ogre::VET_FLOAT4 || (biOffset & 3u) || (bwOffset & 3u) || !nrm ||
        nrm->mType != Ogre::VET_FLOAT3 || !uv || uv->mType != Ogre::VET_FLOAT2) {
        err = "skin cache: the source vertex is not buildMeshV2's skinned layout";
        return false;
    }
    Ogre::VertexBufferPacked *srcVb = src->getVertexBuffers()[0];
    const uint32_t n = uint32_t(srcVb->getNumElements());
    if (!n) {
        err = "skin cache: the source has no vertices";
        return false;
    }
    // THE RASTER'S LAYOUT, WITHOUT THE BLEND ELEMENTS: what every unrigged mesh this
    // engine builds carries, so a reader of the cache's rows reads it exactly as it
    // reads any other row (and the row's stride is the only thing that differs).
    Ogre::VertexElement2Vec decl;
    decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_POSITION));
    decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT3, Ogre::VES_NORMAL));
    decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT4, Ogre::VES_TANGENT));
    decl.push_back(Ogre::VertexElement2(Ogre::VET_FLOAT2, Ogre::VES_TEXTURE_COORDINATES));
    if (Ogre::VaoManager::calculateVertexSize(decl) != kSkinCacheStride) {
        err = "skin cache: the raster layout is not 48 bytes";
        return false;
    }
    // BT_DEFAULT = device-local, GPU-written, and a CPU_INACCESSIBLE pool: the
    // pools that carry STORAGE + SHADER_DEVICE_ADDRESS (+ the AS build-input bit
    // on a ray device). No initial data: the first skin pass writes every vertex
    // before anything reads it (the ray tier builds nothing from a cache that has
    // not been skinned).
    // ...AND THE PREVIOUS-POSE SLICE after the posed vertices (SkinCache.h): n
    // float3s, rounded up to whole 48-byte elements. The structure's build reads
    // vertices 0..n-1 only (maxVertex), so the slice is never geometry.
    const uint32_t slice = (n * kSkinPrevStride + kSkinCacheStride - 1u) / kSkinCacheStride;
    Ogre::VertexBufferPacked *vb =
        vao->createVertexBuffer(decl, n + slice, Ogre::BT_DEFAULT, nullptr, false);
    if (!vb) {
        err = "skin cache: createVertexBuffer failed";
        return false;
    }
    const uint64_t address = vao->getBufferDeviceAddress(vb);
    if (!address) {
        vao->destroyVertexBuffer(vb);
        err = "skin cache: the cache buffer has no device address";
        return false;
    }
    out.vertices = vb;
    out.vertexCount = n;
    out.address = address;
    out.prevOffset = n * kSkinCacheStride;
    out.tangentOffset = (tan && tan->mType == Ogre::VET_FLOAT4 && !(tanOffset & 3u))
                            ? uint32_t(tanOffset)
                            : 0xFFFFFFFFu;
    out.blendIndexOffset = uint32_t(biOffset);
    out.blendWeightOffset = uint32_t(bwOffset);
    return true;
}

void destroySkinCacheBuffer(Ogre::VaoManager *vao, SkinCacheBuffer &buf) {
    if (vao && buf.vertices) vao->destroyVertexBuffer(buf.vertices);
    buf = SkinCacheBuffer();
}

bool describeSkinCacheRows(Ogre::VaoManager *vao, const Ogre::Item *item,
                           const SkinCacheBuffer &buf,
                           std::vector<std::vector<uint32_t>> &levels) {
    levels.clear();
    if (!vao || !item || !buf.vertices || !buf.address) return false;
    const Ogre::MeshPtr &mesh = item->getMesh();
    if (!mesh || mesh->getNumSubMeshes() == 0u) return false;
    const size_t count = mesh->getSubMesh(0)->mVao[Ogre::VpNormal].size();
    levels.resize(count);
    bool any = false;
    static_assert(sizeof(Ogre::PhotonVoxelizer::GeometryRow) == 48u, "the row is 12 words");
    for (size_t l = 0; l < count; ++l) {
        Ogre::PhotonVoxelizer::GeometryRow row;
        // THE MESH'S OWN ROW FOR THIS LEVEL (its index address, width and bias —
        // Ogre's description, never re-derived here), then the vertex half swapped
        // for the cache's: its address, its stride, and the raster layout's
        // offsets (position 0, normal 12, uv 40).
        if (!Ogre::PhotonVoxelizer::describeGeometryRow(mesh, uint32_t(l), 0u, vao, row)) continue;
        row.posAddress[0] = uint32_t(buf.address & 0xFFFFFFFFull);
        row.posAddress[1] = uint32_t(buf.address >> 32u);
        row.vertexStride = kSkinCacheStride;
        row.posOffset = 0u;
        row.normalOffset = 12u;
        row.uvOffset = 40u;
        // THE PREVIOUS POSE's place (REFLECT-MOVERS-2): the reflection's history
        // reads a hit's last-frame position there; every other reader ignores it.
        row.padding[0] = buf.prevOffset;
        row.padding[1] = 0u;
        // The FLAGS stay the mesh row's: the index width is the mesh's, and the
        // normal/uv formats are the same float3/float2 the cache writes
        // (createSkinCacheBuffer refuses any other source).
        levels[l].resize(12u);
        std::memcpy(levels[l].data(), &row, sizeof(row));
        any = true;
    }
    return any;
}

}}}  // namespace jahshaka::engine::detail
