// THE PROJECT's VR SETTINGS AS DOCUMENT ROWS (vrworldrows.h says the law; ported from services/vrworld.cpp:40-289).
#include "document/scenegraph/vrworldrows.h"

#include "core/math/scalar.h"
#include "document/scenegraph/scene.h"

#include <cmath>

namespace vrworldrows {

namespace {

Row number(const char *id, const char *key, double lo, double hi, float iris::Scene::*field)
{
    Row r;
    r.id = id;
    r.key = key;
    r.kind = Kind::Number;
    r.minValue = lo;
    r.maxValue = hi;
    r.get = [field](const iris::ScenePtr &s) { return double((*s).*field); };
    r.set = [field](const iris::ScenePtr &s, double v) { (*s).*field = float(v); };
    return r;
}

Row flag(const char *id, const char *key, bool iris::Scene::*field, Kind kind = Kind::Flag)
{
    Row r;
    r.id = id;
    r.key = key;
    r.kind = kind;
    r.get = [field](const iris::ScenePtr &s) { return (*s).*field ? 1.0 : 0.0; };
    r.set = [field](const iris::ScenePtr &s, double v) { (*s).*field = std::lround(v) != 0; };
    return r;
}

std::vector<Row> buildRows()
{
    std::vector<Row> out;
    out.push_back(number("flySpeed", "vrFlySpeed", 0.1, 100.0, &iris::Scene::vrFlySpeed));
    {
        Row r;
        r.id = "fly";
        r.key = "vrFlyMode";
        r.kind = Kind::Enum;
        r.options = {{"aim", int(iris::VrFlyMode::Aim)}, {"gaze", int(iris::VrFlyMode::Gaze)},
                     {"level", int(iris::VrFlyMode::Level)}};
        r.get = [](const iris::ScenePtr &s) { return double(int(s->vrFlyMode)); };
        r.set = [](const iris::ScenePtr &s, double v) { s->vrFlyMode = iris::VrFlyMode(int(std::lround(v))); };
        out.push_back(r);
    }
    {
        Row r;
        r.id = "turn";
        r.key = "vrTurnMode";
        r.kind = Kind::Enum;
        r.options = {{"snap", int(iris::VrTurnMode::Snap)}, {"smooth", int(iris::VrTurnMode::Smooth)}};
        r.get = [](const iris::ScenePtr &s) { return double(int(s->vrTurnMode)); };
        r.set = [](const iris::ScenePtr &s, double v) { s->vrTurnMode = iris::VrTurnMode(int(std::lround(v))); };
        out.push_back(r);
    }
    out.push_back(number("snapTurnDegrees", "vrSnapTurnDegrees", 1.0, 180.0, &iris::Scene::vrSnapTurnDegrees));
    out.push_back(number("smoothTurnDegreesPerSecond", "vrSmoothTurnDegreesPerSecond", 1.0, 720.0,
                         &iris::Scene::vrSmoothTurnDegreesPerSecond));
    {
        Row r = flag("dominant", "vrDominantHand", &iris::Scene::vrDominantRight, Kind::Enum);
        r.options = {{"right", 1}, {"left", 0}};
        out.push_back(r);
    }
    out.push_back(flag("hands", "vrHands", &iris::Scene::vrHands));
    return out;
}

}   // namespace

const std::vector<Row> &rows()
{
    static const std::vector<Row> table = buildRows();
    return table;
}

const Row *row(const std::string &id)
{
    for (const Row &r : rows())
        if (r.id == id) return &r;
    return nullptr;
}

iris::Value fileValue(const Row &r, double value)
{
    if (r.kind == Kind::Flag) return iris::Value(value != 0.0);
    if (r.kind == Kind::Enum) {
        const int v = int(std::lround(value));
        for (const Option &o : r.options)
            if (o.value == v) return iris::Value(o.id);
        return iris::Value(std::to_string(v));
    }
    return iris::Value(value);
}

void write(const iris::ScenePtr &scene, iris::Value::Object &out)
{
    if (!scene) return;
    for (const Row &r : rows()) out.emplace_back(r.key, fileValue(r, r.get(scene)));
}

void read(const iris::ScenePtr &scene, const iris::Value &in)
{
    if (!scene) return;
    for (const Row &r : rows()) {
        const iris::Value *v = in.find(r.key);
        if (!v) continue;
        if (r.kind == Kind::Enum) {
            if (v->kind() != iris::Kind::String) continue;
            for (const Option &o : r.options)
                if (o.id == v->asString()) { r.set(scene, double(o.value)); break; }
            continue;
        }
        if (r.kind == Kind::Flag) {
            if (v->kind() == iris::Kind::Bool) r.set(scene, v->asBool() ? 1.0 : 0.0);
            continue;
        }
        if (v->kind() != iris::Kind::Number && v->kind() != iris::Kind::Int) continue;
        const double d = v->asNumber();
        if (!std::isfinite(d)) continue;
        r.set(scene, iris::bound(r.minValue, d, r.maxValue));
    }
}

}   // namespace vrworldrows
