#pragma once
// THE TREE's CODEC (SAVED-SCENE-FORMAT-1 stage 2, THE DOMAIN's RULES "THE TREE"): a node tree as
// {"materials": [M0, M1, ...], "nodes": [N0, N1, ...]}. Nodes in PRE-ORDER, each with `parent` (the index of its parent
// in `nodes`, -1 for a root; siblings keep list order); a mesh node's `material` indexes `materials`, which holds each
// DISTINCT material once in first-use order (distinct = unequal compact text). THE TABLE IS AN ENCODING, NOT SHARED
// STATE: the decode gives every node its own material object. Qt-free, PURE: no store, no path, no file - a reference to
// an asset is decoded as its guid whatever resolves (the binder's miss, never the decode's).
//
// A NODE: every key of today's writer under today's name (scenewriter.cpp:362-1082), except: `pos` / `scale` and every
// vector an array [x,y,z]; `rot` and a socket's rotation [x,y,z,w]; a colour {r,g,b,a} or null for the invalid colour;
// `children` gone (`parent`); `material` an index (-1: the node holds none); the physics shape / type and the
// constraint type by NAME; the emitter's `blendMode` is `additive`; `physicsObject` gone - `physics` is present exactly
// when the node is a physics body; every conditional key written always, but for the three components (`avatar`,
// `locomotion`, `physics`), whose PRESENCE is the component, a locomotion's roles (a set role is a member) and its
// `asset` (written when the component holds one).
//
// THE DECODE: an absent key reads the constructor's value; a number is clamped as today's reader clamps; an unknown enum
// name leaves the constructor's value; an empty or absent `guid` is MINTED (a node without one is unaddressable).
// STRUCTURE IS REFUSED, never clamped: `nodes` or `materials` not an array, a node not an object, a `parent` that is
// not an earlier index, a `material` outside the table - the whole tree, by name, with a null result.
// NOT THE CODEC's (the caller's tail): applyDefaultPose, applyStaticDefaults, a light's icon, any resolved path.
//
// A NON-FINITE NUMBER (CALL 15) is written as null and COUNTED (EncodeReport.nonFinite, the first one's path); the
// decode then reads the constructor's value there.

#include "core/value.h"
#include "document/export.h"
#include "irisglfwd.h"

#include <string>
#include <unordered_set>
#include <vector>

namespace iris { namespace format {

struct EncodeReport {
    int nodes = 0;                 ///< nodes written
    int materials = 0;             ///< distinct materials written
    int nonFinite = 0;             ///< non-finite numbers written as null
    std::string firstNonFinite;    ///< the first one's path ("tree.nodes[3].speed")
    int deviationsPinned = 0;      ///< World rows that deviated unpinned and were stored as pins (encodeScene)
    double internMs = 0.0;         ///< the material table's share of the walk (a report, never a bar)
};

/// The subtrees under `roots` (pre-order), skipping every node whose guid is in `omitted` and its subtree.
IRIS_DOCUMENT_API Value encodeTree(const std::vector<SceneNodePtr> &roots,
                                   const std::unordered_set<std::string> *omitted, EncodeReport &report);
/// The roots `tree` holds; an empty list with `why` when it is refused. With `into`, the tree's ONE root is the node
/// `into` already is: everything it carries but its transform is decoded onto `into` (an empty guid keeps `into`'s),
/// its children are attached to `into`, and the result is {into} (a scene's World node: the identity transform the
/// whole graph is expressed in, scenereader.cpp:711-719).
IRIS_DOCUMENT_API std::vector<SceneNodePtr> decodeTree(const Value &tree, std::string &why,
                                                       const SceneNodePtr &into = SceneNodePtr());
/// Every non-finite Number under `value` replaced by null, counted into `report` with the first one's path (`path`
/// is `value`'s own).
IRIS_DOCUMENT_API void guardNonFinite(Value &value, const std::string &path, EncodeReport &report);

}}  // namespace iris::format
