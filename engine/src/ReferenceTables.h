#pragma once
// THE REFERENCE's TABLES (PHOTON-REBUILD S0 a2; SPECS/REFEREE_SPEC.md "THE MATERIAL, WITHOUT THE
// POOL" and "THE LIGHTS"): the rows the reference kernel reads, built on the CPU by this file alone from what the raster
// itself shades with - a material's PbrParams (the very struct OgreScene::applyPbr turns into the datablock) and each
// Ogre::Light's own values - never from Photon's stores, its pool or its light list. PURE: std and the engine's neutral
// types only (the CPU row engine.reference_tables compiles ReferenceTables.cpp alone); the walk of the live scene that
// fills the inputs is OgreRayQueryReference.cpp's.
#include "jahshaka/engine/Lights.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Reference.h"

#include <cstdint>
#include <string>
#include <vector>

namespace Ogre { class TextureGpu; }

namespace jahshaka { namespace engine {

constexpr uint32_t kReferenceMaxTextures = 32;   ///< the kernel's sampler bindings (design § 1: a written-out select)
constexpr uint32_t kReferenceMaxLights = 64;
constexpr uint32_t kReferenceNoTexture = 0xFFu;   ///< a row's texture byte for "none"
constexpr uint32_t kReferenceNoRow = 0xFFFFFFFFu; ///< a slot no traced instance holds

/// A MATERIAL as the raster has it: its parameters, the TextureId bound in each slot (0 = none) and whether a custom
/// shader piece is bound at any stage (Scene::setMaterialCustomPiece: it rewrites the surface, moves vertices or adds
/// its own emission - refused).
struct ReferenceMaterialIn {
    PbrParams params;
    uint32_t texture[size_t(PbrTextureSlot::Count)] = {};
    bool customPiece = false;
};

/// A DRAWN INSTANCE: its TLAS custom index (the GPU scene slot, rq_tlas_write.comp), the material it wears (an index
/// into ReferenceSceneIn::materials: a node renders one mesh with one material, Engine.h attachMesh), whether its mesh
/// carries QTangents, whether it casts a shadow (Scene::setNodeCastShadow), its lighting channels
/// (Scene::setNodeLightMask), whether it is in the acceleration structure (the GPU scene's kGpuRayTraced: a backdrop or
/// a rigged item before its skin cache is drawn and not traced - refused), whether its instance is ALPHA-TESTED there
/// (kGpuAlphaTested: FORCE_NO_OPAQUE, so its triangles reach the kernel's candidate test - a cut-out without it is
/// refused, never trusted), the byte offset of its vertices' float4 tangent (the GPU scene's raster word 1, the one the
/// raster's own decode reads; 0xFFFFFFFF none) and its FACE CULL (Scene::setNodeFaceCull).
/// THE FACE CULL (the lead's rulings, 2026-12-14): resolved as the raster resolves it (Material -> Back,
/// OgreScene::resolveCull), it rides the slot's word. At the CAMERA's vertex the kernel draws exactly what the raster
/// draws - a culled face is passed through to what lies behind it, a drawn back face is lit as seen. At every LATER
/// vertex a TWO-SIDED surface shades on both sides, and a ONE-SIDED surface's back (the face its cull removes: the
/// geometric back for Back, the front for Front) BLOCKS AND RETURNS NO LIGHT - the engine's own law, the back of a
/// one-sided surface is the inside of a solid (gi.back_face_blocks). Every shadow ray is blocked by either side.
struct ReferenceInstanceIn {
    uint32_t slot = 0;
    uint32_t material = 0;
    bool meshHasTangents = false;
    bool castShadows = true;
    bool traced = true;
    bool alphaTested = false;
    uint32_t tangentOffset = 0xFFFFFFFFu;
    FaceCull cull = FaceCull::Material;
    uint32_t lightMask = 0xFFFFFFFFu;
};

/// A LIGHT as its Ogre::Light holds it, in world space (OgreScene::setLight writes these): the colours, the power scale
/// (intensity x pi), the attenuation's range and source radius, the spot's FULL inner and outer angles in radians and its
/// falloff, the direction it shines; an area light's rectangle as HlmsPbs places it (OgreHlmsPbs.cpp fillBuffers: the
/// node's x and y axes x the derived rect size / 2) and whether it emits from both faces.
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
    float rectHalfX[3] = {0.5f, 0.0f, 0.0f}, rectHalfY[3] = {0.0f, 0.5f, 0.0f};
    bool doubleSided = false;
    bool castShadows = true;
    bool profile = false;   ///< an IES profile is assigned
    uint32_t lightMask = 0xFFFFFFFFu;
};

/// THE SCENE's FACTS beside its objects: the AMBIENT as the 9 x 3 spherical harmonics the raster applies
/// (Scene::setAmbientSh's layout and unit: a uniform environment of radiance L is sh[0..2] = L, the rest zero) - the
/// reference's constant sky; whether a sky or a dome is drawn (Scene::setSky, Scene::setEnvironment) and whether it is the
/// planet's ATMOSPHERE with no cloud layer (the sky the kernel reads: its own text, jah_atmosphere.glsl, and its sky-view
/// table); fog (distance or height: Scene::setFog, Scene::setHeightFog), particles, billboards and decals not on a
/// helper node.
struct ReferenceSceneIn {
    std::vector<ReferenceMaterialIn> materials;
    std::vector<ReferenceInstanceIn> instances;
    std::vector<ReferenceLightIn> lights;
    float ambientSh[27] = {};
    bool skyDrawn = false;
    bool skyAtmosphere = false;
    bool fog = false, particles = false, billboards = false, decals = false;
};

/// WHAT THE TABLES NEITHER READ NOR REFUSE, because it is NOT A PROPERTY OF LIGHT TRANSPORT (the sweep of the public
/// API, 2026-12-14; spikes/photon-s0a/REPORT.md holds the table):
/// - the GEOMETRY and its pose (setNodeTransform, attachMesh, updateMeshVertices, the skeleton verbs):
///   the shared TLAS the kernel traces, near copy level 0 with a rigged slot's skin cache (rq_tlas_write.comp);
/// - the raster's LEVEL CHOICE (setLodBias, setPixelTolerance): an approximation of that level-0 geometry;
/// - EVERY ESTIMATOR's SETTING (setGlobalIllumination, setGiTuning, setGatherTuning, setGiPlacementPin, setSunContact,
///   the Atom and Photon switches, setPlanarReflections / setNodePlanarReflector, setShadowSettings, the shadow-map
///   filter, resolution and budget, View::setShadows, setNodeMovable, setReflectionFogEnabled under refused fog): the
///   reference is the truth those estimate;
/// - EDITOR FURNITURE (setNodeHelper, setNodeVrHelper, the VR proxy / ray / hand nodes, setGrid, setNodeDrawOrder's
///   on-top parts): never traced, and drawn only by a view that opens a helper channel - a picture judged against the
///   reference opens neither, as a screenshot's offscreen view does (a backdrop, which every view draws, is refused as
///   drawn-not-traced; an unlit, outline or line material off a helper is refused as Unlit);
/// - THE POST CHAIN AND THE VIEW's DISPLAY (setPostFx, setOverlay, setPip, setSampleCount, exposure): after or beside
///   the linear radiance View::readPixelsHdr reads; setShaderTime: a clock read only by the refused custom pieces, uv
///   velocity and fog; setAsyncShaders: a placeholder while a shader compiles, never a material;
/// - THE VIEW's CAMERA AND CLEAR COLOUR (setCamera, setCameraNode, setBackground, the VR eyes): the question's, read by
///   Scene::reference (S0 a3), not the scene's tables.

/// ONE MATERIAL ROW, six vec4 (rq_reference.comp reads the same layout). The kernel's surface: diffuse colour
/// albedo x (1 - metalness), F0 = mix(f0, albedo, metalness), the lobe x specular (kS), alpha = max(roughness^2, 0.001)
/// (the fork's 800.PixelShader_piece_ps.any:354-362, :392-396; JahBrdf). `albedo` is a REFLECTANCE (unitless, PbrParams
/// as is): the kernel's Lambert kD is albedo x (1 - metalness) / pi (Ogre's datablock stores it pre-divided:
/// HlmsPbsDatablock::setDiffuse). `f0` is the dielectric F0: the metallic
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
    /// normal | cut-out << 8 | Blend << 11 (alphaCutoff then holds its alpha) | SpecularAsFresnel << 9 | its separate F0 (a metalness map then
    /// scales F0's three channels, else its red alone) << 10 | address modes << 16 (two bits each, PbrParams::AddressMode,
    /// in the order albedo, emissive, roughness, metalness, normal)
    uint32_t bits = kReferenceNoTexture;
};
static_assert(sizeof(ReferenceMaterialRow) == 96, "six vec4");

/// ONE LIGHT ROW, six vec4. `intensity` is the light's diffuse colour x its power scale: the radiant intensity of a
/// point or spot light (HlmsPbs lights a facing Lambert surface of albedo a at d to a / pi x intensity / d^2), the
/// irradiance a directional light gives a facing surface, pi x the radiance of an area light's face (its LTC loop lights
/// a Lambert surface to a / pi x intensity x the face's form factor: AreaLights_LTC_piece_ps.any DoAreaLtcLights).
/// `spot` = HlmsPbs's own packing (OgreHlmsPbs.cpp fillBuffers): (1 / (cos(inner / 2) - cos(outer / 2)),
/// cos(outer / 2), falloff); zero for the other types. `rectHalfX` / `rectHalfY`: an area light's half axes, world space;
/// `doubleSided` 1 when it emits from both faces (else along `direction` alone).
struct ReferenceLightRow {
    float position[3] = {}; uint32_t type = 0;   ///< LightType's value
    float direction[3] = {}; float range = 0.0f; ///< the direction the light shines
    float intensity[3] = {}; float sourceRadius = 0.0f;
    float spot[3] = {}; float doubleSided = 0.0f;
    float rectHalfX[3] = {}; float unused0 = 0.0f;
    float rectHalfY[3] = {}; float unused1 = 0.0f;
};
static_assert(sizeof(ReferenceLightRow) == 96, "six vec4");

/// A SLOT's WORD: its material row in the low 30 bits (a scene's materials are Ogre datablocks, counted far below
/// 2^30) and its resolved face cull above them; kReferenceNoRow for a slot no drawn instance holds.
constexpr uint32_t kReferenceSlotRowMask = 0x3FFFFFFFu;
constexpr uint32_t kReferenceSlotCullShift = 30u;
constexpr uint32_t kReferenceCullBack = 0u, kReferenceCullFront = 1u, kReferenceCullTwoSided = 2u;

struct ReferenceTables {
    std::vector<ReferenceMaterialRow> materials;   ///< one per input material, in its order
    std::vector<uint32_t> slots;                   ///< indexed by slot: its word (above); kReferenceNoRow none
    std::vector<uint32_t> slotTangents;            ///< indexed by slot: its tangent's byte offset; kReferenceNoRow none
    std::vector<ReferenceLightRow> lights;         ///< one per input light, in its order
    std::vector<uint32_t> textures;                ///< the TextureId at each binding, first use first
    /// THE SKY A PATH ESCAPES TO (the lead's ruling (5), 2026-12-14; S0 a4): CONSTANT when no sky or dome is drawn and
    /// the ambient is uniform (only its constant band) - every escape then sees `sky`, its sh[0..2] (a single-colour sky
    /// is the view's clear colour with exactly that ambient: read, never refused); the planet's ATMOSPHERE - READ, the
    /// sky's own text over its sky-view table (rq_reference.comp refSky); any other drawn sky (an image, a cube, a cloud
    /// layer) is NOT READ, and the kernel COUNTS each path that reaches it (a bounce's miss; a camera ray's miss) - the
    /// trace refuses only then (ReferenceRefusal::SkyNotRead), so a sealed scene is exact whatever sky is drawn outside.
    float sky[3] = {0.0f, 0.0f, 0.0f};
    bool skyConstant = true;
    bool skyDrawn = false;                         ///< a camera ray that leaves the scene sees the drawn sky
    bool skyAtmosphere = false;                    ///< ...and it is the atmosphere, read
    std::vector<ReferenceRefused> refusals;        ///< empty = the scene is evaluated exactly
};

ReferenceTables buildReferenceTables(const ReferenceSceneIn &scene);

/// ONE BATCH OF THE TRACE (Scene::reference -> RayQueryTier::referenceBatch, OgreRayQuery.cpp: the ray tier's class lives
/// there): `samples` paths a pixel of every camera, seeded by (seed, batch); the background a camera ray shows where no
/// sky is drawn (ReferenceQuestion::background) and the sun disc drawn over it; each table's binding as the raster's own
/// texture (its slice in its pool), and the atmosphere's table and constants as its sky pass reads them.
struct ReferenceBatch {
    const ReferenceTables *tables = nullptr;
    unsigned width = 0, height = 0, cameras = 1, samples = 0;
    uint32_t seed = 0, batch = 0;
    uint32_t bounces = 0;   ///< ReferenceQuestion::bounces
    float background[3] = {0.0f, 0.0f, 0.0f};
    /// the sun disc a camera ray can see: the unit direction toward it and the cosine of its angular radius (2: none),
    /// and its radiance (SunDisc::colour: JahSunDisc_ps.glsl's sunColour)
    float sunDisc[4] = {0.0f, 0.0f, 0.0f, 2.0f};
    float sunColour[3] = {0.0f, 0.0f, 0.0f};
    /// tables->textures' TextureGpus, in binding order, and each one's slice of its pool's array (getInternalSliceStart)
    std::vector<Ogre::TextureGpu *> textures;
    std::vector<uint32_t> slices;
    /// the atmosphere (tables->skyAtmosphere): its sky-view table and the sky pass's atmoPlanet, atmoSunDir, atmoSkyE
    /// (OgreAtmosphere.cpp pushQuadConstants) and the table's size (JahAtmosphereSky_ps.glsl's literal)
    Ogre::TextureGpu *skyLut = nullptr;
    float atmoPlanet[4] = {}, atmoSunDir[3] = {}, atmoSkyE[3] = {}, atmoLutSize[2] = {};
    ReferenceCamera camera[2];
};

namespace detail {
class RayQueryTier;
class OgreScene;
/// rq_reference.comp's PixelSums a pixel: five vec4 terms and two uvec4 of counts (28 words: the counts' last but one
/// the vertices inside a lamp's sphere)
constexpr unsigned kReferenceWordsPerPixel = 28u;
bool rayReferenceBatch(RayQueryTier *tier, OgreScene *scene, const ReferenceBatch &batch, std::vector<uint32_t> &sums,
                       std::string &err);
/// THE KEY's `kernel` part (S0 a5): rq_reference.comp's SPIR-V bytes, then the specular albedo table it reads
std::string referenceKernelBytes();
}  // namespace detail

}}  // namespace jahshaka::engine
