/**************************************************************************
This file is part of IrisGL
http://www.irisgl.org
Copyright (c) 2016-2026 EXEDOS LLC (www.exedos.com)

This is free software: you may copy, redistribute
and/or modify it under the terms of the MIT License

For more information see the LICENSE file
*************************************************************************/

#ifndef AAMETHOD_H
#define AAMETHOD_H

#include <cstring>

// THE ANTI-ALIASING METHOD, a document value (AA-PROFILES-1). The scene holds one per OUTPUT - Scene::aaDesktop for
// every presenting view, Scene::aaHeadset for the VR eye pair - and the mirror hands the view's one to the engine
// (jahshaka::engine::AaMethod, the SAME ordinals: the GiMode precedent). Files and scripts carry the NAME, never the
// ordinal. A method exists here only once the engine serves it. Its QUALITY is not a choice: the render tier's
// (Scene::aaQuality, worldmodes::setMode).

namespace iris {

/// SmaaSmoothed: SMAA whose blend weights move 1/16 a frame toward this frame's while the eye holds still (stage 3).
enum class AaMethod : int { None = 0, Smaa = 1, SmaaSmoothed = 2 };

/// "none" | "smaa" | "smaaSmoothed": the file's and the scripts' spelling.
inline const char *aaMethodName(AaMethod m)
{
    return m == AaMethod::Smaa ? "smaa" : m == AaMethod::SmaaSmoothed ? "smaaSmoothed" : "none";
}

/// The method of a name; an unknown name answers *ok false (the caller refuses it by name) and None.
inline AaMethod aaMethodFromName(const char *name, bool *ok = nullptr)
{
    const char *n = name ? name : "";
    if (ok) *ok = true;
    if (std::strcmp(n, "none") == 0) return AaMethod::None;
    if (std::strcmp(n, "smaa") == 0) return AaMethod::Smaa;
    if (std::strcmp(n, "smaaSmoothed") == 0) return AaMethod::SmaaSmoothed;
    if (ok) *ok = false;
    return AaMethod::None;
}

/// The names a refusal lists.
inline const char *aaMethodNames() { return "none, smaa, smaaSmoothed"; }

}   // namespace iris

#endif
