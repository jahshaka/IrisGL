// THE SCENE's CODEC (scenecodec.h says the law). The O keys, their order, fallbacks and clamps are today's
// (scenewriter.cpp:103-299; scenereader.cpp:299-780; the cascade set's read, io/cascadesetformat.h, moved here on Value).
#include "document/format/scenecodec.h"

#include "core/math/scalar.h"
#include "document/format/format.h"
#include "document/format/names.h"
#include "document/format/worldstored.h"
#include "document/input/possession.h"
#include "document/mapvalue.h"
#include "document/properties/valueshapes.h"
#include "document/scenegraph/cameralens.h"
#include "document/scenegraph/looks.h"
#include "document/scenegraph/scene.h"
#include "document/scenegraph/scenenode.h"
#include "document/scenegraph/vrworldrows.h"
#include "document/scenegraph/worldmodes.h"
#include "jahshaka/engine/GiModes.h"

#include <algorithm>
#include <cmath>

namespace iris { namespace format {

namespace {

using O = Value::Object;

Value f(double v) { return Value(v); }
float num(const Value &o, const char *key, float d) { return float(numberOr(o, key, d)); }
float clampF(const Value &o, const char *key, float d, double lo, double hi)
{
    return float(iris::bound(lo, numberOr(o, key, d), hi));
}
int clampI(const Value &o, const char *key, int d, int lo, int hi) { return iris::bound(lo, intOr(o, key, d), hi); }

/// A World row's value as the file stores it (scenecodec.h): an option id that is not a number's text, else the integer.
Value rowValue(const worldmodes::Row &r, int v)
{
    if (r.type == worldmodes::RowType::Bool) return Value(v != 0);
    const std::string id = worldmodes::valueId(r, v);
    const bool numeric = !id.empty() && id.find_first_not_of("-0123456789") == std::string::npos;
    return numeric ? Value(v) : Value(id);
}

/// The value the file stores for `r` into `out`; false for a value this build cannot read (the row is then not stored).
bool rowValueOf(const worldmodes::Row &r, const Value &v, int &out)
{
    if (r.type == worldmodes::RowType::Bool) {
        if (v.kind() != Kind::Bool) return false;
        out = v.asBool() ? 1 : 0;
        return true;
    }
    if (v.kind() == Kind::String) return worldmodes::valueFromId(r, v.asString(), out);
    double n = 0.0;
    if (!numberOf(v, n) || n != std::floor(n) || n < -2147483648.0 || n > 2147483647.0) return false;
    out = int(n);
    return true;
}

Value encodeWorld(const ScenePtr &scene, EncodeReport &report)
{
    const WorldStored st = storedOf(scene);
    O values;
    for (const auto &v : st.values) values.emplace_back(v.first, rowValue(*worldmodes::row(v.first), v.second));
    Value::Array pinned;
    for (const std::string &id : st.pinned) {
        pinned.emplace_back(id);
        report.deviationsPinned += scene->worldOverrides.find(id) == nullptr;
    }
    return Value(O{{"mode", Value(worldmodes::modeName(st.mode))},
                   {"photon", Value(st.photonOn)},
                   {"photonTier", Value(worldmodes::photonTierName(st.photonTier))},
                   {"values", Value(std::move(values))},
                   {"pinned", Value(std::move(pinned))}});
}

WorldStored decodeWorld(const Value &w)
{
    WorldStored st;   // the constructor's mode (Custom) and Photon state when absent
    {
        bool ok = false;
        const worldmodes::Mode m = worldmodes::modeFromName(stringOr(w, "mode"), &ok);
        if (ok) st.mode = m;
    }
    st.photonOn = boolOr(w, "photon", st.photonOn);
    {
        bool ok = false;
        const worldmodes::PhotonTier t = worldmodes::photonTierFromName(stringOr(w, "photonTier"), &ok);
        if (ok) st.photonTier = t;
    }
    const Value &values = w["values"];
    for (const worldmodes::Row &r : worldmodes::rows()) {   // the row table's order, whatever the file's
        const Value *v = values.find(r.id);
        int out = 0;
        if (v && rowValueOf(r, *v, out)) st.values.emplace_back(r.id, out);
    }
    const Value &pinned = w["pinned"];
    if (pinned.kind() == Kind::Array)
        for (const worldmodes::Row &r : worldmodes::rows())
            for (const Value &id : pinned.asArray())
                if (id.kind() == Kind::String && id.asString() == r.id) { st.pinned.push_back(r.id); break; }
    return st;
}

}   // namespace

Value encodeScene(const ScenePtr &scene, const std::unordered_set<std::string> *omitted, EncodeReport &report)
{
    O s;
    s.emplace_back("skyType", Value(skyTypes().nameOf(int(scene->skyType))));
    s.emplace_back("skyGuid", Value(scene->skyGuid));
    s.emplace_back("sunLight", Value(scene->sunLightGuid));
    s.emplace_back("sunDiscVisible", Value(scene->sunDiscVisible));
    s.emplace_back("sunDiscInProbes", Value(scene->sunDiscInProbes));
    s.emplace_back("sunDiscSize", f(scene->sunDiscSize));
    vrworldrows::write(scene, s);
    {
        O sky;
        for (const auto &entry : scene->skyData) sky.emplace_back(entry.first, entry.second);
        s.emplace_back("skyData", Value(std::move(sky)));
    }
    s.emplace_back("clouds", scene->clouds.toJson());
    s.emplace_back("heightFog", scene->heightFog.toJson());
    s.emplace_back("sunContact", scene->sunContact.toJson());
    s.emplace_back("ambientMusicGuid", Value(scene->ambientMusicGuid));
    s.emplace_back("ambientMusicVolume", f(scene->ambientMusicVolume));
    s.emplace_back("gravity", f(scene->gravity));
    s.emplace_back("fogColor", colourRowValue(scene->fogColor));
    s.emplace_back("fogEnabled", Value(scene->fogEnabled));
    s.emplace_back("fogDensity", f(scene->fogDensity));
    s.emplace_back("fogHeightDensity", f(scene->fogHeightDensity));
    s.emplace_back("fogHeightFalloff", f(scene->fogHeightFalloff));
    s.emplace_back("fogHeightLevel", f(scene->fogHeightLevel));
    s.emplace_back("particleTimeScale", f(scene->particleTimeScale));
    s.emplace_back("exposureEv", f(scene->exposure));
    s.emplace_back("exposureMinEv", f(scene->exposureMin));
    s.emplace_back("exposureMaxEv", f(scene->exposureMax));
    s.emplace_back("exposureMeterLow", f(scene->exposureMeterLowPercent));
    s.emplace_back("exposureMeterHigh", f(scene->exposureMeterHighPercent));
    s.emplace_back("bloomThreshold", f(scene->bloomThreshold));
    s.emplace_back("bloomKnee", f(scene->bloomKnee));
    s.emplace_back("bloomAmount", f(scene->bloomAmount));
    for (int i = 0; i < lens::ImageParamCount; ++i) s.emplace_back(lens::imageParams()[i].id, f(scene->image[i]));
    s.emplace_back("ssaoPower", f(scene->ssaoPower));
    s.emplace_back("ssaoRadius", f(scene->ssaoRadius));
    s.emplace_back("ssrMarch", Value(ssrMarches().nameOf(scene->ssrMarch)));
    s.emplace_back("distortionStrength", f(scene->distortionStrength));
    s.emplace_back("looks", normalizeLookStack(scene->looks));
    s.emplace_back("planarReflectionResolution", Value(scene->planarReflectionResolution));
    s.emplace_back("giUpdateBudget", Value(scene->giUpdateBudget));
    s.emplace_back("giPccGrid", vec3ToValue(scene->giPccGrid));
    s.emplace_back("giProbeHdr", Value(probeTriStates().nameOf(scene->giProbeHdr)));
    s.emplace_back("giProbeShadows", Value(probeTriStates().nameOf(scene->giProbeShadows)));
    s.emplace_back("giProbeOverlap", f(scene->giProbeOverlap));
    s.emplace_back("giProbeSnapDeviation", f(scene->giProbeSnapDeviation));
    s.emplace_back("giProbeSnapSidesMin", f(scene->giProbeSnapSidesMin));
    s.emplace_back("giProbeSnapSidesMax", f(scene->giProbeSnapSidesMax));
    s.emplace_back("giCascadeInstanceCap", Value(scene->giCascadeInstanceCap));
    s.emplace_back("giCardBudgetTexels", Value(scene->giCardBudgetTexels));
    s.emplace_back("giDragMoverChannel", Value(scene->giDragMoverChannel));
    {
        Value::Array set;
        for (const Vec3 &c : scene->giCascadeSet) set.emplace_back(vec3ToValue(c));
        s.emplace_back("giCascadeSet", Value(std::move(set)));
    }
    s.emplace_back("activeCamera", Value(scene->activeCameraGuid));
    s.emplace_back("playMode", Value(playModeName(scene->getPlayMode())));
    s.emplace_back("world", encodeWorld(scene, report));
    Value sceneObj(std::move(s));
    guardNonFinite(sceneObj, "scene", report);
    // the tree last: its own walk guards its nodes
    EncodeReport treeReport;
    Value tree = encodeTree({scene->getRootNode()}, omitted, treeReport);
    if (treeReport.nonFinite && report.firstNonFinite.empty())
        report.firstNonFinite = "scene." + treeReport.firstNonFinite;
    report.nonFinite += treeReport.nonFinite;
    report.nodes = treeReport.nodes;
    report.materials = treeReport.materials;
    report.internMs = treeReport.internMs;
    sceneObj.asObject().emplace_back("tree", std::move(tree));
    Value member = header(Member::Scene);
    member.asObject().emplace_back("scene", std::move(sceneObj));
    return member;
}

ScenePtr decodeScene(const Value &member, DecodeReport &report, std::string &why)
{
    why = refusal(member, Member::Scene);
    if (!why.empty()) return ScenePtr();
    const Value &s = member["scene"];
    if (s.kind() != Kind::Object) { why = "the scene member holds no scene object"; return ScenePtr(); }
    const ScenePtr scene = Scene::create();

    scene->skyGuid = stringOr(s, "skyGuid", scene->skyGuid);
    scene->sunLightGuid = stringOr(s, "sunLight", scene->sunLightGuid);
    scene->sunDiscVisible = boolOr(s, "sunDiscVisible", scene->sunDiscVisible);
    scene->sunDiscInProbes = boolOr(s, "sunDiscInProbes", scene->sunDiscInProbes);
    scene->sunDiscSize = clampF(s, "sunDiscSize", scene->sunDiscSize, kMinSunDiscSize, kMaxSunDiscSize);
    vrworldrows::read(scene, s);
    scene->clouds = CloudLayer::fromJson(objectOr(s, "clouds"));
    scene->heightFog = HeightFog::fromJson(objectOr(s, "heightFog"));
    scene->sunContact = SunContact::fromJson(objectOr(s, "sunContact"));
    scene->ambientMusicGuid = stringOr(s, "ambientMusicGuid", scene->ambientMusicGuid);
    scene->ambientMusicVolume = clampF(s, "ambientMusicVolume", scene->ambientMusicVolume, 0.0, 100.0);
    {
        int sky = int(scene->skyType);
        if (s["skyType"].kind() == Kind::String && skyTypes().valueOf(s["skyType"].asString(), sky))
            scene->skyType = SkyType(sky);
    }
    if (s["skyData"].kind() == Kind::Object)
        for (const Value::Member &m : s["skyData"].asObject())
            if (m.second.kind() == Kind::Object) scene->skyData.insert_or_assign(m.first, m.second);
    // the typed sky fields the block carries (the images are the binder's: they need the store)
    switch (scene->skyType) {
    case SkyType::SINGLE_COLOR:
        scene->skyColor = colourFromValue(valueOr(scene->skyData, "SingleColor")["skyColor"]);
        break;
    case SkyType::REALISTIC:
        scene->setSkyRealistic(Scene::skyRealisticFromJson(valueOr(scene->skyData, "Realistic")));
        break;
    case SkyType::GRADIENT: {
        const Value g = valueOr(scene->skyData, "Gradient");
        scene->gradientTop = colourFromValue(g["gradientTop"]);
        scene->gradientMid = colourFromValue(g["gradientMid"]);
        scene->gradientBot = colourFromValue(g["gradientBot"]);
        scene->gradientOffset = num(g, "gradientOffset", scene->gradientOffset);
        break;
    }
    default:
        break;
    }
    if (const Value *fog = s.find("fogColor")) colourOfRowValue(*fog, scene->fogColor);
    scene->fogEnabled = boolOr(s, "fogEnabled", scene->fogEnabled);
    scene->fogDensity = num(s, "fogDensity", scene->fogDensity);
    scene->fogHeightDensity = num(s, "fogHeightDensity", scene->fogHeightDensity);
    scene->fogHeightFalloff = num(s, "fogHeightFalloff", scene->fogHeightFalloff);
    scene->fogHeightLevel = num(s, "fogHeightLevel", scene->fogHeightLevel);
    scene->particleTimeScale = std::max(0.0f, num(s, "particleTimeScale", scene->particleTimeScale));
    scene->exposure = clampF(s, "exposureEv", scene->exposure, -16.0, 16.0);
    scene->exposureMin = clampF(s, "exposureMinEv", scene->exposureMin, -16.0, 16.0);
    scene->exposureMax = clampF(s, "exposureMaxEv", scene->exposureMax, -16.0, 16.0);
    if (scene->exposureMax < scene->exposureMin) std::swap(scene->exposureMin, scene->exposureMax);
    scene->exposureMeterLowPercent = clampF(s, "exposureMeterLow", scene->exposureMeterLowPercent, 0.0, 100.0);
    scene->exposureMeterHighPercent = clampF(s, "exposureMeterHigh", scene->exposureMeterHighPercent, 0.0, 100.0);
    if (scene->exposureMeterHighPercent < scene->exposureMeterLowPercent)
        std::swap(scene->exposureMeterLowPercent, scene->exposureMeterHighPercent);
    scene->bloomThreshold = num(s, "bloomThreshold", scene->bloomThreshold);
    scene->bloomKnee = num(s, "bloomKnee", scene->bloomKnee);
    scene->bloomAmount = clampF(s, "bloomAmount", scene->bloomAmount, 0.0, 2.0);
    for (int i = 0; i < lens::ImageParamCount; ++i) {
        const lens::ImageParamDef &d = lens::imageParams()[i];
        scene->image[i] = clampF(s, d.id, scene->image[i], d.minValue, d.maxValue);
    }
    scene->ssaoPower = clampF(s, "ssaoPower", scene->ssaoPower, 0.1, 8.0);
    scene->ssaoRadius = clampF(s, "ssaoRadius", scene->ssaoRadius, 0.05, 64.0);
    if (s["ssrMarch"].kind() == Kind::String) ssrMarches().valueOf(s["ssrMarch"].asString(), scene->ssrMarch);
    scene->distortionStrength = clampF(s, "distortionStrength", scene->distortionStrength, 0.0, 8.0);
    scene->looks = normalizeLookStack(arrayOr(s, "looks"));
    {
        const int pres = intOr(s, "planarReflectionResolution", scene->planarReflectionResolution);
        scene->planarReflectionResolution = pres <= 0 ? 0 : iris::bound(256, pres, 2048);
    }
    scene->giUpdateBudget = clampI(s, "giUpdateBudget", scene->giUpdateBudget, 0, 512);
    vec3FromValue(s["giPccGrid"], scene->giPccGrid);
    if (s["giProbeHdr"].kind() == Kind::String) probeTriStates().valueOf(s["giProbeHdr"].asString(), scene->giProbeHdr);
    if (s["giProbeShadows"].kind() == Kind::String)
        probeTriStates().valueOf(s["giProbeShadows"].asString(), scene->giProbeShadows);
    scene->giProbeOverlap = clampF(s, "giProbeOverlap", scene->giProbeOverlap, 0.01, 8.0);
    scene->giProbeSnapDeviation = std::max(0.0f, num(s, "giProbeSnapDeviation", scene->giProbeSnapDeviation));
    scene->giProbeSnapSidesMin = std::max(0.0f, num(s, "giProbeSnapSidesMin", scene->giProbeSnapSidesMin));
    scene->giProbeSnapSidesMax = std::max(0.0f, num(s, "giProbeSnapSidesMax", scene->giProbeSnapSidesMax));
    scene->giCascadeInstanceCap = clampI(s, "giCascadeInstanceCap", scene->giCascadeInstanceCap, 0, 1 << 20);
    scene->giCardBudgetTexels = clampI(s, "giCardBudgetTexels", scene->giCardBudgetTexels, 0, 1 << 26);
    scene->giDragMoverChannel = clampI(s, "giDragMoverChannel", scene->giDragMoverChannel, 0, 1);
    // THE PINNED CASCADE TABLE, CLAMPED TO THE RENDERER'S SLOT TABLE AND SAID (the open's `gi.cascades.clamped`)
    if (s["giCascadeSet"].kind() == Kind::Array) {
        scene->giCascadeSet.clear();
        for (const Value &row : s["giCascadeSet"].asArray()) {
            Vec3 c;
            if (!vec3FromValue(row, c)) continue;
            if (int(scene->giCascadeSet.size()) >= jahshaka::engine::kGiTierMaxCascades) { ++report.cascadeRowsDropped; continue; }
            scene->giCascadeSet.push_back(c);
        }
    }
    scene->setWorldGravity(num(s, "gravity", scene->gravity));

    applyStored(scene, decodeWorld(s["world"]));

    // THE TREE IS STRUCTURE: a scene without one is REFUSED, never opened empty (the encoder always writes it)
    const Value *tree = s.find("tree");
    if (!tree) { why = "the scene member holds no tree"; return ScenePtr(); }
    decodeTree(*tree, why, scene->getRootNode());
    if (!why.empty()) return ScenePtr();
    scene->setActiveCamera(stringOr(s, "activeCamera"));
    ScenePlayMode mode = scene->getPlayMode();
    if (playModeFromName(stringOr(s, "playMode"), mode)) scene->setPlayMode(mode);
    return scene;
}

}}  // namespace iris::format
