#pragma once
// THE DOCUMENT's NAME TABLES (SAVED-SCENE-FORMAT-1 stage 2, CALL 6): an enum the saved family stores is stored by its
// table's NAME, never its ordinal, so the enum's ints stay free to move. ONE table each, here; the verbs' local copies
// (nodeapi.cpp, worldapi.cpp, assetsapi.cpp, physicsconstraints.cpp) are replaced by these at stage 3, when every
// Studio door switches (call B). A name this build does not know leaves the constructor's value (vrworld's rule).

#include "document/export.h"

#include <string>

namespace iris { namespace format {

struct Name {
    const char *name = nullptr;
    int value = 0;
};

/// One table: its rows in order.
struct NameTable {
    const Name *rows = nullptr;
    int count = 0;
    /// The name of `value`; "" when the table has none.
    IRIS_DOCUMENT_API const char *nameOf(int value) const;
    /// The value named `name` into `out`; false (out unchanged) for a name the table does not hold.
    IRIS_DOCUMENT_API bool valueOf(const std::string &name, int &out) const;
};

/// iris::SkyType: color, cubemap, equirectangular, gradient, material, realistic, none.
IRIS_DOCUMENT_API const NameTable &skyTypes();
/// Scene::ssrMarch: checker (0), refined (1), dither (2).
IRIS_DOCUMENT_API const NameTable &ssrMarches();
/// The probe-capture tri-states (Scene::giProbeHdr, giProbeShadows): auto (-1), off (0), on (1).
IRIS_DOCUMENT_API const NameTable &probeTriStates();
/// iris::PhysicsCollisionShape: none, plane, sphere, cube, convexhull, trianglemesh, compound.
IRIS_DOCUMENT_API const NameTable &physicsShapes();
/// iris::PhysicsType: none, static, rigidbody (SoftBody is not reachable: no body is built for it).
IRIS_DOCUMENT_API const NameTable &physicsTypes();
/// iris::PhysicsConstraintType: ball, dof6 (None builds nothing: not a name).
IRIS_DOCUMENT_API const NameTable &constraintTypes();

}}  // namespace iris::format
