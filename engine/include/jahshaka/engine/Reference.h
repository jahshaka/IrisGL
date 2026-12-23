#pragma once
// THE ENGINE's REFERENCE TYPES - engine-neutral values, one subject (ENGINE-HEADERS-1). NOTHING here may reference Ogre,
// Qt or GL. THE REFERENCE (PHOTON-REBUILD S0, SPECS/REFEREE_SPEC.md): an independent progressive
// path tracer over the same acceleration structure and the scene's real materials - tests and tools only, never a
// product path.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace jahshaka { namespace engine {

/// WHAT THE REFERENCE REFUSES, BY NAME. It never approximates: a scene holding anything it cannot evaluate exactly is
/// refused and the answer names each cause (referenceRefusalName). The list shrinks only when a stage needs an entry.
/// CutoutTracedOpaque: a cut-out the acceleration structure holds opaque (its triangles never reach the alpha test). The
/// last five are the TRACE's EVENTS, counted by the kernel only where a path MEETS one (a sealed scene is exact under any
/// sky drawn outside it); InsideLamp: a vertex inside a point or spot lamp's sphere (its source radius).
enum class ReferenceRefusal : uint8_t {
    AlphaBlend, AlphaGlass, AlphaAdditive, AlphaModulate, AlphaRefractive,
    ClearCoat, DetailLayer, UvVelocity, SpecularWorkflow, Unlit, Distortion, CustomPiece,
    NormalMapWithoutTangents, ReflectionCubemap, EmissiveAsLightmap, ReceiveShadowsOff, ObjectCastsNoShadow,
    DrawnNotTraced, CutoutTracedOpaque, TooManyTextures,
    TooManyLights, IesProfile, LightChannels, LightSpecularColour, LightCastsNoShadow,
    Fog, Particles, Billboards, Decals,
    SkyNotRead, PathsCut, NonFiniteSample, StrayHit, InsideLamp,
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
    case ReferenceRefusal::CutoutTracedOpaque:       return "a cut-out traced as opaque";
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
    case ReferenceRefusal::SkyNotRead:               return "a path reached a sky the reference does not read";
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

/// A REGION's CAMERA (PHOTON-REBUILD S0 a5): the pixels [x0, x1) x [y0, y1) of a width x height picture of `c` as a
/// picture of their own, (x1 - x0) x (y1 - y0): each of its pixels sees exactly the rays of the same pixel of the whole
/// picture. A whole-picture ndcX = 2 (x0 + q + u) / width - 1 for the region's q + u = (ndcX' + 1)(x1 - x0) / 2, so
/// x scales by (x1 - x0) / width and z takes x x ((2 x0 + x1 - x0) / width - 1); y the same, row 0 the top.
inline ReferenceCamera referenceRegionCamera(const ReferenceCamera &c, unsigned width, unsigned height, unsigned x0,
                                             unsigned y0, unsigned x1, unsigned y1)
{
    ReferenceCamera r = c;
    const float sx = float(x1 - x0) / float(width), sy = float(y1 - y0) / float(height);
    const float ox = float(x0 + x1) / float(width) - 1.0f, oy = 1.0f - float(y0 + y1) / float(height);
    for (int k = 0; k < 3; ++k) {
        r.x[k] = c.x[k] * sx;
        r.y[k] = c.y[k] * sy;
        r.z[k] = c.z[k] + c.x[k] * ox + c.y[k] * oy;
    }
    return r;
}

/// THE CONVERGED SHARE (design § 1 ACCUMULATION): a take converges when this share of its pure pixels carries an SE at
/// or under the asked target, every channel of the whole picture.
constexpr double kReferenceConvergedShare = 0.99;

/// ONE DISPLAY CODE AT A LEVEL - THE ONE HOME (PHOTON-S0R; the referee's currency, irisgl/referee/displaycode.h forwards
/// here, and the take's target below reads it, so the target and the law's half-code floor are one function): the
/// display's 8-bit sRGB step at linear radiance L - the WIDTH of the code L falls in (the encode's own quantum there;
/// never the distance to the next code's edge, which shrinks to 0 just below it), derived from the encoding, never picked.
inline double referenceSrgbEncode(double L) { return L <= 0.0031308 ? 12.92 * L : 1.055 * std::pow(L, 1.0 / 2.4) - 0.055; }
inline double referenceSrgbDecode(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
inline double referenceOneCode(double L)
{
    const double code = std::min(std::floor(referenceSrgbEncode(std::max(L, 0.0)) * 255.0), 254.0);
    return referenceSrgbDecode((code + 1.0) / 255.0) - referenceSrgbDecode(code / 255.0);
}

/// THE QUESTION (Scene::reference): the picture, its cameras (two = both eyes in one dispatch), the work, the seed, and
/// what a camera ray that leaves the scene shows where no sky is drawn: the view's clear colour as linear radiance
/// (View::setBackground; a bounce that leaves sees the scene's sky).
/// THE TARGET (S0 a5): `seTargetCodes` 0 traces exactly `batches`. Above 0, `batches` is the CAP: the trace looks at 32,
/// 64, 128, ... batches (and the cap) and stops at the first look where kReferenceConvergedShare of the pure pixels hold
/// every channel's SE of the whole picture at or under seTargetCodes x ONE DISPLAY CODE at its mean - the width of the
/// 8-bit sRGB code the linear value falls in (the rows' own currency: referenceOneCode above, no tonemap, exposure 1). Looks only at doublings: few looks, so the stop's coupling to any one pixel's noise is negligible.
/// `key`: THE KEY's parts too (ReferenceAnswer::keyParts - a stored take's; it downloads every traced mesh's geometry);
/// `keyOnly`: the tables and the key's parts alone, nothing traced.
struct ReferenceQuestion {
    unsigned width = 64, height = 64;    ///< 1 .. 4096 each
    unsigned cameras = 1;                ///< 1 or 2
    ReferenceCamera camera[2];
    unsigned batches = 32;               ///< at least 32 (an SE from fewer is not published); x samples <= 2^32
    unsigned samplesPerBatch = 64;       ///< paths a pixel a batch, 1 .. 4096
    uint32_t seed = 1;
    float background[3] = {0.0f, 0.0f, 0.0f};
    double seTargetCodes = 0.0;
    unsigned bounces = 0;                ///< THE CAP on a path's length past the primary vertex (0 none, at most 62;
    bool key = false, keyOnly = false;   ///< rq_reference.comp step 4): 1 = one-bounce indirect light; in THE KEY
};

/// ONE PART OF THE KEY (irisgl/referee/referencelaw.h THE KEY: the law frames and hashes the parts, in its one order -
/// materials, lights, sky, instances, cameras, size, kernel, seed): its name and its CONTENT's bytes, never an id.
struct ReferenceKeyPart {
    std::string name;
    std::string bytes;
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
    unsigned long long skyEscapes = 0;        ///< paths that reached a sky the kernel does not read (above 0 refuses)
    std::vector<double> mean[size_t(ReferenceTerm::Count)];
    std::vector<double> se[size_t(ReferenceTerm::Count)];
    /// THE EVEN HALF (S0 a5: the STRUCTURE law's two independent halves): each term's mean over the batches 0, 2, 4, ...
    /// alone; the odd half is 2 x mean - evenMean when `batches` is even (a target's looks and an even cap keep it so)
    std::vector<double> evenMean[size_t(ReferenceTerm::Count)];
    /// 1 = a PURE pixel: every primary sample on one slot, its normal within 5 degrees of the first sample's
    std::vector<uint8_t> pure;
    /// THE LAMP HITS (PHOTON-S0R, the hit-count floor): each pixel's EXPECTED number of BRDF draws that meet a sized lamp
    /// over the take - the kernel's sum of p_B / p_L at its visible sized-lamp NEE samples (the importance estimate of the
    /// chance a BRDF draw meets that lamp, Poisson-free), camera-major then row then column. 0: no lamp a draw can meet.
    std::vector<double> lampHits;
    /// THE TARGET's verdict: the share of pure pixels at the target (0 with no pure pixel; 1 with no target asked) and
    /// whether it reached kReferenceConvergedShare
    double convergedShare = 1.0;
    bool converged = true;
    /// THE KEY's PARTS (ReferenceKeyPart), filled when the question asks for them and the scene is not refused - and
    /// `keyWhy` names any content they cannot yet hash (then no stored take may stand for this scene)
    std::vector<ReferenceKeyPart> keyParts;
    std::string keyWhy;
};

}}  // namespace jahshaka::engine
