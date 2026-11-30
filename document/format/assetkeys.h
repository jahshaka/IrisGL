#pragma once
// THE ASSET KEYS (SAVED-SCENE-FORMAT-1 stage 2): the ONE table of every place a saved member holds a LIBRARY ASSET's
// guid, and the two walks over it - ported from Studio's io/assetrefs.cpp (its node and material tables), with what
// that table missed added: the scene level (skyGuid, ambientMusicGuid, the equirect and cube sky guids, the clouds'
// weather map), a sky light's `skyCubeFaces`, and EVERY texture row of the material (its texture rows, not a map list).
// A node's own guid and its node references (a socket's owner, a constraint's ends, a focus target) are NOT assets.
//
// THE SLOTS: in the scene object - skyGuid, ambientMusicGuid, skyData.Equirectangular.equiSkyGuid, every member of
// skyData.Cubemap, clouds.weatherMap; in each node - mesh, texture, colourRampGuid, iesProfile, decalTexture,
// decalNormal, decalEmissive, every member of skyCubeFaces, avatar.asset, animations[].skeletalAnimation.guid; in each
// material - every PbrMaterial texture row's value and customPieceGraph. A value counts when it has a guid's shape
// (8-4-4-4-12 hex) and is not a reserved guid (00000000-0000-0000-0000-...): a ':'-prefixed built-in key is not one.

#include "core/value.h"
#include "document/export.h"

#include <map>
#include <string>
#include <vector>

namespace iris { namespace format {

/// One asset reference and the path it sits at ("scene.tree.nodes[3].mesh") - for reports.
struct Ref {
    std::string guid;
    std::string key;
};

/// Every asset guid `member` references (a scene member, or any member holding a `tree`), in walk order, deduplicated.
IRIS_DOCUMENT_API std::vector<Ref> collectAssetRefs(const Value &member);
/// Every asset guid `map` names rewritten in place, by slot; returns how many values were rewritten.
IRIS_DOCUMENT_API int remapAssetGuids(Value &member, const std::map<std::string, std::string> &map);

}}  // namespace iris::format
