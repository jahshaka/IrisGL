// FarPool.h - THE FAR CACHE's POOL, pure (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P3): which cells of the lattice
// (FarLattice.h) hold a probe, from the marks the rays left some frames ago, and which probes a frame visits. No engine type. Its row:
// engine.far_pool.
//
// A MARK is the lowest of a point's eight probes at one level, a bit at the index's own place (indexOf), written against the head of
// the frame it was made in. A ray marks every level that holds its point, so a probe's coarser parents are read whenever it is.
// THE POOL FULL: a probe not read inside kKeepFrames leaves first; one in use only for a cell that ranks before it in A FIXED ORDER
// (the coarser level, then the nearer the head), so who stays is the scene's and the head's, never the frame's marks', and a probe in
// use is visited once a round. A cell that finds no place is counted: a coarser level answers for it. A probe whose cell the box left
// behind leaves with it: its entry is another cell's now.
// A VISIT goes to a probe read inside kKeepFrames alone, in FarLattice.h's order; one not read keeps what it holds.
#ifndef JAH_PHOTON_FAR_POOL_H
#define JAH_PHOTON_FAR_POOL_H

#include "photon/far/FarLattice.h"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace jahshaka {
namespace engine {
namespace far {

constexpr uint32_t kPoolProbes = 8192u;
constexpr uint64_t kKeepFrames = 64u;    ///< a probe not read for longer waits for no visit
constexpr uint32_t kFadeVisits = 8u;     ///< a probe's weight rises to 1 over its first visits
constexpr uint32_t kCapVisits = 32u;     ///< its mean's cap (JahPhotonFarFold_cs.glsl)
/// A RESTARTED MEAN's FIRST VISIT sends this many rays a direction and counts as so many visits (jah_photon_far.glsl kFarFirstRays):
/// with one, the second visit moves the mean by half its difference, and a direction half on a light's edge blinks. A probe just
/// made sends one, and its fade-in holds the same step down. Such a visit takes as many of the frame's places.
constexpr uint32_t kFirstRays = 4u;
/// A RESTARTED MEAN STARTS AGAIN SO MANY TIMES, each once every probe in use has been visited since: its first rays met surfaces lit by probes that
/// still held the old light, and a mean that keeps them remembers it for its whole length. Each round leaves a bounce less of it.
constexpr uint32_t kRestarts = 2u;

struct Probe {
    Cell cell;
    int level = -1;          ///< -1: the place is free
    uint32_t visits = 0u;    ///< since its mean started
    uint32_t seen = 0u;      ///< since it was made, to kFadeVisits
    uint32_t draw = 0u;      ///< the next visit's draw
    uint32_t since = 0u;     ///< its visits since the light last changed anywhere, or its mean last started again
    uint32_t again = 0u;     ///< the times its mean has still to start again (kRestarts)
    uint64_t lastRead = 0u, lastVisit = 0u;
};

class Pool {
public:
    explicit Pool(int levels) : mLevels(levels), mProbes(kPoolProbes), mPlaceOf(size_t(levels) * kIndexCells, -1) {
        for (uint32_t p = kPoolProbes; p; --p) mFree.push_back(p - 1u);
    }
    int levels() const { return mLevels; }
    const std::vector<Probe> &probes() const { return mProbes; }
    int placeAt(const Cell &c, int level) const {
        const int p = mPlaceOf[indexOf(c, level)];
        return p >= 0 && same(mProbes[size_t(p)].cell, c) ? p : -1;
    }
    int placeOf(uint32_t entry) const { return mPlaceOf[entry]; }
    uint32_t held() const { return kPoolProbes - uint32_t(mFree.size()); }
    uint32_t unplaced() const { return mUnplaced; }   ///< cells the newest marks asked for that found no place

    /// The head moves: what left a level's box leaves the pool. `cleared` gains the entries that now hold nothing.
    void follow(const Point &head, std::vector<uint32_t> &cleared) {
        mHead = head;
        for (uint32_t p = 0u; p < kPoolProbes; ++p)
            if (mProbes[p].level >= 0 && !inBox(mProbes[p].cell, head, mProbes[p].level)) release(p, cleared);
    }
    /// `bits`: a frame's marks, made about `head`; `frame` the frame they are taken in.
    void take(const uint32_t *bits, const Point &head, uint64_t frame, std::vector<uint32_t> &cleared) {
        std::vector<Wanted> wanted;
        for (int l = mLevels; l-- > 0;) {   // (the coarser first: a child never stands without its parents)
            const int fx = boxFirst(head.x, l), fy = boxFirst(head.y, l), fz = boxFirst(head.z, l);
            const auto cellOn = [](int first, uint32_t at) { return first + ((int(at) - first) % kSide + kSide) % kSide; };
            const uint32_t base = uint32_t(l) * kIndexCells;
            const size_t from = wanted.size();
            for (uint32_t w = base / 32u; w < (base + kIndexCells) / 32u; ++w)
                for (uint32_t left = bits[w]; left; left &= left - 1u) {
                    uint32_t b = 0u;
                    while (!(left >> b & 1u)) ++b;
                    const uint32_t i = w * 32u + b - base;
                    const Cell c = { cellOn(fx, i % kSide), cellOn(fy, i / kSide % kSide), cellOn(fz, i / (kSide * kSide)) };
                    for (int k = 0; k < 8; ++k) want({ c.x + (k & 1), c.y + (k >> 1 & 1), c.z + (k >> 2) }, l, frame, wanted);
                }
            std::sort(wanted.begin() + long(from), wanted.end(), [](const Wanted &a, const Wanted &b) {
                return a.away != b.away ? a.away < b.away : a.entry < b.entry;
            });
        }
        mUnplaced = 0u;
        const uint32_t theirs = leastSince(frame);   // (a probe that arrives holds no sample older than itself: no old light)
        if (wanted.size() > mFree.size()) makeRoom(wanted, frame, cleared);
        for (const Wanted &w : wanted) {
            if (mFree.empty()) { mPlaceOf[w.entry] = -1; ++mUnplaced; continue; }
            const uint32_t p = mFree.back();
            mFree.pop_back();
            mProbes[p] = Probe();
            mProbes[p].cell = w.cell;
            mProbes[p].level = w.level;
            mProbes[p].lastRead = frame;
            mProbes[p].since = theirs;
            mPlaceOf[w.entry] = int(p);
        }
    }
    /// A SCENE CHANGE in the box `lo` to `hi`: a probe one of whose eight cells it meets starts its mean again at its next visit and keeps
    /// its value until then; its weight stands. Its draws start again with it: a probe restarted on every frame of a motion
    /// sends the same rays each time, and what it holds moves with the scene alone.
    void restart(const Point &lo, const Point &hi) {
        for (Probe &q : mProbes) {
            if (q.level < 0) continue;
            const double s = cellSize(q.level), x = probeAt(q.cell.x, q.level), y = probeAt(q.cell.y, q.level), z = probeAt(q.cell.z, q.level);
            if (x + s >= lo.x && x - s <= hi.x && y + s >= lo.y && y - s <= hi.y && z + s >= lo.z && z - s <= hi.z) { q.visits = q.draw = 0u; q.again = kRestarts; }
        }
    }
    void restartAll() { for (Probe &q : mProbes) { q.visits = q.draw = 0u; q.again = kRestarts; } }
    void lightChanged() { for (Probe &q : mProbes) q.since = 0u; }
    /// The fewest visits since then of a probe read inside kKeepFrames (0 with none): what a reader waits for.
    uint32_t leastSince(uint64_t frame) const {
        uint32_t least = ~0u;
        for (const Probe &q : mProbes)
            if (q.level >= 0 && q.lastRead + kKeepFrames >= frame) least = std::min(least, q.since);
        return least == ~0u ? 0u : least;
    }
    /// The rays a direction the probe's next visit sends.
    uint32_t raysOf(uint32_t place) const { return !mProbes[place].visits && mProbes[place].seen ? kFirstRays : 1u; }
    /// The places a frame visits, at most `most` rays a direction among them: `eyes` may be none (then the head's distance orders).
    std::vector<uint32_t> visit(const Point *eyes, int eyeCount, uint32_t most, uint64_t frame) {
        startAgain(frame);
        std::vector<Turn> turns;
        for (uint32_t p = 0u; p < kPoolProbes; ++p) {
            const Probe &q = mProbes[p];
            if (q.level < 0 || q.lastRead + kKeepFrames < frame) continue;
            Turn t;
            t.visited = q.seen != 0u;
            t.age = uint32_t(std::min<uint64_t>(frame - q.lastVisit, 0xFFFFFFu));
            t.distance = eyeCount ? away(q.cell, q.level, eyes[0]) : away(q.cell, q.level, mHead);
            for (int e = 1; e < eyeCount; ++e) t.distance = std::min(t.distance, away(q.cell, q.level, eyes[e]));
            t.place = p;
            turns.push_back(t);
        }
        mInUse = uint32_t(turns.size());
        const size_t n = std::min<size_t>(most, turns.size());
        std::partial_sort(turns.begin(), turns.begin() + long(n), turns.end(), servedBefore);
        std::vector<uint32_t> out;
        for (size_t i = 0, left = most; i < n && raysOf(turns[i].place) <= left; ++i) {
            out.push_back(turns[i].place);
            left -= raysOf(turns[i].place);
        }
        return out;
    }
    /// THE NEXT ROUND of the means that started again (kRestarts): once every probe in use has been visited since.
    void startAgain(uint64_t frame) {
        bool owed = false;
        const auto used = [frame](const Probe &q) { return q.level >= 0 && q.lastRead + kKeepFrames >= frame; };
        for (const Probe &q : mProbes) {
            if (!used(q)) continue;
            if (!q.visits) return;
            owed = owed || q.again;
        }
        if (!owed) return;
        for (Probe &q : mProbes)
            if (used(q) && q.again) { q.visits = q.draw = q.since = 0u; --q.again; }
    }
    /// ...told once its rays were sent.
    void visited(uint32_t place, uint64_t frame) {
        Probe &q = mProbes[place];
        const uint32_t rays = raysOf(place);
        q.visits += rays;
        q.draw += rays;
        q.since += rays;
        q.seen = std::min(q.seen + 1u, kFadeVisits);
        q.lastVisit = frame;
    }
    uint32_t inUse() const { return mInUse; }   ///< the probes read inside kKeepFrames at the last visit
    bool over() const { return mInUse + mUnplaced > kPoolProbes; }   ///< more is wanted than the pool holds

private:
    struct Wanted { Cell cell; int level = 0; uint32_t entry = 0u; double away = 0.0; };
    static bool same(const Cell &a, const Cell &b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
    static double away(const Cell &c, int l, const Point &from) {
        const double x = probeAt(c.x, l) - from.x, y = probeAt(c.y, l) - from.y, z = probeAt(c.z, l) - from.z;
        return std::sqrt(x * x + y * y + z * z);
    }
    void want(const Cell &c, int level, uint64_t frame, std::vector<Wanted> &wanted) {
        if (!inBox(c, mHead, level)) return;   // (the head moved on since the mark)
        const uint32_t entry = indexOf(c, level);
        const int p = mPlaceOf[entry];
        if (p >= 0) mProbes[size_t(p)].lastRead = frame;
        else if (p == -1) {   // (marks beside each other share most of their probes: a cell is wanted once)
            wanted.push_back({ c, level, entry, away(c, level, mHead) });
            mPlaceOf[entry] = -2;
        }
    }
    void release(uint32_t p, std::vector<uint32_t> &cleared) {
        const uint32_t entry = indexOf(mProbes[p].cell, mProbes[p].level);
        mPlaceOf[entry] = -1;
        cleared.push_back(entry);
        mProbes[p] = Probe();
        mFree.push_back(p);
    }
    /// `wanted` in the fixed order, the first of it first. What leaves: the unread, then the last of the order, each for a cell before it.
    void makeRoom(const std::vector<Wanted> &wanted, uint64_t frame, std::vector<uint32_t> &cleared) {
        struct Held { uint32_t place = 0u; bool used = false; int level = 0; double away = 0.0; };
        std::vector<Held> held;
        for (uint32_t p = 0u; p < kPoolProbes; ++p) {
            const Probe &q = mProbes[p];
            if (q.level >= 0) held.push_back({ p, q.lastRead + kKeepFrames >= frame, q.level, away(q.cell, q.level, mHead) });
        }
        std::sort(held.begin(), held.end(), [](const Held &a, const Held &b) {
            if (a.used != b.used) return !a.used;
            if (a.level != b.level) return a.level < b.level;
            return a.away != b.away ? a.away > b.away : a.place < b.place;
        });
        size_t i = mFree.size();
        for (const Held &h : held) {
            if (i >= wanted.size()) return;
            const Wanted &w = wanted[i++];
            if (h.used && !(w.level > h.level || (w.level == h.level && w.away < h.away))) return;
            release(h.place, cleared);
        }
    }

    int mLevels = 0;
    Point mHead;
    std::vector<Probe> mProbes;
    std::vector<int> mPlaceOf;   ///< an entry's place in the pool, -1 none, -2 wanted (inside take)
    std::vector<uint32_t> mFree;
    uint32_t mUnplaced = 0u, mInUse = 0u;
};

}   // namespace far
}   // namespace engine
}   // namespace jahshaka

#endif   // JAH_PHOTON_FAR_POOL_H
