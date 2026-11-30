#pragma once
// THE SCENE's CODEC (SAVED-SCENE-FORMAT-1 stage 2): the `jahshaka.scene` member - the family's header, then "scene": the
// world keys of class O under today's names (scenewriter.cpp:103-299; B (2)'s table), the `world` block (CALL 4) and the
// `tree` (treecodec.h). The editor block is not the codec's (stage 3). Qt-free and PURE: no store, no path, no file.
//
// THE WORLD BLOCK replaces every World- and Photon-tiered field key, the untiered rows' keys, `worldMode`,
// `worldOverrides` and `giTier`: {"mode": <low|medium|high|epic|custom>, "photon": <bool>, "photonTier": <name>,
// "values": {<row id>: <value>, ...}, "pinned": [<row id>, ...]} from storedOf (worldstored.h). A row's value is its
// option id when that id is not a number's text, else the integer (a pinned shadow resolution of 3000 is legal); a Bool
// row a JSON bool. THE DECODE: a fresh Scene, the O keys (today's clamps), then applyStored, then the tree with its one
// root decoded onto the World node (all but its transform, which stays the identity), then the active
// camera (validated against the cameras the tree registered) and the play mode. A `photon` id in `pinned` is ignored.
//
// A NON-FINITE NUMBER is written as null and counted (EncodeReport, "scene.<key>" or "scene.tree.nodes[i].<key>").
// REFUSED BY NAME, with a null scene: a member that is not this build's `jahshaka.scene` (format.h's words), a
// `scene` that is not an object, a tree the tree codec refuses.

#include "core/value.h"
#include "document/export.h"
#include "document/format/treecodec.h"
#include "irisglfwd.h"

#include <string>
#include <unordered_set>

namespace iris { namespace format {

struct DecodeReport {
    int cascadeRowsDropped = 0;   ///< giCascadeSet rows past the renderer's slot table (a scene issue's count)
};

IRIS_DOCUMENT_API Value encodeScene(const ScenePtr &scene, const std::unordered_set<std::string> *omitted,
                                    EncodeReport &report);
IRIS_DOCUMENT_API ScenePtr decodeScene(const Value &member, DecodeReport &report, std::string &why);

}}  // namespace iris::format
