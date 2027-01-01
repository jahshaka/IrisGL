// FarLattice.h - THE FAR CACHE's LATTICE, pure (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P3): where its probes
// stand, which of them a point reads, where each is kept, what a frame's rays cost and in what order the probes are traced. No
// engine type, no state. Its row: engine.far_lattice.
//
// THE LATTICE: kLevels levels of kSide^3 cells, a cell twice the finer level's. A probe stands at ( its world cell + kOffset )
// cells: a function of the world alone, so the lattice follows the head and no probe moves. THE OFFSET is an irrational share of
// a cell, the same everywhere: no probe of any level stands within 0.17 m of a whole metre, where rooms have their walls (a
// probe on a wall sees a room or its outside by rounding).
//
// THE BOX a level holds is the kSide cells about the head. A probe's entry in the index is its cell modulo kSide: as the box
// moves on, a cell that enters takes the entry of the one that left, and no other entry changes.
//
// THE LEVELS' BLEND is a function of the point's distance from THE HEAD, never of the box: the box moves by whole cells, and an
// edge drawn on it would step. A point within kReach cells of the head has its eight probes inside the box wherever the head
// stands in its own cell; the last kBlend cells before that give way to the next coarser level.
#ifndef JAH_PHOTON_FAR_LATTICE_H
#define JAH_PHOTON_FAR_LATTICE_H

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace jahshaka {
namespace engine {
namespace far {

constexpr int kSide = 48;               ///< cells a side of a level
constexpr int kLevels = 4;              ///< High, Epic and Medium's
constexpr int kLevelsLow = 3;
constexpr double kOffset = 0.41421356237309503;   ///< sqrt( 2 ) - 1, of a cell
constexpr double kReach = double(kSide / 2 - 1);  ///< cells from the head on every axis: a level answers up to here
constexpr double kBlend = 2.0;          ///< ...and gives way over the last of them
constexpr uint32_t kIndexCells = uint32_t(kSide) * kSide * kSide;   ///< a level's entries

/// A level's cell in metres: 1, 2, 4, 8.
inline double cellSize(int level) { return double(1 << level); }

struct Cell { int x = 0, y = 0, z = 0; };
struct Point { double x = 0.0, y = 0.0, z = 0.0; };

/// Where the probe of `cell` stands along one axis.
inline double probeAt(int cell, int level) { return (double(cell) + kOffset) * cellSize(level); }
/// The cell whose probe is the last at or below `at`, along one axis; that probe and the next bound the point.
inline int cellAt(double at, int level) { return int(std::floor(at / cellSize(level) - kOffset)); }
/// The lowest of the eight probes about `p`: the others are one cell on along each axis.
inline Cell cellOf(const Point &p, int level) { return { cellAt(p.x, level), cellAt(p.y, level), cellAt(p.z, level) }; }

/// The first cell of a level's box, along one axis.
inline int boxFirst(double head, int level) { return cellAt(head, level) - (kSide / 2 - 1); }
inline bool inBox(const Cell &c, const Point &head, int level) {
    const auto in = [level](int cell, double h) { const int f = boxFirst(h, level); return cell >= f && cell < f + kSide; };
    return in(c.x, head.x) && in(c.y, head.y) && in(c.z, head.z);
}

/// A cell's entry in the index: its level's block, then its place modulo the box.
inline uint32_t indexOf(const Cell &c, int level) {
    const auto wrap = [](int v) { return uint32_t(((v % kSide) + kSide) % kSide); };
    return uint32_t(level) * kIndexCells + (wrap(c.z) * uint32_t(kSide) + wrap(c.y)) * uint32_t(kSide) + wrap(c.x);
}

/// A level's own share of a read at `p`: 1 near the head, 0 past its reach.
inline double levelShare(const Point &p, const Point &head, int level) {
    const double away = std::max({ std::fabs(p.x - head.x), std::fabs(p.y - head.y), std::fabs(p.z - head.z) });
    return std::clamp((kReach - away / cellSize(level)) / kBlend, 0.0, 1.0);
}
/// Its weight among `levels`: its share of what the finer ones leave. Past the outermost they sum to less than 1, then to 0:
/// what is missing is no light.
inline double levelWeight(const Point &p, const Point &head, int level) {
    double left = 1.0;
    for (int l = 0; l < level; ++l) left *= 1.0 - levelShare(p, head, l);
    return left * levelShare(p, head, level);
}

/// THE NEAR RAY's LENGTH: half the outermost level's width (192 m; Low 96), cut at the far plane.
inline double nearRay(int levels, double farPlane) { return std::min(double(kSide / 2) * cellSize(levels - 1), farPlane); }

constexpr uint32_t kRaysAVisit = 64u;   ///< one a direction of the probe's 8 x 8 map
/// The probes a frame visits, by the tier's place below the highest: High and Epic 0, Medium 1, Low 2.
/// Twice as many while more cells are wanted than the pool holds (`over`, FarPool.h): half the wait where it is longest.
constexpr uint32_t visitsAFrame(int below, bool over) { return ( over ? 512u : 256u ) >> below; }
/// A RAY's TRACE CALLS AT MOST, W: the near query, the continued ray's, the far copies', and the one shadow ray of the uncarded
/// hit that ends it.
constexpr uint32_t kCallsARay = 4u;
/// ...in a scene of area lights: a carded hit's lobe asks one shadow ray for each of up to three of them (jah_photon_hit.glsl
/// photonAreaLobe; its JAH_AREA_RAYS_A_HIT is this line, read by engine/CMakeLists.txt). A ray has two carded hits, or one and the far copy's uncarded.
constexpr uint32_t kAreaRaysAHit = 3u;
inline uint32_t callsARay(uint32_t areaLights) {
    const uint32_t a = std::min(areaLights, kAreaRaysAHit);
    return std::max(kCallsARay + a, 2u + 2u * a);
}
/// What `probes` visits are charged, before their dispatch.
inline uint64_t chargeOf(uint32_t probes, uint32_t areaLights) {
    return uint64_t(probes) * kRaysAVisit * callsARay(areaLights);
}

/// THE ORDER: the probes never visited, the nearest to an eye first; then the oldest visit alone, so no probe waits longer than
/// a round; a tie goes to the lower place in the pool. A strict order.
struct Turn {
    bool visited = false;
    uint32_t age = 0u;       ///< frames since its last visit
    double distance = 0.0;   ///< to the nearest eye
    uint32_t place = 0u;     ///< its place in the pool
};
inline bool servedBefore(const Turn &a, const Turn &b) {
    if (a.visited != b.visited) return !a.visited;
    if (a.visited && a.age != b.age) return a.age > b.age;
    if (!a.visited && a.distance != b.distance) return a.distance < b.distance;
    return a.place < b.place;
}
/// The frames in which `probes` are each visited once, `aFrame` a frame.
inline uint32_t roundOf(uint32_t probes, uint32_t aFrame) { return aFrame ? (probes + aFrame - 1u) / aFrame : 0u; }

}   // namespace far
}   // namespace engine
}   // namespace jahshaka

#endif   // JAH_PHOTON_FAR_LATTICE_H
