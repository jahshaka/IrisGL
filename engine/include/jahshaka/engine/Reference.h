#pragma once
// THE ENGINE's REFERENCE TYPES - engine-neutral values, one subject (ENGINE-HEADERS-1). NOTHING here may reference Ogre,
// Qt or GL. THE REFERENCE (PHOTON-REBUILD S0, SPECS/team/architect/DESIGN-photon-S0.md § 1): an independent progressive
// path tracer over the same acceleration structure and the scene's real materials - tests and tools only, never a
// product path.
#include <cstdint>

namespace jahshaka { namespace engine {

/// WHAT THE REFERENCE REFUSES, BY NAME. It never approximates: a scene holding anything it cannot evaluate exactly is
/// refused and the answer names each cause (referenceRefusalName). The list shrinks only when a stage needs an entry; the
/// "not yet" entries are the S0 a4 sub-step's (textures with their cut-outs, the rect lamps, the sky), deleted there.
enum class ReferenceRefusal : uint8_t {
    AlphaBlend, AlphaGlass, AlphaAdditive, AlphaModulate, AlphaRefractive,
    ClearCoat, DetailLayer, UvVelocity, SpecularWorkflow, Unlit, Distortion, CustomPiece,
    NormalMapWithoutTangents, ReflectionCubemap, EmissiveAsLightmap, ReceiveShadowsOff, ObjectCastsNoShadow,
    DrawnNotTraced, TextureNotYet, CutoutNotYet, TooManyTextures,
    TooManyLights, AreaLightNotYet, IesProfile, LightChannels, LightSpecularColour, LightCastsNoShadow,
    SkyNotYet, AmbientNotUniform, Fog, Particles, Billboards, Decals,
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
    case ReferenceRefusal::AreaLightNotYet:          return "area light (read from S0 a4)";
    case ReferenceRefusal::IesProfile:               return "IES profile";
    case ReferenceRefusal::LightChannels:            return "light channels";
    case ReferenceRefusal::LightSpecularColour:      return "light specular colour differs from its diffuse colour";
    case ReferenceRefusal::LightCastsNoShadow:       return "light casts no shadow";
    case ReferenceRefusal::SkyNotYet:                return "a drawn sky or a dome (read from S0 a4)";
    case ReferenceRefusal::AmbientNotUniform:        return "ambient light not uniform (read from S0 a4)";
    case ReferenceRefusal::Fog:                      return "fog";
    case ReferenceRefusal::Particles:                return "particles";
    case ReferenceRefusal::Billboards:               return "billboards";
    case ReferenceRefusal::Decals:                   return "decals";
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

}}  // namespace jahshaka::engine
