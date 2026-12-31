// engine.card_priority - THE CARDS' ONE SCHEDULE (engine/src/photon/cards/CardSchedule.h, compiled as it is). Exact laws:
//   order   - the classes first (never lit, stale direct, bounce); in a direct class age / distance to the nearest eye, the
//             visits by age alone; ties by index, whatever order the cards came in.
//   eyes    - the nearest of BOTH eyes; 0 inside the box, and inside the floor age alone orders.
//   unit    - every distance past the floor scaled by one factor, every age by another: the same order.
//   charge  - texels x (lamps + strata^2 x area lights) (64 / 36 / 16 rays at 8 / 6 / 4 strata); a visit texels x 2 x 2, and as much
//             again for each of the scene's area lights up to three (a hit's shadow rays).
//   budget  - every frame's charge is at most T, or one card's; nothing is banked: the frame after an idle one gets no more.
//   waits   - the direct work is served before a visit; a frame that serves it all gives the visits what is left.
//   floor   - 1 / 8 of T is kept for the visits while one is owed: beside direct work without end, 24 cards of T / 24 a visit are all
//             visited in 8 frames; and a direct card over T leaves the floor whole. A visit dearer than T / 8 is still made, in budget.
//   shadow  - mayShadow is the segments' own answer: against 27 x 27 segments source to card through 4000 random triples of boxes,
//             every caster met is told, and one told is met once the caster grows by the segments' spacing.
//   turn    - the visits' round: 60 cards of mixed sizes beside direct work without end, the largest a third of the floor: no card
//             ever waits packedRound frames, three visits a frame at the least.
//   draw    - the draw past the mean's cap, over a period and a half: every run of 32 visits holds 32 draws in a row of one run, no
//             two runs in turn are the same, and a float holds each.
//   spent   - what the frame has charged already counts against T, and then no card passes over it.
//   served  - no card starves. While card i waits past R x F frames (R the largest distance over the smallest, F the frames the
//             whole set's work needs at T less its largest card), a card j served before it has age_j >= age_i d_j / d_i >= F, so
//             each is served at most once in the next F frames, which hold the whole set: i is served within (R + 1) x F.
//   follow  - K at photon-room's work (reflectance 0.2153, 1.70 M texels, one lamp): 24 / 26 / 30 frames at rounds of 6 / 12 /
//             24 with the direct light in one frame, the spec's table.
//   settled - a visit of a mean at its cap leaves 1 - (1 - r) / 32 of the stale share: the least n that leaves 1 / 255 is the
//             logarithms' ratio, 228 at r 0.23 and 352 at 0.5.
//   held    - the samples a mean is worth: its weights 1 / min(k, 32) squared and added up, 32 at the cap and 63 far past it.
// Red once (the lead repo's spikes/photon-rewrite/red-once/engine.card_priority*.txt): the age left out of priorityOf; the visits
// ordered by age / distance; the floor, the shadow; the draw stopped at 2^20; a mean worth 32 samples past the cap.
#include "photon/cards/CardSchedule.h"

#include <cstdio>

using namespace jahshaka::engine::cards;

static int gFailures = 0;
#define CHECK(cond, ...) do { const bool ok_ = (cond); std::printf(ok_ ? "ok:   " : "FAIL: "); std::printf(__VA_ARGS__); \
    std::printf("\n"); if (!ok_) ++gFailures; } while (0)

static Card card(uint32_t index, Work work, uint32_t age, float distance, uint32_t texels = 100u) {
    Card c;
    c.index = index;
    c.work = work;
    c.age = age;
    c.distance = distance;
    c.texels = texels;
    c.lamps = 1u;
    return c;
}

static std::vector<uint32_t> order(std::vector<Card> cards) {
    std::sort(cards.begin(), cards.end(), servedBefore);
    std::vector<uint32_t> out;
    for (const Card &c : cards) out.push_back(c.index);
    return out;
}

int main() {
    // order (the visits by age: 9, then 3 and 5, 7, 1, though 7 is the nearest; the stale by age / distance: 8 at 1 / 10, 6 at 2 / 50)
    std::vector<Card> set = { card(7, Work::Bounce, 10, 1), card(5, Work::Bounce, 20, 4), card(3, Work::Bounce, 20, 4),
                              card(9, Work::Bounce, 30, 5), card(1, Work::Bounce, 4, 4), card(8, Work::Direct, 1, 10),
                              card(6, Work::Direct, 2, 50), card(4, Work::NeverLit, 0, 90), card(2, Work::NeverLit, 1, 90) };
    const std::vector<uint32_t> want = { 2, 4, 8, 6, 9, 3, 5, 7, 1 };
    bool same = order(set) == want;
    for (size_t k = 1; k < set.size(); ++k) {
        std::rotate(set.begin(), set.begin() + 1, set.end());
        same = same && order(set) == want;
    }
    CHECK(same, "order: classes, then age / distance (the visits: age), ties by index, from every rotation of the list");

    // eyes
    const float lo[3] = { 0, 0, 0 }, hi[3] = { 1, 1, 1 }, eyes[2][3] = { { -9, 0.5f, 0.5f }, { 4, 0.5f, 5 } };
    const float inside[1][3] = { { 0.5f, 0.5f, 0.5f } };
    CHECK(distanceToEyes(lo, hi, eyes, 1u) == 9.0f && distanceToEyes(lo, hi, eyes, 2u) == 5.0f &&
              distanceToEyes(lo, hi, inside, 1u) == 0.0f, "eyes: 9 m from the first eye alone, 5 m from the nearer of two, 0 inside");
    CHECK(order({ card(1, Work::Direct, 3, 0.0f), card(2, Work::Direct, 4, 0.9f) }) == std::vector<uint32_t>({ 2, 1 }),
          "eyes: inside the floor the older card is first, not the nearer");

    // unit
    std::vector<Card> scaled = set;
    for (Card &c : scaled) { c.distance *= 128.0f; c.age *= 3u; }
    CHECK(order(scaled) == want, "unit: distances x 128 and ages x 3 give the same order");

    // charge
    CHECK(directCharge(1000, 3, 2, 8) == 131000u && directCharge(1000, 3, 2, 6) == 75000u && directCharge(1000, 3, 2, 4) == 35000u &&
              bounceCharge(1000, 0) == 4000u, "charge: 1000 texels, 3 lamps, 2 area lights: 131000 / 75000 / 35000; a visit 4000");
    CHECK(bounceCharge(1000, 1) == 8000u && bounceCharge(1000, 2) == 12000u && bounceCharge(1000, 3) == 16000u && bounceCharge(1000, 9) == 16000u &&
              callsARay(0) == kCallsARay, "charge: a visit beside 1 / 2 / 3 / 9 area lights: 8000 / 12000 / 16000 / 16000");
    CHECK(directCharge(1000, 3, 0, 8, true) == 11000u && kOpenCalls + kOpenExcess == 24u, "charge: the open fraction's 8 calls with it: 11000; 24 at the dearest");

    // budget
    const uint64_t T = 1000u;
    const Frame many = schedule({ card(1, Work::Bounce, 9, 2), card(2, Work::Bounce, 8, 2), card(3, Work::Bounce, 7, 2) }, T, 8);
    CHECK(many.served.size() == 2u && many.charge == 800u, "budget: two visits of 400 fit 1000, the third does not");
    const Frame big = schedule({ card(1, Work::Bounce, 9, 2, 5000), card(2, Work::Bounce, 8, 2) }, T, 8);
    CHECK(big.served.size() == 1u && big.charge == 20000u, "budget: a card over the budget goes alone");
    const Frame stop = schedule({ card(1, Work::Bounce, 9, 2), card(2, Work::Bounce, 8, 2, 5000), card(3, Work::Bounce, 7, 2) }, T, 8);
    CHECK(stop.served.size() == 1u, "budget: the frame stops at the card that does not fit");
    CHECK(schedule({}, T, 8).charge == 0u && schedule({ card(1, Work::Bounce, 900, 2), card(2, Work::Bounce, 900, 2),
          card(3, Work::Bounce, 900, 2) }, T, 8).charge == 800u, "budget: an idle frame banks nothing");

    // waits
    const Frame left = schedule({ card(1, Work::Bounce, 99, 1), card(2, Work::Direct, 2, 50, 600), card(3, Work::Direct, 1, 50, 600) }, T, 8);
    CHECK(left.served.size() == 1u && left.served[0].index == 2u, "waits: no visit is served before direct work");
    const Frame lit = schedule({ card(1, Work::Bounce, 99, 1), card(2, Work::Direct, 1, 50) }, T, 8);
    CHECK(lit.served.size() == 2u && lit.served[0].index == 2u && lit.charge == 500u, "waits: the direct work served whole, a visit follows");

    // floor
    std::vector<Card> starved;
    for (uint32_t i = 0; i < 24u; ++i) starved.push_back(card(i, Work::Bounce, 0, 1.0f, 100u));
    const uint64_t wide = 24u * bounceCharge(100u, 0u);   // T: 9600, its floor 1200, three visits of 400
    bool bounded = true;
    for (unsigned frame = 0; frame < 8u; ++frame) {
        std::vector<Card> lamps;
        for (uint32_t i = 0; i < 40u; ++i) lamps.push_back(card(100u + i, Work::Direct, 1, 1.0f, 350u));
        const uint64_t spent = schedule(lamps, directBudget(wide, 400u), 8).charge;
        for (Card &c : starved) ++c.age;
        const Frame f = schedule(starved, visitBudget(wide, spent, wide, 400u), 8, spent);
        bounded = bounded && spent == 8400u && spent + f.charge <= wide;
        for (const Card &c : f.served) starved[c.index].age = 0u;
    }
    CHECK(bounded && std::all_of(starved.begin(), starved.end(), [](const Card &c) { return c.age < 8u; }),
          "floor: beside endless direct work every card is visited within 8 frames, every frame in budget");
    CHECK(directBudget(wide, 0u) == wide && visitBudget(wide, 5u * wide, wide, 400u) == 5u * wide + wide / 8u,
          "floor: none kept with no visit owed; whole beside a direct card over the budget");
    {
        Card dear = card(1, Work::Bounce, 9, 1.0f, 300u);
        dear.areaLights = 3u;
        const uint64_t visit = chargeOf(dear, 8), left = directBudget(wide, visit);
        const Frame f = schedule({ dear }, visitBudget(wide, left, wide, visit), 8, left);
        CHECK(visit == 4800u && visit > wide / kVisitFloor && f.served.size() == 1u && left + f.charge == wide && packedRound(7u, 300u, wide, 3u) == 7u,
              "floor: a visit of 4800 beside endless direct work of a budget of 9600 is made, the frame in budget");
    }

    // turn
    std::vector<Card> turns;
    for (uint32_t i = 0; i < 60u; ++i) turns.push_back(card(i, Work::Bounce, 0, 1.0f + float((i * 7u) % 60u) * 0.25f, i % 3u ? 100u : 25u));
    const unsigned round = packedRound(turns.size(), 100u, wide, 0u);
    uint32_t waited = 0u;
    for (unsigned frame = 0; frame < 2000u; ++frame) {
        for (Card &c : turns) ++c.age;
        for (const Card &c : schedule(turns, visitBudget(wide, 8400u, wide, 400u), 8, 8400u).served) turns[c.index].age = 0u;
        for (const Card &c : turns) waited = std::max(waited, c.age);
    }
    CHECK(round == 20u && waited < round, "turn: the longest wait for a visit %u frames, under the packed round's %u", waited, round);

    // shadow
    unsigned seed = 1u, met = 0u, missed = 0u, loose = 0u;
    const auto next = [&seed]() { seed = seed * 1664525u + 1013904223u; return float(seed >> 8u) / 16777216.0f; };
    for (unsigned n = 0; n < 4000u; ++n) {
        float b[3][2][3];   // source, caster, card: its min and max
        float widest = 0.0f;
        for (unsigned i = 0; i < 3u; ++i)
            for (unsigned k = 0; k < 3u; ++k) {
                b[i][0][k] = 8.0f * next();
                b[i][1][k] = b[i][0][k] + (i == 0u && n % 2u ? 0.0f : 2.0f * next());
                if (i != 1u) widest = std::max(widest, b[i][1][k] - b[i][0][k]);
            }
        const auto segments = [&](float grow) {
            for (unsigned p = 0; p < 27u * 27u; ++p) {
                double from = 0.0, to = 1.0;
                for (unsigned k = 0, q = p; k < 3u; ++k) {   // the segment's slab test
                    const double s = b[0][0][k] + 0.5 * (q % 3u) * (b[0][1][k] - b[0][0][k]);
                    q /= 3u;
                    const double e = b[2][0][k] + 0.5 * (q % 3u) * (b[2][1][k] - b[2][0][k]);
                    q /= 3u;
                    const double lo = b[1][0][k] - grow - s, hi = b[1][1][k] + grow - s, d = e - s;
                    if (d == 0.0) { if (lo > 0.0 || hi < 0.0) to = -1.0; continue; }
                    from = std::max(from, std::min(lo / d, hi / d));
                    to = std::min(to, std::max(lo / d, hi / d));
                }
                if (from <= to) return true;
            }
            return false;
        };
        const bool told = mayShadow(b[0][0], b[0][1], b[1][0], b[1][1], b[2][0], b[2][1]);
        const bool hit = segments(0.0f);
        met += hit;
        missed += hit && !told;
        loose += told && !segments(0.25f * widest + 1e-4f);
    }
    CHECK(met > 200u && !missed && !loose, "shadow: %u of 4000 casters met, %u of them not told, %u told that no segment nears", met, missed, loose);

    // spent
    CHECK(schedule({ card(1, Work::Bounce, 9, 2) }, T, 8, 600u).served.size() == 1u &&
              schedule({ card(1, Work::Bounce, 9, 2) }, T, 8, 601u).served.empty(), "spent: a visit of 400 fits beside 600, not beside 601");

    // served
    std::vector<Card> room;
    uint64_t work = 0u, largest = 0u;
    for (uint32_t i = 0; i < 60u; ++i) {
        room.push_back(card(i, Work::Direct, 0, 1.0f + float((i * 7u) % 60u) * 0.25f, 4u * (40u + (i * 13u) % 90u)));
        work += chargeOf(room.back(), 8u);
        largest = std::max(largest, chargeOf(room.back(), 8u));
    }
    const uint64_t budget = 2000u, F = (work + budget - largest - 1u) / (budget - largest);
    const double R = 15.75, bound = (R + 1.0) * double(F);
    uint32_t longest = 0u;
    bool within = true;
    for (unsigned frame = 0; frame < 20000u; ++frame) {
        for (Card &c : room) longest = std::max(longest, ++c.age);
        const Frame f = schedule(room, budget, 8);
        within = within && (f.charge <= budget || f.served.size() == 1u);
        for (const Card &c : f.served) room[c.index].age = 0u;
    }
    CHECK(within && double(longest) <= bound, "served: the longest wait %u frames, at most %.0f; every frame in budget", longest, bound);

    // follow
    const uint64_t texels = 1700000u;
    unsigned k[3];
    for (unsigned i = 0; i < 3u; ++i) k[i] = followFrames(0.2153, 1u, bounceCharge(texels, 0u), bounceCharge(texels, 0u) / (6u << i) + 1u, 10u);
    CHECK(k[0] == 24u && k[1] == 26u && k[2] == 30u, "follow: %u / %u / %u frames at rounds of 6 / 12 / 24 (24 / 26 / 30)", k[0], k[1], k[2]);

    // draw
    bool runs = true;
    unsigned draw = 0u, last = ~0u;
    for (unsigned r = 0u; r < 3u * (kDrawPeriod / kCapVisits) / 2u; ++r) {
        const unsigned run = draw / kCapVisits;
        runs = runs && run != last;
        for (unsigned v = 0u; v < kCapVisits; ++v, draw = nextDraw(draw)) runs = runs && draw == run * kCapVisits + v && unsigned(float(draw)) == draw;
        last = run;
    }
    CHECK(runs, "draw: every run of %u visits a whole one, never the last one again, through %u draws", kCapVisits, 3u * kDrawPeriod / 2u);

    // settled
    bool closed = true;
    unsigned n[2] = {};
    const double rs[2] = { 0.23, 0.5 };
    for (unsigned i = 0; i < 2u; ++i) {
        const double r = rs[i];
        n[i] = settledVisits(r);
        closed = closed && n[i] == unsigned(std::ceil(std::log(1.0 / 255.0) / std::log1p(-(1.0 - r) / double(kCapVisits))));
    }
    CHECK(closed && n[0] == 228u && n[1] == 352u, "settled: %u and %u visits at reflectance 0.23 and 0.5 (228 and 352), the closed form's", n[0], n[1]);

    // held: the weights themselves, squared and added up, against the closed form
    double squares = 0.0, worst = 0.0;
    for (unsigned v = 1u; v <= 2048u; ++v) {
        const double w = 1.0 / double(std::min(v, kCapVisits));
        squares = squares * (1.0 - w) * (1.0 - w) + w * w;
        worst = std::max(worst, std::fabs(heldVisits(double(v)) * squares - 1.0));
    }
    CHECK(worst < 1e-9 && std::fabs(heldVisits(2048.0) - 63.0) < 1e-6,
          "held: a mean is worth 1 / (its weights squared) samples through 2048 visits, off by at most %.1e; at the end %.3f (63)", worst, heldVisits(2048.0));

    std::printf(gFailures ? "engine.card_priority: FAILED (%d)\n" : "engine.card_priority: PASSED\n", gFailures);
    return gFailures ? 1 : 0;
}
