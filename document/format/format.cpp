// iris::format - the family's header and its refusal (format.h says the laws).
#include "document/format/format.h"

namespace iris { namespace format {

const char *memberId(Member m)
{
    switch (m) {
    case Member::Scene:     return "jahshaka.scene";
    case Member::Object:    return "jahshaka.object";
    case Member::Material:  return "jahshaka.material";
    case Member::Fragment:  return "jahshaka.fragment";
    case Member::Clipboard: return "jahshaka.clipboard";
    }
    return "";
}

const char *memberName(Member m)
{
    switch (m) {
    case Member::Scene:     return "scene";
    case Member::Object:    return "object";
    case Member::Material:  return "material";
    case Member::Fragment:  return "fragment";
    case Member::Clipboard: return "clipboard";
    }
    return "";
}

Value header(Member m)
{
    Value::Object o;
    o.emplace_back("format", Value(memberId(m)));
    o.emplace_back("formatVersion", Value(kVersion));
    return Value(std::move(o));
}

std::string refusal(const Value &member, Member m)
{
    const std::string notA = std::string("not a ") + memberName(m);
    if (member.kind() != Kind::Object) return notA;
    const Value *id = member.find("format");
    if (!id || id->kind() != Kind::String || id->asString() != memberId(m)) return notA;
    // a member with no formatVersion is version 1, the format before any version was written
    const Value *ver = member.find("formatVersion");
    long long v = 1;
    if (ver && ver->kind() == Kind::Int) v = ver->asInt();
    else if (ver) v = 0;   // not an integer (a fraction, a string, null): no version this build ever wrote
    if (v == kVersion) return std::string();
    return "format version " + std::to_string(v) + ", made by " + (v > kVersion ? "a newer" : "an older") +
           " Jahshaka; this build reads version " + std::to_string(kVersion);
}

}}  // namespace iris::format
