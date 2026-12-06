// Materials (PBR, unlit, outline), textures and the mesh/material attachment
// verbs that bind them onto a node.
#include "EnginePrivate.h"
#include "HlmsAtom.h"
#include <algorithm>
#include <cmath>
#include "jahshaka/engine/GiModes.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Lights.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Math.h"

namespace jahshaka { namespace engine { namespace detail {

Ogre::uint8 OgreScene::renderQueueFor(const MaterialRec &m) {
    if (m.onTop)      return kOverlayRenderQueue;      // gizmos, wires, always-on-top
    // POST_LOOKS_SPEC §5.3: a distortion object is not scene colour at all — it
    // writes a screen-space displacement into the chain's own target, in its own
    // pass, at a queue above every other scene range.
    if (m.distortion) return kDistortionRenderQueue;
    if (m.refractive) return kRefractiveRenderQueue;   // the chain's refraction pass
    // EVERY BLENDED SURFACE draws in the blended queue: Blend, Glass, Additive and Modulate alike.
    // It draws after the depth-tested editor helpers (REFLECT-FIX-1: a grid line or an outline
    // behind a pane of glass is seen THROUGH it, dimmed by its alpha, on every chain), and on a
    // screen-GI chain in its own pass after the opaque one ("Jahshaka blended", OgreChain.cpp),
    // which binds no screen product. In the opaque queue a Glass, Additive or Modulate fragment
    // was shaded in the opaque pass, whose pass properties hand every fragment the gathered
    // diffuse and the rough specular at its pixel - the OPAQUE surface's behind it, which the
    // prepass holds alone: a window glowed with the lit wall's irradiance (PHOTON-7 10-4 R6;
    // SPECS/audits/PHYSICS_AUDIT_2026-10-26.md A0; gi.glass_pass). The mode is the blend, not
    // a category: what decides the pass is that the surface blends over what is behind it.
    if (isBlendedMode(m.params.alphaMode) && !(m.unlit && !m.shadingUnlit)) return kBlendedRenderQueue;
    return 10u;                                        // Ogre's default for normal items
}

void OgreScene::refileItems(MaterialId id, const MaterialRec &m) {
    noteShadowScanInput();          // the caster predicate reads the render queue
    const Ogre::uint8 rq = renderQueueFor(m);
    for (auto &kv : mNodes)
        if (kv.second.materialRef == id && kv.second.item) {
            kv.second.item->setRenderQueueGroup(rq);
            markGpuSlotDirty(kv.second);
        }
}

Ogre::Hlms *OgreScene::hlmsFor(const MaterialRec &m) const {
    // `unlit` is a POLICY flag (an overlay: no GI, its own render queue), not a
    // statement about which Hlms owns the datablock. The skinned selection
    // silhouette is unlit in effect but built on HlmsPbs, because HlmsUnlit
    // cannot skin — see createOutlineMaterial.
    const bool pbs = !m.unlit || m.pbsBacked;
    return mRoot->getHlmsManager()->getHlms(pbs ? Ogre::HLMS_PBS : Ogre::HLMS_UNLIT);
}

/// A BLENDED SURFACE KEEPS THE COMPOSITE's ALPHA (REDS-C8, the lead's ruling 23): its blendblock's separate alpha factors
/// are (ZERO, ONE) - dst.a stays as it was - so the composite's alpha carries ONLY the coverage mark of a scene particle
/// or billboard (OgreParticles.cpp markCoverage), and the shown pixel's walk runs behind glass, a fade, an additive or a
/// modulating surface as it runs behind nothing (rq_reflect_walk.comp). The colour's blend is untouched.
static void keepComposedAlpha(Ogre::HlmsBlendblock &b) {
    b.mSeparateBlend = true;
    b.mSourceBlendFactorAlpha = Ogre::SBF_ZERO;
    b.mDestBlendFactorAlpha = Ogre::SBF_ONE;
}

void OgreScene::setRefractionsActive(bool active) {
    if (active == mRefractionsActive) return;
    mRefractionsActive = active;
    JAH_TRY {
        auto *hlmsPbs = mRoot->getHlmsManager()->getHlms(Ogre::HLMS_PBS);
        for (auto &kv : mMaterials) {
            if (!kv.second.refractive || kv.second.unlit) continue;
            auto *db = static_cast<Ogre::HlmsPbsDatablock *>(
                hlmsPbs->getDatablock(Ogre::IdString(kv.second.datablockName)));
            if (!db) continue;
            // (the block first, ours - applyPbr's rule: Ogre's factors, the alpha kept - then the mode, the block left)
            Ogre::HlmsBlendblock want = *db->getBlendblock();
            want.mSourceBlendFactor = Ogre::SBF_ONE;
            want.mDestBlendFactor = active ? Ogre::SBF_ZERO : Ogre::SBF_ONE_MINUS_SOURCE_ALPHA;
            want.setForceTransparentRenderOrder(active);
            keepComposedAlpha(want);
            if (want != *db->getBlendblock()) db->setBlendblock(want);
            db->setTransparency(db->getTransparency(),
                                active ? Ogre::HlmsPbsDatablock::Refractive
                                       : Ogre::HlmsPbsDatablock::Transparent, true, false);
            syncCullTwins(kv.second);   // applyPbr reads mRefractionsActive
        }
    } JAH_CATCH(mError, );
}

Ogre::CullingMode OgreScene::ogreCullOf(FaceCull c) {
    switch (c) {
    case FaceCull::TwoSided: return Ogre::CULL_NONE;
    case FaceCull::Front:    return Ogre::CULL_ANTICLOCKWISE;
    default:                 return Ogre::CULL_CLOCKWISE;
    }
}

void OgreScene::applyPbr(Ogre::HlmsPbsDatablock *db, const PbrParams &p,
                         bool refractionsActive, FaceCull cull) {
    db->setDiffuse(Ogre::Vector3(p.albedo.r, p.albedo.g, p.albedo.b));
    // ---- THE WORKFLOW, and the one rule that makes it safe ----------------
    //
    // setMetalness, setFresnel and setIndexOfRefraction ALL WRITE THE SAME
    // FLOAT — mFresnelR (OgreHlmsPbsDatablock.cpp:578-583 vs :596-605). Each
    // asserts the workflow it requires (:581, :590, :598) and our Ogre is built
    // RelWithDebInfo, so NDEBUG compiles every one of those asserts out.
    //
    //   applyPbr MUST branch on the workflow and call EXACTLY ONE of
    //   setMetalness / setFresnel, AFTER setWorkflow has been applied.
    //
    // Calling both in one push silently corrupts one with the other, with no
    // diagnostic anywhere, and the next mirror frame does it again
    // (MATERIAL_GAPS_SPEC I-1). setWorkflow first, because the setter that
    // follows is only legal in the workflow that is already installed.
    //
    // setWorkflow itself compares before flushing (:567-571), so a per-frame
    // push at an unchanged workflow costs nothing.
    {
        const Ogre::HlmsPbsDatablock::Workflows want =
            p.workflow == PbrParams::Workflow::Specular
                ? Ogre::HlmsPbsDatablock::SpecularWorkflow
                : p.workflow == PbrParams::Workflow::SpecularAsFresnel
                      ? Ogre::HlmsPbsDatablock::SpecularAsFresnelWorkflow
                      : Ogre::HlmsPbsDatablock::MetallicWorkflow;
        db->setWorkflow(want);
        if (want == Ogre::HlmsPbsDatablock::MetallicWorkflow) {
            db->setMetalness(p.metalness);
        } else {
            // F0. setFresnel flushes renderables only when the scalar<->vec3
            // SIZE changes (:596-618), so pushing an unchanged value per frame
            // is free; the value itself rides the const buffer.
            //
            // Two authoring routes, one setter: an explicit F0 colour wins,
            // otherwise the IOR is converted with the backend's own formula
            // (setIndexOfRefraction forwards to setFresnel after computing
            // ((1-ior)/(1+ior))²). We call setFresnel directly in both cases so
            // there is ONE call site to reason about, and clamp the IOR away
            // from the -1 singularity.
            Ogre::Vector3 f0;
            if (p.useFresnelColour) {
                f0 = Ogre::Vector3(p.fresnelColour.r, p.fresnelColour.g, p.fresnelColour.b);
            } else {
                const float ior = std::max(1.0f, p.ior);
                const float f = (1.0f - ior) / (1.0f + ior);
                f0 = Ogre::Vector3(f * f);
            }
            db->setFresnel(f0, p.separateFresnel);
        }
    }
    // kS works in EVERY workflow, metallic included (OgreHlmsPbsDatablock.h:441-447
    // says so explicitly), so it sits outside the branch. White is inert.
    db->setSpecular(Ogre::Vector3(p.specularColour.r, p.specularColour.g, p.specularColour.b));
    // Roughness 0 is reachable from the material slider, and HlmsPbs then logs
    // "Very low roughness values can cause NaNs in the pixel shader!" — once per
    // setRoughness, i.e. once per material PER FRAME while the mirror pushes.
    // The shader really can produce NaNs there too, so this is a clamp, not a
    // log suppression; 1e-4 sits an order of magnitude above Ogre's own 1e-6
    // warning threshold and is visually indistinguishable from a mirror.
    // The contract is stated on PbrParams::roughness in Materials.h.
    db->setRoughness(std::max(p.roughness, 1e-4f));
    db->setEmissive(Ogre::Vector3(p.emissive.r, p.emissive.g, p.emissive.b));
    db->setNormalMapWeight(p.normalMapWeight);
    // THE BASE-MAP UV TRANSFORM. HlmsPbs has no UV transform for its base maps
    // (only detail layers get offset/scale), so it rides in the datablock's
    // user values and our own custom_ps_uv_modifier_macros piece
    // (JahFog_piece_vs_piece_ps.any, a library folder of HlmsPbs) applies it at
    // every base-map lookup. setUserValue only schedules a const-buffer update
    // — tiling, offset and rotation edits never recompile a shader.
    //
    // THE ROTATION IS PRE-RESOLVED HERE, NOT IN THE SHADER, and that is the
    // whole trick. The authored form is
    //     uv' = R * ((uv * s + o) - 0.5) + 0.5
    // which the shader would have to evaluate with a centre round-trip that is
    // NOT exact in floating point — so every material in every scene, almost
    // all of them at rotation 0, would shift by an ulp and every existing pixel
    // gate would be re-baselined for nothing. Distributing R instead gives
    //     uv' = R * (uv * s) + b,    b = R * (o - 0.5) + 0.5
    // with b computed once, on the CPU, in double. At the identity R is the
    // 2x2 identity and b is exactly (0,0), so the shader computes
    // uv*s + 0 — bit-for-bit what it computed before this existed.
    //
    //   userValue[0] = (sx, sy, bx, by)
    //   userValue[1] = (m00, m01, m10, m11)  row-major R
    {
        const double kPi = 3.14159265358979323846;
        const double th = double(p.uvRotation) * kPi / 180.0;
        // Exact identity for the (overwhelmingly common) zero case: cos(0) is
        // exactly 1 and sin(0) exactly 0 in IEEE, so no special case is needed
        // for the matrix — but the bias needs the same care, and (0-0.5)+0.5
        // IS exact in binary floating point, so it falls out too.
        const double c = std::cos(th), sn = std::sin(th);
        const double ox = double(p.uvOffset[0]) - 0.5;
        const double oy = double(p.uvOffset[1]) - 0.5;
        const double bx = c * ox - sn * oy + 0.5;
        const double by = sn * ox + c * oy + 0.5;
        db->setUserValue(0, Ogre::Vector4(p.uvScale[0], p.uvScale[1],
                                          Ogre::Real(bx), Ogre::Real(by)));
        db->setUserValue(1, Ogre::Vector4(Ogre::Real(c), Ogre::Real(-sn),
                                          Ogre::Real(sn), Ogre::Real(c)));
        // THE UV SCROLL (TORNADO-1): userValue[2], the third and last user value
        // the pin carries (OgreHlmsPbsDatablock.h): xy the velocity (kept for
        // the dump), zw the scroll OFFSET the shader adds — written here at
        // zero and per frame by setShaderTime (applyScrollOffsets). READ only
        // under `jah_uv_scroll`, so a material that does not scroll generates
        // exactly the source it did before.
        db->setUserValue(2, Ogre::Vector4(p.uvVelocity[0], p.uvVelocity[1], 0.0f, 0.0f));
    }
    applyClockProperty(db, p);
    // Manage the macroblock ourselves: setTwoSidedLighting(changeMacroblock=true)
    // swaps culling to CULL_NONE when enabling but never restores it when
    // disabling, and applyPbr must be idempotent in both directions.
    //
    // GUARDED, unlike every other setter here: HlmsPbsDatablock::setTwoSidedLighting
    // ends in an UNCONDITIONAL flushRenderables() (OgreHlmsPbsDatablock.cpp:787) —
    // it does not compare against mTwoSided first, the way setAlphaTest and
    // setTransparency compare against their own state. flushRenderables walks
    // every renderable using the datablock and recomputes its Hlms hash, so an
    // unconditional call from applyPbr made the mirror's per-frame
    // setPbrMaterial push a full hash recompute for every renderable, 60x a
    // second (deep audit 2026-09, area 5). The mirror now skips unchanged
    // pushes as well; this guard is the engine-side half, and it also protects
    // every other caller of applyPbr.
    //
    // THE CULL IS RESOLVED FIRST (CULL-MODE-2): the params' own two-sidedness, or a
    // node's through a cull twin. Anything that draws a back face lights it as seen
    // (Front draws ONLY back faces), so the two-sided lighting follows the cull.
    const FaceCull resolved = resolveCull(cull);
    const bool twoSidedLit = resolved != FaceCull::Back;
    if (db->getTwoSidedLighting() != twoSidedLit) db->setTwoSidedLighting(twoSidedLit, false);
    {
        Ogre::HlmsMacroblock macro = *db->getMacroblock();
        const Ogre::CullingMode want = ogreCullOf(resolved);
        if (macro.mCullMode != want) { macro.mCullMode = want; db->setMacroblock(macro); }
    }
    // NOTE HlmsPbs has NO ambient-occlusion slot and no roughness remap:
    // roughness bounds are clamped by the caller before they reach here.
    //
    // ---- ONE LIGHTING MODEL + the clear coat (HLMS_ADOPTION P1) ----
    // EVERY DATABLOCK IS PbsBrdf::Default (MATERIAL-ENERGY-1 stage 2: the
    // per-material BRDF setting deleted; the fork's JahBrdf lobe is the one
    // model). Set EXPLICITLY, never left to the datablock's constructor, whose
    // default can be DefaultHasDiffuseFresnel (OgreHlmsPbsDatablock.cpp:100);
    // Ogre's setter compares first (:1069), so the per-frame push costs nothing.
    // ORDER IS LOAD-BEARING: setClearCoat asserts the Default family (:968), and
    // our RelWithDebInfo Ogre compiles that assert out - so the family is set
    // BEFORE the coat. source.one_lighting_model holds this call the only one.
    {
        db->setBrdf(Ogre::PbsBrdf::Default);
        if (p.clearCoat <= 0.0f && db->getClearCoat() != 0.0f)
            db->setClearCoat(0.0f);   // flushes only on the non-zero -> zero edge
        if (p.clearCoat > 0.0f) {
            db->setClearCoat(p.clearCoat);
            // Clamped for the same reason as roughness above, and for a second
            // one: setClearCoatRoughness LOGS A WARNING at <= 1e-6 on EVERY
            // call, with no compare-first (OgreHlmsPbsDatablock.cpp:899-909),
            // and the mirror pushes changed materials per frame.
            db->setClearCoatRoughness(std::max(p.clearCoatRoughness, 1e-4f));
        }
    }
    // Both compare-before-flush internally (OgreHlmsPbsDatablock.cpp:914-929),
    // so the per-frame push costs nothing at an unchanged value.
    db->setReceiveShadows(p.receiveShadows);
    db->setUseEmissiveAsLightmap(p.emissiveAsLightmap);
    // THE BLENDBLOCK, SET ONCE, BEFORE setTransparency (REDS-C8 ruling 23 and the read's leftover): every mode's colour
    // factors are ours - Ogre's own for Fade (SRC_ALPHA / ONE_MINUS_SRC_ALPHA), Transparent (ONE / ONE_MINUS_SRC_ALPHA)
    // and Refractive (ONE / ZERO, the transparent render order: OgreHlmsPbsDatablock.cpp setTransparency), SRC_ALPHA / ONE
    // for Additive (Fade puts alpha in .a and the source factor scales the contribution by it), SBT_MODULATE, REPLACE
    // for Opaque / Cutout - with a blended surface's ALPHA KEPT (keepComposedAlpha), and setTransparency below is told
    // to leave it (changeBlendblock false): one swap and one flush, only when the block changes. Set first, so Ogre's
    // check of an enabled transparency finds the block transparent already.
    {
        Ogre::HlmsBlendblock want = *db->getBlendblock();   // (its other fields - the A2C below - kept)
        const bool refracts = p.alphaMode == PbrAlphaMode::Refractive && refractionsActive;
        switch (p.alphaMode) {
        case PbrAlphaMode::Blend:
            want.mSourceBlendFactor = Ogre::SBF_SOURCE_ALPHA;
            want.mDestBlendFactor   = Ogre::SBF_ONE_MINUS_SOURCE_ALPHA;
            break;
        case PbrAlphaMode::Glass:
        case PbrAlphaMode::Refractive:   // (refracting: Ogre's ONE / ZERO, drawn in the transparent order; else glass)
            want.mSourceBlendFactor = Ogre::SBF_ONE;
            want.mDestBlendFactor   = refracts ? Ogre::SBF_ZERO : Ogre::SBF_ONE_MINUS_SOURCE_ALPHA;
            break;
        case PbrAlphaMode::Additive:
            want.mSourceBlendFactor = Ogre::SBF_SOURCE_ALPHA;
            want.mDestBlendFactor   = Ogre::SBF_ONE;
            break;
        case PbrAlphaMode::Modulate:
            want.setBlendType(Ogre::SBT_MODULATE);
            break;
        case PbrAlphaMode::Opaque:
        case PbrAlphaMode::Cutout:
            want.setBlendType(Ogre::SBT_REPLACE);
            break;
        }
        want.setForceTransparentRenderOrder(refracts);
        if (isBlendedMode(p.alphaMode)) keepComposedAlpha(want);
        if (want != *db->getBlendblock()) db->setBlendblock(want);
    }
    switch (p.alphaMode) {
    case PbrAlphaMode::Opaque:
        db->setAlphaTest(Ogre::CMPF_ALWAYS_PASS);
        db->setTransparency(1.0f, kTransparencyNone);
        break;
    case PbrAlphaMode::Cutout:
        // The Hlms template discards when `threshold CMP alpha` is true
        // (threshold on the LEFT — 800.PixelShader_piece_ps.any:300), so
        // CMPF_GREATER discards alpha < cutoff: glTF MASK semantics. The
        // compared alpha comes from the diffuse texture; with no diffuse
        // texture it is 1.0.
        db->setTransparency(1.0f, kTransparencyNone);
        db->setAlphaTest(Ogre::CMPF_GREATER);
        db->setAlphaTestThreshold(p.alphaCutoff);
        break;
    case PbrAlphaMode::Blend:
        db->setAlphaTest(Ogre::CMPF_ALWAYS_PASS);
        // Fade = plain alpha blending (glTF BLEND); imports keep spec semantics.
        db->setTransparency(p.alpha, Ogre::HlmsPbsDatablock::Fade, true, false);   // (the block: above)
        break;
    case PbrAlphaMode::Glass:
        db->setAlphaTest(Ogre::CMPF_ALWAYS_PASS);
        // Ogre's own words: "realistic transparency that preserves lighting
        // reflections (particularly specular on the edges). Great for glass."
        // Fade here was why authored glass looked merely faded.
        db->setTransparency(p.alpha, Ogre::HlmsPbsDatablock::Transparent, true, false);   // (the block: above)
        break;
    case PbrAlphaMode::Additive:
        db->setAlphaTest(Ogre::CMPF_ALWAYS_PASS);
        // Fade carries alpha into the fragment's output .a (it does NOT scale
        // the colour in-shader — the blend factor does that), and
        // changeBlendblock=false keeps SBT_TRANSPARENT_ALPHA out: the
        // blendblock below is SRC_ALPHA/ONE, so Final = Src·alpha + Dest —
        // alpha is the glow intensity, exactly three.js AdditiveBlending.
        db->setTransparency(p.alpha, Ogre::HlmsPbsDatablock::Fade, true, false);
        break;
    case PbrAlphaMode::Refractive:
        db->setAlphaTest(Ogre::CMPF_ALWAYS_PASS);
        // Ogre: "similar to transparent, but also performs refractions. The
        // compositor scene pass must be set to render refractive objects in its
        // own pass" — that pass is the chain's RQ-200 pass (OgreChain.cpp).
        // Without it the generated shader references an undeclared refractionMap
        // and fails to compile, taking the whole frame with it — so outside a
        // refraction pass the material renders as ordinary glass instead
        // (setRefractionsActive owns that decision).
        db->setTransparency(p.alpha, refractionsActive
                                         ? Ogre::HlmsPbsDatablock::Refractive
                                         : Ogre::HlmsPbsDatablock::Transparent, true, false);   // (the block: above)
        db->setRefractionStrength(p.refractionStrength);
        break;
    case PbrAlphaMode::Modulate:
        db->setAlphaTest(Ogre::CMPF_ALWAYS_PASS);
        // No shader-side transparency: Final = Src × Dest via the blendblock
        // below (SBT_MODULATE). alpha deliberately ignored — scaling the colour
        // toward black would darken harder, not fade the effect out.
        db->setTransparency(1.0f, kTransparencyNone, true, false);
        break;
    }
    // NO BLENDED SURFACE WRITES DEPTH, in any mode: it
    // does not occlude what it blends over (PHOTON-7 10-4; gi.glass_pass). Ogre's
    // Fade and Transparent keep the macroblock's depth write, and in a DEPTH-ONLY
    // pass (the Atom stock depth between the id passes, OgreChain.cpp) a pane's
    // depth then joined the scene's: every screen product behind the window (the
    // gather's diffuse, the integrate's, the HZB that culls the clusters behind it)
    // took the pane for the surface, and the wall seen through it lost its whole
    // indirect light. Managed idempotently both ways, the same discipline as the
    // culling macroblock above.
    {
        Ogre::HlmsMacroblock macro = *db->getMacroblock();
        const bool wantDepthWrite = !isBlendedMode(p.alphaMode);
        if (macro.mDepthWrite != wantDepthWrite) {
            macro.mDepthWrite = wantDepthWrite;
            db->setMacroblock(macro);
        }
    }
    // ---- DETAIL LAYERS (MATERIAL_GAPS_SPEC GAP 2) -------------------------
    //
    // All four of the backend's detail setters are ALREADY guarded internally —
    // they flush renderables only on a state TRANSITION (1 <-> not-1,
    // default <-> not-default), which is better-behaved than setTwoSidedLighting.
    // The change-guard here is still worth having for the same reason the
    // two-sided one is: the host pushes changed materials every frame, and a
    // scheduleConstBufferUpdate per layer per frame is pure cost at an
    // unchanged value.
    //
    // AN UNAUTHORED LAYER IS FREE, and structurally so: at blend 0, offsets
    // (0,0,1,1) and weights 1 the backend's setDetailMapProperties sets NO
    // shader property at all, so a material that never touches these generates
    // exactly the shader it generated before the feature existed.
    for (unsigned i = 0; i < kDetailLayerCount; ++i) {
        const PbrParams::DetailLayer &d = p.detail[i];
        const Ogre::uint8 idx = static_cast<Ogre::uint8>(i);
        const Ogre::PbsBlendModes blend = static_cast<Ogre::PbsBlendModes>(
            std::min(d.blend, unsigned(Ogre::NUM_PBSM_BLEND_MODES) - 1u));
        // The one detail setter that is NOT free at an unbound layer: the blend
        // mode is a shader-hash input even with no detail map (its header says
        // so). Guarded, and index 0 is the neutral value everything defaults to.
        if (db->getDetailMapBlendMode(idx) != blend) db->setDetailMapBlendMode(idx, blend);
        const Ogre::Vector4 os(d.offsetU, d.offsetV, d.scaleU, d.scaleV);
        if (db->getDetailMapOffsetScale(idx) != os) db->setDetailMapOffsetScale(idx, os);
        if (db->getDetailMapWeight(idx) != d.weight) db->setDetailMapWeight(idx, d.weight);
        if (db->getDetailNormalWeight(idx) != d.normalWeight)
            db->setDetailNormalWeight(idx, d.normalWeight);
    }

    // Alpha-to-coverage on Cutout ONLY, and only when the target is actually
    // multisampled (A2cEnabledMsaaOnly): MSAA then dithers the hard alpha-test
    // edge into coverage samples instead of a 1px staircase. Free at 1x; a PSO
    // rebuild for cutout datablocks only. AFTER the switch: setTransparency
    // rewrites the blendblock, and applyPbr must stay idempotent both ways.
    {
        const Ogre::uint8 want = static_cast<Ogre::uint8>(
            p.alphaMode == PbrAlphaMode::Cutout ? Ogre::HlmsBlendblock::A2cEnabledMsaaOnly
                                                : Ogre::HlmsBlendblock::A2cDisabled);
        if (db->getBlendblock()->mAlphaToCoverage != want) {
            Ogre::HlmsBlendblock bb = *db->getBlendblock();
            bb.mAlphaToCoverage = want;
            db->setBlendblock(bb);
        }
    }

    // THE CASTER OF A CUTOUT CULLS NOTHING (BISTRO-FIXES-3 stage 2). A cutout is a thin card
    // - a leaf, a fence, a grille - with no inside: whichever face the light sees, the card
    // stands between it and what lies behind. The caster's macroblock is the colour pass's
    // copy (HlmsDatablock::setMacroblock overrides it on every set), so a one-sided card
    // whose front faced away from the sun was culled in the caster pass and cast nothing:
    // shadow.cutout_two_sided's card turned away left all 397 texels of its shadow lit. The
    // colour pass keeps its cull; the caster draws both faces. An opaque material keeps the
    // copy - a one-sided opaque surface is the face of a closed shape, whose other side casts.
    // LAST in applyPbr: every macroblock set above resets the caster to the copy.
    // A PANE's CASTER (PHOTON-7 10-4 R8: paneTransmittance) draws only into the shadow node's TRANSMITTANCE layer
    // (atlasT, OgreShadow.cpp): it MULTIPLIES the layer by its transmittance (the caster's blendblock: dest x src - its
    // pixel writes 1 - alpha, JahShadowTransmit_piece_ps.any) and writes no depth (it occludes nothing: the layer's
    // passes test the map's opaque depth read-only). Every other caster keeps the depth-writing copy, and a blendblock
    // this rule set is taken back when the material stops being a pane.
    const bool pane = paneTransmittance(db) >= 0.0f;
    {
        Ogre::HlmsMacroblock caster = *db->getMacroblock();
        if (p.alphaMode == PbrAlphaMode::Cutout) caster.mCullMode = Ogre::CULL_NONE;
        // EVERY OTHER CASTER WRITES DEPTH (the one read's F2): the colour pass's copy has none for EVERY blended mode
        // (above: a blended surface occludes nothing in the picture), so a blended material that is not a pane - alpha
        // 1, whose pixel passes nothing of what lies behind it - cast no shadow on the stock caster's path (a skinned
        // item, a front-culled caster); its caster is an opaque silhouette, the Atom cut's own answer
        // ...AND A PANE's TOO (the fix round's F1): a pane draws only in the shadow node's pane passes (paneMask), where
        // the transmittance pass loads the opaque atlas READ-ONLY (Ogre forces its depth write off) and the pane-depth
        // pass writes the nearest pane's depth into atlasTD (OgreShadow.cpp)
        caster.mDepthWrite = true;
        const Ogre::HlmsMacroblock *cur = db->getMacroblock(true);
        if (!cur || *cur != caster) db->setMacroblock(caster, true);
    }
    {
        const Ogre::HlmsBlendblock *cur = db->getBlendblock(true);
        const bool ours = cur && cur->mSourceBlendFactor == Ogre::SBF_DEST_COLOUR &&
                          cur->mDestBlendFactor == Ogre::SBF_ZERO && !cur->mSeparateBlend;
        if (pane && !ours) {
            Ogre::HlmsBlendblock multiply;
            multiply.mSourceBlendFactor = Ogre::SBF_DEST_COLOUR;
            multiply.mDestBlendFactor = Ogre::SBF_ZERO;
            db->setBlendblock(multiply, true);
        } else if (!pane && ours) {
            db->setBlendblock(Ogre::HlmsBlendblock(), true);
        }
    }
}

// The UNLIT shading model (HLMS_ADOPTION P4a). This is the whole of what the
// Unlit family can honour from PbrParams, and the shortness IS the feature:
// there is no lighting term to feed metalness, roughness, normals, emissive,
// clear coat, a BRDF or shadow reception into. Those values are not consumed
// and not destroyed — the document keeps them, the panel greys them out with a
// reason, and switching back to Lit brings them all back.
void OgreScene::applyUnlit(Ogre::HlmsUnlitDatablock *db, const PbrParams &p, FaceCull cull) {
    // The alpha modes that mean something without lighting. Glass and
    // Refractive are defined ENTIRELY by what light does at the surface (glass
    // keeps its specular while its diffuse fades; refraction bends what is
    // behind it) so on Unlit they degrade to a plain alpha blend rather than
    // pretending. Additive and Modulate are already unlit-leaning by design.
    const bool blended = p.alphaMode == PbrAlphaMode::Blend ||
                         p.alphaMode == PbrAlphaMode::Glass ||
                         p.alphaMode == PbrAlphaMode::Refractive ||
                         p.alphaMode == PbrAlphaMode::Additive;
    const float alpha = blended ? p.alpha : 1.0f;
    db->setUseColour(true);
    db->setColour(Ogre::ColourValue(p.albedo.r, p.albedo.g, p.albedo.b, alpha));

    if (p.alphaMode == PbrAlphaMode::Cutout) {
        // Same sense as the PBS path: the template discards when
        // `threshold CMP alpha`, so GREATER discards alpha below the cutoff.
        db->setAlphaTest(Ogre::CMPF_GREATER);
        db->setAlphaTestThreshold(p.alphaCutoff);
    } else {
        db->setAlphaTest(Ogre::CMPF_ALWAYS_PASS);
    }

    // Blendblock and macroblock are managed idempotently in BOTH directions,
    // the same discipline applyPbr uses: this runs on every changed push.
    {
        Ogre::HlmsBlendblock want = *db->getBlendblock();
        if (p.alphaMode == PbrAlphaMode::Additive) {
            want.mSeparateBlend = false;
            want.mSourceBlendFactor      = Ogre::SBF_SOURCE_ALPHA;
            want.mDestBlendFactor        = Ogre::SBF_ONE;
            want.mSourceBlendFactorAlpha = Ogre::SBF_SOURCE_ALPHA;
            want.mDestBlendFactorAlpha   = Ogre::SBF_ONE;
        } else if (p.alphaMode == PbrAlphaMode::Modulate) {
            want.setBlendType(Ogre::SBT_MODULATE);
        } else if (blended) {
            want.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);
        } else {
            want.setBlendType(Ogre::SBT_REPLACE);
        }
        if (blended || p.alphaMode == PbrAlphaMode::Additive || p.alphaMode == PbrAlphaMode::Modulate)
            keepComposedAlpha(want);   // (ruling 23)
        const Ogre::HlmsBlendblock &cur = *db->getBlendblock();
        if (want.mSourceBlendFactor != cur.mSourceBlendFactor ||
            want.mDestBlendFactor != cur.mDestBlendFactor ||
            want.mSourceBlendFactorAlpha != cur.mSourceBlendFactorAlpha ||
            want.mDestBlendFactorAlpha != cur.mDestBlendFactorAlpha ||
            want.mSeparateBlend != cur.mSeparateBlend)
            db->setBlendblock(want);
    }
    {
        Ogre::HlmsMacroblock macro = *db->getMacroblock();
        const Ogre::CullingMode wantCull = ogreCullOf(resolveCull(cull));
        // Anything that blends must not write depth — it cannot occlude what it
        // is blending over. Modulate blends too even though it ignores alpha.
        const bool wantDepthWrite = !blended && p.alphaMode != PbrAlphaMode::Modulate;
        if (macro.mCullMode != wantCull || macro.mDepthWrite != wantDepthWrite) {
            macro.mCullMode = wantCull;
            macro.mDepthWrite = wantDepthWrite;
            db->setMacroblock(macro);
        }
    }
}

// THE DISTORTION DATABLOCK (POST_LOOKS_SPEC.md §5.2 decision D3).
//
// An HlmsUnlit datablock whose TEXTURE is a screen-space displacement field and
// whose COLOUR ALPHA is the material's own strength — upstream's Distortion
// sample's shape exactly (Tutorial_DistortionGameState.cpp), because the
// arithmetic in the compose quad depends on it:
//
//   * the map goes on texture unit 0, taken from the material's NORMAL slot
//     (bindTrackedTextures does the binding; this only configures the block).
//     A tangent-space normal map IS a displacement field once R and G are
//     remapped from [0,1] to [-1,1], which is why the slot is reused rather
//     than a sixth one invented;
//   * `setUseColour(true)` with alpha = the strength, so the blend below writes
//     `map * strength` into the distortion target;
//   * SRC_ALPHA / ONE_MINUS_SRC_ALPHA over a target cleared to (0.5, 0.5, 0, 0),
//     i.e. "no displacement". Overlapping emitters therefore blend rather than
//     the last one winning, and a zero-strength material writes the clear
//     colour back — which is what makes strength 0 byte-identical;
//   * depth check ON, depth write OFF: haze behind a wall is occluded (the
//     pass borrows the scene's depth buffer), and two hazes do not z-fight.
//
// Nothing else on the material means anything here: there is no lighting, so
// there is no albedo, no metalness, no roughness and no BRDF. The panel hides
// those rows rather than letting a user discover it (PbrMaterial::
// rowsUnusedWhenDistortion).
void OgreScene::applyDistortion(Ogre::HlmsUnlitDatablock *db, const PbrParams &p, FaceCull cull) {
    db->setUseColour(true);
    // The alpha IS the strength. Clamped, not because the shader would break
    // above 1 but because a strength of 40 is not an authoring intent the
    // blend below can represent.
    db->setColour(Ogre::ColourValue(1.0f, 1.0f, 1.0f,
                                    p.alpha < 0.0f ? 0.0f : (p.alpha > 1.0f ? 1.0f : p.alpha)));
    db->setAlphaTest(Ogre::CMPF_ALWAYS_PASS);
    {
        Ogre::HlmsBlendblock want = *db->getBlendblock();
        want.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);
        const Ogre::HlmsBlendblock &cur = *db->getBlendblock();
        if (want.mSourceBlendFactor != cur.mSourceBlendFactor ||
            want.mDestBlendFactor != cur.mDestBlendFactor ||
            want.mSourceBlendFactorAlpha != cur.mSourceBlendFactorAlpha ||
            want.mDestBlendFactorAlpha != cur.mDestBlendFactorAlpha ||
            want.mSeparateBlend != cur.mSeparateBlend)
            db->setBlendblock(want);
    }
    {
        Ogre::HlmsMacroblock macro = *db->getMacroblock();
        const Ogre::CullingMode wantCull = ogreCullOf(resolveCull(cull));
        if (macro.mCullMode != wantCull || macro.mDepthWrite || !macro.mDepthCheck) {
            macro.mCullMode = wantCull;
            macro.mDepthCheck = true;
            macro.mDepthWrite = false;
            db->setMacroblock(macro);
        }
    }
}

// ---- Materials ----
/// DOES THIS SCENE HOLD A PANE (PHOTON-7 10-4 R8: the shadow nodes' transmittance layer is built once one does):
/// a lit material in a pane's mode under alpha 1. Counted over the materials when one changed, never per frame.
bool OgreScene::hasPanes() const {
    if (mPaneMaterials < 0) {
        int n = 0;
        for (const auto &kv : mMaterials)
            if (!kv.second.unlit && isPaneMaterial(kv.second.params.alphaMode, kv.second.params.alpha)) ++n;
        mPaneMaterials = n;
    }
    return mPaneMaterials > 0;
}

bool OgreScene::hasBlended() const {
    if (mBlendedMaterials < 0) {
        int n = 0;
        for (const auto &kv : mMaterials) {
            const PbrAlphaMode m = kv.second.params.alphaMode;
            if (!kv.second.unlit && (m == PbrAlphaMode::Blend || m == PbrAlphaMode::Glass ||
                                     m == PbrAlphaMode::Additive || m == PbrAlphaMode::Refractive))
                ++n;
        }
        mBlendedMaterials = n;
    }
    return mBlendedMaterials > 0;
}

MaterialId OgreScene::createPbrMaterial(const PbrParams &p, MaterialId id) {
    if (hostPosts()) {   // THE HOST'S CREATE (U3 4a): an id it reserves, the create a message
        const MaterialId mid = id ? id : reserveMaterialId();
        postScene([=](OgreScene &s) { return s.createPbrMaterial(p, mid) != 0; });
        return mid;
    }
    if (id && mMaterials.count(id)) { mError = "createPbrMaterial: the id is already a material of this scene"; return 0; }
    mPaneMaterials = -1;   // recounted on its next read (hasPanes, PHOTON-7 10-4 R8)
    mBlendedMaterials = -1;   // (hasBlended, R4)
    JAH_TRY {
        MaterialRec rec;
        rec.params = p;
        // The shading model is honoured AT CREATION, so a scene full of saved
        // Unlit materials builds them in the right family directly instead of
        // creating a Pbs datablock and immediately destroying it.
        if (p.shadingModel == ShadingModel::Unlit ||
            p.shadingModel == ShadingModel::Distortion) {
            const bool distortion = p.shadingModel == ShadingModel::Distortion;
            rec.datablockName = processUniqueName(distortion ? "distort" : "unlitpbr");
            rec.unlit = true;          // no GI, and hlmsFor picks HlmsUnlit
            rec.shadingUnlit = true;   // ...but it is scene geometry, not an overlay
            rec.distortion = distortion;
            auto *hlmsUnlit = static_cast<Ogre::HlmsUnlit *>(
                mRoot->getHlmsManager()->getHlms(Ogre::HLMS_UNLIT));
            auto *db = static_cast<Ogre::HlmsUnlitDatablock *>(hlmsUnlit->createDatablock(
                Ogre::IdString(rec.datablockName), rec.datablockName,
                Ogre::HlmsMacroblock(), Ogre::HlmsBlendblock(), Ogre::HlmsParamVec()));
            if (distortion) applyDistortion(db, p);
            else            applyUnlit(db, p);
            rec.paramsPushed = true;   // the record now matches the live datablock
            if (!id) ++mChangeStats.engineAssignedIds;
            const MaterialId mid = id ? id : reserveMaterialId();   // reserved by the host or here (U3 stage 3)
            mMaterials[mid] = rec;
            return mid;
        }
        rec.datablockName = processUniqueName("pbr");
        rec.refractive = p.alphaMode == PbrAlphaMode::Refractive;
        auto *hlmsPbs = static_cast<Ogre::HlmsPbs *>(mRoot->getHlmsManager()->getHlms(Ogre::HLMS_PBS));
        auto *db = static_cast<Ogre::HlmsPbsDatablock *>(hlmsPbs->createDatablock(
            Ogre::IdString(rec.datablockName), rec.datablockName,
            Ogre::HlmsMacroblock(), Ogre::HlmsBlendblock(), Ogre::HlmsParamVec()));
        // (The unconditional setWorkflow(MetallicWorkflow) that used to sit
        // here is gone: applyPbr owns the workflow now and applies the one the
        // params ask for. Metallic is still what an unauthored PbrParams says,
        // so a datablock born here is what it always was.)
        applyPbr(db, p, mRefractionsActive);
        rec.paramsPushed = true;
        if (Ogre::TextureGpu *rt = reflectionTexFor(rec)) db->setTexture(Ogre::PBSM_REFLECTION, rt);
        markIblMipmapsDirty();
        if (!id) ++mChangeStats.engineAssignedIds;
        const MaterialId mid = id ? id : reserveMaterialId();   // reserved by the host or here (U3 stage 3)
        mMaterials[mid] = rec;
        return mid;
    } JAH_CATCH(mError, 0);
}

bool OgreScene::setPbrMaterial(MaterialId id, const PbrParams &p) {
    if (postScene([=](OgreScene &s) { return s.setPbrMaterial(id, p); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setPbrMaterial");
    auto it = mMaterials.find(id);
    if (it == mMaterials.end()) return false;
    if (isPaneMaterial(it->second.params.alphaMode, it->second.params.alpha) != isPaneMaterial(p.alphaMode, p.alpha))
        mPaneMaterials = -1;   // recounted on its next read (hasPanes, PHOTON-7 10-4 R8)
    if (it->second.params.alphaMode != p.alphaMode) mBlendedMaterials = -1;   // (hasBlended, R4)
    // An OVERLAY unlit material (grid, gizmo, outline) has no PBR parameters at
    // all. A material whose SHADING MODEL is Unlit does — it just renders them
    // through the other family.
    if (it->second.unlit && !it->second.shadingUnlit) {
        mError = "setPbrMaterial: material is unlit"; return false;
    }
    JAH_TRY {
        // p.shadingModel is IGNORED here, by design: a family switch destroys
        // the datablock and re-attaches every renderable, which cannot happen
        // inside a per-frame parameter push. setShadingModel owns it, and the
        // host calls that first (the model term is in PbrParams::operator== so
        // the host's change-guard notices).
        auto *hlms = hlmsFor(it->second);
        auto *raw = hlms->getDatablock(Ogre::IdString(it->second.datablockName));
        if (!raw) return false;
        // IDEMPOTENCY, engine side. The host pushes changed materials every
        // frame and PbrParams::operator== is exactly the "same state?" question
        // (its own contract), so an unchanged push does nothing at all —
        // no const-buffer schedule, no macroblock/blendblock compare, no
        // workflow compare. Every caller inherits it, not just the mirror
        // (which has its own guard). mRefractionsActive is NOT part of the
        // comparison and must not be: setRefractionsActive re-applies the
        // affected datablocks itself, and it is the only thing that can change
        // the answer for a fixed PbrParams.
        if (it->second.paramsPushed && it->second.params == p) return true;
        // SAMPLER STATE LIVES ON THE TEXTURE BINDING, not on the datablock's
        // parameters, so a change to anisotropy or an address mode reaches the
        // GPU only through a re-bind (A-2). Compared BEFORE the record is
        // overwritten, and only re-bound when it actually moved: setTexture
        // rebuilds the datablock's descriptor set.
        const bool samplersMoved =
            it->second.params.anisotropy != p.anisotropy ||
            !std::equal(std::begin(it->second.params.address), std::end(it->second.params.address),
                        std::begin(p.address));
        // THE PROBE CACHE'S MATERIAL INPUT (ENGINE_CACHE_POLICY_SPEC P7). A
        // parameter change on a material that visible geometry wears changes
        // what every reflection probe would capture, so the grid goes stale
        // (it used to be refreshed only by an endless sweep). The fields the
        // VOXELIZER converts — diffuse, emissive, transparency, the roughness (the
        // injection's and the bounce's diffuse albedo read it: PHOTON-WRITER-1), in
        // the metallic workflow the metalness that scales the diffuse lobe
        // (PhotonVoxelMaterial writeRow, VOXEL-METAL-ALBEDO-1), and the specular lobe's
        // inputs of every workflow - kS (the row's weight) and, in the specular
        // workflows, the F0 the IOR or the Fresnel colour sets (PHOTON-4) — additionally
        // move the material generation, which re-voxelizes once when the edit settles.
        {
            const PbrParams &o = it->second.params;
            const auto sameCol = [](const Colour &a, const Colour &b) {
                return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
            };
            const bool voxelInputs = !it->second.paramsPushed ||
                !sameCol(o.albedo, p.albedo) || !sameCol(o.emissive, p.emissive) ||
                o.alpha != p.alpha || o.alphaMode != p.alphaMode || o.workflow != p.workflow ||
                (o.metalness != p.metalness && p.workflow == PbrParams::Workflow::Metallic) ||
                o.roughness != p.roughness || !sameCol(o.specularColour, p.specularColour) ||
                (p.workflow != PbrParams::Workflow::Metallic &&
                 (o.ior != p.ior || !sameCol(o.fresnelColour, p.fresnelColour) ||
                  o.useFresnelColour != p.useFresnelColour || o.separateFresnel != p.separateFresnel));
            mPhoton.noteMaterialChanged(id, voxelInputs);
            // THE LAMP-MAP CACHE'S MATERIAL INPUT (ENGINE_CACHE_POLICY_SPEC §3:
            // "only if it changes depth"). What a caster pass writes depends on
            // the alpha mode (a cutout discards), its cutoff, and which faces
            // are culled — a colour or roughness edit casts the same shadow.
            // (Not on the first push: an Item wearing a material is seen
            // arriving by the caster scan itself, and a walk of every node per
            // material on the load path is exactly the O(materials x nodes)
            // shape the tangent refusal once cost 2.1 s of boot with.)
            //
            // A CUTOUT'S SILHOUETTE ALSO MOVES WITH ITS UVs: the caster pass
            // alpha-tests the albedo map through UV_DIFFUSE and our tiling
            // piece, so the UV transform, the sampler's address modes and the
            // alpha scalar all redraw the holes — when either side is Cutout.
            const bool cutout = o.alphaMode == PbrAlphaMode::Cutout ||
                                p.alphaMode == PbrAlphaMode::Cutout;
            const bool cutoutInputs = cutout &&
                (o.uvScale[0] != p.uvScale[0] || o.uvScale[1] != p.uvScale[1] ||
                 o.uvOffset[0] != p.uvOffset[0] || o.uvOffset[1] != p.uvOffset[1] ||
                 o.uvRotation != p.uvRotation || o.alpha != p.alpha || samplersMoved ||
                 o.uvVelocity[0] != p.uvVelocity[0] || o.uvVelocity[1] != p.uvVelocity[1]);
            // ...AND A PANE's ALPHA IS ITS SHADOW (PHOTON-7 10-4 R8; the fix round's F12 row): the caster writes its 1 - alpha
            // into the transmittance layer, so an alpha edit on either side of a pane redraws the maps holding it (a
            // cached lamp map kept the old transmittance: the alpha drag's shadow stood still)
            const bool paneAlpha = o.alpha != p.alpha &&
                                   (isPaneMaterial(o.alphaMode, o.alpha) || isPaneMaterial(p.alphaMode, p.alpha));
            if (it->second.paramsPushed &&
                (o.alphaMode != p.alphaMode || o.alphaCutoff != p.alphaCutoff || cutoutInputs || paneAlpha))
                noteShadowShapeChanged(id);
        }
        const Ogre::uint8 rqBefore = renderQueueFor(it->second);
        const PbrAlphaMode o0Mode = it->second.params.alphaMode;
        const float o0Alpha = it->second.params.alpha;
        it->second.params = p;
        it->second.paramsPushed = true;
        if (it->second.shadingUnlit) {
            auto *udb = static_cast<Ogre::HlmsUnlitDatablock *>(raw);
            if (it->second.distortion) applyDistortion(udb, p);
            else                       applyUnlit(udb, p);
            if (samplersMoved) bindTrackedTextures(it->second);
            syncCullTwins(it->second);
            return true;   // an unlit material is never refractive
        }
        auto *db = static_cast<Ogre::HlmsPbsDatablock *>(raw);
        // THE REFLECTION-PROBE GATE'S ONE EXPENSIVE EDIT, COUNTED (fork 36162ff37+16d8e29d4
        // (was 0028), round-3 item 9). The gate is a SHADER property, so the three
        // setters that can cross it flush every renderable wearing this
        // datablock when — and only when — the answer CHANGES. That makes an
        // ordinary parameter push free and a crossing push expensive, and the
        // one workflow that crosses repeatedly is a user dragging the Specular
        // Color slider down through black and back: each crossing frame
        // rebuilds. It is bounded (two crossings per drag through zero, and
        // only while the drag is AT black), but "bounded" is a claim, so the
        // engine counts it and `world.giStatus().probeGateCrossings` reports
        // it — which is also how gi.probe_gate proves the other half, that a
        // NON-crossing edit flushes nothing at all.
        const bool wasGated = db->hasZeroSpecularResponse();
        // THE RAY TIER'S TRACED SET READS THE ALPHA TEST (PHOTON_SPEC §7 R1).
        // An alpha-tested datablock is kept OUT of the acceleration structure —
        // every BLAS is opaque and there is no any-hit shader, so a cut-out
        // would intersect as a solid quad — and the tier only re-gathers when
        // the caster-walk epoch moves, so a flip that moved no epoch would
        // leave a STILL scene tracing the old set indefinitely.
        //
        // TODAY THAT CANNOT HAPPEN: the shadow-shape guard above already calls
        // noteShadowShapeChanged for every edit that can reach setAlphaTest
        // (alphaMode, alphaCutoff, the cutout inputs), and that ends
        // in noteShadowScanInput. This line states the same invariant WHERE THE
        // STATE CHANGES instead of inferring it from a parameter list that has
        // to be kept in step with applyPbr: "did the caster shape change" and
        // "did the traced set change" are two questions that merely happen to
        // share an answer today. Derived from the datablock, this one cannot
        // drift. Only the CHANGE is noted; an ordinary push stays free.
        const Ogre::CompareFunction wasAlphaTest = db->getAlphaTest();
        applyPbr(db, p, mRefractionsActive);
        if (wasGated != db->hasZeroSpecularResponse()) mPhoton.countProbeGateCrossing();
        // THE PANE WORD (PHOTON-7 10-4 R7, gpuPaneWordFor): an alpha edit inside one mode moves no queue and
        // flushes no renderable, so the wearers are marked here or their TLAS instances keep the old transmittance.
        const bool paneMoved = isBlendedMode(o0Mode) != isBlendedMode(p.alphaMode) ||
                               (isBlendedMode(p.alphaMode) && o0Alpha != p.alpha);
        if (paneMoved)
            for (auto &kv : mNodes)
                if (kv.second.materialRef == id && kv.second.item) markGpuSlotDirty(kv.second);
        // ...AND THE PANE's CASTER PERMUTATION (PHOTON-7 10-4 R8; the one read's F12): ONE caster shader reads the
        // pane's transmittance from its material, so an alpha edit inside pane-ness re-hashes nothing (an alpha drag
        // compiles no PSO); an edit that makes or unmakes a pane inside one mode (alpha to or from 1) re-hashes its
        // wearers' renderables here (Hlms::calculateHashFor + Renderable::_setHlmsHashes: what a datablock's flush
        // does, through the public door).
        if (paneMoved && isPaneMaterial(o0Mode, o0Alpha) != isPaneMaterial(p.alphaMode, p.alpha))
            for (auto &kv : mNodes) {
                if (kv.second.materialRef != id || !kv.second.item) continue;
                for (size_t i = 0, e = kv.second.item->getNumSubItems(); i < e; ++i) {
                    Ogre::SubItem *sub = kv.second.item->getSubItem(i);
                    Ogre::HlmsDatablock *worn = sub->getDatablock();
                    if (!worn) continue;
                    Ogre::uint32 hash = 0, casterHash = 0;
                    worn->getCreator()->calculateHashFor(sub, hash, casterHash);
                    sub->_setHlmsHashes(hash, casterHash);
                }
            }
        if (wasAlphaTest != db->getAlphaTest()) noteShadowScanInput();
        // An alpha-mode change moves the item between render queues, and the
        // items already exist: re-file them or a material turned refractive
        // keeps rendering in the opaque pass (as plain glass) until something
        // else happens to re-attach it.
        if (samplersMoved) bindTrackedTextures(it->second);
        it->second.refractive = p.alphaMode == PbrAlphaMode::Refractive;
        if (renderQueueFor(it->second) != rqBefore) refileItems(id, it->second);
        syncCullTwins(it->second);
        return true;
    } JAH_CATCH(mError, false);
}

// THE FAMILY SWITCH (HLMS_ADOPTION P4a §6.2). Destroy, recreate in the other
// family, re-attach — and the MaterialId survives, because the host's scene
// refers to it from every node.
bool OgreScene::setShadingModel(MaterialId id, ShadingModel model) {
    if (postScene([=](OgreScene &s) { return s.setShadingModel(id, model); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setShadingModel");
    auto it = mMaterials.find(id);
    if (it == mMaterials.end()) { mError = "setShadingModel: unknown material"; return false; }
    MaterialRec &rec = it->second;
    if (rec.unlit && !rec.shadingUnlit) {
        // Grids, gizmos, wires and the selection outline are unlit as a POLICY;
        // they are not PBR materials and have no shading model to set.
        mError = "setShadingModel: this is an overlay material, not a PBR material";
        return false;
    }
    // THREE families now (POST_LOOKS_SPEC.md §5.2): Lit, Unlit and Distortion.
    // The last two share a datablock TYPE (HlmsUnlit) and nothing else — a
    // distortion item goes to its own render queue, carries its own visibility
    // bit and configures its blocks differently — so the switch is still a full
    // destroy/recreate/re-attach in both directions, and `wantUnlit` below means
    // "in the HlmsUnlit family", not "the Unlit shading model".
    const bool wantDistortion = model == ShadingModel::Distortion;
    const bool wantUnlit = model == ShadingModel::Unlit || wantDistortion;
    if (wantUnlit == rec.shadingUnlit && wantDistortion == rec.distortion)
        return true;   // idempotent, touches nothing

    // RULE 5, and it is a REFUSAL rather than a fallback: HlmsUnlit's
    // calculateHashForPreCreate hard-zeroes Skeleton and BonesPerVertex, so an
    // unlit rigged mesh renders welded to its bind pose — a second, solid body
    // standing where the character used to be, with no error anywhere. The
    // outline path solved the same problem by staying on HlmsPbs
    // (createOutlineMaterial); a USER material cannot, because unlit is the
    // thing being asked for.
    //
    // The test is the NODE's live skeleton, not "the mesh has a rig bound":
    // several nodes may share one mesh and only some of them attach it through
    // attachSkinnedMesh, and an unrigged node using rigged GEOMETRY has nothing
    // to lose here.
    // (Distortion is in the same family and inherits the same refusal — a rigged
    // haze volume would write its displacement at the bind pose.)
    if (wantUnlit) {
        for (const auto &kv : mNodes) {
            if (kv.second.materialRef != id) continue;
            if (hasSkeleton(kv.first)) {
                mError = "setShadingModel: the Unlit shading model cannot skin, and this "
                         "material is used by a rigged mesh (it would render at its bind "
                         "pose) — remove the rig or use a different material";
                return false;
            }
        }
    }

    JAH_TRY {
        // BEFORE the datablock pointer dies: the GI material store keys its
        // conversions by raw datablock pointer, so the dying one is EVICTED by
        // name (a recycled address would alias, and the store's in-place refresh
        // would read freed memory).
        // (the list gets the wearers' box, the voxeliser "somewhere": PHOTON-7 stage 3's read F3)
        {
            Ogre::Aabb wearers = Ogre::Aabb::BOX_NULL;
            for (const auto &kv : mNodes)
                if (kv.second.materialRef == id && kv.second.item) wearers.merge(kv.second.item->getWorldAabbUpdated());
            invalidateGiCachesListed(wearers);
        }
        mPhoton.noteGiDatablockDied(hlmsFor(rec)->getDatablock(Ogre::IdString(rec.datablockName)));

        // Remember who was rendering with this material, then take the
        // renderables down. attachMesh below rebuilds each one from scratch,
        // which is also what re-applies the render-queue and GI-visibility
        // rules for the NEW family.
        std::vector<std::pair<NodeId, MeshId>> attached;
        for (auto &kv : mNodes) {
            if (kv.second.materialRef != id || !kv.second.meshRef) continue;
            attached.emplace_back(kv.first, kv.second.meshRef);
            detachItem(kv.first, kv.second);
        }

        // Its CULL TWINS first (the Items wearing them were just detached): a twin
        // is a datablock of the OLD family, and attachMesh below makes each one
        // the re-attached nodes still ask for anew, in the new family.
        destroyCullTwins(rec);
        Ogre::Hlms *oldHlms = hlmsFor(rec);
        if (Ogre::HlmsDatablock *old = oldHlms->getDatablock(Ogre::IdString(rec.datablockName))) {
            forgetDecodeTwinOf(old);   // its decode twin dies first (HlmsAtom.h)
            oldHlms->destroyDatablock(Ogre::IdString(rec.datablockName));
        }

        // A FRESH NAME, not the old one reused. Datablock names are IdStrings
        // in a per-Hlms registry and also key the shader cache's per-datablock
        // state; minting a new one makes "this name, in this family, means this
        // content" true by construction instead of relying on destroy/create
        // ordering inside one frame.
        rec.shadingUnlit = wantUnlit;
        // A family switch rebuilds the datablock every item wears: a different
        // caster pass (lamp-map cache — the items keep their Item pointers, so
        // the scan cannot see it on its own).
        noteShadowShapeChanged(id);
        rec.unlit = wantUnlit;
        rec.distortion = wantDistortion;
        rec.pbsBacked = false;
        rec.refractive = !wantUnlit && rec.params.alphaMode == PbrAlphaMode::Refractive;
        rec.datablockName = processUniqueName(wantDistortion ? "distort"
                                                            : (wantUnlit ? "unlitpbr" : "pbr"));
        rec.params.shadingModel = model;

        if (wantUnlit) {
            auto *hlmsUnlit = static_cast<Ogre::HlmsUnlit *>(
                mRoot->getHlmsManager()->getHlms(Ogre::HLMS_UNLIT));
            auto *db = static_cast<Ogre::HlmsUnlitDatablock *>(hlmsUnlit->createDatablock(
                Ogre::IdString(rec.datablockName), rec.datablockName,
                Ogre::HlmsMacroblock(), Ogre::HlmsBlendblock(), Ogre::HlmsParamVec()));
            if (wantDistortion) applyDistortion(db, rec.params);
            else                applyUnlit(db, rec.params);
        } else {
            auto *hlmsPbs = static_cast<Ogre::HlmsPbs *>(
                mRoot->getHlmsManager()->getHlms(Ogre::HLMS_PBS));
            auto *db = static_cast<Ogre::HlmsPbsDatablock *>(hlmsPbs->createDatablock(
                Ogre::IdString(rec.datablockName), rec.datablockName,
                Ogre::HlmsMacroblock(), Ogre::HlmsBlendblock(), Ogre::HlmsParamVec()));
            // The workflow rides rec.params through applyPbr (see there): a
            // family switch back to Lit restores the authored workflow, not
            // an unconditional Metallic.
            applyPbr(db, rec.params, mRefractionsActive);
            if (Ogre::TextureGpu *rt = reflectionTexFor(rec)) db->setTexture(Ogre::PBSM_REFLECTION, rt);
            markIblMipmapsDirty();
        }
        // The maps the host already pushed are the host's state, not the
        // datablock's: re-bind them or a switch would silently strip every
        // texture until something happened to push them again.
        //
        // AND THE RECORD IS RESET FIRST. The datablock this rebinds into is a
        // BRAND NEW, BLANK one — the family switch destroyed the old — so the
        // "what did I last write" guard is stale by construction here, and
        // trusting it would skip every slot and leave the new material
        // textureless. The one place that must defeat the guard.
        rec.bound.everBound = false;
        bindTrackedTextures(rec);
        // ...and the same for a generated piece: the new datablock is a blank
        // one, so a graph material that took a detour through Unlit would come
        // back rendering its plain PBR surface with no error anywhere.
        bindTrackedPieces(rec);

        for (const auto &na : attached) attachMesh(na.first, na.second, id);
        return true;
    } JAH_CATCH(mError, false);
}

std::string OgreScene::dumpMaterial(MaterialId id) const {
    JAH_SYNC_GETTER("Scene::dumpMaterial");
    auto it = mMaterials.find(id);
    if (it == mMaterials.end()) { mError = "dumpMaterial: unknown material"; return {}; }
    JAH_TRY {
        auto *hlms = hlmsFor(it->second);
        auto *db = hlms->getDatablock(Ogre::IdString(it->second.datablockName));
        if (!db) { mError = "dumpMaterial: the material has no datablock"; return {}; }
        // A null listener is fine — HlmsJson substitutes its own default
        // (OgreHlmsJson.cpp:147-153). This reads the LIVE datablock, so what
        // comes back is the state after every clamp, guard and idempotency
        // rule in applyPbr, which is the entire point of the verb.
        Ogre::HlmsJson json(mRoot->getHlmsManager(), nullptr);
        Ogre::String out;
        json.saveMaterial(db, out, Ogre::BLANKSTRING);
        return std::string(out.c_str());
    } JAH_CATCH(mError, {});
}

// ---- Generated shader pieces (HLMS_ADOPTION P5) ----
//
// A "custom piece" is a fragment of the backend's own shader language spliced
// into ONE datablock's generated shader at a named hook. It is the mechanism
// the shader graph needs and the CPU baker cannot be: a bake freezes time, has
// a resolution, and cannot move a vertex at all.
//
// Two rules make this safe to hand a generator:
//   * A material with NO piece is unaffected, bit for bit. The backend only
//     sets its `_DatablockCustomPieceShaderName*` property when the datablock
//     carries a piece id, and only parses when that property is set — so every
//     material in the tree that never calls this generates exactly the source
//     it generated before the verb existed.
//   * The piece REGISTRY IS KEYED BY FILE NAME (an IdString hash of it), not by
//     path, and re-registering one name with different content is a hard throw
//     from the backend. The same trap the IES profile loader documents, with a
//     stricter failure mode. We do not guard it with a clash test the way
//     OgreLights does; we ask callers to name pieces by a hash of their
//     CONTENT, which makes "same name, different content" impossible instead of
//     merely detected. The generator does exactly that.
static Ogre::CustomPieceStage::CustomPieceStage ogrePieceStage(CustomPieceStage stage) {
    return stage == CustomPieceStage::VertexPreTransform ? Ogre::CustomPieceStage::VertexShader
                                                         : Ogre::CustomPieceStage::PixelShader;
}

bool OgreScene::setMaterialCustomPiece(MaterialId id, const std::string &path,
                                       CustomPieceStage stage) {
    if (postScene([=](OgreScene &s) { return s.setMaterialCustomPiece(id, path, stage); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setMaterialCustomPiece");
    auto it = mMaterials.find(id);
    if (it == mMaterials.end()) { mError = "setMaterialCustomPiece: unknown material"; return false; }
    MaterialRec &rec = it->second;
    // The Unlit family runs a different template with a different pixel-data
    // structure; a piece written against the PBR surface would not compile
    // there, and a shader that does not compile takes the whole frame with it.
    // The BINDING IS KEPT in the record either way, so a material that goes
    // Unlit and comes back gets its piece again (setShadingModel re-applies).
    const size_t slot = stage == CustomPieceStage::VertexPreTransform ? 1u : 0u;
    if (rec.unlit) {
        rec.customPiece[slot] = path;
        mError = "setMaterialCustomPiece: the Unlit shading model has no PBR surface for a "
                 "generated piece to write to; the binding is remembered and applies again "
                 "if the material returns to Lit";
        return false;
    }
    JAH_TRY {
        auto *db = static_cast<Ogre::HlmsPbsDatablock *>(
            hlmsFor(rec)->getDatablock(Ogre::IdString(rec.datablockName)));
        if (!db) { mError = "setMaterialCustomPiece: the material has no datablock"; return false; }
        if (path.empty()) {
            db->setCustomPieceFile(Ogre::BLANKSTRING, Ogre::BLANKSTRING, ogrePieceStage(stage));
            if (slot == 1u && !rec.customPiece[slot].empty()) noteShadowShapeChanged(id);
            rec.customPiece[slot].clear();
            applyClockProperty(db, rec.params);
            syncCullTwins(rec);
            return true;
        }
        const size_t sep = path.find_last_of("/\\");
        const std::string dir  = sep == std::string::npos ? "." : path.substr(0, sep);
        const std::string file = sep == std::string::npos ? path : path.substr(sep + 1);
        Ogre::ResourceGroupManager &rgm = Ogre::ResourceGroupManager::getSingleton();
        static const char *kGroup = "Jahshaka";
        if (!rgm.resourceGroupExists(kGroup)) rgm.createResourceGroup(kGroup, false);
        if (!mPieceDirs.count(dir)) {
            rgm.addResourceLocation(dir, "FileSystem", kGroup, false);
            mPieceDirs.insert(dir);
        }
        if (!rgm.resourceExists(kGroup, file)) {
            mError = "setMaterialCustomPiece: piece file not found: " + path;
            return false;
        }
        // Throws (and is caught below) when this NAME was already registered
        // with different content — see the header comment. Also flushes the
        // material's renderables, which is what makes the new shader take.
        db->setCustomPieceFile(file, kGroup, ogrePieceStage(stage));
        const bool pieceChanged = rec.customPiece[slot] != path;
        rec.customPiece[slot] = path;
        applyClockProperty(db, rec.params);
        // A VERTEX piece moves vertices, so it is a caster-shape input; while
        // it stays bound the scan treats the material's items as deforming.
        if (pieceChanged && slot == 1u) noteShadowShapeChanged(id);
        // A generated piece changes what the surface looks like, so it is a
        // probe input (P7); the voxelizer never runs the piece.
        if (pieceChanged) mPhoton.noteMaterialChanged(id, false);
        syncCullTwins(rec);
        return true;
    } JAH_CATCH(mError, false);
}

/// The scroll offset at shader time `t`: velocity x t, WRAPPED to [0, 1) in
/// double so a long session never loses the texture's precision (the maps
/// repeat, so a whole-unit shift is no shift).
static Ogre::Vector4 scrollUserValue(const PbrParams &p, float t) {
    auto wrap = [](double v) { return v - std::floor(v); };
    return Ogre::Vector4(p.uvVelocity[0], p.uvVelocity[1],
                         Ogre::Real(wrap(double(p.uvVelocity[0]) * double(t))),
                         Ogre::Real(wrap(double(p.uvVelocity[1]) * double(t))));
}

void OgreScene::applyScrollOffsets() {
    for (auto &kv : mMaterials) {
        MaterialRec &rec = kv.second;
        const PbrParams &p = rec.params;
        if (rec.unlit || (p.uvVelocity[0] == 0.0f && p.uvVelocity[1] == 0.0f)) continue;
        const Ogre::Vector4 v = scrollUserValue(p, mShaderTime);
        Ogre::Hlms *hlms = hlmsFor(rec);
        if (auto *db = hlms->getDatablock(Ogre::IdString(rec.datablockName)))
            static_cast<Ogre::HlmsPbsDatablock *>(db)->setUserValue(2, v);
        for (CullTwin &t : rec.cullTwins) {
            if (t.datablockName.empty()) continue;
            if (auto *db = hlms->getDatablock(Ogre::IdString(t.datablockName)))
                static_cast<Ogre::HlmsPbsDatablock *>(db)->setUserValue(2, v);
        }
    }
}

void OgreScene::setShaderTime(float seconds) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    if (postScene([=](OgreScene &s) { s.setShaderTime(seconds); return true; })) return;
    // (REDS-C8 ruling 17'' (b): a CLOCKED material - a UV scroll, or a generated piece that reads the clock
    // (applyClockProperty) - moves the picture whenever the clock moves; no reflection ray reads the clock)
    if (seconds != mShaderTime)
        for (const auto &kv : mMaterials) {
            const MaterialRec &rec = kv.second;
            const bool scroll = !rec.unlit && (rec.params.uvVelocity[0] != 0.0f || rec.params.uvVelocity[1] != 0.0f);
            if (scroll || !rec.customPiece[0].empty() || !rec.customPiece[1].empty()) {
                noteRasterChange();
                break;
            }
        }
    mShaderTime = seconds;
    // THE SCROLLING MAPS (TORNADO-1) take the clock as a per-material OFFSET:
    // an alpha-tested caster's pixel shader has no pass buffer to read it from.
    applyScrollOffsets();
    // Read by FogHlmsListener::preparePassBuffer, on the render thread, once
    // per pass. Nothing is flushed and nothing recompiles — the value lands in
    // the pass constant buffer the next time one is built.
    FogHlmsListener::setSceneTime(mSceneMgr, seconds);
}

float OgreScene::shaderTime() const { return mShaderTime; }

// OUR OWN datablock properties, and the isolation contract in one function:
// `jah_shader_clock` is what our Hlms library gates the pass-buffer clock
// declaration on, so a material that reads no clock declares nothing, reads
// nothing, and produces byte-identical shader source to a build in which none
// of this existed — set when it carries a generated piece (either stage).
// `jah_uv_scroll` (TORNADO-1) is set when it scrolls its maps: the UV macro
// adds the per-frame scroll offset in userValue[2].zw. The pieces are read off the
// DATABLOCK, not the record, so this answers for a cull twin exactly as for
// its master — and it runs at the end of every applyPbr, so a velocity edit
// lands its property in the same push.
void OgreScene::applyClockProperty(Ogre::HlmsPbsDatablock *db, const PbrParams &p) {
    bool piece = false;
    for (size_t s = 0; s < Ogre::CustomPieceStage::NumCustomPieceStages; ++s)
        if (db->getCustomPieceFileIdHash(Ogre::CustomPieceStage::CustomPieceStage(s))) piece = true;
    const bool scroll = p.uvVelocity[0] != 0.0f || p.uvVelocity[1] != 0.0f;
    Ogre::HlmsDatablock::CustomPropertyVec props;
    if (piece) props.emplace_back("jah_shader_clock", 1);
    if (scroll) props.emplace_back("jah_uv_scroll", 1);
    const Ogre::HlmsDatablock::CustomPropertyVec &current = db->getCustomProperties();
    bool same = current.size() == props.size();
    for (size_t i = 0; same && i < props.size(); ++i)
        same = current[i].keyName == props[i].keyName && current[i].value == props[i].value;
    if (same) return;   // setCustomProperties flushes renderables: idempotent or nothing
    db->setCustomProperties(props, true);
}

void OgreScene::bindTrackedPieces(const MaterialRec &rec) {
    if (rec.unlit) return;
    auto *db = static_cast<Ogre::HlmsPbsDatablock *>(
        hlmsFor(rec)->getDatablock(Ogre::IdString(rec.datablockName)));
    if (db) bindTrackedPiecesInto(rec, db);
}

void OgreScene::bindTrackedPiecesInto(const MaterialRec &rec, Ogre::HlmsPbsDatablock *db) {
    if (rec.unlit || !db) return;
    for (size_t slot = 0; slot < 2; ++slot) {
        const Ogre::CustomPieceStage::CustomPieceStage stage =
            ogrePieceStage(slot == 1 ? CustomPieceStage::VertexPreTransform
                                     : CustomPieceStage::PixelPreLights);
        if (rec.customPiece[slot].empty()) {
            // A piece the record no longer carries leaves a CULL TWIN too (a blank
            // master datablock has none to clear; the guard keeps it free).
            if (db->getCustomPieceFileIdHash(stage))
                db->setCustomPieceFile(Ogre::BLANKSTRING, Ogre::BLANKSTRING, stage);
            continue;
        }
        const std::string &path = rec.customPiece[slot];
        const size_t sep = path.find_last_of("/\\");
        const std::string file = sep == std::string::npos ? path : path.substr(sep + 1);
        db->setCustomPieceFile(file, "Jahshaka", stage);   // Ogre's own setter is idempotent
    }
    applyClockProperty(db, rec.params);
}

bool OgreScene::destroyMaterial(MaterialId id) {
    if (postScene([=](OgreScene &s) { return s.destroyMaterial(id); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::destroyMaterial");
    auto it = mMaterials.find(id);
    if (it == mMaterials.end()) return false;
    mPaneMaterials = -1;   // recounted on its next read (hasPanes, PHOTON-7 10-4 R8)
    mBlendedMaterials = -1;   // (hasBlended, R4)
    JAH_TRY {
        // WHAT A DYING MATERIAL COSTS THE VOLUME IS THE GEOMETRY THAT WORE IT
        // (MATERIAL-SWAP-GI-1). This used to invalidate the GI caches with no
        // box, unconditionally — and a material nobody wears any more changes
        // no voxel at all: the mirror reclaims a node's previous material the
        // frame after a swap, so every hover preview paid a whole-chain
        // re-voxelisation twice for two datablocks that were not in the volume.
        // Items that DO wear it leave the volume here, so their boxes are what
        // owes a rebuild. The by-pointer alias guard (noteGiDatablockDied) is
        // independent of that and stays unconditional.
        bool anyWorn = false;
        for (auto &kv : mNodes) {
            if (kv.second.materialRef != id) continue;
            anyWorn = true;
            if (kv.second.item && !it->second.unlit) {
                Ogre::Aabb box = kv.second.item->getWorldAabbUpdated();
                invalidateGiCaches(&box);
            }
            detachItem(kv.first, kv.second);
        }
        (void)anyWorn;   // worn by nothing: nothing in the volume changed
        Ogre::Hlms *hlms = hlmsFor(it->second);
        destroyCullTwins(it->second);   // unworn now (detached above); before their master
        Ogre::HlmsDatablock *dying = hlms->getDatablock(Ogre::IdString(it->second.datablockName));
        mPhoton.noteGiDatablockDied(dying);   // evicted from the voxelisers' caches (fork ad452604a+0338ca7f2+c4c80b5f7 (was 0081))
        forgetDecodeTwinOf(dying);    // its decode twin dies first (HlmsAtom.h)
        if (dying) hlms->destroyDatablock(Ogre::IdString(it->second.datablockName));
        mMaterials.erase(it);
        markIblMipmapsDirty();   // its env cube may have been the scene's longest chain
        return true;
    } JAH_CATCH(mError, false);
}

bool OgreScene::attachMesh(NodeId id, MeshId meshId, MaterialId matId) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    if (postScene([=](OgreScene &s) { return s.attachMesh(id, meshId, matId); })) return true;
    auto nit = mNodes.find(id); auto mit = mMeshes.find(meshId); auto tit = mMaterials.find(matId);
    if (nit == mNodes.end()) { mError = "attachMesh: unknown node"; return false; }
    if (mit == mMeshes.end()) { mError = "attachMesh: unknown mesh"; return false; }
    if (tit == mMaterials.end()) { mError = "attachMesh: unknown material"; return false; }
    JAH_TRY {
        Node &n = nit->second;
        noteRasterChange();   // (REDS-C8 ruling 17'' (b): an item enters the picture)
        // A TRUE MEANS NO ERROR (SCRIPT-IN-ENGINE-1 2e e1, the audit's C2): the old item's detach can leave the error
        // of an Ogre exception its helpers caught (disarmReflector, unshareFollower: JAH_CATCH(mError, )) - then the
        // attach answers false in those words, never true with an error left
        const std::string beforeDetach = mError;
        detachItem(id, n);
        if (mError != beforeDetach) return false;
        // THE ITEM IS BORN IN ITS NODE'S CLASS (SCENEGRAPH_SPEC §6 rule 3):
        // SceneNode::attachObject THROWS when the object's static flag and the
        // node's disagree, and the document marks never-moving geometry
        // SCENE_STATIC before the mirror ever gets here. Reading the node
        // rather than hard-coding SCENE_DYNAMIC is the whole of the engine's
        // part in static subtrees.
        const Ogre::SceneMemoryMgrTypes cls =
            n.node && n.node->isStatic() ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC;
        // TANGENT REFUSAL (MATERIAL_GAPS_SPEC I-6), O(1) and once per attach.
        // A datablock with ANY normal map — base or detail — makes
        // calculateHashForPreCreate THROW on a renderable with no tangents
        // (OgreHlmsPbs.cpp:958-966) at first draw, which loses the WHOLE FRAME,
        // not one object. buildMeshV2 generates tangents for every mesh it
        // uploads when the source has none (OgreMesh.cpp:241-267), so this
        // cannot fire today; it is here so that a mesh path which ever stops
        // generating them says so by name instead of black-framing.
        if (!mit->second.hasTangents && materialUsesNormalMap(tit->second)) {
            mError = "attachMesh: mesh '" + mit->second.name +
                     "' has no tangents and material " + std::to_string(matId) +
                     " binds a normal map (the renderer throws at first draw, "
                     "losing the whole frame)";
            return false;
        }
        n.item = mSceneMgr->createItem(mit->second.mesh, cls);
        ++mChangeStats.itemsCreated;
        recountNode(n);
        wearDatablock(n.item, wornDatablock(n, tit->second));   // the node's cull (CULL-MODE-2)
        // A REBUILT ITEM IS A NEW CASTER SHAPE (lamp-map cache): a mesh or
        // material swap detaches and recreates in this one call, and the
        // allocator routinely hands the new Item the freed one's address — same
        // pointer, same bounds, same channels — so the caster scan cannot tell
        // on its own that a cutout just landed on a quad. Said here.
        markShadowShapeDirty(n);
        indexItemNode(n);   // the item walk's index (walkItems)
        n.gpuMeshSlot = acquireGpuMesh(mit->second);   // the GPU scene's mesh table
        // Only lit (PBR) surfaces participate in GI; unlit overlays, wires and
        // line meshes must neither bounce nor occlude the radiosity rays.
        n.item->setVisibilityFlags(
            itemVisibilityFlags(n, tit->second.unlit, tit->second.distortion));
        // LIGHTING CHANNELS: the Item is BORN with Ogre's all-ones default, so
        // this only matters for a node whose mask was set before its geometry
        // arrived — or whose Item this very call is REBUILDING after a material
        // swap. Without it a masked object silently goes back to being lit by
        // everything the moment its material changes.
        n.item->setLightMask(n.lightMask);
        // PER-OBJECT SHADOW CASTING, re-applied for the same reason: a rebuilt
        // Item is born casting (Scene::setNodeCastShadow).
        applyNodeCasterBit(n);   // castShadow AND a caster channel (SHADOW-FIT-1)
        // A REBUILT ITEM'S FLAGS WORD IS NEW (U0 3b, the seams that must mark): indexItemNode marks a NEWBORN slot only
        // (it returns early for an indexed node), so the rebuild's visibility flags, light mask and caster bit above
        // would reach the GPU table only through a scan noticing. Marked here, at the write.
        markGpuSlotDirty(n);
        // Render-queue policy (POST_CHAIN_SPEC.md §6): on-top overlays go in the
        // chain's overlay pass, refractive items in its refraction pass, and
        // everything else stays on Ogre's default queue.
        n.item->setRenderQueueGroup(renderQueueFor(tit->second));
        fileSubGroup(n, tit->second);   // the stated draw order survives the rebuilt Item (GIZMO-ORDER-1)
        n.node->attachObject(n.item);
        // A NODE THAT IS HIDDEN STAYS HIDDEN when it is given geometry:
        // SceneNode::setVisible only walks the objects attached AT THE TIME, so
        // an Item created now is born visible on an invisible node (found with
        // SMOKE_FIX S12; the GI half of the same question is in
        // itemVisibilityFlags).
        if (!n.shown) n.item->setVisible(false);
        // A static Item is not in the per-frame bounds list: without this its
        // world AABB stays at its birth value and it is culled (and picked)
        // wrong. The manager batches the dirty per frame.
        if (cls == Ogre::SCENE_STATIC) mSceneMgr->notifyStaticAabbDirty(n.item);
        n.meshRef = meshId; n.materialRef = matId;
        // New lit geometry must join the voxel volume / next trace; unlit
        // overlays (outlines, wires) never participate in GI.
        // (the list gets the item's box, the voxeliser "somewhere": PHOTON-7 stage 3's read F3)
        if (!tit->second.unlit) invalidateGiCachesListed(n.item->getWorldAabbUpdated());
        // An UNLIT item the probes capture (kVisibleBit, RQ inside the probe
        // face's range): arriving is a probe input only (P7). Overlays at RQ
        // 210+ (gizmos, outlines) and helpers fail probeSeesItem.
        else if (probeSeesItem(n)) staleProbeGrid(GiStaleReason::Moved);
        // A reflector node whose mesh was swapped keeps its flag (detachItem
        // above only disarmed the dead Item) — re-derive the plane from the new
        // geometry. A failure here is not fatal to attachMesh: the node simply
        // stops reflecting - the REFLECTOR's state (the published facts' arms,
        // rebuildFacts), never attachMesh's error: TRUE LEAVES NO ERROR
        // (SCRIPT-IN-ENGINE-1 2e e1: an accepted message that left one is a
        // published refusal, OgreEngine::applySceneMessage).
        if (mReflectors.count(id)) {
            const std::string before = mError;
            if (!armReflector(id, n)) mError = before;
        }
        return true;
    } JAH_CATCH(mError, false);
}

// A MATERIAL SWAP ON A LIVE ITEM (MATERIAL-SWAP-GI-1). attachMesh is detach +
// create + a box-less invalidateGiCaches ("new lit geometry must join the
// volume"), and under the cascade chain a box-less invalidation is every
// cascade, one per frame — which is what a hover preview cost twice per object
// crossed (ledger §804-§805). Here nothing is created and nothing dies: the Item
// changes its datablock, the rules a material decides for it are re-derived,
// and the volume owes a re-voxelisation of THIS ITEM'S BOX only.
bool OgreScene::setNodeMaterial(NodeId id, MaterialId matId) {
    if (postScene([=](OgreScene &s) { return s.setNodeMaterial(id, matId); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setNodeMaterial");
    auto nit = mNodes.find(id); auto tit = mMaterials.find(matId);
    if (nit == mNodes.end()) { mError = "setNodeMaterial: unknown node"; return false; }
    if (tit == mMaterials.end()) { mError = "setNodeMaterial: unknown material"; return false; }
    Node &n = nit->second;
    if (!n.item || !n.meshRef) { mError = "setNodeMaterial: the node carries no mesh"; return false; }
    if (n.materialRef == matId) return true;
    noteRasterChange();   // (REDS-C8 ruling 17'' (b): a material swapped - a helper's included)
    auto mit = mMeshes.find(n.meshRef);
    auto oit = mMaterials.find(n.materialRef);
    if (mit == mMeshes.end() || oit == mMaterials.end()) {
        mError = "setNodeMaterial: the item's mesh or material is gone — re-attach";
        return false;
    }
    MaterialRec &rec = tit->second;
    const MaterialRec &old = oit->second;
    // A family crossing is a different KIND of renderable (its own queue, its
    // own visibility bit, its own blocks — setShadingModel has the story) and
    // takes the full re-attach, as it always did.
    if (rec.unlit != old.unlit || rec.distortion != old.distortion) {
        mError = "setNodeMaterial: the swap crosses a shading family — re-attach";
        return false;
    }
    if (!mit->second.hasTangents && materialUsesNormalMap(rec)) {
        mError = "setNodeMaterial: mesh '" + mit->second.name +
                 "' has no tangents and material " + std::to_string(matId) +
                 " binds a normal map";
        return false;
    }
    JAH_TRY {
        // THE MIRROR CARES ABOUT ONE THING A SWAP CAN MOVE: whether the worn
        // datablock is two-sided (the refusal). Read before and after; only a
        // change re-derives the reflector — an ordinary swap leaves it armed.
        const bool reflector = mReflectors.count(id) != 0;
        const bool wasTwoSided = reflector && planar::isTwoSided(n.item);
        // WHAT THE VOXELS' COVERAGE READS OF A WORN DATABLOCK (MATERIAL-SWAP-1 stage 4): the voxeliser covers a piece by
        // its area x saturate(the row's alpha x the diffuse map's alpha) (Voxelizer_piece_cs.any, the coverage), the row's
        // alpha the transparency or 0 for an additive blend (PhotonVoxelMaterial.cpp), each side its own where the cull
        // is none. A swap between two that read alike moves no occluder: a Material region (its own bricks); any other
        // swap is an Edit's (the occlusion reach).
        struct Coverage {
            float transparency = 1.0f;
            int mode = 0, cull = 0;
            bool additive = false;
            const void *alphaMap = nullptr;
            bool operator==(const Coverage &o) const {
                return transparency == o.transparency && mode == o.mode && cull == o.cull && additive == o.additive &&
                       alphaMap == o.alphaMap;
            }
        };
        const auto coverageOf = [](const Ogre::SubItem *sub) {
            Coverage c;
            const Ogre::HlmsDatablock *db = sub->getDatablock();
            c.cull = int(db->getMacroblock()->mCullMode);
            if (db->getCreator()->getType() == Ogre::HLMS_PBS) {
                const auto *pbs = static_cast<const Ogre::HlmsPbsDatablock *>(db);
                c.transparency = pbs->getTransparency();
                c.mode = int(pbs->getTransparencyMode());
                c.additive = pbs->getTransparencyMode() != Ogre::HlmsPbsDatablock::None &&
                             pbs->getBlendblock()->mDestBlendFactor == Ogre::SBF_ONE;
                c.alphaMap = pbs->getTexture(Ogre::PBSM_DIFFUSE);
            }
            return c;
        };
        const Coverage before = coverageOf(n.item->getSubItem(0));
        wearDatablock(n.item, wornDatablock(n, rec));   // the node's cull; the old twin may be free
        const bool sameCoverage = before == coverageOf(n.item->getSubItem(0));
        markShadowShapeDirty(n);
        n.item->setVisibilityFlags(itemVisibilityFlags(n, rec.unlit, rec.distortion));
        nameForGeomSig(n);   // its GI channel may have changed: the signature re-reads it (U4 stage 3)
        n.item->setRenderQueueGroup(renderQueueFor(rec));
        fileSubGroup(n, rec);   // on-top or not, blended or not: the new material decides (GIZMO-ORDER-1)
        markGpuSlotDirty(n);   // its flags word and its queue just changed
        n.materialRef = matId;
        // THE SWAP CONVERTS IN ITS OWN FRAME (MATERIAL-SWAP-1 stage 4): the slot queued here, at the drain, is converted
        // by this frame's prepare (PhotonComponent::convertPendingMaterials) before the frame's compose - which then
        // writes the new material's row word, never a row-less one (the compose's own queue is a frame late)
        if (n.itemSlot != size_t(-1)) mPhoton.queueMaterialSlot(uint32_t(n.itemSlot));
        if (!rec.unlit) {
            // The voxels inside this box hold the old albedo — only the cascades
            // the box reaches owe a rebuild (G1); a Material region where the coverage is kept.
            Ogre::Aabb box = n.item->getWorldAabbUpdated();
            mPhoton.invalidateGiCaches(&box, true, sameCoverage ? GiRegionKind::Material : GiRegionKind::Edit);
        } else if (probeSeesItem(n)) {
            staleProbeGrid(GiStaleReason::Moved);
        }
        if (reflector && planar::isTwoSided(n.item) != wasTwoSided)
            rederiveReflector(id, n);   // the worn datablock's cull moved across the refusal
        return true;
    } JAH_CATCH(mError, false);
}

// THE STATED DRAW ORDER (GIZMO-ORDER-1). Two on-top parts at one depth pass the
// overlay pass's LESS_EQUAL test both, so the one drawn last shows; inside a queue
// Ogre draws in its sort key's order, and for two parts of one material family that
// key differs first in the VAO's render-queue id, a count of every vertex array the
// process made (OgreVulkanVaoManager.cpp:1989-1997). The sub-group is the key's top
// field and the engine's one ordering tool (the sky's, OgreSky.cpp:1470): a stated
// order put there decides the tie, whatever was created before.
Ogre::uint8 OgreScene::subGroupFor(const Node &n, const MaterialRec &m) {
    if (!m.onTop) return 0;
    return m.blended ? kOverlayBlendedSubGroup : n.drawOrder;
}

void OgreScene::fileSubGroup(Node &n, const MaterialRec &m) {
    if (!n.item) return;
    const Ogre::uint8 sub = subGroupFor(n, m);
    for (size_t i = 0, e = n.item->getNumSubItems(); i < e; ++i)
        n.item->getSubItem(i)->setRenderQueueSubGroup(sub);
}

bool OgreScene::setNodeDrawOrder(NodeId id, unsigned order) {
    if (postScene([=](OgreScene &s) { return s.setNodeDrawOrder(id, order); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setNodeDrawOrder");
    auto nit = mNodes.find(id);
    if (nit == mNodes.end()) { mError = "setNodeDrawOrder: unknown node " + std::to_string(id); return false; }
    if (order > kMaxNodeDrawOrder) {
        mError = "setNodeDrawOrder: order " + std::to_string(order) + " is past " + std::to_string(kMaxNodeDrawOrder) +
                 " (the sub-group above it is the blended on-top parts')";
        return false;
    }
    Node &n = nit->second;
    auto mit = n.item ? mMaterials.find(n.materialRef) : mMaterials.end();
    if (mit == mMaterials.end() || !mit->second.onTop) {
        mError = "setNodeDrawOrder: node " + std::to_string(id) +
                 " carries no on-top part (a stated draw order is a law of on-top parts)";
        return false;
    }
    if (mit->second.blended) {
        mError = "setNodeDrawOrder: node " + std::to_string(id) + " is blended (a blended item is ordered by depth)";
        return false;
    }
    if (n.drawOrder != static_cast<Ogre::uint8>(order)) noteRasterChange();   // (REDS-C8 ruling 17'' (b))
    n.drawOrder = static_cast<Ogre::uint8>(order);
    fileSubGroup(n, mit->second);
    return true;
}

bool OgreScene::detachMesh(NodeId id) {
    if (postScene([=](OgreScene &s) { return s.detachMesh(id); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::detachMesh");
    auto it = mNodes.find(id);
    if (it == mNodes.end()) return false;
    JAH_TRY { detachItem(id, it->second); return true; } JAH_CATCH(mError, false);
}

// ---- Textures ----
std::string OgreScene::textureKey(const std::string &path, bool decal, DecalMap kind,
                                  bool srgb) {
    // Decal slices: the POOL's format is fixed per kind (OgreDecals.cpp), so
    // the kind prefix already separates them and srgb is not a free variable.
    if (decal) return "d" + std::to_string(int(kind)) + "|" + path;
    // Ordinary textures: the colour space is part of the identity. See the
    // contract on the declaration (MATERIAL_GAPS_SPEC I-2).
    return (srgb ? "s|" : "l|") + path;
}

TextureId OgreScene::trackTexture(const TextureRec &rec, TextureId given) {
    if (!given) ++mChangeStats.engineAssignedIds;
    const TextureId id = given ? given : reserveTextureId();   // reserved by the host or here (U3 stage 3)
    mTextures[id] = rec;
    // Pixel-uploaded textures (createTexture) have no path and are never
    // deduplicated — the caller owns their identity.
    if (!rec.path.empty())
        mTextureIndex.emplace(textureKey(rec.path, rec.decal, rec.decalKind, rec.srgb), id);
    return id;
}

bool syncTextureLoads() {
    // Read ONCE per process: the answer cannot change while a process runs, and
    // a getenv per texture in a mirror walk would be a silly cost to add to the
    // phase that exists to remove one.
    static const bool sync = [] {
        const char *v = std::getenv("JAH_TEXTURE_SYNC_LOAD");
        return v && *v && v[0] != '0';
    }();
    return sync;
}

void waitForTextureResident(Ogre::TextureGpu *tex) {
    // Read the contract in EnginePrivate.h. Two guards, both meaningful: a
    // texture already Resident has nothing to wait for, and a ManualTexture is
    // transitioned by hand and would deadlock in waitForData (there is no
    // streaming request behind it to complete).
    if (!tex) return;
    if (tex->getResidencyStatus() == Ogre::GpuResidency::Resident && tex->isDataReady()) return;
    if (tex->isManualTexture()) return;
    tex->waitForData();
}

TextureId OgreScene::loadTexture(const std::string &path, bool srgb, TextureId id) {
    if (hostPosts()) {   // U3 4a: the create a message under an id the host reserves
        const TextureId rid = id ? id : reserveTextureId();
        postScene([=](OgreScene &s) { return s.loadTexture(path, srgb, rid) != 0; });
        return rid;
    }
    JAH_HOST_CALL("Scene::loadTexture");
    if (id && mTextures.count(id)) { mError = "loadTexture: the id is already a texture of this scene"; return 0; }
    // Path dedup, but NEVER across the decal atlases: the same image file can be
    // both an ordinary PBR map and a decal image, and they live in different
    // pools with different formats. Handing a decal slice back from here would
    // bind a pooled slice as a base map AND let the caller destroyTexture() a
    // texture other scenes' decals are still sampling. mTextureIndex keeps the
    // two namespaces apart (textureKey) — and turns what was a linear scan of
    // every texture in the scene into one hash lookup.
    {
        auto hit = mTextureIndex.find(textureKey(path, false, DecalMap::Diffuse, srgb));
        if (hit != mTextureIndex.end()) {
            // A PATH THIS SCENE ALREADY HOLDS: the same GPU texture under a SECOND id - the host's reserved one, or
            // one reserved here (trackTexture) - refcounted like a texture two scenes share, so either id's destroy
            // releases only its own. EVERY LOAD ANSWERS ITS OWN ID, in lockstep as in the host-posts mode (which always
            // names one, above): handing a holder's id back to a second loader let the first holder's destroy free
            // the second's texture (SCRIPT-IN-ENGINE-1 2c, the reverse alias: a script's host ended and unbound its
            // owner's material).
            TextureRec &orig = mTextures[hit->second];
            if (!orig.shared) { orig.shared = true; detail::retainSharedTexture(orig.texture); }
            TextureRec alias = orig;
            detail::retainSharedTexture(alias.texture);
            return trackTexture(alias, id);
        }
    }
    const size_t slash = path.find_last_of("/\\");
    const std::string dir  = slash == std::string::npos ? "." : path.substr(0, slash);
    const std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
    JAH_TRY {
        Ogre::ResourceGroupManager &rgm = Ogre::ResourceGroupManager::getSingleton();
        static const char *kGroup = "Jahshaka";
        if (!rgm.resourceGroupExists(kGroup)) rgm.createResourceGroup(kGroup, false);
        if (!mTextureDirs.count(dir)) {
            rgm.addResourceLocation(dir, "FileSystem", kGroup, false);
            mTextureDirs.insert(dir);
        }
        if (!rgm.resourceExists(kGroup, file)) { mError = "loadTexture: file not found: " + path; return 0; }
        Ogre::TextureGpuManager *tm = mRoot->getRenderSystem()->getTextureGpuManager();
        // THE CHANNEL PROBE, and the sidecar that skips it (THREADING_ADOPTION_
        // SPEC.md P2 item 7, decision D-D(b)).
        //
        // Grayscale files (single-channel jpg/png) decode to an R8 texture and
        // sample red-only — a black/white checker renders black/red — so they
        // are expanded to RGBA on the CPU below. Asking "is this file
        // single-channel?" used to mean FULLY DECODING every texture on the UI
        // thread and throwing the result away: every image in the project was
        // decoded twice, once here and once by the streaming worker.
        //
        // The sidecar (TextureCache, EnginePrivate.h) remembers the answer per
        // path. A hit that says "not grayscale" skips the decode entirely, which
        // is the common case and the whole win. A hit that says "grayscale" still
        // has to decode, because the expansion needs the PIXELS — that is not a
        // regression, it is the same work as today, on the rare path. A miss
        // decodes once and records, so a first-ever launch pays exactly what
        // every launch used to.
        unsigned cachedComponents = 0;
        bool     cachedCompressed = false;
        const bool cacheHit = textureCache().channels(path, cachedComponents, cachedCompressed);
        const bool mayBeGrayscale = !cacheHit || (cachedComponents == 1 && !cachedCompressed);
        if (mayBeGrayscale) {
            // load2, not load(file, group): load() picks the codec by file
            // extension alone and THROWS on mislabeled files (the old importer
            // wrote PNG bytes under .jpg names — GLB embedded textures), which
            // made every such texture silently render white. load2 validates
            // the extension's codec against the magic bytes and falls back to
            // content sniffing — the same tolerant route TextureGpuManager
            // itself uses for the actual GPU load below.
            Ogre::Image2 probe;
            {
                Ogre::DataStreamPtr stream = rgm.openResource(file, kGroup);
                probe.load2(stream, file);
            }
            const Ogre::PixelFormatGpu pf = probe.getPixelFormat();
            const unsigned components = Ogre::PixelFormatGpuUtils::getNumberOfComponents(pf);
            const bool compressed = Ogre::PixelFormatGpuUtils::isCompressed(pf);
            textureCache().note(path, components, compressed);
            if (components == 1 && !compressed) {
                const Ogre::uint32 w = probe.getWidth(), h = probe.getHeight();
                // ON THE STACK, since the upload no longer hands ownership to
                // Ogre (it used to: scheduleTransitionTo(..., autoDelete=true)
                // deleted this for us).
                Ogre::Image2 rgba;
                rgba.createEmptyImage(w, h, 1u, Ogre::TextureTypes::Type2D,
                                      srgb ? Ogre::PFG_RGBA8_UNORM_SRGB : Ogre::PFG_RGBA8_UNORM,
                                      Ogre::PixelFormatGpuUtils::getMaxMipmapCount(w, h));
                // THE EXPANSION BY BYTES (BISTRO-ENGINE-1 stage 5): getColourAt /
                // setColourAt per pixel cost the UI thread 1.4 s on one 2k map in a
                // Debug build (the watchdog's backtrace at the template's first
                // sync). The destination is written as BYTES for every source
                // format, and that is also a correction: setColourAt on an _SRGB
                // format applies toSRGB, so the file's already-encoded value was
                // encoded a SECOND time and a grey base-colour map rendered too
                // bright (8-bit 128 stored as 188). The value is now stored as the
                // file has it, at 8 and at 16 bits alike (a FLOAT grey is linear
                // and is encoded once); a linear map gets the same bytes as before.
                const Ogre::TextureBox src = probe.getData(0);
                Ogre::TextureBox dst = rgba.getData(0);
                for (Ogre::uint32 y = 0; y < h; ++y) {
                    Ogre::uint8 *d = static_cast<Ogre::uint8 *>(dst.at(0, y, 0));
                    if (pf == Ogre::PFG_R8_UNORM) {
                        const Ogre::uint8 *s = static_cast<const Ogre::uint8 *>(src.at(0, y, 0));
                        for (Ogre::uint32 x = 0; x < w; ++x, d += 4) {
                            d[0] = d[1] = d[2] = s[x];
                            d[3] = 255u;
                        }
                    } else {
                        // 16-bit UNORM: the file's (encoded) value, rounded to 8 bits.
                        // FLOAT (TIFF/EXR): a linear value — encoded once for an sRGB
                        // destination, so 0.5 reads 0.5 after the sampler decodes it.
                        const bool encode = srgb && (Ogre::PixelFormatGpuUtils::isFloat(pf) ||
                                                     Ogre::PixelFormatGpuUtils::isFloatRare(pf));
                        for (Ogre::uint32 x = 0; x < w; ++x, d += 4) {
                            float v = Ogre::Math::saturate(probe.getColourAt(x, y, 0).r);
                            if (encode) v = Ogre::PixelFormatGpuUtils::toSRGB(v);
                            d[0] = d[1] = d[2] = Ogre::uint8(std::lround(v * 255.0f));
                            d[3] = 255u;
                        }
                    }
                }
                rgba.generateMipmaps(srgb, Ogre::Image2::FILTER_BILINEAR);
                // MANUAL, because we filled it (the ManualTexture rule, learned
                // from the SSAO noise texture in 2026-09-08's gate). This
                // createTexture used to pass flags 0, which means "load me from
                // a resource group" — and this texture has no resource group.
                // It survived only because an Image2 was handed to
                // scheduleTransitionTo, and every worker branch that would have
                // dereferenced the null archive/listener happens to be guarded
                // on `!loadRequest.image` (OgreTextureGpuManager.cpp:2856-2870).
                // That is one `if` away from the SIGSEGV the noise texture hit,
                // for a texture nothing about it needs to stream: with the flag
                // `unsafeScheduleTransitionTo` transitions in place and no
                // worker is involved at all.
                //
                // The MIPS ARE THE SAME MIPS. A manual texture may not be given
                // an Image2 (OgreTextureGpu.cpp:152 asserts it), so the upload
                // moves to Image2::uploadTo — which copies the very levels
                // generateMipmaps just produced, bilinear filter and all. This
                // is a change of transport, not of pixels.
                //
                // A ONE-SLICE Type2DArray, not a Type2D: HlmsPbs and HlmsUnlit declare
                // every material map `texture2DArray`, and a 2D view in that slot is
                // VUID-vkCmdDrawIndexed-viewType-07752 on every draw (ATOM-S3-PARITY).
                // The file-loaded path's pool slices already are arrays.
                Ogre::TextureGpu *tex = tm->createTexture(processUniqueName("gray"),
                                                          Ogre::GpuPageOutStrategy::Discard,
                                                          Ogre::TextureFlags::ManualTexture,
                                                          Ogre::TextureTypes::Type2DArray);
                tex->setResolution(w, h, 1u);
                tex->setNumMipmaps(rgba.getNumMipmaps());
                tex->setPixelFormat(rgba.getPixelFormat());
                // Immediate residency and NO notifyDataIsReady(): _transitionTo
                // calls it itself for a manual texture, and a second call
                // underflows mDataPreparationsPending so isDataReady() never
                // turns true (OgreScene::createTexture, 40 lines down, tells the
                // same story at the same length).
                tex->_transitionTo(Ogre::GpuResidency::Resident, nullptr);
                tex->_setNextResidencyStatus(Ogre::GpuResidency::Resident);
                rgba.uploadTo(tex, 0, Ogre::uint8(rgba.getNumMipmaps() - 1u));
                TextureRec rec; rec.texture = tex; rec.path = path; rec.srgb = srgb;
                return trackTexture(rec, id);
            }
        }
        Ogre::uint32 flags = Ogre::TextureFlags::AutomaticBatching;
        if (srgb) flags |= Ogre::TextureFlags::PrefersLoadingFromFileAsSRGB;
        // ALIAS BY FULL PATH **AND COLOUR SPACE** (MATERIAL_GAPS_SPEC I-2, the
        // second half of it). The full path is what keeps the same file NAME in
        // two folders distinct. The sRGB term is what keeps the same FILE in two
        // colour spaces distinct — and it is load-bearing, not belt-and-braces:
        // createOrRetrieveTexture's lookup key is the ALIAS
        // (OgreTextureGpuManager.cpp:459 `IdString idName( aliasName )`), so
        // without it a second load of the same path RETURNS THE FIRST
        // TEXTURE — created with the first call's flags — and our own dedup
        // index would hand out two TextureIds for one GPU texture in one colour
        // space. Destroying either then invalidates the other.
        //
        // Found by texture_cache_keys_on_colour_space, which is what that test
        // is for: fixing only our index left the backend still aliasing.
        const std::string alias = (srgb ? "s|" : "l|") + path;
        Ogre::TextureGpu *tex = tm->createOrRetrieveTexture(file, alias, Ogre::GpuPageOutStrategy::Discard,
                                                            flags, Ogre::TextureTypes::Type2D, kGroup,
                                                            Ogre::TextureFilter::TypeGenerateDefaultMipmaps);
        if (!tex) { mError = "loadTexture: could not create texture for " + path; return 0; }
        // SCHEDULE, DO NOT WAIT (THREADING_ADOPTION_SPEC.md P2 item 1, decision
        // D-C(1)). This used to be followed by `tex->waitForData()`, which
        // blocked the calling thread — the UI thread, inside SceneMirror's
        // per-frame walk — until this ONE texture had been read, decoded and
        // uploaded. N textures in a scene meant N serial round trips to the
        // streaming worker, and a texture-heavy open was a sequence of stalls.
        //
        // Now every texture in a mirror walk is SCHEDULED before any of them is
        // WAITED ON, so their decodes overlap (and, with the multiload pool,
        // run on several threads); the wait happens once, at the frame edge, in
        // OgreEngine::renderOneFrame. Nothing between here and that wait draws
        // anything, so no frame ever samples a texture that is not resident —
        // which is what keeps every pixel suite byte-exact.
        //
        // BINDING A NOT-YET-RESIDENT TEXTURE IS SAFE ANYWAY, and that is
        // upstream's design rather than our luck: any residency or pool-slot
        // change destroys the datablock's descriptor set and reschedules its
        // const-buffer update (OgreHlmsTextureBaseClass.inl:459-486), and the
        // rebake re-reads getInternalSliceStart() ("May have changed if the
        // TextureGpuManager updated the Texture", :165-180).
        //
        // JAH_TEXTURE_SYNC_LOAD=1 PUTS THE OLD WAIT BACK, at run time, with no
        // rebuild. Two reasons it exists, both named in the spec: it is the A
        // arm of the batched-loading A/B measurement (G2-c — "today's behaviour,
        // kept reachable by env for exactly this purpose"), and it is the second
        // step of the phase's order of retreat (pool -> wait -> caches) if this
        // ever has to be backed out on a user's machine. A measurement and
        // recovery hatch, deliberately not a preference and not persisted — the
        // same shape as JAHSHAKA_SCENE_THREADS.
        // A texture another scene already holds is already Resident (or on
        // its way); scheduling the transition again is Ogre's own no-op.
        tex->scheduleTransitionTo(Ogre::GpuResidency::Resident);
        if (detail::syncTextureLoads()) tex->waitForData();
        TextureRec rec; rec.texture = tex; rec.path = path; rec.srgb = srgb;
        rec.shared = true;
        detail::retainSharedTexture(tex);
        return trackTexture(rec, id);
    } JAH_CATCH(mError, 0);
}

// The cross-scene references (EnginePrivate.h). Main thread only, like every
// OgreScene texture call.
namespace {
std::unordered_map<Ogre::TextureGpu *, unsigned> &sharedTextureRefs() {
    // LEAKED ON PURPOSE, for TextureCache's reason (OgreTextureCache.cpp, and
    // the 2026-09-13 crash it explains). This map is first constructed on the
    // first retainSharedTexture — i.e. AFTER EngineHost's own function-local
    // static — so exit handlers, which run in reverse order of construction,
    // destroy it FIRST. ~Engine then touches it unconditionally through
    // detail::resetSharedTextures() (OgreEngine.cpp), and every scene teardown
    // reaches it through releaseSharedTexture: a read-after-destroy on any exit
    // path where the engine is torn down from ~EngineHost's safety net rather
    // than from an ordered shutdown. Never destroying it removes the whole
    // class; resetSharedTextures() still empties it between Engines
    // (test_engine_recreate), which is the only lifetime anyone depends on.
    static auto *sRefs = new std::unordered_map<Ogre::TextureGpu *, unsigned>();
    return *sRefs;
}
}   // namespace

namespace {
/// The upload generations (EnginePrivate.h: textureUploadGeneration). Leaked for
/// sharedTextureRefs' reason above; main thread only, like every upload.
std::unordered_map<const Ogre::TextureGpu *, uint32_t> &textureUploadGenerations() {
    static auto *sGen = new std::unordered_map<const Ogre::TextureGpu *, uint32_t>();
    return *sGen;
}
}   // namespace

uint32_t textureUploadGeneration(const Ogre::TextureGpu *tex) {
    const auto &g = textureUploadGenerations();
    auto it = g.find(tex);
    return it == g.end() ? 0u : it->second;
}

void noteTextureUploaded(const Ogre::TextureGpu *tex) {
    if (tex) ++textureUploadGenerations()[tex];
}

void forgetTextureUploads(const Ogre::TextureGpu *tex) { textureUploadGenerations().erase(tex); }

void retainSharedTexture(Ogre::TextureGpu *tex) {
    if (tex) ++sharedTextureRefs()[tex];
}

bool releaseSharedTexture(Ogre::TextureGpu *tex) {
    auto &refs = sharedTextureRefs();
    auto it = refs.find(tex);
    // Untracked = nobody else can hold it: the caller's release is the last.
    if (it == refs.end()) return true;
    if (--it->second > 0) return false;
    refs.erase(it);
    return true;
}

void resetSharedTextures() { sharedTextureRefs().clear(); textureUploadGenerations().clear(); }

namespace {
/// One box-filter step: halve `w` x `h` RGBA8 pixels (odd dimensions clamp, the
/// standard "round down but never to zero" rule), straight (non-premultiplied)
/// alpha. Deliberately CPU-side and deliberately simple:
///   * it runs once per icon at load, not per frame;
///   * GPU auto-mipmapping needs TextureFlags::AllowAutomipmaps plus a
///     _autogenerateMipmaps() call inside a barrier solver, which is a whole
///     new lifecycle on a ManualTexture whose upload path is already manual;
///   * and a box filter is exactly right for the images that ask for it —
///     white glyphs whose RGB is constant and whose only signal is alpha.
void downsampleRgba(const unsigned char *src, unsigned w, unsigned h,
                    std::vector<unsigned char> &dst, unsigned &outW, unsigned &outH) {
    outW = std::max(1u, w / 2u);
    outH = std::max(1u, h / 2u);
    dst.resize(size_t(outW) * outH * 4u);
    for (unsigned y = 0; y < outH; ++y) {
        const unsigned y0 = std::min(y * 2u, h - 1u);
        const unsigned y1 = std::min(y * 2u + 1u, h - 1u);
        for (unsigned x = 0; x < outW; ++x) {
            const unsigned x0 = std::min(x * 2u, w - 1u);
            const unsigned x1 = std::min(x * 2u + 1u, w - 1u);
            for (unsigned c = 0; c < 4u; ++c) {
                const unsigned sum =
                    unsigned(src[(size_t(y0) * w + x0) * 4u + c]) +
                    unsigned(src[(size_t(y0) * w + x1) * 4u + c]) +
                    unsigned(src[(size_t(y1) * w + x0) * 4u + c]) +
                    unsigned(src[(size_t(y1) * w + x1) * 4u + c]);
                dst[(size_t(y) * outW + x) * 4u + c] = static_cast<unsigned char>((sum + 2u) / 4u);
            }
        }
    }
}
}   // namespace

TextureId OgreScene::createTexture(unsigned w, unsigned h, const unsigned char *rgba, bool srgb,
                                   bool mipmaps, TextureId id) {
    if (hostPosts()) {   // THE HOST'S CREATE (U3 4a): an id it reserves, the create a message OWNING its pixels
        const TextureId tid = id ? id : reserveTextureId();
        std::vector<unsigned char> px;
        if (rgba) px.assign(rgba, rgba + size_t(w) * size_t(h) * 4u);
        postScene([=](OgreScene &s) { return s.createTexture(w, h, px.empty() ? nullptr : px.data(), srgb, mipmaps, tid) != 0; });
        return tid;
    }
    if (id && mTextures.count(id)) { mError = "createTexture: the id is already a texture of this scene"; return 0; }
    if (!w || !h || !rgba) { mError = "createTexture: empty image"; return 0; }
    JAH_TRY {
        Ogre::TextureGpuManager *tm = mRoot->getRenderSystem()->getTextureGpuManager();
        const std::string name = processUniqueName("pixels");
        // ManualTexture (non-batched) on purpose: the cubemap sky copyTo's these
        // into cubemap faces, which batched pool slices cannot do. KNOWN macOS
        // DEFECT: non-batched base maps sample the wrong data under MoltenVK
        // (pbr_texture_scale_tiles_uvs; file-loaded/batched textures are fine) —
        // fixing it means teaching the cubemap path to copy from pool slices,
        // then batching these like loadTexture does.
        //
        // A ONE-SLICE Type2DArray, not a Type2D: HlmsPbs and HlmsUnlit declare every
        // material map `texture2DArray`, and a 2D view in that slot is
        // VUID-vkCmdDrawIndexed-viewType-07752 on every draw (ATOM-S3-PARITY). Slice 0
        // is the image; updateTexture rewrites the same slice.
        Ogre::TextureGpu *tex = tm->createTexture(name, Ogre::GpuPageOutStrategy::Discard,
                                                  Ogre::TextureFlags::ManualTexture, Ogre::TextureTypes::Type2DArray);
        tex->setResolution(w, h, 1u);
        const Ogre::uint8 numMips =
            mipmaps ? Ogre::PixelFormatGpuUtils::getMaxMipmapCount(w, h) : 1u;
        tex->setNumMipmaps(std::max<Ogre::uint8>(1u, numMips));
        tex->setPixelFormat(srgb ? Ogre::PFG_RGBA8_UNORM_SRGB : Ogre::PFG_RGBA8_UNORM);
        // IMMEDIATE residency (_transitionTo), and NO explicit notifyDataIsReady:
        // for a ManualTexture _transitionTo(Resident) calls notifyDataIsReady
        // ITSELF (OgreTextureGpu.cpp:600). A second call underflows the uint8
        // mDataPreparationsPending to 255, isDataReady() then never turns true,
        // and anything that waits on the texture — the voxeliser's
        // downloadTexture under GI, Image2::convertFromTexture — spins in
        // waitForData forever (found by the GI churn test hanging).
        tex->_transitionTo(Ogre::GpuResidency::Resident, nullptr);
        // LEVEL BY LEVEL, each through its own staging texture (upload() takes
        // the mip index; a staging texture is sized for one region). Level 0 is
        // the caller's pixels; every level below is the box filter above, run
        // on the level ABOVE it, so the chain costs one pass over ~1.33x the
        // image and no re-reads of the source.
        uploadRgbaLevels(tex, w, h, rgba);
        TextureRec rec; rec.texture = tex; rec.path = ""; rec.srgb = srgb;
        return trackTexture(rec, id);
    } JAH_CATCH(mError, 0);
}

// THE UPLOAD, factored out of createTexture so updateTexture is literally the
// same seven lines re-run (ADDENDUM A-1) rather than a second copy of them.
//
// LEVEL BY LEVEL, each through its own staging texture (upload() takes the mip
// index; a staging texture is sized for one region). Level 0 is the caller's
// pixels; every level below is the box filter above, run on the level ABOVE it,
// so the chain costs one pass over ~1.33x the image and no re-reads of the
// source. The staging textures come from and go back to the manager's pool
// (OgreTextureGpuManager.cpp:758), so a per-frame call is not an allocation.
void OgreScene::uploadRgbaLevels(Ogre::TextureGpu *tex, unsigned w, unsigned h,
                                 const unsigned char *rgba) {
    Ogre::TextureGpuManager *tm = mRoot->getRenderSystem()->getTextureGpuManager();
    const unsigned levels = tex->getNumMipmaps();
    std::vector<unsigned char> scratch, prev;
    const unsigned char *levelData = rgba;
    unsigned lw = w, lh = h;
    for (unsigned mip = 0; mip < levels; ++mip) {
        Ogre::StagingTexture *staging =
            tm->getStagingTexture(lw, lh, 1u, 1u, tex->getPixelFormat());
        staging->startMapRegion();
        Ogre::TextureBox box = staging->mapRegion(lw, lh, 1u, 1u, tex->getPixelFormat());
        for (unsigned y = 0; y < lh; ++y)
            std::memcpy(box.at(0, y, 0), levelData + size_t(y) * lw * 4u, size_t(lw) * 4u);
        staging->stopMapRegion();
        staging->upload(box, tex, static_cast<Ogre::uint8>(mip), nullptr, nullptr, true);
        tm->removeStagingTexture(staging);
        if (mip + 1u >= levels) {
            // NEW TEXELS IN THIS TEXTURE: its content-derived products re-make
            // (ALPHA-MASK-IDENTITY-1 — the rays' cut-out mask, the cards' sun term).
            noteTextureUploaded(tex);
            ++mTextureUploadSerial;
            break;
        }
        unsigned nw = 0, nh = 0;
        downsampleRgba(levelData, lw, lh, scratch, nw, nh);
        prev.swap(scratch);
        levelData = prev.data();
        lw = nw; lh = nh;
    }
}

// RE-UPLOAD into an existing texture (ADDENDUM A-1).
//
// createTexture-BORN IDS ONLY, and the dimensions must match. A file-loaded
// texture's format, mip count and colour space come from the file and are
// pooled (AutomaticBatching) — writing into one would change every material
// that loaded that path, and a decal-atlas slice is shared PROCESS-WIDE and
// refcounted, which is worse. A Vulkan texture cannot resize, so a different
// size is destroy + create, not a silent reallocation (OgreView.cpp:623 says
// the same about RTTs).
//
// ORDERING VS THE FRAME: the upload RECORDS into the OPEN command buffer, ahead
// of this frame's draws, so no flush is needed for the new pixels to RENDER.
// `flushCommands()` is needed only before a READBACK of this texture in the
// same frame — the 2026-09-03 sky fact, where an AsyncTextureTicket issued
// before the buffer was submitted read a destroyed texture's VRAM.
bool OgreScene::updateTexture(TextureId id, unsigned w, unsigned h, const unsigned char *rgba) {
    // U3 stage 4a: the host's call is a message OWNING what it carries (a copy of the pointed-to data).
    if (hostPosts() && rgba && w && h) {
        std::vector<unsigned char> px(rgba, rgba + size_t(w) * size_t(h) * 4u);
        postScene([=](OgreScene &s) { return s.updateTexture(id, w, h, px.data()); });
        return true;
    }
    JAH_HOST_CALL("Scene::updateTexture");
    if (!w || !h || !rgba) { mError = "updateTexture: empty image"; return false; }
    auto it = mTextures.find(id);
    if (it == mTextures.end()) { mError = "updateTexture: unknown texture"; return false; }
    TextureRec &rec = it->second;
    if (!rec.texture) { mError = "updateTexture: the texture has no backing"; return false; }
    if (rec.decal) {
        mError = "updateTexture: this is a DECAL ATLAS SLICE, shared process-wide by every "
                 "decal that loaded the same image — writing into it would change all of them";
        return false;
    }
    if (!rec.path.empty()) {
        mError = "updateTexture: this texture was loaded from a file (" + rec.path +
                 "); its format, mip count and colour space come from that file. Only "
                 "createTexture-born textures can be written to.";
        return false;
    }
    if (rec.texture->getWidth() != w || rec.texture->getHeight() != h) {
        mError = "updateTexture: size mismatch (a Vulkan texture cannot resize — destroy and "
                 "create instead)";
        return false;
    }
    JAH_TRY {
        uploadRgbaLevels(rec.texture, w, h, rgba);
        // Stales no probe: a live or video texture is time-varying content,
        // which the probes FREEZE (REALTIME_REFLECTIONS_SPEC O4 = A — SSR and
        // planar reflections show it live). See GiStaleReason.
        return true;
    } JAH_CATCH(mError, false);
}

void OgreScene::releaseTextureRec(const TextureRec &rec) {
    Ogre::TextureGpuManager *tm = mRoot->getRenderSystem()->getTextureGpuManager();
    // A decal-atlas slice is shared across every scene in the process: only the
    // last user's release frees it (OgreDecals.cpp). Destroying it outright here
    // would leave the other scenes' Decals pointing at a dead TextureGpu.
    if (rec.decal) { detail::releaseDecalTexture(tm, rec.decalKind, rec.texture); return; }
    // ANOTHER SCENE MAY STILL HOLD IT (detail::retainSharedTexture, lane L11):
    // a file texture is the backend's, shared by alias across scenes, and only
    // the last scene to let go destroys it.
    if (rec.shared && !detail::releaseSharedTexture(rec.texture)) return;
    // NEVER WITH A LOAD IN FLIGHT (plan item 15: importer.glb's teardown
    // `free(): invalid pointer`, reproduced 2026-09-11 under single-core
    // starvation). loadTexture only SCHEDULES the decode, so a scene destroyed
    // right after loading — a project switch, a thumbnail scene, the suite —
    // hands destroyTexture a texture the streaming worker still holds.
    // destroyTexture does not refuse that: it QUEUES the destroy behind the
    // load, and the load then runs against a scene that no longer exists. When
    // that load fails (its file was temporary and is gone by now), the worker
    // records an ObjCmdBuffer::ExceptionThrown, and Ogre's command buffer
    // relocates its storage with a raw byte copy — so the std::strings inside
    // the recorded Ogre::Exception dangle, and whoever destroys the command
    // (the next _update, or Root's teardown via abortAllRequests -> clear())
    // frees a pointer into the old block. That last half is an upstream defect
    // (OGRE_UPSTREAM_ISSUES); this half is ours: the load finishes BEFORE its
    // texture is released, while the scene and its files still exist. Free when
    // nothing is streaming (a flag test); bounded when something is
    // (drainTextureStreaming's no-progress budget).
    if (rec.texture && !rec.texture->isManualTexture() && !rec.texture->isDataReady() && mEngine)
        mEngine->waitForTextureLoads();
    forgetTextureUploads(rec.texture);   // a recycled pointer starts at generation 0
    tm->destroyTexture(rec.texture);
}

bool OgreScene::destroyTexture(TextureId id) {
    if (postScene([=](OgreScene &s) { return s.destroyTexture(id); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::destroyTexture");
    auto it = mTextures.find(id);
    if (it == mTextures.end()) return false;
    JAH_TRY {
        // UNBIND FIRST, from every material still holding it. An
        // HlmsPbsDatablock keeps the raw TextureGpu* (and a descriptor set
        // built from it); destroying a bound texture leaves that pointer
        // stale with no diagnostic until the GPU faults. Nothing reclaimed
        // textures before the deep-audit fix wave, so this was latent — it
        // stops being latent the moment reclaimUnused frees one.
        //
        // THE GI CACHES ARE INVALIDATED ONLY IF SOMETHING WAS ACTUALLY BOUND
        // (SKY_LIGHT_SPEC review, round 2 item 4). The unconditional call that
        // used to stand above this loop said "Instant Radiosity caches images
        // by TextureGpu*" — true, and it caches the images of GI GEOMETRY,
        // which reaches it through a material. A texture no datablock holds
        // cannot be in any of those caches, and the commonest such texture is
        // THE SKY'S: its strip and its six reflection faces are consumed by the
        // sky pass and by a COPY into the IBL cube, never by a datablock. With
        // a single-colour sky finally being a real sky (§2) that made every
        // mouse-move on the World sky colour picker a from-scratch GI build —
        // measured on Showroom 2 before this: one rebuild per drag event.
        bool boundSomewhere = false;
        for (auto &kv : mMaterials) {
            MaterialRec &m = kv.second;
            // Overlay materials (grid, gizmo, outline) hold no tracked maps. A
            // material whose SHADING MODEL is Unlit does — it is a PBR material.
            if (m.unlit && !m.shadingUnlit) continue;
            bool hit = false;
            for (size_t s = 0; s < kPbrTextureSlotCount; ++s) {
                if (m.boundTextures[s] != id) continue;
                m.boundTextures[s] = 0;
                hit = true;
            }
            boundSomewhere = boundSomewhere || hit;
            // Re-bind from the (now cleared) record rather than clearing one
            // unit: on Unlit the mapping from slot to unit is not one-to-one,
            // and one code path owning it is what keeps the two families honest.
            if (hit) bindTrackedTextures(m);
            // An unbound albedo is a changed cutout silhouette (lamp-map cache).
            if (hit) noteShadowShapeChanged(kv.first);
        }
        // ...and now, if it really was in play, the caches that hold it.
        if (boundSomewhere) { invalidateGiCaches(); mPhoton.noteGiDatablockDied(); }
        if (!it->second.path.empty()) {
            const std::string key = textureKey(it->second.path, it->second.decal,
                                               it->second.decalKind, it->second.srgb);
            auto ix = mTextureIndex.find(key);
            if (ix != mTextureIndex.end() && ix->second == id) mTextureIndex.erase(ix);
        }
        releaseTextureRec(it->second);
        mTextures.erase(it);
        return true;
    } JAH_CATCH(mError, false);
}

unsigned OgreScene::textureMipmaps(TextureId id) const {
    JAH_SYNC_GETTER("Scene::textureMipmaps");
    auto it = mTextures.find(id);
    if (it == mTextures.end() || !it->second.texture) return 0u;
    return it->second.texture->getNumMipmaps();
}

Ogre::PbsTextureTypes OgreScene::pbsSlotOf(PbrTextureSlot slot) {
    static_assert(kDetailLayerCount <= 4,
                  "HlmsPbs has exactly four detail layers (PBSM_DETAIL0..3)");
    switch (slot) {
    case PbrTextureSlot::Albedo:    return Ogre::PBSM_DIFFUSE;
    case PbrTextureSlot::Normal:    return Ogre::PBSM_NORMAL;
    // PBSM_METALLIC and PBSM_SPECULAR are THE SAME UNIT at this pin; which one
    // it means is PbrParams::workflow's answer, not this table's (GAP 1, I-4).
    case PbrTextureSlot::Metalness: return Ogre::PBSM_METALLIC;
    case PbrTextureSlot::Roughness: return Ogre::PBSM_ROUGHNESS;
    case PbrTextureSlot::Emissive:  return Ogre::PBSM_EMISSIVE;
    // Detail layers (GAP 2). The backend's four diffuse and four normal detail
    // units are contiguous, so the index arithmetic is safe and stays correct
    // if kDetailLayerCount grows to 4.
    case PbrTextureSlot::Detail0:      return Ogre::PBSM_DETAIL0;
    case PbrTextureSlot::Detail1:      return Ogre::PBSM_DETAIL1;
    case PbrTextureSlot::Detail0Nm:    return Ogre::PBSM_DETAIL0_NM;
    case PbrTextureSlot::Detail1Nm:    return Ogre::PBSM_DETAIL1_NM;
    case PbrTextureSlot::DetailWeight: return Ogre::PBSM_DETAIL_WEIGHT;
    case PbrTextureSlot::Reflection:   return Ogre::PBSM_REFLECTION;
    case PbrTextureSlot::Count:        break;
    }
    return Ogre::PBSM_DIFFUSE;
}

// Is this slot a NORMAL map of any kind? A datablock with any normal map bound
// throws at first draw if the renderable has no tangents
// (OgreHlmsPbs.cpp:958-966), so the refusal has to know which slots count.
static bool slotIsNormalMap(PbrTextureSlot slot) {
    return slot == PbrTextureSlot::Normal || slot == PbrTextureSlot::Detail0Nm ||
           slot == PbrTextureSlot::Detail1Nm;
}

// Does this material bind a normal map in ANY slot? Read off the tracked
// bindings, which is O(slots) and needs no Ogre call at all.
bool OgreScene::materialUsesNormalMap(const MaterialRec &rec) {
    for (size_t s = 0; s < kPbrTextureSlotCount; ++s)
        if (rec.boundTextures[s] && slotIsNormalMap(PbrTextureSlot(s))) return true;
    return false;
}

// The sampler ONE material map is bound with (ADDENDUM A-2).
//
// The defaults ARE the values every map used to be hard-coded to — wrap in U
// and V, linear min/mag/mip, anisotropy 1 — so an unauthored material's
// samplers are bit-for-bit what they were and every pixel suite is unmoved.
//
// ANISOTROPY IS ALL-OR-NOTHING, by the backend's rule and not ours:
// HlmsManager forces maxAnisotropy back to 1 AND LOGS unless min, mag AND mip
// are ALL FO_ANISOTROPIC (OgreHlmsManager.cpp:306-311). So a request above 1
// switches all three together here rather than letting the host discover the
// warning. That is ALSO not the MoltenVK defect the previous comment recorded:
// that was aniso > 1 with LINEAR filters (pbr_texture_scale_tiles_uvs on the
// first macOS run), which is the exact combination the backend refuses — Metal
// applied it anyway and averaged the whole texture into every texel. A non-1
// DEFAULT stays refused until a Mac session re-verifies; this is an
// owner-visible dial, not a new default.
static Ogre::TextureAddressingMode ogreAddress(PbrParams::AddressMode m) {
    switch (m) {
    case PbrParams::AddressMode::Clamp:  return Ogre::TAM_CLAMP;
    case PbrParams::AddressMode::Mirror: return Ogre::TAM_MIRROR;
    case PbrParams::AddressMode::Border: return Ogre::TAM_BORDER;
    case PbrParams::AddressMode::Wrap:   break;
    }
    return Ogre::TAM_WRAP;
}

static Ogre::HlmsSamplerblock materialSamplerblock(
    PbrParams::AddressMode address = PbrParams::AddressMode::Wrap,
    float anisotropy = 1.0f) {
    Ogre::HlmsSamplerblock sampler;
    const Ogre::TextureAddressingMode mode = ogreAddress(address);
    sampler.mU = mode; sampler.mV = mode; sampler.mW = mode;
    sampler.mMipFilter = Ogre::FO_LINEAR;
    // Clamp to the values the UI offers; anything else is a silent surprise.
    const float aniso = std::max(1.0f, std::min(anisotropy, 16.0f));
    sampler.mMaxAnisotropy = aniso;
    if (aniso > 1.0f) {
        sampler.mMinFilter = Ogre::FO_ANISOTROPIC;
        sampler.mMagFilter = Ogre::FO_ANISOTROPIC;
        sampler.mMipFilter = Ogre::FO_ANISOTROPIC;
    }
    return sampler;
}

// THE SAMPLERBLOCK REFERENCE CEILING (ENGINE-6 item 2; the review finding F2
// left open by ENGINE-5 item 1).
//
// WHAT IS COUNTED. `HlmsDatablock::setTexture( slot, tex, refParams )` asks the
// HlmsManager for the block matching `refParams` — `getSamplerblock` DEDUPES by
// the params (OgreHlmsManager.cpp:320-350: a linear compare over the active
// blocks, `HlmsSamplerblock::operator!=`), so every material in a scene with the
// same filtering shares ONE block — and takes a reference on it which the slot
// holds for the datablock's whole life. `BasicBlock::mRefCount` is a uint16
// whose overflow check is `assert( retVal->mRefCount < 0xFFFF )`: compiled out
// in every build we ship. Past the wrap the block is freed while thousands of
// datablocks still point at it and the next ~HlmsPbsDatablock throws
// ItemIdentityException out of a NOEXCEPT destructor — std::terminate, exit
// 134, at shutdown.
//
// ENGINE-5 stopped an EMPTY slot from taking a reference (ten per plain
// material, so the wrap arrived at 6,554 materials of no maps at all). What is
// left is the honest count: five real maps on a textured material, i.e. 13,108
// textured materials sharing one sampler. That is a big scene, not an
// impossible one, and it is the same terminate.
//
// WHAT THIS DOES. Before handing the params over, find the block they would
// resolve to and read its `mRefCount`; near the ceiling, step to a fresh block.
// The read is NON-INVASIVE — `_getActiveBlocksIndices` + `_getSamplerblock`
// walk what already exists (at most OGRE_HLMS_NUM_SAMPLERBLOCKS = 64 entries,
// usually five) rather than calling `getSamplerblock`, which would take and
// release a reference and, on a block at zero, create and destroy a live
// VkSampler on every bind.
//
// HOW A SECOND BLOCK FOR THE SAME SAMPLER IS LEGAL. `getSamplerblock` dedupes
// by VALUE, so asking twice for identical params can only ever give the same
// block: the params must differ. `mMaxLod` is the one field that can differ
// with NO effect on sampling — it is an upper clamp on the mip level, it
// reaches the backend as VkSamplerCreateInfo::maxLod unchanged
// (OgreVulkanRenderSystem.cpp:4048), and a texture cannot have more than ~20
// mips, so FLT_MAX and FLT_MAX/2^k are the same sampler for every texture that
// can exist. Each generation halves it. Filtering, addressing, anisotropy,
// LOD bias and border colour are untouched, which is the whole point: the
// picture cannot move.
//
// GENERATIONS ARE CAPPED at 8 (8 x 65,535 = half a million references, against
// a 64-block budget shared with the compositor and the shadow nodes). At the
// cap it keeps binding the last block and says so once — a wrap then is still
// possible, and is a scene 40x past anything measured.
Ogre::HlmsSamplerblock OgreScene::guardSamplerCeiling(Ogre::HlmsSamplerblock sampler) {
    static const unsigned kMaxGenerations = 8u;
    // uint16 headroom: one bind can add at most kPbrTextureSlotCount references
    // and a material at most that, so 255 is hundreds of materials of slack.
    static const Ogre::uint16 kCeiling = 0xFF00u;
    const auto applyGeneration = [](Ogre::HlmsSamplerblock &s, unsigned gen) {
        for (unsigned i = 0; i < gen; ++i) s.mMaxLod *= 0.5f;
    };
    applyGeneration(sampler, mSamplerGeneration);
    Ogre::HlmsManager *mgr = mRoot->getHlmsManager();
    if (!mgr) return sampler;
    const auto refCountOf = [mgr](const Ogre::HlmsSamplerblock &s) -> Ogre::uint16 {
        const Ogre::HlmsManager::BlockIdxVec &active =
            mgr->_getActiveBlocksIndices(Ogre::BLOCK_SAMPLER);
        for (Ogre::uint16 idx : active) {
            const Ogre::HlmsSamplerblock *blk = mgr->_getSamplerblock(idx);
            // operator!= deliberately ignores the ids, so this is a value match.
            if (blk && !(*blk != s)) return blk->mRefCount;
        }
        return 0;   // no such block yet: binding it will create one at 1
    };
    if (refCountOf(sampler) < kCeiling) return sampler;
    if (mSamplerGeneration >= kMaxGenerations) {
        if (!mSamplerCeilingLogged) {
            mSamplerCeilingLogged = true;
            Ogre::LogManager::getSingleton().logMessage(
                "Jahshaka: samplerblock reference ceiling reached on all " +
                std::to_string(kMaxGenerations) + " generations; further materials share the "
                "last block (a uint16 reference count can wrap past this).");
        }
        return sampler;
    }
    ++mSamplerGeneration;
    applyGeneration(sampler, 1u);
    if (!mSamplerCeilingLogged) {
        mSamplerCeilingLogged = true;
        Ogre::LogManager::getSingleton().logMessage(
            "Jahshaka: a samplerblock reached " + std::to_string(unsigned(kCeiling)) +
            " references (a uint16 counter); binding further materials through a second "
            "block with identical filtering. This is a very large scene, not an error.");
    }
    return sampler;
}

void OgreScene::bindTrackedTextures(MaterialRec &rec) {
    if (auto *raw = hlmsFor(rec)->getDatablock(Ogre::IdString(rec.datablockName)))
        bindTrackedTexturesInto(rec, raw, rec.bound);
    // ...and every CULL TWIN, each against its own record (CULL-MODE-2).
    for (CullTwin &t : rec.cullTwins) {
        if (t.datablockName.empty()) continue;
        if (auto *raw = hlmsFor(rec)->getDatablock(Ogre::IdString(t.datablockName)))
            bindTrackedTexturesInto(rec, raw, t.bound);
    }
}

void OgreScene::bindTrackedTexturesInto(MaterialRec &rec, Ogre::HlmsDatablock *raw,
                                        TextureBindState &st) {
    const Ogre::HlmsSamplerblock sampler =
        guardSamplerCeiling(materialSamplerblock(rec.params.address[0], rec.params.anisotropy));
    auto textureOf = [this](TextureId id) -> Ogre::TextureGpu * {
        if (!id) return nullptr;
        auto tit = mTextures.find(id);
        return tit == mTextures.end() ? nullptr : tit->second.texture;
    };
    if (rec.shadingUnlit) {
        // The Unlit family has 16 texture units, all of them plain colour
        // layers — there is no normal/roughness/metalness/emissive input to
        // map the other four slots onto. Unit 0 multiplies the datablock
        // colour, which is exactly base colour x base-colour map. The other
        // four TextureIds stay in the record, unbound, so switching back to
        // Lit restores every map the user authored.
        //
        // A DISTORTION material reads the NORMAL slot instead, into the same
        // unit 0 (POST_LOOKS_SPEC.md §5.2): what it wants there is a
        // tangent-space normal map, read as a screen-space displacement, and
        // reusing the panel's existing Normal picker is the whole reason the
        // authoring shape is a shading model rather than a new node type.
        auto *db = static_cast<Ogre::HlmsUnlitDatablock *>(raw);
        Ogre::TextureGpu *tex = textureOf(
            rec.boundTextures[size_t(rec.distortion ? PbrTextureSlot::Normal
                                                    : PbrTextureSlot::Albedo)]);
        db->setTexture(Ogre::uint8(0), tex, tex ? &sampler : nullptr);
        return;
    }
    auto *db = static_cast<Ogre::HlmsPbsDatablock *>(raw);
    // ONLY WHAT CHANGED. The slot table is 11 entries now (base 5 + detail 5 +
    // reflection); re-binding all of them unconditionally issued six setTexture
    // calls per material for slots that were null and stayed null, each
    // dirtying the datablock's descriptor set. +31% on e.first_sync@1000, the
    // cold scene-open path, measured against the base build.
    //
    // A SAMPLER change re-binds everything even when no texture moved: the
    // samplerblock rides the binding, so anisotropy and the address modes (A-2)
    // only reach the GPU through setTexture.
    const bool samplerMoved =
        !st.everBound || st.lastAnisotropy != rec.params.anisotropy ||
        !std::equal(std::begin(st.lastAddress), std::end(st.lastAddress),
                    std::begin(rec.params.address));
    for (size_t s = 0; s < kPbrTextureSlotCount; ++s) {
        // THE REFLECTION SLOT IS NOT A PLAIN TRACKED BINDING (A-5). Its value
        // is override-else-global-else-null, and the whole answer is gated on
        // PCC — binding a manual cubemap while automatic PCC owns the shader's
        // one env-probe slot makes the shader UNCOMPILABLE (OgreSky.cpp's long
        // note). One function decides it for the override and the global alike.
        // Its INPUT can move without boundTextures moving (a sky change, a PCC
        // bind), so it is re-evaluated whenever anything else is — and
        // applyReflectionToAll is what covers a change to the global cube.
        if (PbrTextureSlot(s) == PbrTextureSlot::Reflection) {
            // The reflection slot is the one exception to the blank-slot skip:
            // its value is DERIVED (the scene's global cube), so "no override"
            // does not mean "nothing to bind".
            if (samplerMoved || st.lastBoundTextures[s] != rec.boundTextures[s]) {
                if (Ogre::TextureGpu *rt = reflectionTexFor(rec))
                    db->setTexture(Ogre::PBSM_REFLECTION, rt);
                else if (st.everBound)
                    db->setTexture(Ogre::PBSM_REFLECTION, static_cast<Ogre::TextureGpu *>(nullptr));   // typed: clang finds two overloads for a bare null
                st.lastBoundTextures[s] = rec.boundTextures[s];
                markIblMipmapsDirty();
            }
            continue;
        }
        // A BLANK SLOT ON A BLANK DATABLOCK NEEDS NO CALL. `everBound` is false
        // exactly when the datablock is brand new — created here, or rebuilt by
        // the family switch — and a new datablock already holds null in every
        // slot. Six of the eleven are null for a material with no detail maps,
        // which is almost all of them, and this is the COLD path where nothing
        // else can be skipped (e.first_sync).
        if (!st.everBound && rec.boundTextures[s] == 0) continue;
        if (!samplerMoved && st.lastBoundTextures[s] == rec.boundTextures[s]) continue;
        Ogre::TextureGpu *tex = textureOf(rec.boundTextures[s]);
        // PER SLOT: the addressing is a per-slot row (A-2), which is exactly
        // what the detail layers need — a tiled detail map over a clamped base
        // map is the ordinary case (§3.3/§3.5).
        const Ogre::HlmsSamplerblock slotSampler =
            guardSamplerCeiling(materialSamplerblock(rec.params.address[s], rec.params.anisotropy));
        db->setTexture(static_cast<Ogre::uint8>(pbsSlotOf(PbrTextureSlot(s))), tex,
                       tex ? &slotSampler : nullptr);
        st.lastBoundTextures[s] = rec.boundTextures[s];
    }
    st.lastAnisotropy = rec.params.anisotropy;
    std::copy(std::begin(rec.params.address), std::end(rec.params.address),
              std::begin(st.lastAddress));
    st.everBound = true;
}

// OVERRIDE-ELSE-GLOBAL-ELSE-NULL, all three gated by PCC (ADDENDUM A-5).
// The ONE place that answers "what cubemap does this material's env-probe slot
// hold" — every binding site goes through it, so a PCC-binding change cannot
// leave an override behind.
Ogre::TextureGpu *OgreScene::reflectionTexFor(const MaterialRec &rec) const {
    // THIS scene's grid: the slot holds a cube ARRAY in this scene's passes while
    // they bind a PCC, and a manual cube then generates a shader that cannot
    // compile. The long argument is OgreSky.cpp's THE ENV-PROBE SLOT HAS ONE OCCUPANT.
    if (probeGridBound()) return nullptr;
    const TextureId override_ = rec.boundTextures[size_t(PbrTextureSlot::Reflection)];
    if (override_) {
        auto it = mTextures.find(override_);
        // AN AUTHORED MAP IS NOT THE SKY: it is the material's own environment
        // (round-2 review item 2).
        if (it != mTextures.end() && it->second.texture) return it->second.texture;
    }
    // THE SKY'S CUBE: the capture of the sky as drawn, so it carries the Sky
    // Light's gain itself - black at zero - and is bound as it is (PHOTON-7
    // 10-3 R5: OgreScene::setEnvironmentLight).
    return mReflectionTex;
}

bool OgreScene::setPbrTexture(MaterialId mat, PbrTextureSlot slot, TextureId texId) {
    // THE HOST'S CALL IS A MESSAGE of the scene's stream (U3 stage 4a, decision 39), applied at the drain.
    if (postScene([=](OgreScene &s) { return s.setPbrTexture(mat, slot, texId); })) return true;
    auto mit = mMaterials.find(mat);
    if (mit == mMaterials.end() || (mit->second.unlit && !mit->second.shadingUnlit)) {
        mError = "setPbrTexture: not a PBR material"; return false;
    }
    if (slot >= PbrTextureSlot::Count) { mError = "setPbrTexture: bad slot"; return false; }
    if (texId && mTextures.find(texId) == mTextures.end()) {
        mError = "setPbrTexture: unknown texture"; return false;
    }
    // TANGENT REFUSAL (MATERIAL_GAPS_SPEC I-6) is NOT here — it lives in
    // attachMesh, against a flag cached on the mesh at build time.
    //
    // It WAS here, and it cost 2.1 SECONDS OF BOOT: this verb runs once per
    // texture per material on the load path, and the check walked EVERY node in
    // the scene introspecting VAO vertex declarations. O(nodes x normal-map
    // binds) on the hot path, to guard a condition buildMeshV2 already makes
    // impossible. Caught by app.watchdog_stall, which saw a 2094 ms stall
    // before the test had asked for one.
    //
    // attachMesh is the right place: it is once per node, it has the mesh and
    // the material in hand, and the flag it reads is computed when the mesh is
    // uploaded rather than re-derived per call.
    JAH_TRY {
        // P7: a different map on visible geometry is a probe input; an albedo
        // or emissive map is a VOXEL input too (PhotonVoxelMaterial copies exactly those
        // two into its texture pool, by TextureGpu pointer, once).
        if (mit->second.boundTextures[size_t(slot)] != texId) {
            const bool voxelInput = slot == PbrTextureSlot::Albedo || slot == PbrTextureSlot::Emissive;
            mPhoton.noteMaterialChanged(mat, voxelInput);
            // ...AND AGAIN WHEN THE PIXELS ACTUALLY ARRIVE (clean-2 lane,
            // 2026-09-13). loadTexture only SCHEDULES the decode, and a load
            // that misses the frame-head drain's no-progress deadline is a stub
            // — so the probes captured a material wearing nothing, and the
            // frame the texture became resident staled nothing at all.
            // settleTextureResidency re-notes this material when the last of
            // its maps is ready.
            if (texId) {
                auto tit = mTextures.find(texId);
                // (the test door textures.residencyHold: every bind awaited, ready or not)
                if (tit != mTextures.end() && tit->second.texture &&
                    (!tit->second.texture->isDataReady() ||
                     (mEngine && mEngine->armRegistry().on(ArmId::TextureResidencyHold)))) {
                    mPhoton.awaitTexture(mat, voxelInput);
                }
            }
            // A cutout's alpha comes from the albedo map: a new one is a new
            // silhouette in every lamp map the material's items cast into.
            if (slot == PbrTextureSlot::Albedo) noteShadowShapeChanged(mat);
        }
        // Remember the binding first: it is what destroyTexture undoes, what a
        // shading-model switch rebuilds from, and — on Unlit — the record of a
        // map the family cannot show but the document still owns.
        mit->second.boundTextures[size_t(slot)] = texId;
        if (!hlmsFor(mit->second)->getDatablock(Ogre::IdString(mit->second.datablockName)))
            return false;
        // An Unlit material only has somewhere to put Albedo; binding the whole
        // tracked set keeps that decision in ONE place.
        if (mit->second.shadingUnlit) { bindTrackedTextures(mit->second); return true; }
        auto *db = static_cast<Ogre::HlmsPbsDatablock *>(
            hlmsFor(mit->second)->getDatablock(Ogre::IdString(mit->second.datablockName)));
        if (slot == PbrTextureSlot::Reflection) {
            // The record is already updated above; ask the one function.
            db->setTexture(Ogre::PBSM_REFLECTION, reflectionTexFor(mit->second));
            markIblMipmapsDirty();
            syncCullTwins(mit->second);
            return true;
        }
        Ogre::TextureGpu *tex = nullptr;
        if (texId) tex = mTextures.find(texId)->second.texture;
        // NO SAMPLER ON AN EMPTY SLOT (ENGINE-5 item 1, the 8,404-node exit
        // abort). Ogre's setTexture takes a REFERENCE on the samplerblock the
        // third argument names and hands it to the slot; with a null texture
        // the slot keeps that reference for the datablock's whole life, doing
        // nothing (bakeTextures only emits samplers for slots that HAVE a
        // texture; bakeSamplers — the Vulkan path — emits a descriptor set for
        // them). The mirror unbinds every slot a material does not use
        // (SceneMirror::syncTextures), so a plain PBR material held TEN
        // references to the one shared sampler, and `BasicBlock::mRefCount` is
        // a uint16 whose overflow check is a debug-only assert: past 6,553
        // materials the count wrapped, the block was freed while 8,000
        // datablocks still pointed at it, and the next ~HlmsPbsDatablock threw
        // ItemIdentityException out of a noexcept destructor — terminate, exit
        // 134, at shutdown step 6->7. Measured on the lattice: 8,001 datablocks
        // x 10 slots = 80,010 references against a 65,535 ceiling.
        // `tex ? &sampler : nullptr` is what every other binding site in this
        // file already does (bindTrackedTextures, the Unlit branch, particles).
        const Ogre::HlmsSamplerblock sampler =
            guardSamplerCeiling(materialSamplerblock(mit->second.params.address[size_t(slot)],
                                                     mit->second.params.anisotropy));
        db->setTexture(static_cast<Ogre::uint8>(pbsSlotOf(slot)), tex,
                       tex ? &sampler : nullptr);
        syncCullTwins(mit->second);
        return true;
    } JAH_CATCH(mError, false);
}

// ---- Overlay primitives ----

// WHEN AN OVERLAY COLOUR IS TRANSPARENT (GIZMO-2 item 4, owner §369: "can the
// gizmos have transparency? not needed now, but built in it is useful for later
// polish"). One threshold, read by BOTH the creation path and the live setter,
// so a material cannot disagree with itself about what it is.
static constexpr float kUnlitOpaqueAlpha = 0.999f;

MaterialId OgreScene::createUnlitMaterial(const Colour &c, bool depthTest, bool wireframe, MaterialId id) {
    if (hostPosts()) {   // U3 4a: the create a message under an id the host reserves
        const MaterialId rid = id ? id : reserveMaterialId();
        postScene([=](OgreScene &s) { return s.createUnlitMaterial(c, depthTest, wireframe, rid) != 0; });
        return rid;
    }
    JAH_HOST_CALL("Scene::createUnlitMaterial");
    if (id && mMaterials.count(id)) { mError = "createUnlitMaterial: the id is already a material of this scene"; return 0; }
    JAH_TRY {
        MaterialRec rec; rec.datablockName = processUniqueName("unlit"); rec.unlit = true; rec.onTop = !depthTest;
        rec.blended = c.a < kUnlitOpaqueAlpha;
        auto *hlmsUnlit = static_cast<Ogre::HlmsUnlit *>(mRoot->getHlmsManager()->getHlms(Ogre::HLMS_UNLIT));
        Ogre::HlmsMacroblock macro;
        // BOTH KINDS TEST DEPTH (GIZMO-DEPTH-1). A depth-tested overlay tests
        // the scene's; an ON-TOP one (depthTest=false, queue kOverlayRenderQueue)
        // tests the overlay pass's OWN depth, which that pass clears
        // (OgreChain.cpp kOverlayDepthNote) — so it is still never hidden by the
        // scene, and its parts hide each other by distance instead of by a draw
        // order nobody chose. An on-top part writes depth unless it BLENDS (a
        // transparent part must not hide what is behind it; it is drawn after
        // the opaque ones, back to front — setUnlitMaterial's note). A
        // depth-tested overlay writes as it always did.
        macro.mDepthCheck = true;
        macro.mDepthWrite = depthTest || !rec.blended;
        macro.mCullMode = Ogre::CULL_NONE;
        if (wireframe) macro.mPolygonMode = Ogre::PM_WIREFRAME;
        Ogre::HlmsBlendblock blend;
        if (rec.blended) {
            blend.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);
            keepComposedAlpha(blend);   // (ruling 23)
        }
        auto *db = static_cast<Ogre::HlmsUnlitDatablock *>(hlmsUnlit->createDatablock(
            Ogre::IdString(rec.datablockName), rec.datablockName, macro, blend, Ogre::HlmsParamVec()));
        db->setUseColour(true);
        db->setColour(toOgre(c));
        if (!id) ++mChangeStats.engineAssignedIds;
        const MaterialId mid = id ? id : reserveMaterialId();   // reserved by the host or here (U3 stage 3)
        mMaterials[mid] = rec;
        return mid;
    } JAH_CATCH(mError, 0);
}

MaterialId OgreScene::createOutlineMaterial(const Colour &c, bool skinnable, MaterialId id) {
    if (hostPosts()) {   // U3 4a: the create a message under an id the host reserves
        const MaterialId rid = id ? id : reserveMaterialId();
        postScene([=](OgreScene &s) { return s.createOutlineMaterial(c, skinnable, rid) != 0; });
        return rid;
    }
    JAH_HOST_CALL("Scene::createOutlineMaterial");
    if (id && mMaterials.count(id)) { mError = "createOutlineMaterial: the id is already a material of this scene"; return 0; }
    JAH_TRY {
        MaterialRec rec; rec.datablockName = processUniqueName("outline"); rec.unlit = true;
        Ogre::HlmsMacroblock macro;
        // Inverted hull: cull FRONT faces so only the shell's far side shows,
        // forming a silhouette band around the (slightly smaller) original.
        macro.mCullMode = Ogre::CULL_ANTICLOCKWISE;
        macro.mDepthCheck = true;
        macro.mDepthWrite = false;
        if (!skinnable) {
            auto *hlmsUnlit = static_cast<Ogre::HlmsUnlit *>(mRoot->getHlmsManager()->getHlms(Ogre::HLMS_UNLIT));
            auto *db = static_cast<Ogre::HlmsUnlitDatablock *>(hlmsUnlit->createDatablock(
                Ogre::IdString(rec.datablockName), rec.datablockName, macro, Ogre::HlmsBlendblock(), Ogre::HlmsParamVec()));
            db->setUseColour(true);
            db->setColour(toOgre(c));
            if (!id) ++mChangeStats.engineAssignedIds;
            const MaterialId mid = id ? id : reserveMaterialId();   // reserved by the host or here (U3 stage 3)
            mMaterials[mid] = rec;
            return mid;
        }
        // THE SKINNED SILHOUETTE. HlmsUnlit has no skeletal path in this engine
        // (`hlms_skeleton` appears only in the Pbs templates), so an unlit hull
        // over a rigged mesh is welded to the bind pose while the character
        // animates away from it — which is not a subtle artefact: it is a
        // second, solid, selection-coloured body standing in the scene.
        //
        // HlmsPbs skins, so the same silhouette is built there and made unlit IN
        // EFFECT: no diffuse, no specular, no metal, the colour as EMISSIVE.
        // Emissive is added straight to the shaded result, so with everything
        // else at zero the shell renders the flat selection colour — and it
        // deforms, which is the whole point. `rec.unlit` stays TRUE because it
        // means "an overlay, not scene geometry" everywhere else in this file
        // (GI participation, render-queue choice); rec.pbsBacked is what tells
        // hlmsFor which Hlms actually owns the datablock.
        rec.pbsBacked = true;
        auto *hlmsPbs = static_cast<Ogre::HlmsPbs *>(mRoot->getHlmsManager()->getHlms(Ogre::HLMS_PBS));
        auto *db = static_cast<Ogre::HlmsPbsDatablock *>(hlmsPbs->createDatablock(
            Ogre::IdString(rec.datablockName), rec.datablockName, macro, Ogre::HlmsBlendblock(), Ogre::HlmsParamVec()));
        db->setWorkflow(Ogre::HlmsPbsDatablock::MetallicWorkflow);
        db->setDiffuse(Ogre::Vector3::ZERO);
        db->setSpecular(Ogre::Vector3::ZERO);
        db->setMetalness(0.0f);
        db->setRoughness(1.0f);
        db->setEmissive(Ogre::Vector3(c.r, c.g, c.b));
        // The shell is a UI affordance, not geometry: it must not throw a
        // shadow of the character it outlines.
        db->setReceiveShadows(false);
        if (!id) ++mChangeStats.engineAssignedIds;
        const MaterialId mid = id ? id : reserveMaterialId();   // reserved by the host or here (U3 stage 3)
        mMaterials[mid] = rec;
        return mid;
    } JAH_CATCH(mError, 0);
}

bool OgreScene::setUnlitMaterial(MaterialId id, const Colour &c) {
    if (postScene([=](OgreScene &s) { return s.setUnlitMaterial(id, c); })) return true;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setUnlitMaterial");
    auto it = mMaterials.find(id);
    if (it == mMaterials.end() || !it->second.unlit) return false;
    JAH_TRY {
        // The skinned silhouette's colour lives in a Pbs datablock's EMISSIVE
        // (createOutlineMaterial), so the one setter the host calls has to know
        // both shapes — a live outline-colour change must reach either.
        if (it->second.pbsBacked) {
            auto *pbs = static_cast<Ogre::HlmsPbsDatablock *>(
                hlmsFor(it->second)->getDatablock(Ogre::IdString(it->second.datablockName)));
            if (!pbs) return false;
            if (pbs->getEmissive() != Ogre::Vector3(c.r, c.g, c.b)) noteRasterChange();   // (REDS-C8 ruling 17'' (b))
            pbs->setEmissive(Ogre::Vector3(c.r, c.g, c.b));
            return true;
        }
        auto *db = static_cast<Ogre::HlmsUnlitDatablock *>(hlmsFor(it->second)->getDatablock(Ogre::IdString(it->second.datablockName)));
        if (!db) return false;
        // (REDS-C8 ruling 17'' (b): an overlay's colour - the gizmo's hover, the outline's - is a raster change)
        if (db->getColour() != toOgre(c)) noteRasterChange();
        // A LIVE ALPHA CROSSING SWAPS THE BLENDBLOCK (GIZMO-2 item 4). The
        // colour is a shader constant and costs a const-buffer write; whether
        // the surface BLENDS is rasterizer state, chosen once at creation from
        // the same threshold — so an overlay handed a half-alpha colour after
        // it was created would have kept writing an opaque pixel and simply
        // ignored the alpha. Swapping it here is all it takes:
        //   * SBT_TRANSPARENT_ALPHA is exactly what createUnlitMaterial picks
        //     for an alpha < 1 colour, so the two paths cannot diverge;
        //   * a transparent blendblock carries mIsTransparent, which sits ABOVE
        //     the depth and material fields in RenderQueue's sort hash
        //     (OgreRenderQueue.cpp:285-311) — so a blended overlay is drawn
        //     after the opaque ones of the same queue, back to front, with no
        //     ordering work of ours;
        //   * an ON-TOP part's macroblock follows it: blended, it writes no
        //     depth (it must not hide what is behind it), opaque it does — the
        //     rule createUnlitMaterial applies at creation (GIZMO-DEPTH-1), so
        //     the two paths cannot diverge either. A depth-TESTED overlay keeps
        //     the depth behaviour it was created with.
        const bool wantBlend = c.a < kUnlitOpaqueAlpha;
        if (wantBlend != it->second.blended) {
            Ogre::HlmsBlendblock blend;
            if (wantBlend) {
                blend.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);
                keepComposedAlpha(blend);   // (ruling 23)
            }
            db->setBlendblock(blend);
            if (it->second.onTop) {
                Ogre::HlmsMacroblock macro = *db->getMacroblock();
                macro.mDepthWrite = !wantBlend;
                db->setMacroblock(macro);
            }
            it->second.blended = wantBlend;
            // ...AND ITS SUB-GROUP (GIZMO-ORDER-1): an on-top part that starts or stops blending moves between
            // its stated order and the blended parts' sub-group, which keeps it after every opaque one.
            if (it->second.onTop)
                for (auto &kv : mNodes)
                    if (kv.second.materialRef == id && kv.second.item) fileSubGroup(kv.second, it->second);
        }
        db->setColour(toOgre(c));
        return true;
    } JAH_CATCH(mError, false);
}

// ---- THE CULL TWINS (CULL-MODE-2) ----
//
// The owner's rule (2026-09-29): a primitive is one-sided like every imported
// model, and a user makes ONE OBJECT two-sided. The document says it per node
// (MeshNode::faceCullingMode); Ogre culls per DATABLOCK (the macroblock), and a
// material is worn by many nodes. So a node whose cull differs from its
// material's own wears the material's CULL TWIN: a second datablock of the same
// Hlms, built from the same record the family switch builds from, differing in
// the macroblock's cull and the two-sided lighting only. One per (material, cull)
// actually worn — never one per node — made on first wear, written by every write
// to its master (syncCullTwins), destroyed when no Item wears it (sweepCullTwins)
// and always before its master (destroyCullTwins). A twin is an ordinary PBS
// datablock to everyone downstream: the Atom split routes it by its own
// macroblock (a Back twin of a two-sided material goes to Atom in the one-sided
// bucket of its permutation — HlmsAtom's key is the permutation, the texture set and
// the const-buffer pool, not the macro state; a TwoSided twin goes to Atom drawn from
// both sides, in the two-sided permutation's bucket — ATOM-TWO-SIDED-1; a Front twin
// stays on PBS, the split's `cullFront`), the voxelisers convert it by pointer and are told
// when it dies (noteGiDatablockDied), and HlmsAtom forgets it first
// (forgetDecodeTwinOf). THE RAYS need nothing: every instance is traced
// two-sided (TRIANGLE_FACING_CULL_DISABLE), so a one-sided object's back face is
// still hit — which is the physics of a closed shape, seen from outside or in.

Ogre::HlmsDatablock *OgreScene::wornDatablock(const Node &n, MaterialRec &rec) {
    if (n.faceCull == FaceCull::Material || !cullTwinnable(rec) ||
        n.faceCull == resolveCull(FaceCull::Material))
        return hlmsFor(rec)->getDatablock(Ogre::IdString(rec.datablockName));
    return cullTwinOf(rec, n.faceCull);
}

void OgreScene::applyRecTo(MaterialRec &rec, Ogre::HlmsDatablock *db, FaceCull cull) {
    if (rec.shadingUnlit) {
        auto *udb = static_cast<Ogre::HlmsUnlitDatablock *>(db);
        if (rec.distortion) applyDistortion(udb, rec.params, cull);
        else                applyUnlit(udb, rec.params, cull);
        return;
    }
    applyPbr(static_cast<Ogre::HlmsPbsDatablock *>(db), rec.params, mRefractionsActive, cull);
}

Ogre::HlmsDatablock *OgreScene::cullTwinOf(MaterialRec &rec, FaceCull cull) {
    CullTwin &t = rec.cullTwins[cullTwinIndex(cull)];
    Ogre::Hlms *hlms = hlmsFor(rec);
    if (!t.datablockName.empty())
        if (Ogre::HlmsDatablock *db = hlms->getDatablock(Ogre::IdString(t.datablockName))) return db;
    t = CullTwin();
    t.datablockName = processUniqueName("cull");
    Ogre::HlmsDatablock *db = hlms->createDatablock(
        Ogre::IdString(t.datablockName), t.datablockName,
        Ogre::HlmsMacroblock(), Ogre::HlmsBlendblock(), Ogre::HlmsParamVec());
    ++mCullTwinCount;
    mTwinOwners[db] = TwinOwner{ &rec, &t };
    // A candidate from birth: made for a wearer that may never arrive (a throw
    // between here and the setDatablock), it must not outlive its grace unworn.
    noteTwinLetGo(db);
    // THE FAMILY SWITCH'S BUILD, with the node's cull: params, then every tracked
    // map (the reflection slot included — a blank record binds it), then pieces.
    applyRecTo(rec, db, cull);
    bindTrackedTexturesInto(rec, db, t.bound);
    if (!rec.unlit) bindTrackedPiecesInto(rec, static_cast<Ogre::HlmsPbsDatablock *>(db));
    markIblMipmapsDirty();
    return db;
}

void OgreScene::syncCullTwins(MaterialRec &rec) {
    if (!mCullTwinCount || !cullTwinnable(rec)) return;
    Ogre::Hlms *hlms = hlmsFor(rec);
    for (size_t i = 0; i < 3; ++i) {
        CullTwin &t = rec.cullTwins[i];
        if (t.datablockName.empty()) continue;
        Ogre::HlmsDatablock *db = hlms->getDatablock(Ogre::IdString(t.datablockName));
        if (!db) continue;
        applyRecTo(rec, db, FaceCull(i + 1));
        bindTrackedTexturesInto(rec, db, t.bound);
        if (rec.unlit) continue;
        auto *pdb = static_cast<Ogre::HlmsPbsDatablock *>(db);
        // The reflection slot's value is DERIVED (override, else the scene's cube,
        // gated on PCC) and can move with no tracked map moving — the master's
        // writers set it directly, so the twin asks the same one function.
        Ogre::TextureGpu *rt = reflectionTexFor(rec);
        if (pdb->getTexture(Ogre::PBSM_REFLECTION) != rt) pdb->setTexture(Ogre::PBSM_REFLECTION, rt);
        bindTrackedPiecesInto(rec, pdb);
    }
}

void OgreScene::destroyCullTwin(MaterialRec &rec, CullTwin &t) {
    if (t.datablockName.empty()) return;
    Ogre::Hlms *hlms = hlmsFor(rec);
    if (Ogre::HlmsDatablock *db = hlms->getDatablock(Ogre::IdString(t.datablockName))) {
        if (t.candidate)   // the list holds each twin once; a dead one leaves it now
            mTwinCandidates.erase(std::remove(mTwinCandidates.begin(), mTwinCandidates.end(), db),
                                  mTwinCandidates.end());
        mTwinOwners.erase(db);
        mPhoton.noteGiDatablockDied(db);   // the voxelisers cache conversions by pointer
        forgetDecodeTwinOf(db);    // its decode twin dies first (HlmsAtom.h)
        hlms->destroyDatablock(Ogre::IdString(t.datablockName));
    }
    t = CullTwin();
    if (mCullTwinCount) --mCullTwinCount;
}

void OgreScene::destroyCullTwins(MaterialRec &rec) {
    for (CullTwin &t : rec.cullTwins) destroyCullTwin(rec, t);
}

void OgreScene::noteTwinLetGo(const Ogre::HlmsDatablock *db) {
    if (!db || mTwinOwners.empty()) return;
    auto it = mTwinOwners.find(db);
    if (it == mTwinOwners.end()) return;
    mCullTwinSweep = true;
    if (it->second.twin->candidate) return;   // listed already: the list stays bounded
    it->second.twin->candidate = true;
    mTwinCandidates.push_back(db);
}

void OgreScene::noteTwinsLetGo(const Ogre::Item *item) {
    if (!item || mTwinOwners.empty()) return;
    for (size_t i = 0; i < item->getNumSubItems(); ++i)
        noteTwinLetGo(item->getSubItem(i)->getDatablock());
}

void OgreScene::wearDatablock(Ogre::Item *item, Ogre::HlmsDatablock *db) {
    noteTwinsLetGo(item);
    item->setDatablock(db);
}

void OgreScene::wearDatablock(Ogre::SubItem *sub, Ogre::HlmsDatablock *db) {
    noteTwinLetGo(sub->getDatablock());
    sub->setDatablock(db);
}

// THE SWEEP VISITS THE CANDIDATES ONLY (CULL-TWIN-DEBTS-1). It used to collect the
// datablock of every sub-item of every Item in the scene into a set whenever any
// attach, detach or material swap happened while a twin lived — O(items) for an
// event that concerns one Item. A twin's wearers are what Ogre itself keeps for
// every datablock (the linked renderables a setDatablock adds and removes), so
// the question "is it free?" is one read of that list, for the twins somebody let
// go of. And a twin found free is not destroyed on the spot: it waits
// kCullTwinGraceFrames of this scene's frames, so a cull toggled per frame wears
// the same twin again instead of building a datablock per frame.
void OgreScene::sweepCullTwins() {
    ++mCullSweepTick;
    if (!mCullTwinSweep) return;
    mCullTwinSweep = false;
    JAH_TRY {
        std::vector<const Ogre::HlmsDatablock *> keep;
        for (const Ogre::HlmsDatablock *db : mTwinCandidates) {
            auto it = mTwinOwners.find(db);
            if (it == mTwinOwners.end()) continue;   // (a dead twin leaves the list as it dies)
            CullTwin &t = *it->second.twin;
            if (!db->getLinkedRenderables().empty()) { t.unwornSince = 0; t.candidate = false; continue; }
            if (!t.unwornSince) t.unwornSince = mCullSweepTick + 1u;
            if (mCullSweepTick + 1u - t.unwornSince >= kCullTwinGraceFrames) {
                t.candidate = false;   // off the list by the swap below, not by destroyCullTwin
                destroyCullTwin(*it->second.rec, t);
                continue;
            }
            keep.push_back(db);
        }
        mTwinCandidates.swap(keep);
        mCullTwinSweep = !mTwinCandidates.empty();
    } JAH_CATCH(mError, );
}

void OgreScene::setNodeFaceCull(NodeId id, FaceCull cull) {
    if (postScene([=](OgreScene &s) { s.setNodeFaceCull(id, cull); return s.mNodes.count(id) != 0; })) return;   // U3 4a: a message
    JAH_HOST_CALL("Scene::setNodeFaceCull");
    auto it = mNodes.find(id);
    if (it == mNodes.end()) {   // (2e e1: never a silent no-op - OgreScene.cpp, unknownNode's words)
        mError = "Scene::setNodeFaceCull: node " + std::to_string(id) + " is not a node of this scene";
        return;
    }
    Node &n = it->second;
    if (n.faceCull == cull) return;
    noteRasterChange();   // (REDS-C8 ruling 17'' (b))
    n.faceCull = cull;
    if (!n.item || !n.materialRef) return;   // applied when the geometry arrives
    auto mit = mMaterials.find(n.materialRef);
    if (mit == mMaterials.end()) return;
    JAH_TRY {
        Ogre::HlmsDatablock *db = wornDatablock(n, mit->second);
        if (!db || n.item->getSubItem(0)->getDatablock() == db) return;
        // THE setNodeMaterial SHAPE: the live Item changes datablock in place; its
        // caster shape and its GPU-scene flags word follow, and the volume owes the
        // ITEM'S BOX only (the voxelisers convert the new datablock by pointer).
        wearDatablock(n.item, db);   // the one it wore may be free now
        markShadowShapeDirty(n);
        markGpuSlotDirty(n);
        // NO VOXEL MOVED (CULL-TWIN-DEBTS-1): the voxelisers read neither the
        // macroblock's cull nor the two-sided lighting (they convert the datablock
        // by pointer to the same albedo/emissive), so a cull edit used to buy a
        // re-voxelisation of the Item's box for an identical volume. What DOES see
        // a cull is a rasterised capture: the probe grid, when it sees the item.
        if (probeSeesItem(n)) staleProbeGrid(GiStaleReason::Moved);
        // A planar mirror refuses a two-sided item (OgrePlanar.cpp): re-derived.
        rederiveReflector(id, n);
    } JAH_CATCH(mError, );
}

FaceCull OgreScene::nodeFaceCull(NodeId id) const {
    auto it = mNodes.find(id);
    return it == mNodes.end() ? FaceCull::Material : it->second.faceCull;
}

}}}  // namespace jahshaka::engine::detail
