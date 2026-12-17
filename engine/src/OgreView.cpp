// OgreView: a render target (window or RTT) plus the compositor workspace and
// camera that draw a scene into it.
#include "EnginePrivate.h"
#include "HlmsAtom.h"
#include "ReflectChainRules.h"
#include "RenderScaleLaw.h"   // the render scale's clamp (UPSCALER-U1)

// The inset's letterbox rectangle is written straight onto its scene pass'
// DEFINITION (chain::PipHandles::scenePass) between frames — Ogre re-reads it
// on every execute, so that is a live viewport change with no rebuild.
#include <Compositor/Pass/PassScene/OgreCompositorPassSceneDef.h>
#include <Compositor/Pass/PassClear/OgreCompositorPassClearDef.h>
// resetExposureHistory reaches the SEED PASS INSTANCE (not just its definition):
// the clear colour Vulkan actually uses lives in the pass' RenderPassDescriptor,
// and "run once more" is a call on the instance.
#include <Compositor/OgreCompositorNode.h>
#include <Compositor/Pass/OgreCompositorPass.h>
#include <Compositor/Pass/PassScene/OgreCompositorPassScene.h>
#include <OgreHlmsCompute.h>
#include <OgreHlmsManager.h>
#include <OgreViewport.h>
#include <OgreCamera.h>
#include <OgreRenderPassDescriptor.h>
#include <OgreResourceTransition.h>
#include <OgreRenderSystem.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include "jahshaka/engine/Camera.h"
#include "jahshaka/engine/Culling.h"
#include "jahshaka/engine/FrameInput.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Math.h"
#include "jahshaka/engine/Overlay.h"
#include "jahshaka/engine/Pictures.h"
#include "jahshaka/engine/PostFx.h"
#include "jahshaka/engine/Published.h"
#include "jahshaka/engine/Reference.h"

namespace jahshaka { namespace engine { namespace detail {

namespace {
/// FALSE only when JAH_ORTHO_POSTFX names "off" (or "0"): the screen-space
/// effects then take the plain gate under an orthographic camera instead of
/// their ortho branch. Read once — an environment variable is a boot-time
/// choice, and a mid-run flip would change a workspace's shape behind a live
/// view. See chainDesc().
bool orthoPostFxAdapted() {
    static const bool adapted = [] {
        const char *v = std::getenv("JAH_ORTHO_POSTFX");
        if (!v || !*v) return true;
        const std::string s(v);
        return !(s == "off" || s == "0" || s == "OFF" || s == "false");
    }();
    return adapted;
}
}   // namespace

OgreView::OgreView(Ogre::Root *root, Ogre::Window *window, Ogre::TextureGpu *texture,
                   const std::string &name, unsigned w, unsigned h, const Colour &background,
                   std::string &errorSink)
    : mRoot(root), mWindow(window), mTexture(texture),
      mWidth(w), mHeight(h), mBackground(background), mError(errorSink) {
    mPushedBackground = background;          // what the host created it with
    mIdentityName = name;                    // the boundary's identity (View::name, View::isOffscreen)
    mIdentityId = reserveNodeId();           // ...and its row's key in the snapshot (U3 stage 3, decision 21)
    mIdentityOffscreen = texture != nullptr;
    buildChain();
}

OgreView::OgreView(HostShell, Ogre::Root *root, const std::string &name, unsigned w, unsigned h,
                   const Colour &background, std::string &errorSink)
    : mRoot(root), mWindow(nullptr), mTexture(nullptr),
      mWidth(w), mHeight(h), mBackground(background), mError(errorSink) {
    mPushedBackground = background;
    mIdentityName = name;
    mIdentityId = reserveNodeId();
    mIdentityOffscreen = true;
}

// THE HIT LIST'S CREATION SIZE (kHitListWidth's law in EnginePrivate.h): kHitListCreateShare x W x H records (width() is
// an eye pair's for a stereo view), in rows of kHitListWidth - W x H arithmetic, defined here beside chainDesc() that
// asks for it (the growth, OgreView::sizeHitList, is the ray tier's, OgreRayQuery.cpp).
unsigned OgreView::hitListCreateRows() const {
    const unsigned long long records =
        (unsigned long long)std::ceil(double(kHitListCreateShare) * double(renderWidth()) * double(renderHeight()));
    return unsigned(std::max<unsigned long long>((records + kHitListWidth - 1u) / kHitListWidth, 1u));
}

void OgreView::adoptTarget(Ogre::TextureGpu *texture) {
    mTexture = texture;
    buildChain();
}

void OgreView::buildChain() {
    mWorkspaceDef = mIdentityName + "/Workspace";
    // The compositor chain (POST_CHAIN_SPEC.md §3) replaces
    // CompositorManager2::createBasicWorkspaceDef: same pixels in the
    // passthrough shape, but the graph is ours to grow.
    chain::build(mRoot->getCompositorManager2(), mWorkspaceDef, chainDesc(), mNodeDefs,
                 mChainHandles);
    mChainRayReflect = chainDesc().rayReflect;
    mChainPrepass = chainDesc().prepass();
    mChainHitDecode = chainDesc().hitDecode;
    mChainAtomDraw = chainDesc().atomDraw;
    mChainAtomOcclusion = chainDesc().atomOcclusion;
    mChainSsao = chainDesc().ssao;
    mChainProbeGather = chainDesc().probeGather;
    mChainPhotonTerm = chainDesc().photonTerm;
    mChainHitListRows = chainDesc().hitListRows;
    mChainRenderScale = chainDesc().renderScale;
}

/// How many mip levels a `w x h` closest-depth pyramid has: down to 1x1, the
/// ordinary mip count. A free function so the resize hooks can ask the same
/// question chainDesc() answers, and so the number has exactly one definition.
static unsigned hzbLevelsFor(unsigned w, unsigned h) {
    unsigned levels = 1u;
    unsigned m = w > h ? w : h;
    while (m > 1u) { m >>= 1u; ++levels; }
    return levels;
}

ChainDesc OgreView::chainDesc() const {
    ChainDesc d;
    d.background = mBackground;
    d.shadows    = mShadows;
    // STEREO (VR_SPEC §4.3), before the offscreen early-out: the VR session's
    // view IS offscreen (its target is the both-eyes RTT), and it is the one
    // offscreen view in the engine that must keep the post chain — it opts in
    // through PostFxDesc::allowOffscreen like every other deliberate case.
    d.stereo         = mStereo;
    d.cullCameraName = mStereo ? mCullCameraName : std::string();
    // THE LOD SWITCH BAND (fork 5230c9390+8282f6d70 (was 0075), ChainDesc::lodHysteresis), and the
    // whole rule in one line: a band belongs to a picture somebody WATCHES OVER
    // TIME and is exactly wrong for a CAPTURE. So it is on for an on-screen view
    // — the editor viewport, the Player's window — and for the VR session's
    // view, which is offscreen only because both eyes share one texture and is
    // the most motion-sensitive picture this engine draws; and off for every
    // thumbnail, preview, screenshot and pixel suite, which must take the level
    // their own value asks for so one pose is always one set of pixels.
    // ...and an offscreen view may ASK for it, per view
    // (View::setLodHysteresisOffscreen — the suite that reads what the band
    // does is the only caller; see the note on the public method).
    // ...AND A PRESENTED STAND-IN takes the band like the window it stands in for (presentsAsWindow: a presented stand-in - the headless host's editor view - is a watched picture; TEST-STREAMLINE-1 3a item 2b)
    d.lodHysteresis  = (presentsAsWindow() || d.stereo || mLodHysteresisOffscreen)
                           ? detail::jahLodHysteresis() : 0.0f;
    // Set BEFORE the offscreen early-out below: the overlay's entitlement is
    // its own opt-in (ViewOverlayDesc::allowOffscreen), not the post chain's,
    // so an offscreen view may legitimately keep the passthrough shape AND be
    // allowed to draw the HUD — which is exactly what the engine suite does.
    d.overlays   = overlaysAllowed();
    // EDITOR FURNITURE, per view (ChainDesc::helpers). Set before the offscreen
    // early-out for the same reason `overlays` is: it is not a post effect, and
    // an offscreen shot of a view that hides the furniture must hide it too
    // (that is what makes player.screenshot a picture of the PLAYER).
    d.helpers    = mHelpersVisible;
    // ...AND THE VR CHANNEL (kVrHelperBit's two-bit rule): furniture the
    // HEADSET draws. Only the VR session's view asks for it, so every other
    // picture in this process — the desktop, a thumbnail, a preview, a
    // screenshot — is built with that channel masked out.
    d.vrHelpers  = mVrHelpersVisible;
    // ...AND THE RUNTIME'S HIDDEN-AREA MESH (kVrMaskBit, lane HAM-1), set here
    // beside the two helper channels and BEFORE the offscreen early-out for the
    // same reason `stereo` is: the only view that ever asks for it is the VR
    // session's eye pair, which is offscreen.
    d.hiddenAreaMask = mHiddenAreaMask;
    // LETTERBOX (CAMERAS_SPEC §7.4) is a property of the CAMERA the host
    // pushed, not of the view — a camera that constrains its aspect does so in
    // every view that shows it. Unlike the effects below it is NOT cleared for
    // offscreen views: an export or a screenshot of a constrained camera must
    // show the same shot the viewport does, and the flag can only be true when
    // a host deliberately pushed a constrained camera.
    d.letterbox  = mCameraDesc.constrainAspect && mCameraDesc.aspect > 0.0f;
    d.letterboxAspect = d.letterbox ? mCameraDesc.aspect : 0.0f;
    // THE HZB (NANITE_SPEC §4.3) is set BEFORE the offscreen early-out, with
    // letterbox and for the same kind of reason: it is not a post-process and it
    // changes no pixel of the picture — it is a resource a future screen-space
    // trace reads, and an offscreen capture is exactly where such a trace gets
    // measured. It is true only where a host deliberately asked for it — the id
    // pass's own pyramid (ChainDesc::atomOcclusion, finishAtomOcclusion) is another
    // flag, placed after the id pass, and needs none of this.
    //
    // The LEVEL COUNT is part of the graph (see ChainDesc::hzbLevels), derived
    // here from the view's achieved size — which is why it is read through
    // width()/height() (the target's real size) and not from mWidth/mHeight.
    // THE INTERNAL RESOLUTION (UPSCALER-U1; PostFxDesc::renderScale), set before the HZB whose level count it sizes: a
    // view that runs the post chain honours it (the offscreen early-out's own condition, below); every other draws at 1.
    d.renderScale = (presentsAsWindow() || mPostFx.allowOffscreen) ? mPostFx.renderScale : 1.0f;
    unsigned internalW = width(), internalH = height();
    if (const Ogre::TextureGpu *t = target()) {
        internalW = chain::internalExtent(t->getWidth(), d.renderScale) * t->getNumSlices();
        internalH = chain::internalExtent(t->getHeight(), d.renderScale);
    }
    d.hzb        = mPostFx.hzb;
    d.hzbLevels  = d.hzb ? hzbLevelsFor(internalW, internalH) : 0u;
    d.hzbFarthest = mPostFx.hzbFarthest;
    // THE RADIANCE READBACK (HDR-READBACK-1), before the early-out for the
    // reason `hzb` is: it changes no pixel of the picture a view presents — it
    // is what the view KEEPS (a float scene target), and the offscreen views
    // are exactly the ones a closed form is measured on.
    d.hdrReadback = mPostFx.hdrReadback;
    // THE VISIBILITY BUFFER (ATOM S3-DRAW): wherever the scene's split is live the
    // view carries the id pass and its scene passes skip the Atom queue — in EVERY
    // view, offscreen included, so a screenshot, a thumbnail and a preview shade the
    // same surfaces the same way the viewport does (a screenshot is the editor's own
    // picture). NOT in a stereo view: the id pass renders one eye (no per-eye
    // view-projection or viewport), so a VR chain keeps drawing the Atom queue
    // through PBS (AtomDrawStatus::stereoViews counts them).
    d.atomDraw = mScene && mScene->atomDrawWanted() && !mStereo;
    // THE SCREEN-PROBE GATHER, and the reason it is not `&& d.ssr`: the gather
    // needs the PREPASS, not the reflection row. A project whose gather row is on
    // gets the prepass in every view that draws its scene, whatever its SSR row
    // says — which is the whole of `ChainDesc::probeGather`. Like `rayReflect` it
    // reads the machine through the scene's resolved row and never the document.
    // ABOVE THE OFFSCREEN EARLY-OUT, like refraction below and for refraction's
    // reason (PHOTON-GATHER-1d): at a gather tier the gather IS the diffuse GI —
    // not a post-process but how a surface is lit — so a screenshot, a thumbnail
    // and a preview show the diffuse the viewport shows (a screenshot is the
    // editor's own picture), and GiStatus::giAtRest's settled-history term makes
    // a settled shot wait for its own view's history.
    // ...AND IN A STEREO VIEW TOO (PHOTON-GA-VR): the Component gathers a two-eye
    // target per eye, each eye's layer its own grid; the row itself (the tier
    // table's VR column) decides whether a headset runs it.
    // ...AND IN EVERY OFFSCREEN VIEW, A LIVE ONE INCLUDED (ROUTE-ROWS-1 stage 0; CODING_RULES §1, physics is the
    // rule): one world, one diffuse producer per view - a preview widget, the startup warm-up, a test's fixed-frame
    // render, a screenshot and the window draw the same diffuse. The offscreen contract (View::setOffscreenContract)
    // is no input of the GI route: it says only whether a picture has a history (the exposure meter's rule,
    // OgreEngine::meterSecondsFor). A still's caller waits for giAtRest (the screenshot verbs' rule). The gather is the
    // diffuse of every view of a scene whose GI is on (NO-RAY-CUT-1: every scene traces).
    d.probeGather = mScene && mScene->probeGatherWanted();
    // THE offscreen guarantee, in ONE place (POST_CHAIN_SPEC.md §7.3): an
    // offscreen view never gets the post chain, whatever the host pushed.
    // Thumbnails, material previews, the asset viewer, the avatar preview and
    // every pixel suite render through createOffscreenView, and their exact
    // colours are what makes them assertable.
    // (a PRESENTED STAND-IN is not an offscreen picture: it takes the window's chain (presentsAsWindow: a presented stand-in - the headless host's editor view - is a watched picture; TEST-STREAMLINE-1 3a item 2b))
    if (!presentsAsWindow() && !mPostFx.allowOffscreen) {
        // ...except REFRACTION, which is not a post-process at all: it is how a
        // refractive material renders. A scene that has one needs the pass in
        // EVERY view that draws it (thumbnails, previews, screenshots), or the
        // interlock in OgreScene::setRefractionsActive downgrades the material
        // to glass everywhere. Scenes without refractive materials never ask for
        // it, so no existing offscreen view changes shape.
        d.refractions = mPostFx.refractions;
        // THE HIT DECODE (PHOTON-HIT-SHADE-1): the prepass' own rule, below.
        d.hitDecode = d.prepass() && mScene && mScene->rayTracingResolved();
        d.hitListRows = std::max(mHitListRows, hitListCreateRows());   // the list's rows (sizeHitList), not graph shape
        d.atomDraw = d.atomDraw && (d.anyEffect() || (!mWindow && targetSamples() <= 1u));
        finishAtomOcclusion(d);
        return d;   // displayEncode stays false: the Plain instrument (ChainDesc::displayEncode)
    }
    // A PICTURE SOMEBODY LOOKS AT (ChainDesc::displayEncode): on screen, or an
    // offscreen view that opted into the post chain.
    d.displayEncode  = true;
    d.hdr            = mPostFx.hdr;
    d.tonemapFixed   = mPostFx.tonemapFixed;
    d.exposure       = mPostFx.exposure;
    d.exposureMin    = mPostFx.exposureMin;
    d.exposureMax    = mPostFx.exposureMax;
    d.exposureScale  = mPostFx.exposureScale;
    d.meterPattern   = mPostFx.meterPattern;
    d.meterLowPercent  = mPostFx.meterLowPercent;
    d.meterHighPercent = mPostFx.meterHighPercent;
    // Bloom rides the HDR node; without HDR there is nothing to bright-pass.
    d.bloom          = mPostFx.bloom && mPostFx.hdr;
    d.bloomThreshold = mPostFx.bloomThreshold;
    d.bloomKnee      = mPostFx.bloomKnee;
    d.bloomAmount    = mPostFx.bloomAmount;
    d.image          = mPostFx.image;
    // SSAO IS A REQUEST, AND THE GI REFUSES IT (SSAO-DOUBLE-1; giCarriesOcclusion):
    // wherever the scene's GI carries the diffuse, its visibility is already in the
    // picture, and an AO multiply of the finished colour would count occlusion twice
    // (-11 codes on a cube's contact band at Epic where the GI alone reads -0.4,
    // spikes/reflect-leak-2). The scene's mode is read here, so every view of it —
    // the viewport, a screenshot, the Player — builds the same chain.
    d.ssao           = mPostFx.ssao && !(mScene && mScene->ssaoRefused());
    d.ssaoScale      = mPostFx.ssaoScale;
    d.ssaoPower      = mPostFx.ssaoPower;
    d.ssaoRadius     = mPostFx.ssaoRadius;
    // The dither's diagnostic off switch (a uniform, per view — see
    // PostFxDesc::ditherOff). It sits BELOW the offscreen early-out with
    // everything else the chain carries, which is right: an offscreen view
    // with no chain has no tonemap quad and therefore no dither to turn off.
    // ...AND THE EYE'S DITHER STANDS DOWN WHEN THE RUNTIME WILL ENCODE AGAIN (the
    // lead, at the merge of EYE-GRADE-1 onto DITHER-1). The dither is sized for
    // the LAST 8-bit write; on the UNORM-swapchain fallback the runtime re-encodes
    // our bytes and stretches a half-code of noise ~13x in the darks — a visible
    // grain where there was a band. On the _SRGB contract (every runtime seen so
    // far) this term is false and the eye dithers like the desktop.
    d.ditherOff      = mPostFx.ditherOff || (mStereo && !vr::colourEncodedOnce());
    // A SINGLE SHOT HAS NO HISTORY TO SMOOTH (AA-PROFILES-1 stage 3, the lead's ruling): plain SMAA, the converged
    // picture of the smoothed method by its own design - the photo, the Player's shot, a thumbnail, a preview.
    d.aa             = (mIdentitySingleShot && mPostFx.aa == AaMethod::SmaaSmoothed) ? AaMethod::Smaa : mPostFx.aa;
    d.aaQuality      = mPostFx.aaQuality;
    d.ssr            = mPostFx.ssr;
    d.ssrMaxDistance = mPostFx.ssrMaxDistance;
    d.ssrSteps = mPostFx.ssrSteps;
    d.ssrMarchPhase = mPostFx.ssrMarchPhase;
    d.ssrThickness   = mPostFx.ssrThickness;
    d.ssrIntensity   = mPostFx.ssrIntensity;
    // RAY-TRACED REFLECTIONS (PHOTON_SPEC §7 R5).
    //
    // The RESOLUTION comes free with the same row: `ssr == 2` traces every
    // pixel, `ssr == 1` one in four, exactly as the march does. (At a ray tier
    // the HOST feeds the row the tier's own trace resolution rather than the
    // document's SSR row — GiQualityFacts::reflectTrace, SceneMirror.)
    d.rayReflect     = d.ssr > 0 && mScene && mScene->rayTracingResolved();
    // HARD SUN CONTACT SHADOWS (PHOTON-RAYS-1): the same shape and the same
    // three terms as the gather's line above — the scene's resolved row, below
    // the offscreen early-out, and never in a stereo view (the job declines a
    // two-eye target: never in VR, by the design's own column).
    d.sunContact     = mScene && mScene->sunContactWanted() && !mStereo;
    d.refractions    = mPostFx.refractions;
    // DISTORTION (POST_LOOKS_SPEC §5.3), below the offscreen early-out with the
    // rest: a distortion object is invisible in the passthrough shape anyway (it
    // carries kDistortionBit instead of kVisibleBit and lives at RQ 220, which
    // no passthrough pass draws), so an offscreen view renders exactly what it
    // rendered before this existed.
    d.distortion     = mPostFx.distortion;
    d.distortionStrength = mPostFx.distortionStrength;
    // THE LOOKS STACK (POST_LOOKS_SPEC §4). Below the offscreen early-out, so
    // an offscreen view carries no looks unless it deliberately opted in — a
    // thumbnail is a photograph of the CONTENT, not of the scene's look (§8).
    d.looks          = mPostFx.looks;
    // ---- THE ORTHOGRAPHIC FALLBACK ------------------------------------------
    // SSR and SSAO both reconstruct a view-space position from depth, and both
    // used to do it in a way that is only valid for a perspective frustum —
    // `cameraDir * linearDepth`, where an ortho frustum's far corner is not a
    // ray at all (OgreFrustum.cpp:884 takes `ratio = 1` for PT_ORTHOGRAPHIC).
    // Under an axis view the reconstructed positions therefore moved with the
    // camera even though the projection did not, and the reflections and the
    // contact shadowing SLID while panning — the owner report.
    //
    // Both shaders now BRANCH on the projection instead (rq_reflect.comp's viewDistance
    // and fork 3f1ad1110 (was 0019) for SSAO), so the effects are correct under an
    // orthographic camera and stay on. THIS IS THE FALLBACK: one environment
    // variable puts the plain gate back, for a driver on which the branch ever
    // misbehaves. It is deliberately not a document row — the ortho branch is
    // the shipped behaviour and a user has no way to reason about the choice —
    // and it is read ONCE, so it cannot change under a running process.
    //
    // Either way it is a property of the CAMERA the view is drawing through,
    // never of the world settings, so a perspective view of the same scene is
    // untouched and switching a viewport into an axis view is a shape change
    // (see setCamera).
    if (mCameraDesc.orthographic && !orthoPostFxAdapted()) {
        d.ssao = false;
        d.ssr  = 0;
    }
    // THE HIT DECODE (PHOTON-HIT-SHADE-1, ChainDesc::hitDecode): wherever the
    // chain carries the prepass and this scene's rays are live — the ray jobs'
    // hits that no cache can shade are decoded — and NOT tied to which row
    // traces, so toggling the gather where the prepass runs is no new graph.
    d.hitDecode = d.prepass() && mScene && mScene->rayTracingResolved();
    // ...its rows are the view's list as it grew, at least its creation size (sizeHitList): not graph shape, so a
    // rebuilt graph keeps them.
    d.hitListRows = std::max(mHitListRows, hitListCreateRows());
    // THE PASSTHROUGH SHAPE ON A WINDOW OR A MULTISAMPLED TARGET has no id pass: its
    // scene pass renders straight into that target, and the id pass's depth cannot be
    // that pass's depth — Ogre pairs a window's colour with the window's own depth
    // only (TextureGpu::supportsAsDepthBufferFor: isRenderWindowSpecific), and one
    // sample with one: a view with no post chain at all (no tier's editor viewport since the
    // gather is the diffuse at every tier). The post shapes render at 1x into their own
    // targets and always carry it. AtomDrawStatus::passthroughViews counts these.
    d.atomDraw = d.atomDraw && (d.anyEffect() || (!mWindow && targetSamples() <= 1u));
    // THE PHOTON VIEW'S TERM TARGET (ChainDesc::photonTerm): the scene's view isolates a term, on a post chain of either
    // eye shape (its composite is one multiview quad: the final read's M4).
    if (mScene && d.anyEffect()) {
        const PhotonView pv = mScene->photonView();
        d.photonTerm = pv == PhotonView::Diffuse || pv == PhotonView::Reflections;
    }
    finishAtomOcclusion(d);
    return d;
}

/// THE SHAPE THE SCENE DECIDES and the definition was not built with: the id pass
/// and its occlusion (the scene's split) and SSAO (the scene's GI mode refuses it,
/// SSAO-DOUBLE-1). A view learns its scene late, its sample count can change under
/// it, and a scene's GI mode moves between frames — one comparison for all three.
bool OgreView::sceneShapeMoved() const {
    const ChainDesc d = chainDesc();
    return mChainAtomDraw != d.atomDraw || mChainAtomOcclusion != d.atomOcclusion ||
           mChainSsao != d.ssao ||
           // ...and WHETHER THE GATHER PRODUCES THE OPAQUE PASSES' GI (PHOTON-7 7-5: graph shape; the scene's GI mode)
           mChainProbeGather != d.probeGather ||
           // ...and THE PHOTON VIEW'S TERM TARGET (ChainDesc::photonTerm: the scene's view, graph shape)
           mChainPhotonTerm != d.photonTerm;
}

/// THE ID PASS'S OCCLUSION (ChainDesc::atomOcclusion), decided LAST — after every rule
/// that can take the id pass away. Its pyramid is FARTHEST, so a view that asked for a
/// CLOSEST pyramid of its own keeps the id pass frustum-only (the reduce direction is
/// one property of one job, and the two share the texture).
void OgreView::finishAtomOcclusion(ChainDesc &d) const {
    d.atomOcclusion = d.atomDraw && mScene && mScene->atomOcclusionWanted() && (!d.hzb || d.hzbFarthest);
}

bool OgreView::overlaysAllowed() const {
    // THE offscreen guarantee for the engine-drawn overlay, in the SAME single
    // place as the post chain's (STATS_OVERLAY_SPEC §5.2). It is a property of
    // the VIEW, not of what the desc currently asks to draw — that is what
    // makes toggling the stats readout or the loading cover free (element
    // state, never a workspace rebuild). See kIncludeOverlaysNote.
    return presentsAsWindow() || mOverlay.allowOffscreen;   // a presented stand-in draws the window's overlay
}

void OgreView::setOverlay(const ViewOverlayDesc &d) {
    if (postedAsField([&](FrameInputView &p) { p.overlay = d; })) return;   // the host's: a field (U3 4a)
    if (d == mOverlay) return;          // hosts push per frame; the same value is free
    const bool wasAllowed = overlaysAllowed();
    mOverlay = d;
    // ONLY the entitlement can change the graph. Everything else (stats on/off,
    // cover state, captions, colours) is Ogre overlay-element state, applied
    // once a frame by hud::apply — so workspaceGeneration does not move, which
    // test_engine's hud_overlay_toggle_does_not_rebuild_the_workspace pins.
    if (overlaysAllowed() != wasAllowed) rebuildWorkspaceDef();
}

const ViewOverlayDesc &OgreView::overlay() const { return mOverlay; }

// ---------------------------------------------------------------------------
// THE PICTURE-IN-PICTURE INSET (CAMERAS_SPEC §7.7). The graph shape and every
// spike finding behind it: ViewPipDesc (Camera.h) and chain::buildPip.

namespace {
/// WRITES A CLEAR COLOUR THAT IS ALREADY ON THE GPU'S BOOKS.
///
/// A pass definition's colour is what a FUTURE rebuild will use; the live
/// RenderPassDescriptor is what THIS pass instance clears with (Vulkan caches
/// the VkClearValue, which is why setClearColour is a virtual and not a field
/// write). Both, always — a rewrite that happens in the same frame as a rebuild
/// must survive either order. Extracted from resetExposureHistory, which found
/// this the hard way and is now one of three callers.
void writeLiveClearColour(Ogre::CompositorWorkspace *workspace,
                          Ogre::CompositorPassClearDef *def,
                          const Ogre::ColourValue &colour) {
    if (!def) return;
    def->setAllClearColours(colour);
    if (!workspace) return;
    for (Ogre::CompositorNode *n : workspace->getNodeSequence()) {
        if (!n) continue;
        for (Ogre::CompositorPass *p : n->_getPasses()) {
            if (!p || p->getDefinition() != def) continue;
            if (Ogre::RenderPassDescriptor *rpd = p->getRenderPassDesc())
                rpd->setClearColour(colour);
        }
    }
}
}   // namespace

/// THE FIXED EXPOSURE, PUSHED LIVE (POST_CHAIN_SPEC §14).
///
/// `PostFxDesc::exposure` is deliberately not part of ChainDesc::sameShape — a
/// grade change must never rebuild a compositor workspace. In the AUTOMATIC
/// form that is free (the exposure is a material parameter the globals listener
/// pushes), but in the FIXED form the exposure IS a clear colour baked into the
/// graph at build time, so nothing moved it afterwards: a view that changed its
/// exposure while tonemapFixed was on kept the grade it was built with until
/// something else rebuilt the chain. Found while building the inset's own grade
/// (which needs exactly this), fixed here for both.
void OgreView::applyFixedExposure() {
    if (!mChainHandles.fixedExposure) return;
    const ChainDesc d = chainDesc();
    if (!d.hdr || !d.tonemapFixed) return;
    JAH_TRY {
        writeLiveClearColour(mWorkspace, mChainHandles.fixedExposure,
                             chain::fixedExposureColour(d.exposureScale, d.exposure));
    } JAH_CATCH(mError, );
}

bool OgreView::pipTonemapEffective() const {
    // THE INSET GRADES EXACTLY WHEN THIS VIEW'S CHAIN DOES, and the AND is the
    // guarantee rather than a precaution: a graded inset on an ungraded surface
    // is the same mismatch, in the same frame, that Route C exists to remove —
    // it would simply have swapped which half was wrong. A host asks for the
    // grade (ViewPipDesc::tonemap, resolved from the world and the PIPPED
    // camera); the view's own chain decides whether the surface it is painting
    // on is graded at all. An offscreen view without PostFxDesc::allowOffscreen
    // has no chain by construction (chainDesc's early-out), so a thumbnail that
    // somehow acquired an inset gets a raw one — consistent with its raw frame.
    return mPip.tonemap && chainDesc().hdr;
}

bool OgreView::pipAllowed() const {
    // THE determinism law's single gate, in the same shape and the same place
    // as overlaysAllowed() and chainDesc()'s post-fx early-out: an offscreen
    // view NEVER gets an inset unless it opted in. Thumbnails, material
    // previews and every pixel suite must stay byte-identical whatever a host
    // pushes at them (tests/engine's pip_is_ignored_offscreen_unless_asked).
    return presentsAsWindow() || mPip.allowOffscreen;   // a presented stand-in shows the window's inset
}

void OgreView::postRecord(FrameInput &&in) { mEngine->submitFrame(std::move(in)); }
bool OgreView::hostPosts() const { return mEngine && mEngine->hostPosts(); }
bool OgreView::callIsTheHosts() const { return !mEngine || !mEngine->mHostRecords; }
void OgreView::requestOnEngine(const std::function<void()> &f) { mEngine->request([&](Engine &) { f(); }, nullptr); }

void OgreView::setPip(const ViewPipDesc &d) {
    if (postedAsField([&](FrameInputView &p) { p.pip = d; })) return;   // the host's: a field (U3 4a)
    if (d == mPip) return;              // hosts push per frame; the same value is free
    // SHAPE vs STATE, the setPostFx split. Only `enabled` and `allowOffscreen`
    // decide whether the workspace exists (syncPip's `want`); the camera pose,
    // rects and background are ALL live in applyPip — even the background,
    // which applyPip re-writes over what buildPip baked. Before this split a
    // MOVING previewed camera (animated, socketed, possessed, dragged) tore
    // down and re-added the compositor workspace once per frame, because the
    // desc carries the pose and the old code called syncPip on any change.
    //
    // ROUTE C's `tonemap` IS a graph change (an RGBA16F target, an exposure
    // texture, a different composite material) but it is not tested here: the
    // effective value depends on this view's chain as well as on the desc
    // (pipTonemapEffective), so applyPip — which runs immediately below and
    // once per frame — owns that comparison for both of its inputs. `exposure`
    // is a clear colour applyPip rewrites live, which is what lets a pipped
    // camera's grade be animated without rebuilding a workspace per frame.
    const bool shapeChanged = d.enabled != mPip.enabled ||
                              d.allowOffscreen != mPip.allowOffscreen;
    mPip = d;
    if (shapeChanged) syncPip();        // build/tear only on an existence flip
    applyPip();                         // camera + rects + background, no rebuild
}

const ViewPipDesc &OgreView::pip() const { return mPip; }

void OgreView::syncPip() {
    const bool want = mPip.enabled && pipAllowed() && mScene && mWorkspace;
    if (!want) { destroyPip(); return; }
    JAH_TRY {
        Ogre::CompositorManager2 *cm = mRoot->getCompositorManager2();
        if (mPipWorkspaceDef.empty()) {
            mPipWorkspaceDef = mIdentityName + "/PipWorkspace";
            // THE LOCAL TEXTURE'S SIZE IS DECIDED HERE, once per build, from the
            // rect the inset currently has (Route C). applyPip re-derives the
            // same fractions every frame and rebuilds only when the WHOLE-PIXEL
            // size they produce has actually changed — a moving inset, a moving
            // camera and a window resize all leave this alone.
            pipTexFactors(mPipTexWidthFactor, mPipTexHeightFactor);
            mPipTexTonemap = pipTonemapEffective();
            mPipTexEncode = chainDesc().displayEncode;
            mPipTargetW = width(); mPipTargetH = height();
            ViewPipDesc built = mPip;
            built.tonemap = mPipTexTonemap;
            chain::buildPip(mRoot, mPipWorkspaceDef, built, mPipTexWidthFactor,
                            mPipTexHeightFactor, mPipTexEncode, mPipNodeDefs, mPipHandles);
        }
        if (!mPipCamera) {
            // POOLED, and created with isVisible = false: an idle camera costs
            // only a frustum in the light-cull inner loop, and the spike proved
            // (T6) that a camera which RENDERS is byte-identical either way,
            // because Forward Clustered culls lights against the camera
            // directly and never consults mVisibleCameras. Note the naming trap
            // — the header calls the argument notShadowCaster, the .cpp calls
            // it isVisible.
            mPipCamera = mScene->sceneManager()->createCamera(mIdentityName + "/PipCamera", false);
            mPipCamera->setNearClipDistance(0.1f);
            mPipCamera->setFarClipDistance(1000.0f);
        }
        // ORDER IS THE WHOLE POINT. addWorkspace always appends (position -1),
        // and there is NO reorder API — so the inset is (re)added here, after
        // the main workspace, every time either of them is built. Adding it
        // before the main workspace is not a subtle bug: the main pass simply
        // paints over the inset and the frame hashes identical to no-PiP
        // (spike T2).
        if (mPipWorkspace) { cm->removeWorkspace(mPipWorkspace); mPipWorkspace = nullptr; }
        mPipWorkspace = cm->addWorkspace(
            mScene->sceneManager(), target(), mPipCamera, mPipWorkspaceDef, drawing(),
            /*position*/ -1, /*uavBuffers*/ nullptr, /*initialLayouts*/ nullptr,
            /*vpOffsetScale*/ Ogre::Vector4(mPip.left, mPip.top, mPip.width, mPip.height),
            // 0x00 IS THE DEFAULT AND IT SILENTLY DISABLES THE MODIFIER — the
            // inset would render full-screen over the main view with no error
            // of any kind (spike, correction 3).
            /*vpModifierMask*/ 0xFF, /*executionMask*/ 0xFF);
        // The inset is drawn every frame like the view itself: same compile mode.
        if (mPipWorkspace) mPipWorkspace->setAsyncShaderCompile(mAsyncShaders);
        ++mPipGeneration;               // see View::pipGeneration
    } JAH_CATCH(mError, );
}

unsigned OgreView::pipGeneration() const { return mPipGeneration; }

void OgreView::pipTexFactors(float &widthFactor, float &heightFactor) const {
    const unsigned tw = width(), th = height();
    const float targetAspect = th ? float(tw) / float(th) : 1.0f;
    float outer[4], inner[4];
    chain::pipRects(mPip, targetAspect, outer, inner);
    // The INNER rect, i.e. what the composite quad will stretch the texture
    // across. Taking the OUTER one instead would letterbox a shot into a
    // texture of the wrong shape and then stretch it back — the exact
    // distortion the explicit camera aspect below exists to avoid.
    widthFactor  = std::max(0.001f, inner[2]);
    heightFactor = std::max(0.001f, inner[3]);
}

void OgreView::destroyPip() {
    JAH_TRY {
        Ogre::CompositorManager2 *cm = mRoot->getCompositorManager2();
        if (mPipWorkspace) { cm->removeWorkspace(mPipWorkspace); mPipWorkspace = nullptr; }
        if (!mPipWorkspaceDef.empty()) {
            chain::destroyPip(mRoot, mPipWorkspaceDef, mPipNodeDefs, mPipHandles);
            mPipWorkspaceDef.clear();
        }
        // LAST, and only now: the workspace's scene pass held this pointer, and
        // destroying the camera first segfaults on the next frame (spike T6).
        if (mPipCamera && mScene && mScene->sceneManager())
            mScene->sceneManager()->destroyCamera(mPipCamera);
        mPipCamera = nullptr;
    } JAH_CATCH(mError, );
}

void OgreView::applyLetterboxAndPip() {
    applyLetterbox();
    // The shift's world-space offset is a function of the TARGET's aspect, so a
    // resize moves it even though nothing touched the CameraDesc — same reason
    // the letterbox rectangle is re-derived here. Free when nothing is shifted.
    if (mCamera) applyLensShift(mCamera, mCameraDesc, viewAspect(mCameraDesc));
    applyPip();
}

void OgreView::applyPip() {
    if (!mPipWorkspace || !mPipCamera) return;
    JAH_TRY {
        const CameraDesc &c = mPip.camera;

        const unsigned tw = width(), th = height();
        const float targetAspect = th ? float(tw) / float(th) : 1.0f;
        float outer[4], inner[4];
        chain::pipRects(mPip, targetAspect, outer, inner);

        // ---- HAZARD 3 (POST_CHAIN_SPEC §14): the rects move LIVE, the local
        // texture does not follow. It is sized as a FRACTION of the target, so
        // a MOVE and a window RESIZE are both free — Ogre re-derives a
        // fraction-sized texture whenever the target changes size. Only a
        // change to the inset's own SIZE (the preference, a camera whose
        // constrained aspect re-letterboxes the rect, a `tonemap` flip) needs a
        // new texture, and this compares the sizes IN WHOLE PIXELS: what the
        // texture already is against what the rect now wants. Equal is the
        // steady state and costs one ceilf per frame; different rebuilds the
        // inset's node ONCE and re-adds its workspace LAST, through the same
        // syncPip every other rebuild goes through (there is no reorder API).
        const auto texPixels = [](float factor, unsigned n) {
            return (unsigned)std::max(1.0f, std::ceil(factor * float(n)));
        };
        //
        // THE TARGET'S OWN SIZE IS IN THE TEST TOO, and it is not belt and
        // braces. Ogre re-creates a fraction-sized local texture when the final
        // target changes size (CompositorWorkspace::_update's resize block) —
        // but the SECOND workspace on a window is not re-analyzed with it, and
        // the barrier for the recreated texture is then issued INSIDE the
        // frame's open render pass: "vkCmdPipelineBarrier(): Barriers cannot be
        // set during subpass 0 ... with no self-dependency", twice, on the
        // first frames after a window resize (measured under
        // VK_LAYER_KHRONOS_validation; zero with the inset off, zero on the
        // pre-Route-C inset, which had no local texture to re-create). Building
        // the inset again is the honest fix and it is nearly free: a resize
        // already rebuilds the swapchain and every resizable texture in the
        // frame. It stays a REBUILD-ON-CHANGE, never a per-frame rebuild.
        const bool sizeMoved =
            texPixels(mPipTexWidthFactor, tw)  != texPixels(std::max(0.001f, inner[2]), tw) ||
            texPixels(mPipTexHeightFactor, th) != texPixels(std::max(0.001f, inner[3]), th) ||
            mPipTargetW != tw || mPipTargetH != th ||
            mPipTexTonemap != pipTonemapEffective() ||
            mPipTexEncode != chainDesc().displayEncode;
        if (sizeMoved) {
            destroyPip();
            syncPip();
            if (!mPipWorkspace || !mPipCamera) return;
        }

        mPipCamera->setPosition(toOgre(c.position));
        mPipCamera->setOrientation(
            Ogre::Quaternion(c.orientation.w, c.orientation.x, c.orientation.y, c.orientation.z));
        mPipCamera->setNearClipDistance(std::max(c.nearClip, 0.001f));
        mPipCamera->setFarClipDistance(std::max(c.farClip, c.nearClip + 0.01f));

        // The aspect the inset is actually SHOWN at: the inner rect's, in
        // pixels (a normalised rect is not a pixel rect).
        const float rectAspect = (inner[3] * float(th)) > 0.0f
            ? (inner[2] * float(tw)) / (inner[3] * float(th)) : 1.0f;

        if (c.orthographic) {
            mPipCamera->setProjectionType(Ogre::PT_ORTHOGRAPHIC);
            mPipCamera->setOrthoWindow(2.0f * c.orthoSize * rectAspect, 2.0f * c.orthoSize);
        } else {
            mPipCamera->setProjectionType(Ogre::PT_PERSPECTIVE);
            mPipCamera->setFOVy(Ogre::Degree(std::max(1.0f, std::min(c.fovDegrees, 179.0f))));
        }
        // THE ASPECT IS EXPLICIT, ALWAYS (Route C). It used to be automatic
        // unless the camera constrained itself, which was right by accident:
        // the camera rendered straight into the window and Ogre's automatic
        // aspect is the VIEWPORT's. It now renders into a local texture, and
        // setAutoAspectRatio would take THAT texture's aspect — the same number
        // only by construction, and not the same number at all once the texture
        // is rounded up to whole pixels. So it is set from the rectangle the
        // inset is shown at, and a constrained camera pins its authored value
        // (which is what the inner rect was computed from in the first place —
        // spike T5: a world square is 32x32 px with this and 32x54 without).
        mPipCamera->setAutoAspectRatio(false);
        mPipCamera->setAspectRatio(c.constrainAspect && c.aspect > 0.0f ? c.aspect : rectAspect);
        // The inset is the same lens: a shifted camera is shifted in its own
        // preview too. The aspect here is the INNER rect's, not the target's.
        applyLensShift(mPipCamera, c, c.constrainAspect && c.aspect > 0.0f ? c.aspect : rectAspect);

        // LIVE, all of it — no rebuild, spike T3. The workspace modifier places
        // (and scissors) every window pass of the inset node at the OUTER rect;
        // the COMPOSITE quad's own mVpRect then pulls it in to the INNER one,
        // which Ogre re-reads from the definition on every execute
        // (CompositorPass::setRenderPassDescToCurrent). The fill quad keeps
        // [0,1] and therefore paints the whole outer rect: background where the
        // two rects agree, letterbox bars where they do not. The SCENE pass
        // takes no modifier at all — it owns a texture that is already the
        // inset (buildPip's Route C note).
        mPipWorkspace->setViewportModifier(
            Ogre::Vector4(outer[0], outer[1], outer[2], outer[3]));
        if (mPipHandles.composite) {
            auto &vp = mPipHandles.composite->mVpRect[0];
            // width  = passWidth * outerWidth  -> passWidth = innerWidth / outerWidth
            // left   = passLeft  + outerLeft   -> passLeft  = innerLeft  - outerLeft
            vp.mVpLeft   = inner[0] - outer[0];
            vp.mVpTop    = inner[1] - outer[1];
            vp.mVpWidth  = outer[2] > 0.0f ? inner[2] / outer[2] : 1.0f;
            vp.mVpHeight = outer[3] > 0.0f ? inner[3] / outer[3] : 1.0f;
            vp.mVpScissorLeft   = vp.mVpLeft;
            vp.mVpScissorTop    = vp.mVpTop;
            vp.mVpScissorWidth  = vp.mVpWidth;
            vp.mVpScissorHeight = vp.mVpHeight;
        }
        if (mPipHandles.fill) mPipHandles.fill->setAllClearColours(toOgre(mPip.background));
        // The grade, live: one clear colour, never a rebuild (ViewPipDesc) —
        // through the writer that also touches the pass INSTANCE, because the
        // colour Vulkan uses is the one cached in its RenderPassDescriptor.
        writeLiveClearColour(mPipWorkspace, mPipHandles.exposure,
                             chain::fixedExposureColour(0.0f, mPip.exposure));
    } JAH_CATCH(mError, );
}

// THE PROJECT'S DESCRIPTION, THEN THE VR POLICY OVER IT (lane EYE-GRADE-1).
//
// A STEREO view is the picture somebody is standing in, and it is graded by the
// project like every other view of that scene: `SceneMirror::buildViewEnvironment`
// pushes the world's PostFxDesc (with the driving camera's lens over it) into
// this view every frame, exactly as it does into the desktop's. What has no
// per-eye form yet is filtered out HERE — in the one place
// every push goes through, so no host can forget it and no later push can undo
// it — by `applyVrViewPolicy`, whose header states the whole list and why.
//
// `postFx()` therefore reports the EFFECTIVE description, which is what
// `vr.state().postFx` shows and what the suite asserts against the desktop's.
// THE HOST'S SETTER (ENGINE-UPGRADE-U3 stage 2): what it pushed is kept on its side of the boundary
// (View::pushed*), then applied; the engine's own callers (the drain, the VR session's views) apply directly.
void OgreView::setPostFx(const PostFxDesc &pushed) {
    if (postedAsField([&](FrameInputView &p) { p.postFx = pushed; })) return;   // the host's: a field (U3 4a)
    applyPostFx(pushed);
}

void OgreView::applyPostFx(const PostFxDesc &pushed) {
    PostFxDesc fx = pushed;
    if (mStereo) {
        applyVrViewPolicy(fx, mVrSsrOverride);
        if (mVrRenderScaleOverride > 0.0f) fx.renderScale = mVrRenderScaleOverride;   // (the session's arm: no eye gate)
        if (mVrHdrReadbackOverride) fx.hdrReadback = true;                             // (the same: both eyes kept)
        // WHAT THE POLICY TOOK AWAY IS SAID OUT LOUD, ONCE PER CHANGE. Most of
        // it is invisible to an author — nobody misses an SSAO they never saw
        // in there — but two things are chosen on purpose in the World panel
        // and are visible on the desktop: the REFRACTIONS row and the
        // DISTORTION row. "Why is my glass not refracting in the headset" must
        // be answerable from the log rather than from a header.
        const bool lostRefract = pushed.refractions && !fx.refractions;
        const bool lostDistort = pushed.distortion && !fx.distortion;
        const size_t state = (lostRefract ? 2u : 0u) + (lostDistort ? 1u : 0u);
        if (state != mVrPolicyDropped) {
            mVrPolicyDropped = state;
            std::string what;
            if (lostRefract) what += std::string("refractions");
            if (lostDistort) what += (what.empty() ? "" : ", ") + std::string("distortion");
            if (!what.empty())
                Ogre::LogManager::getSingleton().logMessage(
                    "Jahshaka VR: " + what + " are not drawn in the headset - each reads a "
                    "copy of the scene at an offset coordinate, and that copy is not per eye "
                    "in the layered stereo chain yet (jahshaka::engine::applyVrViewPolicy)");
        }
    }
    fx.renderScale = detail::renderScaleLaw(fx.renderScale);   // (RenderScaleLaw.h: a C++ caller's 0 / negative / NaN)
    if (fx == mPostFx) return;   // hosts push per frame; the same value is free
    const ChainDesc before = chainDesc();
    mPostFx = fx;
    const ChainDesc after = chainDesc();
    // Only a SHAPE change rebuilds. Exposure, bloom threshold and AO power are
    // uniforms, not graph edits (the SMAA quality is shape: its preset's set).
    if (!ChainDesc::sameShape(before, after)) rebuildWorkspaceDef();
    // ...and the one thing that is NOT a shape change but still lives in the
    // graph: the fixed tonemap's exposure clear.
    applyFixedExposure();
    // THE DITHER'S OFF SWITCH, PUSHED HERE AS WELL AS PER FRAME, and the "as
    // well" is load-bearing (lane DITHER-1). Everything else the chain tunes
    // per view rides chain::ViewGlobalsListener, which OgreEngine arms once a
    // frame for every view that is ENABLED — and the VR session's View is not:
    // the session drives its own workspace and leaves the engine's loop out of
    // it, so the eye picture receives no per-view push at all (not exposure,
    // not the bloom threshold, not the AO camera terms, and not this). The
    // tonemap's parameter is process-global, so a write here reaches the eyes
    // whoever owns the view; it is debounced inside setDither and costs
    // nothing when the value has not moved.
    if (chainDesc().hdr) chain::setDither(chainDesc().ditherOff);
    // ...and the bloom amount, which is a uniform on the SAME material and is
    // therefore unreachable by the same view for the same reason. It is inert
    // in the headset today — applyVrViewPolicy turns bloom off in both eyes.
    // NOTE (the merge read, 2026-09-20): this push-time write does NOT make the
    // dial honest in the eyes the day that policy changes — the session's
    // workspace runs outside the engine loop, so every desktop view's per-frame
    // listener write lands AFTER this one and the eye reads whichever view
    // pushed last. The dither has the same shape and is only masked because it
    // is process-wide. When bloom reaches the headset, the session must run
    // applyViewGlobals for its own view before its update instead of relying
    // on this line; until then this costs one debounced float comparison.
    if (chainDesc().hdr && chainDesc().bloom) chain::setBloomAmount(chainDesc().bloomAmount);
    // ...and the image block (IMAGE-1), the same material's uniforms, pushed for
    // every graded view so a view never develops with another view's settings.
    if (chainDesc().hdr) chain::setImageGrade(chainDesc().image);
}

const PostFxDesc &OgreView::postFx() const { return mPostFx; }

void OgreView::resetExposureHistory() {
    if (postedAsField([&](FrameInputView &p) { p.resetExposure = true; })) return;   // the host's: a field (U3 4a)
    seedExposureHistory(0.0f);
}

void OgreView::seedExposureHistory(float scale) {
    if (postedAsField([&](FrameInputView &p) { p.seedExposure = scale; })) return;   // the host's: a field (U3 4a)
    // A CALLER'S VALUE IS THE TONEMAPPER'S MULTIPLIER, which is exactly what
    // the seed pass writes and what measuredExposureScale() reads back — one
    // unit, three places. Anything that is not a positive finite number means
    // "the descriptor's own seed" (the reflection_map class of defect:
    // `isfinite && > 0` is the gate), which is what resetExposureHistory is.
    const bool haveValue = scale > 0.0f && std::isfinite(scale);
    // THE GRAPH MAY NOT HAVE A SEED PASS YET, and the caller cannot be expected
    // to know (lead review round 2). The seed pass only exists for
    // `hdr && !tonemapFixed` (chain::build), and an offscreen view without
    // allowOffscreen has no chain at all — but the one caller that matters is a
    // SECOND ON-SCREEN VIEW taking the screen, whose chain is still the
    // passthrough one at that moment and becomes an HDR chain on its first
    // synced frame. Returning quietly there is how the hand-over became a
    // silent no-op followed by a fresh chain seeding itself at 1.0.
    //
    // So a value the graph cannot take yet is REMEMBERED, and attachWorkspace —
    // the one seam every (re)build goes through — spends it on the chain it
    // just built, before that chain has rendered anything. Exactly once: a
    // build that has no seed pass DROPS it rather than holding a stale
    // exposure for some later, unrelated rebuild.
    if (!mWorkspace || !mChainHandles.exposureSeed) {
        mPendingExposureSeed = haveValue ? scale : 0.0f;
        return;
    }
    const ChainDesc d = chainDesc();
    if (!d.hdr || d.tonemapFixed) {
        mPendingExposureSeed = haveValue ? scale : 0.0f;
        return;
    }
    mPendingExposureSeed = 0.0f;
    const float seed = haveValue ? scale : chain::exposureSeed(d.exposure);
    const Ogre::ColourValue colour(seed, seed, seed, seed);
    JAH_TRY {
        writeLiveClearColour(mWorkspace, mChainHandles.exposureSeed, colour);
        for (Ogre::CompositorNode *n : mWorkspace->getNodeSequence()) {
            if (!n) continue;
            for (Ogre::CompositorPass *p : n->_getPasses()) {
                if (!p || p->getDefinition() != mChainHandles.exposureSeed) continue;
                // The seed is `mNumInitialPasses = 1` — it has already been
                // spent, once, when the workspace was built. This is what puts
                // it back, and it is the whole reason the pass is reachable
                // from here (verified in the pin: CompositorPass's ctor takes
                // mNumPassesLeft from the definition and only this call resets
                // it, so the spec's R4 "seeds at workspace build" claim is TRUE).
                p->resetNumPassesLeft();
            }
        }
    } JAH_CATCH(mError, );
}

/// THE EXPOSURE THIS VIEW ACTUALLY GRADED WITH, read back off the GPU (SS1).
///
/// WHY IT HAS TO BE A READBACK. The automatic exposure is computed entirely on
/// the GPU — the meter's three compute jobs bin the frame's log-luminance into
/// a histogram and resolve it into a 1x1 texture which the tonemapper then
/// samples as `fInvLumAvg` (EXPOSURE-2; four downscale quads before) — so the CPU never
/// sees the number at all. Nothing else in this engine knows it, and no formula
/// reproduces it (it is a temporal filter over the scene's own content).
///
/// WHICH TEXTURE. `jahOldLum`, the adaptation HISTORY, not the `jahLum` the
/// tonemapper samples: kLum is Discardable (its content between frames is
/// undefined memory by definition) while the history is explicitly
/// keep_content, and the chain's last HDR pass copies one into the other — so
/// the history holds exactly the multiplier the last presented frame graded
/// with. One 1x1 R32_FLOAT texel, downloaded with accurate tracking; the cost
/// is one fence on a path that already stalls (a screenshot).
///
/// 0 means "there is nothing to read": no workspace, no HDR, the FIXED form
/// (whose exposure is a constant the caller already has), a chain with NO
/// METER (a shader profile without the compute jobs defines no history
/// texture, so the search below finds none), or a workspace that has not
/// presented a frame YET.
///
/// "YET" IS PER WORKSPACE, NOT PER VIEW, and that distinction is a defect that
/// was caught in review rather than in the field. `jahOldLum` is destroyed and
/// recreated with the workspace, so every REBUILD — and a rebuild is what any
/// shape change causes, `world.override({id:'ssr', value:'off'})` included —
/// starts the adaptation history over. mFramesPresented does not reset there
/// (it resets on scene bind and detach), so gating on it would have let a
/// rebuild-then-shoot sequence read the one-shot 1.0 seed at best and UNWRITTEN
/// VRAM at worst: the reflection_map class of defect, where `isfinite && > 0`
/// happily passes garbage into the grade. mWorkspaceFramesPresented is reset
/// inside attachWorkspace, beside the generation counter, so it can only mean
/// "frames THIS graph has drawn".
float OgreView::measuredExposureScale() const {
    // A READBACK IS A REQUEST (U3 stage 4a, decision 39 d): the host's call is answered on the engine's side.
    if (hostPosts()) { float r{}; mEngine->request([&](Engine &) { r = measuredExposureScale(); }, nullptr); return r; }
    if (!mWorkspace || !mRoot) return 0.0f;
    const ChainDesc d = chainDesc();
    if (!d.hdr || d.tonemapFixed) return 0.0f;
    if (mWorkspaceFramesPresented == 0u) return 0.0f;
    float measured = 0.0f;
    JAH_TRY {
        Ogre::TextureGpu *lum = nullptr;
        for (Ogre::CompositorNode *n : mWorkspace->getNodeSequence()) {
            if (!n) continue;
            if (Ogre::TextureGpu *t = n->getDefinedTexture(chain::exposureHistoryTextureName())) {
                lum = t;
                break;
            }
        }
        if (!lum) return 0.0f;
        Ogre::TextureGpuManager *tm = mRoot->getRenderSystem()->getTextureGpuManager();
        // THE TICKET IS OWNED, not just created: `download` and `map` can both
        // OGRE_EXCEPT (residency loss, a device reset), and the old shape leaked
        // a staging allocation on every one of those. A ticket is not a
        // SharedPtr, so the scope guard is the ownership.
        struct TicketScope {
            Ogre::TextureGpuManager *tm = nullptr;
            Ogre::AsyncTextureTicket *ticket = nullptr;
            bool mapped = false;
            ~TicketScope() {
                if (!ticket) return;
                if (mapped) ticket->unmap();
                tm->destroyAsyncTextureTicket(ticket);
            }
        } held{ tm, tm->createAsyncTextureTicket(1u, 1u, 1u, Ogre::TextureTypes::Type2D,
                                                 lum->getPixelFormat()) };
        if (!held.ticket) return 0.0f;
        held.ticket->download(lum, 0, true);
        const Ogre::TextureBox box = held.ticket->map(0);
        held.mapped = true;
        measured = box.getColourAt(0, 0, 0, lum->getPixelFormat()).r;
    } JAH_CATCH(mError, 0.0f);
    // A history that has not converged to anything finite is not an exposure.
    if (!(measured > 0.0f) || !std::isfinite(measured)) return 0.0f;
    return measured;
}

OgreView::~OgreView() {
    if (mAsyncShaders) detail::noteAsyncView(false);
    destroy();
}


bool OgreView::setCameraNode(NodeId node) {
    if (postedAsField([&](FrameInputView &p) { p.cameraNode = node; })) return true;   // the host's: a field (U3 4a)
    JAH_TRY {
        if (!mCamera) { mError = "setCameraNode: this view has no camera yet"; return false; }
        if (!node) {
            if (!mCameraNode) return true;
            mCameraNode = 0;
            // Back onto the scene root, and back to the pushed pose — the
            // description is still the last one the host sent.
            mCamera->detachFromParent();
            mScene->sceneManager()->getRootSceneNode(Ogre::SCENE_DYNAMIC)->attachObject(mCamera);
            mCamera->setPosition(toOgre(mCameraDesc.position));
            mCamera->setOrientation(Ogre::Quaternion(mCameraDesc.orientation.w,
                                                     mCameraDesc.orientation.x,
                                                     mCameraDesc.orientation.y,
                                                     mCameraDesc.orientation.z));
            return true;
        }
        if (!mScene) { mError = "setCameraNode: this view has no scene"; return false; }
        Ogre::SceneNode *target = mScene->node(node);
        if (!target) { mError = "setCameraNode: unknown node in this view's scene"; return false; }
        if (mCameraNode == node && mCamera->getParentSceneNode() == target) return true;
        mCamera->detachFromParent();
        target->attachObject(mCamera);
        // The camera's own local transform is the IDENTITY: the node carries the
        // pose, exactly as the pushed description used to.
        mCamera->setPosition(Ogre::Vector3::ZERO);
        mCamera->setOrientation(Ogre::Quaternion::IDENTITY);
        mCameraNode = node;
        return true;
    } JAH_CATCH(mError, false);
}

bool OgreView::setScene(Scene *scene) {
    // THE HOST'S BINDING IS ITS OWN RECORD (U3 4a): refused here against what the host bound (View::scene), then a
    // field the drain rebinds to.
    if (hostPosts()) {
        if (scene && mBoundScene && mBoundScene != scene) {
            mEngine->noteHostError("View '" + mIdentityName + "' already shows a scene; detach it (setScene(nullptr)) "
                                   "before binding another");
            return false;
        }
        postedAsField([&](FrameInputView &p) { p.scene = scene; });
        return true;
    }
    JAH_TRY {
        if (!scene) { detachScene(); return true; }
        if (mScene) {
            mError = "View '" + mIdentityName + "' already shows scene '" + mScene->name() +
                     "'; detach it (setScene(nullptr)) before binding another";
            return false;
        }
        auto *s = static_cast<OgreScene *>(scene);
        mCamera = s->sceneManager()->createCamera(mIdentityName + "/Camera");
        mCamera->setNearClipDistance(0.1f);
        // Ogre's default far plane is 100000; PSSM splits computed over that range
        // leave no shadow-map resolution for the actual scene (a View that is
        // never handed a CameraDesc keeps these defaults).
        mCamera->setFarClipDistance(1000.0f);
        mCamera->setAutoAspectRatio(true);
        // ...AND THE CAMERA THE ENGINE LAST APPLIED FROM A RECORD IS NOT THIS ONE: the drain applies a record's camera
        // only when it differs from mFrameApplied's (OgreEngine::drainFrameInput), so a host re-sending its unchanged
        // camera after a rebind left this fresh camera at the defaults above, for good (OPEN_REDS 2.2: the lab's world
        // after a script lent its view, 57594 of 57600 px moved). Forgotten here: the next record's camera reaches it.
        mFrameApplied.camera.reset();
        mFrameAppliedW = mFrameAppliedH = 0;
        mScene = s;
        // THE HOST'S RECORD IS THE HOST'S (decision 66; decision 45): written here only when the call in hand IS the host's
        // (an engine without records); under records the host wrote it at its own setScene.
        if (callIsTheHosts()) mBoundScene = scene;
        // ITS CAPTURES FOLLOW THE VIEW'S COMPILE MODE FROM THE FIRST FRAME (ASYNC-SHADERS-1): a
        // freshly bound scene would otherwise capture BLOCKING until the host's next push.
        if (mScene) mScene->setAsyncShaders(mAsyncShaders);
        // A new scene means nothing of it has been drawn yet: whatever is in
        // the window belongs to the previous scene (or to whoever owned those
        // pixels before this view existed). Hosts gate their loading cover on
        // this being 0.
        mFramesPresented = 0;
        // THE SCENE DECIDES THE ID PASS (ChainDesc::atomDraw): a view built before it
        // had a scene carries none, and the graph is re-derived HERE, before its first
        // attach, never one frame later. AND THE HIT LIST IS THE VIEW's (HISTORY-1 stage 2): a definition rebuilt while an
        // earlier scene's overflow had grown the list baked those rows (chainDesc: max(grown, created)); detachScene
        // reset the rows, so a same-shape scene re-derives the graph at the rows it would be built with now - a
        // definition rebuild, never a compile. (Rows are not shape - ChainDesc::sameShape - so sceneShapeMoved, which
        // rebuildRtt reads too, does not compare them.)
        if (sceneShapeMoved() || mChainHitListRows != chainDesc().hitListRows) rebuildDetachedWorkspaceDef();
        return attachWorkspace();
    } JAH_CATCH(mError, false);
}

// ---------------------------------------------------------------------------
// The workspace seam. Everything that (re)creates this view's workspace goes
// through these two functions — see the comment on the declarations.
bool OgreView::attachWorkspace() {
    JAH_TRY {
        if (mWorkspace) return true;
        // NO SCENE MEANS THE CLEAR-ONLY CHAIN, not "no workspace at all" (lane
        // STALE-VIEW-1). The seam is the seam: every caller that dropped a
        // workspace and asks for it back — a definition rebuild, a resize, an
        // MSAA change, the shadow-atlas swap, detachScene itself — gets back
        // whichever chain this view is entitled to right now.
        if (!mScene || !mCamera) return attachBlankWorkspace();
        // ...and a scene bind replaces the clear-only chain rather than stacking
        // a second workspace on the same target.
        detachBlankWorkspace();
        Ogre::TextureGpu *t = target();
        if (!t) return false;
        mWorkspace = mRoot->getCompositorManager2()->addWorkspace(
            mScene->sceneManager(), t, mCamera, mWorkspaceDef, drawing());
        if (!mWorkspace) return false;
        // ASYNC-SHADERS-1: the view's compile mode rides every rebuild of its chain.
        mWorkspace->setAsyncShaderCompile(mAsyncShaders);
        // THE ATOM VIEW'S PASSES START OFF (kAtomViewExecutionBit): the view's atom
        // listener sets the bit, per frame, only while the scene's view is on.
        // ...AND THE PHOTON VIEW'S (kPhotonExecutionBits), by its listener likewise.
        // ...and the occlusion's no-stock arm (kAtomNoStockExecutionBit) until the listener first decides: the
        // stock arm is exact in every frame.
        mWorkspace->setExecutionMask(
            Ogre::uint8(0xFFu & ~kAtomViewExecutionBit & ~kPhotonExecutionBits & ~kAtomNoStockExecutionBit));
        for (Ogre::CompositorWorkspaceListener *l : mWorkspaceListeners)
            mWorkspace->addListener(l);
        ++mWorkspaceGeneration;
        // A NEW GRAPH HAS DRAWN NOTHING. Every keep_content texture in the chain
        // — the HDR adaptation history above all — was just destroyed and
        // recreated, so anything that reads one back has to know that this
        // particular graph has not written it yet (measuredExposureScale says
        // why that is not the same question as mFramesPresented).
        mWorkspaceFramesPresented = 0;
        // THE REMEMBERED EXPOSURE SEED (seedExposureHistory's note). This is
        // the frame-zero of a brand-new graph: its keep_content textures have
        // just been created and the seed pass still owes its one initial
        // execution, so a value the caller handed over before this chain
        // existed lands here and nowhere else. Spent exactly once — a chain
        // with no seed pass drops it rather than holding it for a later,
        // unrelated rebuild.
        if (mPendingExposureSeed > 0.0f) {
            const float pending = mPendingExposureSeed;
            mPendingExposureSeed = 0.0f;
            seedExposureHistory(pending);
        }
        // RE-ASSERT THE INSET'S POSITION (CAMERAS_SPEC §7.2's ordering trap).
        // The main workspace has just been appended, so it is now LAST on the
        // target and would paint over the inset. There is no reorder API: the
        // inset is removed and re-added, here, after every single main-workspace
        // build — which is exactly why that all goes through this one seam.
        syncPip();
        applyPip();
        return true;
    } JAH_CATCH(mError, false);
}

void OgreView::setVrSsrOverride(int row) {
    if (mVrSsrOverride == row) return;
    mVrSsrOverride = row;
    // Re-apply the policy to what this view is already carrying: the override is
    // set before the first push in practice, but a view that never re-pushed
    // would otherwise keep the row it was built with.
    if (mStereo) setPostFx(mPostFx);
}

void OgreView::setVrRenderScaleOverride(float s) {
    s = s > 0.0f ? detail::renderScaleLaw(s) : 0.0f;   // 0 follows the project; any other scale at its law (RenderScaleLaw.h)
    if (mVrRenderScaleOverride == s) return;
    mVrRenderScaleOverride = s;
    if (mStereo) setPostFx(mPostFx);   // (setVrSsrOverride's reason)
}

void OgreView::setVrHdrReadbackOverride(bool on) {
    if (mVrHdrReadbackOverride == on) return;
    mVrHdrReadbackOverride = on;
    if (mStereo) setPostFx(mPostFx);   // (setVrSsrOverride's reason)
}

void OgreView::setStereo(bool on, const std::string &cullCamera) {
    if (mStereo == on && mCullCameraName == cullCamera) return;
    mStereo = on;
    mCullCameraName = cullCamera;
    // THE POLICY FOLLOWS THE FLAG (lane EYE-GRADE-1). A view told it is stereo
    // after its description was pushed — which is the order the session builds
    // in — must re-filter what it is holding, or it would render one chain
    // shape with a description the stereo target cannot carry until the next
    // push arrived. Re-entering setPostFx here is safe: the policy is
    // idempotent, so the guarded compare below drops the call when nothing
    // moved.
    if (on) {
        PostFxDesc fx = mPostFx;
        applyVrViewPolicy(fx, mVrSsrOverride);
        if (mVrRenderScaleOverride > 0.0f) fx.renderScale = mVrRenderScaleOverride;
        if (mVrHdrReadbackOverride) fx.hdrReadback = true;
        mPostFx = fx;
    }
    // The flag lives on the pass DEFINITIONS, so this is a definition rebuild
    // and not a live write — the same operation a shadow-node or an effect
    // change performs. It happens exactly twice per session (begin and end).
    //
    // ...AND THE TARGET FOLLOWS IT (LAYERED-STEREO-1): a stereo view's target is
    // a two-layer array, one eye per layer at the same origin, which is what
    // makes its chain a multiview one. An RTT cannot change shape in place, so
    // it is recreated between the detach and the rebuild — one rebuild.
    JAH_TRY {
        const bool hadWorkspace = detachWorkspace();
        // Only when the shape is wrong: the session's pair is BORN layered
        // (OgreEngine::createStereoPairView), and ending a session makes it 2D.
        if (mTexture && mTexture->getNumSlices() != stereoTargetLayers(mStereo)) {
            mRoot->getRenderSystem()->getTextureGpuManager()->destroyTexture(mTexture);
            mTexture = createRtt(mRoot, processUniqueName("rtt"), mWidth, mHeight,
                                 mRequestedSamples, stereoTargetLayers(mStereo), mTargetFormat);
        }
        rebuildDetachedWorkspaceDef();
        if (hadWorkspace) attachWorkspace();
    } JAH_CATCH(mError, );
}

bool OgreView::detachWorkspace() {
    // The clear-only chain targets the same texture and answers the same
    // question (see the declaration); a view never has both.
    if (!mWorkspace) return detachBlankWorkspace();
    // A clean capture's workspace is an instance of the definition about to go
    // (CLOSE-SHOT-2): it goes first. Its ticket, if a copy is in flight, stays.
    destroyCaptureWorkspace();
    // THE REFLECTION TRACE HOLDS THIS CHAIN'S TEXTURES (PHOTON_SPEC §7 R5).
    // Everything below is about to destroy them; see dropReflectState().
    dropReflectState();
    JAH_TRY {
        // The inset's workspace targets the same texture and names a camera the
        // main path may be about to replace: it goes first, and comes back
        // through attachWorkspace's syncPip.
        if (mPipWorkspace) {
            mRoot->getCompositorManager2()->removeWorkspace(mPipWorkspace);
            mPipWorkspace = nullptr;
        }
        for (Ogre::CompositorWorkspaceListener *l : mWorkspaceListeners)
            mWorkspace->removeListener(l);
        mRoot->getCompositorManager2()->removeWorkspace(mWorkspace);
        mWorkspace = nullptr;
        return true;
    } JAH_CATCH(mError, false);
}

// ---------------------------------------------------------------------------
// THE CLEAR-ONLY WORKSPACE (chain::buildBlank; lane STALE-VIEW-1). Reached only
// through attachWorkspace/detachWorkspace above, so it obeys the same seam every
// other workspace in this engine does.
bool OgreView::attachBlankWorkspace() {
    if (mBlankWorkspace) return true;
    JAH_TRY {
        Ogre::TextureGpu *t = target();
        if (!t || !mEngine) return false;
        Ogre::SceneManager *sm = mEngine->blankSceneManager();
        if (!sm) return false;
        if (!mBlankCamera) {
            // ONE CAMERA, FOR THE LIFE OF THE VIEW. It is created on a scene
            // manager that outlives every scene, so — unlike the scene chain's
            // camera — it survives the binds and there is nothing to churn.
            // Nothing is ever drawn through it: the only pass that names it
            // renders the overlay queues, which are screen-space.
            mBlankCamera = sm->createCamera(mIdentityName + "/BlankCamera");
            mBlankCamera->setAutoAspectRatio(true);
        }
        if (mBlankWorkspaceDef.empty()) mBlankWorkspaceDef = mIdentityName + "/BlankWorkspace";
        // REBUILT EVERY TIME, because the two things the chain is made of can
        // both have moved since the last one: the view's BACKGROUND (the clear
        // colour) and its overlay entitlement. A definition rebuild of two
        // passes costs nothing, and it keeps setBackground's contract —
        // "rebuildWorkspaceDef and the next frame has the new colour" — true
        // for a scene-less view as well.
        chain::destroy(mRoot->getCompositorManager2(), mBlankWorkspaceDef, mBlankNodeDefs);
        chain::buildBlank(mRoot->getCompositorManager2(), mBlankWorkspaceDef, mBackground,
                          overlaysAllowed(), chainDesc().displayEncode, mBlankNodeDefs);
        mBlankWorkspace = mRoot->getCompositorManager2()->addWorkspace(
            sm, t, mBlankCamera, mBlankWorkspaceDef, drawing());
        // THE SCENE-LESS FRAME COMPILES LIKE THE VIEW (ASYNC-SHADERS-1): its overlay pass drew
        // the HUD's unlit fill and font with a blocking compile while the view was between
        // scenes in an asynchronous session (measured: 'Jahshaka/OverlayFill', 'Fonts/DebugFont'
        // built in the frame on the main thread).
        if (mBlankWorkspace) mBlankWorkspace->setAsyncShaderCompile(mAsyncShaders);
        return mBlankWorkspace != nullptr;
    } JAH_CATCH(mError, false);
}

bool OgreView::detachBlankWorkspace() {
    if (!mBlankWorkspace) return false;
    JAH_TRY {
        mRoot->getCompositorManager2()->removeWorkspace(mBlankWorkspace);
        mBlankWorkspace = nullptr;
        return true;
    } JAH_CATCH(mError, false);
}

void OgreView::destroyBlankChain() {
    detachBlankWorkspace();
    JAH_TRY {
        chain::destroy(mRoot->getCompositorManager2(), mBlankWorkspaceDef, mBlankNodeDefs);
        // A CAMERA IS THE ONLY EVIDENCE THIS VIEW EVER HAD A CLEAR-ONLY CHAIN,
        // and it is what the null test is for: asking the engine for the blank
        // manager here would CREATE one for a view that never used it (a
        // getter that allocates, in a teardown path).
        if (mBlankCamera) {
            if (Ogre::SceneManager *sm = mEngine ? mEngine->blankSceneManager() : nullptr)
                sm->destroyCamera(mBlankCamera);
            mBlankCamera = nullptr;
        }
    } JAH_CATCH(mError, );
}

// THE SMOOTHED SMAA's EYE GATE (AA-PROFILES-1 stage 3; the spec's OPEN CALL 4, and OPEN CALL 11 as proposed at the
// signing). Per eye - the camera's own pose for a mono view, each eye's from its VrData in the pair (getVrViewMatrix /
// getVrProjectionMatrix: one anchor and one bit per eye, read at gl_ViewIndex) - the gate is OPEN while the eye holds
// within ONE PIXEL's ANGLE of turn (that eye's fov / its pixel height) and ONE TRAVEL QUANTUM (the eye travel that moves
// a point at 1 m by one pixel: 2 / (|P11| H), the size of a pixel at 1 m) of the pose its gate last opened at, under
// the same projection. Outside either it is SHUT for this frame (a = 1: plain SMAA, this frame's decision whole) and
// the anchor moves to this pose. A still pose is never bit-exact in a headset (DOCS/traps/VR.md "A STILL POSE IS NEVER
// BIT-EXACT IN VR"): the quanta, not equality, are the law. THE OPPOSITE CASE of "a moved camera is not a new view"
// (traps engine/rays-and-reflection.md): the weights are not a radiance history - a moved eye sees new edges, and a
// pixel takes this frame's decision whole. The first frame of a new workspace is shut: its histories are garbage until
// that frame writes them. An orthographic eye: its turn quantum is the same 1 m pixel (no fov).
void OgreView::smaaSmoothGates(bool open[2], float resetRects[64], int preset) {
    open[0] = open[1] = false;
    std::fill(resetRects, resetRects + 64, 0.0f);
    const bool reseed = mSmaaSeededGeneration != mWorkspaceGeneration;
    mSmaaSeededGeneration = mWorkspaceGeneration;
    Ogre::Camera *cam = camera();
    if (!cam) return;
    const unsigned eyes = cam->getVrData() ? 2u : 1u;
    const Ogre::Real pixels = Ogre::Real(std::max(1u, height()));
    for (unsigned eye = 0; eye < eyes; ++eye) {
        const Ogre::Matrix4 view = cam->getVrViewMatrix(eye);
        const Ogre::Real p11 = std::abs(cam->getVrProjectionMatrix(eye)[1][1]);
        const bool ortho = cam->getVrProjectionMatrix(eye)[3][3] == Ogre::Real(1);
        const Ogre::Real travelQuantum = Ogre::Real(2) / (p11 * pixels);
        const Ogre::Real turnQuantum = ortho ? travelQuantum : Ogre::Real(2) * std::atan(Ogre::Real(1) / p11) / pixels;
        const Ogre::Matrix4 &anchor = mSmaaAnchorView[eye];
        bool holds = !reseed && p11 > Ogre::Real(0) && mSmaaAnchorP11[eye] == p11;
        if (holds) {
            // THE TURN: two rotations differ by ||Ra - Rb||_F = 2 sqrt(2) sin(theta / 2) (no acos near 1: a pixel's angle
            // is ~1e-3 rad, which a cosine in float cannot resolve).
            Ogre::Real f = 0;
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) f += (view[r][c] - anchor[r][c]) * (view[r][c] - anchor[r][c]);
            const Ogre::Real turn =
                Ogre::Real(2) * std::asin(std::min(Ogre::Real(1), std::sqrt(f) / Ogre::Real(2.0 * std::sqrt(2.0))));
            const Ogre::Real travel = view.inverseAffine().getTrans().distance(anchor.inverseAffine().getTrans());
            holds = turn <= turnQuantum && travel <= travelQuantum;
        }
        open[eye] = holds;
        if (!holds) {
            mSmaaAnchorView[eye] = view;
            mSmaaAnchorP11[eye] = p11;
        }
    }
    if (eyes == 1u) open[1] = open[0];   // a mono view's one entry (its quad reads .x only)

    // THE SCENE's REAL CHANGES (AA-PROFILES-1 stage 3, the lead's ruling on the queue's BACK: a moved object shows at
    // once). The pixel test cannot see them all: a texel's weights follow the whole edge run through it, so a mover
    // sliding along its own edge moves weights where no luma moved (JahSmaaSmooth_ps.glsl says it). THE SOURCE: the
    // changed-region list as it closed before this render (OgreEngine::runFrame: closeGiRegions, then
    // _updateAllRenderTargets), each close read once. THE KINDS, by the split REDS-C8's walk draws between a REAL CHANGE
    // and an ESTIMATE CONVERGING (the lead's ruling, 2026-12-07): a real change resets - a moved or posed slot's swept box
    // (Mover), an edit (Edit), a material edit (Material: it can move SMAA's edge decision at a run's ends - a user's
    // change, never smoothed), a lamp and a lamp's shadow range (Lamp, LampShadow) - as the pixels of its screen rect,
    // dilated by SMAA's search reach; a relight (CardScene, Card) and a scroll's slab (Slab) are the estimate converging,
    // the smoothing's purpose (the reflection's walk runs through them too). WHOLESALE (the eye's
    // gate shut this frame) where a rect cannot say it: an overflow or a lighting restart (the sun, the sky, a change
    // with no box), a mover's sun shadow (it lies outside its box), a missed close, more than 8 rects, a box across the
    // near plane, the scene's structure (a slot born or dead, a mesh set changed), and a real change the list did not
    // carry (a scene with no GI lists no edit and no lamp): a caster move (the scene's shadow epoch), a material edit
    // (PhotonComponent::materialEditSerial, every edit) and a lamp or environment write (OgreScene::lightWriteSerial)
    // with no region of their kind in this close. THE PICTURE's RECT: a camera that constrains its aspect draws inside
    // the letterbox (applyLetterbox, chain::letterboxRect), so its NDC maps through that rect, not the whole target
    // (the final read's B1).
    OgreScene *scene = ogreScene();
    if (!scene) return;
    bool wholesale = false;
    std::vector<std::pair<Ogre::Vector3, Ogre::Vector3>> boxes;   // (lo, hi)
    const detail::GpuScene &gs = scene->gpuScene();
    const unsigned long long structure = (unsigned long long)gs.slotCount() * 1099511628211ull ^ gs.meshSetSerial();
    if (structure != mSmaaStructureSeen) wholesale = true;
    mSmaaStructureSeen = structure;
    bool listedMove = false, listedMaterial = false, listedLamp = false;
    const PhotonComponent &ph = scene->photon();
    const GiChangedRegions &list = ph.changedRegions();
    const unsigned long long close = ph.regionCloseSerial();
    if (list.available && close != mSmaaCloseSeen) {
        if (mSmaaCloseSeen != 0ull && close != mSmaaCloseSeen + 1ull) wholesale = true;   // a close this view missed
        if (list.overflow || list.restart) wholesale = true;
        for (const GiChangedRegion &r : list.regions) {
            switch (r.kind) {
            case GiRegionKind::Mover:
            case GiRegionKind::Edit:
            case GiRegionKind::Material:
            case GiRegionKind::Lamp:
            case GiRegionKind::LampShadow:
                boxes.emplace_back(Ogre::Vector3(r.lo.x, r.lo.y, r.lo.z), Ogre::Vector3(r.hi.x, r.hi.y, r.hi.z));
                listedMove = listedMove || r.kind == GiRegionKind::Mover || r.kind == GiRegionKind::Edit;
                listedMaterial = listedMaterial || r.kind == GiRegionKind::Material || r.kind == GiRegionKind::Edit;
                listedLamp = listedLamp || r.kind == GiRegionKind::Lamp || r.kind == GiRegionKind::LampShadow;
                break;
            case GiRegionKind::MoverShadow: wholesale = true; break;
            default: break;   // (Slab, Card, CardScene: the estimate converging)
            }
        }
    }
    mSmaaCloseSeen = list.available ? close : mSmaaCloseSeen;
    const unsigned long long epoch = scene->shadowEpoch();
    if (epoch != mSmaaEpochSeen && !listedMove) wholesale = true;
    mSmaaEpochSeen = epoch;
    const unsigned long long materials = ph.materialEditSerial(), lamps = scene->lightWriteSerial();
    if (materials != mSmaaMaterialsSeen && !listedMaterial) wholesale = true;
    if (lamps != mSmaaLampsSeen && !listedLamp) wholesale = true;
    mSmaaMaterialsSeen = materials;
    mSmaaLampsSeen = lamps;

    const Ogre::Real reach = Ogre::Real(chain::smaaSearchReach(preset));
    const Ogre::Real w = Ogre::Real(std::max(1u, width())), h = pixels;
    float inner[4] = { 0.0f, 0.0f, 1.0f, 1.0f };   // the picture's rect in the target (relative)
    if (mCameraDesc.constrainAspect && mCameraDesc.aspect > 0.0f)
        chain::letterboxRect(mCameraDesc.aspect, float(w / h), inner);
    const Ogre::Real ix0 = Ogre::Real(inner[0]) * w, iy0 = Ogre::Real(inner[1]) * h;
    const Ogre::Real iw = Ogre::Real(inner[2]) * w, ih = Ogre::Real(inner[3]) * h;
    for (unsigned eye = 0; eye < eyes; ++eye) {
        if (!open[eye]) continue;
        if (wholesale || boxes.size() > 8u) { open[eye] = false; continue; }
        const Ogre::Matrix4 vp = cam->getVrProjectionMatrix(eye) * cam->getVrViewMatrix(eye);
        for (size_t b = 0; b < boxes.size(); ++b) {
            Ogre::Real x0 = ix0 + iw, y0 = iy0 + ih, x1 = ix0, y1 = iy0;
            bool nearPlane = false;
            for (int k = 0; k < 8; ++k) {
                const Ogre::Vector3 &lo = boxes[b].first, &hi = boxes[b].second;   // k's bits: each axis' min or max
                const Ogre::Vector3 c((k & 1) ? hi.x : lo.x, (k & 2) ? hi.y : lo.y, (k & 4) ? hi.z : lo.z);
                const Ogre::Vector4 clip = vp * Ogre::Vector4(c.x, c.y, c.z, Ogre::Real(1));
                if (!(clip.w > Ogre::Real(1e-4))) { nearPlane = true; break; }
                // NDC to the quad's gl_FragCoord (y down) through the picture's rect: x right, y = (1 - ndc.y) / 2.
                const Ogre::Real px = ix0 + (clip.x / clip.w * Ogre::Real(0.5) + Ogre::Real(0.5)) * iw;
                const Ogre::Real py = iy0 + (Ogre::Real(0.5) - clip.y / clip.w * Ogre::Real(0.5)) * ih;
                x0 = std::min(x0, px); x1 = std::max(x1, px); y0 = std::min(y0, py); y1 = std::max(y1, py);
            }
            if (nearPlane) { open[eye] = false; break; }
            float *rect = resetRects + 4 * (eye * 8u + b);
            rect[0] = float(std::max(ix0, x0 - reach));   // (clamped to the picture: the bars carry no weights)
            rect[1] = float(std::max(iy0, y0 - reach));
            rect[2] = float(std::min(ix0 + iw, x1 + reach));
            rect[3] = float(std::min(iy0 + ih, y1 + reach));
        }
    }
    if (eyes == 1u) open[1] = open[0];
    scene->noteSmoothedAa(open[0] || open[1]);   // THE SCREEN's REPORT to the arbiter (OgreScene::stepSettle, stage 3)
}

void OgreView::syncGlobalsListener() {
    // THE ARMING RULE, and it is what preserves the determinism law for free:
    // chainDesc() has already cleared every effect for an offscreen view that
    // did not opt in, so anyEffect() is false there and no listener is ever
    // created — a thumbnail cannot be reached by this mechanism even in
    // principle.
    const bool wanted = drawing() && mScene && mCamera && chainDesc().anyEffect();
    if (!wanted) {
        if (mGlobalsListener) {
            removeWorkspaceListener(mGlobalsListener.get());
            mGlobalsListener.reset();
        }
        return;
    }
    if (!mGlobalsListener) {
        mGlobalsListener.reset(new chain::ViewGlobalsListener());
        // Through the seam, so it survives every workspace rebuild — which is
        // constant here: an enable-flag change to the post chain IS a rebuild.
        addWorkspaceListener(mGlobalsListener.get());
    }
    mGlobalsListener->mRoot = mRoot;
    mGlobalsListener->mView = this;
}

void OgreView::addWorkspaceListener(Ogre::CompositorWorkspaceListener *l) {
    if (!l) return;
    if (std::find(mWorkspaceListeners.begin(), mWorkspaceListeners.end(), l) !=
        mWorkspaceListeners.end())
        return;
    mWorkspaceListeners.push_back(l);
    JAH_TRY {
        if (mWorkspace) mWorkspace->addListener(l);
        if (mCaptureWorkspace && capturesWith(l)) mCaptureWorkspace->addListener(l);
    } JAH_CATCH(mError, );
}

void OgreView::removeWorkspaceListener(Ogre::CompositorWorkspaceListener *l) {
    auto it = std::find(mWorkspaceListeners.begin(), mWorkspaceListeners.end(), l);
    if (it == mWorkspaceListeners.end()) return;
    mWorkspaceListeners.erase(it);
    JAH_TRY {
        if (mWorkspace) mWorkspace->removeListener(l);
        if (mCaptureWorkspace) mCaptureWorkspace->removeListener(l);
    } JAH_CATCH(mError, );
}

unsigned OgreView::workspaceGeneration() const { return mWorkspaceGeneration; }

unsigned long long OgreView::framesPresented() const { return mFramesPresented; }

void OgreView::notePresented() {
    mCaptureThisFrame = false;   // the capture flag is one frame's (beginFrameCapture)
    JAH_TRY { if (mCaptureWorkspace) mCaptureWorkspace->setEnabled(false); } JAH_CATCH(mError, );
    // Deliberately conservative: a disabled view's workspace is skipped by the
    // compositor, and a view with no scene or no workspace draws nothing. Only
    // frames that really put this view's pixels on the target count.
    if (drawing() && mWorkspace && mScene) { ++mFramesPresented; ++mWorkspaceFramesPresented; }
    // ...and the other half (View::blankFramesPresented): the frames this view
    // put on screen with NO scene bound — its background and the HUD over it.
    // Counted separately and never reset, because it answers a different
    // question: not "are there pixels of THIS world yet" but "did the teardown
    // reach the screen at all".
    else if (drawing() && mBlankWorkspace && !mScene) ++mBlankFramesPresented;
}

unsigned long long OgreView::blankFramesPresented() const { return mBlankFramesPresented; }

void OgreView::detachScene(bool takeBlank) {
    // A CAPTURE ASKED OF THIS SCENE DIES WITH IT (CLOSE-SHOT-2): an armed request
    // left standing would photograph the NEXT world for a caller that asked about
    // this one (a project tile written under the wrong project).
    releaseFrameCapture();
    destroyCaptureWorkspace();
    JAH_TRY {
        detachWorkspace();
        // The inset's camera belongs to the scene that is going away, and its
        // definitions name this view — both die here, workspace before camera.
        destroyPip();
        // ...AND THE REQUEST DIES WITH IT (VIEWS-XID-1). The desc names a camera
        // pose, a rect and a grade chosen for the scene that is going away; a
        // PiP is never rebuilt on a scene it was not asked for. Kept, the next
        // setScene's attachWorkspace -> syncPip rebuilt the inset on the NEW
        // scene before the host had pushed anything, the synchronous cover
        // frames drew it, and the device was lost (Xid 13 "3D WIDTH ZT", Xid 31
        // — 14/14 runs; 0/31 with this line, spikes/views-xid-1/). A host that
        // wants an inset on the new scene asks for it again with setPip.
        mPip = ViewPipDesc{};
        if (mCamera && mScene && mScene->sceneManager()) mScene->sceneManager()->destroyCamera(mCamera);
        mCamera = nullptr;
        // The camera rode a node of the scene that is going away.
        mCameraNode = 0;
        if (mScene) mScene->noteAtomPbsView(this, false, false);
        // THE PHOTON VIEW's view half goes with the scene: its listener, the
        // tier's overlay, and this view from the scene's shapes.
        if (mScene) mScene->notePhotonView(this, false, OgreScene::PhotonViewShape());
        if (mPhotonListener) {
            removeWorkspaceListener(mPhotonListener.get());
            mPhotonListener.reset();
        }
        if (mPhotonOverlay) retirePhotonOverlay();
        mScene  = nullptr;
        if (callIsTheHosts()) mBoundScene = nullptr;   // the host's record, the host's (decision 66)
        mFramesPresented = 0;
        // THE HIT LIST'S GROWTH IS THE SCENE's (URGENT #157): the list died with the workspace above; the next scene's
        // graph is built at ITS creation size, never at the rows an earlier scene's overflow or a larger target grew to.
        mHitListRows = 0u;
        // AND THE CLEAR-ONLY CHAIN TAKES OVER, in the same call (lane
        // STALE-VIEW-1). Without it this view would present nothing until a
        // scene was bound again, and a window that presents nothing keeps the
        // frame the X server was last given — the world that has just been torn
        // down. See chain::buildBlank. (Not on the way out: see `takeBlank`.)
        if (takeBlank) attachWorkspace();
    } JAH_CATCH(mError, );
}

void OgreView::setCamera(const CameraDesc &c) {
    if (postedAsField([&](FrameInputView &p) { p.camera = c; })) return;   // the host's: a field (U3 4a)
    JAH_TRY {
        if (!mCamera) return;
        // TWO CAMERA PROPERTIES REACH THE GRAPH: the LETTERBOX (extra passes
        // and inset viewports) and the ORTHOGRAPHIC GATE in chainDesc() (which
        // clears SSR and SSAO for an axis view). Both go through the same "only
        // a shape change rebuilds" rule as the post chain, and through the same
        // comparison setPostFx uses rather than a second hand-written test —
        // everything else, including the authored aspect and the camera's whole
        // pose, is free.
        const ChainDesc before = chainDesc();
        mCameraDesc = c;
        if (!ChainDesc::sameShape(before, chainDesc())) rebuildWorkspaceDef();
        applyLetterbox();
        // THE POSE, unless the camera is RIDING A NODE (setCameraNode): then the
        // node is the pose and these two fields are stale by definition — they
        // were read outside the frame, and the node resolves inside it.
        if (!mCameraNode) {
            mCamera->setPosition(toOgre(c.position));
            mCamera->setOrientation(Ogre::Quaternion(c.orientation.w, c.orientation.x,
                                                     c.orientation.y, c.orientation.z));
        }
        mCamera->setNearClipDistance(std::max(c.nearClip, 0.001f));
        mCamera->setFarClipDistance(std::max(c.farClip, c.nearClip + 0.01f));
        if (c.orthographic) {
            mCamera->setProjectionType(Ogre::PT_ORTHOGRAPHIC);
            // The REAL target size, not the last requested one: an ortho view
            // whose window is mid-resize would otherwise project through a stale
            // aspect and its pick rays would miss.
            const unsigned tw = width(), th = height();
            const float aspect = th ? float(tw) / float(th) : 1.0f;
            // orthoSize is the HALF vertical extent (the document camera's
            // ortho(-orthoSize..+orthoSize) convention); Ogre's setOrthoWindow
            // takes FULL extents. Passing orthoSize directly rendered 2x
            // zoomed relative to the document's pick-ray mapping — off-center
            // clicks then selected the wrong object in axis views.
            mCamera->setOrthoWindow(2.0f * c.orthoSize * aspect, 2.0f * c.orthoSize);
        } else {
            mCamera->setProjectionType(Ogre::PT_PERSPECTIVE);
            // THE WIDE-ASPECT FRAMING HOLD (CameraDesc::framingAspect). The
            // aspect is the REAL target's, read here and not cached, for the
            // same reason the ortho branch above reads it: a window mid-resize
            // must project through the size it actually has. A camera with no
            // hold (every authored one) — and every camera on a target at or
            // below its framing aspect — takes the identity path and its
            // fovDegrees reaches setFOVy bit-for-bit unchanged.
            const unsigned tw = width(), th = height();
            const float targetAspect = th ? float(tw) / float(th) : 1.0f;
            const float fov = verticalFovForFramingAspect(c.fovDegrees, targetAspect,
                                                          c.framingAspect);
            mCamera->setFOVy(Ogre::Degree(std::max(1.0f, std::min(fov, 179.0f))));
        }
        // §7.4: setAutoAspectRatio is ON for every ordinary view (the image
        // fills the target), and must be OFF for a constrained one or the
        // camera adopts the target's aspect and the shot is stretched into the
        // bars instead of fitted between them.
        mCamera->setAutoAspectRatio(!chainDesc().letterbox);
        if (chainDesc().letterbox) mCamera->setAspectRatio(c.aspect);
        applyLensShift(mCamera, c, viewAspect(c));
    } JAH_CATCH(mError, );
}

// ---------------------------------------------------------------------------
// LENS SHIFT (CAMERA_LENS_SPEC §3). The document authors a FRACTION OF THE
// FRAME; a projection needs a world-space offset at the near plane. This is the
// conversion, and it lives here — not in the document and not in the mirror —
// because it needs the aspect the view is ACTUALLY rendering at, which only a
// view knows.
//
// THE TRAP, verified in the pin (OgreFrustum.cpp:370-371): setFrustumOffset is
// world-space and Ogre scales it internally by mNearDist / mFocalLength, where
// mFocalLength is the STEREO divisor (default 1.0) and emphatically NOT a
// camera lens — nothing in this program calls Frustum::setFocalLength. With the
// default the near distance cancels, but the multiplication is written out
// anyway: the cancellation is a property of a default somebody could change.
//
// The DOCUMENT does the identical arithmetic for its own projection matrix
// (iris::lens::nearOffsetFromShift, CameraNode::updateCameraMatrices) so
// picking rays land in the shifted image. The two must agree; the formula is
// one line and the engine may not include the document's headers, so it is
// spelled twice on purpose, each pointing at the other.
float OgreView::viewAspect(const CameraDesc &c) const {
    if (chainDesc().letterbox && c.aspect > 0.0f) return c.aspect;
    const unsigned w = width(), h = height();
    return h ? float(w) / float(h) : 1.0f;
}

void OgreView::applyLensShift(Ogre::Camera *camera, const CameraDesc &c, float aspect) {
    if (!camera) return;
    // Orthographic frusta ignore the offset entirely in the pin ("Unknown how
    // to apply frustum offset to orthographic camera, just ignore here",
    // OgreFrustum.cpp) — say so by zeroing rather than pretending.
    if (c.orthographic || (c.lensShiftX == 0.0f && c.lensShiftY == 0.0f)) {
        camera->setFrustumOffset(Ogre::Vector2::ZERO);
        return;
    }
    const float nearDist = std::max(c.nearClip, 0.001f);
    const float fovDeg   = std::max(1.0f, std::min(c.fovDegrees, 179.0f));
    const float halfH    = std::tan(float(fovDeg) * 0.5f * 3.14159265f / 180.0f) * nearDist;
    const float halfW    = halfH * (aspect > 0.0f ? aspect : 1.0f);
    const float stereoFocal = camera->getFocalLength() > 0.0f ? camera->getFocalLength() : 1.0f;
    const float scale    = nearDist / stereoFocal;
    // offsetAtNear = shift * (2 * halfExtent); frustumOffset = offsetAtNear / scale
    camera->setFrustumOffset(
        Ogre::Vector2((c.lensShiftX * 2.0f * halfW) / scale,
                      (c.lensShiftY * 2.0f * halfH) / scale));
}

// ---------------------------------------------------------------------------
// LETTERBOX (CAMERAS_SPEC §7.4). The FLAG is a graph change and lives in
// ChainDesc; the RECTANGLE is derived from the target's own aspect, so it moves
// on every resize and is written straight onto the pass definitions — which
// Ogre re-reads on every execute, so this rebuilds nothing.
void OgreView::applyLetterbox() {
    if (mChainHandles.insetPasses.empty() && mChainHandles.scissorPasses.empty()) return;
    JAH_TRY {
        const unsigned w = width(), h = height();
        const float targetAspect = h ? float(w) / float(h) : 1.0f;
        float inner[4];
        chain::letterboxRect(mCameraDesc.aspect, targetAspect, inner);
        for (Ogre::CompositorPassDef *p : mChainHandles.insetPasses) {
            auto &vp = p->mVpRect[0];
            vp.mVpLeft = inner[0]; vp.mVpTop = inner[1];
            vp.mVpWidth = inner[2]; vp.mVpHeight = inner[3];
            vp.mVpScissorLeft = inner[0]; vp.mVpScissorTop = inner[1];
            vp.mVpScissorWidth = inner[2]; vp.mVpScissorHeight = inner[3];
        }
        // The post quads: scissor only, viewport untouched (ChainHandles::
        // scissorPasses says why). The rectangle is relative, so it is the
        // same numbers whatever the quad's target resolution.
        for (Ogre::CompositorPassDef *p : mChainHandles.scissorPasses) {
            auto &vp = p->mVpRect[0];
            vp.mVpScissorLeft = inner[0]; vp.mVpScissorTop = inner[1];
            vp.mVpScissorWidth = inner[2]; vp.mVpScissorHeight = inner[3];
        }
        if (mChainHandles.letterboxSwatch)
            mChainHandles.letterboxSwatch->setAllClearColours(toOgre(mBackground));
    } JAH_CATCH(mError, );
}

// THE HOST'S SETTER (ENGINE-UPGRADE-U3 stage 2): what it pushed is kept on its side of the boundary
// (View::pushed*), then applied; the engine's own callers (the drain, the VR session's views) apply directly.
void OgreView::setEnabled(bool on) {
    if (postedAsField([&](FrameInputView &p) { p.enabled = on; })) return;   // the host's: a field (U3 4a)
    applyEnabled(on);
}

void OgreView::applyEnabled(bool on) {
    mEnabled = on;
    applyWorkspacesEnabled();
}

// THE VR SESSION PAINTS THE HEADSET'S EYE OVER THIS VIEW (ENGINE-UPGRADE-U3 stage 2 read F2): the view's own
// workspaces stop drawing while the session's mirror covers it — render-side state, never the host's record of its
// enable (View::pushedEnabled): the host's wish and the session's cover combine, and the cover going away gives back
// exactly what the host asked for.
void OgreView::setSessionCovers(bool covers) {
    if (covers == mSessionCovers) return;
    mSessionCovers = covers;
    applyWorkspacesEnabled();
}

void OgreView::applyWorkspacesEnabled() {
    const bool on = drawing();
    JAH_TRY {
        if (mWorkspace) mWorkspace->setEnabled(on);
        // ...and so does the clear-only one: a hidden viewport must not clear
        // pixels it does not own.
        if (mBlankWorkspace) mBlankWorkspace->setEnabled(on);
        // The inset rides the view: a disabled view that still ran its second
        // workspace would draw an inset onto a frame nobody else touched.
        if (mPipWorkspace) mPipWorkspace->setEnabled(on);
    } JAH_CATCH(mError, );
}

Colour OgreView::background() const { return mBackground; }
bool OgreView::shadows() const { return mShadows; }

// THE HOST'S SETTER (ENGINE-UPGRADE-U3 stage 2): what it pushed is kept on its side of the boundary
// (View::pushed*), then applied; the engine's own callers (the drain, the VR session's views) apply directly.
void OgreView::setShadows(bool on) {
    if (postedAsField([&](FrameInputView &p) { p.shadows = on; })) return;   // the host's: a field (U3 4a)
    applyShadows(on);
}

void OgreView::applyShadows(bool on) {
    if (on == mShadows) return;
    mShadows = on;
    rebuildWorkspaceDef();
}

// ONE VIEW'S FURNITURE (ChainDesc::helpers). A full workspace rebuild and not a
// live pass-definition write, deliberately: the mask is read from the
// DEFINITION at execute time, but a definition is shared by every workspace
// built from it and the rebuild path is the one seam that keeps mChainDesc, the
// handles and the adaptation history consistent. Hosts set it once, at view
// creation, so the rebuild is free.
void OgreView::setHelpersVisible(bool on) {
    if (postedAsField([&](FrameInputView &p) { p.helpersVisible = on; })) return;   // the host's: a field (U3 4a)
    if (on == mHelpersVisible) return;
    mHelpersVisible = on;
    rebuildWorkspaceDef();
}

void OgreView::setVrHelpersVisible(bool on) {
    if (postedAsField([&](FrameInputView &p) { p.vrHelpersVisible = on; })) return;   // the host's: a field (U3 4a)
    if (on == mVrHelpersVisible) return;
    mVrHelpersVisible = on;
    rebuildWorkspaceDef();
}

// THE HIDDEN-AREA MESH'S CHANNEL, PER VIEW (kVrMaskBit, lane HAM-1). Graph
// shape exactly like the two above, and the VR session is its only caller: it
// opens the channel ONCE, when it creates its view and before the scene, so
// this rebuild never happens on a live workspace. (Not when the MASK is built,
// which is inside a frame — see the note at that call site.)
void OgreView::setHiddenAreaMask(bool on) {
    if (on == mHiddenAreaMask) return;
    mHiddenAreaMask = on;
    rebuildWorkspaceDef();
}

void OgreView::setLodHysteresisOffscreen(bool on) {
    if (postedAsField([&](FrameInputView &p) { p.lodHysteresisOffscreen = on; })) return;   // the host's: a field (U3 4a)
    if (on == mLodHysteresisOffscreen) return;
    mLodHysteresisOffscreen = on;
    // The band is written onto the pass definitions (applyLodHysteresis), so
    // this is graph shape exactly like the two flags above.
    rebuildWorkspaceDef();
}

void OgreView::setOffscreenContract(OffscreenContract c) {
    // A STAND-IN IS BORN ONE (TEST-STREAMLINE-1 3a item 2b): every presented-vs-offscreen branch reads the identity it was
    // created with (View::presentsAsWindow), so no later call makes a view one or unmakes it - refused, named.
    if ((c == OffscreenContract::PresentedStandIn) != mIdentityStandIn) {
        mError = "View '" + name() + "': setOffscreenContract cannot " +
                 (mIdentityStandIn ? "end a presented stand-in" : "make a view a presented stand-in") +
                 " (it is declared at creation, Engine::createOffscreenView)";
        return;
    }
    if (postedAsField([&](FrameInputView &p) { p.offscreenContract = c; })) return;   // the host's: a field (U3 4a)
    // No graph shape follows it (ROUTE-ROWS-1 stage 0: the GI route reads no contract); the meter reads it each frame.
    mOffscreenContract = c;
}

// THE HOST'S SETTER (ENGINE-UPGRADE-U3 stage 2): what it pushed is kept on its side of the boundary
// (View::pushed*), then applied; the engine's own callers (the drain, the VR session's views) apply directly.
void OgreView::setBackground(const Colour &c) {
    if (postedAsField([&](FrameInputView &p) { p.background = c; })) return;   // the host's: a field (U3 4a)
    applyBackground(c);
}

void OgreView::applyBackground(const Colour &c) {
    const bool same = std::abs(c.r - mBackground.r) < 1e-4f && std::abs(c.g - mBackground.g) < 1e-4f &&
                      std::abs(c.b - mBackground.b) < 1e-4f && std::abs(c.a - mBackground.a) < 1e-4f;
    if (same) return;
    mBackground = c;
    rebuildWorkspaceDef();
}

void OgreView::rebuildWorkspaceDef() {
    JAH_TRY {
        const bool hadWorkspace = detachWorkspace();
        rebuildDetachedWorkspaceDef();
        if (hadWorkspace) attachWorkspace();
    } JAH_CATCH(mError, );
}

void OgreView::rebuildDetachedWorkspaceDef() {
    Ogre::CompositorManager2 *cm = mRoot->getCompositorManager2();
    chain::destroy(cm, mWorkspaceDef, mNodeDefs);
    chain::build(cm, mWorkspaceDef, chainDesc(), mNodeDefs, mChainHandles);
    mChainRayReflect = chainDesc().rayReflect;
    mChainPrepass = chainDesc().prepass();
    mChainHitDecode = chainDesc().hitDecode;
    mChainAtomDraw = chainDesc().atomDraw;
    mChainAtomOcclusion = chainDesc().atomOcclusion;
    mChainSsao = chainDesc().ssao;
    mChainProbeGather = chainDesc().probeGather;
    mChainPhotonTerm = chainDesc().photonTerm;
    mChainHitListRows = chainDesc().hitListRows;
    mChainRenderScale = chainDesc().renderScale;
}

bool OgreView::dropWorkspaceForShadowRebuild() {
    if (!mShadows || !mWorkspace) return false;
    return detachWorkspace();
}

void OgreView::recreateWorkspaceAfterShadowRebuild() {
    attachWorkspace();
}

// The LIVE shadow node this view's workspace instantiated. `findShadowNode`
// does not create one (unlike findOrCreateShadowNode), so a view whose chain
// carries no shadow node — shadows off, or a chain phase that never names it —
// answers null instead of allocating an atlas.
Ogre::CompositorShadowNode *OgreView::shadowNodeInstance() const {
    if (!mWorkspace || !mShadows) return nullptr;
    return mWorkspace->findShadowNode(Ogre::IdString(kShadowNodeName));
}

bool OgreView::isEnabled() const { return drawing(); }

// THE VIEW'S ROW OF THE ENGINE'S SNAPSHOT (ENGINE-UPGRADE-U3 stage 2b): what the last closed frame drew for it.
ViewFrames OgreView::published() const {
    if (!mEngine) return ViewFrames();
    const ViewFrames *row = mEngine->published().view(mIdentityId);
    return row ? *row : ViewFrames();
}   // what draws (the host's wish and the session's cover)

void OgreView::publishChain(ViewFrames &f) {
    const unsigned gen = workspaceGeneration(), w = width(), h = height();
    if (mPublishedKeyWs != mWorkspace || mPublishedKeyGen != gen || mPublishedKeyW != w || mPublishedKeyH != h) {
        mPublishedKeyWs = mWorkspace; mPublishedKeyGen = gen; mPublishedKeyW = w; mPublishedKeyH = h;
        mPublishedTargets.clear();
        mPublishedRenderW = w; mPublishedRenderH = h;   // (a chain with no scene target draws the 3D frame on the target)
        const Ogre::IdString sceneNode(chain::sceneNodeDefName(mWorkspaceDef));
        const std::vector<const char *> &names = chain::pictureTargetNames();
        for (Ogre::CompositorNode *n : mWorkspace ? mWorkspace->getNodeSequence() : Ogre::CompositorNodeVec()) {
            if (!n || n->getName() != sceneNode) continue;
            for (const auto &td : n->getDefinition()->getLocalTextureDefinitions()) {
                if (td.width != 0u || td.height != 0u) continue;   // fixed size: no picture
                Ogre::TextureGpu *t = n->getDefinedTexture(td.getName());
                if (!t) continue;
                ViewFrames::ChainTarget c;
                c.name = td.getName().getFriendlyText();
                for (const char *k : names)
                    if (td.getName() == Ogre::IdString(k)) { c.name = k; break; }
                c.width = t->getWidth();
                c.height = t->getHeight();
                c.layers = t->getNumSlices();
                if (c.name == names.front()) { mPublishedRenderW = c.width * c.layers; mPublishedRenderH = c.height; }
                mPublishedTargets.push_back(std::move(c));
            }
            break;
        }
    }
    f.renderWidth = mPublishedRenderW;
    f.renderHeight = mPublishedRenderH;
    f.targets = mPublishedTargets;
}

// The ACHIEVED size, exactly like sampleCount() reports the achieved sample
// count: what the render target really is, not what the host asked for. For an
// on-screen view those differ constantly — the swapchain follows the native
// window (and on X11 the surface's currentExtent wins outright, fork 1a64cd1d8
// (was 0008)), a request made this frame is applied at the next applyPendingResize,
// and a window manager may never grant the size at all. Reporting the request
// made the selftest's resize assertion tautological (deep audit area 7 F3):
// it compared the values we had just pushed with themselves.
unsigned OgreView::width() const {
    Ogre::TextureGpu *t = target();
    // A LAYERED (stereo) target reports its eye PAIR laid side by side — the
    // layout readPixels returns and the size the view was created at.
    return t ? t->getWidth() * t->getNumSlices() : mWidth;
}
unsigned OgreView::height() const {
    Ogre::TextureGpu *t = target();
    return t ? t->getHeight() : mHeight;
}
unsigned OgreView::renderWidth() const {
    Ogre::TextureGpu *t = target();
    return t ? chain::internalExtent(t->getWidth(), mChainRenderScale) * t->getNumSlices() : mWidth;
}
unsigned OgreView::renderHeight() const {
    Ogre::TextureGpu *t = target();
    return t ? chain::internalExtent(t->getHeight(), mChainRenderScale) : mHeight;
}

void OgreView::resize(unsigned w, unsigned h) {
    if (!w || !h) return;
    if (postedAsField([&](FrameInputView &p) { p.size = std::make_pair(w, h); })) return;   // the host's: a field (U3 4a)
    JAH_TRY {
        if (mWindow) {
            // Record the request ONLY. mWidth/mHeight are the last size actually
            // applied to the window; eagerly assigning them here made
            // applyPendingResize's "nothing changed" guard true for every pure
            // size change, so the on-screen resize path was dead code and
            // resizes only ever happened through Ogre's OUT_OF_DATE swapchain
            // self-heal (deep audit area 7 F1 — whose non-convergent case is
            // the "viewport stops presenting after a dock-open resize" defect).
            mPendingW = w; mPendingH = h;
        } else {
            const unsigned hzbBefore = mPostFx.hzb ? hzbLevelsFor(renderWidth(), renderHeight()) : 0u;
            rebuildRtt(w, h);   // an RTT cannot be resized in place
            mWidth = w; mHeight = h;
            // THE HZB'S LEVEL COUNT IS GRAPH SHAPE (ChainDesc::hzbLevels): the
            // compositor resizes a factor-sized texture without rebuilding the
            // node, so a size change that changes the mip count would leave
            // compute passes addressing levels that no longer exist.
            if (mPostFx.hzb && hzbLevelsFor(renderWidth(), renderHeight()) != hzbBefore)
                rebuildWorkspaceDef();
        }
    } JAH_CATCH(mError, );
}

void OgreView::stallDevice() {
    // A FULL device stall through the public VaoManager contract:
    // waitForSpecificFrameToFinish(getFrameCount()) is documented (OgreVaoManager.h)
    // as "will perform a full stall", and the Vulkan backend implements it as
    // VulkanDevice::stall() — flush bindings, submit the open command buffer,
    // vkDeviceWaitIdle, _notifyDeviceStalled. Backend-neutral: every VaoManager
    // implements it, so this stays correct if the render system is ever not Vulkan.
    JAH_TRY {
        Ogre::VaoManager *vao = mRoot->getRenderSystem()->getVaoManager();
        if (vao) vao->waitForSpecificFrameToFinish(vao->getFrameCount());
    } JAH_CATCH(mError, );
}

void OgreView::rebuildRtt(unsigned w, unsigned h) {
    // Rebuild the RTT (at mRequestedSamples) and re-add the workspace.
    const bool hadWorkspace = detachWorkspace();
    Ogre::TextureGpuManager *tm = mRoot->getRenderSystem()->getTextureGpuManager();
    tm->destroyTexture(mTexture);
    mTexture = createRtt(mRoot, processUniqueName("rtt"), w, h, mRequestedSamples,
                         mStereo ? 2u : 1u, mTargetFormat);
    // A NEW SAMPLE COUNT CAN MOVE THE SHAPE (ChainDesc::atomDraw: the passthrough
    // shape carries the id pass at 1x only), and the old definition's passes would
    // throw building their render pass against the new target — re-derived before
    // the attach, never a frame later.
    if (hadWorkspace && sceneShapeMoved()) rebuildDetachedWorkspaceDef();
    if (hadWorkspace) attachWorkspace();
}

unsigned OgreView::sanitizeSamples(unsigned samples) {
    if (samples < 1)  samples = 1;
    if (samples > 16) samples = 16;
    while (samples & (samples - 1)) samples &= samples - 1;   // round DOWN to a power of two
    return samples;
}

void OgreView::setSampleCount(unsigned samples) {
    if (postedAsField([&](FrameInputView &p) { p.sampleCount = samples; })) return;   // the host's: a field (U3 4a)
    samples = sanitizeSamples(samples);
    if (samples == mRequestedSamples) return;   // hosts may push per frame; same value is free
    mRequestedSamples = samples;
    JAH_TRY {
        if (mWindow) {
            // Vulkan has no runtime setFsaa: structurally a resize — the window is
            // recreated (with the FSAA misc param) at frame time, coalesced with
            // any size change already pending.
            mPendingSamples = samples;
            if (!mPendingW || !mPendingH) { mPendingW = mWidth; mPendingH = mHeight; }
        } else {
            rebuildRtt(mWidth, mHeight);
        }
    } JAH_CATCH(mError, );
}

unsigned OgreView::sampleCount() const {
    // The ACHIEVED count: drivers clamp (Vulkan halves unsupported requests), and
    // the validated description lands on the target at window creation /
    // Resident transition. Before a target exists, report the request.
    Ogre::TextureGpu *t = target();
    if (!t) return mRequestedSamples;
    const unsigned achieved = t->getSampleDescription().getColourSamples();
    return achieved ? achieved : 1u;
}

bool OgreView::readPixels(Image &out) {
    // A READBACK IS A REQUEST (U3 stage 4a, decision 39 d): the host's call is answered on the engine's side.
    if (hostPosts()) { bool r{}; mEngine->request([&](Engine &) { r = readPixels(out); }, nullptr); return r; }
    if (!mTexture) { mError = "readPixels: View '" + mIdentityName + "' is on-screen"; return false; }
    JAH_TRY {
        Ogre::TextureGpuManager *tm = mRoot->getRenderSystem()->getTextureGpuManager();
        // A LAYERED (stereo) target is read as its eye PAIR side by side: layer
        // k lands at x = k * w (the layout `width()` reports).
        const Ogre::uint32 w = mTexture->getWidth(), h = mTexture->getHeight();
        const Ogre::uint32 layers = mTexture->getNumSlices();
        Ogre::AsyncTextureTicket *t = tm->createAsyncTextureTicket(
            w, h, layers, mTexture->getTextureType(), mTexture->getPixelFormat());
        t->download(mTexture, 0, true);
        const Ogre::uint32 W = w * layers;
        out.width = W; out.height = h;
        out.rgba.resize(static_cast<size_t>(W) * h * 4u);
        for (Ogre::uint32 k = 0; k < layers; ++k) {
            const Ogre::TextureBox box = t->map(k);
            for (Ogre::uint32 y = 0; y < h; ++y) {
                Ogre::uint8 *o = &out.rgba[(static_cast<size_t>(y) * W + size_t(k) * w) * 4u];
                std::memcpy(o, box.at(0, y, 0), w * 4u);
                // the presented frame is opaque (mapTicket's rule): the composite's alpha never reaches a picture
                for (Ogre::uint32 x = 0; x < w; ++x) o[x * 4u + 3u] = 255u;
            }
            t->unmap();
        }
        tm->destroyAsyncTextureTicket(t);
        // RGBA IN EVERY FORMAT (Engine::createOffscreenView's `format`): a BGRA target's bytes are swapped back.
        const Ogre::PixelFormatGpu pf = mTexture->getPixelFormat();
        if (pf == Ogre::PFG_BGRA8_UNORM || pf == Ogre::PFG_BGRA8_UNORM_SRGB)
            for (size_t i = 0; i + 3u < out.rgba.size(); i += 4u) std::swap(out.rgba[i], out.rgba[i + 2u]);
        return true;
    } JAH_CATCH(mError, false);
}

bool OgreView::readPixelsHdr(ImageF &out) {
    // A READBACK IS A REQUEST (U3 stage 4a, decision 39 d): the host's call is answered on the engine's side.
    if (hostPosts()) { bool r{}; mEngine->request([&](Engine &) { r = readPixelsHdr(out); }, nullptr); return r; }
    if (!mTexture) { mError = "readPixelsHdr: View '" + mIdentityName + "' is on-screen"; return false; }
    if (!mChainHandles.radianceTexture || !mWorkspace) {
        mError = "readPixelsHdr: View '" + mIdentityName +
                 "' keeps no float scene result (PostFxDesc::hdrReadback is off, or no frame has "
                 "built the workspace yet)";
        return false;
    }
    return readChainTexture(mChainHandles.radianceTexture, out, "readPixelsHdr");
}

bool OgreView::referenceCamera(ReferenceCamera &out) {
    // A READ IS A REQUEST (U3 stage 4a, decision 39 d): the host's call is answered on the engine's side.
    if (hostPosts()) { bool r{}; mEngine->request([&](Engine &) { r = referenceCamera(out); }, nullptr); return r; }
    if (!mCamera) { mError = "referenceCamera: View '" + mIdentityName + "' has no camera"; return false; }
    if (mStereo) {
        mError = "referenceCamera: View '" + mIdentityName + "' is stereo (its eyes are S0 (e)'s read)";
        return false;
    }
    if (mCamera->getProjectionType() != Ogre::PT_PERSPECTIVE) {
        mError = "referenceCamera: View '" + mIdentityName + "' is orthographic (a pinhole has one origin)";
        return false;
    }
    // THE PINHOLE FROM THE PROJECTION (the frustum, its offset - a lens shift, an off-centre letterbox - and the aspect
    // the view drew at): ndcX = (P00 x + P02 z) / -z in eye space, so the eye ray through ndc (nx, ny) is
    // ((nx + P02) / P00, (ny + P12) / P11, -1) - x = right / P00, y = up / P11, z = forward + right P02 / P00 +
    // up P12 / P11 in world space (row 0 the top: ndcY +1)
    const Ogre::Matrix4 P = mCamera->getProjectionMatrix();
    const Ogre::Quaternion q = mCamera->getDerivedOrientation();
    const Ogre::Vector3 o = mCamera->getDerivedPosition();
    const Ogre::Vector3 right = q * Ogre::Vector3::UNIT_X, up = q * Ogre::Vector3::UNIT_Y,
                        forward = q * Ogre::Vector3::NEGATIVE_UNIT_Z;
    const Ogre::Vector3 x = right / P[0][0], y = up / P[1][1];
    const Ogre::Vector3 z = forward + right * (P[0][2] / P[0][0]) + up * (P[1][2] / P[1][1]);
    for (int k = 0; k < 3; ++k) {
        out.origin[k] = o[size_t(k)];
        out.x[k] = x[size_t(k)];
        out.y[k] = y[size_t(k)];
        out.z[k] = z[size_t(k)];
    }
    return true;
}

bool OgreView::readReflectionHdr(ImageF &out) {
    // A READBACK IS A REQUEST (U3 stage 4a, decision 39 d): the host's call is answered on the engine's side.
    if (hostPosts()) { bool r{}; mEngine->request([&](Engine &) { r = readReflectionHdr(out); }, nullptr); return r; }
    if (!mTexture) { mError = "readReflectionHdr: View '" + mIdentityName + "' is on-screen"; return false; }
    if (!mWorkspace) { mError = "readReflectionHdr: View '" + mIdentityName + "' has no workspace"; return false; }
    return readChainTexture(chain::reflectionTextureName(), out, "readReflectionHdr");
}

bool OgreView::readChainTexture(const char *textureName, ImageF &out, const char *who) {
    JAH_TRY {
        // A LOCAL texture of the chain's scene node: the node that defines it
        // answers, every other node throws, so ask the one the view built (the
        // exposure history is found the same way).
        Ogre::TextureGpu *src = nullptr;
        const Ogre::IdString name(textureName);
        const Ogre::IdString sceneNode(chain::sceneNodeDefName(mWorkspaceDef));
        for (Ogre::CompositorNode *n : mWorkspace->getNodeSequence()) {
            if (n && n->getName() == sceneNode) {
                // getDefinedTexture THROWS on a name the node does not declare
                // (a chain with no SSR stage has no reflection texture), so ask
                // the definition's name map first.
                const auto &names = n->getDefinition()->getNameToChannelMap();
                if (names.find(name) != names.end()) src = n->getDefinedTexture(name);
                break;
            }
        }
        if (!src) {
            mError = std::string(who) + ": the chain of View '" + mIdentityName + "' defines no '" +
                     textureName + "'";
            return false;
        }
        const Ogre::PixelFormatGpu fmt = src->getPixelFormat();
        Ogre::TextureGpuManager *tm = mRoot->getRenderSystem()->getTextureGpuManager();
        // A LAYERED texture (a stereo chain's) is read as its layers side by side.
        const Ogre::uint32 w = src->getWidth(), h = src->getHeight();
        const Ogre::uint32 layers = src->getNumSlices();
        // Owned for the same reason measuredExposureScale's ticket is: download
        // and map can both throw, and a ticket is not a SharedPtr.
        struct TicketScope {
            Ogre::TextureGpuManager *tm = nullptr;
            Ogre::AsyncTextureTicket *ticket = nullptr;
            bool mapped = false;
            ~TicketScope() {
                if (!ticket) return;
                if (mapped) ticket->unmap();
                tm->destroyAsyncTextureTicket(ticket);
            }
        } held{ tm, tm->createAsyncTextureTicket(w, h, layers, src->getTextureType(), fmt) };
        held.ticket->download(src, 0, true);
        const Ogre::uint32 W = w * layers;
        out.width = W; out.height = h;
        out.rgba.resize(static_cast<size_t>(W) * h * 4u);
        for (Ogre::uint32 k = 0; k < layers; ++k) {
            const Ogre::TextureBox box = held.ticket->map(k);
            held.mapped = true;
            // getColourAt decodes whatever the format is (RGBA16F for both readers)
            // into float, exactly.
            for (Ogre::uint32 y = 0; y < h; ++y) {
                for (Ogre::uint32 x = 0; x < w; ++x) {
                    const Ogre::ColourValue c = box.getColourAt(x, y, 0, fmt);
                    float *o = &out.rgba[(static_cast<size_t>(y) * W + size_t(k) * w + x) * 4u];
                    o[0] = c.r; o[1] = c.g; o[2] = c.b; o[3] = c.a;
                }
            }
            held.ticket->unmap();
            held.mapped = false;
        }
        return true;
    } JAH_CATCH(mError, false);
}

void OgreView::syncLodTolerance() {
    if (!mScene) return;
    const Ogre::Real factor = Ogre::Real(1) / Ogre::Real(mScene->pixelTolerance());
    for (Ogre::Camera *cam : { mCamera, mPipCamera })
        if (cam && cam->getLodBias() != factor) cam->setLodBias(factor);
}

void OgreView::applyPendingResize() {
    // See the offscreen branch of resize(): the pyramid's level count is part of
    // the graph, so a size change that moves it rebuilds the chain — the view's own
    // (PostFxDesc::hzb); the id pass's occlusion builds whatever levels the texture has
    // and is no graph change.
    const unsigned hzbBefore = mPostFx.hzb ? hzbLevelsFor(renderWidth(), renderHeight()) : 0u;
    applyPendingResizeImpl();
    if (mPostFx.hzb && hzbLevelsFor(renderWidth(), renderHeight()) != hzbBefore)
        rebuildWorkspaceDef();
}

void OgreView::applyPendingResizeImpl() {
    if (!mWindow || !mPendingW || !mPendingH) return;
    const unsigned w = mPendingW, h = mPendingH;
    const bool sampleChange = mPendingSamples != 0;
    mPendingW = mPendingH = mPendingSamples = 0;
    if (!mCreateWindow) {
        // No recreate hook (macOS): the window backend owns its surface and
        // resizes it in place — requestResolution re-syncs the layer and rebuilds
        // the swapchain (colour AND depth), setFsaa rebuilds it with new samples.
        // Sizes are VIEW POINTS on both sides of this call; the window converts.
        JAH_TRY {
            if (sampleChange) {
                // The workspace is dropped around a sample change: its render pass
                // targets the window's texture, which changes sample count.
                const bool hadWorkspace = detachWorkspace();
                mWindow->setFsaa(std::to_string(mRequestedSamples));
                if (hadWorkspace) attachWorkspace();
            }
            mWindow->requestResolution(w, h);
            // resize() no longer assigns these (it must not — see there), so the
            // in-place backend records the applied request here. POINTS on this
            // path deliberately: requestResolution takes points and the window
            // converts, so getWidth() (pixels) is a different unit on Retina.
            mWidth = w; mHeight = h;
        } JAH_CATCH(mError, );
        return;
    }
    // ---- SIZE ONLY: no recreate. --------------------------------------------
    // Ogre's own Window::windowMovedOrResized() is documented for exactly this
    // ("you don't need to call this unless you created the window externally" —
    // OgreWindow.h) and the XCB implementation does the whole job properly:
    // xcb_get_geometry for the REAL current size of the host's window,
    // mDevice->stallIgnoringDeviceLost(), destroySwapchain (which transitions
    // colour AND depth to OnStorage — the stale-depth-buffer fault the recreate
    // existed to avoid), setFinalResolution, createSwapchain. fork 1a64cd1d8 (was 0008)
    // then makes the new swapchain honour the surface's currentExtent, so the
    // extent lands right even if the geometry moved again in between.
    //
    // It had ZERO call sites in this tree, which is why the recreate below was
    // the only path — and, with resize() eagerly updating mWidth/mHeight, an
    // unreachable one (area 7 F1).
    if (!sampleChange) {
        JAH_TRY {
            const unsigned curW = mWindow->getWidth(), curH = mWindow->getHeight();
            if (w == curW && h == curH) { mWidth = w; mHeight = h; return; }
            mWindow->windowMovedOrResized();
            // The window read its own geometry: believe IT, not the request.
            mWidth = mWindow->getWidth(); mHeight = mWindow->getHeight();
        } JAH_CATCH(mError, );
        return;
    }
    // ---- MSAA CHANGE: the one case that still recreates the window. ---------
    // Vulkan/XCB has no setFsaa (only the Metal window implements it, fork 1a81f866a+d014b064f+1bccc3f93
    // (was 0007)), so the sample count can only change by building a new window with
    // a different FSAA misc param on the same native handle.
    //
    // STALL FIRST. destroyRenderWindow tears down the swapchain and calls
    // VulkanVaoManager::notifySemaphoreUnused on its acquire semaphore, which
    // is a bare vkDestroySemaphore — and every on-screen window sits in
    // SwapchainAcquired at a frame boundary (VulkanQueue::commitAndNextCommand
    // Buffer re-acquires immediately after each present), with frames still in
    // flight behind it. Destroying those with live GPU work is the credible
    // mechanism behind the VUID-vkAcquireNextImageKHR validation flake. Ogre's
    // own equivalent (windowMovedOrResized, above) stalls before it rebuilds;
    // this path did not.
    JAH_TRY {
        const bool hadWorkspace = detachWorkspace();
        stallDevice();
        mRoot->getRenderSystem()->destroyRenderWindow(mWindow);
        mWindow = nullptr;
        mWindow = mCreateWindow(w, h, mRequestedSamples);
        mWidth = mWindow ? mWindow->getWidth() : w;
        mHeight = mWindow ? mWindow->getHeight() : h;
        if (hadWorkspace) attachWorkspace();
    } JAH_CATCH(mError, );
}

// THE VIEW CAMERA'S WORLD POSITION, THIS TICK (GI-SOCKET-CAM-1). The camera's
// own getPosition() is LOCAL to the node it hangs from: a camera socketed to a
// node (setCameraNode — the Player's avatar camera) carries an identity local
// pose and would report the origin forever. getDerivedPosition() folds in the
// parent, but from the parent's CACHED derived transform, which the scene
// manager refreshes only inside the render — one tick behind a node moved this
// tick. So the parent chain is brought up to date first (the same
// _getDerived*Updated form the scene's other pre-render world reads use).
// A camera under the root (the editor's, the VR session's — whose head pose is
// written as the camera's own pose) reads exactly its own position, as before.
static Ogre::Vector3 cameraWorldPosition(Ogre::Camera *cam) {
    if (Ogre::Node *parent = cam->getParentNode()) parent->_getDerivedPositionUpdated();
    return cam->getDerivedPosition();
}

void OgreView::updateParticles() {
    if (drawing() && mScene && mCamera)
        mScene->sceneManager()->getParticleSystemManager2()->setCameraPosition(cameraWorldPosition(mCamera));
}

void OgreView::noteGiCamera() {
    if (drawing() && mScene && mCamera) {
        // STILL = the same derived pose as the last note, bit for bit (the gather's own rest test reads the
        // basis the same way); a tracked head is never still.
        const Ogre::Vector3 pos = cameraWorldPosition(mCamera);
        const Ogre::Quaternion rot = mCamera->getDerivedOrientation();
        const bool still = mGiNoteKnown && !mStereo && pos == mGiNotePos && rot == mGiNoteRot;
        mGiNotePos = pos;
        mGiNoteRot = rot;
        mGiNoteKnown = true;
        // ...AND EACH EYE (PHOTON-7 stage 5, 5-2: the cards' demand reads displacement per eye): a stereo view's two from
        // the rig (their own frusta), else the camera - each with one pixel's angle of its projection and its frustum's
        // extents (PHOTON-7 stage 10-3, F2: a resize moves what the rays can hit).
        GiEyePose eyes[2];
        unsigned eyeCount = 0u;
        const float rows = float(std::max(1u, renderHeight()));   // (a pixel of the 3D frame: the internal size)
        if (const StereoEyeBasis *se = mStereo ? stereoEyes() : nullptr) {
            for (unsigned k = 0; k < 2u; ++k) {
                eyes[k].position = se[k].position;
                eyes[k].orientation = se[k].orientation;
                eyes[k].pixelAngle = (std::atan(se[k].tanTop) - std::atan(se[k].tanBottom)) / rows;
                eyes[k].left = se[k].tanLeft;
                eyes[k].right = se[k].tanRight;
                eyes[k].top = se[k].tanTop;
                eyes[k].bottom = se[k].tanBottom;
                eyes[k].view = mIdentityId;
            }
            eyeCount = 2u;
        } else {
            eyes[0].position = pos;
            eyes[0].orientation = rot;
            eyes[0].pixelAngle = mCamera->getFOVy().valueRadians() / rows;
            // (its frustum, the camera's own extents after this frame's resize: applyPendingResize runs first)
            Ogre::Real l = 0, r = 0, t = 0, b = 0;
            mCamera->getFrustumExtents(l, r, t, b, Ogre::FET_TAN_HALF_ANGLES);
            eyes[0].left = float(l);
            eyes[0].right = float(r);
            eyes[0].top = float(t);
            eyes[0].bottom = float(b);
            eyes[0].orthographic = mCamera->getProjectionType() == Ogre::PT_ORTHOGRAPHIC;
            eyes[0].view = mIdentityId;
            eyeCount = 1u;
        }
        mScene->noteGiCamera(pos, mStereo, still, eyes, eyeCount);
    }
}

void OgreView::updateGi() {
    if (drawing() && mScene && mCamera) {
        // After updateSceneGraph (U4 decision 8: the GI step runs in `engine.plan`) the camera's node holds this
        // frame's derived transform: the cached read — the recompute would overwrite the SoA-derived value with its
        // scalar one, a socketed camera's parent chain included (decision 13.2).
        mScene->updateGiTracking(mCamera->getDerivedPosition(), mStereo);
        // The Forward+ depth-slice range follows the same camera, from the same
        // once-a-frame hook (LIGHTING_FIX fix 8). The scene does the rate
        // limiting and the hysteresis; this is only where the camera is known.
        mScene->updateForwardPlusRanges(mCamera);
    }
}

// THE VIEW'S COMPILE MODE (ASYNC-SHADERS-1). The flag lives on the WORKSPACE (the fork's
// CompositorWorkspace::setAsyncShaderCompile), which pushes it onto its SceneManager's
// RenderQueue for exactly the length of its own update: the view's passes, its shadow
// node and its PiP inset draw a placeholder for a permutation the background compiler is
// still building; a capture, a probe or anything else with a workspace of its own stays
// blocking because ITS workspace never asked. The planar mirrors are re-rendered every
// frame and take the view's mode from their listener (OgrePlanar.cpp).
// EVERY FRAME IS PRESENTED (BUGS-7): a frame draws what exists — a waiting object
// its placeholder, a draw with none yet (unlit) nothing for the frames its permutation takes,
// a deferred compute its previous result — and what is pending fills in over the frames after.
// (The held frame that kept "the last complete picture" instead is deleted: on a first open the
// last complete picture was the empty view's background, held 18-36 s over Bistro's load.)
void OgreView::setAsyncShaders(bool on) {
    if (postedAsField([&](FrameInputView &p) { p.asyncShaders = on; })) return;   // the host's: a field (U3 4a)
    // THE MODE'S EDGES ARE IN THE LOG: a compile that happened while a view compiled in the
    // background is a defect, and the log is where a failing row finds which side it was on.
    if (on != mAsyncShaders)
        Ogre::LogManager::getSingleton().logMessage("Jahshaka view '" + mIdentityName + "': shaders compile " +
                                                    (on ? "in the background" : "blocking (in the frame)"));
    if (on != mAsyncShaders) detail::noteAsyncView(on);
    mAsyncShaders = on;
    if (mScene) mScene->setAsyncShaders(on);   // its captures follow (SurfaceCache)
    if (mWorkspace) mWorkspace->setAsyncShaderCompile(on);
    if (mPipWorkspace) mPipWorkspace->setAsyncShaderCompile(on);
    if (mBlankWorkspace) mBlankWorkspace->setAsyncShaderCompile(on);
}

bool OgreView::asyncShaders() const { return mAsyncShaders; }

void OgreView::destroy() {
    // NO CLEAR-ONLY CHAIN ON THE WAY OUT (`takeBlank`): building one here — and
    // with it, in a process that never lost a scene, the engine's blank
    // SceneManager, from inside ~OgreEngine — only to destroy it on the next
    // line is work nobody can see. Whatever this view already had comes down.
    detachScene(false);
    destroyBlankChain();
    // The capture's ticket is the device's (detachScene released it); its listener
    // goes with the rest.
    if (mCaptureListener) {
        removeWorkspaceListener(mCaptureListener.get());
        mCaptureListener.reset();
    }
    // The recorder's readback (VIDEO-REC-1): its tickets and NV12 target are the
    // device's, waited out and freed here, before the target they read goes.
    if (mVideoReadback) {
        removeWorkspaceListener(mVideoReadback.get());
        mVideoReadback.reset();
    }
    // The id pass's list: device buffers, gone before the device (ATOM S3-DRAW).
    if (mAtomListener) {
        removeWorkspaceListener(mAtomListener.get());
        mAtomListener.reset();
    }
    mAtomCull.destroy();
    mAtomCullLate.destroy();
    mAtomCullCapture.destroy();
    mAtomStatsRing.reset();   // the lists' stats ring retires with them (OgreAtomIdPass.cpp)
    mAtomDensity.reset();     // ...and its density count and cut probe (OgreAtomDensity.cpp)
    JAH_TRY {
        chain::destroy(mRoot->getCompositorManager2(), mWorkspaceDef, mNodeDefs);
        // Same reason as the MSAA recreate: destroying a render window destroys
        // its swapchain and acquire semaphore outright, and this runs at
        // runtime too — Engine::destroyView, and the host rebuilding a view on
        // a new native window (EngineViewWidget::recreateViewForNewWindow) —
        // not only at teardown, so there can be frames in flight.
        if (mWindow) stallDevice();
        if (mWindow)  { mRoot->getRenderSystem()->destroyRenderWindow(mWindow); mWindow = nullptr; }
        if (mTexture) { mRoot->getRenderSystem()->getTextureGpuManager()->destroyTexture(mTexture); mTexture = nullptr; }
    } JAH_CATCH(mError, );
}

Ogre::TextureGpu *OgreView::createRtt(Ogre::Root *root, const std::string &name,
                                      unsigned w, unsigned h, unsigned samples, unsigned layers,
                                      Ogre::PixelFormatGpu format) {
    Ogre::TextureGpuManager *tm = root->getRenderSystem()->getTextureGpuManager();
    const bool layered = layers > 1u;
    Ogre::TextureGpu *rtt = tm->createTexture(
        name, Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::RenderToTexture,
        layered ? Ogre::TextureTypes::Type2DArray : Ogre::TextureTypes::Type2D);
    if (layered) rtt->setResolution(w / layers, h, layers);
    else         rtt->setResolution(w, h);
    rtt->setPixelFormat(format);
    // MSAA (implicit resolve — no MsaaExplicitResolve flag, so readPixels sees
    // the resolved image). MUST precede the Resident transition: Ogre asserts
    // OnStorage in setSampleDescription, and the transition validates/clamps
    // the request into getSampleDescription() (the achieved count).
    if (samples > 1)
        rtt->setSampleDescription(Ogre::SampleDescription(static_cast<Ogre::uint8>(samples)));
    rtt->scheduleTransitionTo(Ogre::GpuResidency::Resident);
    return rtt;
}

Ogre::TextureGpu *OgreView::target() const { return mWindow ? mWindow->getTexture() : mTexture; }

unsigned OgreView::targetSamples() const {
    // The REQUESTED count as well as the achieved one: a target built this frame
    // reports its achieved samples only once it is resident, and the chain is
    // described before that (a 1x answer there built an id pass for a 4x target).
    const Ogre::TextureGpu *t = target();
    unsigned n = std::max(mRequestedSamples, 1u);
    if (t) n = std::max({ n, unsigned(t->getSampleDescription().getColourSamples()),
                          unsigned(t->getRequestedSampleDescription().getColourSamples()) });
    return n;
}

Ogre::TextureGpu *OgreView::targetTexture() const { return target(); }

// ---------------------------------------------------------------------------
// THE PRESENTED FRAME'S CAPTURE (CLOSE-SHOT-2; View::requestFrameCapture).
//
// THE PRESENTED FRAME NEVER CHANGES BECAUSE OF A CAPTURE. Two shapes:
//
//   keepHelpers — the frame exactly as shown: the window's own image, read back
//   by Ogre-Next's route (OgreWindow.h, setManualSwapRelease's note): the window is
//   created able to download (Window::setWantsToDownload(true), TRANSFER_SRC on
//   the swapchain images, OgreEngine::createView) and read with an
//   AsyncTextureTicket before swapBuffers — here, at the end of the view's
//   workspace.
//
//   clean (the tile) — the helpers live INSIDE the scene passes (the grid at RQ 13
//   and the depth-tested outline shells at RQ 10 are drawn in the opaque pass,
//   before the post chain and the tonemap; only the gizmo, wires and icons are in
//   the post-tonemap overlay pass), so there is no copy point in the presented
//   chain that has the picture without them. The view's chain is therefore
//   instanced a SECOND time for this one frame (mCaptureWorkspace), into a target
//   of the window's size and format, updated after the view's own workspace: the
//   same definition, camera, scene, listeners and settled GI, its scene passes
//   with both helper channels cleared from the viewport mask (Ogre's
//   passPreExecute hook — CompositorPassScene::execute fires it after
//   _setVisibilityMask, before the cull), the HUD and the viewing aids off in it.
// ---------------------------------------------------------------------------

namespace {
/// A local texture of the chain's scene node in `ws`, or null (readChainTexture's walk).
Ogre::TextureGpu *chainLocal(Ogre::CompositorWorkspace *ws, const std::string &workspaceDef,
                             const char *name) {
    if (!ws) return nullptr;
    const Ogre::IdString id(name);
    const Ogre::IdString sceneNode(chain::sceneNodeDefName(workspaceDef));
    for (Ogre::CompositorNode *n : ws->getNodeSequence()) {
        if (!n || n->getName() != sceneNode) continue;
        const auto &names = n->getDefinition()->getNameToChannelMap();
        return names.find(id) != names.end() ? n->getDefinedTexture(id) : nullptr;
    }
    return nullptr;
}
}   // namespace

void FrameCaptureListener::passPreExecute(Ogre::CompositorPass *pass) {
    if (!mView || !pass || pass->getType() != Ogre::PASS_SCENE) return;
    if (!pass->getParentNode() || !mView->isCaptureWorkspace(pass->getParentNode()->getWorkspace()))
        return;
    const auto *def = static_cast<const Ogre::CompositorPassSceneDef *>(pass->getDefinition());
    if (def && def->mShadowNodeRecalculation == Ogre::SHADOW_NODE_CASTER_PASS) return;
    // THE VIEW'S OWN SHADOW MAPS, OF THIS FRAME. The capture's definition carries no
    // shadow node (no second atlas, no lamp re-rendered): each scene pass draws with
    // the view's instance current — what Ogre's SHADOW_NODE_REUSE does inside one
    // workspace, across the two. CompositorPassScene::execute sets the current node
    // from its own (none) just before this hook and renders after it; the maps were
    // written by the view's workspace earlier in the frame and nothing writes them
    // between, so they are read exactly as the view's passes read them.
    if (!mView->captureShadowedPass(def)) return;
    Ogre::CompositorShadowNode *sn = mView->shadowNodeInstance();
    if (!sn || !sn->getEnabled()) return;
    Ogre::Camera *cam = static_cast<Ogre::CompositorPassScene *>(pass)->getCamera();
    if (Ogre::SceneManager *sm = cam ? cam->getSceneManager() : nullptr) sm->_setCurrentShadowNode(sn);
}

void FrameCaptureListener::workspacePosUpdate(Ogre::CompositorWorkspace *ws) {
    if (mView && mView->captureThisFrame()) mView->recordFrameCapture(ws);
}

bool OgreView::requestFrameCapture(bool keepHelpers, bool alsoPresented) {
    // A READBACK IS A REQUEST (U3 stage 4a, decision 39 d): the host's call is answered on the engine's side.
    if (hostPosts()) { bool r{}; mEngine->request([&](Engine &) { r = requestFrameCapture(keepHelpers, alsoPresented); }, nullptr); return r; }
    JAH_TRY {
        if (!target()) { mError = "requestFrameCapture: View '" + mIdentityName + "' has no target"; return false; }
        // A new request supersedes an unread one.
        releaseFrameCapture();
        mCaptureKeepHelpers = keepHelpers;
        mCaptureAlsoPresented = alsoPresented && !keepHelpers;
        mCaptureTries = 0u;
        mCaptureState = FrameCaptureState::Armed;
        if (!mCaptureListener) mCaptureListener.reset(new FrameCaptureListener(this));
        addWorkspaceListener(mCaptureListener.get());
        return true;
    } JAH_CATCH(mError, false);
}

void OgreView::excludeFromCapture(Ogre::CompositorWorkspaceListener *l) {
    if (!l) return;
    if (std::find(mCaptureExcluded.begin(), mCaptureExcluded.end(), l) == mCaptureExcluded.end())
        mCaptureExcluded.push_back(l);
    JAH_TRY { if (mCaptureWorkspace) mCaptureWorkspace->removeListener(l); } JAH_CATCH(mError, );
}

bool OgreView::capturesWith(const Ogre::CompositorWorkspaceListener *l) const {
    // THE PLANAR MIRRORS RIDE IT TOO, and must: Ogre's PlanarReflections state is a
    // frame's sequence (beginFrame clears it, the opaque pass's update sets it), and
    // a capture that skipped it saw the view's post-update state in its decode passes
    // — has_planar_reflections where the view's saw none — and compiled five HlmsAtom
    // permutations of its own (measured, OgrePlanarReflections.cpp:420-472). With the
    // listener the capture's passes see exactly the view's sequence; a scene with
    // mirrors re-renders them once more on the capturing frame (same camera, no
    // history in them).
    return l && std::find(mCaptureExcluded.begin(), mCaptureExcluded.end(), l) == mCaptureExcluded.end();
}

bool OgreView::ensureCaptureWorkspace() {
    Ogre::TextureGpu *t = target();
    if (!t || !mWorkspace || !mScene || !mCamera) return false;
    const unsigned layers = t->getNumSlices();
    const CaptureShape shape{ mWorkspaceGeneration, t->getWidth(), t->getHeight(), layers,
                              targetSamples(), t->getPixelFormat() };
    if (mCaptureWorkspace && shape == mCaptureShape) return true;
    destroyCaptureWorkspace();
    Ogre::CompositorManager2 *cm = mRoot->getCompositorManager2();
    // THE CAPTURE'S OWN DEFINITION: the view's chain, as the view describes it this
    // frame, with the furniture baked out — no helper channel in any scene pass, no
    // engine overlay — and NO SHADOW NODE INSTANCE: every scene pass that names the
    // view's shadow node is remembered and stripped of the name (so the workspace
    // instances no second atlas), and FrameCaptureListener::passPreExecute hands
    // exactly those passes the view's own instance, of the same frame. (Handing it
    // to the passes that have none in the view's chain — the photon, distortion and
    // overlay passes — compiled five HlmsAtom permutations with one texture slot
    // more, measured, on the session's first tile.)
    ChainDesc d = chainDesc();
    d.helpers = false;
    d.vrHelpers = false;
    d.overlays = false;
    mCaptureDef = mWorkspaceDef + "/Capture";
    chain::build(cm, mCaptureDef, d, mCaptureNodeDefs, mCaptureHandles);
    mCaptureShadowedPasses.clear();
    for (const std::string &nd : mCaptureNodeDefs) {
        Ogre::CompositorNodeDef *n = cm->getNodeDefinitionNonConst(Ogre::IdString(nd));
        for (size_t t = 0; n && t < n->getNumTargetPasses(); ++t)
            for (Ogre::CompositorPassDef *p : n->getTargetPass(t)->getCompositorPasses()) {
                if (!p || p->getType() != Ogre::PASS_SCENE) continue;
                auto *sp = static_cast<Ogre::CompositorPassSceneDef *>(p);
                if (sp->mShadowNode == Ogre::IdString()) continue;
                sp->mShadowNode = Ogre::IdString();
                sp->mShadowNodeRecalculation = Ogre::SHADOW_NODE_REUSE;
                mCaptureShadowedPasses.push_back(sp);
            }
    }
    // THE HIT DECODE NEVER RUNS IN THE CAPTURE: its list is the view's traces' and the
    // capture traces nothing (RayQueryTier::bindCapturePass); the write-back it feeds
    // already reached the reflection and the gather in the view's own workspace.
    // Left in, it drew HlmsAtom's decode queue UNARMED — five permutations nothing
    // else uses, compiled on the UI thread by the session's first tile.
    for (const std::string &nd : mCaptureNodeDefs) {
        Ogre::CompositorNodeDef *n = cm->getNodeDefinitionNonConst(Ogre::IdString(nd));
        for (size_t t = 0; n && t < n->getNumTargetPasses(); ++t)
            for (Ogre::CompositorPassDef *p : n->getTargetPass(t)->getCompositorPasses())
                if (p && p->getType() == Ogre::PASS_SCENE && p->mIdentifier == kHitDecodePassIdentifier)
                    p->mExecutionMask = 0u;
    }
    mCaptureTarget = createRtt(mRoot, processUniqueName("capture"), t->getWidth() * layers,
                               t->getHeight(), shape.samples, layers, t->getPixelFormat());
    // APPENDED, so it updates after the view's own workspace (and its inset): the
    // presented frame is computed before anything of the capture runs. DISABLED
    // except on the frame that captures.
    mCaptureWorkspace = cm->addWorkspace(mScene->sceneManager(), mCaptureTarget, mCamera,
                                         mCaptureDef, false);
    for (Ogre::CompositorWorkspaceListener *l : mWorkspaceListeners)
        if (capturesWith(l)) mCaptureWorkspace->addListener(l);
    mCaptureShape = shape;
    return true;
}

void OgreView::beginFrameCapture() {
    // The capture's workspace draws on the frame that captures and on no other —
    // and it LIVES only while a capture needs it: a spent or dropped one goes here,
    // between frames (takeFrameCapture also frees it the moment the picture is read).
    if (mCaptureWorkspace) mCaptureWorkspace->setEnabled(false);
    if (mCaptureState != FrameCaptureState::Armed && mCaptureState != FrameCaptureState::InFlight &&
        mCaptureState != FrameCaptureState::Ready)
        destroyCaptureWorkspace();
    mCaptureThisFrame = mCaptureState == FrameCaptureState::Armed && drawing() && mWorkspace &&
                        mScene && mCamera;
    // The listener rides only while something is armed — removed here, between
    // frames, never from inside the workspace's own listener walk.
    if (mCaptureState != FrameCaptureState::Armed && mCaptureListener)
        removeWorkspaceListener(mCaptureListener.get());
    if (!mCaptureThisFrame || mCaptureKeepHelpers) return;
    try {
        if (!ensureCaptureWorkspace()) { mCaptureThisFrame = false; return; }
        // THE LIVE WRITES THE VIEW'S GRAPH TAKES (applyLetterbox, applyFixedExposure)
        // reach the capture's too: the same rectangle, the same fixed exposure.
        {
            const unsigned w = width(), h = height();
            float inner[4];
            chain::letterboxRect(mCameraDesc.aspect, h ? float(w) / float(h) : 1.0f, inner);
            for (Ogre::CompositorPassDef *p : mCaptureHandles.insetPasses) {
                auto &vp = p->mVpRect[0];
                vp.mVpLeft = inner[0]; vp.mVpTop = inner[1]; vp.mVpWidth = inner[2]; vp.mVpHeight = inner[3];
                vp.mVpScissorLeft = inner[0]; vp.mVpScissorTop = inner[1];
                vp.mVpScissorWidth = inner[2]; vp.mVpScissorHeight = inner[3];
            }
            for (Ogre::CompositorPassDef *p : mCaptureHandles.scissorPasses) {
                auto &vp = p->mVpRect[0];
                vp.mVpScissorLeft = inner[0]; vp.mVpScissorTop = inner[1];
                vp.mVpScissorWidth = inner[2]; vp.mVpScissorHeight = inner[3];
            }
            if (mCaptureHandles.letterboxSwatch)
                mCaptureHandles.letterboxSwatch->setAllClearColours(toOgre(mBackground));
            const ChainDesc d = chainDesc();
            if (mCaptureHandles.fixedExposure && d.hdr && d.tonemapFixed)
                writeLiveClearColour(mCaptureWorkspace, mCaptureHandles.fixedExposure,
                                     chain::fixedExposureColour(d.exposureScale, d.exposure));
        }
        mCaptureWorkspace->setExecutionMask(mWorkspace->getExecutionMask());
        mCaptureWorkspace->setAsyncShaderCompile(mAsyncShaders);   // see recordFrameCapture
        // THE TWO WORKSPACE-LOCAL HISTORIES, handed over before either workspace runs:
        // the capture's tonemap reads the exposure the view's reads, and its screen trace
        // the same previous depth. (Every other history the capture reaches is the
        // VIEW's and is read, never stepped: the ray tier's, the gather's, the Atom
        // cull's — see captureWorkspace's callers.)
        mRoot->getRenderSystem()->endRenderPassDescriptor();
        for (const char *name : { chain::exposureHistoryTextureName(), chain::ssrHistoryDepthTextureName() }) {
            Ogre::TextureGpu *src = chainLocal(mWorkspace, mWorkspaceDef, name);
            Ogre::TextureGpu *dst = chainLocal(mCaptureWorkspace, mCaptureDef, name);
            if (!src || !dst || src->getWidth() != dst->getWidth() ||
                src->getHeight() != dst->getHeight() || src->getPixelFormat() != dst->getPixelFormat())
                continue;
            src->copyTo(dst, dst->getEmptyBox(0), 0, src->getEmptyBox(0), 0);
        }
        mCaptureReflectionPending = true;
        mCaptureWorkspace->setEnabled(true);
    } catch (Ogre::Exception &e) {
        mError = describeOgreFailure(e);
        releaseFrameCapture();
    } catch (std::exception &e) {
        mError = std::string("engine: ") + e.what();
        releaseFrameCapture();
    }
}

Ogre::TextureGpu *OgreView::chainTexture(const char *name) const {
    return chainLocal(mWorkspace, mWorkspaceDef, name);
}

namespace {
/// One copy of `src`'s layer 0 into a fresh ticket with its own fence.
Ogre::AsyncTextureTicket *downloadLayer0(Ogre::RenderSystem *rs, Ogre::TextureGpu *src) {
    // THE LAST RENDER PASS IS CLOSED FIRST, the way every Ogre pass that copies or
    // dispatches does it (CompositorPassDepthCopy, PassMipmap, PassCompute:
    // `endRenderPassDescriptor()` before the work). Left open, the copy encoder
    // INTERRUPTS it, and Vulkan's interrupting store path returns before it records
    // the swapchain image's PRESENT_SRC final layout — the copy's barrier then names
    // COLOR_ATTACHMENT_OPTIMAL as the old layout (VUID-VkImageMemoryBarrier-oldLayout-
    // 01197, measured on engine.window).
    rs->endRenderPassDescriptor();
    // ONE LAYER: a stereo target's layer 0 is the left eye (LAYERED-STEREO-1).
    Ogre::TextureBox box = src->getEmptyBox(0);
    box.sliceStart = 0;
    box.numSlices = 1;
    Ogre::AsyncTextureTicket *t = rs->getTextureGpuManager()->createAsyncTextureTicket(
        src->getWidth(), src->getHeight(), 1u, Ogre::TextureTypes::Type2D, src->getPixelFormat());
    // Accurate tracking: the ticket takes its own fence and flushes the copy now, so
    // the answer does not wait on later frames (a closing window has none).
    t->download(src, 0, true, &box);
    return t;
}

/// The ticket's picture as opaque RGBA8 (the window's own bytes).
void mapTicket(Ogre::AsyncTextureTicket *t, Image &out) {
    const Ogre::PixelFormatGpu fmt = t->getPixelFormatFamily();
    const Ogre::uint32 w = t->getWidth(), h = t->getHeight();
    const Ogre::TextureBox box = t->map(0);   // waits on the fence if still in flight
    out.width = w; out.height = h;
    out.rgba.resize(static_cast<size_t>(w) * h * 4u);
    const bool rgba = fmt == Ogre::PFG_RGBA8_UNORM || fmt == Ogre::PFG_RGBA8_UNORM_SRGB;
    const bool bgra = fmt == Ogre::PFG_BGRA8_UNORM || fmt == Ogre::PFG_BGRA8_UNORM_SRGB ||
                      fmt == Ogre::PFG_BGRX8_UNORM || fmt == Ogre::PFG_BGRX8_UNORM_SRGB;
    for (Ogre::uint32 y = 0; y < h; ++y) {
        unsigned char *o = &out.rgba[static_cast<size_t>(y) * w * 4u];
        const unsigned char *in = static_cast<const unsigned char *>(box.at(0, y, 0));
        if (rgba || bgra) {
            for (Ogre::uint32 x = 0; x < w; ++x, o += 4, in += 4) {
                o[0] = rgba ? in[0] : in[2];
                o[1] = in[1];
                o[2] = rgba ? in[2] : in[0];
                o[3] = 255u;   // the presented frame is opaque (OPAQUE composite)
            }
        } else {
            for (Ogre::uint32 x = 0; x < w; ++x, o += 4) {
                const Ogre::ColourValue c = box.getColourAt(x, y, 0, fmt);
                o[0] = static_cast<unsigned char>(std::lround(std::clamp(c.r, 0.0f, 1.0f) * 255.0f));
                o[1] = static_cast<unsigned char>(std::lround(std::clamp(c.g, 0.0f, 1.0f) * 255.0f));
                o[2] = static_cast<unsigned char>(std::lround(std::clamp(c.b, 0.0f, 1.0f) * 255.0f));
                o[3] = 255u;
            }
        }
    }
    t->unmap();
}
}   // namespace

bool OgreView::closeFrameCapture() {
    if (!mCapturedThisFrame) return false;
    mCapturedThisFrame = false;
    if (!mScene || !mScene->computeOnService() || (mScene->pictureTerms() & (1u | 2u | 8u)) == 0u) return false;
    if (mCaptureTries >= kCaptureCompleteFrames) return true;
    ++mCaptureTries;
    // the readback of the incomplete frame is dropped; the request (its keepHelpers / alsoPresented) stands
    releaseFrameCapture();
    mCaptureState = FrameCaptureState::Armed;
    return false;
}

void OgreView::recordFrameCapture(Ogre::CompositorWorkspace *ws) {
    if (mCaptureState != FrameCaptureState::Armed || !ws) return;
    const bool own = ws == mWorkspace;
    const bool clean = !mCaptureKeepHelpers;
    // (A PICTURE WITH A SHADER STILL BUILDING IS NOT THE PICTURE: decided at this frame's close, for every capture of an
    // asynchronous scene alike - closeFrameCapture, SHADER-SYSTEM-1 7.1.)
    try {
        Ogre::RenderSystem *rs = mRoot->getRenderSystem();
        if (own && mWindow && !mWindow->canDownloadData() && (!clean || mCaptureAlsoPresented)) {
            mError = "frame capture: the window of View '" + mIdentityName + "' cannot download";
            releaseFrameCapture();
            return;
        }
        // The frame AS PRESENTED, at the end of the view's own workspace: the answer
        // of a keepHelpers capture, or the companion of a clean one that asked for it.
        if (own && (!clean || mCaptureAlsoPresented) && !mPresentedTicket) {
            Ogre::AsyncTextureTicket *t = downloadLayer0(rs, target());
            if (clean) mPresentedTicket = t; else mCaptureTicket = t;
        }
        // The CLEAN frame, at the end of the capture's workspace. It draws this one
        // frame and no other: disabled now, removed at the next frame's start.
        if (clean && ws == mCaptureWorkspace) {
            mCaptureTicket = downloadLayer0(rs, mCaptureTarget);
            mCaptureWorkspace->setEnabled(false);
        }
        if (mCaptureTicket) {
            mCaptureState = FrameCaptureState::InFlight;
            mCaptureThisFrame = false;
            mCapturedThisFrame = true;
        }
    } catch (Ogre::Exception &e) {
        mError = describeOgreFailure(e);
        releaseFrameCapture();
    } catch (std::exception &e) {
        mError = std::string("engine: ") + e.what();
        releaseFrameCapture();
    }
}

FrameCaptureState OgreView::frameCaptureState() {
    // A READBACK IS A REQUEST (U3 stage 4a, decision 39 d): the host's call is answered on the engine's side.
    if (hostPosts()) { FrameCaptureState r{}; mEngine->request([&](Engine &) { r = frameCaptureState(); }, nullptr); return r; }
    if (mCaptureState == FrameCaptureState::InFlight && mCaptureTicket) {
        JAH_TRY {
            if (mCaptureTicket->queryIsTransferDone() &&
                (!mPresentedTicket || mPresentedTicket->queryIsTransferDone()))
                mCaptureState = FrameCaptureState::Ready;
        } JAH_CATCH(mError, mCaptureState);
    }
    return mCaptureState;
}

bool OgreView::takeFrameCapture(Image &out, bool wait, Image *presented) {
    // A READBACK IS A REQUEST (U3 stage 4a, decision 39 d): the host's call is answered on the engine's side.
    if (hostPosts()) { bool r{}; mEngine->request([&](Engine &) { r = takeFrameCapture(out, wait, presented); }, nullptr); return r; }
    const FrameCaptureState st = frameCaptureState();
    if (st == FrameCaptureState::Idle) { mError = "takeFrameCapture: nothing was requested"; return false; }
    if (st == FrameCaptureState::Armed) {
        mError = "takeFrameCapture: View '" + mIdentityName + "' has not rendered the armed frame yet";
        return false;
    }
    if (st == FrameCaptureState::InFlight && !wait) return false;
    bool ok = false;
    try {
        mapTicket(mCaptureTicket, out);
        if (presented) {
            if (mPresentedTicket) mapTicket(mPresentedTicket, *presented);
            else *presented = Image();
        }
        ok = true;
    } catch (Ogre::Exception &e) {
        mError = describeOgreFailure(e);
    } catch (std::exception &e) {
        mError = std::string("engine: ") + e.what();
    }
    releaseFrameCapture();
    // ON DEMAND (the lead's VRAM ruling): the capture's chain instance — ~90 MB at a
    // 1232x565 editor view — is built for the capturing frame and freed once the
    // picture is read. Building it costs well under a frame (measured: the capturing
    // frame's CPU equals a warm capture's), so nothing stays resident for a tile.
    destroyCaptureWorkspace();
    return ok;
}

void OgreView::destroyCaptureWorkspace() {
    if (mCaptureWorkspace) {
        JAH_TRY {
            mRoot->getCompositorManager2()->removeWorkspace(mCaptureWorkspace);
        } JAH_CATCH(mError, );
        mCaptureWorkspace = nullptr;
    }
    if (mCaptureTarget) {
        JAH_TRY {
            mRoot->getRenderSystem()->getTextureGpuManager()->destroyTexture(mCaptureTarget);
        } JAH_CATCH(mError, );
        mCaptureTarget = nullptr;
    }
    if (!mCaptureDef.empty()) {
        JAH_TRY { chain::destroy(mRoot->getCompositorManager2(), mCaptureDef, mCaptureNodeDefs); }
        JAH_CATCH(mError, );
        mCaptureDef.clear();
    }
    mCaptureHandles = chain::ChainHandles();
    mCaptureShadowedPasses.clear();
    // ...and the capture's own Atom cull list (~15 MB): Ogre defers the buffers'
    // destruction past the frames still using them.
    JAH_TRY { mAtomCullCapture.destroy(); } JAH_CATCH(mError, );
    mCaptureShape = CaptureShape();
}

void OgreView::releaseFrameCapture() {
    mCaptureThisFrame = false;
    mCapturedThisFrame = false;
    mCaptureState = FrameCaptureState::Idle;
    // A dropped capture only switches the capture's workspace off here (this may run
    // inside a frame); beginFrameCapture frees it between frames.
    JAH_TRY { if (mCaptureWorkspace) mCaptureWorkspace->setEnabled(false); } JAH_CATCH(mError, );
    for (Ogre::AsyncTextureTicket **t : { &mCaptureTicket, &mPresentedTicket }) {
        if (!*t) continue;
        JAH_TRY {
            mRoot->getRenderSystem()->getTextureGpuManager()->destroyAsyncTextureTicket(*t);
        } JAH_CATCH(mError, );
        *t = nullptr;
    }
}

}}}  // namespace jahshaka::engine::detail
