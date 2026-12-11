// THE WORLD AS STORED (worldstored.h says the rule): storedOf and applyStored, on worldmodes' exported API.
#include "document/format/worldstored.h"

#include "core/value.h"
#include "document/scenegraph/scene.h"

#include <algorithm>

namespace iris { namespace format {

namespace {

bool isPhotonRow(const worldmodes::Row &r) { return r.id == worldmodes::photonRowId(); }

const int *valueOf(const WorldStored &s, const std::string &id)
{
    for (const auto &v : s.values)
        if (v.first == id) return &v.second;
    return nullptr;
}

}   // namespace

WorldStored storedOf(const iris::ScenePtr &scene)
{
    using namespace worldmodes;
    WorldStored out;
    if (!scene) return out;
    out.mode = pickedMode(scene);
    out.photonOn = photonEnabled(scene);
    out.photonTier = photonTier(scene);
    for (const Row &r : rows()) {
        if (isPhotonRow(r)) continue;   // Photon's switch and tier are photonOn / photonTier
        const bool pinned = scene->worldOverrides.find(r.id) != nullptr;
        const int value = resolved(scene, r);
        bool store = pinned, deviates = false;
        switch (r.tierSpace) {
        case TierSpace::World:
            if (out.mode == Mode::Custom) store = true;
            else deviates = value != r.tier[int(out.mode)];
            break;
        case TierSpace::Photon:
            // on: a deviation from the Photon tier's column is the user's (a pin). OFF: the value is stored PLAINLY,
            // never a pin (the lead's ruling (B), 2026-11-30): readers see it with Photon off - world.get / world.photon
            // report `quality` (worldapi.cpp:1241, :3863), the GI panel shows it (worldgipropertywidget.cpp:307),
            // probeGridByRays reads it ungated (worldmodes.cpp:1539) - and setPhoton(off) writes giMode alone
            if (out.photonOn) deviates = value != r.tier[int(out.photonTier)];
            else store = true;
            break;
        case TierSpace::None:
            store = true;
            break;
        }
        if (store || deviates) out.values.emplace_back(r.id, value);
        if (pinned || deviates) out.pinned.push_back(r.id);
    }
    return out;
}

void applyStored(const iris::ScenePtr &scene, const WorldStored &stored)
{
    using namespace worldmodes;
    if (!scene) return;
    scene->worldMode = int(stored.mode);
    for (const Row &r : rows()) {
        if (r.tierSpace != TierSpace::World || isPhotonRow(r) || !r.set) continue;
        if (const int *v = valueOf(stored, r.id)) r.set(scene, *v);
        else if (stored.mode != Mode::Custom) r.set(scene, r.tier[int(stored.mode)]);
    }
    setPhoton(scene, stored.photonOn, stored.photonTier);
    for (const Row &r : rows()) {
        if (r.tierSpace == TierSpace::World || !r.set) continue;
        if (const int *v = valueOf(stored, r.id)) r.set(scene, *v);
    }
    for (const std::string &id : stored.pinned) {
        if (id == photonRowId() || !row(id)) continue;   // the photon row is never pinned; an unknown id is ignored
        const int *v = valueOf(stored, id);
        if (v) (void)scene->worldOverrides.set(id, iris::Value(*v));   // an Object: set cannot refuse
    }
}

}}  // namespace iris::format
