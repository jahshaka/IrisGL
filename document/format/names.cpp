// THE DOCUMENT's NAME TABLES (names.h says the law).
#include "document/format/names.h"

#include "document/physics/physicsproperties.h"
#include "document/scenegraph/scene.h"

namespace iris { namespace format {

const char *NameTable::nameOf(int value) const
{
    for (int i = 0; i < count; ++i)
        if (rows[i].value == value) return rows[i].name;
    return "";
}

bool NameTable::valueOf(const std::string &name, int &out) const
{
    for (int i = 0; i < count; ++i)
        if (name == rows[i].name) { out = rows[i].value; return true; }
    return false;
}

namespace {
template <int N>
NameTable table(const Name (&rows)[N]) { return NameTable{rows, N}; }

const Name kSkyTypes[] = {
    {"color", int(SkyType::SINGLE_COLOR)},  {"cubemap", int(SkyType::CUBEMAP)},
    {"equirectangular", int(SkyType::EQUIRECTANGULAR)}, {"gradient", int(SkyType::GRADIENT)},
    {"material", int(SkyType::MATERIAL)},   {"realistic", int(SkyType::REALISTIC)}, {"none", int(SkyType::NONE)},
};
const Name kSsrMarches[] = {{"checker", 0}, {"refined", 1}, {"dither", 2}};
const Name kProbeTriStates[] = {{"auto", -1}, {"off", 0}, {"on", 1}};
const Name kPhysicsShapes[] = {
    {"none", int(PhysicsCollisionShape::None)},         {"plane", int(PhysicsCollisionShape::Plane)},
    {"sphere", int(PhysicsCollisionShape::Sphere)},     {"cube", int(PhysicsCollisionShape::Cube)},
    {"convexhull", int(PhysicsCollisionShape::ConvexHull)},
    {"trianglemesh", int(PhysicsCollisionShape::TriangleMesh)}, {"compound", int(PhysicsCollisionShape::Compound)},
};
const Name kPhysicsTypes[] = {
    {"none", int(PhysicsType::None)}, {"static", int(PhysicsType::Static)}, {"rigidbody", int(PhysicsType::RigidBody)},
};
const Name kConstraintTypes[] = {{"ball", int(PhysicsConstraintType::Ball)}, {"dof6", int(PhysicsConstraintType::Dof6)}};
}   // namespace

const NameTable &skyTypes() { static const NameTable t = table(kSkyTypes); return t; }
const NameTable &ssrMarches() { static const NameTable t = table(kSsrMarches); return t; }
const NameTable &probeTriStates() { static const NameTable t = table(kProbeTriStates); return t; }
const NameTable &physicsShapes() { static const NameTable t = table(kPhysicsShapes); return t; }
const NameTable &physicsTypes() { static const NameTable t = table(kPhysicsTypes); return t; }
const NameTable &constraintTypes() { static const NameTable t = table(kConstraintTypes); return t; }

}}  // namespace iris::format
