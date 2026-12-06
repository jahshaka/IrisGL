// Particles.
//
// TWO systems live here, and they are not the same thing:
//
//   * BillboardSet2 (createBillboardSet / setBillboards / destroyBillboardSet) —
//     externally-simulated quads. The host owns every particle's position and
//     pushes the whole list each frame. Its ONLY remaining caller is the light
//     icon in the scene mirror (one quad per light).
//
//   * ParticleSystemDef + ParticleSystem2 (setParticleSystem / removeParticleSystem)
//     — ParticleFX2's own simulation, added by PARTICLES_FX2_SPEC.md. The host
//     pushes PARAMETERS; emission, forces, colour-over-life, spin and death run
//     inside Ogre, SIMD, on the SceneManager's worker threads, advanced by
//     SceneManager::updateSceneGraph on every renderOneFrame. Nothing in
//     Jahshaka integrates a particle any more.
//
// Both render through the same PFX2 vertex path (geometry generated in the
// vertex shader from a read-only buffer, quads always camera-facing), and both
// need Hlms::_setHasParticleFX2Plugin(true) before shaders are built. RQ 15 is
// where PFX2 puts them and where scene content BELONGS (graded with the scene);
// an Overlay-layer billboard set — the light icons, and nothing else today —
// is moved to kHelperOverlayRenderQueue so the post chain cannot grade it (the
// whole argument is in EnginePrivate.h beside that constant).
// Only the second needs Plugin_ParticleFX2 loaded: the emitter and affector
// FACTORIES live in the plugin, the rest lives in OgreNextMain.
//
// Lifecycle rules that are not negotiable (all pin-verified):
//   * A definition's quota, emitter list and affector list are FROZEN at init():
//     setParticleQuota asserts !isInitialized(), and adding an emitter after a
//     ParticleSystem2 exists indexes past the per-instance emitter array (sized
//     once in the ParticleSystem2 constructor, walked by the def's emitter count
//     in the update loop). Every such change is a new definition.
//   * There is NO API to destroy one definition. createParticleSystemDef has no
//     counterpart; destroyAllParticleSystems destroys INSTANCES and keeps every
//     def; defs are freed only in ~ParticleSystemManager2, i.e. with the
//     SceneManager. So released defs are hidden and parked on mParticleDefPool
//     keyed by their frozen shape, and the next matching system reuses one.
//   * The instance MUST be attached to a SceneNode: emission dereferences
//     system->getParentNode() with no null check.
//   * Visibility is on the DEFINITION, not the instance and not the node:
//     ParticleSystemManager2::_addToRenderQueue tests the def's visibility
//     flags. (Same trap as billboard sets — MovableObject::setVisible cannot
//     hide either of them.)
#include "EnginePrivate.h"

#include <cstdio>
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Math.h"
#include "jahshaka/engine/Particles.h"

namespace jahshaka { namespace engine { namespace detail {

// ---- helpers ---------------------------------------------------------------

std::string OgreScene::ParticleTopology::key() const {
    // Only the FROZEN properties belong here. Texture, blend mode, alpha
    // hashing, orientation and rotation type are all mutable in place (the
    // first three on the datablock, the last two on the def), so they must NOT
    // split the recycling pool.
    std::string s = "q" + std::to_string(quotaBucket);
    if (distortion) s += "|d";   // POST_LOOKS 4b: a distortion def is its own pool
    s += "|e";
    for (int shape : emitterShapes) s += std::to_string(shape) + ",";
    s += "|a";
    for (int kind : affectorKinds) s += std::to_string(kind) + ",";
    for (const std::string &ramp : rampImages) s += "|r" + ramp;
    return s;
}

// THE RAMP IMAGE BY NAME: ColourImageAffector2 loads it through
// ResourceGroupManager::AUTODETECT (OgreColourImageAffector2.cpp:95), so the
// file's DIRECTORY has to be a registered resource location first — the same
// idiom the IES profiles and the decal atlases use, and the reason this is a
// path on the desc rather than an id.
std::string OgreScene::particleRampImage(const std::string &path) {
    if (path.empty()) return std::string();
    const size_t slash = path.find_last_of("/\\");
    const std::string dir = slash == std::string::npos ? "." : path.substr(0, slash);
    const std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
    Ogre::ResourceGroupManager &rgm = Ogre::ResourceGroupManager::getSingleton();
    static const char *kGroup = "Jahshaka";
    if (!rgm.resourceGroupExists(kGroup)) rgm.createResourceGroup(kGroup, false);
    if (!mParticleRampDirs.count(dir)) {
        rgm.addResourceLocation(dir, "FileSystem", kGroup, false);
        mParticleRampDirs.insert(dir);
    } else if (!rgm.resourceExists(kGroup, file)) {
        // A LOCATION IS INDEXED ONCE, WHEN IT IS ADDED (OgreResourceGroupManager
        // .cpp, addResourceLocation: pArch->find("*") -> addToIndex). The store
        // shards objects by hash, so a ramp imported AFTER an earlier ramp
        // registered its shard is in a directory Ogre already indexed and is
        // "not found". Re-adding the location is the public way to re-index it
        // (per-file addToIndex is private to the group): one directory scan, on
        // a miss only. The Ogre-native path, kept over loading the image
        // ourselves as a manual texture: ColourImageAffector2 takes an image
        // NAME and loads it through the resource system, so the name has to
        // resolve there.
        rgm.removeResourceLocation(dir, kGroup);
        rgm.addResourceLocation(dir, "FileSystem", kGroup, false);
    }
    if (!rgm.resourceExists(kGroup, file)) {
        mError = "Scene::setParticleSystem: particle colour ramp not found: " + path;
        return std::string();
    }
    return file;
}

namespace {

unsigned quotaBucketFor(unsigned requested) {
    const unsigned want = std::max(1u, std::min<unsigned>(requested, kMaxParticleQuota));
    for (unsigned b : kParticleQuotaBuckets)
        if (want <= b) return b;
    return kMaxParticleQuota;
}

const char *emitterFactoryName(ParticleEmitterShape s) {
    switch (s) {
    case ParticleEmitterShape::Point:           return "Point";
    case ParticleEmitterShape::Box:             return "Box";
    case ParticleEmitterShape::Cylinder:        return "Cylinder";
    case ParticleEmitterShape::Ellipsoid:       return "Ellipsoid";
    case ParticleEmitterShape::HollowEllipsoid: return "HollowEllipsoid";
    case ParticleEmitterShape::Ring:            return "Ring";
    }
    return "Point";
}

const char *affectorFactoryName(ParticleAffectorDesc::Kind k) {
    switch (k) {
    case ParticleAffectorDesc::Kind::ColourKeys:     return "ColourInterpolator";
    case ParticleAffectorDesc::Kind::ScaleKeys:      return "ScaleInterpolator";
    case ParticleAffectorDesc::Kind::Rotator:        return "Rotator";
    case ParticleAffectorDesc::Kind::LinearForce:    return "LinearForce";
    case ParticleAffectorDesc::Kind::Turbulence:     return "DirectionRandomiser";
    case ParticleAffectorDesc::Kind::DeflectorPlane: return "DeflectorPlane";
    // ADDENDUM A-4. Factory NAMES, from the plugin's own getName() overrides:
    // ColourFader2 covers the plain ColourFader (it IS that affector with
    // adjust2 == adjust1), and the scale-rate factory is spelled "Scaler",
    // not "Scale" — the one name here that is not the obvious guess.
    case ParticleAffectorDesc::Kind::ColourFade:     return "ColourFader2";
    case ParticleAffectorDesc::Kind::ColourRamp:     return "ColourImage";
    case ParticleAffectorDesc::Kind::ScaleRate:      return "Scaler";
    }
    return "LinearForce";
}

Ogre::ParticleType::ParticleType toOgreParticleType(ParticleOrientation o) {
    switch (o) {
    case ParticleOrientation::Point:               return Ogre::ParticleType::Point;
    case ParticleOrientation::OrientedCommon:      return Ogre::ParticleType::OrientedCommon;
    case ParticleOrientation::OrientedSelf:        return Ogre::ParticleType::OrientedSelf;
    case ParticleOrientation::PerpendicularCommon: return Ogre::ParticleType::PerpendicularCommon;
    case ParticleOrientation::PerpendicularSelf:   return Ogre::ParticleType::PerpendicularSelf;
    }
    return Ogre::ParticleType::Point;
}

std::string vec3Param(const Vec3 &v) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%g %g %g", double(v.x), double(v.y), double(v.z));
    return buf;
}
std::string realParam(float f) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%g", double(f));
    return buf;
}
std::string colourParam(const Colour &c) {
    char buf[128];
    std::snprintf(buf, sizeof(buf), "%g %g %g %g",
                  double(c.r), double(c.g), double(c.b), double(c.a));
    return buf;
}

/// Normalises up to 6 authored keys into the 6 stages the interpolator affectors
/// expect. THE RULE (OgreColourInterpolatorAffector2.cpp:82-98, the identical
/// loop in the scale one): stage j applies while `particleTime >= timeAdj[j]`,
/// the last matching stage wins, and every stage interpolates towards stage j+1.
/// So the stages must be strictly ascending, and every stage past the authored
/// keys must sit ABOVE 1 so it never fires — which is exactly why the affectors
/// are neutral at their defaults (times 1, 2, 3, 4, 5, 6). The tail here repeats
/// the last authored value so the final segment is constant instead of drifting
/// into the constructor's transparent grey.
template <typename T>
void fillInterpStages(const float *srcTimes, const T *srcValues, unsigned count,
                      float outTimes[6], T outValues[6]) {
    const unsigned n = std::min(count, 6u);
    float prev = -1.0f;
    for (unsigned i = 0; i < n; ++i) {
        float t = srcTimes[i];
        if (t <= prev) t = prev + 1e-4f;    // strictly ascending, always
        outTimes[i] = t;
        outValues[i] = srcValues[i];
        prev = t;
    }
    float tail = std::max(prev, 1.0f);
    for (unsigned i = n; i < 6; ++i) {
        tail += 1.0f;
        outTimes[i] = tail;
        outValues[i] = n ? srcValues[n - 1] : T();
    }
}

/// THE COVERAGE MARK (REDS-C8, the lead's ruling 22'; rq_reflect_walk.comp): a scene particle or billboard draws INTO
/// the composite (RQ 15, the opaque or the blended pass), so it marks the pixels it covers in the composite's alpha -
/// dst.a <- dst.a x (1 - src.a), the colour's blend untouched - and the shown pixel's walk never walks a covered pixel
/// (it shows the live composite there): a particle is never smeared, and needs no raster-change serial - the release
/// fires under live particles. (No picture carries the mark: OgreView::readPixels and the frame capture are opaque.)
void markCoverage(Ogre::HlmsBlendblock &blend) {
    blend.mSeparateBlend = true;
    blend.mSourceBlendFactorAlpha = Ogre::SBF_ZERO;
    blend.mDestBlendFactorAlpha = Ogre::SBF_ONE_MINUS_SOURCE_ALPHA;
}

}  // namespace

bool OgreScene::createBillboardSet(NodeId id, TextureId texId, bool additiveBlend,
                                   unsigned capacity, BillboardLayer layer) {
    // THE HOST'S CALL IS A MESSAGE (U3 stage 4a, decision 39), applied at the drain; JAH_HOST_CALL counts a direct one.
    if (postScene([=](OgreScene &s) { return s.createBillboardSet(id, texId, additiveBlend, capacity, layer); })) return true;
    JAH_HOST_CALL("Scene::createBillboardSet");
    auto it = mNodes.find(id);
    if (it == mNodes.end()) { mError = "createBillboardSet: unknown node"; return false; }
    Ogre::TextureGpu *tex = nullptr;
    if (texId) {
        auto tit = mTextures.find(texId);
        if (tit == mTextures.end()) { mError = "createBillboardSet: unknown texture"; return false; }
        tex = tit->second.texture;
    }
    JAH_TRY {
        Node &n = it->second;
        releaseBillboards(n);
        const bool overlay = layer == BillboardLayer::Overlay;
        if (overlay) ensureHelperOverlayQueue();
        // Legacy particle pass: depth test on, depth write off; additive is
        // (SRC_ALPHA, ONE), otherwise plain alpha blending.
        //
        // AN OVERLAY SET IS DEPTH-TEST-FREE, exactly like createUnlitMaterial's
        // on-top variant. Two reasons, and either alone is sufficient: the
        // lead's decision that a helper icon reads like the gizmo (you can
        // always see the light you are editing, even inside a wall), and the
        // post chain's overlay pass LOADS DEPTH AS DontCare (OgreChain.cpp) —
        // there is no scene depth left in that pass to test against, so a
        // depth-tested overlay would be testing undefined contents.
        const std::string dbName = processUniqueName("billboards");
        auto *hlmsUnlit = static_cast<Ogre::HlmsUnlit *>(mRoot->getHlmsManager()->getHlms(Ogre::HLMS_UNLIT));
        Ogre::HlmsMacroblock macro;
        macro.mDepthCheck = !overlay; macro.mDepthWrite = false; macro.mCullMode = Ogre::CULL_NONE;
        Ogre::HlmsBlendblock blend;
        if (additiveBlend) {
            blend.mSourceBlendFactor = Ogre::SBF_SOURCE_ALPHA;
            blend.mDestBlendFactor   = Ogre::SBF_ONE;
        } else {
            blend.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);
        }
        if (!overlay) markCoverage(blend);   // (a scene set draws inside the composite: THE COVERAGE MARK)
        auto *db = static_cast<Ogre::HlmsUnlitDatablock *>(hlmsUnlit->createDatablock(
            Ogre::IdString(dbName), dbName, macro, blend, Ogre::HlmsParamVec()));
        db->setUseColour(true);
        db->setColour(Ogre::ColourValue::White);
        if (tex) {
            Ogre::HlmsSamplerblock sampler;
            sampler.mU = Ogre::TAM_CLAMP; sampler.mV = Ogre::TAM_CLAMP;
            // All three filters spelled out: a mip CHAIN (createTexture's
            // `mipmaps`, which the light icons ask for) is only worth building
            // if the sampler is allowed to walk it, and the trilinear pair is
            // what stops a 640px glyph from sparkling at 30 screen pixels.
            sampler.mMinFilter = Ogre::FO_LINEAR;
            sampler.mMagFilter = Ogre::FO_LINEAR;
            sampler.mMipFilter = Ogre::FO_LINEAR;
            db->setTexture(0, tex, &sampler);
        }
        Ogre::BillboardSet *set = mSceneMgr->createBillboardSet2();
        // THE QUEUE IS THE WHOLE FIX (kHelperOverlayRenderQueue). A set is born
        // at 15 — inside the opaque pass, i.e. graded — and setRenderQueueGroup
        // is the only way out; the mode of the destination queue was armed by
        // ensureHelperOverlayQueue above, because a BillboardSet2 is drawn ONLY
        // from a PARTICLE_SYSTEM-mode queue.
        if (overlay) set->setRenderQueueGroup(kHelperOverlayRenderQueue);
        set->setParticleQuota(std::max(1u, capacity));   // aligned up internally
        // Legacy rotates the quad's vertices around the view axis (not the UVs).
        set->setRotationType(Ogre::ParticleRotationType::Vertex);
        set->setMaterialName(dbName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
        set->init(mRoot->getRenderSystem()->getVaoManager());
        n.billboards = set;
        recountNode(n);
        n.billboardDatablockName = dbName;
        n.billboardCapacity = std::max(1u, capacity);
        // Visibility follows the node: the caller pushes it via setNodeVisible
        // (the mirror does so every frame); a fresh set starts visible. But a
        // set created on a node ALREADY marked helper must carry kHelperBit from
        // its first frame — the light icons are created after setNodeHelper and
        // one uncorrected frame is one polluted probe capture (P1b).
        applyNodeVisibilityFlags(n);
        return true;
    } JAH_CATCH(mError, false);
}

bool OgreScene::setBillboards(NodeId id, const BillboardInstance *data, size_t count) {
    // U3 stage 4a: the host's call is a message OWNING what it carries (a copy of the pointed-to data).
    if (hostPosts()) {
        std::vector<BillboardInstance> c(data, data + (data ? count : 0));
        postScene([=](OgreScene &s) { return s.setBillboards(id, c.empty() ? nullptr : c.data(), c.size()); });
        return true;
    }
    JAH_HOST_CALL("Scene::setBillboards");
    auto it = mNodes.find(id);
    if (it == mNodes.end() || !it->second.billboards) {
        mError = "setBillboards: node has no billboard set"; return false;
    }
    if (!data && count) { mError = "setBillboards: null data"; return false; }
    // PAST THE SET'S CAPACITY: REFUSED, naming both, before anything is allocated - the set keeps the quads it had
    // (SCRIPT-IN-ENGINE-1 2c, the silent-setter class: the count used to be cut to the capacity with true).
    if (count > size_t(it->second.billboardCapacity)) {
        mError = "setBillboards: " + std::to_string(count) + " quads past the set's capacity " +
                 std::to_string(it->second.billboardCapacity);
        return false;
    }
    JAH_TRY {
        Node &n = it->second;
        const size_t want = count;
        while (n.billboardHandles.size() < want) {
            Ogre::Billboard b = n.billboards->allocBillboard();
            if (b.mHandle == Ogre::ParticleSystemDef::InvalidHandle) break;
            n.billboardHandles.push_back(b.mHandle);
        }
        while (n.billboardHandles.size() > want) {
            n.billboards->deallocBillboard(n.billboardHandles.back());
            n.billboardHandles.pop_back();
        }
        for (size_t i = 0; i < n.billboardHandles.size(); ++i) {
            const BillboardInstance &src = data[i];
            // The shader spans the quad pos +/- dim: dim is the HALF extent.
            const float half = std::max(0.0f, src.size * 0.5f);
            // Rotation is packed snorm * pi on upload: normalise to [-pi, pi].
            float rot = std::fmod(src.rotationRadians, 2.0f * Ogre::Math::PI);
            if (rot >  Ogre::Math::PI) rot -= 2.0f * Ogre::Math::PI;
            if (rot < -Ogre::Math::PI) rot += 2.0f * Ogre::Math::PI;
            Ogre::Billboard b(n.billboardHandles[i], n.billboards);
            b.set(toOgre(src.position), Ogre::Vector3::NEGATIVE_UNIT_Z,
                  Ogre::Vector2(half, half), toOgre(src.colour), Ogre::Radian(rot));
        }
        return true;
    } JAH_CATCH(mError, false);
}

bool OgreScene::destroyBillboardSet(NodeId id) {
    if (postScene([=](OgreScene &s) { return s.destroyBillboardSet(id); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::destroyBillboardSet");
    auto it = mNodes.find(id);
    if (it == mNodes.end() || !it->second.billboards) return false;
    JAH_TRY { releaseBillboards(it->second); return true; } JAH_CATCH(mError, false);
}

// ---- The helper overlay queue (kHelperOverlayRenderQueue) -----------------

namespace {
/// The depth anchor. It has no renderables, no bounds and no visibility bits:
/// its whole job is to OCCUPY a render queue above the helper overlay queue in
/// the scene's entity memory manager, because SceneManager::cullFrustum clamps
/// every pass's queue range to that manager's used depth before it ever asks
/// whether a queue is a particle queue (the full argument sits beside
/// kQueueDepthAnchorRenderQueue in EnginePrivate.h).
///
/// Deliberately NOT attached to a SceneNode: an unattached MovableObject reads
/// the memory manager's dummy transform, which is exactly what upstream's
/// dummy node exists for, and attaching to the static root would drag in the
/// static-flag rules for no benefit.
class QueueDepthAnchor final : public Ogre::MovableObject {
public:
    QueueDepthAnchor(Ogre::IdType id, Ogre::ObjectMemoryManager *mm, Ogre::SceneManager *sm)
        : Ogre::MovableObject(id, mm, sm, kQueueDepthAnchorRenderQueue) {
        setVisibilityFlags(0u);          // fails every pass's any-bit test, forever
        setCastShadows(false);
        // A POINT at the origin, not Aabb::BOX_NULL. Upstream's null box carries
        // -infinity half-extents (OgreAabb.cpp:39) and setLocalAabb derives the
        // object's radius from it, so every frame's SIMD bounds update would
        // carry an infinity through this slot for no reason. Nothing ever reads
        // these bounds — the visibility flags exclude the object from every
        // cull, and it has no renderables to draw — so the cheapest finite
        // value is the right one.
        setLocalAabb(Ogre::Aabb(Ogre::Vector3::ZERO, Ogre::Vector3::ZERO));
    }
    const Ogre::String &getMovableType() const override {
        static const Ogre::String kType = "JahQueueDepthAnchor";
        return kType;
    }
};
}   // namespace

void OgreScene::ensureHelperOverlayQueue() {
    if (mHelperOverlayQueueReady) return;
    // PER SCENE MANAGER: RenderQueue belongs to the SceneManager, so arming the
    // mode here cannot leak into a scene that draws no helpers.
    mSceneMgr->getRenderQueue()->setRenderQueueMode(kHelperOverlayRenderQueue,
                                                   Ogre::RenderQueue::PARTICLE_SYSTEM);
    // ...and the distortion-particle queue (POST_LOOKS 4b), armed together
    // because the ONE anchor below has to sit at the topmost of the two.
    mSceneMgr->getRenderQueue()->setRenderQueueMode(kDistortionParticleRenderQueue,
                                                   Ogre::RenderQueue::PARTICLE_SYSTEM);
    // THE DYNAMIC manager, deliberately: the cull loop visits a particle queue
    // once per entity memory manager deep enough to reach it, so putting the
    // anchor in exactly one of the two is also what keeps the helper sets from
    // being added — and blended — twice. Nothing of ours is static above 210.
    if (!mQueueDepthAnchor) {
        mQueueDepthAnchor = new QueueDepthAnchor(
            Ogre::Id::generateNewId<Ogre::MovableObject>(),
            &mSceneMgr->_getEntityMemoryManager(Ogre::SCENE_DYNAMIC), mSceneMgr);
    }
    // LAST, so a throw on the way here leaves the scene able to try again.
    mHelperOverlayQueueReady = true;
}

void OgreScene::releaseQueueDepthAnchor() {
    // ~MovableObject unregisters the slot from the entity memory manager, so
    // this must happen while the SceneManager is still alive.
    delete mQueueDepthAnchor;
    mQueueDepthAnchor = nullptr;
}

void OgreScene::releaseBillboards(Node &n) {
    if (n.billboards) {
        // Detaches, releases the GPU buffers via the live VaoManager, deletes.
        mSceneMgr->destroyBillboardSet2(n.billboards);
        n.billboards = nullptr;
        recountNode(n);
        n.billboardHandles.clear();
        n.billboardCapacity = 0;
    }
    if (!n.billboardDatablockName.empty()) {
        auto *hlmsUnlit = mRoot->getHlmsManager()->getHlms(Ogre::HLMS_UNLIT);
        if (hlmsUnlit->getDatablock(Ogre::IdString(n.billboardDatablockName)))
            hlmsUnlit->destroyDatablock(Ogre::IdString(n.billboardDatablockName));
        n.billboardDatablockName.clear();
    }
}

// ---- Particles: the engine simulates (PARTICLES_FX2_SPEC.md) ---------------

std::string OgreScene::ensureParticleDatablock(Node &n, const ParticleSystemDesc &d) {
    Ogre::TextureGpu *tex = nullptr;
    if (d.texture) {
        auto tit = mTextures.find(d.texture);
        if (tit == mTextures.end()) { mError = "setParticleSystem: unknown texture"; return {}; }
        tex = tit->second.texture;
    }
    auto *hlmsUnlit = static_cast<Ogre::HlmsUnlit *>(
        mRoot->getHlmsManager()->getHlms(Ogre::HLMS_UNLIT));

    // The datablock belongs to the DEF (a def binds it once, in init()), so a
    // recycled def keeps the one it was created with and we mutate that.
    std::string dbName;
    auto dbIt = mParticleDatablocks.find(n.particleDef);
    Ogre::HlmsUnlitDatablock *db = nullptr;
    if (dbIt != mParticleDatablocks.end()) {
        dbName = dbIt->second;
        db = static_cast<Ogre::HlmsUnlitDatablock *>(
            hlmsUnlit->getDatablock(Ogre::IdString(dbName)));
    }
    if (!db) {
        dbName = processUniqueName("psys");
        db = static_cast<Ogre::HlmsUnlitDatablock *>(hlmsUnlit->createDatablock(
            Ogre::IdString(dbName), dbName, Ogre::HlmsMacroblock(), Ogre::HlmsBlendblock(),
            Ogre::HlmsParamVec()));
        db->setUseColour(true);
        db->setColour(Ogre::ColourValue::White);
    }

    // ALPHA HASHING NEEDS A UV INTERPOLANT, AND UNLIT ONLY EMITS ONE FOR A
    // TEXTURE. Both of Unlit's alpha-hash branches read `inPs.uv0`
    // (Hlms/Unlit/Any/800.PixelShader_piece_ps.any:116 and :129), but the uv
    // interpolant list is built ONLY from the datablock's bound textures
    // (OgreHlmsUnlit.cpp calculateHashForPreCreate: every uvOutputs entry sits
    // behind `if( hasTexture )`). Particles do have UVs — Hlms sets
    // hlms_uv_count0 = 2 for them and the VS synthesises inVs_uv0 from the
    // vertex-in-quad index (Common/Any/ParticleSystem_piece_vs.any) — but with
    // no texture nothing forwards them, so the pixel shader references a field
    // its input struct does not have.
    //
    // The consequence, live since PFX2 landed and completely silent: every
    // UNTEXTURED alpha-blended emitter (the "smoke" preset, and any emitter at
    // its defaults, because ParticleSystemNode::alphaHash defaults true) asked
    // for a shader that cannot exist. Ogre logged
    //   ERROR: 0:400: 'uv0' : no such field in structure 'inPs'
    // plus an OGRE EXCEPTION, retried it EVERY FRAME, and drew nothing — 248
    // error lines and 124 exceptions per scripting.e2e.particles run, in both
    // passing and failing runs, which is how it stayed invisible.
    //
    // So the request is honoured only where the backend can honour it. A
    // textured emitter keeps stochastic transparency; an untextured one falls
    // back to plain alpha blending, which is what it had before alpha hashing
    // existed and is infinitely better than not being drawn. The document keeps
    // its alphaHash flag either way: it is a request, and it starts working the
    // moment a texture is assigned.
    // (Upstream gap, recorded rather than patched: Unlit could force one uv
    // output when hlms_alpha_hash is set, or the piece could use vPos like its
    // own parameter name suggests. Both are Ogre-side; patch decisions are the
    // lead's.)
    const bool alphaHash = !d.additive && d.alphaHash && tex != nullptr && !d.distortion;

    // Depth test on, depth write off — particles never occlude each other and
    // must not write into the depth the rest of the frame reads.
    Ogre::HlmsMacroblock macro;
    macro.mDepthCheck = true; macro.mDepthWrite = false; macro.mCullMode = Ogre::CULL_NONE;
    Ogre::HlmsBlendblock blend;
    if (d.distortion) {
        // THE DISPLACEMENT FIELD (POST_LOOKS 4b), the same datablock shape
        // OgreScene::applyDistortion gives a distortion ITEM: plain alpha blend
        // onto the field's (0.5, 0.5, 0, 0) clear, so RG lerp towards the map
        // and A carries the strength; the texture in slot 0 IS the map, and
        // the per-particle vertex alpha (the emitter's colour range, a colour
        // ramp) multiplies the datablock's white so it is the strength. Never
        // additive (additive RG would push every overlap off-scale) and never
        // alpha-hashed (a dithered displacement is a dithered picture).
        blend.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);
        db->setAlphaTest(Ogre::CMPF_ALWAYS_PASS);
    } else if (d.additive) {
        // (src-alpha, one). Order-independent by construction: additive fire,
        // embers and sparks need no sorting, and PFX2 never sorts.
        blend.mSourceBlendFactor = Ogre::SBF_SOURCE_ALPHA;
        blend.mDestBlendFactor   = Ogre::SBF_ONE;
    } else {
        blend.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);
        // Alpha blending IS order-dependent, and PFX2 does not sort. Alpha
        // hashing (stochastic transparency against blue noise) makes the draw
        // order stop mattering; it resolves cleanly only with MSAA + A2C, so
        // offscreen 1x views see the dither. That is expected, not a defect.
        // A2C follows the alpha hashing it exists to resolve — enabling it
        // without the hash would just thin the quads.
        blend.mAlphaToCoverage = alphaHash ? Ogre::HlmsBlendblock::A2cEnabledMsaaOnly
                                           : Ogre::HlmsBlendblock::A2cDisabled;
    }
    if (!d.distortion) markCoverage(blend);   // (the distortion field is not the scene: its own RG/A meaning)
    db->setMacroblock(macro);
    db->setBlendblock(blend);
    db->setAlphaHashing(alphaHash);
    Ogre::HlmsSamplerblock sampler;
    sampler.mU = Ogre::TAM_CLAMP; sampler.mV = Ogre::TAM_CLAMP;
    sampler.mMipFilter = Ogre::FO_LINEAR;
    db->setTexture(0, tex, tex ? &sampler : nullptr);
    return dbName;
}

bool OgreScene::buildParticleDef(Node &n, const ParticleSystemDesc &d,
                                 const ParticleTopology &topo) {
    const std::string key = topo.key();
    Ogre::ParticleSystemManager2 *mgr = mSceneMgr->getParticleSystemManager2();

    // Recycle first: a def with this exact frozen shape that some other node
    // abandoned. Its emitters and affectors are already the right kinds and in
    // the right order — only their VALUES need rewriting, which is what
    // applyParticleValues does for a fresh def too.
    auto poolIt = mParticleDefPool.find(key);
    if (poolIt != mParticleDefPool.end() && !poolIt->second.empty()) {
        n.particleDef = poolIt->second.back();
        recountNode(n);
        poolIt->second.pop_back();
        n.particleTopology = key;
        return true;
    }

    Ogre::ParticleSystemDef *def = mgr->createParticleSystemDef(processUniqueName("psysdef"));
    ++mParticleDefsCreated;
    if (topo.distortion) {
        // Into the distortion pass's queue (armed in PARTICLE_SYSTEM mode, with
        // the depth anchor above it, by the same call the icon queue uses —
        // kQueueDepthAnchorRenderQueue explains why the anchor is mandatory).
        ensureHelperOverlayQueue();
        def->setRenderQueueGroup(kDistortionParticleRenderQueue);
    }
    def->setParticleQuota(topo.quotaBucket);         // asserts !isInitialized(): before init only
    def->reserveNumEmitters(topo.emitterShapes.size());
    for (int shape : topo.emitterShapes)
        def->addEmitter(Ogre::IdString(emitterFactoryName(ParticleEmitterShape(shape))));
    def->reserveNumAffectors(topo.affectorKinds.size());
    for (int kind : topo.affectorKinds)
        def->addAffector(Ogre::IdString(affectorFactoryName(ParticleAffectorDesc::Kind(kind))));
    // THE RAMP IMAGE BEFORE init() (audit D2): init() runs every affector's
    // oneTimeInit, and ColourImageAffector2's loads its image THERE — with no
    // name set it threw ("Image format is unknown"), the push failed, and a
    // retry found the def half-built (mInitialized already true, no colours).
    {
        size_t ramp = 0;
        const auto &affectors = def->getAffectors();
        for (size_t i = 0; i < affectors.size() && i < topo.affectorKinds.size(); ++i) {
            if (ParticleAffectorDesc::Kind(topo.affectorKinds[i]) != ParticleAffectorDesc::Kind::ColourRamp)
                continue;
            if (ramp < topo.rampImages.size())
                affectors[i]->setParameter("image", topo.rampImages[ramp++]);
        }
    }
    // AFTER addAffector: adding a Rotator flips rotation type to Texcoord (it
    // reports wantsRotation()), and we want Vertex — the quad's vertices spin,
    // not its UVs, which is what the legacy billboards did and what a flame
    // needs (a rotating UV set on a clamped texture tears the sprite).
    def->setRotationType(Ogre::ParticleRotationType::Vertex);
    n.particleDef = def;
    recountNode(n);
    n.particleTopology = key;

    // The datablock must exist and be named before init(): init() looks
    // mMaterialName up in the HlmsManager and binds whatever it finds, once and
    // for all (setMaterialName afterwards is a no-op for a PFX2 def).
    const std::string dbName = ensureParticleDatablock(n, d);
    if (dbName.empty()) { n.particleDef = nullptr; recountNode(n); return false; }
    mParticleDatablocks[def] = dbName;
    // Qualified: ParticleSystemDef inherits setMaterialName from BOTH
    // ParticleSystem (public) and Renderable (protected) — unqualified it is
    // ambiguous. ParticleSystem's is the one init() reads.
    def->Ogre::ParticleSystem::setMaterialName(
        dbName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
    def->init(mRoot->getRenderSystem()->getVaoManager());
    return true;
}

void OgreScene::applyParticleValues(Node &n, const ParticleSystemDesc &d) {
    Ogre::ParticleSystemDef *def = n.particleDef;

    def->setParticleType(toOgreParticleType(d.orientation));
    def->setCommonVectors(toOgre(d.commonDirection), toOgre(d.commonUp));

    // ---- emitters ----
    const auto &emitters = def->getEmitters();
    for (size_t i = 0; i < emitters.size() && i < d.emitters.size(); ++i) {
        const ParticleEmitterDesc &e = d.emitters[i];
        Ogre::EmitterDefData *ed = emitters[i];
        // EmitterDefData derives PROTECTED from ParticleEmitter; asParticleEmitter()
        // is the sanctioned way back to the setters (and to StringInterface, which
        // is how the shape-specific extents are reached — the concrete emitter
        // classes live in the plugin and we do not link against it).
        Ogre::ParticleEmitter *pe = ed->asParticleEmitter();
        pe->setPosition(toOgre(e.position));
        pe->setDirection(toOgre(e.direction));
        pe->setAngle(Ogre::Degree(std::max(0.0f, e.angleDegrees)));
        pe->setEmissionRate(std::max(0.0f, e.rate));
        pe->setParticleVelocity(std::min(e.velocityMin, e.velocityMax),
                                std::max(e.velocityMin, e.velocityMax));
        pe->setTimeToLive(std::max(0.01f, std::min(e.ttlMin, e.ttlMax)),
                          std::max(0.01f, std::max(e.ttlMin, e.ttlMax)));
        pe->setColour(toOgre(e.colourStart), toOgre(e.colourEnd));
        pe->setDuration(std::max(0.0f, e.duration));
        pe->setRepeatDelay(std::max(0.0f, e.repeatDelay));
        pe->setStartTime(std::max(0.0f, e.startTime));
        ed->setInitialDimensions(Ogre::Vector2(std::max(0.0f, e.sizeWidth),
                                               std::max(0.0f, e.sizeHeight)));
        // Shape extents. Point ignores all of it. The area emitters (Box,
        // Cylinder, Ellipsoid, HollowEllipsoid) take width/height/depth; Ring
        // and HollowEllipsoid add the inner hole as a FRACTION of the outer.
        if (e.shape != ParticleEmitterShape::Point) {
            pe->setParameter("width",  realParam(std::max(0.0f, e.extents.x)));
            pe->setParameter("height", realParam(std::max(0.0f, e.extents.y)));
            pe->setParameter("depth",  realParam(std::max(0.0f, e.extents.z)));
        }
        if (e.shape == ParticleEmitterShape::Ring ||
            e.shape == ParticleEmitterShape::HollowEllipsoid) {
            pe->setParameter("inner_width",  realParam(std::min(0.999f, std::max(0.0f, e.innerExtents.x))));
            pe->setParameter("inner_height", realParam(std::min(0.999f, std::max(0.0f, e.innerExtents.y))));
        }
    }

    // ---- affectors ----
    // The affector list is positional: buildParticleDef added them in exactly
    // the order the desc lists them, and the topology key pins that order, so
    // index i here is desc affector i.
    const auto &affectors = def->getAffectors();
    // ScaleInterpolator REPLACES a particle's dimensions with (1,1) * scale —
    // it does not multiply the emitter's initial size (OgreScaleInterpolator
    // Affector2.cpp:76,92: `defaultDimensions = UNIT_SCALE`). So scale keys are
    // authored as MULTIPLIERS and folded against the first emitter's width
    // here; a system with scale-over-life therefore draws SQUARE particles.
    const float baseSize = d.emitters.empty() ? 1.0f : std::max(0.0f, d.emitters[0].sizeWidth);
    for (size_t i = 0; i < affectors.size() && i < d.affectors.size(); ++i) {
        const ParticleAffectorDesc &a = d.affectors[i];
        Ogre::ParticleAffector2 *af = affectors[i];
        switch (a.kind) {
        case ParticleAffectorDesc::Kind::ColourKeys: {
            float times[6]; Colour cols[6];
            fillInterpStages(a.colourKeyTimes, a.colourKeys, a.keyCount, times, cols);
            for (int s = 0; s < 6; ++s) {
                af->setParameter("colour" + std::to_string(s), colourParam(cols[s]));
                af->setParameter("time" + std::to_string(s), realParam(times[s]));
            }
            break;
        }
        case ParticleAffectorDesc::Kind::ScaleKeys: {
            float times[6]; float scales[6];
            fillInterpStages(a.scaleKeyTimes, a.scaleKeys, a.keyCount, times, scales);
            for (int s = 0; s < 6; ++s) {
                af->setParameter("scale" + std::to_string(s), realParam(scales[s] * baseSize));
                af->setParameter("time" + std::to_string(s), realParam(times[s]));
            }
            break;
        }
        case ParticleAffectorDesc::Kind::Rotator:
            af->setParameter("rotation_speed_range_start", realParam(a.rotSpeedMin));
            af->setParameter("rotation_speed_range_end",   realParam(a.rotSpeedMax));
            af->setParameter("rotation_range_start",       realParam(a.rotStart));
            af->setParameter("rotation_range_end",         realParam(a.rotEnd));
            break;
        case ParticleAffectorDesc::Kind::LinearForce:
            af->setParameter("force_vector", vec3Param(a.force));
            af->setParameter("force_application", a.forceAverage ? "average" : "add");
            break;
        case ParticleAffectorDesc::Kind::Turbulence:
            af->setParameter("randomness", realParam(std::max(0.0f, a.randomness)));
            af->setParameter("scope",      realParam(std::min(1.0f, std::max(0.0f, a.scope))));
            af->setParameter("keep_velocity", a.keepVelocity ? "true" : "false");
            break;
        case ParticleAffectorDesc::Kind::DeflectorPlane:
            af->setParameter("plane_point",  vec3Param(a.planePoint));
            af->setParameter("plane_normal", vec3Param(a.planeNormal));
            af->setParameter("bounce",       realParam(a.bounce));
            break;
        // ---- ADDENDUM A-4 --------------------------------------------------
        case ParticleAffectorDesc::Kind::ColourFade: {
            // PER-SECOND DELTAS, not colours: this ADDS a rate to whatever the
            // particle's colour currently is, where ColourKeys REPLACES it at
            // authored life fractions. Both write particle colour, so the two
            // are exclusive by convention on the document side.
            const auto rate = [&](const char *name, float v) {
                af->setParameter(name, realParam(v));
            };
            rate("red1",   a.colourAdjust1.r); rate("green1", a.colourAdjust1.g);
            rate("blue1",  a.colourAdjust1.b); rate("alpha1", a.colourAdjust1.a);
            rate("red2",   a.colourAdjust2.r); rate("green2", a.colourAdjust2.g);
            rate("blue2",  a.colourAdjust2.b); rate("alpha2", a.colourAdjust2.a);
            // "When the particle has this much time to live LEFT it switches to
            // stage 2" — seconds remaining, not elapsed.
            af->setParameter("state_change", realParam(std::max(0.0f, a.colourSwitchAt)));
            af->setParameter("min_colour", colourParam(a.colourMin));
            af->setParameter("max_colour", colourParam(a.colourMax));
            break;
        }
        case ParticleAffectorDesc::Kind::ColourRamp:
            // Nothing to set here: the image is FROZEN with the definition
            // (ParticleTopology::rampImages) and was named before its init().
            break;
        case ParticleAffectorDesc::Kind::ScaleRate:
            af->setParameter("rate", realParam(a.scaleRate));
            // Additive units/second, or `rate^dt` per second when multiplying
            // (OgreScaleAffector2.cpp:59-91).
            af->setParameter("multiply_mode", a.scaleMultiply ? "true" : "false");
            break;
        }
    }
}

bool OgreScene::setParticleSystem(NodeId id, const ParticleSystemDesc &d) {
    // THE HOST'S CALL IS A MESSAGE (U3 stage 4a, decision 39), applied at the drain; JAH_HOST_CALL counts a direct one.
    if (postScene([=](OgreScene &s) { return s.setParticleSystem(id, d); })) return true;
    JAH_HOST_CALL("Scene::setParticleSystem");
    auto it = mNodes.find(id);
    if (it == mNodes.end()) { mError = "setParticleSystem: unknown node"; return false; }
    if (d.emitters.empty()) { mError = "setParticleSystem: no emitters"; return false; }
    if (!Ogre::ParticleSystemManager2::getFactory(Ogre::IdString("Point"))) {
        mError = "setParticleSystem: Plugin_ParticleFX2 is not loaded "
                 "(no emitter/affector factories are registered)";
        return false;
    }
    JAH_TRY {
        Node &n = it->second;

        ParticleTopology topo;
        topo.quotaBucket = quotaBucketFor(d.quota);
        topo.distortion = d.distortion;
        for (const auto &e : d.emitters) topo.emitterShapes.push_back(int(e.shape));
        // A ramp affector with NO image path yet is DROPPED from this push
        // (ColourImageAffector2 cannot initialise without one): a legal record.
        // A ramp whose image is NOT THERE refuses the call, mError naming the
        // file - and the refusal is ATOMIC (SCRIPT-IN-ENGINE-1 2e e1, the
        // audit's finding 4): it is answered here, before anything of the
        // system changes (no release, no rebuild, no values); FINAL for the
        // value (Engine.h, Scene::setParticleSystem).
        ParticleSystemDesc pushed = d;
        pushed.affectors.clear();
        bool rampMissing = false;
        for (const auto &a : d.affectors) {
            if (a.kind == ParticleAffectorDesc::Kind::ColourRamp) {
                const std::string image = particleRampImage(a.colourRampPath);
                if (image.empty()) {
                    rampMissing = rampMissing || !a.colourRampPath.empty();
                    continue;
                }
                topo.rampImages.push_back(image);
            }
            pushed.affectors.push_back(a);
            topo.affectorKinds.push_back(int(a.kind));
        }
        if (rampMissing) return false;   // (mError: particleRampImage's words; nothing of the system changed)

        const bool rebuild = !n.particleDef || n.particleTopology != topo.key();
        if (rebuild) {
            releaseParticleSystem(n);
            if (!buildParticleDef(n, pushed, topo)) return false;
        }
        // The datablock is per-def and mutated in place: a texture or blend-mode
        // change costs nothing and never rebuilds. (A recycled def already has
        // its datablock; ensureParticleDatablock finds and rewrites it.)
        const std::string dbName = ensureParticleDatablock(n, pushed);
        if (dbName.empty()) return false;
        mParticleDatablocks[n.particleDef] = dbName;

        applyParticleValues(n, pushed);

        if (!n.particleSystem) {
            n.particleSystem = mSceneMgr->createParticleSystem2(n.particleDef);
            recountNode(n);
            // MANDATORY: emission reads system->getParentNode() with no null
            // check (OgreParticleSystemManager2.cpp:213-215). Attaching to the
            // node's own SceneNode is also what makes the emitter follow the
            // document node's position and orientation.
            n.node->attachObject(n.particleSystem);
        }
        // A recycled or rebuilt def arrives HIDDEN (releaseParticleSystem parks
        // it with visibility 0), so the node's visibility has to be pushed
        // onto it here. Node::shown (the EFFECTIVE state setNodeVisible keeps)
        // is the record for exactly this: the def is not a child of the node in
        // Ogre's graph — it hangs off the STATIC root — so no Ogre cascade ever
        // reaches it.
        n.particleDistortion = d.distortion;
        n.particleDef->setVisibilityFlags(n.shown ? particleVisibilityBits(n) : 0u);
        if (d.distortion) noteRasterChange();   // (a distortion system warps the composite: ruling 22' keeps it a real change)
        return true;
    } JAH_CATCH(mError, false);
}

bool OgreScene::removeParticleSystem(NodeId id) {
    if (postScene([=](OgreScene &s) { return s.removeParticleSystem(id); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::removeParticleSystem");
    auto it = mNodes.find(id);
    if (it == mNodes.end() || !it->second.particleDef) return false;
    JAH_TRY {
        if (it->second.particleDistortion) noteRasterChange();   // (ruling 22': a scene system's pixels are marked)
        releaseParticleSystem(it->second);
        return true;
    } JAH_CATCH(mError, false);
}

// THE RASTER's CLOCKED CHANGE (REDS-C8 rulings 17'' (b), 22'): a DISTORTION particle system with live particles on a
// shown node warps the composite every frame the scene's clock runs (ParticleSystemManager2 steps by the frame delay
// OgreEngine sets from the scene's time, applyFrameDelta - the one meaning of scene time) - no reflection ray reads it,
// and its warp is no coverage the walk can see - so it moves the raster-change serial every such frame. A SCENE system
// marks the pixels it covers instead (markCoverage) and never moves the serial. A paused clock moves no particle. ASKED AFTER THE SIMULATION (ruling
// 20 (d): the reflection's record, inside the frame's passes, reads the count this frame's simulation left - an
// emission's first frame included).
void OgreScene::tickRasterClock() {
    if (mParticleNodeIds.empty() || !(mClock.dt > 0.0)) return;
    for (NodeId id : mParticleNodeIds) {
        auto it = mNodes.find(id);
        if (it == mNodes.end() || !it->second.shown || !it->second.particleDef || !it->second.particleDistortion)
            continue;
        if (it->second.particleDef->getNumSimdActiveParticles() > 0u) {
            noteRasterChange();
            return;
        }
    }
}

unsigned OgreScene::particleCount(NodeId id) const {
    auto it = mNodes.find(id);
    if (it == mNodes.end() || !it->second.particleDef) return 0;
    // SIMD-rounded and never above the quota: the backend tracks live particles
    // as a bitset between a first and a last index and exposes only the packed
    // span between them (getNumSimdActiveParticles). Good enough to answer "is
    // this system emitting", which is all any caller asks.
    return unsigned(it->second.particleDef->getNumSimdActiveParticles());
}

void OgreScene::releaseParticleSystem(Node &n) {
    if (!n.particleDef) return;
    if (n.particleSystem) {
        n.particleSystem->detachFromParent();
        mSceneMgr->destroyParticleSystem2(n.particleSystem);
        n.particleSystem = nullptr;
        recountNode(n);
    }
    // The def survives — nothing can destroy one before the SceneManager dies.
    // Hide it (the def is what the render queue tests, so its live particles
    // stop drawing immediately, which is exactly the "particles outlive their
    // emitter" problem solved) and park it for the next system of this shape.
    n.particleDef->setVisibilityFlags(0u);
    mParticleDefPool[n.particleTopology].push_back(n.particleDef);
    n.particleDef = nullptr;
    recountNode(n);
    n.particleTopology.clear();
    n.particleDistortion = false;
}

}}}  // namespace jahshaka::engine::detail
