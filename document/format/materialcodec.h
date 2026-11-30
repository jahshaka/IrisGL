#pragma once
// THE MATERIAL's CODEC (SAVED-SCENE-FORMAT-1 stage 2): ONE encode and ONE decode of a material object, where the old
// reader decoded it twice with three differences (scenereader.cpp readPbrMaterial, materialreader.cpp parsePbrMaterial).
// Qt-free: iris::Value only; no store, no path, no file.
//
// THE OBJECT: {"materialType": "pbr", "name", "values": {<every row by its name>, "textureVelocity": [u, v],
// "customPieceGraph": <the graph material's guid, "" for none>}} - every key written. A row's value: a Float a number,
// an Int and a List row (alphaMode, workflow, ...) its INDEX (CALL 6: the labels' order is frozen by
// document.material_list_order - append only, or bump the version), a Bool a bool, a Colour {r,g,b,a} or null for the
// invalid colour, a Vec3 [x,y,z], a Texture its ASSET GUID ("" for none, and for a live texture: its pixels are this
// session's and no file can name them). The header (`format`, `formatVersion`) is the member's, never this object's.
//
// THE DECODE: a fresh PbrMaterial; an absent key (or a value of another kind) keeps the constructor's value; a texture
// row binds its guid with NO path (Material::textureRef("", guid)) - the binder resolves the bytes; `customPieceGraph`
// goes back on the material whatever resolves. A materialType other than "pbr" decodes as the default material (the
// one material class there is).

#include "core/value.h"
#include "document/export.h"
#include "irisglfwd.h"

namespace iris { namespace format {

IRIS_DOCUMENT_API Value encodeMaterial(const MaterialPtr &material);
IRIS_DOCUMENT_API PbrMaterialPtr decodeMaterial(const Value &object);

}}  // namespace iris::format
