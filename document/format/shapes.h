#pragma once
// THE SAVED FAMILY's ROTATION SHAPE (SAVED-SCENE-FORMAT-1 stage 2; CALL A ruled: here, never in valueshapes.h, whose
// edit recompiles 527 TUs for two helpers only the codec calls). A rotation is an Array [x, y, z, w] of four Numbers,
// each component widened to double - ONCE, for every rotation the family stores (a node, a socket). The colour and the
// vector shapes are valueshapes.h's (colourToValue, vec3ToValue): one shape each.

#include "core/math/quat.h"
#include "core/value.h"

namespace iris { namespace format {

/// `q` as [x, y, z, w].
inline Value quatToValue(const Quat &q)
{
    return Value(Value::Array{Value(double(q.x())), Value(double(q.y())), Value(double(q.z())),
                              Value(double(q.scalar()))});
}

/// The rotation an Array of four numbers [x, y, z, w] holds into `out`; false (out unchanged) for any other Value. A
/// quaternion that is not unit (a hand edit) is NORMALISED; a unit one is taken AS WRITTEN - normalising a float unit
/// quaternion again moves its last bits, and a save / reopen cycle must be a fixed point (the drift v2 retired).
inline bool quatFromValue(const Value &v, Quat &out)
{
    if (v.kind() != Kind::Array || v.asArray().size() != 4) return false;
    for (const Value &c : v.asArray())
        if (c.kind() != Kind::Number && c.kind() != Kind::Int) return false;
    const Value::Array &a = v.asArray();
    const Quat q(float(a[3].asNumber()), float(a[0].asNumber()), float(a[1].asNumber()), float(a[2].asNumber()));
    const double len2 = double(q.x()) * q.x() + double(q.y()) * q.y() + double(q.z()) * q.z() +
                        double(q.scalar()) * q.scalar();
    out = (len2 > 1.0 - 1e-5 && len2 < 1.0 + 1e-5) ? q : q.normalized();
    return true;
}

}}  // namespace iris::format
