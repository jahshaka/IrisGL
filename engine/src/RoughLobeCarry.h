#pragma once
// THE ROUGH LOBE's HISTORY STEP, as a pure function (ROUGH-LOBE-HISTORY-1, V2 plan 1.8 and 1.12): the one-line update of
// rq_probe_integrate.comp's rough specular history, per channel. The shader is GLSL and cannot include this header; its
// lines are pinned to these by source.rough_lobe_transport, and the estimator's law is proved on these by
// engine.rough_lobe_transport (Studio tests/engine). No Ogre, no device.
//
// The rough lobe's running mean was blended in the view it was made in - mix( prevLobe, lobe, blend ) - so on a walk it
// lagged the current view by ( N - 1 ) dL at the floor blend 1 / N (dL the lobe's change a frame): the soft reflection
// trailed. The history is CARRIED to the current view AND THE CURRENT SURFACE before the blend (stage 2A): the lobe's
// change since the history's view and surface - f( N, rho, V ) - f( NH, rhoH, Vprev ), both evaluated on this frame's
// taps (roughLobeNow's loop of two) - is added where the history is read. NH and rhoH are the normal and the widened
// roughness the history was blended at, stored beside the lobe (RLH1-S4: the R32_UINT word pair, flipped with the history:
// bits 0-7 the material's OWN roughness byte - the surface's identity, before the specular AA widens it - bits 8-23 the
// shading normal's octahedral code, bits 24-31 the widened byte); where they equal this pixel's the history side is
// evaluated at THIS pixel's (a walk without a normal map is stage 1's evaluation). Without a carry (no history, or this
// eye's view did not move AND the word's normal and widened byte are unchanged) the change is the literal +0.0, so the
// carried history IS the history, bit for bit.
// THE HISTORY IS READ ON THE PIXEL's OWN SURFACE (stage 3): the history is read at the nearest texel of the reprojected
// point's 2 x 2 footprint that holds a same-surface history and is this pixel's own surface (the own byte and the facing)
// - the nearest itself where it is one.
#include <cmath>

namespace jahshaka::engine::detail {

/// A ROUGHNESS BYTE: a roughness channel y (the GGX alpha's encoding, as the reflection decodes it) as the word stores it -
/// round( y * 255 ), y clamped to [0, 1] (the shader: uint( clamp( y, 0, 1 ) * 255 + 0.5 )); the own byte (jahOwnRough's
/// x) and the widened byte (the shadow / roughness target's y) alike.
inline unsigned roughByte(float y)
{
    const float c = y < 0.0f ? 0.0f : (y > 1.0f ? 1.0f : y);
    return unsigned(c * 255.0f + 0.5f);
}

/// The perceptual roughness a byte stands for, decoded as the integrate decodes the G-buffer's y.
inline float roughOfByte(unsigned b)
{
    const float y = float(b) / 255.0f;
    return std::sqrt(std::fmax(y * 0.999f + 0.001f, 1e-6f));
}

/// THE HISTORY SIDE's ROUGHNESS: this pixel's own where the stored WIDENED byte equals its own (never the byte's decode: a
/// walk without a normal map evaluates both sides at one roughness), else the stored byte's.
inline float roughLobeHistRough(unsigned byteHist, unsigned byteNow, float rough)
{
    return byteHist == byteNow ? rough : roughOfByte(byteHist);
}

/// THE CARRY's GATE: a history, and this eye's view moved OR the history's surface differs (the word's normal and widened
/// byte, word >> 8: another texel of a normal map, a roughness edited at rest) - else the delta is the literal +0.0 and
/// the history side is not evaluated.
inline bool roughLobeCarryGate(bool hasHistory, bool viewMoved, unsigned byteHist, unsigned byteNow)
{
    return hasHistory && (viewMoved || byteHist != byteNow);
}

/// roughLobeNow's out delta: f( now ) - f( history ) with a carry, the literal +0.0 without one.
inline float roughLobeDelta(float lobeNow, float lobeAtPrev, bool carry) { return carry ? lobeNow - lobeAtPrev : 0.0f; }

/// The history where it is read (prevLobe): the stored mean plus the lobe's change - left unclamped before the mix.
inline float roughLobeCarried(float stored, float delta) { return stored + delta; }

/// The blend (GLSL mix, the driver's x * (1 - a) + y * a), then the mean's clamp at zero (the shader's one acting clamp,
/// with kMaxRadiance above: a bias, measured by its arm on the card).
inline float roughLobeMean(float carried, float lobe, float blend)
{
    const float m = carried * (1.0f - blend) + lobe * blend;
    return m > 0.0f ? m : 0.0f;
}

/// THE FACING CODE (stage 3; jah_probe_history.glsl jahFacingCode, mirrored): the normal's full-sphere octahedral point
/// (jah_oct_dir.glsl jahOctEncode: n / ( |x| + |y| + |z| ), the lower half folded), each axis
/// uint( clamp( u * 0.5 + 0.5, 0, 1 ) * 255 + 0.5 ) - x in bits 0-7, y in 8-15 (RLH1-S4: 8 bits an axis, the normal the
/// lobe's history is transported from).
inline unsigned roughFacingCode(float nx, float ny, float nz)
{
    const float l1 = std::fmax(std::fabs(nx) + std::fabs(ny) + std::fabs(nz), 1e-20f);
    float ex = nx / l1, ey = ny / l1;
    if (nz / l1 < 0.0f) {
        const float fx = (1.0f - std::fabs(ey)) * (ex >= 0.0f ? 1.0f : -1.0f);
        const float fy = (1.0f - std::fabs(ex)) * (ey >= 0.0f ? 1.0f : -1.0f);
        ex = fx;
        ey = fy;
    }
    auto q = [](float u) {
        const float c = u * 0.5f + 0.5f;
        return unsigned((c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c)) * 255.0f + 0.5f);
    };
    return q(ex) | (q(ey) << 8u);
}

struct RoughFacing {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};

/// The unit normal a facing code stands for (jahFacingOf: jah_oct_dir.glsl jahOctDecodeDir at the code's point).
inline RoughFacing roughFacingOf(unsigned code)
{
    const float ex = float(code & 255u) / 255.0f * 2.0f - 1.0f, ey = float((code >> 8u) & 255u) / 255.0f * 2.0f - 1.0f;
    float x = ex, y = ey;
    const float z = 1.0f - std::fabs(ex) - std::fabs(ey);
    if (z < 0.0f) {
        x = (1.0f - std::fabs(ey)) * (ex >= 0.0f ? 1.0f : -1.0f);
        y = (1.0f - std::fabs(ex)) * (ey >= 0.0f ? 1.0f : -1.0f);
    }
    const float l = std::sqrt(x * x + y * y + z * z);
    return { x / l, y / l, z / l };
}

/// THE PICK's FACING THRESHOLD: cos 20 degrees (the shader's kFacingCos). The code's worst decode error
/// (engine.rough_lobe_transport (i), printed: under a degree at 8 bits an axis) is far under it: an exact same normal always
/// matches, a 90-degree pair never does; two surfaces under about 20 degrees apart may be read as one (the named limit).
constexpr float kRoughFacingCos = 0.9396926f;

/// THE SURFACE WORD: the own roughness byte in bits 0-7, the normal's code in 8-23, the widened byte in 24-31.
inline unsigned roughWord(unsigned byte, unsigned facing, unsigned widened)
{
    return (byte & 0xFFu) | ((facing & 0xFFFFu) << 8u) | ((widened & 0xFFu) << 24u);
}

/// THIS PIXEL's OWN SURFACE (jahRoughOwnSurface): the same own byte, and the same facing code or its decode within
/// kRoughFacingCos of this pixel's normal (the widened byte is no identity: it moves with the view).
inline bool roughOwnSurface(unsigned wordHist, unsigned wordNow, float nx, float ny, float nz)
{
    const unsigned codeHist = (wordHist >> 8u) & 0xFFFFu;
    if ((wordHist & 0xFFu) != (wordNow & 0xFFu))
        return false;
    if (codeHist == ((wordNow >> 8u) & 0xFFFFu))
        return true;
    const RoughFacing f = roughFacingOf(codeHist);
    return f.x * nx + f.y * ny + f.z * nz >= kRoughFacingCos;
}

/// THE PICK (the shader's loop of four): the index of the texel the history is read at (BOTH halves: the rough history
/// and the diffuse's mean, whose count stays the nearest's) - `nearest` (histAt, the diffuse's validated texel) where it
/// is the own surface; else the nearest (least dist2; the first on a tie) of the footprint's texels that hold a
/// same-surface history (`valid`: count > 0 and the diffuse's test) and are the own surface; else -1, THE RESTART (the
/// history starts again at this pixel, its count 0: a pixel never carries another surface's history). The shader skips
/// the nearest in its loop (it is known not to be one) and texels off the eye's layer (never valid).
inline int roughHistoryPick(const unsigned word[4], const bool valid[4], const float dist2[4], int nearest,
                            unsigned wordNow, float nx, float ny, float nz)
{
    if (roughOwnSurface(word[nearest], wordNow, nx, ny, nz))
        return nearest;
    int best = -1;
    float bestD2 = 1e30f;
    for (int i = 0; i < 4; ++i)
        if (i != nearest && valid[i] && roughOwnSurface(word[i], wordNow, nx, ny, nz) && dist2[i] < bestD2) {
            bestD2 = dist2[i];
            best = i;
        }
    return best;
}

} // namespace jahshaka::engine::detail
