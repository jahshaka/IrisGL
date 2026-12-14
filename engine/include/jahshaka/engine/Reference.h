#pragma once
// THE ENGINE's REFERENCE TYPES - engine-neutral values, one subject (ENGINE-HEADERS-1). NOTHING here may reference Ogre,
// Qt or GL. THE REFERENCE (PHOTON-REBUILD S0, SPECS/team/architect/DESIGN-photon-S0.md § 1): an independent progressive
// path tracer over the same acceleration structure and the scene's real materials - tests and tools only, never a
// product path.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace jahshaka { namespace engine {

/// WHAT THE REFERENCE REFUSES, BY NAME. It never approximates: a scene holding anything it cannot evaluate exactly is
/// refused and the answer names each cause (referenceRefusalName). The list shrinks only when a stage needs an entry; the
/// "not yet" entries are the S0 a4 sub-step's (textures with their cut-outs, the sky), deleted there. The last five are
/// the TRACE's EVENTS, counted by the kernel only where a path MEETS one (a sealed scene is exact under any sky drawn
/// outside it); InsideLamp: a vertex inside a point or spot lamp's sphere (its source radius), where it has no light.
enum class ReferenceRefusal : uint8_t {
    AlphaBlend, AlphaGlass, AlphaAdditive, AlphaModulate, AlphaRefractive,
    ClearCoat, DetailLayer, UvVelocity, SpecularWorkflow, Unlit, Distortion, CustomPiece,
    NormalMapWithoutTangents, ReflectionCubemap, EmissiveAsLightmap, ReceiveShadowsOff, ObjectCastsNoShadow,
    DrawnNotTraced, TextureNotYet, CutoutNotYet, TooManyTextures,
    TooManyLights, IesProfile, LightChannels, LightSpecularColour, LightCastsNoShadow,
    Fog, Particles, Billboards, Decals,
    SkyNotConstant, PathsCut, NonFiniteSample, StrayHit, InsideLamp,
    Count
};

inline const char *referenceRefusalName(ReferenceRefusal r)
{
    switch (r) {
    case ReferenceRefusal::AlphaBlend:               return "alpha mode Blend";
    case ReferenceRefusal::AlphaGlass:               return "alpha mode Glass";
    case ReferenceRefusal::AlphaAdditive:            return "alpha mode Additive";
    case ReferenceRefusal::AlphaModulate:            return "alpha mode Modulate";
    case ReferenceRefusal::AlphaRefractive:          return "alpha mode Refractive";
    case ReferenceRefusal::ClearCoat:                return "clear coat";
    case ReferenceRefusal::DetailLayer:              return "detail layer";
    case ReferenceRefusal::UvVelocity:               return "uv velocity";
    case ReferenceRefusal::SpecularWorkflow:         return "Specular workflow";
    case ReferenceRefusal::Unlit:                    return "Unlit shading model";
    case ReferenceRefusal::Distortion:               return "Distortion shading model";
    case ReferenceRefusal::CustomPiece:              return "custom shader piece";
    case ReferenceRefusal::NormalMapWithoutTangents: return "normal map on a mesh without QTangents";
    case ReferenceRefusal::ReflectionCubemap:        return "per-material reflection cubemap";
    case ReferenceRefusal::EmissiveAsLightmap:       return "emissive map as a lightmap";
    case ReferenceRefusal::ReceiveShadowsOff:        return "receive shadows off";
    case ReferenceRefusal::ObjectCastsNoShadow:      return "object casts no shadow";
    case ReferenceRefusal::DrawnNotTraced:           return "object drawn but not traced";
    case ReferenceRefusal::TextureNotYet:            return "texture map (read from S0 a4)";
    case ReferenceRefusal::CutoutNotYet:             return "alpha mode Cutout (read from S0 a4)";
    case ReferenceRefusal::TooManyTextures:          return "more than 32 textures";
    case ReferenceRefusal::TooManyLights:            return "more than 64 lights";
    case ReferenceRefusal::IesProfile:               return "IES profile";
    case ReferenceRefusal::LightChannels:            return "light channels";
    case ReferenceRefusal::LightSpecularColour:      return "light specular colour differs from its diffuse colour";
    case ReferenceRefusal::LightCastsNoShadow:       return "light casts no shadow";
    case ReferenceRefusal::Fog:                      return "fog";
    case ReferenceRefusal::Particles:                return "particles";
    case ReferenceRefusal::Billboards:               return "billboards";
    case ReferenceRefusal::Decals:                   return "decals";
    case ReferenceRefusal::SkyNotConstant:           return "a path reached a sky that is not constant (read from S0 a4)";
    case ReferenceRefusal::PathsCut:                 return "a path or a ray cut at its bound";
    case ReferenceRefusal::NonFiniteSample:          return "a sample not finite";
    case ReferenceRefusal::StrayHit:                 return "a hit on a slot the tables do not hold";
    case ReferenceRefusal::InsideLamp:               return "a surface point inside a lamp's sphere";
    case ReferenceRefusal::Count:                    break;
    }
    return "?";
}

/// One refusal and what it is about: the index of the material, instance or light in the tables' inputs (0 for a scene
/// fact or a count).
struct ReferenceRefused {
    ReferenceRefusal what = ReferenceRefusal::Count;
    uint32_t subject = 0;
};

/// ONE CAMERA OF A QUESTION: the pixel's ray leaves `origin` along x ndcX + y ndcY + z (world space, unnormalised), ndcX
/// -1 at the picture's left edge and 1 at its right, ndcY 1 at its top and -1 at its bottom (row 0 is the top) - a
/// pinhole of any frustum, an eye's off-centre one included.
struct ReferenceCamera {
    float origin[3] = {0.0f, 0.0f, 0.0f};
    float x[3] = {1.0f, 0.0f, 0.0f};
    float y[3] = {0.0f, 1.0f, 0.0f};
    float z[3] = {0.0f, 0.0f, -1.0f};
};

/// THE QUESTION (Scene::reference): the picture, its cameras (two = both eyes in one dispatch), the work, the seed, and
/// what a camera ray that leaves the scene shows where no sky is drawn: the view's clear colour as linear radiance
/// (View::setBackground; a bounce that leaves sees the scene's sky).
struct ReferenceQuestion {
    unsigned width = 64, height = 64;    ///< 1 .. 4096 each
    unsigned cameras = 1;                ///< 1 or 2
    ReferenceCamera camera[2];
    unsigned batches = 32;               ///< at least 32 (an SE from fewer is not published); x samples <= 2^32
    unsigned samplesPerBatch = 64;       ///< paths a pixel a batch, 1 .. 4096
    uint32_t seed = 1;
    float background[3] = {0.0f, 0.0f, 0.0f};
};

/// THE FIVE TERMS, kept apart by the event at the primary vertex, and their sum.
enum class ReferenceTerm : uint8_t { Emit, DirectDiffuse, DirectSpecular, IndirectDiffuse, IndirectSpecular, Whole, Count };

/// THE ANSWER: refused (the refusals name why) or, per term, each pixel's mean linear radiance and its SE - the spread
/// of the batches' means over sqrt(batches) - in double, rgb a pixel, camera-major then row then column.
struct ReferenceAnswer {
    std::vector<ReferenceRefused> refusals;   ///< non-empty: refused, and nothing below is an answer
    unsigned width = 0, height = 0, cameras = 0, batches = 0, samplesPerBatch = 0;
    unsigned long long cutPaths = 0;          ///< paths or rays cut at a bound (above 0 refuses)
    unsigned long long nonFinite = 0;         ///< samples dropped as not finite (above 0 refuses)
    unsigned long long strays = 0;            ///< hits on a slot the tables do not hold (above 0 refuses)
    unsigned long long skyEscapes = 0;        ///< paths that reached a sky that is not constant (above 0 refuses)
    std::vector<double> mean[size_t(ReferenceTerm::Count)];
    std::vector<double> se[size_t(ReferenceTerm::Count)];
    /// 1 = a PURE pixel: every primary sample on one slot, its normal within 5 degrees of the first sample's
    std::vector<uint8_t> pure;
};

}}  // namespace jahshaka::engine
