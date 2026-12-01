#pragma once
// THE ROUGH LOBE's HISTORY STEP, as a pure function (ROUGH-LOBE-HISTORY-1, V2 plan 1.8 and 1.12): the one-line update of
// rq_probe_integrate.comp's rough specular history, per channel. The shader is GLSL and cannot include this header; its
// lines are pinned to these by source.rough_lobe_transport, and the estimator's law is proved on these by
// engine.rough_lobe_transport (Studio tests/engine). No Ogre, no device.
//
// The rough lobe's running mean was blended in the view it was made in - mix( prevLobe, lobe, blend ) - so on a walk it
// lagged the current view by ( N - 1 ) dL at the floor blend 1 / N (dL the lobe's change a frame): the soft reflection
// trailed. The history is CARRIED to the current view AND THE CURRENT SURFACE before the blend (stage 2A): the lobe's
// change since the history's view and surface - f( N, rho, V ) - f( N, rhoH, Vprev ), both evaluated on this frame's taps
// (roughLobeNow's loop of two) - is added where the history is read. rhoH is the surface the history was made on: its
// roughness BYTE, stored beside the lobe (an R8_UINT pair, flipped with the history); where the byte equals this pixel's
// the history side is evaluated at THIS pixel's roughness (a walk without a seam is stage 1's evaluation). Without a
// carry (no history, or this eye's view did not move AND the byte is unchanged) the change is the literal +0.0, so the
// carried history IS the history, bit for bit.
#include <cmath>

namespace jahshaka::engine::detail {

/// THE SURFACE's BYTE: the G-buffer's roughness channel y (the perceptual roughness's square, as the reflection decodes it)
/// as the pair stores it - round( y * 255 ), y clamped to [0, 1] (the shader: uint( clamp( y, 0, 1 ) * 255 + 0.5 )).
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

/// THE HISTORY SIDE's ROUGHNESS: this pixel's own where the stored byte equals its byte (never the byte's decode: a walk
/// without a seam evaluates both sides at one roughness), else the stored byte's.
inline float roughLobeHistRough(unsigned byteHist, unsigned byteNow, float rough)
{
    return byteHist == byteNow ? rough : roughOfByte(byteHist);
}

/// THE CARRY's GATE: a history, and this eye's view moved OR the surface's byte differs (a seam crossed, a roughness
/// edited at rest) - else the delta is the literal +0.0 and the history side is not evaluated.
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

} // namespace jahshaka::engine::detail
