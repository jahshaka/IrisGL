// THE NODE FAMILY (SCRIPT-IN-ENGINE-1): engine.node.* - a scene's nodes, by the engine's own ids.
#include "script/commands.h"
#include "script/records_node.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Math.h"

namespace jahshaka { namespace engine { namespace script {

void registerNodeCommands(Host &host, const Commands &k)
{
    Registry &r = host.registry();
    r.add({"engine.node.create", {Access::Changes, {target(handle("scene", kScene))}, Kind::Int, kNode},
           "A node at the scene's root, at the identity transform; answers -> node id."},
          [k](Call &c) -> Value {
              Scene *s = k.scene(c, c[0]);
              if (!s) return Value();
              const NodeId id = s->createNode();
              if (!id) return c.refuse(k.st->engine->lastError());
              noteMade(*k.st, s, MadeKind::Node, id);
              return c.name(kNode, id);
          });
    r.add({"engine.node.destroy", {Access::Changes, {target(handle("scene", kScene)), target(handle("node", kNode))}, Kind::Bool},
           "Removes a node of the scene (Scene::removeNode: its children go to the scene's root); its handle names "
           "nothing after."},
          [k](Call &c) -> Value {
              Scene *s = k.scene(c, c[0]);
              if (!s || !k.mine(c, s, MadeKind::Node, Call::idOf(c[1]), "destroy")) return Value();
              if (!s->removeNode(NodeId(Call::idOf(c[1])))) return c.refuse(k.st->engine->lastError());
              forgetMade(*k.st, s, MadeKind::Node, Call::idOf(c[1]));
              return Value(true);
          });
    r.add({"engine.node.attachMesh",
           {Access::Changes, {target(handle("scene", kScene)), target(handle("node", kNode)),
             object("draw", {handle("mesh", kMesh), handle("material", kMaterial)})},
            Kind::Bool},
           "Draws {mesh: mesh id, material: material id} at the node."},
          [k](Call &c) -> Value {
              Scene *s = k.scene(c, c[0]);
              if (!s || !k.mine(c, s, MadeKind::Node, Call::idOf(c[1]), "change")) return Value();
              if (!s->attachMesh(NodeId(Call::idOf(c[1])), MeshId(Call::idOf(c[2]["mesh"])),
                                 MaterialId(Call::idOf(c[2]["material"]))))
                  return c.refuse(k.st->engine->lastError());
              return Value(true);
          });
    r.add({"engine.node.setTransform",
           {Access::Changes, {target(handle("scene", kScene)), target(handle("node", kNode)),
             object("transform", {numbers("position", 3, vec(Vec3(0, 0, 0))),
                                  numbers("rotation", 4, Value(Value::Array{Value(0.0), Value(0.0), Value(0.0), Value(1.0)})),
                                  numbers("scale", 3, vec(Vec3(1, 1, 1)))})},
            Kind::Null},
           "The node's local transform: position, rotation (a quaternion x, y, z, w) and scale; an absent part is the "
           "identity's."},
          [k](Call &c) -> Value {
              Scene *s = k.scene(c, c[0]);
              if (!s || !k.mine(c, s, MadeKind::Node, Call::idOf(c[1]), "change")) return Value();
              const Value::Array &q = c[2]["rotation"].asArray();
              s->setNodeTransform(NodeId(Call::idOf(c[1])), toVec3(c[2]["position"]),
                                  Quat(float(q[0].asNumber()), float(q[1].asNumber()), float(q[2].asNumber()),
                                       float(q[3].asNumber())),
                                  toVec3(c[2]["scale"]));
              return Value();
          });
    // THE FLAT BATCH (2a a4): N nodes' transforms in ONE call, each part a flat array of numbers (2.2 us an element
    // against 7.2 for an array of objects: the S9 bench). THE MAXIMUM, 65,536 nodes: one call stays under ~0.15 s.
    constexpr unsigned kBatch = 65536;
    r.add({"engine.node.setTransforms",
           {Access::Changes,
            {target(handle("scene", kScene)),
             object("transforms", {handles("nodes", kNode).upTo(kBatch),
                                   arg("positions", Kind::Array, Value()).upTo(3 * kBatch).flat(3).asFloat(),
                                   arg("rotations", Kind::Array, Value()).upTo(4 * kBatch).flat(4).asFloat(),
                                   arg("scales", Kind::Array, Value()).upTo(3 * kBatch).flat(3).asFloat()})},
            Kind::Null},
           "The local transforms of N nodes in one call, as engine.node.setTransform sets one: positions (3 N numbers), "
           "rotations (4 N: quaternions x, y, z, w) and scales (3 N), node i's at 3 i / 4 i / 3 i. A part left out is "
           "the identity's for every node. Every node and every number is checked before any node moves."},
          [k](Call &c) -> Value {
              const Value::Array &nodes = c[1]["nodes"].asArray();
              const Value &pos = c[1]["positions"], &rot = c[1]["rotations"], &scl = c[1]["scales"];
              const struct { const Value &v; std::size_t stride; const char *name; } parts[] = {
                  {pos, 3, "positions"}, {rot, 4, "rotations"}, {scl, 3, "scales"}};
              for (const auto &p : parts)
                  if (!p.v.isNull() && p.v.asArray().size() != p.stride * nodes.size())
                      return c.fail(std::string("transforms.") + p.name + " holds " + std::to_string(p.v.asArray().size()) +
                                    " numbers, not " + std::to_string(p.stride) + " x " + std::to_string(nodes.size()) +
                                    " nodes");
              Scene *s = k.scene(c, c[0]);
              if (!s) return Value();
              for (const Value &n : nodes)   // (every node before any moves)
                  if (!k.mine(c, s, MadeKind::Node, Call::idOf(n), "change")) return Value();
              const auto at = [](const Value &v, std::size_t i) { return float(v.asArray()[i].asNumber()); };
              for (std::size_t i = 0; i < nodes.size(); ++i)
                  s->setNodeTransform(NodeId(Call::idOf(nodes[i])),
                                      pos.isNull() ? Vec3(0, 0, 0) : Vec3(at(pos, 3 * i), at(pos, 3 * i + 1), at(pos, 3 * i + 2)),
                                      rot.isNull() ? Quat() : Quat(at(rot, 4 * i), at(rot, 4 * i + 1), at(rot, 4 * i + 2),
                                                                   at(rot, 4 * i + 3)),
                                      scl.isNull() ? Vec3(1, 1, 1) : Vec3(at(scl, 3 * i), at(scl, 3 * i + 1), at(scl, 3 * i + 2)));
              return Value();
          });
    // THE NODE's FLAGS (2c, builder P): one bool (or the face cull) a command, each on a node this host may change
    // (Commands::mine) - the engine's own setter, no record.
    const auto flag = [&r, k](const char *name, const char *member, const char *doc, void (Scene::*set)(NodeId, bool)) {
        r.add({name, {Access::Changes, {target(handle("scene", kScene)), target(handle("node", kNode)), arg(member, Kind::Bool)},
                      Kind::Null},
               doc},
              [k, set](Call &c) -> Value {
                  Scene *s = k.scene(c, c[0]);
                  if (!s || !k.mine(c, s, MadeKind::Node, Call::idOf(c[1]), "change")) return Value();
                  (s->*set)(NodeId(Call::idOf(c[1])), c[2].asBool());
                  return Value();
              });
    };
    flag("engine.node.setVisible", "visible",
         "The node's OWN visibility (Scene::setNodeVisible): a node is drawn when it and every ancestor are visible; "
         "hiding it hides its subtree (geometry, lights, decals, particles, GI), showing it restores each descendant to "
         "its own flag.",
         &Scene::setNodeVisible);
    flag("engine.node.setMovable", "movable",
         "Whether the node MOVES (Scene::setNodeMovable): a mover's items take the movers' channel (the probes do not "
         "capture them); the voxels hold it at its pose either way.",
         &Scene::setNodeMovable);
    flag("engine.node.setHelper", "helper",
         "Whether the node is an EDITOR HELPER (Scene::setNodeHelper): drawn in the views, never captured by a "
         "reflection probe, a shadow map or the GI. Not inherited: set on each node that carries helper geometry.",
         &Scene::setNodeHelper);
    flag("engine.node.setCastShadow", "castShadow",
         "Whether the node CASTS SHADOWS (Scene::setNodeCastShadow): drawn into the shadow maps and stopping the voxels' "
         "lamp shadow rays (the GI's direct) only when it does; it is lit and bounces light either way. Not inherited.",
         &Scene::setNodeCastShadow);
    r.add({"engine.node.setFaceCull",
           {Access::Changes, {target(handle("scene", kScene)), target(handle("node", kNode)), paramOf<FaceCull>("cull")},
            Kind::Null},
           "Which faces of the node's mesh are culled (Scene::setNodeFaceCull): \"material\" (its material's own "
           "culling), \"back\", \"front\" or \"twoSided\" (none)."},
          [k](Call &c) -> Value {
              Scene *s = k.scene(c, c[0]);
              if (!s || !k.mine(c, s, MadeKind::Node, Call::idOf(c[1]), "change")) return Value();
              FaceCull cull = FaceCull::Material;
              std::string why;
              if (!fromValue(c[2], cull, "cull", why)) return c.fail(why);
              s->setNodeFaceCull(NodeId(Call::idOf(c[1])), cull);
              return Value();
          });
}

}}}  // namespace jahshaka::engine::script
