// engine.far_pool - THE FAR CACHE's POOL (engine/src/photon/far/FarPool.h, compiled as it is). Exact laws:
//   marks   - a point's mark at every level that holds it (jah_photon_far.glsl photonFarMark's own arithmetic, here in double) gives it
//             the eight probes about it at each, and makes no other: 400 points about 6 heads, the marks taken with the head moved on.
//   follow  - a head that walks 300 m leaves no probe outside a box, and each entry that lost its probe is cleared once.
//   full    - more cells than places: every place is held, what found none is counted, and no cell without a place ranks before a probe
//             that has one (the coarser level, then the nearer the head). The same marks again move nothing; marks that take a random
//             half of those cells each frame (a ray's are random) leave every probe in use its visit a round, which is half as long while more
//             is wanted than the pool holds (over()); what is unread past
//             kKeepFrames leaves first.
//   visits  - never-visited probes first, the nearest to an eye before the others; then every probe in use is visited once in each
//             roundOf frames; one unread past kKeepFrames is not visited, and holds its place.
// Red once: the marks read against the newest head in place of their own; the probe read longest ago leaving first (full's three).
#include "photon/far/FarPool.h"

#include <array>
#include <cstdio>
#include <random>
#include <set>

using namespace jahshaka::engine::far;

static int gFailures = 0;
#define CHECK(cond, ...)                                                                                                 \
    do {                                                                                                              \
        std::printf((cond) ? "  ok   " : "  FAIL ");                                                                     \
        std::printf(__VA_ARGS__);                                                                                        \
        std::printf("\n");                                                                                               \
        if (!(cond)) ++gFailures;                                                                                        \
    } while (0)

namespace {
using Bits = std::vector<uint32_t>;
void mark(Bits &bits, const Point &p, const Point &head)
{
    for (int l = 0; l < kLevels; ++l)
        if (levelShare(p, head, l) > 0.0) {
            const uint32_t i = indexOf(cellOf(p, l), l);
            bits[i / 32u] |= 1u << (i % 32u);
        }
}
Bits none() { return Bits(size_t(kLevels) * kIndexCells / 32u, 0u); }
bool answered(const Pool &pool, const Point &p, const Point &head)
{
    for (int l = 0; l < kLevels; ++l) {
        if (!(levelShare(p, head, l) > 0.0)) continue;
        const Cell c = cellOf(p, l);
        for (int k = 0; k < 8; ++k)
            if (pool.placeAt({ c.x + (k & 1), c.y + (k >> 1 & 1), c.z + (k >> 2) }, l) < 0) return false;
    }
    return true;
}
}   // namespace

int main()
{
    std::mt19937 rng(7u);
    const auto within = [&](double a, double b) { return std::uniform_real_distribution<double>(a, b)(rng); };

    // marks
    unsigned missing = 0u, points = 0u, unasked = 0u;
    for (int h = 0; h < 6; ++h) {
        Pool pool(kLevels);
        const Point then = { within(-90, 90), within(-9, 9), within(-90, 90) }, now = { then.x + 6.0, then.y, then.z - 5.0 };
        std::vector<Point> asked;
        Bits bits = none();
        for (int i = 0; i < 400; ++i) {
            const double r = i % 4 ? 6.0 : 60.0;
            asked.push_back({ then.x + within(-r, r), then.y + within(-3, 3), then.z + within(-r, r) });
            mark(bits, asked.back(), then);
        }
        std::vector<uint32_t> cleared;
        pool.follow(now, cleared);
        pool.take(bits.data(), then, 10u, cleared);
        std::set<std::array<int, 4>> wanted;
        for (const Point &p : asked)
            for (int l = 0; l < kLevels; ++l)
                for (int k = 0; k < 8 && levelShare(p, then, l) > 0.0; ++k) {
                    const Cell c = cellOf(p, l);
                    wanted.insert({ l, c.x + (k & 1), c.y + (k >> 1 & 1), c.z + (k >> 2) });
                }
        for (const Probe &p : pool.probes()) unasked += p.level < 0 || wanted.count({ p.level, p.cell.x, p.cell.y, p.cell.z }) ? 0u : 1u;
        for (const Point &p : asked) {
            bool inside = true;   // (a point at a level's reach may have lost a probe to the head's move)
            for (int l = 0; l < kLevels; ++l) inside = inside && (levelShare(p, then, l) == 0.0 || levelShare(p, now, l) > 0.0);
            if (!inside) continue;
            ++points;
            missing += answered(pool, p, then) ? 0u : 1u;
        }
    }
    CHECK(points > 1500u && missing == 0u && unasked == 0u, "marks: %u of %u points without their eight probes at a level that holds them, %u probes no point asked for", missing, points, unasked);

    // a scene change in a box: the probes one of whose cells it meets start again, keep their weight, and no other does
    {
        Pool pool(kLevels);
        const Point head;
        Bits bits = none();
        for (int i = 0; i < 300; ++i) mark(bits, { within(-15, 15), within(-3, 3), within(-15, 15) }, head);
        std::vector<uint32_t> cleared;
        pool.follow(head, cleared);
        pool.take(bits.data(), head, 1u, cleared);
        for (uint32_t p = 0u; p < kPoolProbes; ++p)
            for (int v = 0; v < 9 && pool.probes()[p].level >= 0; ++v) pool.visited(p, 2u);
        const uint32_t whole = pool.leastSince(2u);
        const Point lo = { 1.0, 0.0, -2.0 }, hi = { 2.5, 1.0, -1.0 };
        pool.restart(lo, hi);
        unsigned wrong = 0u, met = 0u, held = 0u;
        for (const Probe &q : pool.probes()) {
            if (q.level < 0) continue;
            const double s = cellSize(q.level);
            const auto on = [&](int c, double a, double b) { return probeAt(c, q.level) + s >= a && probeAt(c, q.level) - s <= b; };
            const bool meets = on(q.cell.x, lo.x, hi.x) && on(q.cell.y, lo.y, hi.y) && on(q.cell.z, lo.z, hi.z);
            met += meets;
            ++held;
            wrong += (q.visits == 0u) != meets || (q.draw == 0u) != meets || q.seen != kFadeVisits;
        }
        // a restarted probe's first visit is kFirstRays rays a direction and counts as so many; a frame never sends more than its places
        unsigned sent = 0u, over = 0u, restarted = 0u;
        for (uint64_t f = 3u; f < 3u + held; ++f) {
            unsigned frame = 0u;
            pool.take(bits.data(), head, f, cleared);
            for (uint32_t p : pool.visit(nullptr, 0, 10u, f)) {
                const bool first = pool.probes()[p].visits == 0u;
                const uint32_t rays = pool.raysOf(p), was = pool.probes()[p].since;
                restarted += first;
                wrong += rays != (first ? kFirstRays : 1u);
                pool.visited(p, f);
                wrong += pool.probes()[p].since != was + rays;
                frame += rays;
            }
            sent = std::max(sent, frame);
            over += frame > 10u;
        }
        // (its mean starts again twice more, each once every probe in use has been visited: no probe keeps a ray that met the old light)
        CHECK(restarted == (1u + kRestarts) * met && !over && sent == 10u, "restart: %u first visits of %u probes met, %u each, at most %u rays a direction a frame of 10", restarted, met,
              1u + kRestarts, sent);
        unsigned old = 0u, early = 0u;
        for (const Probe &q : pool.probes()) old += q.level >= 0 && q.again ? 1u : 0u;
        pool.restartAll();
        for (uint32_t round = 0u, f2 = 0u; round < 1u + kRestarts; ++round) {   // a round ends only when the last probe has been visited since
            unsigned fresh = 0u;
            for (const Probe &q : pool.probes()) fresh += q.level >= 0 && !q.visits ? 1u : 0u;
            early += round == 0u && fresh != held ? 1u : 0u;
            while (fresh) {
                const uint64_t f = 4u + held + f2++;
                pool.take(bits.data(), head, f, cleared);
                for (uint32_t p : pool.visit(nullptr, 0, 400u, f)) { const uint32_t was = pool.probes()[p].visits; pool.visited(p, f); fresh -= was ? 0u : 1u; }
            }
            unsigned left = 0u;
            for (const Probe &q : pool.probes()) left += q.level >= 0 && q.again != kRestarts - round ? 1u : 0u;
            early += left;
            pool.take(bits.data(), head, 4u + held + f2, cleared);
            if (round < kRestarts) pool.startAgain(4u + held + f2);
        }
        CHECK(!old && !early, "restart: %u probes still owed a start, %u that started again before every probe was visited", old, early);
        pool.lightChanged();
        CHECK(met && met < held && !wrong && whole == 9u && pool.leastSince(2u) == 0u, "restart: %u of %u probes met, %u wrong; the least visits %u, after a change %u", met, held,
              wrong, whole, pool.leastSince(2u));
    }

    // follow
    {
        Pool pool(kLevels);
        std::multiset<uint32_t> gone;
        std::set<uint32_t> had;
        unsigned outside = 0u, wrong = 0u;
        for (int step = 0; step <= 100; ++step) {
            const Point head = { 3.0 * step - 150.0, 1.6, 0.5 * step };
            std::vector<uint32_t> cleared;
            pool.follow(head, cleared);
            for (uint32_t e : cleared) wrong += had.erase(e) == 1u ? 0u : 1u;
            Bits bits = none();
            for (int i = 0; i < 40; ++i) mark(bits, { head.x + within(-20, 20), 0.0, head.z + within(-20, 20) }, head);
            cleared.clear();
            pool.take(bits.data(), head, uint64_t(step + 1), cleared);
            for (uint32_t e : cleared) wrong += had.erase(e) == 1u ? 0u : 1u;
            for (const Probe &p : pool.probes())
                if (p.level >= 0) {
                    had.insert(indexOf(p.cell, p.level));
                    outside += inBox(p.cell, head, p.level) ? 0u : 1u;
                }
            wrong += had.size() == pool.held() ? 0u : 1u;
        }
        CHECK(outside == 0u && wrong == 0u, "follow: over 300 m %u probes outside their box, %u entries not cleared once", outside, wrong);
    }

    // full
    {
        Pool pool(kLevels);
        std::vector<uint32_t> cleared;
        const Point head = { 0.0, 0.0, 0.0 };
        pool.follow(head, cleared);
        const auto slab = [&](double y) {
            Bits bits = none();
            for (int x = -18; x < 18; ++x)
                for (int z = -18; z < 18; ++z) mark(bits, { x + 0.5, y, z + 0.5 }, head);
            return bits;
        };
        const Bits low = slab(-6.5), high = slab(6.5), both = [&] { Bits b = slab(-6.5), c = slab(0.5), d = slab(6.5), f = slab(12.5); for (size_t i = 0; i < b.size(); ++i) b[i] |= c[i] | d[i] | f[i]; return b; }();
        pool.take(low.data(), head, 1u, cleared);
        const uint32_t first = pool.held();
        pool.take(high.data(), head, 2u, cleared);
        const uint32_t two = pool.held();
        CHECK(first > 2500u && two > first && two <= kPoolProbes && pool.unplaced() == 0u && cleared.empty(), "full: %u and %u probes, none left", first, two);
        pool.take(both.data(), head, 3u, cleared);
        // (a cell: a level and its distance from the head; the worst that stands against the best that does not)
        using Rank = std::pair<int, double>;   // (the smaller first: the level turned over, the distance)
        const auto rankOf = [&](const Cell &c, int l) {
            const double x = probeAt(c.x, l), y = probeAt(c.y, l), z = probeAt(c.z, l);
            return Rank(-l, std::sqrt(x * x + y * y + z * z));
        };
        Rank worst(-99, 0.0), best(99, 0.0);
        for (const Probe &p : pool.probes()) if (p.level >= 0) worst = std::max(worst, rankOf(p.cell, p.level));
        for (int l = 0; l < kLevels; ++l)
            for (int x = -18; x < 18; ++x)
                for (int z = -18; z < 18; ++z)
                    for (const double y : { -6.5, 0.5, 6.5, 12.5 }) {
                        const Point p = { x + 0.5, y, z + 0.5 };
                        if (!(levelShare(p, head, l) > 0.0)) continue;
                        const Cell c = cellOf(p, l);
                        for (int k = 0; k < 8; ++k) {
                            const Cell q = { c.x + (k & 1), c.y + (k >> 1 & 1), c.z + (k >> 2) };
                            if (pool.placeAt(q, l) < 0) best = std::min(best, rankOf(q, l));
                        }
                    }
        CHECK(pool.held() == kPoolProbes && pool.unplaced() > 0u && !(best < worst), "full: every place held, %u cells with none, the first of them level %d at %.2f m, the last that stands level %d at %.2f m",
              pool.unplaced(), -best.first, best.second, -worst.first, worst.second);
        // the same marks, then a random half of them a frame: who stands, and how long a probe in use waits
        cleared.clear();
        for (uint64_t f = 4u; f < 12u; ++f) pool.take(both.data(), head, f, cleared);
        CHECK(cleared.empty(), "full: the same marks again, %zu entries cleared", cleared.size());
        const uint32_t aFrame = visitsAFrame(0, true), round = roundOf(kPoolProbes, aFrame);
        uint64_t longest = 0u, f = 12u;
        unsigned fits = 0u;   // (frames the pool said it holds all that is wanted)
        for (; f < 12u + 6u * round; ++f) {
            Bits half = both;
            for (uint32_t &w : half) w &= rng();
            pool.take(half.data(), head, f, cleared);
            for (uint32_t p : pool.visit(&head, 1, aFrame, f)) pool.visited(p, f);
            fits += pool.over() ? 0u : 1u;
            if (f < 12u + 2u * round) continue;   // (the first round serves those never visited)
            for (const Probe &p : pool.probes())
                if (p.level >= 0 && p.lastRead + kKeepFrames >= f) longest = std::max(longest, f - p.lastVisit);
        }
        CHECK(longest <= round && !fits && round == 16u, "full: under a random half of the marks a frame, no probe in use waited over a round: %u frames (%u)", unsigned(longest), round);
        f += kKeepFrames;
        pool.take(low.data(), head, f, cleared);
        unsigned lost = 0u;
        for (const Probe &p : pool.probes()) lost += p.level >= 0 && p.lastRead == f ? 0u : 1u;
        pool.visit(&head, 1, aFrame, f);
        CHECK(!pool.over() && pool.unplaced() == 0u && lost == kPoolProbes - first, "full: unread past %u frames, they leave for the low slab's %u probes", unsigned(kKeepFrames), first);
    }

    // visits
    {
        Pool pool(kLevels);
        std::vector<uint32_t> cleared;
        const Point head = { 0.0, 1.6, 0.0 }, eyes[2] = { { -0.03, 1.6, 0.0 }, { 0.03, 1.6, 0.0 } };
        pool.follow(head, cleared);
        Bits bits = none();
        for (int i = 0; i < 300; ++i) mark(bits, { within(-8, 8), within(0, 3), within(-8, 8) }, head);
        double last = 0.0;
        bool nearest = true;
        uint32_t done = 0u;
        uint64_t frame = 1u;
        const auto step = [&](bool read) {
            if (read) pool.take(bits.data(), head, frame, cleared);
            const std::vector<uint32_t> v = pool.visit(eyes, 2, 256u, frame);
            for (uint32_t p : v) {
                const Probe &q = pool.probes()[p];
                double d = 1e30;
                for (const Point &e : eyes)
                    d = std::min(d, std::hypot(std::hypot(probeAt(q.cell.x, q.level) - e.x, probeAt(q.cell.y, q.level) - e.y), probeAt(q.cell.z, q.level) - e.z));
                if (!q.seen) { nearest = nearest && d >= last - 1e-9; last = d; ++done; }
                pool.visited(p, frame);
            }
            ++frame;
            return v.size();
        };
        const uint32_t held = (step(true), pool.held()), round = roundOf(held, 256u);
        while (frame <= round) step(true);
        CHECK(nearest && done == held && round > 1u, "visits: the first round takes all %u probes in %u frames, the nearest first", held, round);
        uint64_t longest = 0u;
        for (int k = 0; k < 40; ++k) {
            step(true);
            for (const Probe &p : pool.probes()) if (p.level >= 0) longest = std::max(longest, frame - 1u - p.lastVisit);
        }
        CHECK(longest <= round, "visits: no probe waited over a round, %u frames (%u)", unsigned(longest), round);
        for (uint64_t k = 0; k < kKeepFrames; ++k) step(false);
        const size_t late = step(false);
        CHECK(late == 0u && pool.held() == held, "visits: unread for %u frames, %zu visited, %u held", unsigned(kKeepFrames), late, pool.held());
    }
    std::printf(gFailures ? "engine.far_pool: FAILED (%d)\n" : "engine.far_pool: PASSED\n", gFailures);
    return gFailures ? 1 : 0;
}
