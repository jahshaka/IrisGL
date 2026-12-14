#pragma once
// THE RENDER SCALE's LAW (UPSCALER-U1; PostFxDesc::renderScale): the 3D frame at the target's size times a scale of
// 0.5-1 a side. The verbs refuse anything else (engine.view.setPostFx's field range, vr.begin's), but a C++ caller of
// OgreView reaches the chain directly: a 0 made zero-size targets, a negative one a huge unsigned size, and a NaN a
// description never equal to itself (a chain rebuild on every push). So the view takes every scale through this law
// at the one place each push and each session override pass (OgreView::applyPostFx, setVrRenderScaleOverride):
// a finite scale is clamped to [0.5, 1]; a scale that is not a number at all (NaN or an infinity, read by its bits:
// an all-ones exponent) is 1, native. No Ogre here: a pure function, unit-tested (tests/engine test_render_scale_law.cpp).

#include <cstdint>
#include <cstring>

namespace jahshaka::engine::detail {

inline float renderScaleLaw(float s)
{
    std::uint32_t bits;
    std::memcpy(&bits, &s, sizeof bits);
    if ((bits & 0x7F800000u) == 0x7F800000u) return 1.0f;
    return s < 0.5f ? 0.5f : (s > 1.0f ? 1.0f : s);
}

}   // namespace jahshaka::engine::detail
