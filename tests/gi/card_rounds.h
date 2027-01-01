// card_rounds.h - THE CARDS' VISITS AS ROUNDS, counted: what a row that reads the cards' stored bounce (photon.module) waits for.
// A texel's mean takes a visit's sample with weight 1 / min( visits, cap ), at least 1 / cap (photon/cards/CardSchedule.h
// kCapVisits). So whatever it held before - the visits made while cards were still being admitted held too little light - it is
// short of its fixed point after v rounds by at most the share
//     e( v ) = ( 1 - ( 1 - a ) / cap ) ^ v,
// a the room's slowest bounce ratio: the mean's own recursion with every sample read from the round before (a card served
// earlier in a round is only newer). A round is a frame that visits every resident card once.
#pragma once

#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/PhotonStatus.h"
#include "jahshaka/engine/Published.h"
#include "photon/cards/CardSchedule.h"

#include <algorithm>
#include <cmath>

namespace cardrounds {

/// The rounds after which e( v ) is under `share`; `left` gets e( v ).
inline unsigned roundsFor(double a, double share, double &left)
{
    unsigned v = 0u;
    for (left = 1.0; left > share; ++v) left *= 1.0 - (1.0 - a) / double(jahshaka::engine::cards::kCapVisits);
    return v;
}

/// THE STORE's OWN VARIANCE of a mean at the cap: each visit rounds it to one of its two nearest half floats, `step` apart, at
/// random (a variance of at most step^2 / 4), and a mean of weight w keeps 1 / ( 2 w - w^2 ) of them. No sample shows it, so
/// the published error does not hold it.
inline double storeVariance(double step)
{
    const double w = 1.0 / double(jahshaka::engine::cards::kCapVisits);
    return step * step / 4.0 / (2.0 * w - w * w);
}

struct Rounds {
    unsigned made = 0u, resident = 0u;   ///< whole rounds in a row; the cards of each
    int frames = 0;
};
/// Runs frames until `want` whole rounds in a row, the residents, their captures and their relights unmoved (any other frame
/// starts the count again), at most `bound` frames. `frame` runs one.
template <class Frame>
Rounds run(jahshaka::engine::Scene *s, unsigned want, int bound, const Frame &frame)
{
    Rounds r;
    unsigned long long made = 0ull, relights = ~0ull, admitted = ~0ull, evicted = ~0ull;
    for (; r.frames < bound && r.made < want; ++r.frames) {
        frame();
        const jahshaka::engine::CardCacheStatus c = s->published().gi.cards;
        const bool whole = c.cardsResident && c.cardsResident == r.resident && c.relights == relights && c.admitted == admitted &&
                           c.evicted == evicted && c.bounceVisits - made == c.cardsResident;
        r.made = whole ? r.made + 1u : 0u;
        made = c.bounceVisits;
        relights = c.relights;
        admitted = c.admitted;
        evicted = c.evicted;
        r.resident = c.cardsResident;
    }
    return r;
}

}   // namespace cardrounds
