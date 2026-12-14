#pragma once
// THE REFERENCE's TABLES (PHOTON-REBUILD S0 a2; SPECS/team/architect/DESIGN-photon-S0.md § 1 "THE MATERIAL, WITHOUT THE
// POOL" and "THE LIGHTS"): the rows the reference kernel reads, built on the CPU by this file alone from what the raster
// itself shades with - a material's PbrParams (the very struct OgreScene::applyPbr turns into the datablock) and each
// Ogre::Light's own values - never from Photon's stores, its pool or its light list. PURE: std and the engine's neutral
// types only (the CPU row engine.reference_tables compiles ReferenceTables.cpp alone); the walk of the live scene that
// fills the inputs is OgreRayQueryReference.cpp's.
#include "jahshaka/engine/Lights.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Reference.h"

#include <cstdint>
#include <vector>

namespace jahshaka { namespace engine {

constexpr uint32_t kReferenceMaxTextures = 32;   ///< the kernel's sampler bindings (design § 1: a written-out select)
constexpr uint32_t kReferenceMaxLights = 64;
constexpr uint32_t kReferenceNoTexture = 0xFFu;   ///< a row's texture byte for "none"
constexpr uint32_t kReferenceNoRow = 0xFFFFFFFFu; ///< a slot no traced instance holds

/// A MATERIAL as the raster has it: its parameters and the TextureId bound in each slot (0 = none).
struct ReferenceMaterialIn {
    PbrParams params;
    uint32_t texture[size_t(PbrTextureSlot::Count)] = {};
};

/// A TRACED INSTANCE: its TLAS custom index (the GPU scene slot, rq_tlas_write.comp), the material it wears (an index
/// into ReferenceSceneIn::materials: a node renders one mesh with one material, Engine.h attachMesh), whether its mesh
/// carries QTangents, whether it casts a shadow (Scene::setNodeCastShadow) and its lighting channels
/// (Scene::setNodeLightMask). No face cull: every instance is traced from both sides (rq_tlas_write.comp's
/// TRIANGLE_FACING_CULL_DISABLE), and the reference follows the TLAS's surfaces.
struct ReferenceInstanceIn {
    uint32_t slot = 0;
    uint32_t material = 0;
    bool meshHasTangents = false;
    bool castShadows = true;
    uint32_t lightMask = 0xFFFFFFFFu;
};

/// A LIGHT as its Ogre::Light holds it, in world space (OgreScene::setLight writes these): the colours, the power scale
/// (intensity x pi), the attenuation's range and source radius, the spot's FULL inner and outer angles in radians and its
/// falloff, the direction it shines.
struct ReferenceLightIn {
    LightType type = LightType::Point;
    float position[3] = {0.0f, 0.0f, 0.0f};
    float direction[3] = {0.0f, 0.0f, -1.0f};
    Colour diffuse = Colour(1.0f, 1.0f, 1.0f);
    Colour specular = Colour(1.0f, 1.0f, 1.0f);
    float powerScale = 1.0f;
    float range = 10.0f;
    float sourceRadius = 0.1f;
    float spotInner = 0.0f, spotOuter = 0.0f, spotFalloff = 1.0f;
    bool castShadows = true;
    bool profile = false;   ///< an IES profile is assigned
    uint32_t lightMask = 0xFFFFFFFFu;
};

struct ReferenceSceneIn {
    std::vector<ReferenceMaterialIn> materials;
    std::vector<ReferenceInstanceIn> instances;
    std::vector<ReferenceLightIn> lights;
    bool fog = false, particles = false, decals = false;
};

/// ONE MATERIAL ROW, six vec4 (rq_reference.comp reads the same layout). The kernel's surface: diffuse colour
/// albedo x (1 - metalness), F0 = mix(f0, albedo, metalness), the lobe x specular (kS), alpha = max(roughness^2, 0.001)
/// (the fork's 800.PixelShader_piece_ps.any:354-362, :392-396; JahBrdf). `f0` is the dielectric F0: the metallic
/// workflow's constant 0.04, or SpecularAsFresnel's resolved F0 with metalness 0 (that workflow never lerps).
struct ReferenceMaterialRow {
    float albedo[3] = {}; float metalness = 0.0f;
    float f0[3] = {}; float roughness = 0.0f;   ///< the datablock's: max(roughness, 1e-4) (OgreMaterials.cpp applyPbr)
    float specular[3] = {}; float normalMapWeight = 0.0f;
    float emissive[3] = {}; float alphaCutoff = 0.0f;
    float uvScale[2] = {}; float uvBias[2] = {};  ///< uv' = R (uv x scale) + bias, applyPbr's pre-resolved form
    float uvCos = 1.0f; float uvSin = 0.0f;       ///< R = (cos, -sin; sin, cos)
    /// albedo | emissive << 8 | roughness << 16 | metalness << 24: each a binding index, kReferenceNoTexture = none
    uint32_t textures = 0xFFFFFFFFu;
    /// normal | alpha mode (0 opaque, 1 cutout) << 8 | SpecularAsFresnel << 9 | address modes << 16 (two bits each,
    /// PbrParams::AddressMode, in the order albedo, emissive, roughness, metalness, normal)
    uint32_t bits = kReferenceNoTexture;
};
static_assert(sizeof(ReferenceMaterialRow) == 96, "six vec4");

/// ONE LIGHT ROW, four vec4. `intensity` is the light's diffuse colour x its power scale: the radiant intensity of a
/// point or spot light (HlmsPbs lights a facing Lambert surface of albedo a at d to a / pi x intensity / d^2), the
/// irradiance a directional light gives a facing surface. `spot` = HlmsPbs's own packing (OgreHlmsPbs.cpp fillBuffers):
/// (1 / (cos(inner / 2) - cos(outer / 2)), cos(outer / 2), falloff); zero for the other types.
struct ReferenceLightRow {
    float position[3] = {}; uint32_t type = 0;   ///< LightType's value
    float direction[3] = {}; float range = 0.0f; ///< the direction the light shines
    float intensity[3] = {}; float sourceRadius = 0.0f;
    float spot[3] = {}; float unused = 0.0f;
};
static_assert(sizeof(ReferenceLightRow) == 64, "four vec4");

struct ReferenceTables {
    std::vector<ReferenceMaterialRow> materials;   ///< one per input material, in its order
    std::vector<uint32_t> slots;                   ///< indexed by slot: its material row; kReferenceNoRow none
    std::vector<ReferenceLightRow> lights;         ///< one per input light, in its order
    std::vector<uint32_t> textures;                ///< the TextureId at each binding, first use first
    std::vector<ReferenceRefused> refusals;        ///< empty = the scene is evaluated exactly
};

ReferenceTables buildReferenceTables(const ReferenceSceneIn &scene);

}}  // namespace jahshaka::engine
