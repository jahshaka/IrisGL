// OgreScene core: lifetime, node hierarchy, transforms, visibility, lights and
// the teardown helpers. Meshes, materials, sky, GI and particles live in their
// own translation units.
#include "EnginePrivate.h"

#include <optional>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "HlmsAtom.h"

#include <cmath>
// SURFACE-CACHE phase 2: the cache is a unique_ptr member and the per-frame
// pass lives here, so this TU needs the Component's complete type.
#include "SurfaceCache.h"
#include "Atmosphere.h"
#include <OgreHlmsAsyncCompiler.h>
#include <OgreHlmsCompute.h>
#include <OgreHlmsManager.h>
#include <OgreRoot.h>
#include <OgreHlmsDatablock.h>
#include <OgreItem.h>
#include <Animation/OgreTagPoint2.h>
#include <Animation/OgreSkeletonInstance.h>
#include <algorithm>
#include <array>
#include <OgreSubItem.h>
#include "jahshaka/engine/FrameInput.h"
#include "jahshaka/engine/GiCards.h"
#include "jahshaka/engine/GiModes.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Lights.h"
#include "jahshaka/engine/Math.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Overlay.h"
#include "jahshaka/engine/Published.h"
#include "jahshaka/engine/Skeleton.h"
#include "jahshaka/engine/Sky.h"
#include "jahshaka/engine/Stats.h"
#include "jahshaka/engine/Vr.h"

namespace jahshaka { namespace engine { namespace detail {

namespace {
/// A NODE SETTER's ONE REFUSAL (SCRIPT-IN-ENGINE-1 2e e1; OPEN_REDS:44 - the setters swallowed an unknown id): the
/// engine's error names the verb and the node; the POSTED body (hostRecords) answers false, so the frame that drains it
/// publishes the refusal (OgreEngine::applySceneMessage). Never a silent no-op.
std::string unknownNode(const char *verb, NodeId id)
{
    return std::string(verb) + ": node " + std::to_string(id) + " is not a node of this scene";
}
/// ...and a VR NODE LIST's (setVrProxyNodes, setVrRayNodes, setVrHandBoneNodes): "" when every id is 0 (unregistered)
/// or a node of `s`, else the refusal of the first that is not.
std::string unknownVrNode(const OgreScene &s, const char *verb, const NodeId *ids, unsigned count)
{
    for (unsigned i = 0; i < count; ++i)
        if (ids[i] && !s.node(ids[i])) return unknownNode(verb, ids[i]);
    return std::string();
}
}  // namespace

OgreScene::OgreScene(Ogre::Root *root, Ogre::SceneManager *sm, const std::string &name,
                     std::string &errorSink)
    : mRoot(root), mSceneMgr(sm), mError(errorSink) {
    mIdentityName = name;
    static std::atomic<unsigned long long> made{0};   // Scene::serial: every scene this process made, never reused
    mIdentitySerial = made.fetch_add(1, std::memory_order_relaxed) + 1;
    // WHAT THIS SCENE'S PASSES BIND (SceneGiBinding, OgreGi.cpp): nothing yet.
    mGiBinding.lightWriteSerial = &mGiLightWriteSerial;
    mGiBinding.lightsRemoved = &mLightsRemoved;
    mLightList.bindDirt(&mGiLightWriteSerial, &mLightsRemoved);
    mGiBinding.lightList = &mLightList;
    // WHICH SCENE A PASS, A SHADOW NODE OR AN HLMS CALLBACK HANDED THIS MANAGER DRAWS:
    // bound on the manager itself (sceneOfManager), gone with it.
    bindSceneManager(mSceneMgr, this);
    mCardFeed.scene = this;
    mGpuScene.addObserver(&mCardFeed);
}

// THE SCENE A HOST'S createScene MADE IS ADOPTED HERE (U3 stage 4a, decision 39 b): the object was the host's handle
// from the call on; its manager is made by the create message on the engine's side, and bound now.
bool OgreScene::hostPosts() const { return mEngine && mEngine->hostPosts(); }

bool OgreScene::computeOnService() const {
    if (!mAsyncShaders || !mRoot) return false;
    Ogre::HlmsManager *hm = mRoot->getHlmsManager();
    return hm && hm->getComputeHlms() && hm->getAsyncCompiler() && hm->getAsyncCompiler()->isRunning();
}
void OgreScene::postSceneMessage(SceneMessage &&m) { mEngine->post(this, std::move(m)); }
void OgreScene::requestOnEngine(const std::function<void()> &f) { mEngine->request([&](Engine &) { f(); }, nullptr); }

void OgreScene::adoptManager(Ogre::SceneManager *sm) {
    mSceneMgr = sm;
    bindSceneManager(mSceneMgr, this);
}

OgreScene::~OgreScene() {
    destroy();
    // Before the members die: the table's destructor tells its observers.
    mGpuScene.removeObserver(&mCardFeed);
}


// THE PER-SCENE SHADOW REQUEST (ENGINEERING_DEBT_SPEC.md item 4; ShadowDesc
// carries the model). The backend has one filter and one shadow atlas for the
// whole process, so "per scene" is a SHAPE, not a new capability: the scene's
// resolved answer is applied to the global state, and a request for what is
// already in force does nothing. That comparison is the whole point — it is
// the read-before-write guard every host used to write by hand around two
// global Engine setters, and getting it wrong means rebuilding the shadow node
// and every workspace that references it, every frame.
void OgreScene::setShadowSettings(const ShadowDesc &desc) {
    // THE HOST'S CALL IS A MESSAGE (U3 stage 4a, decision 39), applied at the drain; JAH_HOST_CALL counts a direct one.
    if (postScene([=](OgreScene &s) { s.setShadowSettings(desc); return true; })) return;
    JAH_HOST_CALL("Scene::setShadowSettings");
    mShadowDesc = desc;
    if (!mEngine) return;
    // (REDS-C8 ruling 17'' (b): the raster's shadows change with either)
    if (desc.hasFilter && mEngine->shadowFilter() != desc.filter) {
        mEngine->setShadowFilter(desc.filter);
        noteRasterChange();
    }
    if (desc.resolution) {
        // Clamp before comparing: the engine clamps inside its setter, so an
        // out-of-range request would otherwise never equal what it produced and
        // would ask for a rebuild on every frame.
        const unsigned want = std::min(8192u, std::max(256u, desc.resolution));
        if (mEngine->shadowResolution() != want) {
            mEngine->setShadowResolution(want);
            noteRasterChange();
        }
    }
}

void OgreScene::setAmbient(const Colour &upper, const Colour &lower) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    if (postScene([=](OgreScene &s) { s.setAmbient(upper, lower); return true; })) return;
    // The hemisphere pair, expressed EXACTLY in the SH basis the backend now
    // runs on: f(n) = lerp(lower, upper, n.y * 0.5 + 0.5)
    //              = (upper + lower)/2  +  (upper - lower)/2 * n.y,
    // i.e. the constant band and the y term, nothing else. No approximation.
    //
    // The 1/pi on the EQUAL-colour case, and only there. HlmsPbs' two ambient
    // paths do not agree with each other by a factor of pi, and which one a
    // caller got used to depend on exactly this test:
    //   * upper != lower selected AmbientHemisphere, whose colours feed
    //     envColourD and are multiplied by pi against a kD that already carries
    //     1/pi (200.BRDFs_piece_ps.any:305) — i.e. a mean RADIANCE;
    //   * upper == lower selected AmbientFixed, which does
    //     `finalColour += ambient * kD` with no pi — i.e. pi times darker for the
    //     same numbers.
    // (OgreHlmsPbs.cpp:1698, the AmbientAutoNormal branch.) Every caller in the
    // tree was written against whichever of the two it happened to hit, so the
    // conversion reproduces the split rather than picking a side: a flat ambient
    // keeps its old (dark) meaning, a hemisphere pair keeps its old (radiance)
    // one. Sky-driven ambient never comes through here — the mirror pushes
    // radiance-unit SH straight to setAmbientSh.
    // FINDING for the lead: that pi cliff at upper == lower is Ogre's, not ours,
    // and it is now the only reason this scale factor exists.
    const bool flat = upper.r == lower.r && upper.g == lower.g && upper.b == lower.b;
    const float kFlat = flat ? 1.0f / 3.14159265358979f : 1.0f;
    const float c0[3] = { (upper.r + lower.r) * 0.5f * kFlat,
                          (upper.g + lower.g) * 0.5f * kFlat,
                          (upper.b + lower.b) * 0.5f * kFlat };
    const float c1[3] = { (upper.r - lower.r) * 0.5f * kFlat,
                          (upper.g - lower.g) * 0.5f * kFlat,
                          (upper.b - lower.b) * 0.5f * kFlat };
    float sh[27] = { 0 };
    for (int c = 0; c < 3; ++c) { sh[c] = c0[c]; sh[3 + c] = c1[c]; }
    // AND THAT IS THE ENVIRONMENT EVERY READER SEES (PHOTON-ENV-1): a scene with
    // no sky cube has no environment but these coefficients, and every escape —
    // the voxel cones', the bounce's, the field's fallback — reads the SH in its
    // own direction (jah_environment.glsl). One ambient, one convention: the
    // same numbers the SH arm renders outside a volume (ledger 177 defect A was
    // a second, unscaled copy of this pair handed to the VCT arm).
    setAmbientSh(sh);
}

// THE ENVIRONMENT, INTO EVERY CASCADE'S BOUNCE (PHOTON-ENV-1). The pixel shader
// reads the environment from its own pass slot (FogHlmsListener, `jah_env`); the
// one other reader is each PhotonVoxelLighting's BOUNCE job, which runs inside
// PhotonVoxelLighting::update and sees the sky where a bounce cone escapes. It gets the
// cube the pass gets (none while the Sky Light is out — the sky goes dark by not
// being bound), the per-channel gain, and the SH coefficients in WORLD axes.
//
// It REPLACES the hemisphere pair this function used to push (upstream's
// PhotonVoxelLighting::setAmbient, `ambientUpperHemi/LowerHemi` in the probe pass
// buffer, and the `vct_ambient_hemisphere` variant its epsilon existed to pin):
// the pair was a two-band pole approximation of the SH that every escape was
// filled with. Called before every PhotonVoxelLighting::update, and whenever the
// environment's cube, gain or coefficients change.
void OgreScene::applyVctEnvironment() {
    if (!mPhoton.voxelLighting()) return;
    applyCascadeEnvironment(mPhoton.voxelLighting());
    // EVERY CASCADE, not just the head (PHOTON_SPEC P0 rule 4): each cascade's
    // bounce job reads its own copy. Cascade 0 is mVctLighting and was just done.
    for (size_t i = 1; i < mPhoton.cascadeCount(); ++i)
        applyCascadeEnvironment(mPhoton.cascadeLighting(i));
}

void OgreScene::applyCascadeEnvironment(Ogre::PhotonVoxelLighting *lighting) {
    if (!lighting) return;
    // THE CLOUD LAYER'S SHADOW ON THE INJECTION (CLOUDS-2D-2), bound or cleared
    // on the shared job for THIS volume, beside its environment.
    bindCloudInjection(lighting);
    JAH_TRY {
        // The cube carries the Sky Light's gain itself: it is the capture of the sky as drawn (PHOTON-7 10-3 R5).
        lighting->setEnvironment(mReflectionTex, mLastAmbientSh);
    } JAH_CATCH(mError, );
}

OgreScene::RayEnvironment OgreScene::rayEnvironment() const {
    RayEnvironment env;
    if (mReflectionTex) {
        env.cube = mReflectionTex;   // the capture of the sky as drawn: its gain is in it (R5)
    } else {
        // The constant band IS the mean radiance in this basis (irradianceSH's
        // first term): what a direction-free environment answers.
        for (int i = 0; i < 3; ++i) env.colour[i] = std::max(0.0f, mLastAmbientSh[i]);
    }
    return env;
}

// THE ENVIRONMENT CHANGED UNDER THE VOXELS (PHOTON-ENV-1). The bounce injection
// reads it (an escaping bounce cone sees the sky), so a change is what a light
// write is to an injection: the serial every injection and every incremental
// settle trusts moves, the in-motion tick stops skipping cascades injected
// before it, and an owed settle restarts over the new environment. EVERY chain
// is owed a settle outright — nothing else would re-inject a still scene whose
// only change was its sky, and every chain's store holds the sky's direct term
// (the sky pass, CONTACT-OCCLUSION-1). And the
// irradiance field re-integrates: its probe rays read the environment where
// they escape, so its atlas holds the sky (progressively, over the converged
// data — the field never flashes).
void OgreScene::noteEnvironmentChanged() {
    ++mGiLightWriteSerial;
    applyVctEnvironment();
    // EVERY chain is owed a settle: the store holds the sky's direct term at every
    // bounce count (PhotonVoxelLighting::update's sky pass reads the environment where its
    // cones escape — CONTACT-OCCLUSION-1; with one bounce it used to hold the lamps
    // only, and a sky-lit surface re-emitted nothing).
    mPhoton.noteEnvironmentChanged();
}

void OgreScene::setAmbientSh(const float sh[27]) {
    // THE HOST'S CALL IS A MESSAGE (U3 stage 4a, decision 39), applied at the drain; JAH_HOST_CALL counts a direct one.
    if (hostRecordsOn()) {
        std::array<float, 27> c;
        std::copy(sh, sh + 27, c.begin());
        if (postScene([=](OgreScene &s) { s.setAmbientSh(c.data()); return true; })) return;
    }
    JAH_HOST_CALL("Scene::setAmbientSh");
    mSkyAmbientOwned = false;   // the host lights this scene itself
    applyAmbientSh(sh, GiStaleReason::Ambient);
}

void OgreScene::applyAmbientSh(const float sh[27], GiStaleReason why) {
    // THE PROBE CACHE'S AMBIENT INPUT (ENGINE_CACHE_POLICY_SPEC P7): a probe
    // capture is lit by it. Compared by value, because the host re-pushes the
    // ambient every time a page takes the screen back and that must cost no
    // re-capture. (setAmbient funnels through here, so both are covered.)
    // GUARDED AT THE SOURCE (PHOTON-FIELD-ROTATE-1, F5): a non-finite coefficient,
    // or a negative constant band (the mean radiance - the higher bands are signed
    // by nature), is refused with one log line and the previous SH kept: every probe
    // ray's escape reads these, and the field's mean would carry a bad value.
    for (int i = 0; i < 27; ++i) {
        if (!std::isfinite(sh[i]) || (i < 3 && sh[i] < 0.0f)) {
            Ogre::LogManager::getSingleton().logMessage(
                "Jahshaka GI: an ambient SH with a non-finite or negative-mean coefficient (" +
                std::to_string(i) + " = " + std::to_string(sh[i]) +
                ") was refused; the previous SH stands");
            return;
        }
    }
    if (!mAmbientShKnown || std::memcmp(sh, mLastAmbientSh, sizeof mLastAmbientSh) != 0) {
        std::memcpy(mLastAmbientSh, sh, sizeof mLastAmbientSh);
        mAmbientShKnown = true;
        staleProbeGrid(why);                             // a no-op before a grid exists
        // ...and the bounce injection reads the environment (PHOTON-ENV-1).
        noteEnvironmentChanged();
        // (The irradiance field owes nothing here: a VOXEL-fed probe cone-traces
        // the volume live, so the new ambient reaches it on its next integration
        // without a re-arm. The re-arm that used to stand here existed for the
        // RASTERISED probe source, whose probes RENDER the scene and therefore
        // baked the old ambient into their captured faces; that source was
        // deleted 2026-09-17, lane FIELD-RASTER-CRUD.)
    }
    JAH_TRY {
        // HlmsPbs does NOT evaluate the SH basis on the world normal. It uses
        //     wsNormal = mul( passBuf.invViewMatCubemap, normal ); wsNormal.x = -wsNormal.x;
        // (AmbientLighting_piece_ps.any) — the left-handed cubemap frame with X
        // flipped on top, which works out to the world frame rotated 180 degrees
        // about Y: (x, y, z) -> (-x, y, -z). Under that rotation the basis terms
        // {1, y, z, x, xy, yz, 3z^2-1, zx, x^2-y^2} pick up the signs below, so
        // the coefficients a caller gives in WORLD axes are multiplied by them to
        // land where the caller meant. VERIFIED by ambient_sh_lights_world_axes
        // (tests/engine): each band lights the face of a cube it names.
        static const float kAxisSign[9] = { 1, 1, -1, -1, -1, -1, 1, 1, 1 };
        Ogre::Vector3 coeffs[9];
        for (int i = 0; i < 9; ++i)
            coeffs[i] = Ogre::Vector3(sh[i * 3 + 0], sh[i * 3 + 1], sh[i * 3 + 2]) * kAxisSign[i];
        mSceneMgr->setSphericalHarmonics(coeffs);
        // The two-colour ambient is what a non-SH Hlms would read; keep it at
        // the SH constant band so nothing reads stale colours. Its envmapScale
        // (ambientUpperHemi.w) is 1: the cube holds the sky's gain itself
        // (setEnvironmentLight), and at exactly 1 HlmsPbs sets no envmap_scale.
        //
        // envFeatures = 0, NOT the 0xffffffff default: that default turns on
        // EnvFeatures_DiffuseGiFromReflectionProbe, which adds the reflection
        // cubemap's roughest mip to envColourD as an approximate diffuse GI. We
        // now have the real thing in SH, and the reflection cube is a genuine
        // GGX convolution rather than the face-local box mips it used to be — so
        // leaving the flag on both DOUBLE-COUNTS the ambient and undoes the
        // hemisphere split (a sky lit only below its horizon was lighting
        // upward-facing surfaces at 0.69 instead of 0.04). Ogre's own doc says
        // exactly this: "do not set this flag ... because the diffuse GI is
        // already gathered from another source of information".
        const Ogre::ColourValue flat(sh[0], sh[1], sh[2], 1.0f);
        mSceneMgr->setAmbientLight(flat, flat, Ogre::Vector3::UNIT_Y, 1.0f, 0u);
    } JAH_CATCH(mError, );
}

// THE SKY LIGHT IS ONE GAIN ON THE SKY ITSELF (PHOTON-7 10-3 R5, the lead's ruling (B)): the sky EMITS WHAT IT
// SHOWS. The gain - the Sky Light's tint x intensity, 1 with no node - scales the sky where its picture is formed
// (applySkyGain: Ogre's sky material, the atmosphere's radiance, the cloud sheet's sun term; the sun disc is a light
// and is not in it), and the environment is the capture of that picture: its SH, its convolved cube and every
// escape that reads them hold sky x gain by construction. A gain change is a sky change: one recapture. Nothing
// downstream scales anything - the separate emission plumbing this replaces (the gain on the SH in
// applySkyAmbient, HlmsPbs' envmap_scale, the listener's per-pass cube gain, the bounce's, the field's, the cards'
// and the ray jobs' cube gains, the unbind at zero) is deleted, and with it the two places that plumbing could not
// follow: a tint on HlmsPbs' own env sample (a scalar there) and a pass with an authored reflection map (where the
// scale had to stay 1). An authored map is the material's own environment and was never scaled; the sky's cube now
// needs no scale to be right beside it.
void OgreScene::setEnvironmentLight(const Colour &gain) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    if (postScene([=](OgreScene &s) { s.setEnvironmentLight(gain); return true; })) return;
    // GUARDED AT THE SOURCE (PHOTON-FIELD-ROTATE-1, F5): a non-finite gain would reach every escape through the
    // capture. Refused, the previous gain kept, one log line. A negative channel is clamped to 0.
    if (!std::isfinite(gain.r) || !std::isfinite(gain.g) || !std::isfinite(gain.b)) {
        Ogre::LogManager::getSingleton().logMessage(
            "Jahshaka GI: a non-finite environment-light gain was refused; the previous gain stands");
        return;
    }
    const Colour c(std::max(gain.r, 0.0f), std::max(gain.g, 0.0f), std::max(gain.b, 0.0f), 1.0f);
    // THE ENGINE FORMS THE AMBIENT (PHOTON-SKY-TRANSIENT-1): this push hands it to the engine and re-asserts it
    // even when the gain did not move (a host's first push, a page return).
    mSkyAmbientOwned = true;
    if (c.r == mSkyGain.r && c.g == mSkyGain.g && c.b == mSkyGain.b) {
        applySkyAmbient(GiStaleReason::Ambient);
        return;
    }
    mSkyGain = c;
    noteRasterChange();   // (REDS-C8 ruling 17'' (b): the drawn sky's gain, before the capture lands)
    applySkyGain();
    // ...and the environment follows the picture: a recapture (the cloud sheet's clear sky too - its ambient is
    // that sky's light). The previous set stays bound until the new one lands (landEnvironmentIfComplete).
    if (mSkyDesc.mode != SkyMode::NoSky || mEnvDesc.source == EnvironmentSource::Cubemap) {
        mCloudClearPending = true;
        requestSkyCapture();
    }
    applySkyAmbient(GiStaleReason::Ambient);
}

// THE SKY'S PASS-LEVEL SLOT (lane SKY-FALLBACK-1): the one place every edge that can move the sky's environment
// passes through - a sky rebuild and a PCC transition reach it via applyReflectionToAllImpl. The listener holds the
// cube for the passes where the env-probe slot is the probe array's (FogHlmsListener::SkyEnvState).
void OgreScene::refreshSkyEnv() {
    FogHlmsListener::SkyEnvState sky;
    if (mReflectionTex) {
        sky.cube = mReflectionTex;
        sky.numMipmaps = float(mReflectionTex->getNumMipmaps());
    }
    FogHlmsListener::setSkyEnv(mSceneMgr, sky);
    // ...and the same cube to every cascade's bounce (the cube's identity is what changes on this funnel's edges;
    // its contents move with the SH, which notes the change itself).
    if (sky.cube != mEnvCubeSeen) {
        mEnvCubeSeen = sky.cube;
        noteEnvironmentChanged();
    }
}

bool OgreScene::removeNode(NodeId id) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    if (postScene([=](OgreScene &s) { return s.removeNode(id); })) return true;
    auto it = mNodes.find(id);
    if (it == mNodes.end()) return false;
    JAH_TRY {
        const bool hadDecal = it->second.decal != nullptr;
        // The reverse index, by the id recorded at track() time — an adopted
        // node may already be gone, so it cannot be asked for its id now. Only
        // if it still points HERE: a re-adoption of the same Ogre node owns it.
        if (mNodeByOgreId.get(it->second.ogreId) == &it->second) mNodeByOgreId.set(it->second.ogreId, nullptr);
        forgetInterpolationPointers();   // before the erase: the stale pointers become ids while their nodes live
        releaseNode(it->first, it->second);
        forgetNamed(it->second);         // the one name list holds records: a dying one leaves it (after the release,
                                         // which may name it again) — no consumer owes a full pass for a death
        uncountNode(it->second);
        if (mNodeById.get(it->first) == &it->second) mNodeById.set(it->first, nullptr);
        // A REMOVED NODE LEAVES THE THREE VR LISTS (SCRIPT-IN-ENGINE-1 2e e1, the audit's lower list): the session
        // places every listed node every VR frame (OgreVrSession.cpp placeProxies / the ray / placeHandBones) and
        // skips a 0; a dead id left there would be a node setter's refusal - the frame's error - every VR frame.
        for (NodeId &v : mVrProxyNode) if (v == id) v = 0;
        for (NodeId &v : mVrRayNode) if (v == id) v = 0;
        for (auto &hand : mVrHandBoneNode)
            for (NodeId &v : hand) if (v == id) v = 0;
        mNodes.erase(it);
        // The last decal leaving must clear the SceneManager's atlas bindings,
        // which is what drops the decal code back out of every PBS shader.
        if (hadDecal) refreshDecalBindings();
        return true;
    } JAH_CATCH(mError, false);
}

// ---- Hierarchy and transforms ----
NodeId OgreScene::createNode(NodeId parent, NodeId id) {
    if (hostPosts()) {   // THE HOST'S CREATE (U3 4a): an id it reserves, the create a message
        const NodeId nid = id ? id : reserveNodeId();
        postScene([=](OgreScene &s) { return s.createNode(parent, nid) != 0; });
        return nid;
    }
    JAH_TRY {
        if (id && mNodes.count(id)) { mError = "createNode: the id is already a node of this scene"; return 0; }
        Node *prec = parent ? record(parent) : nullptr;          // one lookup (F9)
        Ogre::SceneNode *p = prec ? prec->node : nullptr;
        if (parent && !p) { mError = "createNode: unknown parent"; return 0; }
        if (!p) p = mSceneMgr->getRootSceneNode(Ogre::SCENE_DYNAMIC);
        // AN ENGINE-OWNED CHILD OF A REGISTERED NODE: the one case
        // applyShownSubtree still has to descend into (a gizmo slot, a
        // selection wire, a bone-overlay bone), recorded so that walk does not
        // have to ask the registry about every child to find out.
        if (prec) ++prec->ownedChildren;
        Node rec; rec.node = p->createChildSceneNode(Ogre::SCENE_DYNAMIC);
        if (!id) ++mChangeStats.engineAssignedIds;
        return track(rec, id ? id : reserveNodeId());   // the one process-wide id space (U3 stage 3, F6)
    } JAH_CATCH(mError, 0);
}

NodeId OgreScene::createDocumentNode(NodeId id, NodeId parent) {
    if (postScene([=](OgreScene &s) { return s.createDocumentNode(id, parent) != 0; })) return id;   // U3 4a: a message
    JAH_HOST_CALL("Scene::createDocumentNode");
    JAH_TRY {
        // THE DOCUMENT'S OWN ID (U3 stage 3, F6): the record names the node by it, before and after it exists here.
        if (!id) { mError = "createDocumentNode: no id (the document reserves one: reserveNodeId)"; return 0; }
        if (mNodes.count(id)) { mError = "createDocumentNode: the id is already a node of this scene"; return 0; }
        Node *prec = parent ? record(parent) : nullptr;
        Ogre::SceneNode *p = prec ? prec->node : nullptr;
        if (parent && !p) { mError = "createDocumentNode: unknown parent"; return 0; }
        if (!p) p = mSceneMgr->getRootSceneNode(Ogre::SCENE_DYNAMIC);
        // NOT counted in `ownedChildren`: a document child is pushed by its host, parent-first (applyShownSubtree).
        Node rec;
        rec.node = p->createChildSceneNode(Ogre::SCENE_DYNAMIC);
        rec.document = true;
        return track(rec, id);
    } JAH_CATCH(mError, 0);
}

namespace {
/// ONE NODE INTO A MEMORY-MANAGER CLASS, its attachments first and without SceneNode::setStatic's half-way failure
/// (that one migrates the node FIRST and throws when an attachment refuses). MovableObject::setStatic REPORTS a
/// refusal (lights and PFX2 systems have no static twin) and drags the node along; a refusal rolls the attachments
/// back and leaves the node where it was. Returns whether the node is in `value` afterwards.
bool switchNodeClass(Ogre::SceneNode *n, bool value) {
    // No early return on the NODE's class: Ogre's Node::setParent migrates a reparented node's whole subtree into the
    // new parent's memory manager (OgreNode.cpp setParent / parentDepthLevelChanged) and leaves the attachments where
    // they were, so a node can already be in `value` with its attachments still in the other class.
    std::vector<Ogre::MovableObject *> switched;
    switched.reserve(n->numAttachedObjects());
    for (size_t i = 0; i < n->numAttachedObjects(); ++i) {
        Ogre::MovableObject *obj = n->getAttachedObject(i);
        if (obj->isStatic() == value) continue;
        if (!obj->setStatic(value)) {
            for (Ogre::MovableObject *done : switched) done->setStatic(!value);
            if (n->isStatic() == value) n->Ogre::Node::setStatic(!value);   // Ogre's migration undone: rule 3
            return false;
        }
        switched.push_back(obj);
    }
    const bool changed = !switched.empty() || n->isStatic() != value;
    n->Ogre::Node::setStatic(value);   // the attachments are already where they belong
    if (value && changed && n->getCreator()) n->getCreator()->notifyStaticDirty(n);
    return true;
}

/// A rotation INTO Ogre bit for bit: Ogre::Node::setOrientation re-normalises unconditionally (OgreNode.cpp:572),
/// and float normalisation is not idempotent — the document's value (already unit, or normalised once by
/// iris::graph's own rule) must land exactly or the engine drifts a normalisation step from the store per write.
void setOrientationExact(Ogre::Node *o, const Ogre::Quaternion &q) {
    if (std::fabs(q.Norm() - 1.0f) > 1e-5f) { o->setOrientation(q); return; }
    Ogre::Transform &t = o->_getTransform();
    t.mOrientation->setFromQuaternion(q, t.mIndex);
    o->setPosition(o->getPosition());   // raises CACHED_TRANSFORM_OUT_OF_DATE (protected) without moving it
}
}   // namespace

void OgreScene::enforceGraphClass(Node &rec) {
    Ogre::SceneNode *sn = rec.node;
    if (!sn) return;
    const bool want = rec.docStatic && !rec.boneTag;   // a rider rides a dynamic tag
    if (sn->isStatic() != want && !switchNodeClass(sn, want)) return;   // refused: stays where it was (rule 3)
    // THE HELPER NODES RIDE THEIR OWNER (a light's -Y adapter, a decal box, a wire): every child that is not a
    // document node follows, recursively; a document child is told its own class by its own record.
    std::vector<Ogre::SceneNode *> stack;
    for (size_t i = 0; i < sn->numChildren(); ++i) stack.push_back(static_cast<Ogre::SceneNode *>(sn->getChild(i)));
    while (!stack.empty()) {
        Ogre::SceneNode *c = stack.back();
        stack.pop_back();
        const Node *crec = registryNode(c);
        if (crec && crec->document) continue;
        if (!switchNodeClass(c, want)) continue;   // a lamp's adapter stays dynamic under a static owner (valid)
        for (size_t i = 0; i < c->numChildren(); ++i) stack.push_back(static_cast<Ogre::SceneNode *>(c->getChild(i)));
    }
}

// A REPARENT RE-ASSERTS THE WHOLE SUBTREE: Ogre's Node::setParent migrated every descendant into the new parent's
// memory manager, document children included, and no record of theirs is owed (their own class did not change) — so
// each document descendant is told its own class again, parent before child (a static child is never left under a
// dynamic parent, a static group moved to the root keeps its children static), each one's helpers following it.
void OgreScene::enforceSubtreeClass(Node &top) {
    enforceGraphClass(top);
    std::vector<Ogre::SceneNode *> stack;
    auto pushChildren = [&stack](Ogre::SceneNode *n) {
        for (size_t i = n->numChildren(); i-- > 0;) stack.push_back(static_cast<Ogre::SceneNode *>(n->getChild(i)));
    };
    pushChildren(top.node);
    while (!stack.empty()) {
        Ogre::SceneNode *c = stack.back();
        stack.pop_back();
        if (Node *crec = registryNode(c); crec && crec->document) enforceGraphClass(*crec);
        pushChildren(c);
    }
}

// THE EXTRACT'S APPLY (ENGINE-UPGRADE-U2). The document's mirror sends, per node it wrote, the node's LOCAL TRS and —
// when they changed — its parent and its graph class; this engine composes its own hierarchy from them (a moved 10k
// subtree root is one record). In order: a parent before a class (Ogre gives a reparented node its new parent's
// memory manager, so the class is re-asserted after), a class before the transform (a static node handed a transform
// is static-dirtied: Ogre's own path for "this static node moved", one static pass at its depth). Called from the
// drain BEFORE applyChangeSet, which then names the moved subtrees to the scans with every pose already in place.
unsigned OgreScene::applyNodeRecords(const std::vector<NodeRecord> &records, unsigned long long stepSerial) {
    // ONE RECORD, ONE TRY: the journal has advanced and the latches say pushed, so a throw on one record must never
    // drop the frame's later records for good — the failure is reported (mError) and the next record applies.
    unsigned applied = 0;
    for (const NodeRecord &r : records)
        if (applyNodeRecord(r, stepSerial)) ++applied;
    return applied;
}

Ogre::Aabb OgreScene::subtreeItemBox(Ogre::SceneNode *sn) const {
    Ogre::Aabb box = Ogre::Aabb::BOX_NULL;
    if (!sn) return box;
    for (size_t i = 0; i < sn->numAttachedObjects(); ++i) {
        Ogre::MovableObject *o = sn->getAttachedObject(i);
        if (o && dynamic_cast<Ogre::Item *>(o)) box.merge(o->getWorldAabbUpdated());
    }
    for (size_t i = 0; i < sn->numChildren(); ++i)
        if (Ogre::SceneNode *c = dynamic_cast<Ogre::SceneNode *>(sn->getChild(i))) box.merge(subtreeItemBox(c));
    return box;
}

bool OgreScene::applyNodeRecord(const NodeRecord &r, unsigned long long stepSerial) {
    JAH_TRY {
        Node *rec = record(r.id);
        if (!rec || !rec->node || !rec->document) return false;   // released before its frame
        Ogre::SceneNode *sn = rec->node;
        bool classOwed = false, reparented = false;
        // A RIDER keeps its bone: its document place moved, its engine parent is the tag until the host takes
        // it off (detachFromBone names the parent then).
        if ((r.fields & NodeRecord::Parent) && !rec->boneTag) {
            Node *prec = r.parent ? record(r.parent) : nullptr;
            Ogre::SceneNode *p = (prec && prec->node) ? prec->node : mSceneMgr->getRootSceneNode(Ogre::SCENE_DYNAMIC);
            if (sn->getParent() != p) {
                if (sn->getParent()) sn->getParent()->removeChild(sn);
                p->addChild(sn);
                // A move under a hidden parent hides the subtree, a move out from under one shows it again.
                bool giChanged = false;
                applyShownSubtree(sn, inheritedShown(sn), giChanged);
                if (giChanged) invalidateGiCachesListed(subtreeItemBox(sn));   // (stage 3's read F3: the subtree's box)
                classOwed = reparented = true;
                // A STATIC node that keeps its class under its new parent moved all the same (its local is kept,
                // its parent changed): one static dirty re-derives it and its subtree.
                if (sn->isStatic()) mSceneMgr->notifyStaticDirty(sn);
            }
        }
        if (r.fields & NodeRecord::Static) { rec->docStatic = r.isStatic; classOwed = true; }
        if (reparented) enforceSubtreeClass(*rec);
        else if (classOwed || sn->isStatic() != (rec->docStatic && !rec->boneTag)) enforceGraphClass(*rec);
        if (r.fields & NodeRecord::Trs) {
            // THE TWO GRID STATES (ENGINE-UPGRADE-U3 stage 1): the previous record's local becomes `prev`, this one
            // `cur`, stamped with the document step it was built at. CUR IS WHAT IS DRAWN until stage 5 interpolates
            // prev -> cur on a free-running frame; a lockstep frame (every test) always draws cur exactly.
            // A second record of the SAME step (two submits merged) moves cur only: prev stays the last step's.
            if (rec->stepSerial != stepSerial || !rec->hasCur) rec->prevLocal = rec->hasCur ? rec->curLocal : Node::LocalTrs();
            const bool first = !rec->hasCur;
            rec->curLocal.position = toOgre(r.position);
            rec->curLocal.rotation = Ogre::Quaternion(r.rotation.w, r.rotation.x, r.rotation.y, r.rotation.z);
            rec->curLocal.scale = toOgre(r.scale);
            rec->stepSerial = stepSerial;
            rec->hasCur = true;
            if (first) rec->prevLocal = rec->curLocal;   // a node's first record has no motion to show
            noteInterpolated(*rec, r.id, stepSerial);     // the two grid states the free frames draw between (stage 5)
            // A FREE FRAME'S DRAIN LEAVES THE WRITE TO THE INTERPOLATION (worth-a-look 4): one write per node per
            // frame, made right after the records (OgreEngine::applySceneStream). Everywhere else cur, at once.
            if (!(mEngine && mEngine->mDeferNodeWrites)) {
                sn->setPosition(rec->curLocal.position);
                setOrientationExact(sn, rec->curLocal.rotation);
                sn->setScale(rec->curLocal.scale);
                rec->drawnCur = true;
                if (sn->isStatic()) mSceneMgr->notifyStaticDirty(sn);
            } else {
                rec->drawnCur = false;   // owed: the interpolation writes it this frame
            }
        }
        return true;
    } JAH_CATCH(mError, false);
}

// ---- THE SCENE'S CLOCK (ONE-FRAME-1 stage 1; SceneClock.h is the law) -----------------------------------------------------
void OgreScene::beginFrameClock(bool drawn) {
    mClock.beginFrame(drawn);
    // THE PARTICLES' TIME, per scene manager (fork ParticleSystemManager2::setTimeSinceLast): this scene's consumed steps x
    // its particle time scale, whatever Ogre's process-wide frame delay says — the one place the scale is applied.
    if (mSceneMgr)
        if (Ogre::ParticleSystemManager2 *pm = mSceneMgr->getParticleSystemManager2())
            pm->setTimeSinceLast(Ogre::Real(mClock.particleDt));
}

void OgreScene::endFrameParticleTime() {
    if (mSceneMgr)
        if (Ogre::ParticleSystemManager2 *pm = mSceneMgr->getParticleSystemManager2())
            pm->setTimeSinceLast(Ogre::Real(0));
}

// ---- THE TWO GRID STATES, INTERPOLATED (ENGINE-UPGRADE-U3 stage 5) -----------------------------------------------------
void OgreScene::noteInterpolated(Node &rec, NodeId id, unsigned long long step) {
    if (step != mInterpStep) {
        // THE STEP MOVES ON: the last step's nodes are owed cur where this step does not record them again — put back
        // once by the next interpolate, never by a restore before the apply (worth-a-look 4: one write per node). By
        // pointer while no removal has touched the map since they were noted, by id otherwise.
        if (mInterpRecsValid) mInterpStaleRecs.insert(mInterpStaleRecs.end(), mInterpRecs.begin(), mInterpRecs.end());
        else mInterpStale.insert(mInterpStale.end(), mInterpNodes.begin(), mInterpNodes.end());
        mInterpNodes.clear();
        mInterpRecs.clear();
        mInterpRecsValid = true;   // the new step's list is resolved as it is noted
        mInterpStep = step;
    }
    if (rec.interpStep != step) {   // each node once a step (two merged records, one entry)
        rec.interpStep = step;
        mInterpNodes.push_back(id);
        if (mInterpRecsValid) mInterpRecs.push_back(&rec);   // THE NODE RESOLVED AT ITS NOTE (worth-a-look 4)
    }
}

/// A REMOVAL (removeNode / the scene's clear) makes the noted pointers unsafe: the stale ones go back to ids while the
/// node they name is still alive, the newest step's list re-resolves by id at the next interpolate.
void OgreScene::forgetInterpolationPointers() {
    for (Node *rec : mInterpStaleRecs) mInterpStale.push_back(rec->selfId);
    mInterpStaleRecs.clear();
    mInterpRecsValid = false;
}

namespace {
/// THE APPLY AS OGRE'S UNIFORM SCALABLE TASK (Tutorial06's parallel lerp): share `threadId` on worker `threadId`.
template <class Share>
class InterpolateTask final : public Ogre::UniformScalableTask {
public:
    explicit InterpolateTask(Share &share) : mShare(share) {}
    void execute(size_t threadId, size_t) override { mShare(threadId); }
private:
    Share &mShare;
};
/// Below this many nodes the apply stays on the frame's thread (a barrier round trip costs more).
constexpr size_t kParallelInterpNodes = 256u;
}   // namespace

void OgreScene::interpolate(float alpha) {
    alpha = alpha < 0.0f ? 0.0f : (alpha > 1.0f ? 1.0f : alpha);
    if (mInterpNodes.empty() && mInterpStale.empty() && mInterpStaleRecs.empty()) { mInterpDrawnAlpha = alpha; return; }
    const auto t0 = std::chrono::steady_clock::now();
    // THE NODES, resolved at their notes; by id only after a removal (forgetInterpolationPointers), serially.
    if (!mInterpRecsValid) {
        mInterpRecs.clear();
        for (NodeId id : mInterpNodes) {
            Node *rec = record(id);
            if (rec && rec->node && rec->document && rec->hasCur) mInterpRecs.push_back(rec);
        }
        mInterpRecsValid = true;
    }
    // WHAT THIS FRAME WRITES, each node once: the newest step's at `alpha` (at 1, only those not already on cur) and
    // the step before's that were not recorded again, back on cur.
    mInterpWrite.clear();
    for (Node *rec : mInterpStaleRecs)
        if (rec->node && rec->document && rec->hasCur && rec->interpStep != mInterpStep && !rec->drawnCur)
            mInterpWrite.push_back({ rec, 1.0f });
    mInterpStaleRecs.clear();
    for (NodeId id : mInterpStale) {
        Node *rec = record(id);
        if (rec && rec->node && rec->document && rec->hasCur && rec->interpStep != mInterpStep && !rec->drawnCur)
            mInterpWrite.push_back({ rec, 1.0f });
    }
    mInterpStale.clear();
    for (Node *rec : mInterpRecs)
        if (alpha < 1.0f || !rec->drawnCur) mInterpWrite.push_back({ rec, alpha });
    const size_t n = mInterpWrite.size();
    if (n == 0u) { mInterpDrawnAlpha = alpha; return; }
    const auto apply = [this](size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i) {
            Node *rec = mInterpWrite[i].rec;
            const float a = mInterpWrite[i].alpha;
            Ogre::SceneNode *sn = rec->node;
            if (a >= 1.0f) {
                sn->setPosition(rec->curLocal.position);
                setOrientationExact(sn, rec->curLocal.rotation);
                sn->setScale(rec->curLocal.scale);
            } else {
                // lerp + nlerp (Tutorial06 GraphicsSystem.cpp's rule), the shortest path.
                sn->setPosition(rec->prevLocal.position + (rec->curLocal.position - rec->prevLocal.position) * a);
                sn->setOrientation(Ogre::Quaternion::nlerp(a, rec->prevLocal.rotation, rec->curLocal.rotation, true));
                sn->setScale(rec->prevLocal.scale + (rec->curLocal.scale - rec->prevLocal.scale) * a);
            }
            rec->drawnCur = a >= 1.0f;
        }
    };
    const size_t workers = mSceneMgr ? mSceneMgr->getNumWorkerThreads() : 0u;
    const bool serial = mEngine && mEngine->armRegistry().on(ArmId::InterpSerial);
    const size_t shares = (!serial && n >= kParallelInterpNodes && workers >= 1u) ? workers + 1u : 1u;
    if (shares == 1u) {
        apply(0, n);
    } else {
        const auto share = [&](size_t s) { apply(n * s / shares, n * (s + 1) / shares); };
        InterpolateTask<decltype(share)> task(share);
        // THE WAIT BY SCOPE (BUGS-1 item 11; walkGpuScene's pattern, OgreGpuScene.cpp): the workers run a task on THIS
        // stack, so a throw from the frame's own share must still wait for them before the task and its captures go -
        // a bare wait after share() was skipped by the throw. The barrier is declared after the task, so it is
        // destroyed (it waits) first.
        struct Barrier {
            Ogre::SceneManager *sm = nullptr;
            ~Barrier() { sm->waitForPendingUserScalableTask(); }
        } barrier{ mSceneMgr };
        mSceneMgr->executeUserScalableTask(&task, false);
        share(shares - 1u);
    }
    const auto t1 = std::chrono::steady_clock::now();
    // EVERY POSE WRITTEN IS NAMED (decision 56): the GPU-scene table and the GI / shadow scan boxes follow the raster,
    // through the drain's own door; a lamp under a written node is compared with its pose key there.
    // The written nodes are known records, each once: named directly; only what hangs under them (children, riders)
    // takes the door's general walk.
    // Each written node is a moved subtree ROOT (U4 stage 3): its subtree's GI boxes fold into one box.
    bool lampMoved = false;
    beginNamingPass();
    for (const InterpWrite &w : mInterpWrite) {
        if (w.rec->node->isStatic()) mSceneMgr->notifyStaticDirty(w.rec->node);
        mInterpStack.clear();
        mInterpStack.push_back(w.rec->node);
        if (nameMovedSubtrees(mInterpStack, openGiRoot())) lampMoved = true;
    }
    if (lampMoved) ++mGiLightWriteSerial;
    mInterpDrawnAlpha = alpha;
    const auto t2 = std::chrono::steady_clock::now();
    mInterpMicros = std::chrono::duration<double, std::micro>(t1 - t0).count();
    mInterpNameMicros = std::chrono::duration<double, std::micro>(t2 - t1).count();
    mInterpNodesLast = unsigned(n);
}

void OgreScene::publishFrame(unsigned long long frame, unsigned long long serial) {
    PublishedFrame &back = mPublished.back();
    back.frame = frame;
    back.serial = serial;
    back.stepSerial = mClock.newest;   // the scene's clock as the frame left it (ONE-FRAME-1)
    back.sceneSeconds = sceneSeconds();
    back.frameSceneSeconds = mClock.dt;
    back.gi = giStatus();
    // THE SETTLE (USAGE-STATS-1 stage 3): stamp A, the start, moves to this frame when it broke the rest (a view's
    // gather restart or moved frame, the field's write: noteGiRestBroken) or the rest's true -> false edge; stamp B,
    // on the false -> true edge, banks the frames from the start. Per scene, folded over every view.
    const bool atRest = back.gi.giAtRest;
    if (mGiRestBroken || (!atRest && mGiAtRestLast)) mGiSettleStart = frame;
    mGiRestBroken = false;
    if (atRest && !mGiAtRestLast) {
        mGiSettleLast = frame - mGiSettleStart;
        ++mGiSettles;
        mGiSettleTotal += mGiSettleLast;
        mGiSettleMax = std::max(mGiSettleMax, mGiSettleLast);
    }
    mGiAtRestLast = atRest;
    back.gi.settles = mGiSettles;
    back.gi.settleFramesLast = mGiSettleLast;
    back.gi.settleFramesTotal = mGiSettleTotal;
    back.gi.settleFramesMax = mGiSettleMax;
    back.atmosphere = publishedAtmosphere();
    back.giApplied = mFrameApplied.gi;
    // THE SCENE'S STATUS (ENGINE-UPGRADE-U3 stage 2): each the getter's own answer, read once here at the close.
    back.heightFog = heightFogStatus();
    back.skyAmbientShValid = skyAmbientSh(back.skyAmbientSh);
    back.environmentPending = environmentPending();
    back.skyShDeferredReads = mSkyShDeferredReads;
    back.iblConvolutionDeferrals = mIblDeferrals;
    back.completeness = mCompleteness;   // (noteFrameCompleteness, below)
    back.cloudClearDeferredReads = mCloudClearDeferredReads;
    back.clouds = cloudStatus();
    back.atmosphereStatus = atmosphereStatus();
    back.rayQuery = rayQueryStatus();
    back.sunContact = sunContactStatus();
    back.areaVis = areaVisStatus();
    back.activePlanarReflectors = activePlanarReflectors();
    back.mobility = mMobilityCounts;
    back.rigs = mRigCounts;
    // THE COUNTERS (U3 stage 2b): what the deleted getters returned, each read once here.
    back.changes = changeStats();
    back.particleDefinitionsCreated = particleDefinitionsCreated();
    back.lightWriteSerial = lightWriteSerial();
    back.decalAtlasCapacity = decalAtlasCapacity(DecalMap::Diffuse);
    for (int k = 0; k < 3; ++k) back.decalAtlasUsed[k] = decalAtlasUsed(static_cast<DecalMap>(k));
    back.gpuScene = gpuSceneStatus();
    back.cullTwins = cullTwinCount();
    back.cullTwinCandidates = cullTwinCandidateCount();
    back.particles.clear();
    for (NodeId id : mParticleNodeIds) back.particles.push_back({id, size_t(particleCount(id))});
    back.streamedBones.clear();
    for (const auto &kv : mStreamedByNode) back.streamedBones.push_back({kv.first, kv.second});
    // THE FACTS (U3 stage 3): the same block every frame until a mutation site says a fact moved.
    if (mFactsDirty || !mFacts || mFacts->reflectorArms != mPlanarArms) rebuildFacts();
    back.facts = mFacts;
    // THE WINDOW IS FRAMES (decision 34): what the drains of the last kCompletionFrames frames answered.
    while (!mCompletions.empty() && mCompletions.front().frame + PublishedFrame::kCompletionFrames <= frame) {
        mCompletions.pop_front();
        mCompletionsDirty = true;
    }
    mCompletionFrame = frame + 1;   // the next drain's answers belong to the next published frame
    if (mCompletionsDirty || !mCompletionsPublished) {
        mCompletionsPublished = std::make_shared<std::vector<PublishedFrame::Completion>>(mCompletions.begin(),
                                                                                          mCompletions.end());
        mCompletionsDirty = false;
    }
    back.completions = mCompletionsPublished;
    back.atomViewPaintable = atomViewPaintable();
    back.atomHidden = PublishedFrame::AtomHidden();
    back.atomHidden.valid = atomHiddenReading(mEngine ? mEngine->viewsOf(this) : std::vector<OgreView *>(),
                                              back.atomHidden.drawn, back.atomHidden.hidden);
    for (int v = 0; v < kPhotonViewCount; ++v)
        back.photonViewRefusals[v] = v == 0 ? std::string() : photonViewRefusal(static_cast<PhotonView>(v));
    // THE RIGS A HOST SUBSCRIBED (publishBonePoses): a rig whose NODE is gone is dropped from the list; a node whose
    // Item has no skeleton right now (the engine re-creates Items: a share dropped, a mesh re-attached) KEEPS its
    // subscription and publishes nothing until the skeleton is back — the host subscribes once, at its attach.
    back.bonePoses.clear();
    for (size_t i = 0; i < mPublishedRigs.size();) {
        const NodeId id = mPublishedRigs[i];
        if (!record(id)) { mPublishedRigs.erase(mPublishedRigs.begin() + std::ptrdiff_t(i)); continue; }
        Ogre::SkeletonInstance *skel = skeletonOf(id);
        if (!skel) { ++i; continue; }
        PublishedFrame::RigPoses rp;
        rp.node = id;
        rp.poses.resize(skel->getNumBones());
        if (bonePoses(id, rp.poses.data(), rp.poses.size())) back.bonePoses.push_back(std::move(rp));
        ++i;
    }
    // THE NAMED NODES (the VR proxies and rays the host named), as drawn.
    back.nodePoses.clear();
    const NodeId named[4] = { mVrProxyNode[0], mVrProxyNode[1], mVrRayNode[0], mVrRayNode[1] };
    for (NodeId id : named) {
        if (!id) continue;
        PublishedFrame::NodePose np;
        np.node = id;
        if (nodeWorldPoseDrawn(id, np.position, np.rotation)) back.nodePoses.push_back(np);
    }
    back.riderTags.clear();
    for (NodeId id : mBoneRiderIds) {
        const Node *rec = record(id);
        if (!rec || !rec->node || !rec->boneTag) continue;
        const Ogre::TagPoint *tag = rec->boneTag;
        PublishedFrame::RiderTag t;
        t.rider = id;
        t.owner = rec->boneOwner;
        t.bone = rec->boneName;
        const Ogre::Vector3 p = tag->_getDerivedPosition(), sc = tag->_getDerivedScale();
        const Ogre::Quaternion q = tag->_getDerivedOrientation();
        t.position = Vec3(p.x, p.y, p.z);
        t.rotation = Quat(q.x, q.y, q.z, q.w);
        t.scale = Vec3(sc.x, sc.y, sc.z);
        back.riderTags.push_back(t);
    }
    std::sort(back.riderTags.begin(), back.riderTags.end(),   // the lookups are binary searches (decision 36)
              [](const PublishedFrame::RiderTag &a, const PublishedFrame::RiderTag &b) { return a.rider < b.rider; });
    // ...committed with the engine's half, the frame's whole set under one lock (RenderThread::publish).
}

bool OgreScene::setNodeParent(NodeId id, NodeId parent) {
    if (postScene([=](OgreScene &s) { return s.setNodeParent(id, parent); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setNodeParent");
    JAH_TRY {
        Node *rec = record(id);                                  // one lookup each (F9)
        Ogre::SceneNode *n = rec ? rec->node : nullptr;
        if (!n) { mError = "setNodeParent: unknown node"; return false; }
        // A DOCUMENT node's place in the tree is the document's: the frame record is its one writer.
        if (rec->document) { mError = "setNodeParent: a document node — the frame record drives it"; return false; }
        Node *prec = parent ? record(parent) : nullptr;
        Ogre::SceneNode *p = parent ? (prec ? prec->node : nullptr)
                                    : mSceneMgr->getRootSceneNode(Ogre::SCENE_DYNAMIC);
        if (!p) { mError = "setNodeParent: unknown parent"; return false; }
        if (n->getParent() == p) return true;
        if (n->getParent()) n->getParent()->removeChild(n);
        p->addChild(n);
        // ...and the same record as createNode's (it is a COUNT that only ever
        // grows: a node that once had an engine-owned child keeps walking its
        // children, which costs a lookup per child on a node that has had one
        // and is never wrong).
        if (prec) ++prec->ownedChildren;
        // A move under a hidden parent hides the subtree, a move out from
        // under one shows it again (as far as each node's own flag allows).
        bool giChanged = false;
        applyShownSubtree(n, inheritedShown(n), giChanged);
        // A REPARENT IS A VISIBILITY EDGE HERE TOO (DRAG-1): the node moved
        // under or out from under a hidden parent. Nothing died.
        if (giChanged) invalidateGiCachesListed(subtreeItemBox(n));   // (stage 3's read F3: the subtree's box)
        return true;
    } JAH_CATCH(mError, false);
}

void OgreScene::setNodeTransform(NodeId id, const Vec3 &pos, const Quat &rot, const Vec3 &scale) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    // (its POSTED body answers the outcome: an unknown node or a document node is a published refusal - 2e e1)
    if (postScene([=](OgreScene &s) {
            s.setNodeTransform(id, pos, rot, scale);
            const auto it = s.mNodes.find(id);
            return s.node(id) != nullptr && (it == s.mNodes.end() || !it->second.document);
        }))
        return;
    JAH_TRY {
        auto it = mNodes.find(id);
        if (it != mNodes.end() && it->second.document) {
            // The document owns a document node's transform and sends it through the frame record. Silently
            // accepting a second writer would be worse than saying so.
            mError = "setNodeTransform: a document node — the frame record drives it";
            return;
        }
        if (auto *n = node(id)) {
            // (REDS-C8 ruling 17'' (b): a free node - the gizmo, the wires, a helper - moved is a raster change; a still
            // write is none. A traced item's move is the movers' list's besides.)
            const Ogre::Quaternion q(rot.w, rot.x, rot.y, rot.z);
            if (n->getPosition() != toOgre(pos) || n->getOrientation() != q || n->getScale() != toOgre(scale))
                noteRasterChange();
            n->setPosition(toOgre(pos));
            n->setOrientation(q);
            n->setScale(toOgre(scale));
            // OUR HALF OF THE MOVEMENT EPOCH (ensureGiWalk): the host's counter
            // sees the document's writes into the shared graph, not ours.
            //
            // ...BUT ONLY FOR SOMETHING A SCAN CAN READ (lane ENGINE-7 item 1).
            // Most writes through this entry point are EDITOR FURNITURE — the
            // gizmo, the bone overlay, wires, the grid — and the gizmo is
            // screen-scaled, so it writes four transforms on every frame the
            // camera moves. Counting those re-ran the GI movement scan, the
            // caster walk and both GI signatures on every frame of an orbit:
            // measured on the 8,404-node lattice, the mirror's GI push cost
            // 9.7 ms a frame while flying and 0.02 ms still, and the four
            // gizmo pushes were the whole of it once the document's camera
            // stopped counting (nodegraph.h's epoch).
            // NAMED (U0 3b): the scans re-read this node's subtree, nothing else; an unregistered node is scene-wide.
            if (it == mNodes.end()) noteSceneTransformWrite();
            else if (writeIsSceneMovement(it->second)) noteSubtreeWrite(id);
            // A MOVABLE LAMP MOVES NOTHING A SCAN CAN SEE (DRAG-1 round 2, F5).
            // It is not GI geometry, so `mGiMovedBoxes` never mentions it and
            // the probe grid is never staled for it — but a light injection
            // reads its pose, so the in-motion tick must not skip a cascade
            // that was injected before it moved.
            if (it != mNodes.end() && it->second.light) ++mGiLightWriteSerial;
        } else {
            mError = unknownNode("Scene::setNodeTransform", id);
        }
    } JAH_CATCH(mError, );
}

// CAN A TRANSFORM WRITE ON THIS NODE CHANGE WHAT ANY SCAN READS?
// (lane ENGINE-7 item 1 — the movement epoch's precision.)
//
// The epoch exists so a still frame skips four O(scene) walks: the GI movement
// scan, the shadow-caster walk and the two GI signatures the host reads every
// frame. Each of them reads ITEMS through a filter (walkItems), and this is
// the same filter asked the other way round — "is there anything here that a
// filter lets through?" A NO means the write cannot have changed a single
// answer, so counting it would buy nothing but the walks.
//
// The three things a scan can read, and nothing else:
//   * VOXELISED geometry (kGiGeometryBit) — the GI scan and both signatures;
//   * PROBE-ONLY geometry (P7: unlit, visible, below the probe-face queue) —
//     the probe grid's half of the GI scan;
//   * a SHADOW CASTER (casts, in a caster CHANNEL, and below the overlay
//     queue, which writes no depth) — the caster walk.
//
// THE CASTER CHANNEL IS PART OF THE TEST, AND LEAVING IT OUT WAS A 90 Hz BILL
// (lane VR-SCAN-1, 2026-09-18; the Fable read of VR-INPUT-1E-FIX found it).
// `Item::getCastShadows()` is `mVisibilityFlags & LAYER_SHADOW_CASTER`, and
// Ogre sets that bit on EVERY MovableObject at birth — so "it casts shadows"
// is true of everything nobody has switched off, editor furniture included,
// and this test's last line used to pass for every helper in the scene. The
// caster WALK does not work that way (walkItems: `flags & channelsAll` first),
// so a write on a node in no caster channel could not change a single answer
// it gives — the filter asked the other way round has to ask the same
// question. The comment that used to sit here said the channel was "left out
// deliberately: a caster no lamp can see still counts" — which conflated a
// lamp's light mask (not read here, and rightly so) with the RENDER channel
// that decides whether a shadow pass draws the item at all.
//
// WHAT IT COST: since VR-4-FIX moved the controller proxies and the pointing
// ray into the session's own frame, those helpers' poses are written EVERY
// frame a hand is located — so every VR frame with a hand or a ray in it bumped
// the movement epoch and re-ran the full item scan (392 / 1,961 / 4,328 us at
// 1k / 5k / 10k nodes, lane R2's numbers), at 90 Hz, for furniture no GI
// consumer and no shadow map can see.
// ...plus three structural yeses that are not items at all: a node with
// CHILDREN moves them, a DECAL is a probe input (mDecalNodes), and a LIGHT is
// an input to everything (its position is not read here, but nothing is gained
// by being clever about the handful of lights in a scene).
//
// Everything else is EDITOR FURNITURE: the gizmo (four screen-scaled parts
// re-pushed on every frame the camera moves), the bone overlay, the selection
// shell, the light wires, the grid, the horizon and the GI volume boxes.
bool OgreScene::writeIsSceneMovement(const Node &n) const {
    if (n.light || n.decal) return true;
    if (n.node && n.node->numChildren()) return true;
    const Ogre::Item *item = n.item;
    if (!item) return false;              // an empty node with nothing under it
    const Ogre::uint32 flags = item->getVisibilityFlags();
    if (flags & kGiGeometryBit) return true;
    const Ogre::uint8 rq = item->getRenderQueueGroup();
    if (probeSeesItem(n)) return true;
    return (flags & allShadowCasterChannels()) && item->getCastShadows() && n.shown &&
           rq < kOverlayRenderQueue;
}

// THE bit-scheme application point (REFLECTIONS_ADOPTION_SPEC.md P1b).
// Helpers carry kHelperBit INSTEAD OF kVisibleBit — an include channel, because
// Ogre's any-bit test cannot express an exclude bit (EnginePrivate.h's block).
// Only lit (PBR) surfaces get kGiGeometryBit: unlit overlays, wires and line
// meshes must neither bounce nor occlude GI rays.
Ogre::uint32 OgreScene::itemVisibilityFlags(Node &n, bool unlit, bool distortion) {
    n.materialUnlit = unlit;          // remembered for applyNodeVisibilityFlags
    n.materialDistortion = distortion;
    // DISTORTION WINS OVER EVERYTHING, including the helper flag: the item
    // writes a screen-space displacement field, and the only pass in this
    // engine that may draw it is the distortion pass (kDistortionBit's note).
    if (distortion) return kDistortionBit;
    // A BACKDROP IS A HELPER THE PICTURE KEEPS (kBackdropBit's note): the same
    // exclusion from every capture, a channel a view can NOT mask out as
    // furniture.
    // ...AND A HELPER MAY BE IN BOTH HELPER CHANNELS (kVrHelperBit's two-bit
    // rule): the controller proxies (and phase 4b's ray and hit marker) are the
    // WEARER's furniture, drawn in every eye and at the desk, so their bit is
    // added BESIDE the desktop one rather than replacing it. A backdrop is
    // never in the VR channel — it is part of the picture and every view
    // already draws it.
    if (n.helper)
        return n.backdrop ? kBackdropBit
                          : (kHelperBit | (n.vrHelper ? kVrHelperBit : 0u));
    // MOVING THINGS ARE THEIR OWN CHANNEL (REALTIME_REFLECTIONS_SPEC §3.3.4,
    // kMovableBit's note): a movable item carries kMovableBit INSTEAD OF
    // kVisibleBit, which takes it out of every capture pass that asks for
    // kVisibleBit — the reflection-probe faces, the raster-DDGI faces and the
    // probe-kind shadow node — while the view, the planar mirror, SSR and the
    // view/reflect shadow nodes (which ask for both channels) go on drawing it
    // every frame.
    // ...AND A DRAGGED STILL IS A MOVER FOR THE LENGTH OF ITS GESTURE
    // (MOVER-1, Node::dragMover). One OR, here and in the billboard/particle
    // branch below, is the whole of the channel half: everything the mobility
    // design already does for a Movable object — out of the probe captures, in
    // the voxel store by region at its live pose (PHOTON-7 stage 8A) —
    // is what a dragged object wants while it is being dragged, and the
    // document's own answer is not touched.
    const bool moving = n.movable || n.dragMover;
    // ...AND THE STOCK CASTER'S CHANNEL beside it (kStockCasterBit): every world item starts on the stock shadow
    // passes; the GPU scene's compose takes the pair away when the caster cut draws its caster (placeAtomCaster).
    // (a PANE - PHOTON-7 10-4 R8 - starts on the pane pair instead: it occludes no light, placeAtomCaster's rule)
    const bool pane = n.item && n.item->getNumSubItems() &&
                      paneTransmittance(n.item->getSubItem(0)->getDatablock()) >= 0.0f;
    const Ogre::uint32 world = moving ? kMovableBit : kVisibleBit;
    const Ogre::uint32 channel = world | (pane ? paneCasterBits(world) : stockCasterBits(world));
    if (unlit) return channel;
    // A HIDDEN NODE MUST NOT BOUNCE LIGHT (SMOKE_FIX S12). Ogre's own hide —
    // SceneNode::setVisible — toggles the LAYER_VISIBILITY bit, which
    // MovableObject::getVisibilityFlags() masks off before returning
    // (OgreMovableObject.inl), so every GI gather's `flags & kGiGeometryBit`
    // test was blind to it: a hidden cube stayed voxelised, stayed in the
    // Instant-Radiosity trace, and went on defining the automatic lit volume
    // (measured: hiding a cube at (0,20,40) left the volume at 4.0 x 22.0 x
    // 63.2 and its bounce on the floor). Dropping the bit while hidden takes
    // the item out of all six gathers AND out of giItemBounds with one write,
    // because they all key on exactly this bit; setNodeVisible invalidates the
    // caches so the next solve is the one without it.
    //
    // EFFECTIVE, not own (RENDER_PIPELINE_AUDIT 1.1): `shown` is false for an
    // item under a hidden ANCESTOR too. Keyed on the node's own flag, hiding
    // an imported model by its root — the common case — left every part of
    // it voxelised and bouncing light.
    //
    // ...AND A MOVING THING IS GI GEOMETRY (PHOTON-7 stage 8A; ONE_PICTURE B2 - the old "a mover is not GI geometry"
    // was the defect: a bus 10 m away left the floor's sky share whole). The physics knows no mover: it occludes and
    // bounces like any surface, so it is in the voxel store at its live pose - BY REGION: each frame it moves, its swept
    // box (where the store held it, where the table holds it now) is re-voxelised in every cascade it meets
    // (PhotonComponent::serviceRegions), never a whole cascade. What it stays out of is the STILL world's own
    // bookkeeping, which keys on its channel (kMovableBit): the probe captures, the cards, the lit volume and the
    // geometry signature (giItemBounds, giContentCentre, geomSigTerm, cardEligible).
    return n.shown ? (channel | kGiGeometryBit) : channel;
}

void OgreScene::applyNodeVisibilityFlags(Node &n) {
    // A STRUCTURAL INPUT to the GI scans and the two signatures: which channel
    // an object is in decides whether they read it at all (clean-2 lane). Named: its item is re-read.
    noteSceneTransformWrite(n);
    // The material's unlit-ness was recorded when the geometry attached, so a
    // lit mesh that is marked helper and then unmarked gets its kGiGeometryBit
    // back. Reading it off the item's CURRENT flags could not do that: a helper
    // carries kHelperBit alone.
    if (n.item) n.item->setVisibilityFlags(
                    itemVisibilityFlags(n, n.materialUnlit, n.materialDistortion));
    applyNodeCasterBit(n);             // SHADOW-FIT-1: the caster bit follows the channel
    if (n.item) markGpuSlotDirty(n);   // the table's flags word follows the channels
    // (A CASCADE CHAIN NO LONGER HOLDS ITS OWN COPY OF THAT DECISION, audit D2:
    // the gather reads the flags word the line above re-stages, at every build,
    // so a hide or a helper flag leaves every cascade's next rebuild by itself.)
    // THE TWO-BIT RULE REACHES BILLBOARDS TOO (VR-4-FIX finding 9): a helper
    // billboard set — an icon, and a phase-4b hit marker if it is built as one
    // — carries kVrHelperBit beside kHelperBit exactly as an Item does, or the
    // wearer's own furniture would be desk-only whenever it is not a mesh.
    const Ogre::uint32 on = n.helper
                                ? (n.backdrop ? kBackdropBit
                                              : (kHelperBit | (n.vrHelper ? kVrHelperBit : 0u)))
                                : ((n.movable || n.dragMover) ? kMovableBit : kVisibleBit);
    // (a billboard set is always a stock caster: the stock-caster pair beside its channel, kStockCasterBit)
    if (n.billboards) n.billboards->setVisibilityFlags(n.shown ? (on | stockCasterBits(on)) : 0u);
    if (n.billboards) n.billboards->setCastShadows(n.castShadow && (on & allShadowCasterChannels()));
    if (n.particleDef) n.particleDef->setVisibilityFlags(n.shown ? particleVisibilityBits(n) : 0u);
}

// THE CASTER BIT FOLLOWS THE CHANNEL (SHADOW-FIT-1; EnginePrivate.h has the
// why). An object no shadow pass draws must not carry Ogre's caster bit either:
// the shadow node sizes every split's depth range and the focused maps' fit
// from the casters box, which reads that bit under the VIEWPORT's mask — so a
// light icon or a gizmo part "casting" moved the sun's fit in the editor
// viewport (where the helper channel is open) and not in a screenshot (where
// it is not). The GPU scene's flags word already asks the same question
// (OgreGpuScene.cpp, kGpuCaster).
void OgreScene::applyNodeCasterBit(Node &n) {
    if (!n.item) return;
    const bool cast = n.castShadow && (n.item->getVisibilityFlags() & allShadowCasterChannels());
    if (n.item->getCastShadows() == cast) return;
    n.item->setCastShadows(cast);
    // A CHANGE-SET ENTRY AT THE WRITE (U0 3b, the seams that must mark): the GPU table's caster bit and the caster
    // walk's predicate both read it, so the write names the node to both — never left to a scan to notice.
    markGpuSlotDirty(n);
    noteSceneTransformWrite(n);
}

OgreScene::Node *OgreScene::registryNode(const Ogre::Node *sn) {
    if (!sn) return nullptr;
    ++mCountNameLookups;   // every Ogre-id lookup (decision 18.6: the count lives in the lookup)
    return mNodeByOgreId.get(sn->getId());
}

bool OgreScene::inheritedShown(const Ogre::Node *sn) {
    // The nearest REGISTERED ancestor's effective state already folds in every
    // ancestor above it, so the walk stops at the first one. Unregistered
    // nodes pass through: the document root, a node the host has not adopted
    // yet, and a socket rider's TagPoint — whose chain ends there (a tag's
    // parent is a bone, not a node), which is why a host with riders pushes
    // their effective state itself.
    for (const Ogre::Node *p = sn ? sn->getParent() : nullptr; p; p = p->getParent())
        if (const Node *rec = registryNode(p)) return rec->shown;
    return true;
}

void OgreScene::applyShownSubtree(Ogre::SceneNode *sn, bool inherited, bool &giChanged) {
    applyShownSubtree(sn, registryNode(sn), inherited, giChanged);
}

/// ...and the same walk when the caller ALREADY HAS the record (the push site
/// looked it up to write `visible` into it a line earlier). `rec` may be null:
/// that is an unregistered helper child — a light's -Y adapter, a decal's
/// projector box — and the walk exists for exactly those.
void OgreScene::applyShownSubtree(Ogre::SceneNode *sn, Node *rec, bool inherited, bool &giChanged) {
    const bool shown = rec ? (inherited && rec->visible) : inherited;
    // OGRE'S HALF: LAYER_VISIBILITY on everything attached HERE — the Item, a
    // PFX2 instance — and, one level down through the unregistered helper
    // children, a light on its -Y adapter and a decal on its projector box.
    // This is SceneNode::setVisible(v, true) with one difference, the whole
    // point: a registered descendant takes ITS OWN flag into account, so
    // showing a parent no longer shows what the user hid underneath it.
    const size_t numObjects = sn->numAttachedObjects();
    for (size_t i = 0; i < numObjects; ++i) {
        Ogre::MovableObject *obj = sn->getAttachedObject(i);
        // A LIGHT switching on or off changes what every reflection probe
        // would capture (ENGINE_CACHE_POLICY_SPEC P7). It is not geometry, so
        // nothing below would notice; the light rides its -Y adapter, one
        // unregistered level down, and is reached by this same loop there.
        //
        // ...AND SO DOES A DECAL (clean-2 lane review, F2). A decal paints the
        // surface the probes capture, and hiding or re-showing one changes
        // nothing the movement scan can see — its projector box does not move,
        // so the scan reports nothing and the probes keep the wall with (or
        // without) the decal on it for ever. Same shape as the light: the
        // decal rides the projector-box child, one unregistered level down,
        // and is reached by this same loop there.
        Node *lampOwner = nullptr;
        bool lampFlipped = false;
        if (obj->getVisible() != shown) {
            if (dynamic_cast<Ogre::Light *>(obj)) {
                ++mGiLightWriteSerial;
                staleProbeGrid(GiStaleReason::Light);
                // ...and the lamp's region (PHOTON-7 stage 3, listed below): the lamp rides its -Y adapter, whose
                // parent is the registered node.
                lampFlipped = true;
                lampOwner = rec ? rec : registryNode(sn->getParent());
            }
            // A DECAL moves no lighting serial (GATHER-TRUTH-1 stage 9a2): no gather or reflection hit reads one - the
            // cards' capture runs without Forward+ (OgreSurfaceCache.cpp: mEnableForwardPlus false), the only way Ogre
            // draws decals; the voxels never see one (OgreGi.cpp, the decal walk); no ray reads one (the raster-change
            // serial's list, OgreRayQuery.cpp). Its readers are the probe grid (here) and the raster serial
            // (setNodeVisibleImpl's noteRasterChange).
            else if (dynamic_cast<Ogre::Decal *>(obj)) staleProbeGrid(GiStaleReason::Moved);
        }
        obj->setVisible(shown);
        // THE LAMP'S REGION once the flag is applied (PHOTON-7 stage 3): shown, its sphere; hidden, the one it lit. A
        // light no registered node owns cannot be placed: the list's overflow.
        if (lampFlipped) {
            if (lampOwner && lampOwner->light == obj) listLampChange(*lampOwner);
            else mPhoton.noteRegionOverflow(kGiRegionOverflowSomewhere);
        }
    }
    if (rec) {
        // OURS: the Item's kGiGeometryBit and the billboard / PFX2 flags,
        // which no Ogre cascade reaches (applyNodeVisibilityFlags).
        const bool giBefore = rec->item && (rec->item->getVisibilityFlags() & kGiGeometryBit) != 0u;
        const bool probeBefore = probeSeesItem(*rec);
        rec->shown = shown;
        applyNodeVisibilityFlags(*rec);
        const bool giAfter = rec->item && (rec->item->getVisibilityFlags() & kGiGeometryBit) != 0u;
        if (giBefore != giAfter) giChanged = true;
        // ...and what the PROBES see, which is more than what GI sees: an
        // UNLIT item is captured (kVisibleBit) but never voxelized, so the GI
        // edge above misses it. A probe-only stale, no GI invalidation.
        if (probeSeesItem(*rec) != probeBefore) staleProbeGrid(GiStaleReason::Moved);
    }
    // THE WALK NO LONGER DESCENDS INTO THE DOCUMENT (L12, ledger 153). What
    // hangs under a registered node is, almost always, the DOCUMENT's own
    // subtree — the engine ADOPTED the document's tree (SCENEGRAPH_SPEC D2) —
    // and its host pushes every one of those nodes' EFFECTIVE visibility
    // itself, parent-first, on change (SceneMirror::visit:
    // `shown = parentShown && node->visible`, pushed through setNodeVisible,
    // which lands right back here for that node). Recursing into them
    // re-applied, per push, what N more pushes were about to apply anyway:
    // N parent-first pushes walked Sum(subtree sizes), not N nodes. MEASURED
    // on `bench_scenegraph --scales 10000 --quick` (10,502 document nodes):
    // 10,703 setNodeVisible calls drove 67,176 visits — 6.3 per node — and
    // cost +21.6 ms of e.first_sync (158.5 -> 180.1 ms, interleaved A/B).
    //
    // SO THE DESCENT IS A WHITELIST, NOT A BLACKLIST. "Skip the children that
    // are registered as adopted" is NOT enough and was measured not to be: on
    // a FIRST sync the host adopts parent-first, so at the moment it pushes
    // node K's visibility, K's children are document nodes it has not adopted
    // yet — unregistered, indistinguishable from a helper by the registry, and
    // the walk went straight on down the rest of the document (measured: the
    // visit count did not move at all). What this function is for is ONE
    // closed set of children, and they are all ours:
    //
    //   * an ENGINE-OWNED registered child (createNode — a gizmo slot, a
    //     selection wire, a bone-overlay bone). Nothing pushes visibility for
    //     those from a document walk; setNodeVisible / setNodeParent on their
    //     engine-owned parent is the only thing that reaches them, which is the
    //     contract tests/shadow and tests/engine drive directly.
    //   * the TWO unregistered helper children this engine creates under a
    //     registered node and no push can reach: a light's -Y adapter
    //     (setLight) and a decal's projector box (OgreDecals). They are the
    //     reason the walk still exists at all — a hidden light must stop
    //     lighting and stale the probe grid, a hidden decal must stop painting
    //     the wall the probes capture.
    //
    // Everything else below a registered node belongs to the document, and the
    // document's host owns its visibility.
    // AND THE LOOKUP PER CHILD GOES WITH IT (ledger 179). The whitelist above is
    // a closed set: engine-owned registered children (createNode / setNodeParent
    // put them there, and `ownedChildren` records that they did — sticky, never
    // cleared, so it can only over-approximate) and the two unregistered helper
    // children this engine makes, both of which the record names by pointer. A
    // node with neither has nothing below it this walk may touch, and asking the
    // registry about each of its children — 10,503 lookups on a first sync of
    // the 10 k bench, every one of them answering "a document node, skip it" —
    // is the dead work this removes. The mirror pushes those children itself,
    // parent-first, which is why the descent stopped at them in the first place.
    if (rec && !rec->ownedChildren) {
        if (rec->lightNode) applyShownSubtree(rec->lightNode, nullptr, shown, giChanged);
        if (rec->decalNode) applyShownSubtree(rec->decalNode, nullptr, shown, giChanged);
        return;
    }
    const size_t numChildren = sn->numChildren();
    for (size_t i = 0; i < numChildren; ++i) {
        Ogre::SceneNode *child = static_cast<Ogre::SceneNode *>(sn->getChild(i));
        if (const Node *crec = registryNode(child)) {
            if (!crec->document) applyShownSubtree(child, shown, giChanged);
            continue;                     // a document node: its host pushes it, parent-first
        }
        if (rec && (child == rec->lightNode || child == rec->decalNode))
            applyShownSubtree(child, shown, giChanged);
    }
}

Ogre::uint32 OgreScene::particleVisibilityBits(const Node &n) {
    // A distortion emitter is invisible to every pass but the distortion pass,
    // helper or not (there is no helper distortion; the icon queue draws colour).
    if (n.particleDistortion) return kDistortionBit;
    // A particle system is time-varying content by definition, so the document
    // resolves every emitter movable (spec §3.6, owner decision O4): the probes
    // freeze whatever they last captured of it and SSR and the mirrors show it
    // live. The channel is what implements that here.
    // Helper emitters follow the two-bit rule like every other helper
    // (VR-4-FIX finding 9): the wearer's channel is ADDITIVE here too.
    return n.helper ? (n.backdrop ? kBackdropBit
                                  : (kHelperBit | (n.vrHelper ? kVrHelperBit : 0u)))
                    : (n.movable ? kMovableBit : kVisibleBit);
}

void OgreScene::setNodeHelper(NodeId id, bool helper) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    if (postScene([=](OgreScene &s) { s.setNodeHelper(id, helper); return s.mNodes.count(id) != 0; })) return;
    auto it = mNodes.find(id);
    if (it == mNodes.end()) { mError = unknownNode("Scene::setNodeHelper", id); return; }
    if (it->second.helper == helper) return;
    noteRasterChange();   // (REDS-C8 ruling 17'' (b))
    const bool probeBefore = probeSeesItem(it->second);
    it->second.helper = helper;
    if (!helper) it->second.backdrop = false;   // one flag pair, one meaning
    applyNodeVisibilityFlags(it->second);
    // A helper is exactly "the probes must not capture this" (kHelperBit
    // instead of kVisibleBit), so the flag flipping is a probe input (P7).
    if (probeSeesItem(it->second) != probeBefore) staleProbeGrid(GiStaleReason::Moved);
}

bool OgreScene::nodeHelper(NodeId id) const {
    auto it = mNodes.find(id);
    return it != mNodes.end() && it->second.helper;
}

// THE SECOND HELPER CHANNEL (kVrHelperBit's two-bit rule). ADDITIVE, so it
// changes nothing about what a capture sees — the node keeps carrying
// kHelperBit instead of kVisibleBit, which is what every probe, shadow node and
// GI gather keys on — and therefore needs no probe-visibility edge and no
// staleness of any kind. All it does is put the item in a second INCLUDE
// channel that exactly one view in the process asks for.
void OgreScene::setNodeVrHelper(NodeId id, bool vrHelper) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    if (postScene([=](OgreScene &s) { s.setNodeVrHelper(id, vrHelper); return s.mNodes.count(id) != 0; })) return;
    auto it = mNodes.find(id);
    if (it == mNodes.end()) { mError = unknownNode("Scene::setNodeVrHelper", id); return; }
    if (it->second.vrHelper == vrHelper) return;
    it->second.vrHelper = vrHelper;
    applyNodeVisibilityFlags(it->second);
}

bool OgreScene::nodeVrHelper(NodeId id) const {
    auto it = mNodes.find(id);
    return it != mNodes.end() && it->second.vrHelper;
}

// THE WEARER'S HANDS ARE PLACED INSIDE THE FRAME (Scene::setVrProxyNodes,
// VR-4-FIX finding 4). Two ids and nothing else: the nodes, their line meshes,
// their materials and their visibility stay the host's — a scene that never
// wears a headset carries two zeroes.
void OgreScene::setVrProxyNodes(NodeId left, NodeId right) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    // (2e e1: a node the scene does not hold is refused by name and NOT registered - the pair in force stays; 0 unregisters)
    const NodeId ids[2] = {left, right};
    if (postScene([=](OgreScene &s) { s.setVrProxyNodes(left, right); return unknownVrNode(s, "", ids, 2).empty(); })) return;
    const std::string why = unknownVrNode(*this, "Scene::setVrProxyNodes", ids, 2);
    if (!why.empty()) { mError = why; return; }
    mVrProxyNode[0] = left;
    mVrProxyNode[1] = right;
}

bool OgreScene::publishBonePoses(NodeId id, bool on) {
    if (postScene([=](OgreScene &s) { return s.publishBonePoses(id, on); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::publishBonePoses");
    const auto it = std::find(mPublishedRigs.begin(), mPublishedRigs.end(), id);
    if (!on) { if (it != mPublishedRigs.end()) mPublishedRigs.erase(it); return true; }
    if (!skeletonOf(id)) { mError = "publishBonePoses: the node has no rig"; return false; }
    if (it == mPublishedRigs.end()) mPublishedRigs.push_back(id);
    return true;
}

void OgreScene::vrProxyNodes(NodeId out[2]) const {
    out[0] = mVrProxyNode[0];
    out[1] = mVrProxyNode[1];
}

// ...AND THE RAY THE WEARER POINTS WITH (Scene::setVrRayNodes,
// VR_INPUT_SPEC §3). Two more ids and nothing else: the line and the hit
// marker are the mirror's geometry, and the session scales and stands them up
// inside the frame from the state the host pushed.
void OgreScene::setVrRayNodes(NodeId line, NodeId marker) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    // (2e e1: a node the scene does not hold is refused by name and NOT registered - the pair in force stays; 0 unregisters)
    const NodeId ids[2] = {line, marker};
    if (postScene([=](OgreScene &s) { s.setVrRayNodes(line, marker); return unknownVrNode(s, "", ids, 2).empty(); })) return;
    const std::string why = unknownVrNode(*this, "Scene::setVrRayNodes", ids, 2);
    if (!why.empty()) { mError = why; return; }
    mVrRayNode[0] = line;
    mVrRayNode[1] = marker;
}

void OgreScene::vrRayNodes(NodeId out[2]) const {
    out[0] = mVrRayNode[0];
    out[1] = mVrRayNode[1];
}

// ...AND THE WEARER'S OWN HANDS, BONE BY BONE (Scene::setVrHandBoneNodes,
// VR_INPUT_SPEC §7, stage 3). Twenty-four ids per hand and nothing else: the
// segments are ONE unit line mesh the mirror made, shared by every bone of both
// hands, and the running session stands each one between two joints inside the
// frame that draws it (vrBoneTransform). A scene that never sees a tracked hand
// carries two zero counts.
void OgreScene::setVrHandBoneNodes(unsigned hand, const NodeId *nodes, unsigned count) {
    // U3 stage 4a: the host's call is a message OWNING what it carries (a copy of the pointed-to data).
    if (hostPosts()) {
        std::vector<NodeId> c(nodes, nodes + (nodes ? count : 0u));
        postScene([=](OgreScene &s) {
            s.setVrHandBoneNodes(hand, c.empty() ? nullptr : c.data(), unsigned(c.size()));
            return hand < 2u && unknownVrNode(s, "", c.data(), unsigned(std::min<size_t>(c.size(), kVrHandBoneCount))).empty();
        });
        return;
    }
    JAH_HOST_CALL("Scene::setVrHandBoneNodes");
    // (2e e1: a hand past the two, or a node the scene does not hold, is refused by name and NOT registered - the list in
    // force stays; a count of 0 unregisters)
    if (hand >= 2u) { mError = "Scene::setVrHandBoneNodes: hand " + std::to_string(hand) + " is not 0 or 1"; return; }
    const unsigned n = (!nodes || count == 0u)
                           ? 0u
                           : (count < kVrHandBoneCount ? count : unsigned(kVrHandBoneCount));
    const std::string why = unknownVrNode(*this, "Scene::setVrHandBoneNodes", nodes, n);
    if (!why.empty()) { mError = why; return; }
    for (unsigned b = 0; b < kVrHandBoneCount; ++b)
        mVrHandBoneNode[hand][b] = b < n ? nodes[b] : 0;
    mVrHandBones[hand] = n;
}

unsigned OgreScene::vrHandBoneNodes(unsigned hand, NodeId *out, unsigned count) const {
    if (hand >= 2u) return 0u;
    const unsigned n = mVrHandBones[hand];
    if (out)
        for (unsigned b = 0; b < count && b < n; ++b) out[b] = mVrHandBoneNode[hand][b];
    return n;
}

// THE EXISTENCE READS (Engine.h, Scene::nodePresence): the lookups the scene's own calls make, read in lockstep only.
Scene::Presence OgreScene::nodePresence(NodeId id) const {
    JAH_SYNC_GETTER("Scene::nodePresence");
    if (hostPosts()) return Presence::Unanswered;
    return id && mNodeById.get(id) ? Presence::Present : Presence::Absent;
}
Scene::Presence OgreScene::meshPresence(MeshId id) const {
    JAH_SYNC_GETTER("Scene::meshPresence");
    if (hostPosts()) return Presence::Unanswered;
    return mMeshes.count(id) ? Presence::Present : Presence::Absent;
}
Scene::Presence OgreScene::materialPresence(MaterialId id) const {
    JAH_SYNC_GETTER("Scene::materialPresence");
    if (hostPosts()) return Presence::Unanswered;
    return mMaterials.count(id) ? Presence::Present : Presence::Absent;
}
// ...a texture and a decal image: one record map (mTextures, OgreMaterials.cpp), split by the record's `decal` flag
// (its own pool: the two ids are never interchangeable - Engine.h, loadDecalTexture).
Scene::Presence OgreScene::texturePresence(TextureId id) const {
    JAH_SYNC_GETTER("Scene::texturePresence");
    if (hostPosts()) return Presence::Unanswered;
    const auto it = mTextures.find(id);
    return it != mTextures.end() && !it->second.decal ? Presence::Present : Presence::Absent;
}
Scene::Presence OgreScene::decalTexturePresence(TextureId id) const {
    JAH_SYNC_GETTER("Scene::decalTexturePresence");
    if (hostPosts()) return Presence::Unanswered;
    const auto it = mTextures.find(id);
    return it != mTextures.end() && it->second.decal ? Presence::Present : Presence::Absent;
}

// WHERE A NODE ACTUALLY IS. `_getDerived*Updated` walks up to whatever parent
// chain the node hangs from and brings the derived transform up to date first,
// which is the whole reason this is not `node->getPosition()`: the caller is
// asking about the picture, and the scene manager's own walk happens later in
// the frame.
bool OgreScene::nodeWorldPose(NodeId id, Vec3 &position, Quat &rotation) const {
    JAH_SYNC_GETTER("Scene::nodeWorldPose");
    Ogre::SceneNode *n = node(id);
    if (!n) return false;
    const Ogre::Vector3 p = n->_getDerivedPositionUpdated();
    const Ogre::Quaternion q = n->_getDerivedOrientationUpdated();
    position = Vec3(p.x, p.y, p.z);
    rotation = Quat(q.x, q.y, q.z, q.w);
    return true;
}

bool OgreScene::nodeWorldPoseDrawn(NodeId id, Vec3 &position, Quat &rotation) const {
    JAH_SYNC_GETTER("Scene::nodeWorldPoseDrawn");
    Ogre::SceneNode *n = node(id);
    if (!n) return false;
    const Ogre::Vector3 p = n->_getDerivedPosition();
    const Ogre::Quaternion q = n->_getDerivedOrientation();
    position = Vec3(p.x, p.y, p.z);
    rotation = Quat(q.x, q.y, q.z, q.w);
    return true;
}

// A BACKDROP IS A HELPER (kBackdropBit's note), so this goes through the same
// door: the probe-visibility edge, the item re-flag and the cascade staleness
// are all setNodeHelper's, and the only thing that differs is WHICH channel the
// item lands in. Clearing the helper flag clears this one — one flag pair, one
// meaning, so `setNodeHelper(id,false)` cannot leave an object claiming to be a
// backdrop that no capture excludes.
void OgreScene::setNodeBackdrop(NodeId id, bool backdrop) {
    if (postScene([=](OgreScene &s) { s.setNodeBackdrop(id, backdrop); return s.mNodes.count(id) != 0; })) return;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setNodeBackdrop");
    auto it = mNodes.find(id);
    if (it == mNodes.end()) { mError = unknownNode("Scene::setNodeBackdrop", id); return; }
    if (it->second.backdrop == backdrop && (!backdrop || it->second.helper)) return;
    it->second.backdrop = backdrop;
    if (backdrop && !it->second.helper) { setNodeHelper(id, true); return; }
    applyNodeVisibilityFlags(it->second);
}

bool OgreScene::nodeBackdrop(NodeId id) const {
    auto it = mNodes.find(id);
    return it != mNodes.end() && it->second.backdrop && it->second.helper;
}

// ---- MOBILITY (REALTIME_REFLECTIONS_SPEC §3.3, lane R2: spent) ------------
//
// THE ONE PLACE the document's answer to "does this move?" becomes render
// state. Two things follow from one bool:
//
//  1. THE CHANNEL. kMovableBit instead of kVisibleBit (the GI bit kept: a mover
//     is GI geometry, PHOTON-7 stage 8A) — one setVisibilityFlags per attached
//     object, no cache touched.
//  2. THE PROBES. Whether a reflection probe would CAPTURE this item changes
//     across the flip (that is the point), so the probes that hold its picture
//     owe a re-capture: a stale with its own reason, spread at the budget like
//     every other input, ONCE per flip rather than once per frame of movement.
//
// THE VOXELS ARE NOT A THIRD: the store holds the item at its pose in either class
// (a mover by region each frame it moves, serviceRegions), so no flip is a GI edge,
// and the play-time soft promotion's ghost and its heal are gone with the edge.
//
// A classification that arrives BEFORE the geometry (every load, every newly
// created node: the host resolves mobility in the same walk that creates the
// node) reaches none of the three — there is no item to re-flag and no probe
// that ever saw it — which is why a scene full of movers costs nothing to open.
void OgreScene::setNodeMovable(NodeId id, bool movable) {
    if (postScene([=](OgreScene &s) { s.setNodeMovable(id, movable); return s.mNodes.count(id) != 0; })) return;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setNodeMovable");
    auto it = mNodes.find(id);
    if (it == mNodes.end()) { mError = unknownNode("Scene::setNodeMovable", id); return; }
    Node &n = it->second;
    if (n.movable == movable) return;
    const bool probeBefore = probeSeesItem(n);
    // (THE GHOST IS GONE, PHOTON-7 stage 8A: a mover is GI geometry, so a class flip changes no voxel - the store holds
    // the item at its pose either way, and the flip is the probes' alone.)
    // ...and an item the GI walk has already seen changing class is a FLIP the scheduler adopts (a classification
    // that arrives with the geometry is an arrival, and arrivals arm as they always did).
    if (n.item && n.scan.giKnown) mPhoton.noteMobilityFlipped();
    n.movable = movable;
    recountNode(n);
    applyNodeVisibilityFlags(n);
    if (probeSeesItem(n) != probeBefore) staleProbeGrid(GiStaleReason::Mobility);
}

bool OgreScene::nodeMovable(NodeId id) const {
    auto it = mNodes.find(id);
    return it != mNodes.end() && it->second.movable;
}

MobilityStatus OgreScene::mobilityStatus() const {
    return mMobilityCounts;   // running totals (recountNode): no walk of the graph
}

// THE RUNNING TOTALS (ENGINE-UPGRADE-U3 stage 2 read 12(b)): each node's contribution is re-derived where it can
// change and the difference applied, so the counts are exact and cost O(the edit).
void OgreScene::applyCounted(Node &n, const Node::Counted &now) {
    const Node::Counted &was = n.counted;
    auto step = [](size_t &total, bool before, bool after) { if (before != after) { if (after) ++total; else --total; } };
    step(mMobilityCounts.movableNodes, was.movable, now.movable);
    step(mMobilityCounts.movableItems, was.movableItem, now.movableItem);
    step(mMobilityCounts.movableLights, was.movableLight, now.movableLight);
    step(mRigCounts.rigged, was.rigged, now.rigged);
    step(mRigCounts.shared, was.shared, now.shared);
    mRigCounts.streamedBones += now.streamed;
    mRigCounts.streamedBones -= was.streamed;
    if (was.particle != now.particle) {
        if (now.particle) mParticleNodeIds.insert(n.selfId); else mParticleNodeIds.erase(n.selfId);
    }
    if (was.shareSource != now.shareSource) {
        if (now.shareSource) mShareSources[n.selfId] = now.shareSource; else mShareSources.erase(n.selfId);
        mFactsDirty = true;
    }
    if (was.skel != now.skel) mFactsDirty = true;   // a replaced instance drops its clips (the facts' clips)
    if (was.streamed != now.streamed) {
        if (now.streamed) mStreamedByNode[n.selfId] = now.streamed; else mStreamedByNode.erase(n.selfId);
    }
    if (was.skel != now.skel) {
        if (was.skel) { auto it = mSkeletonRefs.find(was.skel); if (it != mSkeletonRefs.end() && --it->second == 0) mSkeletonRefs.erase(it); }
        if (now.skel) ++mSkeletonRefs[now.skel];
        mRigCounts.instances = mSkeletonRefs.size();
    }
    n.counted = now;
}

void OgreScene::recountNode(Node &n) {
    Node::Counted now;
    now.movable = n.movable;
    now.movableItem = n.movable && (n.item || n.particleSystem || n.billboards);
    now.movableLight = n.movable && n.light;
    now.skel = n.item ? n.item->getSkeletonInstance() : nullptr;
    now.rigged = now.skel != nullptr;
    now.shared = now.rigged && n.shareSource != 0;
    now.streamed = now.rigged ? streamedBonesOf(n) : 0;
    now.particle = n.particleDef != nullptr;
    now.shareSource = now.rigged ? n.shareSource : 0;
    applyCounted(n, now);
}

void OgreScene::uncountNode(Node &n) { applyCounted(n, Node::Counted()); }

void OgreScene::noteCompletion(unsigned long long token, bool ok, std::string error) {
    mCompletions.push_back({++mCompletionSeq, token, ok, std::move(error), mCompletionFrame});
    mCompletionsDirty = true;
}

// THE FACTS BLOCK (ENGINE-UPGRADE-U3 stage 3, decision 13): the shares (applyCounted keeps the map), the flagged
// reflectors (armed or waiting for the arm), the actors made, and every node's clips by content id and engine name —
// a fresh block, so a frame that published the previous one keeps it whole.
void OgreScene::rebuildFacts() {
    auto f = std::make_shared<PublishedFrame::Facts>();
    for (const auto &kv : mShareSources) f->shares.push_back({kv.first, kv.second});
    std::vector<NodeId> refl(mReflectors.begin(), mReflectors.end());
    for (NodeId id : mReflectorsToArm) refl.push_back(id);
    std::sort(refl.begin(), refl.end());
    refl.erase(std::unique(refl.begin(), refl.end()), refl.end());
    f->reflectors = std::move(refl);
    f->reflectorArms = mPlanarArms;
    std::vector<NodeId> clipNodes;
    for (const auto &kv : mClips) clipNodes.push_back(kv.first);
    std::sort(clipNodes.begin(), clipNodes.end());
    for (NodeId id : clipNodes) {
        PublishedFrame::Facts::NodeClips nc;
        nc.node = id;
        nc.clips = clipFacts(id);
        if (!nc.clips.empty()) f->clips.push_back(std::move(nc));
    }
    mFacts = std::move(f);
    mFactsDirty = false;
}

void OgreScene::setNodeLightMask(NodeId id, unsigned mask) {
    if (postScene([=](OgreScene &s) { s.setNodeLightMask(id, mask); return s.mNodes.count(id) != 0; })) return;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setNodeLightMask");
    auto it = mNodes.find(id);
    if (it == mNodes.end()) { mError = unknownNode("Scene::setNodeLightMask", id); return; }
    // Remembered even when nothing is attached yet: attachMesh applies it to
    // the Item it creates, which is also what makes the mask survive the Item
    // rebuild a material swap performs.
    if (it->second.lightMask != Ogre::uint32(mask)) noteRasterChange();   // (REDS-C8 ruling 17'' (b))
    it->second.lightMask = Ogre::uint32(mask);
    if (it->second.item) {
        it->second.item->setLightMask(Ogre::uint32(mask));
        markGpuSlotDirty(it->second);   // the table carries the light mask (ids.z)
    }
    // Deliberately NOT pushed to billboards or particle systems: a PFX2
    // definition is pooled and shared between nodes (mParticleDefPool), so a
    // per-node mask on one would silently mask every node recycling it.
}

unsigned OgreScene::nodeLightMask(NodeId id) const {
    auto it = mNodes.find(id);
    return it == mNodes.end() ? 0xFFFFFFFFu : unsigned(it->second.lightMask);
}

// PER-OBJECT SHADOW CASTING (Engine.h's contract). The document has carried
// SceneNode::castShadow for years — serialized, reflected, and set to false by
// the default floor — and nothing ever pushed it anywhere: this is the other
// end of that wire.
//
// Ogre keeps it as the LAYER_SHADOW_CASTER bit of the visibility flags, which
// MovableObject::setVisibilityFlags does NOT overwrite (it merges the reserved
// layer bits), so this coexists with itemVisibilityFlags' channel scheme.
void OgreScene::setNodeCastShadow(NodeId id, bool on) {
    if (postScene([=](OgreScene &s) { s.setNodeCastShadow(id, on); return s.mNodes.count(id) != 0; })) return;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setNodeCastShadow");
    auto it = mNodes.find(id);
    if (it == mNodes.end()) { mError = unknownNode("Scene::setNodeCastShadow", id); return; }
    const bool changed = it->second.castShadow != on;
    if (changed) noteRasterChange();   // (REDS-C8 ruling 17'' (b): the raster's shadows)
    it->second.castShadow = on;
    if (it->second.item) {
        applyNodeCasterBit(it->second);   // castShadow AND a caster channel
        markGpuSlotDirty(it->second);   // the caster bit of the flags word
    }
    // A caster that just appeared or vanished is exactly what the lamp-map
    // cache exists to notice.
    if (changed && it->second.item) markShadowShapeDirty(it->second);
    // ...AND THE VOXELS (FAR-SUN-1): the light injection's march takes only the casters'
    // share of a voxel as an occluder (VoxelMerge_piece_cs.any, THE CASTER SHARE), so the
    // cascades this item reaches re-voxelise and re-inject — the shadow maps' caster set and
    // the GI's are one set. (The ray tier's caster bit rides the flags word above.)
    if (changed && it->second.item) {
        Ogre::Aabb box = it->second.item->getWorldAabbUpdated();
        invalidateGiCaches(&box);
    }
}

bool OgreScene::nodeCastShadow(NodeId id) const {
    auto it = mNodes.find(id);
    return it == mNodes.end() ? true : it->second.castShadow;
}

void OgreScene::setNodeVisible(NodeId id, bool visible) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    if (postScene([=](OgreScene &s) { s.setNodeVisible(id, visible); return s.mNodes.count(id) != 0; })) return;
    if (!mNodes.count(id)) { mError = unknownNode("Scene::setNodeVisible", id); return; }
    setNodeVisibleImpl(id, visible, nullptr);
}

// THE SAME PUSH FROM A PARENT-FIRST HOST (L12 follow-up, ledger 179). The
// mirror computes `shown = parentShown && node->visible` for every node it
// walks and then pushed it through setNodeVisible, which derived the very same
// parent state again by walking up to the nearest registered ancestor: on a
// bulk first sync that is one registryNode (two hash lookups) per adopted node
// for an answer the caller had in a local variable. Measured at 10,503 nodes:
// 21,006 inheritedShown calls, of which half were this one.
void OgreScene::setNodeVisibleUnder(NodeId id, bool visible, bool parentShown) {
    if (postScene([=](OgreScene &s) { s.setNodeVisibleUnder(id, visible, parentShown); return s.mNodes.count(id) != 0; })) return;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setNodeVisibleUnder");
    if (!mNodes.count(id)) { mError = unknownNode("Scene::setNodeVisibleUnder", id); return; }
    setNodeVisibleImpl(id, visible, &parentShown);
}

void OgreScene::setNodeVisibleImpl(NodeId id, bool visible, const bool *parentShown) {
    JAH_TRY {
        auto it = mNodes.find(id);
        if (it == mNodes.end()) return;
        Node &n = it->second;
        // A WRITE THAT CHANGES NOTHING DIRTIES NOTHING (lane VR-SCAN-1,
        // 2026-09-18). Visibility is PUSHED, not diffed, by more than one
        // writer — the mirror's per-frame sync, and inside a VR frame
        // `VrSession::placeProxies`, which hides an unlocated hand on EVERY
        // frame it is not located (its own note says the show side is
        // deliberately unconditional). Each of those pushes ran the whole
        // subtree walk below, re-derived the item's channel bits and asked the
        // probe-visibility question again, for a state that was already
        // exactly that. So: the node's own flag AND the state it resolves to
        // both unchanged means the subtree below is already the function of
        // those two inputs it would be recomputed into — nothing to do.
        //
        // WHY THIS IS EXACT rather than a hopeful memo: the effective state of
        // every registered descendant is a pure function of its own flag and
        // the chain above it (applyShownSubtree computes precisely that), and
        // the chain above THIS node is what `parentShown` / `inheritedShown`
        // reports. With this node's flag and its effective state both equal to
        // what they already are, no descendant's inputs have moved either.
        // (One parent-chain walk, at worst, against a whole subtree.)
        const bool parentEff = parentShown ? *parentShown : inheritedShown(n.node);
        if (n.visible == visible && n.shown == (visible && parentEff)) return;
        noteRasterChange();   // (REDS-C8 ruling 17'' (b): what is shown changed)
        n.visible = visible;
        // THE WHOLE SUBTREE, EFFECTIVELY (RENDER_PIPELINE_AUDIT 1.1/1.2). This
        // was Ogre's setVisible(visible, cascade = true) plus the GI bit of
        // THIS node alone: hiding a model's root hid its parts on screen but
        // left every one of them voxelised, in the Instant-Radiosity trace and
        // defining the automatic lit volume (measured: bounds unchanged); and
        // showing it again set every descendant visible, re-revealing parts
        // the user had hidden themselves. applyShownSubtree recomputes each
        // registered descendant from its OWN flag and the chain above it, and
        // carries the GI bit, the billboard and the PFX2 halves with it.
        bool giChanged = false;
        if (n.node) {
            applyShownSubtree(n.node, &n, parentEff, giChanged);
        } else {
            const bool giBefore = n.item && (n.item->getVisibilityFlags() & kGiGeometryBit) != 0u;
            const bool probeBefore = probeSeesItem(n);
            n.shown = visible;
            applyNodeVisibilityFlags(n);
            giChanged = giBefore != (n.item && (n.item->getVisibilityFlags() & kGiGeometryBit) != 0u);
            if (probeSeesItem(n) != probeBefore) staleProbeGrid(GiStaleReason::Moved);
        }
        // THE GI HALF (SMOKE_FIX S12). Hiding or showing lit geometry changes
        // what the next solve sees, exactly like detaching it does (detachItem's
        // note) — so the caches go, ONCE for the whole subtree and on the EDGE
        // only: the mirror pushes visibility on change, and a push that moves
        // no GI bit (an empty node, an unlit helper, a subtree already hidden
        // by an ancestor) costs no re-solve.
        // ...AND THE BOX IT HAPPENED IN (G1), so that under a cascade chain only
        // the cascades that can SEE the item owe a re-voxelisation for its being
        // hidden or shown. The box is this node's own item's, which is right for
        // the overwhelmingly common case (one item hidden) and an UNDERSTATEMENT
        // for a subtree whose descendants reach further — so a subtree edge is
        // reported as "somewhere" and marks the chain, which is the safe
        // direction. (Round-2 F2: the first cut keyed this on `!n.node`, which is
        // never true — every node in `mNodes` carries one — so no hide or show
        // ever carried a box at all.)
        if (giChanged) {
            // ...THROUGH THE VISIBILITY DOOR (DRAG-1, RENDER_AUDIT I-2), which
            // is the same invalidation minus the destruction generation:
            // hiding a thing destroys nothing, and charging it as a death made
            // a hide the most expensive single event in the pipeline — more
            // than deleting the same object.
            const bool subtree = n.node && n.node->numChildren() > 0;
            if (!subtree && n.item) {
                const Ogre::Aabb box = n.item->getWorldAabb();
                invalidateGiCaches(&box);
            } else {
                invalidateGiCachesListed(n.node ? subtreeItemBox(n.node) : Ogre::Aabb::BOX_NULL);   // (F3: the subtree's)
            }
        }
    } JAH_CATCH(mError, );
}

// ---- Lights ----
bool OgreScene::setLight(NodeId id, const LightDesc &d) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    if (postScene([=](OgreScene &s) { return s.setLight(id, d); })) return true;
    auto it = mNodes.find(id);
    if (it == mNodes.end()) { mError = "setLight: unknown node"; return false; }
    // A REFUSAL IS ATOMIC (SCRIPT-IN-ENGINE-1 2e e1; the audit's finding 4): the requested IES profile is CHECKED (found,
    // loaded: lightextras::loadProfile) BEFORE anything of the light changes - a false means NOTHING changed. Its refusal is
    // FINAL for the value (Engine.h, Scene::setLight): the failing request is remembered, and asked again it is refused in
    // the same words without a retry (never a per-frame retry). A directional or area light reads no profile.
    {
        Node &n = it->second;
        const std::string wantProfile =
            d.type == LightType::Spot || d.type == LightType::Point ? d.iesProfilePath : std::string();
        if (!wantProfile.empty() && wantProfile != n.lightProfilePath) {
            std::string err;
            if (wantProfile == n.lightProfileFailed) {
                mError = n.lightProfileError;
                return false;
            }
            if (!lightextras::loadProfile(mRoot, wantProfile, err)) {
                mError = "Scene::setLight: " + err;
                n.lightProfileFailed = wantProfile;
                n.lightProfileError = mError;
                return false;
            }
        }
    }
    JAH_TRY {
        // A LIGHT INJECTION WOULD READ THIS (DRAG-1 round 2, F5). The serial is
        // what tells the in-motion light tick that a cascade the scheduler
        // rebuilt no longer holds the scene's lights — see
        // VctCascade::injectedAtLightSerial. Bumped for the whole push rather
        // than for a measured change: this entry point is idempotent and the
        // mirror pushes it per frame, but only for lights the mirror believes
        // changed, and a spurious bump costs one extra cascade injection on the
        // next tick, while a missed one costs a stale bounce for a whole drag.
        ++mGiLightWriteSerial;
        Node &n = it->second;
        if (!n.light) {
            // The document's convention (IrisGL LightNode::getLightDir): lights shine
            // down their node's -Y. Ogre lights shine down -Z, so the light rides an
            // internal child node pitched -90 about X. Getting this wrong leaves every
            // scene lit near-horizontally: dark viewports and shadows nobody can see.
            n.lightNode = n.node->createChildSceneNode();
            n.lightNode->setOrientation(Ogre::Quaternion(Ogre::Radian(-Ogre::Math::HALF_PI), Ogre::Vector3::UNIT_X));
            n.light = mSceneMgr->createLight();
            SceneLightList::bindDocumentId(n.light, id);   // the light order's last tie (SceneLightList.cpp)
            n.lightNode->attachObject(n.light);
            recountNode(n);
            // Born HIDDEN on a hidden node (or under a hidden ancestor): the
            // visibility walk only reaches objects attached at the time, and
            // a host pushes visibility before it pushes the light.
            if (!n.shown) n.light->setVisible(false);
            if (std::find(mLightNodes.begin(), mLightNodes.end(), id) == mLightNodes.end())
                mLightNodes.push_back(id);   // the light index (see EnginePrivate.h)
        }
        Ogre::Light *L = n.light;
        switch (d.type) {
        case LightType::Directional: L->setType(Ogre::Light::LT_DIRECTIONAL); break;
        case LightType::Point:       L->setType(Ogre::Light::LT_POINT); break;
        case LightType::Spot:        L->setType(Ogre::Light::LT_SPOTLIGHT); break;
        // Area lights emit down the light's -Z, exactly like spot/directional,
        // so the -Y child-node convention below already orients them. EVERY
        // area light is LTC (PHOTON-7 stage 7-0, L5: the voxels, the cards and
        // the rays all evaluate the rectangle's LTC form factor, so the pixel
        // does too — the approximation and its mask are deleted).
        case LightType::Area:  L->setType(Ogre::Light::LT_AREA_LTC); break;
        }
        L->setDiffuseColour(toOgre(d.colour));
        L->setSpecularColour(toOgre(d.colour));
        // LIGHTING CHANNELS, light side. Free at the default (all ones), and
        // read by nothing at all unless the engine was built with
        // OGRE_CONFIG_ENABLE_FINE_LIGHT_MASK_GRANULARITY=ON — which
        // build-ogre.sh passes and guards on the installed OgreBuildSettings.h,
        // because a stale install turns this line into a silent no-op.
        L->setLightMask(Ogre::uint32(d.lightMask));
        // Ogre-Next cannot render shadows for area lights (and our shadow node
        // only lists directional/point/spot); never mark them casters.
        //
        // EVERY OTHER LIGHT CASTS WHAT ITS FLAG SAYS, a second directional too
        // (PHOTON-7 10-4 R8). The node's PSSM splits (slot 0) go to the first
        // casting directional in Ogre's sort and every further one takes a
        // focused map (OgreShadow.cpp). The sort is castShadows, then the
        // fork's shadow sort priority, then the light id (creation order, which
        // flips across a reload): the host's sun takes priority 1, so it holds
        // the splits on every frame, in every process.
        L->setCastShadows(d.type == LightType::Area ? false : d.castShadows);
        L->setShadowSortPriority(d.type == LightType::Directional && d.primaryDirectional ? 1u : 0u);
        if (d.type == LightType::Area) {
            L->setRectSize(Ogre::Vector2(std::max(d.rectWidth, 0.01f), std::max(d.rectHeight, 0.01f)));
            L->setDoubleSided(d.doubleSided);
            // HlmsPbs only pays for area lights in scenes that contain one
            // (the LightsAreaLtc shader property is gated on the
            // live light list), but the LTC/BRDF lookup textures must be
            // resident before an area light is drawn. Loading them reserves
            // a texture slot in every pass, so do it lazily, once, here —
            // never for scenes without area lights. The .dds files ship with
            // the staged Common material scripts (registerCommonResources).
            // The "once" flag lives in lightextras beside the area-light
            // budgets and is reset by its shutdown(): as a function-local
            // static it survived Engine destruction and the SECOND Engine's
            // area lights then rendered with no LTC matrix loaded.
            lightextras::armLtcMatrix(mRoot);
            // Ogre budgets ONE forward area light of each kind and silently
            // drops the rest — a scene's second area light renders nothing
            // until this runs. Same lazy arm point, same reasoning.
            lightextras::armAreaLightBudgets(mRoot);
            // ...AND EVERY PBS-FAMILY HOST HEARS IT NOW (PHOTON-7 stage 7, found by 7-6's arms): the relay runs
            // once a frame at a host's first read (tellEveryHlms), so a light set after this frame's relay left Atom's
            // host with the area light in its pass and no LTC matrix - the Atom twin's permutation compiled that frame
            // read an undeclared ltcMatrix and failed (gi.card_lamp_shadow_area's first frames, three permutations).
            tellEveryHlms(mRoot->getHlmsManager(), true);
        }
        // HlmsPbs divides the diffuse by pi (the Lambert BRDF), so a light of
        // intensity I is handed to it as I * pi: a sun of intensity I then lights
        // a facing surface of albedo a to radiance a * I, and a point light of
        // intensity I does the same at 1 m (the falloff below is 1 / d^2).
        L->setPowerScale(d.intensity * Ogre::Math::PI);
        if (d.type != LightType::Directional) {
            // THE ONE FALLOFF (IMAGE-1): inverse square from a source of radius
            // rSrc, windowed to zero at the authored range R — the fork's
            // JahBrdf `jahLightAttenuation`, which every consumer of a light's
            // falloff calls (the pixel, Forward+, the surface cache's cards,
            // Atom's hit decode, Photon's voxels). The
            // shader reads the attenuation vector as (R, rSrc, -, 1/R): Ogre's
            // range keeps its meaning (the Forward+ cut-off, the shadow far
            // plane, every reach box), its "linear" slot carries the source
            // radius and nothing reads the other two. An area light's slot
            // carries a disc of its rectangle's area; the LTC loops read only
            // the window (AreaLights_LTC_piece_ps.any's jahLightWindow).
            const float r = std::max(d.range, 0.01f);
            const float src =
                d.type == LightType::Area
                    ? std::sqrt(std::max(d.rectWidth, 0.01f) * std::max(d.rectHeight, 0.01f) /
                                Ogre::Math::PI)
                    : std::max(d.sourceRadius, 0.001f);
            L->setAttenuation(r, 1.0f, src, 0.0f);
        } else {
            // NO FALLOFF ON A DIRECTIONAL LIGHT. Ogre's default attenuation
            // (const 0.5, quad 0.5) is never used to SHADE a directional light,
            // so this is inert for the picture — it is set because anything that
            // integrates a directional light along a RAY reads it, and a
            // quadratic term over the tens of units such a ray travels crushes
            // the result to black. (Instant Radiosity was the first such
            // consumer and is gone; the voxel light injection's ray march and
            // the ray-query tier are the live ones.)
            L->setAttenuation(std::numeric_limits<Ogre::Real>::max(), 1.0f, 0.0f, 0.0f);
        }
        if (d.type == LightType::Spot) {
            // HALF ANGLE IN, FULL ANGLE OUT (LIGHTING_FIX fix 5 / F-S1).
            // `spotAngleDegrees` is the half angle — the document's meaning
            // since forever, and the one the editor's cone wire is built from —
            // while `setSpotlightRange` wants the full apex angle. Doubling here
            // is the whole of the fix: without it every spot rendered a cone
            // half the width of the wire drawn around it.
            //
            // Clamped to [1, 85] BEFORE doubling, i.e. a full cone in [2, 170].
            // 85 rather than 89: past ~90 of half angle
            // `getSpotlightTanHalfAngle()` runs away and Forward+ falls back to
            // its conservative OBB test for the light (OgreForwardClustered.cpp:
            // 632), and a >170 degree "spot" is a point light with extra cost.
            const float halfDeg = std::min(std::max(d.spotAngleDegrees, 1.0f), 85.0f);
            const float outerFull = 2.0f * halfDeg;
            const float innerFull =
                outerFull * (1.0f - std::min(std::max(d.spotSoftness, 0.0f), 0.99f));
            L->setSpotlightRange(Ogre::Degree(innerFull), Ogre::Degree(outerFull),
                                 std::max(d.spotFalloff, 0.0f));
        }

        // IES profile: assigned ONLY when the requested path actually changed.
        // This function runs for every light on every mirror sync (60 Hz), and
        // LightProfiles::build() recreates and re-uploads a GPU texture.
        //
        // What the renderer does with it: a profile shapes SPOT and POINT
        // lights, shadowed or not (the pass buffer's shadowed point loop reads
        // the profile row too: the fork's 800.PixelShader, PHOTON-7 10-4 R8),
        // and never directional or area lights.
        // (The profile was CHECKED before anything changed - the head of this function: here it is only assigned.)
        {
            const bool profileApplies =
                d.type == LightType::Spot || d.type == LightType::Point;
            const std::string wantProfile = profileApplies ? d.iesProfilePath : std::string();
            if (wantProfile != n.lightProfilePath) {
                std::string err;
                if (!lightextras::assignProfile(mRoot, L, wantProfile, err)) throw std::runtime_error(err);
                n.lightProfilePath = wantProfile;
                n.lightProfileFailed.clear();
                n.lightProfileError.clear();
            }
        }
        // THE LAMP-MAP CACHE'S PARAMETER INPUT (ENGINE_CACHE_POLICY_SPEC P3 item
        // 4). What a point/spot shadow map depends on, from this description:
        // the type (a point map is six faces, a spot one), the reach (the
        // shadow camera's far plane is the range) and the cone (a spot camera's
        // FOV is 1.2x the outer angle), and whether it casts at all. NOT the
        // colour, the intensity, the softness or the falloff — a shadow map is
        // depth, so a dimmer lamp casts the same shadow and a colour slider
        // re-renders nothing. The cache compares this key (with the light's
        // pose folded in) once a frame, so a direct caller pushing the same
        // description twice costs nothing either.
        {
            unsigned long long k = 1469598103934665603ull;      // FNV-1a
            const auto fold = [&k](const void *p, size_t bytes) {
                const unsigned char *b = static_cast<const unsigned char *>(p);
                for (size_t i = 0; i < bytes; ++i) { k ^= b[i]; k *= 1099511628211ull; }
            };
            const int type = int(d.type);
            const float spot = d.type == LightType::Spot ? d.spotAngleDegrees : 0.0f;
            fold(&type, sizeof type); fold(&d.range, sizeof d.range);
            fold(&spot, sizeof spot); fold(&d.castShadows, sizeof d.castShadows);
            n.lightShadowKey = k;
        }
        // A CACHED MAP MUST NOT DEPEND ON THE CAMERA THAT RENDERED IT: pin the
        // shadow camera's near plane for point and spot lights
        // (kShadowLampNearClip has the why). A directional light goes back to
        // Ogre's camera-following default — PSSM derives its splits from the
        // viewer and is never cached.
        L->setShadowNearClipDistance(d.type == LightType::Point || d.type == LightType::Spot
                                         ? kShadowLampNearClip : Ogre::Real(-1));
        // THE PROBE CACHE'S LIGHT INPUT (ENGINE_CACHE_POLICY_SPEC P7). A probe
        // capture is a lit render, so a light's colour, intensity, reach, cone,
        // shape, shadowing and channels all change what every probe would hold
        // — and a NEW light is the same statement. Keyed on exactly those
        // fields (not on the call: a direct caller may push the same
        // description twice). The
        // VOXEL half of the same edit is the host's: its GI signature hashes
        // these parameters too, so the voxels re-inject on the drag cadence and
        // re-solve once on settle.
        //
        // ...AND THE VOXEL HALF IS THE ENGINE'S OWN SINCE U0 3c (the scheduler, planGi): the same fold over what the
        // injection reads — not the shadowing, the channels or the cookie, which a re-solve would not change — is
        // the lamp's GI key, and a new key (or a new lamp) is a lamp event. Its pose key is seeded here too: the
        // drained change set compares a named lamp's pose against it.
        {
            unsigned long long gk = 1469598103934665603ull;
            const auto gfold = [&gk](const auto &v) {
                const unsigned char *b = reinterpret_cast<const unsigned char *>(&v);
                for (size_t i = 0; i < sizeof v; ++i) { gk ^= b[i]; gk *= 1099511628211ull; }
            };
            gfold(int(d.type)); gfold(d.colour.r); gfold(d.colour.g); gfold(d.colour.b); gfold(d.intensity);
            gfold(d.range); gfold(d.spotAngleDegrees); gfold(d.spotSoftness); gfold(d.spotFalloff);
            gfold(d.rectWidth); gfold(d.rectHeight); gfold(d.doubleSided);
            for (char c : d.iesProfilePath) gfold(c);
            if (!n.lightGiKnown || gk != n.lightGiKey) {
                n.lightGiKey = gk;
                n.lightGiKnown = true;
                listLampChange(n);   // its region: the old sphere and the new (PHOTON-7 stage 3)
            }
            if (!n.lightPoseKnown && n.lightNode) {
                n.lightPos = n.lightNode->_getDerivedPositionUpdated();
                n.lightRot = n.lightNode->_getDerivedOrientationUpdated();
                n.lightPoseKnown = true;
            }
        }
        {
            unsigned long long k = 1469598103934665603ull;      // FNV-1a
            const auto foldBits = [&k](const void *p, size_t n) {
                const unsigned char *b = static_cast<const unsigned char *>(p);
                for (size_t i = 0; i < n; ++i) { k ^= b[i]; k *= 1099511628211ull; }
            };
            const auto fold = [&](const auto &v) { foldBits(&v, sizeof v); };
            fold(int(d.type)); fold(d.colour.r); fold(d.colour.g); fold(d.colour.b);
            fold(d.intensity); fold(d.range); fold(d.spotAngleDegrees); fold(d.spotSoftness);
            fold(d.spotFalloff); fold(d.castShadows); fold(d.rectWidth); fold(d.rectHeight);
            fold(d.doubleSided); fold(d.lightMask);
            foldBits(d.iesProfilePath.data(), d.iesProfilePath.size());
            if (k == 0ull) k = 1ull;                             // 0 means "never pushed"
            if (k != n.lightProbeKey) {
                n.lightProbeKey = k;
                staleProbeGrid(GiStaleReason::Light);
            }
        }
        // Lights shine down their node's -Y once attached (document convention).
        return true;
    } JAH_CATCH(mError, false);
}

// THE ONE WAY A NODE'S LIGHT IS DESTROYED (PHOTON-7 stage 3's read F1): removeLight and releaseNode (the mirror deletes a
// lamp node with removeNode) both come here, so every path that destroys a light LISTS ITS GONE SPHERE (the changed-
// region list: while the light still is) - the list is how the GI hears of a lamp (PHOTON-7 stage 4).
void OgreScene::destroyNodeLight(NodeId id, Node &n) {
    if (!n.light) return;
    listLampChange(n, true);
    // Untied from every cached shadow map first: a fixed light is dereferenced by its node on every update
    // (releaseShadowLamp).
    if (mEngine) mEngine->releaseShadowLamp(this, n.light);
    n.light->detachFromParent();
    mSceneMgr->destroyLight(n.light);
    n.light = nullptr;
    mLightNodes.erase(std::remove(mLightNodes.begin(), mLightNodes.end(), id), mLightNodes.end());
    ++mLightsRemoved;
}

bool OgreScene::removeLight(NodeId id) {
    if (postScene([=](OgreScene &s) { return s.removeLight(id); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::removeLight");
    auto it = mNodes.find(id);
    if (it == mNodes.end() || !it->second.light) return false;
    JAH_TRY {
        destroyNodeLight(id, it->second);
        recountNode(it->second);
        // A recreated light starts with no profile: forget what the dead one
        // carried, or the next setLight would skip re-assigning it.
        it->second.lightProfilePath.clear();
        it->second.lightProfileFailed.clear();
        it->second.lightProfileError.clear();
        it->second.lightGiKnown = it->second.lightPoseKnown = false;
        if (it->second.lightNode) { mSceneMgr->destroySceneNode(it->second.lightNode); it->second.lightNode = nullptr; }
        // A VANISHED LIGHT MUST STOP BOUNCING — and that is a re-INJECTION over
        // the voxels that are already there, never a re-voxelisation: not one
        // voxel's albedo changed (G1). The `false` says so, and under a cascade
        // chain it really does cost zero rebuilds: nothing marks a cascade, the
        // dirty path finds nothing marked, and it re-injects every cascade at
        // the full bounce count instead. Instant Radiosity's by-pointer caches
        // and the single arm's reuse rule are unaffected.
        invalidateGiCaches(nullptr, false);
        // Its cached maps need nothing: the lamp leaves the cache's light list,
        // so the next frame releases its slot in every shadow-node instance.
        it->second.lightShadowKey = 0;
        return true;
    } JAH_CATCH(mError, false);
}

Ogre::SceneManager *OgreScene::sceneManager() const { return mSceneMgr; }

// The light behind a node id, and the id behind a light. The reverse lookup is
// a linear walk on purpose: it runs once per shadow map per status readback (at
// most 19 entries), never per frame, and a second index would be one more thing
// releaseNode has to keep honest.
Ogre::Light *OgreScene::ogreLight(NodeId node) const {
    auto it = mNodes.find(node);
    return it == mNodes.end() ? nullptr : it->second.light;
}

NodeId OgreScene::nodeOfLight(const Ogre::Light *light) const {
    if (!light) return 0;
    for (const auto &entry : mNodes)
        if (entry.second.light == light) return entry.first;
    return 0;
}

void OgreScene::destroy() {
    if (!mSceneMgr) return;
    mDestroying = true;
    JAH_TRY {
        // THE SURFACE CACHE BEFORE EVERYTHING, and the order is not tidiness.
        // It holds a CAMERA in this SceneManager, a workspace over this
        // manager and five resident atlases; the manager and every camera in it
        // die further down this function, and a workspace whose SceneManager
        // has gone is a dangling update. The spike this replaced had a stronger
        // version of the same rule (its scratch Item LINKED this scene's
        // datablocks, so a late teardown took `~HlmsDatablock`'s linked-
        // renderable assert) and the regression case that proved it — the exit
        // code after a passing suite — still guards the order.
        mPhoton.releaseSurfaceCache();
        // THE RAY TIER'S STRUCTURES FOR THIS SCENE, FIRST. They are keyed by
        // this object's ADDRESS and they hold MeshPtrs, so leaving them behind
        // would pin this scene's geometry for the process's life and let the
        // next scene allocated at the same address inherit a TLAS built for
        // someone else's items. Defined in OgreRayQuery.cpp — like every other
        // line of the tier — so no TU without Vulkan ever sees it.
        forgetRayQuery();
        // THE GPU SCENE'S TABLES, with the ray tier and for the same two
        // reasons: they are `UavBufferPacked`s, which must be destroyed while
        // this tree's VaoManager is alive, and the mesh table HOLDS MeshPtrs —
        // and a MeshPtr outliving Root throws in VaoManager (trap 1).
        mGpuScene.destroy();
        // ATOM'S: the caster cut's list and its pass state (the stats ring retires through
        // the device's window), with the tables they read; the Atom view's Buckets table.
        mAtom.release();
        // FIRST, before anything else in this scene goes: the overlay system's
        // render-queue listener is registered on THIS SceneManager, and the
        // teardown order the component needs is
        // removeRenderQueueListener -> destroy scenes -> delete OverlaySystem
        // -> delete Root (OgreOverlayHud.cpp's header).
        hud::detach(mSceneMgr);
        // THE HIT DECODE'S DRAWS (PHOTON-HIT-SHADE-1): HlmsAtom-owned objects in
        // this SceneManager's memory, so they die before it does.
        forgetSceneDecodes(mSceneMgr);
        // THE PHOTON VIEW'S DRAWABLES: Ogre's visualizers switched off on their
        // (still live) GI arms and the cards' quads destroyed, all through this
        // manager — before teardownGi deletes the arms.
        releasePhotonView();
        mPhoton.teardownGi();   // VPL lights die while the SceneManager is still alive
        // The atmosphere destroys its Rectangle2D THROUGH the SceneManager, so it
        // has to go while that is still alive (teardown law: components, then the
        // manager).
        destroyAtmosphere();
        // Before the nodes: PlanarReflections holds raw Renderable pointers, and
        // it destroys its own cameras through the SceneManager. It also has to
        // leave this scene's binding and every HlmsPbs host, which its destructor
        // (like PhotonVoxelLighting's) does not do.
        teardownPlanar();
        destroySky();   // also unbinds + destroys the reflection cubemap
        destroyEnvironmentDome();
        destroyGrid();
        for (auto &kv : mNodes) releaseNode(kv.first, kv.second);
        owesNamesFull(kNameAll);
        mNodeById.clear();
        mNodes.clear();
        mInterpNodes.clear(); mInterpStale.clear(); mInterpRecs.clear(); mInterpStaleRecs.clear(); mInterpRecsValid = false;
        mMobilityCounts = MobilityStatus();   // every node gone: the totals with them
        mRigCounts = RigStats();
        mSkeletonRefs.clear();
        mParticleNodeIds.clear();
        mStreamedByNode.clear();
        mShareSources.clear();
        mFactsDirty = true;
        mNodeByOgreId.clear();
        mBoneRiderIds.clear();
        mReflectorsToArm.clear();
        mFactsDirty = true;
        mPublished.reset(PublishedFrame());
        // The helper overlay queue's depth anchor: an entity in this
        // SceneManager's memory manager, so it dies before the manager does.
        releaseQueueDepthAnchor();
        for (auto &kv : mMaterials) {
            destroyCullTwins(kv.second);   // every Item is gone; twins before masters
            Ogre::Hlms *hlms = hlmsFor(kv.second);
            if (Ogre::HlmsDatablock *db = hlms->getDatablock(Ogre::IdString(kv.second.datablockName))) {
                forgetDecodeTwinOf(db);   // its decode twin dies first (HlmsAtom.h)
                hlms->destroyDatablock(Ogre::IdString(kv.second.datablockName));
            }
        }
        mMaterials.clear();
        for (auto &kv : mTextures) releaseTextureRec(kv.second);
        mTextures.clear();
        mTextureIndex.clear();
        Ogre::MeshManager &mm = Ogre::MeshManager::getSingleton();
        for (auto &kv : mMeshes) {
            kv.second.mesh.reset();
            if (mm.resourceExists(kv.second.name)) mm.remove(kv.second.name);
        }
        mMeshes.clear();
        mMeshIdByOgreMesh.clear();
        mCardsByMesh.clear();
        mRoot->destroySceneManager(mSceneMgr);
        // AFTER the SceneManager, deliberately. Particle definitions are freed
        // only by ~ParticleSystemManager2 (there is no destroyParticleSystemDef),
        // and a definition is a Renderable linked to its datablock —
        // ~HlmsDatablock asserts on any renderable still holding it. So the
        // definitions must die first; then these datablocks, which belong to the
        // process-wide HlmsManager and would otherwise outlive the scene
        // forever. mParticleDatablocks covers every def this scene created,
        // whether it ended on a node or in the recycling pool.
        {
            auto *hlmsUnlit = mRoot->getHlmsManager()->getHlms(Ogre::HLMS_UNLIT);
            for (auto &kv : mParticleDatablocks) {
                if (hlmsUnlit->getDatablock(Ogre::IdString(kv.second)))
                    hlmsUnlit->destroyDatablock(Ogre::IdString(kv.second));
            }
            mParticleDatablocks.clear();
            mParticleDefPool.clear();
        }
    } JAH_CATCH(mError, );
    FogHlmsListener::unregisterScene(mPassRecord);   // the manager is gone: the scene's own record
    mLightList.reset();
    mSceneMgr = nullptr;
}

void OgreScene::detachItem(NodeId id, Node &n) {
    if (n.item) noteRasterChange();   // (REDS-C8 ruling 17'' (b): an item leaves the picture)
    // BEFORE the Item dies: PlanarReflections keeps a raw Renderable* and its
    // header says "You must call removeRenderable before destroying the
    // Renderable". The reflector FLAG survives in mReflectors, so a node that is
    // given a new mesh re-arms in attachMesh.
    if (n.item) disarmReflector(id, n);
    // AND BEFORE IT LEAVES ITS NODE: skeleton sharing (AVATAR_RIG_PERF_SPEC
    // §3.3). `detachFromParent()` below ends in
    // `mSkeletonInstance->setParentNode(nullptr)` (OgreMovableObject.cpp:155),
    // and on a SLAVE that instance is the MASTER's — the whole character would
    // render at the origin from the next frame. So a slave stops sharing first
    // (getting its own instance, posed and re-parented), and a master hands
    // every slave back its own instance before its Item goes anywhere. The
    // pairing is NOT kept: the host re-arms sharing on its next sync, which is
    // the same shape the mirror already has for every other engine-side fact.
    // AND the riders on THIS node's bones (AVATAR_RIG_PERF_SPEC §4): a TagPoint
    // points into a Bone of the Item's SkeletonInstance, which is about to be
    // destroyed. They land under the scene root at the pose they last rendered
    // with; the host re-arms them on its next sync, exactly as it re-arms a
    // share.
    if (n.item && !n.boneRiders.empty()) releaseBoneRiders(id, n);
    if (n.item && (n.shareSource || !n.shareFollowers.empty())) {
        releaseShareFollowers(id, n);
        if (n.shareSource) {
            auto sit = mNodes.find(n.shareSource);
            unshareFollower(id, n, sit == mNodes.end() ? nullptr : &sit->second);
        }
    }
    // ANY Item, not just one with a mesh reference. It used to be
    // `n.item && n.meshRef`, so an Item whose bookkeeping had been lost — a
    // throw between createItem and the meshRef assignment is enough — was
    // ORPHANED: still attached to the scene node, still drawing, with the next
    // attach overwriting the only pointer to it. An engine that cannot destroy
    // a renderable it created has no way back to one-item-per-node.
    if (n.item) {
        // Only GI-participating (lit) geometry invalidates — detaching a selection
        // outline or wire overlay must not trigger a re-voxelize. BEFORE the
        // destroy: the voxelizer/IR hold raw pointers into the dying geometry.
        // ...WITH THE BOX IT IS LEAVING (G1): under a cascade chain only the
        // cascades whose own box intersects this one owe a re-voxelisation for
        // its going — a prop deleted at the far end of a scene costs the near
        // cascades nothing (`markDirtyCascadesPending`).
        if (n.item->getVisibilityFlags() & kGiGeometryBit) {
            const Ogre::Aabb gone = n.item->getWorldAabb();
            invalidateGiCaches(&gone);
        }
        // An UNLIT item the probes capture (P7): leaving the scene is a probe
        // input and nothing else — no voxel ever held it.
        else if (probeSeesItem(n)) staleProbeGrid(GiStaleReason::Moved);
        unindexItemNode(n);   // the item walk: a caster leaving is a change
        // THE MESH TABLE'S REFERENCE, before the Item that held it dies.
        if (n.gpuMeshSlot != 0xFFFFFFFFu) {
            releaseGpuMesh(n.item->getMesh().get());
            n.gpuMeshSlot = 0xFFFFFFFFu;
        }
        // A CULL TWIN this Item wore may be worn by nothing now (CULL-MODE-2).
        noteTwinsLetGo(n.item);
        n.item->detachFromParent(); mSceneMgr->destroyItem(n.item); n.item = nullptr;
        recountNode(n);
        // AND THE CLIPS (S16, SMOKE_FIX_SPEC_2026_09_11 §1.1). The
        // SkeletonInstance belongs to the Item and has just died with it, while
        // every ClipRec this node holds is a set of raw float*s into that
        // instance's per-animation weight arrays plus an index into its
        // animation list. The host's very next act after a re-attach is a state
        // push (the mirror disables everything before re-attaching), which used
        // to write through all of those and then subscript an animation list
        // with nothing in it: a use-after-free write and a SIGABRT, from
        // nothing worse than a material swap on a rigged node. The clips come
        // back the way a share does — the host re-attaches them, and
        // attachClips' idempotency set is empty again, so they really do.
        ++n.rigGeneration;
        dropNodeClips(id);
    }
    n.meshRef = 0; n.materialRef = 0;
}

// Pose FOLLOWING (followSkeleton) is bookkeeping plus one copy per frame. The
// pairing is INTENT and survives the Items: an editor re-attaches geometry all
// the time — a material change, a mesh swap — and a silhouette that follows a
// character must come back posed, not frozen at bind. Nothing has to be undone
// when an Item dies (no shared Ogre state), so only node destruction drops it.
void OgreScene::dropSkeletonFollowers(NodeId id, Node &n) {
    for (NodeId followerId : n.skeletonFollowers) {
        auto fit = mNodes.find(followerId);
        if (fit != mNodes.end() && fit->second.skeletonSource == id)
            fit->second.skeletonSource = 0;
    }
    n.skeletonFollowers.clear();
    if (n.skeletonSource) {
        auto sit = mNodes.find(n.skeletonSource);
        if (sit != mNodes.end()) {
            auto &list = sit->second.skeletonFollowers;
            list.erase(std::remove(list.begin(), list.end(), id), list.end());
        }
        n.skeletonSource = 0;
    }
}

size_t OgreScene::itemCount(NodeId id) const {
    JAH_SYNC_GETTER("Scene::itemCount");
    auto it = mNodes.find(id);
    if (it == mNodes.end() || !it->second.node) return 0;
    size_t n = 0;
    Ogre::SceneNode *sn = it->second.node;
    for (size_t i = 0; i < sn->numAttachedObjects(); ++i)
        if (dynamic_cast<Ogre::Item *>(sn->getAttachedObject(i))) ++n;
    return n;
}

void OgreScene::releaseNode(NodeId id, Node &n) {
    // Order: renderable off the node -> item (drops the datablock link and one
    // mesh ref) -> datablock -> node -> our mesh ref -> the mesh itself.
    releaseBillboards(n);
    // The particle INSTANCE dies with the node; the definition cannot be
    // destroyed at all (no such API) and returns to the recycling pool, hidden.
    releaseParticleSystem(n);
    // A destroyed node stops being a reflector for good (unlike detachItem,
    // which only swaps the mesh) — drop the actor AND the flag, before the Item
    // the component tracks by raw pointer dies.
    disarmReflector(id, n);
    mReflectors.erase(id);
    mReflectorsToArm.erase(std::remove(mReflectorsToArm.begin(), mReflectorsToArm.end(), id), mReflectorsToArm.end());
    mFactsDirty = true;   // a released node leaves the facts (U3 stage 3)
    // The GI side is told about the box the node occupied BEFORE the Item dies (its world AABB is read here).
    // invalidateGiCaches frees nothing: it notes the box for the cascades now and requests the cache
    // invalidation — at once, or once at the end of an open Scene::beginStructureEdit (the mirror's sync).
    if (n.mesh || (n.item && (n.item->getVisibilityFlags() & kGiGeometryBit))) {
        // The box it occupied, where there is one (G1) — see detachItem.
        if (n.item && (n.item->getVisibilityFlags() & kGiGeometryBit)) {
            const Ogre::Aabb gone = n.item->getWorldAabb();
            invalidateGiCaches(&gone);
        } else {
            invalidateGiCaches();
        }
    }
    else if (probeSeesItem(n))
        staleProbeGrid(GiStaleReason::Moved);   // an unlit item the probes captured (P7)
    // The node is going away for good, so its pose-following pairings go with
    // it (detachItem does NOT: an Item swap keeps them, so a re-attached
    // character still drags its silhouette along).
    dropSkeletonFollowers(id, n);
    // ...and the SHARING pairings, which unlike the pose-following ones are
    // live Ogre state: a master's node dying under its slaves would leave them
    // reading a recycled SoA slot through Bone::_setNodeParent's raw pointer.
    // (detachItem above has usually done this already; a node with no Item at
    // all still has to have its bookkeeping dropped.)
    dropShareFollowers(id, n);
    // The node's own tag, and anything riding its bones (detachItem above has
    // usually done the second half; a node with no Item never had one).
    releaseBoneTag(id, n, 0);
    releaseBoneRiders(id, n);
    unindexItemNode(n);   // always: the node is going away, and its pointer with it
    // THE MESH TABLE'S REFERENCE goes with the Item, exactly as in detachItem
    // (REMOVECHILD-LEAK-1): this path destroyed the Item and kept its reference,
    // so a node REMOVED from the document (removeChild -> the mirror's eviction
    // -> removeNode) left the GPU scene's mesh entry, its DAG and its MeshPtr
    // alive for the life of the scene — measured: 625 items of one DAG mesh
    // removed, no "mesh released" (atom.coverage_trace's W3 arm).
    if (n.item && n.gpuMeshSlot != 0xFFFFFFFFu) {
        releaseGpuMesh(n.item->getMesh().get());
        n.gpuMeshSlot = 0xFFFFFFFFu;
    }
    if (n.item)  { noteTwinsLetGo(n.item);   // a twin it wore may be free (CULL-MODE-2)
                   n.item->detachFromParent();  mSceneMgr->destroyItem(n.item);   n.item = nullptr;
                   ++mChangeStats.itemsDestroyed; }
    n.meshRef = 0; n.materialRef = 0;
    // The internal light child must go before the reparent loop below would leak it to root.
    if (n.light) destroyNodeLight(id, n);
    if (n.lightNode) { mSceneMgr->destroySceneNode(n.lightNode); n.lightNode = nullptr; }
    // Same for the decal's internal child. Note releaseDecal only tears the
    // objects down; the SceneManager's atlas bindings are refreshed by the
    // caller (removeNode) once, after the node is gone.
    releaseDecal(n);
    if (n.node) {   // children survive: re-parent them to the root
        Ogre::SceneNode *root = mSceneMgr->getRootSceneNode(Ogre::SCENE_DYNAMIC);
        while (n.node->numChildren() > 0) {
            Ogre::Node *c = n.node->getChild(0);
            n.node->removeChild(c); root->addChild(c);
        }
    }
    if (!n.datablockName.empty()) {
        auto *hlmsPbs = mRoot->getHlmsManager()->getHlms(Ogre::HLMS_PBS);
        if (Ogre::HlmsDatablock *db = hlmsPbs->getDatablock(Ogre::IdString(n.datablockName))) {
            forgetDecodeTwinOf(db);   // its decode twin dies first (HlmsAtom.h)
            hlmsPbs->destroyDatablock(Ogre::IdString(n.datablockName));
        }
        n.datablockName.clear();
    }
    if (n.node) { mSceneMgr->destroySceneNode(n.node); n.node = nullptr; }
    n.mesh.reset();
    if (!n.meshName.empty()) {
        Ogre::MeshManager &mm = Ogre::MeshManager::getSingleton();
        if (mm.resourceExists(n.meshName)) mm.remove(n.meshName);
        n.meshName.clear();
    }
}

Ogre::SceneNode *OgreScene::node(NodeId id) const {
    auto it = mNodes.find(id);
    return it == mNodes.end() ? nullptr : it->second.node;
}

NodeId OgreScene::track(const Node &n, NodeId id) {
    Node &rec = mNodes[id] = n;
    rec.selfId = id;
    mNodeById.set(id, &rec);
    if (rec.node) {
        rec.ogreId = rec.node->getId();
        mNodeByOgreId.set(rec.ogreId, &rec);
        // Born with the EFFECTIVE state of wherever it hangs: a node created
        // (or adopted) under a hidden parent is hidden until that parent shows.
        rec.shown = rec.visible && inheritedShown(rec.node);
    }
    return id;
}

void OgreScene::addObjectCounts(ObjectCounts &out) const {
    // Registry sizes, not Ogre object counts: these are the ids this boundary
    // has handed out and still honours. That is deliberately the leak-relevant
    // number — a record kept after its document node died holds the Ogre
    // object alive too, and a record freed while the Ogre object leaked would
    // be a different (and louder) bug.
    out.nodes     += unsigned(mNodes.size());
    out.meshes    += unsigned(mMeshes.size());
    out.materials += unsigned(mMaterials.size());
    out.textures  += unsigned(mTextures.size());
}

// ---------------------------------------------------------------------------
// HARDWARE RAY TRACING, RESOLVED (NO-RAY-CUT-1 stage 2: no switch)
// ---------------------------------------------------------------------------
// The only question any ray-consuming stage asks: the DEVICE's answer
// (Engine::rayQueryAvailable). Nothing in the document or the process can move
// it; a rendering device without ray query is refused on every path that makes
// it (OgreEngine::refuseRaylessDevice), so false is the headless engine.
bool OgreScene::rayTracingResolved() const {
    JAH_SYNC_GETTER("Scene::rayTracingResolved");
    return mEngine && mEngine->rayQueryAvailable();
}


// ---------------------------------------------------------------------------
// SURFACE-CACHE phase 2 — the cache's frame, and its two readbacks
// ---------------------------------------------------------------------------
//
// WHERE THIS RUNS AND WHY. Once per DRAWN scene from `renderOneFrame`, right
// after `applyPendingGi` — so a material edit or a light write has already
// bumped the signatures the cache compares — and before Root's frame. It
// PLANS (residency, invalidation, this frame's batch); the capture executes
// inside Root's frame, after `updateSceneGraph`, as the first workspace in the
// manager's list (OgreSurfaceCache.cpp, makeWorkspace — the shadow fix).
// THE CARDS' SCENE FACTS (PhotonComponent::updateSurfaceCache, OgreGi.cpp — the cache is Photon's,
// these are the scene's): the footprint, the cloud field and the ambient SH, and the candidates the card feed files.

void OgreScene::cardSceneFacts(CardSceneView &view) const {
    if (mCloudGiState.field) {
        const FogHlmsListener::CloudShadowState &cs = mCloudGiState;
        view.cloudField = cs.field;
        view.cloudMap[0] = cs.invTile;  view.cloudMap[1] = cs.strength;
        view.cloudMap[2] = cs.scroll[0]; view.cloudMap[3] = cs.scroll[1];
        view.cloudSun[0] = cs.sunThrow[0]; view.cloudSun[1] = cs.sunThrow[1];
        view.cloudSun[2] = cs.altitude;    view.cloudSun[3] = cs.invMuSun;
    }
    view.ambientSh = mLastAmbientSh;
    view.readerOwed = cardReaderOwed();
}

bool OgreScene::cardReaderOwed() const {
    // the route bits are RayQueryTier's AheadIds: kAheadReflect (bit 0) and kAheadGather (bit 5, its kGatherRouteBit);
    // the measuring arm shaders.aheadPassOff turns the ahead work off, this slot with it
    const unsigned readers = 1u | (1u << 5);
    return ((mRouteWantedLast & readers) != 0u || ((mRouteLanded & readers) != 0u && mCompleteness.incomplete)) &&
           !aheadPassOff();
}

void OgreScene::cardCandidateAt(uint32_t slot, CardSceneView &view, bool requestOffer) const {
    if (slot >= mItemNodes.size() || slot >= mCardFeed.filed.size() || !mCardFeed.filed[slot]) return;
    Node *n = mItemNodes[slot];
    if (!n || !n->item || !n->node || !n->shown) return;
    if (!(n->item->getVisibilityFlags() & kGiGeometryBit) || (n->item->getVisibilityFlags() & kMovableBit)) return;
    const std::vector<MeshCardDesc> *cards = mCardFeed.cardsOf[slot];
    if (!cards || cards->empty()) return;
    CardSceneView::Candidate c;
    c.node = n->selfId;
    c.itemSlot = n->itemSlot;
    c.item = n->item;
    c.sceneNode = n->node;
    c.material = n->materialRef;
    c.cards = cards;
    c.lodBounds = mCardFeed.boundsOf[slot];
    // After the scene graph (U4 stage 3: the cards plan in `engine.plan`) the cached box IS this frame's — and the
    // recomputing read would overwrite Ogre's SoA-derived transform with its scalar recompute, which the GPU
    // scene's table (composed from the SoA one) then disagrees with by an ulp.
    const bool fresh = !mBoxesCurrent && slot < mCardFeed.changedAt.size() &&
                       mCardFeed.changedAt[slot] + 1u >= mCardFeed.serial;
    c.box = fresh ? n->item->getWorldAabbUpdated() : n->item->getWorldAabb();
    (requestOffer ? view.requestCandidates : view.candidates).push_back(c);
}

void OgreScene::cardCandidates(const std::vector<uint32_t> &slots, CardSceneView &view) {
    std::vector<CardSceneView::Candidate> &out = view.candidates;
    view.itemSlots = unsigned(mItemNodes.size());
    view.cardFilings = mCardFeed.filings.load(std::memory_order_relaxed);
    out.reserve(slots.size());
    for (const uint32_t slot : slots) cardCandidateAt(slot, view, false);
    ++mCardFeed.serial;
}

// THE REQUEST-ONLY SLOT's OFFER (SHADER-SYSTEM-1 stage 7, item 2 (A); SurfaceCache::planRequestOnly): the items that can
// hold cards among kRequestSpan item slots from the slot's cursor, wrapping - a BOUNDED walk a frame, only while a card
// reader is owed and the slot's round is open (never the whole scene in a frame: ATOM-CPU-WALKS-1).
void OgreScene::cardRequestCandidates(size_t cursor, CardSceneView &view) {
    constexpr unsigned kRequestSpan = 64u;
    const size_t slots = mItemNodes.size();
    view.requestCandidates.clear();
    view.requestWalked = 0u;
    if (!slots) return;
    const unsigned span = unsigned(std::min<size_t>(kRequestSpan, slots));
    for (unsigned k = 0; k < span; ++k) cardCandidateAt(uint32_t((cursor + k) % slots), view, true);
    view.requestWalked = span;
}

/// THE CANDIDATE PREDICATE, and each clause is the statement the voxel side makes:
///   * `kGiGeometryBit` — a surface that BOUNCES light. It excludes the sky,
///     unlit overlays, line meshes, billboards, helpers and backdrops for free;
///   * NOT `kMovableBit` — a card set is a capture of a STILL surface (stored
///     lighting re-traced in place), and a mover - GI geometry in the voxel store
///     since PHOTON-7 stage 8A - moves out of every capture it would hold; its
///     bounce reaches the still cards through the store.
///   * `shown` — a hidden object photographs nothing.
///   * a baked card list — every skinned mesh, every line mesh and every model
///     opened without a bake has none, and gets none here.
///   * OPAQUE (PHOTON-GATHER-1d fix round) — a card records a surface's albedo,
///     normal and depth as the capture's prepass writes them, and a blended
///     (Fade/Blend/Glass) sub-item is not a surface the prepass holds: the
///     gather's F2 discard keeps it out, and the capture's own piece fills the
///     same hook. An item with ANY blended sub-item gets no cards; its bounce is
///     the voxels'.
/// The radius itself is the cache's; this decides who COULD be resident.
bool OgreScene::cardEligible(const Node &n) const {
    if (!n.item || !n.node || !n.shown) return false;
    if (!(n.item->getVisibilityFlags() & kGiGeometryBit) || (n.item->getVisibilityFlags() & kMovableBit)) return false;
    for (size_t si = 0; si < n.item->getNumSubItems(); ++si) {
        const Ogre::HlmsDatablock *db = n.item->getSubItem(si)->getDatablock();
        if (db && db->getBlendblock(false)->isAutoTransparent()) return false;
    }
    const std::vector<MeshCardDesc> *cards = meshCardsFor(n.item->getMesh().get());
    return cards && !cards->empty();
}

bool OgreScene::CardFeed::measure(uint32_t slot, const GpuInstance *now) const {
    return now && scene && slot < scene->mItemNodes.size() && scene->mItemNodes[slot] &&
           scene->cardEligible(*scene->mItemNodes[slot]);
}

void OgreScene::CardFeed::fileSlotFields(uint32_t slot, const GpuInstance *now, bool want) {
    (void)now;
    changedAt[slot] = serial;
    if (want && !filed[slot]) filings.fetch_add(1u, std::memory_order_relaxed);
    filed[slot] = want ? 1u : 0u;
    if (want) {
        const Node &n = *scene->mItemNodes[slot];
        const Ogre::Mesh *mesh = n.item->getMesh().get();
        cardsOf[slot] = scene->meshCardsFor(mesh);
        boundsOf[slot] = scene->lodBoundsFor(mesh);
    }
}

void OgreScene::CardFeed::gpuSlotChanged(uint32_t slot, const GpuInstance *now) {
    visits.fetch_add(1u, std::memory_order_relaxed);
    const bool want = measure(slot, now);
    if (slot >= filed.size()) growTo(size_t(slot) + 1u);
    fileSlotFields(slot, now, want);
}

bool OgreScene::CardFeed::gpuSlotChangedLane(uint32_t slot, const GpuInstance *now) {
    // ON A WORKER: the slot's own fields only (this share is the slot's one writer; the arrays were pre-sized — a slot
    // past them is the replay's, whole).
    if (slot >= filed.size()) return true;
    visits.fetch_add(1u, std::memory_order_relaxed);
    fileSlotFields(slot, now, measure(slot, now));
    return false;
}

bool PhotonComponent::readCardTexel(NodeId node, unsigned card, float u, float v, CardSample &out) {
    out = CardSample();
    if (!mSurfaceCache) return false;
    return mSurfaceCache->readTexel(node, card, u, v, out);
}

bool PhotonComponent::readCardRadiance(std::vector<CardRadiance> &out, unsigned long long &cacheFrame) {
    out.clear();
    cacheFrame = 0ull;
    if (!mSurfaceCache) return false;
    return mSurfaceCache->readRadiance(out, cacheFrame);
}

bool PhotonComponent::readCardFaceDemand(std::vector<CardFaceDemand> &out, unsigned long long &cacheFrame) {
    out.clear();
    cacheFrame = 0ull;
    if (!mSurfaceCache) return false;
    return mSurfaceCache->readFaceDemand(out, cacheFrame);
}

bool PhotonComponent::readCardAt(const Vec3 &world, const Vec3 &normal, CardSample &out,
                           NodeId onlyNode) {
    out = CardSample();
    if (!mSurfaceCache) return false;
    return mSurfaceCache->readAt(toOgre(world), toOgre(normal), out, onlyNode);
}

bool PhotonComponent::dumpCardAtlas(const std::string &prefix, std::string &err) {
    if (!mSurfaceCache) { err = "the surface cache is not built"; return false; }
    return mSurfaceCache->dump(prefix, err);
}

}}}  // namespace jahshaka::engine::detail

namespace jahshaka { namespace engine { namespace detail {
void OgreScene::bindEngine(OgreEngine *e) { mEngine = e; mIdentityEngine = e; }
// THE REST LAW's INPUT IS A COMPLETE FRAME (COLD-BOOT-1 item 3, the lead's ruling; PublishedFrame::Completeness): the frame
// just drawn was INCOMPLETE when its views drew a placeholder or skipped a pending draw (the render queue's counts since the
// last note, the surface cache's capture apart - a capture that met a pending shader is discarded on its own), a card
// reader was refused by its ray build in flight, or a material awaits its texture. Each term ends at a result: a landed or
// FAILED permutation (the fork counts neither: a failure is final), a landed or failed reader build (joinAhead), a texture
// resident or its load failed (the loader's fallback). The edge to complete bumps the serial (the demand change).
unsigned OgreScene::pictureTerms(unsigned long long *countsOut) const {
    unsigned long long counts[2] = { 0ull, 0ull };
    if (mSceneMgr) {
        const Ogre::RenderQueue *rq = mSceneMgr->getRenderQueue();
        unsigned long long capPh = 0ull, capSkip = 0ull;
        surfaceCacheAsyncDraws(mSceneMgr, capPh, capSkip);
        counts[0] = rq->getNumPlaceholderDraws() - capPh;
        counts[1] = rq->getNumPendingSkips() - capSkip;
    }
    if (countsOut) { countsOut[0] = counts[0]; countsOut[1] = counts[1]; }
    unsigned terms = 0u;
    terms |= counts[0] != mIncompleteDrawsSeen[0] ? 1u : 0u;
    terms |= counts[1] != mIncompleteDrawsSeen[1] ? 2u : 0u;
    terms |= mPhoton.materialsAwaitingTexture() > 0u ? 8u : 0u;
    return terms;
}

void OgreScene::noteFrameCompleteness() {
    unsigned long long counts[2] = { 0ull, 0ull };
    unsigned terms = pictureTerms(counts);
    // (a route refused for its LANDED SET - P3 - owes its term as a build in flight does)
    terms |= rayBuildRefusedPending() || mRouteWanted != 0u ? 4u : 0u;
    // (bit 5 = 32: a ray job refused its dispatch, or JAH_RQ_INIT a ray, for an undefined input - GATHER-HANG-1 stage 2.
    // THE TERMS FROM 8 UP ARE FOUR, EACH ITS OWN BIT, KEPT ALL FOUR BY WHOEVER LANDS SECOND: 8 a material awaiting its
    // texture, 16 the test hold, 32 this, 64 SHADER-SYSTEM-1-7's compute dispatch deferred - Types.h Completeness::terms)
    terms |= rayInputRefused() ? 32u : 0u;
    // (the TEST term: the door frames.incompleteHold - a frame turning incomplete with no demand change)
    terms |= mEngine && mEngine->armRegistry().on(ArmId::FrameIncompleteHold) ? 16u : 0u;
    // A COMPUTE DISPATCH DEFERRED (SHADER-SYSTEM-1 7a; bit 6 - bit 5 is a ray job's refused dispatch, GATHER-HANG-1): an
    // asynchronous scene's dispatch the fork deferred to the background compiler since the last note (the atmosphere's
    // tables, the convolution, the lighting arm), or one still owed its retry. The frame drew without that work.
    const unsigned long long deferrals = (mAtmosphere ? mAtmosphere->deferredUpdates() : 0u) + mIblDeferrals +
                                         mPhoton.giDeferrals();
    const bool deferralOwed =
        (mAtmosphere && mAtmosphere->tablesPending()) || mIblPending || mPhoton.giDeferralOwed();
    terms |= (deferrals != mDispatchDeferralsSeen || deferralOwed) ? 64u : 0u;
    mDispatchDeferralsSeen = deferrals;
    mIncompleteDrawsSeen[0] = counts[0];
    mIncompleteDrawsSeen[1] = counts[1];
    // THE ROUTES' SETS (P3): the frame just drawn's measure latched for this frame's doors; the ahead pass ends with
    // the last owed route (zero cost at rest: no listener, no ahead hash)
    mRouteWantedLast = mRouteWanted;
    mRouteNotReadyLast = mRouteNotReady;
    mAheadPassMissingLast = mAheadPassNotReady != 0ull;
    if (mSceneMgr && !(mRouteWanted & mRouteAheadPassBits) &&
        mSceneMgr->getRenderQueue()->getAheadListener() == &gRouteAhead)
        mSceneMgr->getRenderQueue()->setAheadListener(nullptr);
    mRouteWanted = mRouteNotReady = mRouteAheadPassBits = 0u;
    mAheadPassNotReady = 0ull;
    const bool incomplete = terms != 0u;
    if (mCompleteness.incomplete && !incomplete) ++mCompleteness.completionSerial;
    mCompleteness.incompleteFrames = incomplete ? mCompleteness.incompleteFrames + 1ull : 0ull;
    mCompleteness.incomplete = incomplete;
    mCompleteness.terms = terms;
}

void OgreScene::noteRouteAheadWanted(unsigned routeBit, bool aheadPass) {
    mRouteWanted |= routeBit;
    if (!aheadPass || aheadPassOff()) return;
    mRouteAheadPassBits |= routeBit;
    if (mSceneMgr && !mSceneMgr->getRenderQueue()->getAheadListener())
        mSceneMgr->getRenderQueue()->setAheadListener(&gRouteAhead);
}

void OgreScene::noteRouteNotReady(unsigned routeBits, unsigned long long notReady) {
    if (notReady) mRouteNotReady |= routeBits;
}

void OgreScene::noteAheadPass(size_t, size_t notReady) { mAheadPassNotReady += notReady; }

bool OgreScene::routeSetBuilt(unsigned routeBit, bool aheadPass) const {
    if (aheadPassOff()) return true;   // (the arm: the landing as before P3)
    return (mRouteWantedLast & routeBit) && !(mRouteNotReadyLast & routeBit) && !(aheadPass && mAheadPassMissingLast);
}

bool OgreScene::aheadPassOff() const { return mEngine && mEngine->armRegistry().on(ArmId::AheadPassOff); }

unsigned long long OgreScene::aheadPassesPrepared() const {
    return mSceneMgr ? mSceneMgr->getRenderQueue()->getNumAheadPasses() : 0ull;
}
}}}   // namespace jahshaka::engine::detail

namespace jahshaka { namespace engine { namespace inspect {
// THE TEST DOOR (EngineInspect.h): the engine's own record of a host's pushes, for the fixtures alone.
const SceneEcho *scene(const Scene *s) { return dynamic_cast<const SceneEcho *>(s); }
const ViewEcho *view(const View *v) { return dynamic_cast<const ViewEcho *>(v); }
const EngineEcho *engine(const Engine *e) { return dynamic_cast<const EngineEcho *>(e); }
}}}   // namespace jahshaka::engine::inspect

namespace jahshaka { namespace engine {
// SCENE's DEFAULT VERB BODIES, OUT OF LINE (ENGINE-HEADERS-1 call 8): a verb OgreScene does not override keeps its
// default here, so Engine.h needs none of its types complete.
bool Scene::atomDrawOn() const { return false; }

void Scene::setPhotonView(PhotonView view) { (void)view; }

void Scene::setGatherTuning(const GatherTuning &) {}
}}  // namespace jahshaka::engine
