// THE ASSET KEYS (assetkeys.h says the table; ported from io/assetrefs.cpp:23-66, :96-182).
#include "document/format/assetkeys.h"

#include "document/materials/pbrmaterial.h"
#include "document/properties/property.h"

#include <functional>
#include <set>

namespace iris { namespace format {

namespace {

using Visit = std::function<void(const std::string &path, std::string &value)>;

const char *const kSceneKeys[] = {"skyGuid", "ambientMusicGuid"};
const char *const kNodeKeys[] = {"mesh", "texture", "colourRampGuid", "iesProfile", "decalTexture", "decalNormal",
                                 "decalEmissive"};

/// The material's asset rows: every texture row of the one material class, and the graph a piece was emitted from.
const std::vector<std::string> &materialKeys()
{
    static const std::vector<std::string> keys = [] {
        std::vector<std::string> out;
        const PbrMaterialPtr material = PbrMaterial::create();   // held: its rows live as long as it does
        for (const Property *p : material->properties())
            if (p->type == PropertyType::Texture) out.push_back(p->name);
        out.push_back("customPieceGraph");
        return out;
    }();
    return keys;
}

Value *at(Value &o, const std::string &key)
{
    if (o.kind() != Kind::Object) return nullptr;
    for (Value::Member &m : o.asObject())
        if (m.first == key) return &m.second;
    return nullptr;
}

void slot(Value &o, const std::string &key, const std::string &path, const Visit &fn)
{
    Value *v = at(o, key);
    if (!v || v->kind() != Kind::String) return;
    std::string s = v->asString();
    fn(path + "." + key, s);
    if (s != v->asString()) *v = Value(s);
}

void everyMember(Value &o, const std::string &key, const std::string &path, const Visit &fn)
{
    Value *block = at(o, key);
    if (!block || block->kind() != Kind::Object) return;
    for (Value::Member &m : block->asObject()) slot(*block, m.first, path + "." + key, fn);
}

void visitTree(Value &tree, const std::string &path, const Visit &fn)
{
    if (Value *nodes = at(tree, "nodes"); nodes && nodes->kind() == Kind::Array) {
        for (std::size_t i = 0; i < nodes->asArray().size(); ++i) {
            Value &n = nodes->asArray()[i];
            const std::string p = path + ".nodes[" + std::to_string(i) + "]";
            for (const char *k : kNodeKeys) slot(n, k, p, fn);
            everyMember(n, "skyCubeFaces", p, fn);
            if (Value *avatar = at(n, "avatar")) slot(*avatar, "asset", p + ".avatar", fn);
            if (Value *anims = at(n, "animations"); anims && anims->kind() == Kind::Array)
                for (std::size_t a = 0; a < anims->asArray().size(); ++a)
                    if (Value *skel = at(anims->asArray()[a], "skeletalAnimation"))
                        slot(*skel, "guid", p + ".animations[" + std::to_string(a) + "].skeletalAnimation", fn);
        }
    }
    if (Value *materials = at(tree, "materials"); materials && materials->kind() == Kind::Array) {
        for (std::size_t i = 0; i < materials->asArray().size(); ++i) {
            Value *values = at(materials->asArray()[i], "values");
            if (!values) continue;
            const std::string p = path + ".materials[" + std::to_string(i) + "].values";
            for (const std::string &k : materialKeys()) slot(*values, k, p, fn);
        }
    }
}

void visitMember(Value &member, const Visit &fn)
{
    if (Value *scene = at(member, "scene")) {
        for (const char *k : kSceneKeys) slot(*scene, k, "scene", fn);
        if (Value *sky = at(*scene, "skyData")) {
            if (Value *equi = at(*sky, "Equirectangular")) slot(*equi, "equiSkyGuid", "scene.skyData.Equirectangular", fn);
            everyMember(*sky, "Cubemap", "scene.skyData", fn);
        }
        if (Value *clouds = at(*scene, "clouds")) slot(*clouds, "weatherMap", "scene.clouds", fn);
        if (Value *tree = at(*scene, "tree")) visitTree(*tree, "scene.tree", fn);
        return;
    }
    if (Value *tree = at(member, "tree")) visitTree(*tree, "tree", fn);
}

bool isAssetGuid(const std::string &v)
{
    if (v.size() != 36 || v.compare(0, 24, "00000000-0000-0000-0000-") == 0) return false;
    for (std::size_t i = 0; i < 36; ++i) {
        const char c = v[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (c != '-') return false; }
        else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

}   // namespace

std::vector<Ref> collectAssetRefs(const Value &member)
{
    std::vector<Ref> refs;
    std::set<std::string> seen;
    Value copy = member;   // visited mutably; nothing is written back
    visitMember(copy, [&](const std::string &path, std::string &value) {
        if (isAssetGuid(value) && seen.insert(value).second) refs.push_back({value, path});
    });
    return refs;
}

int remapAssetGuids(Value &member, const std::map<std::string, std::string> &map)
{
    if (map.empty()) return 0;
    int rewritten = 0;
    visitMember(member, [&](const std::string &, std::string &value) {
        const auto it = map.find(value);
        if (it == map.end()) return;
        value = it->second;
        ++rewritten;
    });
    return rewritten;
}

}}  // namespace iris::format
