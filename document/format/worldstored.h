#pragma once
// THE WORLD AS STORED (SAVED-SCENE-FORMAT-1 stage 2, CALL 4; call B: here, on worldmodes' exported API, never inside
// worldmodes.cpp): the authored World state of a scene - the picked mode, Photon's switch and tier, the row values a
// file must carry and the pins - from which applyStored rebuilds every row's value and the overrides.
//
// WHAT IS STORED (storedOf): a World-tiered row's value when the mode is Custom, when it is pinned, or when it deviates
// from the picked mode's column; a Photon-tiered row's when Photon is on and it is pinned or deviates from the Photon
// tier's column, and ALWAYS when Photon is off - stored plainly, never a pin (the lead's ruling (B) on the STOP of
// 2026-11-30: readers see those values with Photon off, and setPhoton(off) writes giMode alone); an untiered row's
// (TierSpace::None) always; and EVERY pinned row's value (a pin carries its value). A row that deviates without a pin
// is added to `pinned`: what the user moved survives the next mode pick. The `photon` row is never in `values` (Photon's
// switch and tier are `photonOn` / `photonTier`) and never pinned.
//
// applyStored (on a FRESH scene, the decode's: no pin yet, so setPhoton writes every Photon-tiered row): worldMode set
// directly; each World-tiered row written `value ?: tier[mode]` through Row::set (under Custom a row with no stored
// value keeps the constructor's); setPhoton(on, tier); the stored Photon-tiered and untiered values
// through Row::set; then worldOverrides installed from `pinned` with each pin's stored value. NEVER through setMode (it
// erases the giMode pin) and NEVER through setRowValue (it refuses a legal off-table pin such as a shadow resolution of
// 3000). A `photon` id in `pinned` is IGNORED (5 of the 21 sample archives carried one: the old reader scrubbed it).

#include "document/export.h"
#include "document/scenegraph/worldmodes.h"

#include <string>
#include <utility>
#include <vector>

namespace iris { namespace format {

struct WorldStored {
    worldmodes::Mode mode = worldmodes::Mode::Custom;
    bool photonOn = false;
    worldmodes::PhotonTier photonTier = worldmodes::PhotonTier::Epic;
    std::vector<std::pair<std::string, int>> values;   ///< (row id, value), in the row table's order
    std::vector<std::string> pinned;                   ///< row ids, in the row table's order
};

IRIS_DOCUMENT_API WorldStored storedOf(const iris::ScenePtr &scene);
IRIS_DOCUMENT_API void applyStored(const iris::ScenePtr &scene, const WorldStored &stored);

}}  // namespace iris::format
