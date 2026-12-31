// THE REFERENCE's TABLES (PHOTON-REBUILD S0 a2): ReferenceTables.h says what and why. Pure: no Ogre, no engine state.
#include "ReferenceTables.h"

#include <algorithm>
#include <cmath>

namespace jahshaka { namespace engine {

namespace {

void refuse(ReferenceTables &t, ReferenceRefusal what, size_t subject)
{
    t.refusals.push_back(ReferenceRefused{what, uint32_t(subject)});
}

/// The five base maps the kernel reads, in the row's byte order.
constexpr PbrTextureSlot kBaseSlots[5] = {PbrTextureSlot::Albedo, PbrTextureSlot::Emissive, PbrTextureSlot::Roughness,
                                          PbrTextureSlot::Metalness, PbrTextureSlot::Normal};
constexpr PbrTextureSlot kDetailSlots[5] = {PbrTextureSlot::Detail0, PbrTextureSlot::Detail1,
                                            PbrTextureSlot::Detail0Nm, PbrTextureSlot::Detail1Nm,
                                            PbrTextureSlot::DetailWeight};

uint32_t bindingOf(ReferenceTables &t, uint32_t textureId)
{
    if (textureId == 0) return kReferenceNoTexture;
    const auto it = std::find(t.textures.begin(), t.textures.end(), textureId);
    const size_t at = size_t(it - t.textures.begin());
    if (it == t.textures.end()) t.textures.push_back(textureId);
    return at < kReferenceMaxTextures ? uint32_t(at) : kReferenceNoTexture;
}

void refuseMaterial(ReferenceTables &t, const ReferenceMaterialIn &m, size_t i)
{
    const PbrParams &p = m.params;
    if (p.shadingModel == ShadingModel::Unlit) refuse(t, ReferenceRefusal::Unlit, i);
    if (p.shadingModel == ShadingModel::Distortion) refuse(t, ReferenceRefusal::Distortion, i);
    if (m.customPiece) refuse(t, ReferenceRefusal::CustomPiece, i);
    switch (p.alphaMode) {
    case PbrAlphaMode::Opaque:     break;
    case PbrAlphaMode::Cutout:     break;   // read: the kernel's own candidate test (rq_reference.comp refSolid)
    case PbrAlphaMode::Blend:      break;   // read: a chance at the candidate, its coverage (refSolid)
    case PbrAlphaMode::Glass:      refuse(t, ReferenceRefusal::AlphaGlass, i); break;
    case PbrAlphaMode::Additive:   refuse(t, ReferenceRefusal::AlphaAdditive, i); break;
    case PbrAlphaMode::Modulate:   refuse(t, ReferenceRefusal::AlphaModulate, i); break;
    case PbrAlphaMode::Refractive: refuse(t, ReferenceRefusal::AlphaRefractive, i); break;
    }
    if (p.clearCoat > 0.0f) refuse(t, ReferenceRefusal::ClearCoat, i);   // 0 is inert (applyPbr)
    if (p.uvVelocity[0] != 0.0f || p.uvVelocity[1] != 0.0f) refuse(t, ReferenceRefusal::UvVelocity, i);
    if (p.workflow == PbrParams::Workflow::Specular) refuse(t, ReferenceRefusal::SpecularWorkflow, i);
    if (!p.receiveShadows) refuse(t, ReferenceRefusal::ReceiveShadowsOff, i);
    // A detail layer changes the surface only through a bound map (setDetailMapProperties sets nothing without one).
    for (PbrTextureSlot s : kDetailSlots)
        if (m.texture[size_t(s)] != 0) { refuse(t, ReferenceRefusal::DetailLayer, i); break; }
    if (m.texture[size_t(PbrTextureSlot::Reflection)] != 0) refuse(t, ReferenceRefusal::ReflectionCubemap, i);
    // Read by HlmsPbs only with an emissive map bound (OgreHlmsPbs.cpp calculateHashForPreCreate).
    if (p.emissiveAsLightmap && m.texture[size_t(PbrTextureSlot::Emissive)] != 0)
        refuse(t, ReferenceRefusal::EmissiveAsLightmap, i);
}

ReferenceMaterialRow materialRow(ReferenceTables &t, const ReferenceMaterialIn &m)
{
    const PbrParams &p = m.params;
    ReferenceMaterialRow r{};
    r.albedo[0] = p.albedo.r; r.albedo[1] = p.albedo.g; r.albedo[2] = p.albedo.b;
    const bool fresnel = p.workflow != PbrParams::Workflow::Metallic;
    r.metalness = fresnel ? 0.0f : p.metalness;
    if (!fresnel) {
        r.f0[0] = r.f0[1] = r.f0[2] = 0.04f;   // 800.PixelShader_piece_ps.any:361
    } else if (p.useFresnelColour) {
        // setFresnel(f0, separate): a scalar F0 keeps the red channel alone (OgreHlmsPbsDatablock.cpp setFresnel).
        r.f0[0] = p.fresnelColour.r;
        r.f0[1] = p.separateFresnel ? p.fresnelColour.g : p.fresnelColour.r;
        r.f0[2] = p.separateFresnel ? p.fresnelColour.b : p.fresnelColour.r;
    } else {
        const float ior = std::max(1.0f, p.ior);   // applyPbr's formula and clamp
        const float f = (1.0f - ior) / (1.0f + ior);
        r.f0[0] = r.f0[1] = r.f0[2] = f * f;
    }
    r.roughness = std::max(p.roughness, 1e-4f);
    r.specular[0] = p.specularColour.r; r.specular[1] = p.specularColour.g; r.specular[2] = p.specularColour.b;
    r.normalMapWeight = p.normalMapWeight;
    r.emissive[0] = p.emissive.r; r.emissive[1] = p.emissive.g; r.emissive[2] = p.emissive.b;
    r.alphaCutoff = p.alphaMode == PbrAlphaMode::Blend ? p.alpha : p.alphaCutoff;
    // THE UV TRANSFORM exactly as applyPbr resolves it for the datablock's user values (double, then float).
    const double kPi = 3.14159265358979323846;
    const double th = double(p.uvRotation) * kPi / 180.0;
    const double c = std::cos(th), sn = std::sin(th);
    const double ox = double(p.uvOffset[0]) - 0.5, oy = double(p.uvOffset[1]) - 0.5;
    r.uvScale[0] = p.uvScale[0]; r.uvScale[1] = p.uvScale[1];
    r.uvBias[0] = float(c * ox - sn * oy + 0.5);
    r.uvBias[1] = float(sn * ox + c * oy + 0.5);
    r.uvCos = float(c); r.uvSin = float(sn);
    uint32_t tex[5];
    for (size_t k = 0; k < 5; ++k) tex[k] = bindingOf(t, m.texture[size_t(kBaseSlots[k])]);
    r.textures = tex[0] | (tex[1] << 8) | (tex[2] << 16) | (tex[3] << 24);
    uint32_t address = 0;
    for (size_t k = 0; k < 5; ++k) address |= (uint32_t(p.address[size_t(kBaseSlots[k])]) & 3u) << (2 * k);
    r.bits = tex[4] | (p.alphaMode == PbrAlphaMode::Cutout ? 1u << 8 : 0u) |
             (p.alphaMode == PbrAlphaMode::Blend ? 1u << 11 : 0u) | (fresnel ? 1u << 9 : 0u) |
             (fresnel && p.separateFresnel ? 1u << 10 : 0u) | (address << 16);
    return r;
}

ReferenceLightRow lightRow(const ReferenceLightIn &l)
{
    ReferenceLightRow r{};
    for (int k = 0; k < 3; ++k) { r.position[k] = l.position[k]; r.direction[k] = l.direction[k]; }
    r.type = uint32_t(l.type);
    r.range = l.range;
    r.intensity[0] = l.diffuse.r * l.powerScale;
    r.intensity[1] = l.diffuse.g * l.powerScale;
    r.intensity[2] = l.diffuse.b * l.powerScale;
    r.sourceRadius = l.sourceRadius;
    if (l.type == LightType::Spot) {   // HlmsPbs's packing, in float as it computes it
        r.spot[0] = 1.0f / (std::cos(l.spotInner * 0.5f) - std::cos(l.spotOuter * 0.5f));
        r.spot[1] = std::cos(l.spotOuter * 0.5f);
        r.spot[2] = l.spotFalloff;
    }
    if (l.type == LightType::Area) {
        for (int k = 0; k < 3; ++k) { r.rectHalfX[k] = l.rectHalfX[k]; r.rectHalfY[k] = l.rectHalfY[k]; }
        r.doubleSided = l.doubleSided ? 1.0f : 0.0f;
    }
    return r;
}

}  // namespace

ReferenceTables buildReferenceTables(const ReferenceSceneIn &scene)
{
    ReferenceTables t;
    for (size_t i = 0; i < scene.materials.size(); ++i) {
        refuseMaterial(t, scene.materials[i], i);
        t.materials.push_back(materialRow(t, scene.materials[i]));
    }
    if (t.textures.size() > kReferenceMaxTextures) refuse(t, ReferenceRefusal::TooManyTextures, 0);

    for (size_t i = 0; i < scene.instances.size(); ++i) {
        const ReferenceInstanceIn &n = scene.instances[i];
        if (n.material >= scene.materials.size()) continue;   // the walk never hands one; nothing to read
        if (n.slot >= t.slots.size()) {
            t.slots.resize(size_t(n.slot) + 1, kReferenceNoRow);
            t.slotTangents.resize(size_t(n.slot) + 1, kReferenceNoRow);
        }
        t.slotTangents[n.slot] = n.tangentOffset;
        // the cull as the raster resolves it: Material -> Back (OgreScene::resolveCull)
        const uint32_t cull = n.cull == FaceCull::Front      ? kReferenceCullFront
                              : n.cull == FaceCull::TwoSided ? kReferenceCullTwoSided
                                                             : kReferenceCullBack;
        t.slots[n.slot] = (n.material & kReferenceSlotRowMask) | (cull << kReferenceSlotCullShift);
        if (!n.traced) refuse(t, ReferenceRefusal::DrawnNotTraced, i);
        const ReferenceMaterialIn &m = scene.materials[n.material];
        if (m.params.alphaMode == PbrAlphaMode::Cutout && !n.alphaTested) refuse(t, ReferenceRefusal::CutoutTracedOpaque, i);
        if (m.texture[size_t(PbrTextureSlot::Normal)] != 0 && !n.meshHasTangents)
            refuse(t, ReferenceRefusal::NormalMapWithoutTangents, i);
        // A non-caster stops no shadow ray of the engine (only kRayMaskCaster's do: jah_lamp_ray.glsl) and no shadow
        // map; every surface stops the reference's.
        if (!n.castShadows) refuse(t, ReferenceRefusal::ObjectCastsNoShadow, i);
    }

    if (scene.lights.size() > kReferenceMaxLights) refuse(t, ReferenceRefusal::TooManyLights, 0);
    for (size_t i = 0; i < scene.lights.size(); ++i) {
        const ReferenceLightIn &l = scene.lights[i];
        if (l.profile) refuse(t, ReferenceRefusal::IesProfile, i);
        if (l.specular.r != l.diffuse.r || l.specular.g != l.diffuse.g || l.specular.b != l.diffuse.b)
            refuse(t, ReferenceRefusal::LightSpecularColour, i);
        if (!l.castShadows && l.type != LightType::Area) refuse(t, ReferenceRefusal::LightCastsNoShadow, i);
        // A channel changes the picture only where a light and an object share no bit (Lights.h lightMask).
        for (const ReferenceInstanceIn &n : scene.instances)
            if ((l.lightMask & n.lightMask) == 0u) { refuse(t, ReferenceRefusal::LightChannels, i); break; }
        t.lights.push_back(lightRow(l));
    }

    // THE SKY (ReferenceTables.h): constant when none is drawn and the ambient is uniform (only the constant term), the
    // radiance its sh[0..2] hold; the atmosphere read; any other refused by the trace only where a path reaches it.
    bool uniform = true;
    for (size_t k = 3; k < 27; ++k) uniform = uniform && scene.ambientSh[k] == 0.0f;
    t.skyDrawn = scene.skyDrawn;
    t.skyAtmosphere = scene.skyDrawn && scene.skyAtmosphere;
    t.skyConstant = uniform && !scene.skyDrawn;
    if (t.skyConstant) for (size_t c = 0; c < 3; ++c) t.sky[c] = scene.ambientSh[c];
    if (scene.fog) refuse(t, ReferenceRefusal::Fog, 0);
    if (scene.particles) refuse(t, ReferenceRefusal::Particles, 0);
    if (scene.billboards) refuse(t, ReferenceRefusal::Billboards, 0);
    if (scene.decals) refuse(t, ReferenceRefusal::Decals, 0);
    return t;
}

}}  // namespace jahshaka::engine
