// CardSchedule.h - THE CARDS' ONE SCHEDULE, pure (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P2): which cards are
// worked on in a frame, what each costs, and how many frames a lamp's step then takes to show. No engine type, no state: the
// caller hands the cards and the eyes in and carries out the answer. Its row: engine.card_priority.
//
// THE ORDER: a card never lit; then a card whose direct light a scene change made stale; then a card due a bounce visit. The
// direct classes go by the greatest age / distance to the nearest eye, the visits by age alone (every card in its turn, so that
// no card waits longer than a round: packedRound); a tie goes to the lower card index. The visits run after the direct work and take what it leaves, never less than THE FLOOR, 1 / kVisitFloor of the budget: a light that never holds still
// spreads its direct work over more frames and does not stop the bounce.
//
// THE BUDGET is trace calls a frame, known before the dispatch. The frame stops at the first card that does not fit, so a large
// card is never passed over for ever; the first direct card always passes (one card may cost more than the budget: the frame is
// then that card and the floor). No room is carried from frame to frame; A DEBT is: the open fraction is charged at its cost in
// free space, and what the GPU counted past a frame's charge is taken from the direct work of the frames after its count lands
// (kCountLag), until it is paid. While a debt outlasts a frame's direct share no direct work is served and so none is added:
// what is owed is never more than the last kCountLag frames' excess, whatever the texels.
#ifndef JAH_PHOTON_CARD_SCHEDULE_H
#define JAH_PHOTON_CARD_SCHEDULE_H

#include "photon/far/FarLattice.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace jahshaka {
namespace engine {
namespace cards {

constexpr unsigned kBounceRays = 2u;       ///< a texel's rays a visit
constexpr unsigned kCallsARay = 2u;        ///< a ray's trace calls as charged: the near query, and the far one or a continued ray
/// ...and the shadow rays of a hit, to the area lights its lobe sees (jah_photon_hit.glsl photonAreaLobe): the two strongest and one
/// drawn among the others.
constexpr unsigned kAreaRaysAHit = far::kAreaRaysAHit;
/// ...so all a ray's calls at most: each of its two may be a hit.
inline unsigned callsARay(uint32_t areaLights) { return kCallsARay * (1u + std::min(areaLights, kAreaRaysAHit)); }
/// THE OPEN FRACTION's trace calls a texel (rq_card_movers.comp), as charged: in free space 4 sub-points, each a buried test (one
/// trace) and an inside test that ends on its first half-line (one).
constexpr unsigned kOpenCalls = 4u * 2u;
/// ...and past the charge at most: 8 sub-points of 3 traces where none of the 4 is open.
constexpr unsigned kOpenExcess = 8u * 3u - kOpenCalls;
/// A GPU count's ring, in dispatches (both jobs' rings are held to it), and the frames until the schedule has read a frame's.
constexpr unsigned kCountRing = 3u, kCountLag = kCountRing + 1u;
constexpr unsigned kCapVisits = 32u;       ///< the cap of a texel's running mean, in visits
/// THE SAMPLES A MEAN IS WORTH after `visits` of weight 1 / min( k, cap ): 1 / (the sum of its samples' squared weights) =
/// `visits` up to the cap, then rising to 2 cap - 1. Its standard error is spread / sqrt( heldVisits - 1 ), the spread measured
/// about the mean itself. The fold's twin: jah_photon_cards.glsl photonCardHeld.
inline double heldVisits(double visits) {
    const double cap = double(kCapVisits), rest = 1.0 / (2.0 * cap - 1.0);
    if (visits <= cap) return visits;
    return 1.0 / (rest + (1.0 / cap - rest) * std::pow(1.0 - 1.0 / cap, 2.0 * (visits - cap)));
}
/// THE DRAW: which rays a visit sends (rq_photon_cards.comp: its place in the run of kCapVisits, the run's own shift). It goes on
/// past the mean's cap and starts again after a period of whole runs; a count that stopped would send one visit's rays for ever.
/// (A float holds it exactly.)
constexpr unsigned kDrawPeriod = kCapVisits << 15u;
inline unsigned nextDraw(unsigned draw) { return (draw + 1u) % kDrawPeriod; }
/// THE DISTANCE's FLOOR, metres. An eye inside a card's box is at distance 0, whose priority would be endless: that card would
/// take every frame. Nearer than an arm's length a card fills the view whatever its distance, so there age alone orders.
constexpr float kNearestEye = 1.0f;

/// THE VISITS' FLOOR, one part in this many of the frame's calls (ruled). At the smallest tier's budget it holds a whole page's visit
/// in a scene with no area light; where a visit costs more, the floor is that visit (visitFloor).
constexpr unsigned kVisitFloor = 8u;

/// What a card waits for, in the order it is served.
enum class Work : uint8_t { NeverLit = 0, Direct = 1, Bounce = 2 };

struct Card {
    uint32_t index = 0u;       ///< the card's record: the tie's order
    uint32_t texels = 0u;
    uint32_t lamps = 0u;       ///< its lights of one ray a texel: point, spot, the traced sun
    uint32_t areaLights = 0u;  ///< direct work: those that reach the card; a visit: the scene's
    uint32_t age = 0u;         ///< frames since this work was last done, or since it fell due
    float distance = 0.0f;     ///< distanceToEyes
    Work work = Work::Bounce;
};

/// The distance from a card's box to the nearest of the eyes (each three floats).
inline float distanceToEyes(const float boxMin[3], const float boxMax[3], const float (*eyes)[3], unsigned eyeCount) {
    float best = INFINITY;
    for (unsigned e = 0; e < eyeCount; ++e) {
        float d2 = 0.0f;
        for (unsigned k = 0; k < 3u; ++k) {
            const float d = std::max({ boxMin[k] - eyes[e][k], 0.0f, eyes[e][k] - boxMax[k] });
            d2 += d * d;
        }
        best = std::min(best, std::sqrt(d2));
    }
    return best;
}

/// A direct relight's trace calls: a ray a texel to each lamp, the tier's strata squared to each area light; `open`: the
/// texels' open fraction traced with it (a capture; a still caster moved by the card).
inline uint64_t directCharge(uint64_t texels, uint32_t lamps, uint32_t areaLights, uint32_t areaStrata, bool open = false) {
    return texels * (uint64_t(lamps) + uint64_t(areaStrata) * areaStrata * areaLights + (open ? kOpenCalls : 0u));
}
/// A bounce visit's; `areaLights` the scene's.
inline uint64_t bounceCharge(uint64_t texels, uint32_t areaLights) { return texels * kBounceRays * callsARay(areaLights); }

/// ...and past the charge at most: a continued ray that asks the far copies, and an uncarded hit's shadow ray (FarLattice.h
/// callsARay). What the GPU counts of it is owed as the open fraction's is.
inline uint64_t bounceExcess(uint64_t texels, uint32_t areaLights) {
    return texels * kBounceRays * (far::callsARay(areaLights) - callsARay(areaLights));
}

inline uint64_t chargeOf(const Card &c, uint32_t areaStrata) {
    return c.work == Work::Bounce ? bounceCharge(c.texels, c.areaLights) : directCharge(c.texels, c.lamps, c.areaLights, areaStrata);
}

/// What a frame keeps for its visits, `largestVisit` the charge of the largest card's (0: none owed or coming): never less than that
/// one, or beside endless direct work the card would wait for ever.
inline uint64_t visitFloor(uint64_t budget, uint64_t largestVisit) {
    return largestVisit ? std::min(budget, std::max(budget / kVisitFloor, largestVisit)) : 0u;
}
/// The direct work's share of a frame.
inline uint64_t directBudget(uint64_t budget, uint64_t largestVisit) { return budget - visitFloor(budget, largestVisit); }
/// What the frame may reach with its visits, `spent` charged already: `left` of the budget (what no debt took), or one large direct
/// card and the floor.
inline uint64_t visitBudget(uint64_t left, uint64_t spent, uint64_t budget, uint64_t largestVisit) {
    return std::max(left, spent + visitFloor(budget, largestVisit));
}

/// THE PACKED ROUND: the frames in which the floor alone visits each of `cards` once. Every frame takes at least the whole visits
/// of the largest card that fit the floor, the oldest first, so no card waits this long. 0: the budget holds none.
inline unsigned packedRound(uint64_t cards, uint64_t largestTexels, uint64_t budget, uint32_t areaLights) {
    const uint64_t visit = std::max<uint64_t>(bounceCharge(largestTexels, areaLights), 1u);
    const uint64_t each = visitFloor(budget, visit) / visit;
    return each ? unsigned((cards + each - 1u) / each) : 0u;
}

/// CAN `caster`'s SHADOW OF A LAMP REACH A CARD (boxes, min and max; `source` a point's or an area light's)? Every ray of the
/// lamp to the card ends in ( 1 - t ) source + t card, 0 <= t <= 1: at each t that is a box, so the caster is met exactly where
/// six inequalities linear in t hold together.
inline bool mayShadow(const float sourceMin[3], const float sourceMax[3], const float casterMin[3], const float casterMax[3],
                      const float cardMin[3], const float cardMax[3]) {
    double from = 0.0, to = 1.0;
    const auto clip = [&](double at0, double at1) {   // at0 + t ( at1 - at0 ) >= 0
        const double slope = at1 - at0;
        if (slope > 0.0) from = std::max(from, -at0 / slope);
        else if (slope < 0.0) to = std::min(to, -at0 / slope);
        else if (at0 < 0.0) to = -1.0;
    };
    for (unsigned k = 0; k < 3u; ++k) {
        clip(double(casterMax[k]) - sourceMin[k], double(casterMax[k]) - cardMin[k]);
        clip(double(sourceMax[k]) - casterMin[k], double(cardMax[k]) - casterMin[k]);
    }
    return from <= to;
}

inline double priorityOf(const Card &c) {
    return c.work == Work::Bounce ? double(c.age) : double(c.age) / double(std::max(c.distance, kNearestEye));
}

/// `a` is served before `b`.
inline bool servedBefore(const Card &a, const Card &b) {
    if (a.work != b.work) return a.work < b.work;
    const double pa = priorityOf(a), pb = priorityOf(b);
    if (pa != pb) return pa > pb;
    return a.index < b.index;
}

struct Frame {
    std::vector<Card> served;   ///< in the order served
    uint64_t charge = 0u;       ///< their trace calls: at most the budget, or one card's
};

/// `spent`: the calls the frame has charged already (its direct work, when the visits are chosen after it).
inline Frame schedule(std::vector<Card> cards, uint64_t budget, uint32_t areaStrata, uint64_t spent = 0u) {
    std::sort(cards.begin(), cards.end(), servedBefore);
    Frame f;
    for (const Card &c : cards) {
        const uint64_t charge = chargeOf(c, areaStrata);
        if ((spent || !f.served.empty()) && spent + f.charge + charge > budget) break;
        f.charge += charge;
        f.served.push_back(c);
    }
    return f;
}

/// THE STALE SHARE: a visit replaces 1 / cap of a mean already at its cap (a card the change did not meet keeps its count, so its
/// weight is the least there is) by a sample of which the share `reflectance` (the light a bounce returns) is itself stale, so
/// after n visits since the last change ( 1 - ( 1 - reflectance ) / cap )^n of the bounce is old light. The least n that leaves
/// at most `share` (1 / 255: under one code whatever the bounce's size on the display); 0: not within `most` visits.
inline unsigned settledVisits(double reflectance, double share = 1.0 / 255.0, unsigned most = 65536u) {
    double stale = 1.0;
    for (unsigned n = 1u; n <= most; ++n) {
        stale *= 1.0 - (1.0 - reflectance) / double(kCapVisits);
        if (stale <= share) return n;
    }
    return 0u;
}

/// THE FOLLOW: the share of a lamp's step shown on each of the `frames` frames after it (the first is k = 1), in a room of mean
/// reflectance `reflectance`. The direct light rises as its budget serves it; the texels are visited in turn, a group for each
/// whole floor of calls the frame leaves (all kVisitFloor of them once the direct light is up), a visit's sample reflectance x
/// (direct + the mean bounce), its mean restarted at the step and capped at kCapVisits; the screen reads direct + bounce through
/// its own mean at its cap of `screenCap` frames, not restarted. Empty: no such room.
inline std::vector<double> followShares(double reflectance, uint64_t directWork, uint64_t bounceWork, uint64_t budget,
                                        unsigned screenCap, unsigned frames) {
    std::vector<double> shares;
    const uint64_t least = budget / kVisitFloor;
    if (!least || !screenCap || !(reflectance >= 0.0) || !(reflectance < 1.0)) return shares;
    const uint64_t round = std::max<uint64_t>((bounceWork + least - 1u) / least, 1u);   // the groups
    uint64_t left = directWork;
    std::vector<double> mean(size_t(round), 0.0);
    std::vector<unsigned> visits(size_t(round), 0u);
    const double whole = 1.0 / (1.0 - reflectance);   // direct + every bounce of it
    double sum = 0.0, shown = 0.0;
    size_t turn = 0u;
    for (unsigned k = 1u; k <= frames; ++k) {
        const uint64_t spent = std::min(left, directBudget(budget, true));
        left -= spent;
        const double direct = directWork ? 1.0 - double(left) / double(directWork) : 1.0;
        const double sample = reflectance * (direct + sum / double(round));   // (the frame's visits read the light before them)
        for (uint64_t g = std::min((budget - spent) / least, round); g; --g) {
            visits[turn] = std::min(visits[turn] + 1u, kCapVisits);
            const double was = mean[turn];
            mean[turn] += (sample - was) / double(visits[turn]);
            sum += mean[turn] - was;
            turn = (turn + 1u) % size_t(round);
        }
        shown += (direct + sum / double(round) - shown) / double(screenCap);
        shares.push_back(shown / whole);
    }
    return shares;
}
/// THE FOLLOW K: the frames until 90 % of it shows (0: not within `most`).
inline unsigned followFrames(double reflectance, uint64_t directWork, uint64_t bounceWork, uint64_t budget,
                             unsigned screenCap, unsigned most = 4096u) {
    const std::vector<double> shares = followShares(reflectance, directWork, bounceWork, budget, screenCap, most);
    const auto at = std::find_if(shares.begin(), shares.end(), [](double s) { return s >= 0.9; });
    return at == shares.end() ? 0u : unsigned(at - shares.begin()) + 1u;
}

}}}   // namespace jahshaka::engine::cards

#endif   // JAH_PHOTON_CARD_SCHEDULE_H
