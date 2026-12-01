// THE CARD'S OWN LIGHT LIST (GT1-LAMPS; OPEN_REDS 1.15, the lead's ruling (a) 2026-12-01).
//
// A relit card sums the lights of ITS OWN list, a function of the card alone: of the frame's lights (the scene's one
// list selected against the box of the frame's relit cards, in THE ORDER - SceneLightList.h - with no budget) the ones
// that reach the card's own box, ranked by their SHARE at the card (shareAt), the kCardLights largest kept - a tie to
// the LOWER index in THE ORDER - and summed in THE ORDER. The batch's list it replaces (the first 64 of THE ORDER that
// reached ANY card relit that frame) made a card's lamps depend on which cards shared its batch: relit in another batch
// a card gained or lost lamps, reported a move, relisted its readers, and the scale world's rounds never ended
// (REDS-C4, spikes/reds-c4/REPORT.md 1.15: 184 of 248 lights dropped; the rest law's "a function of the surface").
// The card's LAMP TABLE (the lamps whose visibility is a bit, kCardLampTable) is its list's point and spot lamps of the
// largest shares, kept in THE ORDER. The frame's light records hold every light some card's list names, once (its
// SLOT); a card's list is its slots, kListEnd-terminated, read by the relight and the lamps' trace
// (jah_card_sunvis.glsl kJahCardLights). Pure: no Ogre (gi.card_light_list drives it).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace jahshaka {
namespace engine {
namespace cardlights {

/// The most lights one card's relight sums (jah_card_sunvis.glsl kJahCardLights): the loop's bound per texel. 256 (the
/// lead's ruling, 2026-12-01): the scale world's densest card is reached by 133-145 lamps, and a lamp dropped from it
/// is a different picture; a card's list ends at its own count, so a texel loops only over the lights reaching its card.
/// A card reached by more keeps the largest shares; the rest are COUNTED (Card::dropped, published as the cards'
/// lightsDropped; scale.gi_rest holds it at 0 on the dense world).
constexpr unsigned kCardLights = 256u;
/// A card's list ends at its first kListEnd (a frame's slots stay below it: kMaxFrameSlots).
constexpr std::uint16_t kListEnd = 0xFFFFu;
/// The most slots one frame holds (a slot is a 16-bit index, kListEnd excluded).
constexpr unsigned kMaxFrameSlots = 0xFFFFu;

enum class Kind : std::uint8_t { Directional, PointSpot, Area };

/// A light as the pick reads it: its kind, its world position (unused for a directional light), its peak channel
/// (diffuse x power scale) and an area light's rectangle area.
struct Light {
    Kind kind = Kind::PointSpot;
    float pos[3] = { 0.0f, 0.0f, 0.0f };
    float peak = 0.0f;
    float area = 0.0f;
};

/// A card as the pick reads it: its centre and its outward axis.
struct CardAt {
    float centre[3] = { 0.0f, 0.0f, 0.0f };
    float axis[3] = { 0.0f, 0.0f, 1.0f };
};

/// THE SHARE of light `l` at card `c`: what the list ranks by. A directional light +inf (it reaches everything: THE
/// ORDER's own rule, before every ranged light); a point or spot lamp its peak channel through its falloff and the
/// cosine at the card's centre, peak x max(0, cos) / d^2 (the lamp table's rule since PHOTON-7 5-3); an area light the
/// same times its rectangle's area (a Lambertian emitter's on-axis intensity, radiance x area). Never NaN: 0 then.
inline float shareAt(const Light &l, const CardAt &c) {
    if (l.kind == Kind::Directional) return std::numeric_limits<float>::infinity();
    const float t[3] = { l.pos[0] - c.centre[0], l.pos[1] - c.centre[1], l.pos[2] - c.centre[2] };
    const float d = std::max(std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]), 1e-3f);
    const float cosine = std::max(0.0f, (c.axis[0] * t[0] + c.axis[1] * t[1] + c.axis[2] * t[2]) / d);
    float s = l.peak * cosine / std::max(d * d, 1e-6f);
    if (l.kind == Kind::Area) s *= l.area;
    return s > 0.0f ? s : 0.0f;
}

/// ONE CARD's pick.
struct Card {
    std::vector<unsigned> list;    ///< the kept lights (their indices in THE ORDER), ascending: the sum's order
    std::vector<unsigned> table;   ///< the lamp table: the kept point and spot lamps of the largest shares, ascending
    unsigned reach = 0u;           ///< the lights that reach the card
    unsigned dropped = 0u;         ///< of those, the ones past kCardLights (not summed)
    unsigned pointSpot = 0u;       ///< the kept point and spot lamps (a lamp ray each a texel)
    unsigned area = 0u;            ///< the kept area lights
    double tableOverShare = 0.0;   ///< the kept point and spot lamps' share past the table, over all of theirs
};

/// The pick from `cands` = (share, index in THE ORDER) of every light that reaches the card: the kCardLights largest
/// shares, a tie to the lower index; the table the first `tableSize` point and spot lamps of them by the same rank.
inline void pickCard(std::vector<std::pair<float, unsigned>> cands, const std::vector<Light> &lights, unsigned tableSize,
                     Card &out) {
    const auto rank = [](const std::pair<float, unsigned> &a, const std::pair<float, unsigned> &b) {
        return a.first != b.first ? a.first > b.first : a.second < b.second;
    };
    std::sort(cands.begin(), cands.end(), rank);
    out = Card();
    out.reach = unsigned(cands.size());
    if (cands.size() > kCardLights) {
        out.dropped = unsigned(cands.size()) - kCardLights;
        cands.resize(kCardLights);
    }
    double total = 0.0, over = 0.0;
    for (const std::pair<float, unsigned> &e : cands) {
        out.list.push_back(e.second);
        const Kind k = lights[e.second].kind;
        if (k == Kind::Area) ++out.area;
        if (k != Kind::PointSpot) continue;
        ++out.pointSpot;
        total += double(e.first);
        if (out.table.size() < tableSize) out.table.push_back(e.second);
        else over += double(e.first);
    }
    if (total > 0.0) out.tableOverShare = over / total;
    std::sort(out.list.begin(), out.list.end());
    std::sort(out.table.begin(), out.table.end());
}

/// THE FRAME's records and lists.
struct Frame {
    std::vector<unsigned> slotLight;      ///< each slot's light (its index in THE ORDER), in first-use order
    std::vector<std::uint16_t> lists;     ///< card i's slots at [i * kCardLights, + kCardLights), kListEnd-terminated
};

/// Every card's pick over the frame's `lights` (THE ORDER), and the frame they share: `reaches(card, light)` is the
/// range and cone cull of the light against the card's own box (SceneLightList::reaches). A light no slot can hold
/// (past kMaxFrameSlots, a scene of 65,535 lights reaching one frame's cards) is dropped from the card, counted.
template <class Reaches>
void buildFrame(const std::vector<Light> &lights, const std::vector<CardAt> &cards, Reaches reaches, unsigned tableSize,
                std::vector<Card> &picks, Frame &frame) {
    picks.assign(cards.size(), Card());
    frame.slotLight.clear();
    frame.lists.assign(cards.size() * kCardLights, kListEnd);
    std::vector<int> slotOf(lights.size(), -1);
    std::vector<std::pair<float, unsigned>> cands;
    for (size_t i = 0; i < cards.size(); ++i) {
        cands.clear();
        for (unsigned li = 0; li < unsigned(lights.size()); ++li)
            if (reaches(i, li)) cands.emplace_back(shareAt(lights[li], cards[i]), li);
        Card &c = picks[i];
        pickCard(cands, lights, tableSize, c);
        unsigned k = 0u;
        for (unsigned li : c.list) {
            if (slotOf[li] < 0) {
                if (frame.slotLight.size() >= kMaxFrameSlots) { ++c.dropped; continue; }
                slotOf[li] = int(frame.slotLight.size());
                frame.slotLight.push_back(li);
            }
            frame.lists[i * kCardLights + k++] = std::uint16_t(slotOf[li]);
        }
    }
}

}   // namespace cardlights
}   // namespace engine
}   // namespace jahshaka
