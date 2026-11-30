#pragma once
// iris::format - THE SAVED FAMILY's ONE HEADER (SAVED-SCENE-FORMAT-1 stage 2): five members, one version. A member is a
// JSON object whose FIRST two members are `format` (its id) and `formatVersion` (kVersion); the compact writer keeps
// insertion order (core/json.h), so a reader that sniffs the first member finds the id first. The undo fragment held in
// memory is the same tree value with no header (it never becomes bytes). Qt-free: iris::Value only.
//
// THE REFUSAL (every door's words): a value that is not an object, names another `format` or another `formatVersion`
// is refused BY NAME - "not a <member>" for another format, "format version N, made by a newer|an older Jahshaka; this
// build reads version 3" for another version (a member with no formatVersion reads as version 1).

#include "core/value.h"
#include "document/export.h"

#include <string>

namespace iris { namespace format {

/// The family's one version.
constexpr int kVersion = 3;

/// The five members.
enum class Member { Scene, Object, Material, Fragment, Clipboard };

/// The member's id: "jahshaka.scene", "jahshaka.object", "jahshaka.material", "jahshaka.fragment", "jahshaka.clipboard".
IRIS_DOCUMENT_API const char *memberId(Member m);
/// The member's plain name, for a refusal: "scene", "object", "material", "fragment", "clipboard".
IRIS_DOCUMENT_API const char *memberName(Member m);
/// A new object holding the header alone: {"format": <id>, "formatVersion": kVersion} - the members follow.
IRIS_DOCUMENT_API Value header(Member m);
/// "" when `member` is an object carrying this build's header for `m`; else the refusal's words.
IRIS_DOCUMENT_API std::string refusal(const Value &member, Member m);

}}  // namespace iris::format
