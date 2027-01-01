// engine.far_lattice (PHOTON-REBUILD P3) - THE FAR CACHE's LATTICE: engine/src/photon/far/FarLattice.h compiled into the row.
// THE LAWS:
//   (1) A CELL IS THE WORLD POINT's: a probe's place, the cells a point reads and their entries are the same wherever the head
//       stands; a point lies between its cell's probe and the next.
//   (2) THE INDEX: a box's 48^3 cells take 48^3 entries, one each, wherever the box is; a step of the box changes the cell of the
//       entries of one slab alone.
//   (3) THE OFFSET: no probe of any level within 0.17 m of a whole metre. At the 1 and 2 m levels every probe has one distance
//       (0.414, 0.172); every level's pattern repeats each cell, so a period of cells is all of them.
//   (4) THE REACH: a point a level gives weight to has its eight probes in that level's box.
//   (5) THE BLEND: inside the outermost level's plateau the weights sum to 1; as the head moves by d, a weight moves by at most
//       d / ( kBlend x the finest cell ): the levels' blends lie apart (21-23, 42-46, 84-92, 168-184 m), so one share moves at a
//       time and by its own slope - no step. The bar's 1e-9: the difference of two doubles over d.
//   (6) THE CHARGE: W = 4, and with area lights the longer of the two chains; a frame's rays x W; the near ray 192 m, Low 96 m,
//       never past the far plane.
//   (7) THE ORDER: strict; never visited first, by nearness, then by age; with the pool full and new probes coming in by fewer
//       than a frame's visits, no probe waits past the round.
// RED ONCE (spikes/photon-rewrite/red-once/engine.far_lattice.txt): the entry counted from the box, so from the head - law 1 fails.
#include "photon/far/FarLattice.h"

#include <cstdio>
#include <set>
#include <vector>

using namespace jahshaka::engine::far;

static int failures = 0;
static void law(const char *name, double value, double bar)
{
    const bool ok = value <= bar;
    std::printf("LAW far_lattice.%s %.4g <= %.4g%s\n", name, value, bar, ok ? "" : "  FAILED");
    failures += ok ? 0 : 1;
}
static uint32_t rng = 7u;
static double draw(double lo, double hi)
{
    rng = rng * 1664525u + 1013904223u;
    return lo + (hi - lo) * double(rng >> 8u) / 16777216.0;
}
static Point near(const Point &p, double r) { return { p.x + draw(-r, r), p.y + draw(-r, r), p.z + draw(-r, r) }; }

int main()
{
    std::printf("== engine.far_lattice\n");
    // (1) a map from entry to cell filled under one head, read under another: the cells both boxes hold agree
    double moved = 0.0, outside = 0.0;
    for (int n = 0; n < 20000; ++n) {
        const int level = n % kLevels;
        const Point p = near({}, 300.0);
        const Cell c = cellOf(p, level);
        const double lo = probeAt(c.x, level), hi = probeAt(c.x + 1, level);
        outside += p.x < lo - 1e-9 || p.x >= hi + 1e-9 ? 1.0 : 0.0;
        const Point h0 = near(p, 5.0), h1 = near(p, 5.0);
        // the probe that answers p's lower corner in each box, found by its entry alone
        const auto found = [&](const Point &h) {
            const uint32_t want = indexOf(c, level) % kIndexCells;
            const int f = boxFirst(h.x, level);
            for (int i = f; i < f + kSide; ++i)
                if (indexOf({ i, c.y, c.z }, level) % kIndexCells == want) return probeAt(i, level);
            return 1e30;
        };
        moved = std::max({ moved, std::fabs(found(h0) - lo), std::fabs(found(h1) - lo) });
    }
    law("cell_is_the_worlds", moved, 0.0);
    law("point_between_its_probes", outside, 0.0);

    // (2) the index
    double shared = 0.0, changed = 0.0;
    for (int level = 0; level < kLevels; ++level) {
        const Point h = near({}, 100.0);
        std::vector<int> cellX(kIndexCells, 1 << 30);
        std::set<uint32_t> seen;
        const int fx = boxFirst(h.x, level), fy = boxFirst(h.y, level), fz = boxFirst(h.z, level);
        for (int z = 0; z < kSide; ++z)
            for (int y = 0; y < kSide; ++y)
                for (int x = 0; x < kSide; ++x) {
                    const Cell c{ fx + x, fy + y, fz + z };
                    const uint32_t i = indexOf(c, level);
                    shared += i / kIndexCells == uint32_t(level) && inBox(c, h, level) && seen.insert(i).second ? 0.0 : 1.0;
                    cellX[i % kIndexCells] = c.x;
                }
        // one cell on along x: the entries whose cell is another
        int slab = 0;
        for (int z = 0; z < kSide; ++z)
            for (int y = 0; y < kSide; ++y)
                for (int x = 1; x <= kSide; ++x)
                    slab += cellX[indexOf({ fx + x, fy + y, fz + z }, level) % kIndexCells] != fx + x;
        changed = std::max(changed, std::fabs(double(slab - kSide * kSide)));
    }
    law("an_entry_a_cell", shared, 0.0);
    law("a_step_moves_one_slab", changed, 0.0);

    // (3) the offset
    double nearest = 1e30;
    for (int level = 0; level < kLevels; ++level)
        for (int c = -200; c <= 200; ++c) {
            const double at = probeAt(c, level);
            nearest = std::min(nearest, std::fabs(at - std::round(at)));
        }
    std::printf("  the nearest probe to a whole metre: %.4f m\n", nearest);
    law("no_probe_on_a_whole_metre", 0.17 - nearest, 0.0);

    // (4) the reach, (5) the blend
    double missing = 0.0, sum = 0.0, slope = 0.0, past = 0.0;
    for (int n = 0; n < 200000; ++n) {
        const Point h = near({}, 50.0), p = near(h, n % 2 ? 30.0 : 200.0);
        const double d = 0.01;
        const Point g{ h.x + d, h.y, h.z };
        double all = 0.0;
        for (int level = 0; level < kLevels; ++level) {
            const double w = levelWeight(p, h, level);
            all += w;
            const Cell c = cellOf(p, level);
            if (w > 0.0 && (!inBox(c, h, level) || !inBox({ c.x + 1, c.y + 1, c.z + 1 }, h, level))) ++missing;
            slope = std::max(slope, std::fabs(levelWeight(p, g, level) - w) / (d / kBlend));
        }
        const double share = levelShare(p, h, kLevels - 1);
        if (share == 1.0) sum = std::max(sum, std::fabs(all - 1.0));
        if (std::max({ std::fabs(p.x - h.x), std::fabs(p.y - h.y), std::fabs(p.z - h.z) }) >= kReach * cellSize(kLevels - 1))
            past = std::max(past, all);
    }
    law("a_read_level_holds_its_eight", missing, 0.0);
    law("weights_sum_to_one", sum, 4.0 * 2.3e-16);
    law("nothing_past_the_outermost", past, 0.0);
    law("no_step_as_the_head_moves", slope, 1.0 + 1e-9);

    // (6) the charge
    double wrong = 0.0;
    wrong += callsARay(0) != 4u || callsARay(1) != 5u || callsARay(2) != 6u || callsARay(3) != 8u || callsARay(9) != 8u;
    wrong += chargeOf(256u, 0u) != 65536u || chargeOf(128u, 0u) != 32768u || chargeOf(64u, 0u) != 16384u;
    wrong += nearRay(kLevels, 1000.0) != 192.0 || nearRay(kLevelsLow, 1000.0) != 96.0 || nearRay(kLevels, 50.0) != 50.0;
    for (int below = 0; below < 3; ++below)
        wrong += visitsAFrame(below, false) != 256u >> below || visitsAFrame(below, true) != 512u >> below;
    law("charge_and_near_ray", wrong, 0.0);

    // (7) the order
    constexpr uint32_t kPool = 1000u, kAFrame = 64u, kNew = 8u;
    std::vector<Turn> t(kPool);
    for (uint32_t i = 0; i < kPool; ++i) { t[i].place = i; t[i].distance = double(i % 97u); }
    double unordered = 0.0;
    std::vector<Turn> s = t;
    std::sort(s.begin(), s.end(), servedBefore);
    for (size_t i = 1; i < s.size(); ++i) unordered += servedBefore(s[i - 1], s[i]) && !servedBefore(s[i], s[i - 1]) &&
                                                       s[i - 1].distance <= s[i].distance ? 0.0 : 1.0;
    Turn old; old.visited = true; old.age = 1000000u;
    Turn fresh; fresh.distance = 1e9; fresh.place = 5u;
    unordered += servedBefore(fresh, old) ? 0.0 : 1.0;
    law("order_is_strict", unordered, 0.0);
    // every frame kNew probes are new again (the lowest places in turn), and never-visited ones go first: the others have
    // kAFrame - kNew visits a frame, and the round is theirs
    uint32_t longest = 0u, next = 0u;
    for (int frame = 0; frame < 400; ++frame) {
        for (uint32_t k = 0; k < kNew; ++k, next = (next + 1u) % kPool) t[next].visited = false;
        s = t;
        std::sort(s.begin(), s.end(), servedBefore);
        for (Turn &q : t) ++q.age;
        for (uint32_t k = 0; k < kAFrame; ++k) { t[s[k].place].visited = true; t[s[k].place].age = 0u; }
        if (frame > int(roundOf(kPool, kAFrame - kNew)))
            for (const Turn &q : t) longest = std::max(longest, q.visited ? q.age : 0u);
    }
    law("none_waits_past_the_round", double(longest), double(roundOf(kPool, kAFrame - kNew)));
    std::printf("engine.far_lattice: %s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
