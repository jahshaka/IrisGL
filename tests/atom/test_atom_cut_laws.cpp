// test_atom_cut_laws — THE CLUSTER CUT'S CPU LAWS (ATOM-TESTS-BACK-1 stage 1; SPECS/ATOM_TESTS_BACK_1_SPEC.md). One verb a
// row (`test_atom_cut_laws <row>`), 0 frames, no engine, no display: the harness meshes (irisgl/tests/support/clustermesh.h,
// proceduralshell.h) baked through the product's own bake (MeshBake::buildClusterDag) and handed across by the product's
// own SceneMirror::toMeshData, and the cut evaluated by the product's own C++ rule (Mesh.h clusterCut, the GLSL twin's
// reference: engine.lod_rule_parity holds the device cell-identical to it). No sample model, no scene file.
//
//   atom.cut_partition   t at 64 log-spaced values in [0.25, 64] px x the views {centre, corner, eye corner, ortho}:
//                        every level-0 triangle in exactly one drawn cluster's region, or in none where an affordable
//                        EMPTY group stands over it (the object vanishes there: the empty top's meaning); no drawn
//                        cluster under a drawn one; the cut's triangles non-increasing in t. Negative control: one
//                        drawn region duplicated reads as a partition fault.
//   atom.cut_closed      a CLOSED mesh's cut at every t: every directed edge, by weld id (irisgl/import/atomdag/
//                        adjacency.h EdgeTable: the bake's own twin rule, degenerate edges left out), has exactly one
//                        reversed twin — a crack is an edge with none. Negative control: one interior triangle removed
//                        from a level-0 cut leaves exactly its three neighbours' edges unmatched.
//   atom.cut_closed.multi_mesh  the same law over TWO meshes welded along one seam (the split sphere), ONE view, the 64 t:
//                        baked as one model, every seam edge of one half's cut matched by welded position in the
//                        other's. Controls: at level 0 (nothing affordable) 0 unmatched; the halves baked apart crack.
//   atom.switch_bracket  every finite group g whose flip t*_g = error_g x s / F_g has no other group's flip within
//                        [t*_g (1 - 1e-3), t*_g (1 + 1e-3)]: the cuts at the bracket's two ends differ by exactly g's
//                        members (below) <-> g's outputs (above), and at t*_g itself (a tolerance whose allowed error
//                        EQUALS g's, found in float) the cut is still the lower one (the rule's strict `<`). Negative
//                        control: a local copy of the verdict with `<=` draws the upper cut there.
//                        THE LAW NEEDS at least one isolated flip in every (fixture, view) - the row's stated minimum,
//                        never a bar on how many - and the fixtures are chosen so each view has them: the closed sphere
//                        all 22 of its 22 groups in each of the three views, the card soup 2 of its 4 (first run,
//                        2026-11-22); a view with none is red (the law would be vacuous there).
//
// STAGE 2 — THE NO-POP ROWS: the owner's law "Atom never pops: the switch error under ONE pixel at every tier", measured as
// a CPU sweep over EVERY flip of EVERY group of the harness meshes (the closed sphere, the round bar, the procedural shell
// at the 4,936-triangle class), judged by THE INDEPENDENT MEASURE (irisgl/tests/support/surfacedistance.h: never the bake's
// measure.h). For each finite group g and view v the instance is placed so g flips at t: its sphere's centre on the ray
// through the view's aim at the D_c where the rule's distance - the sphere's least depth x its least cosine (Mesh.h
// clusterGroupDistance) - is error_g P11 H / (2 t) (placeFlip solves it on its own: t*_g = error_g s / F_g; s = 1), and switch_px(g, v) is read over the points that project within the
// WINDOW: a disc of radius kWindowFraction x the half-height about the aim's pixel.
// THE BOUND, DERIVED (the spec's premise): a point at distance D and angle theta off the axis, moved delta across its ray,
// moves (P11 H / 2) delta / (D cos^2 theta) px, and D cos^2 theta = z cos theta (z its depth); the rule spends delta <=
// error_g at the least z cos theta of the group's sphere: switch_px <= t at every point of it, at the centre and at every
// corner. (The rule before the Atom rebuild's S2 spent it at the sphere's NEAREST point, D_c - r: 1 + tan^2 theta over at
// the corner, 1.714 at 45 deg 16:9, 3.0 at kEyeCornerTan.) A tier of tolerance t_k flips at
// t_k px, so the switch reaches t_k = 4 / 3 / 2 / 1 px at Low / Medium / High / Epic against the owner's 1 px.
//   atom.no_pop.centre      the centre view, t = 1: switch_px <= t at every flip. Every no-pop row runs the measure's own
//                           checks first (two parallel planes at d read d; the flush shutter without its dropped-island
//                           term reads < 1 px, with it its diagonal) and asserts the literal projected pair never passes
//                           the certified bound. EVERY "switch_px <= bar" below is judged on the measure's CERTIFIED UPPER
//                           bound (Switch::upper; a replaced island's own upper), never its attained value (a lower bound).
//   atom.no_pop.measure_agrees  the bake's step beside the measure's own world reading, as the bake's stated contract
//                           (rowMeasureAgrees): the bake misses no term, and is within its own tightness of the measure.
//   atom.no_pop.corner      the same at the desktop's 45-deg 16:9 corner and at the eye corner.
//   atom.drawn_bound        WHAT HOLDS of the DRAWN surface against LEVEL 0 (the rays trace level 0: Mesh.h
//                           rayOriginDrawnFootprints, how far along its own line a ray's start looks for level 0). Every
//                           finite group with an output is placed at its flip (t = 1 px: the farthest it may be drawn from
//                           its bound) in the centre, corner and eye corner views, and read at seven points a facet: (a) THE
//                           RULE, every body: error_g (P11 H / 2) / (z_p cos theta_p) <= t. (b) THE EXIT HEIGHT, the boxes: a
//                           drawn point may lie INSIDE level 0; the height over its facet's plane at which a line from it,
//                           leaving the facet's front at any angle, first leaves level 0 by a back is <= 2 x the group's
//                           stored error, and <= rayOriginDrawnFootprints(t, 0) x one pixel's footprint at the point's
//                           EUCLIDEAN distance. (c) THE START, the boxes: the origin walk's rule (walkStart) is never
//                           followed first by a back (the body is closed: a back met first IS a start inside it).
//                           OPEN: (b) over every line of a CURVED body does not hold - SPECS/OPEN_REDS.md "(finding) the
//                           drawn bound" - so the spheres' and the shell's lines past it are PRINTED by class, not judged, and
//                           beside them the FAULTS among them: the shading normal faces the line and the same line from
//                           level 0's nearest point does not enter the body at once (where it does, black is the true answer;
//                           spikes/atom-rewrite/TRACE-drawn-bound.md; vertex normals only, no normal map).
//                           NOT READ: a two-sided sheet has no back to leave by. An upscaled frame (outputScale 2) is the
//                           same flip at twice the distance, and its bound in the pass's own samples is read too. Controls:
//                           the rule's nearest-point distance breaks (a) at the corners; the walk that looks for the facet's
//                           own sheet alone (within 45 degrees) breaks (c) on the boxes.
//   atom.no_pop.every_tier  the centre view at each tier's tolerance (worldmodes::row("atomPixelError")->tier[]):
//                           switch_px <= 1 px. RED by design at Low/Medium/High (plan 3.4: its deletion of the tier row
//                           breaks this row's build - the fold into centre/corner is forced there).
#include "atom_fixture.h"
#include "cluster_fixtures.h"
#include "../support/clustermesh.h"
#include "referee/lawline.h"
#include "../support/proceduralshell.h"
#include "../support/surfacedistance.h"

#include "import/atomdag/adjacency.h"
#include "document/scenegraph/worldmodes.h"

#include <QCoreApplication>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <cstring>
#include <set>
#include <string>
#include <vector>

using namespace jahshaka::engine;
using namespace atomfix;

static int gFailures = 0;
static void check(bool ok, const std::string &what)
{
    std::printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str());
    std::fflush(stdout);
    if (!ok) ++gFailures;
}

static void boxCentre(const MeshData &d, float c[3])
{
    float lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (size_t v = 0; v + 2 < d.positions.size(); v += 3)
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], d.positions[v + size_t(k)]);
            hi[k] = std::max(hi[k], d.positions[v + size_t(k)]);
        }
    for (int k = 0; k < 3; ++k) c[k] = 0.5f * (lo[k] + hi[k]);
}

/// The 64 tolerances, log-spaced over [0.25, 64] px.
static std::vector<float> sweep()
{
    std::vector<float> t;
    for (int i = 0; i < 64; ++i) t.push_back(float(0.25 * std::pow(256.0, double(i) / 63.0)));
    return t;
}

// ---- THE FIXTURES --------------------------------------------------------------------------------------------------

static bool bakeShell(clusterfix::Fixture &f, const enginetest::ShellMesh &m, const std::string &name,
                      bool wantRegions = false)
{
    iris::MeshBake::ClusterDagOptions o;
    o.wantRegions = wantRegions;
    const bool ok = clusterfix::bake(f, clusterfix::meshFromShell(m), name, o) && !f.data.clusters.empty();
    std::printf("   fixture %-14s %7zu triangles, %5zu clusters, %4zu groups%s\n", name.c_str(), f.triangles,
                f.data.clusters.size(), f.data.clusterGroups.size(), ok ? "" : "  (NO DAG)");
    check(ok, name + ": bakes to a cluster DAG");
    return ok;
}

/// The cut's triangles as vertex ids, three per triangle.
static std::vector<unsigned> cutTriangles(const MeshData &d, const std::vector<unsigned> &cut)
{
    std::vector<unsigned> tris;
    for (unsigned c : cut) {
        const MeshCluster &cl = d.clusters[c];
        tris.insert(tris.end(), d.clusterIndices.begin() + cl.firstIndex,
                    d.clusterIndices.begin() + cl.firstIndex + cl.indexCount);
    }
    return tris;
}

// ---- atom.cut_partition --------------------------------------------------------------------------------------------

struct PartitionFaults
{
    size_t overlap = 0;     ///< drawn clusters whose producing group has a drawn member
    size_t coverage = 0;    ///< level-0 triangles covered other than once (or covered where an empty group vanished)
};

static PartitionFaults partitionFaults(const clusterfix::Fixture &f, const ClusterCutView &v,
                                       const std::vector<unsigned> &cut, const std::vector<unsigned char> &hasOutput)
{
    PartitionFaults p;
    const MeshData &d = f.data;
    std::vector<unsigned char> groupHasDrawnMember(d.clusterGroups.size(), 0);
    for (unsigned c : cut) groupHasDrawnMember[size_t(d.clusters[c].group)] = 1;
    for (unsigned c : cut) {
        const int ref = d.clusters[c].refined;
        if (ref >= 0 && groupHasDrawnMember[size_t(ref)]) ++p.overlap;
    }
    std::vector<unsigned> cover(f.triangles, 0u);
    for (unsigned c : cut)
        for (uint32_t t : f.stats.clusterRegions.at(int(c)))
            if (t < cover.size()) ++cover[t];
    // under an AFFORDABLE EMPTY group (no output clusters) nothing is the right cover: the object vanishes there
    std::vector<unsigned char> vanished(f.triangles, 0u);
    for (size_t c = 0; c < d.clusters.size(); ++c) {
        const int g = d.clusters[c].group;
        if (hasOutput[size_t(g)] || !clusterGroupVerdict(d.clusterGroups[size_t(g)], v)) continue;
        for (uint32_t t : f.stats.clusterRegions.at(int(c)))
            if (t < vanished.size()) vanished[t] = 1;
    }
    for (size_t t = 0; t < cover.size(); ++t) p.coverage += (vanished[t] ? cover[t] == 0u : cover[t] == 1u) ? 0u : 1u;
    return p;
}

static void rowCutPartition()
{
    std::vector<std::pair<std::string, enginetest::ShellMesh>> meshes;
    meshes.push_back({ "closed-sphere", clustermesh::closedSphere() });
    meshes.push_back({ "round-bar", clustermesh::roundBar(4.0f, 0.25f, 64, 48, 0.08f) });
    meshes.push_back({ "card-soup", clustermesh::cardSoup(400) });
    meshes.push_back({ "shell-68220", enginetest::proceduralShell(68220) });
    const std::vector<float> ts = sweep();
    const Lens *lenses[4] = { &kCentre, &kCorner, &kEyeCorner, &kOrtho };
    for (const auto &m : meshes) {
        clusterfix::Fixture f;
        if (!bakeShell(f, m.second, m.first, /*wantRegions=*/true)) continue;
        bool controlRan = false;
        check(f.stats.clusterRegions.size() == int(f.data.clusters.size()),
              m.first + ": the bake's provenance names every cluster's level-0 region");
        if (f.stats.clusterRegions.size() != int(f.data.clusters.size())) continue;
        std::vector<unsigned char> hasOutput(f.data.clusterGroups.size(), 0);
        for (const MeshCluster &c : f.data.clusters)
            if (c.refined >= 0) hasOutput[size_t(c.refined)] = 1;
        float c[3];
        boxCentre(f.data, c);
        for (const Lens *l : lenses) {
            double t[3];
            placeAt(*l, c, 4.0 * double(f.extent), t);
            size_t overlap = 0, coverage = 0, rises = 0, previous = SIZE_MAX;
            std::set<std::vector<unsigned>> distinct;
            for (float tol : ts) {
                const ClusterCutView v = cutView(*l, t, tol, 4.0f * f.extent);
                std::vector<unsigned> cut;
                const size_t tris = clusterCut(f.data.clusterGroups, f.data.clusters, v, cut);
                distinct.insert(cut);
                const PartitionFaults p = partitionFaults(f, v, cut, hasOutput);
                overlap += p.overlap;
                coverage += p.coverage;
                if (previous != SIZE_MAX && tris > previous) ++rises;
                previous = tris;
                // THE NEGATIVE CONTROL, once a fixture: the first non-empty cut with one drawn region duplicated.
                if (!controlRan && !cut.empty()) {
                    std::vector<unsigned> twice = cut;
                    twice.push_back(cut.front());
                    const PartitionFaults bad = partitionFaults(f, v, twice, hasOutput);
                    std::printf("   negative control (%s, %s, t %.3g): one region duplicated reads %zu coverage "
                                "faults\n", m.first.c_str(), l->name, double(tol), bad.coverage);
                    check(bad.coverage > 0, m.first + ": the negative control - a duplicated drawn region is a partition fault");
                    controlRan = true;
                }
            }
            std::printf("   %-14s %-10s %2zu distinct cuts over the 64 t: %zu overlaps, %zu triangle-cuts off, "
                        "%zu rises in t\n", m.first.c_str(), l->name, distinct.size(), overlap, coverage, rises);
            const std::string at = m.first + " " + l->name;
            enginetest::lawLine(enginetest::lawName(at + ":faults").c_str(), double(overlap + coverage + rises), "q",
                                "==", 0.0);
            check(distinct.size() >= 3u, at + ": the sweep reaches at least 3 distinct cuts");
            check(overlap == 0 && coverage == 0,
                  at + ": every level-0 triangle in exactly one drawn region (or none under an affordable empty "
                       "group), no drawn cluster under a drawn one");
            check(rises == 0, at + ": the cut's triangles never rise as t grows");
        }
        check(controlRan, m.first + ": the negative control ran");
    }
}

// ---- atom.cut_closed / atom.cut_closed.multi_mesh ------------------------------------------------------------------

/// The directed edges of `tris` (vertex ids into `positions`) whose reversed twin count is not exactly one.
static size_t unmatchedEdges(const std::vector<float> &positions, const std::vector<unsigned> &tris)
{
    iris::atomdag::MeshView mv;
    mv.positions = positions.data();
    mv.posComps = 3;
    mv.nv = positions.size() / 3;
    const std::vector<unsigned> weld = iris::atomdag::weldByPosition(mv);
    iris::atomdag::EdgeTable table;
    table.build(tris.data(), tris.size() / 3, weld);
    size_t bad = 0;
    for (const auto &e : table.edges) {
        const unsigned wa = unsigned(e.key >> 32), wb = unsigned(e.key & 0xffffffffu);
        int twins = 0;
        table.forTwins(wa, wb, [&](unsigned, unsigned) { ++twins; });
        if (twins != 1) ++bad;
    }
    return bad;
}

static void rowCutClosed()
{
    std::vector<std::pair<std::string, enginetest::ShellMesh>> meshes;
    meshes.push_back({ "closed-sphere", clustermesh::closedSphere() });
    meshes.push_back({ "round-bar", clustermesh::roundBar(4.0f, 0.25f, 64, 48, 0.08f) });
    const std::vector<float> ts = sweep();
    const Lens *lenses[4] = { &kCentre, &kCorner, &kEyeCorner, &kOrtho };
    for (const auto &m : meshes) {
        clusterfix::Fixture f;
        if (!bakeShell(f, m.second, m.first)) continue;
        // THE NEGATIVE CONTROL: level 0 (the input itself) closed, then one interior triangle removed — its three
        // neighbours' edges lose their twins, exactly three.
        {
            const std::vector<unsigned> level0(f.data.indices.begin(), f.data.indices.end());
            const size_t closed = unmatchedEdges(f.data.positions, level0);
            std::vector<unsigned> holed = level0;
            const size_t mid = (holed.size() / 3 / 2) * 3;
            holed.erase(holed.begin() + long(mid), holed.begin() + long(mid) + 3);
            const size_t open = unmatchedEdges(f.data.positions, holed);
            std::printf("   %-14s level 0: %zu unmatched edges; one interior triangle removed: %zu\n", m.first.c_str(),
                        closed, open);
            check(closed == 0, m.first + ": level 0 is closed by weld id (every directed edge has one reversed twin)");
            check(open == 3, m.first + ": the negative control - one triangle removed leaves exactly 3 unmatched edges");
        }
        float c[3];
        boxCentre(f.data, c);
        for (const Lens *l : lenses) {
            double t[3];
            placeAt(*l, c, 4.0 * double(f.extent), t);
            size_t worst = 0, cuts = 0;
            float worstT = 0.0f;
            std::set<std::vector<unsigned>> distinct;
            for (float tol : ts) {
                std::vector<unsigned> cut;
                clusterCut(f.data.clusterGroups, f.data.clusters, cutView(*l, t, tol, 4.0f * f.extent), cut);
                if (cut.empty() || !distinct.insert(cut).second) continue;   // the vanished top; a cut already read
                ++cuts;
                const size_t u = unmatchedEdges(f.data.positions, cutTriangles(f.data, cut));
                if (u > worst) { worst = u; worstT = tol; }
            }
            std::printf("   %-14s %-10s %2zu distinct non-empty cuts: the worst %zu unmatched edges (t %.3g)\n",
                        m.first.c_str(), l->name, cuts, worst, double(worstT));
            const std::string at = m.first + " " + l->name;
            enginetest::lawLine(enginetest::lawName(at + ":unmatched").c_str(), double(worst), "q", "==", 0.0);
            check(cuts >= 3u, at + ": the sweep reaches at least 3 distinct cuts");
            check(worst == 0, at + ": every cut is closed (every directed edge by weld id has one reversed twin)");
        }
    }
}

/// The union of two fixtures' cuts over the 64 t, in one vertex space (the second's ids offset by the first's count) welded
/// by position: how many t leave an unmatched edge, the worst count and its t; level 0's own count.
struct SeamReading { size_t redT = 0, worst = 0, atLevel0 = 0, parted = 0; float worstT = 0.0f; };
static SeamReading readSeam(const clusterfix::Fixture &a, const clusterfix::Fixture &b, bool print)
{
    std::vector<float> positions = a.data.positions;
    positions.insert(positions.end(), b.data.positions.begin(), b.data.positions.end());
    const unsigned offset = unsigned(a.data.positions.size() / 3);
    const float c[3] = { 0.0f, 0.0f, 0.0f };   // the split sphere is centred on the origin
    const float extent = std::max(a.extent, b.extent);
    double t[3];
    placeAt(kCentre, c, 4.0 * double(extent), t);
    SeamReading r;
    std::vector<float> ts = sweep();
    ts.push_back(0.0f);   // level 0: no group is affordable
    for (float tol : ts) {
        const ClusterCutView v = cutView(kCentre, t, tol, 4.0f * extent);
        std::vector<unsigned> ca, cb;
        clusterCut(a.data.clusterGroups, a.data.clusters, v, ca);
        clusterCut(b.data.clusterGroups, b.data.clusters, v, cb);
        std::vector<unsigned> tris = cutTriangles(a.data, ca);
        for (unsigned i : cutTriangles(b.data, cb)) tris.push_back(i + offset);
        const size_t u = tris.empty() ? 0 : unmatchedEdges(positions, tris);
        if (tol == 0.0f) { r.atLevel0 = u; continue; }
        if (print) {
            std::printf("   t %8.4f px: north %4zu clusters, south %4zu: %zu unmatched edges\n", double(tol), ca.size(),
                        cb.size(), u);
            enginetest::lawLine(enginetest::lawName("t" + std::to_string(tol) + ":unmatched").c_str(), double(u), "q",
                                "==", 0.0);
        }
        bool coarse = false;
        for (unsigned k : ca) coarse = coarse || a.data.clusters[k].refined >= 0;
        if (coarse) ++r.parted;
        if (u > 0) ++r.redT;
        if (u > r.worst) { r.worst = u; r.worstT = tol; }
    }
    return r;
}

static void rowCutClosedMultiMesh()
{
    const clustermesh::SplitSphere split = clustermesh::splitSphere();
    std::vector<clusterfix::Fixture> halves;
    const bool baked = clusterfix::bakeModel(halves, { { "north-half", clusterfix::meshFromShell(split.north) },
                                                       { "south-half", clusterfix::meshFromShell(split.south) } });
    check(baked && !halves[0].data.clusters.empty() && !halves[1].data.clusters.empty(), "the two halves bake to one DAG");
    if (!baked) return;
    for (const clusterfix::Fixture &f : halves)
        std::printf("   fixture %-14s %7zu triangles, %5zu clusters, %4zu groups of the model's %d\n", f.name.c_str(),
                    f.triangles, f.data.clusters.size(), f.data.clusterGroups.size(), f.stats.groups);
    const SeamReading r = readSeam(halves[0], halves[1], true);
    std::printf("   level 0 (t = 0): %zu unmatched edges; the sweep: %zu of 64 t with a crack, the worst %zu (t %.3g px); %zu "
                "t draw a simplified cluster\n", r.atLevel0, r.redT, r.worst, double(r.worstT), r.parted);
    check(r.atLevel0 == 0, "the two halves at level 0 close along their seam");
    check(r.parted >= 3u, "at least 3 t draw the north half simplified");
    check(r.worst == 0, "every t: every seam edge of one half's cut is matched by welded position in the other's");
    // THE CONTROL: the same halves, each baked as a model of its own, crack.
    clusterfix::Fixture north, south;
    if (!bakeShell(north, split.north, "north-alone") || !bakeShell(south, split.south, "south-alone")) return;
    const SeamReading apart = readSeam(north, south, false);
    std::printf("   the control, baked apart: %zu of 64 t with a crack, the worst %zu (t %.3g px)\n", apart.redT, apart.worst,
                double(apart.worstT));
    check(apart.worst > 0, "the control: the halves baked apart crack along their seam");
}

// ---- atom.switch_bracket -------------------------------------------------------------------------------------------

/// The cut at per-group answers `aff` (the product's render test over them).
static std::vector<unsigned> cutFrom(const MeshData &d, const std::vector<unsigned char> &aff)
{
    std::vector<unsigned> out;
    clusterCutFromAffordable(d.clusters, aff, out);
    return out;
}

static void rowSwitchBracket()
{
    std::vector<std::pair<std::string, enginetest::ShellMesh>> meshes;
    meshes.push_back({ "closed-sphere", clustermesh::closedSphere() });
    meshes.push_back({ "card-soup", clustermesh::cardSoup(400) });
    const Lens *lenses[3] = { &kCentre, &kCorner, &kEyeCorner };
    for (const auto &m : meshes) {
        clusterfix::Fixture f;
        if (!bakeShell(f, m.second, m.first)) continue;
        const MeshData &d = f.data;
        float c[3];
        boxCentre(d, c);
        for (const Lens *l : lenses) {
            double t[3];
            placeAt(*l, c, 4.0 * double(f.extent), t);
            const ClusterCutView base = cutView(*l, t, 1.0f, 4.0f * f.extent);
            // every finite group's flip in this view: t*_g = error_g x s / F_g (Mesh.h clusterGroupFootprint)
            std::vector<float> flip(d.clusterGroups.size(), -1.0f);
            for (size_t g = 0; g < d.clusterGroups.size(); ++g) {
                const MeshClusterGroup &gr = d.clusterGroups[g];
                const float F = clusterGroupFootprint(gr, base);
                if (gr.error < kClusterTerminal && F > 0.0f && gr.error > 0.0f) flip[g] = gr.error * base.scale / F;
            }
            size_t tested = 0, bad = 0, exact = 0, strictBad = 0, looseSame = 0;
            for (size_t g = 0; g < flip.size(); ++g) {
                if (flip[g] <= 0.0f) continue;
                const double lo = double(flip[g]) * (1.0 - 1e-3), hi = double(flip[g]) * (1.0 + 1e-3);
                bool isolated = true;
                for (size_t h = 0; h < flip.size() && isolated; ++h)
                    if (h != g && flip[h] > 0.0f && double(flip[h]) >= lo && double(flip[h]) <= hi) isolated = false;
                if (!isolated) continue;
                ++tested;
                ClusterCutView vl = base, vh = base;
                vl.tolerance = float(lo);
                vh.tolerance = float(hi);
                std::vector<unsigned> cl, ch;
                clusterCut(d.clusterGroups, d.clusters, vl, cl);
                clusterCut(d.clusterGroups, d.clusters, vh, ch);
                std::vector<unsigned> gone, came, members, outputs;
                std::set_difference(cl.begin(), cl.end(), ch.begin(), ch.end(), std::back_inserter(gone));
                std::set_difference(ch.begin(), ch.end(), cl.begin(), cl.end(), std::back_inserter(came));
                for (size_t k = 0; k < d.clusters.size(); ++k) {
                    if (d.clusters[k].group == int(g)) members.push_back(unsigned(k));
                    if (d.clusters[k].refined == int(g)) outputs.push_back(unsigned(k));
                }
                if (gone != members || came != outputs) {
                    if (bad < 3)
                        std::printf("   BRACKET DIFFERS: %s %s group %zu (t* %.6g): %zu gone / %zu members, %zu came / "
                                    "%zu outputs\n", m.first.c_str(), l->name, g, double(flip[g]), gone.size(),
                                    members.size(), came.size(), outputs.size());
                    ++bad;
                }
                // AT t* ITSELF: a tolerance whose allowed error at g EQUALS g's error, in float (a few ulps around the
                // quotient) — the rule's `<` keeps g's members; a `<=` copy draws its outputs.
                const float F = clusterGroupFootprint(d.clusterGroups[g], base);
                float at = flip[g];
                for (int k = 0; k < 8 && allowedWorldError(at, F, base.scale) < d.clusterGroups[g].error; ++k)
                    at = std::nextafter(at, FLT_MAX);
                for (int k = 0; k < 8 && allowedWorldError(at, F, base.scale) > d.clusterGroups[g].error; ++k)
                    at = std::nextafter(at, 0.0f);
                ClusterCutView ve = base;
                ve.tolerance = at;
                if (allowedWorldError(at, F, base.scale) != d.clusterGroups[g].error) continue;
                ++exact;
                std::vector<unsigned char> strict(d.clusterGroups.size(), 0), loose(d.clusterGroups.size(), 0);
                for (size_t h = 0; h < d.clusterGroups.size(); ++h) {
                    const float allowed = allowedWorldError(ve.tolerance, clusterGroupFootprint(d.clusterGroups[h], ve),
                                                            ve.scale);
                    strict[h] = clusterGroupVerdict(d.clusterGroups[h], ve) ? 1 : 0;
                    loose[h] = (allowed > 0.0f && d.clusterGroups[h].error <= allowed) ? 1 : 0;   // the `<=` copy
                }
                if (cutFrom(d, strict) != cl) ++strictBad;
                if (cutFrom(d, loose) == cl) ++looseSame;
            }
            std::printf("   %-14s %-10s %4zu isolated flips: %zu brackets differ from members <-> outputs; %zu exact t*: "
                        "the rule's cut there differs from the lower %zu times, the `<=` copy's equals it %zu times\n",
                        m.first.c_str(), l->name, tested, bad, exact, strictBad, looseSame);
            const std::string at = m.first + " " + l->name;
            enginetest::lawLine(enginetest::lawName(at + ":bracket_faults").c_str(), double(bad + strictBad), "q", "==",
                                0.0);
            check(tested > 0u, at + ": the view holds an isolated flip (the law is not vacuous)");
            check(bad == 0, at + ": every isolated flip swaps exactly the group's members for its outputs");
            check(exact > 0 && strictBad == 0, at + ": at t* exactly the rule keeps the lower cut (strict <)");
            check(exact > 0 && looseSame == 0, at + ": the negative control - a `<=` verdict draws the upper cut at t*");
        }
    }
}

// ---- THE NO-POP ROWS (stage 2) ------------------------------------------------------------------------------------
static std::vector<std::pair<std::string, enginetest::ShellMesh>> noPopMeshes()
{
    std::vector<std::pair<std::string, enginetest::ShellMesh>> m;
    m.push_back({ "closed-sphere", clustermesh::closedSphere() });
    m.push_back({ "round-bar", clustermesh::roundBar(4.0f, 0.25f, 64, 48, 0.08f) });
    m.push_back({ "shell-4936", enginetest::proceduralShell(4936) });
    return m;
}

/// The sweep of one (fixture, lens, tolerance): every flip judged against `bar` px (0: against its own t). Prints the
/// worst flip; returns the number over the bar.
static size_t judge(const clusterfix::Fixture &f, const Lens &l, double tol, double bar, const std::string &tag)
{
    const std::vector<Flip> fl = flipsAt(f.data, l, tol);
    size_t counted = 0, over = 0, literalPast = 0;
    const Flip *worst = nullptr;
    double worstRatio = 0.0;
    for (const Flip &x : fl) {
        if (!x.counted || !(x.t > 0.0)) continue;
        ++counted;
        if (x.literal > x.upper * (1.0 + 1e-9)) ++literalPast;
        // THE CERTIFIED UPPER BOUND is judged, never the attained value: the true maximum lies in [px, upper], so a green
        // on `px` could hide a switch up to kPixelRel (+ the floor) past the bar - the dangerous direction.
        const double b = bar > 0.0 ? bar : x.t;
        if (x.upper > b * (1.0 + 1e-6)) ++over;
        const double ratio = x.upper / b;
        if (!worst || ratio > worstRatio) { worst = &x; worstRatio = ratio; }
    }
    if (worst)
        std::printf("   %-13s %-10s t %4.1f: %3zu flips read, %3zu over %s (judged on the upper bound); the worst group %d "
                    "(depth %d): switch upper %.4f px (attained %.4f; surface %.4f, islands %.4f; the largest literal "
                    "projected pair %.4f) at t %.4f px = %.4f x the bar\n", f.name.c_str(), l.name, tol, counted, over,
                    bar > 0.0 ? "1 px" : "its t", worst->group, worst->depth, worst->upper, worst->px, worst->surface,
                    worst->islands, worst->literal, worst->t, worstRatio);
    enginetest::lawLine(enginetest::lawName(tag + ":worst_ratio").c_str(), worstRatio, "x", "<=", 1.0);
    check(counted > 0, tag + ": the sweep reads at least one flip in the window");
    check(literalPast == 0, tag + ": the literal projected pair never passes the certified bound (" +
                                std::to_string(literalPast) + " flips past it)");
    return over;
}

/// THE MEASURE's OWN CHECKS (closed forms, no bake): two parallel planes at d read d; the flush shutter dropped onto its
/// plate reads its thickness without the island term and its diagonal with it.
static void measureChecks()
{
    // two 1 m squares (4 x 4 cells each) at y = 0 and y = d: every point of either is exactly d from the other
    const double dPlanes = 0.0125;
    std::vector<sd::Tri> a, b;
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i)
            for (int h = 0; h < 2; ++h) {
                const double x0 = -0.5 + 0.25 * i, z0 = -0.5 + 0.25 * j, x1 = x0 + 0.25, z1 = z0 + 0.25;
                sd::Tri t = h == 0 ? sd::Tri { { { x0, 0, z0 }, { x0, 0, z1 }, { x1, 0, z0 } } }
                                   : sd::Tri { { { x1, 0, z0 }, { x0, 0, z1 }, { x1, 0, z1 } } };
                a.push_back(t);
                for (auto &p : t.p) p[1] = dPlanes;
                b.push_back(t);
            }
    const sd::Switch planes = sd::measure(a, b, nullptr, 1e-9, 1e-12);
    std::printf("   the measure's checks: parallel planes at d = %.4f read %.9f (upper %.9f; the sheet's island: %d dropped, %d "
                "replaced by the new sheet)\n", dPlanes, planes.total(), planes.upper(), planes.dropped, planes.replaced);
    check(std::fabs(planes.total() - dPlanes) <= 1e-9 && planes.upper() <= dPlanes + 2e-9 && planes.dropped == 1 &&
              planes.replaced == 1,
          "the measure: two parallel planes at d read d (each side against the other, every facet; the replaced sheet "
          "charged its distance to the new one, never its diagonal)");

    // THE FLUSH SHUTTER: the plate + the box against the plate alone, turned to face the eye (+Y -> +Z) and placed at the
    // centre where the box's diagonal projects to 1 px (D = diagonal x P11 H / 2): without the island term the switch is
    // the thickness (~0.007 px) - under 1 px though the whole box vanished; with it, the diagonal.
    const clustermesh::FlushShutter fs = clustermesh::flushShutter();
    const double D = double(fs.diagonal) / kCentre.tanY * kCentre.height / 2.0;
    std::vector<sd::Tri> in, plateOnly;
    for (size_t t = 0; t < fs.mesh.indices.size() / 3; ++t) {
        sd::Tri tri;
        for (int k = 0; k < 3; ++k) {
            const float *p = &fs.mesh.positions[size_t(fs.mesh.indices[t * 3 + size_t(k)]) * 3];
            tri.p[k] = { double(p[0]), -double(p[2]), double(p[1]) - D };   // a quarter turn about X, then -D along Z
        }
        in.push_back(tri);
        if (t < fs.plateTriangles) plateOnly.push_back(tri);
    }
    const sd::Switch w = sd::measure(in, plateOnly, nullptr, 1e-9, 1e-12);
    const sd::View view = pixelView(kCentre);
    const sd::Switch px = sd::measure(in, plateOnly, &view, kPixelRel, 1e-6);
    std::printf("   the flush shutter (box %.3f m diagonal, %.4f m thick) dropped: world surface %.6f, island %.6f; at the "
                "centre: without the island term %.4f px, with it %.4f px\n", double(fs.diagonal), double(fs.thickness),
                w.surface(), w.islands, px.surface(), px.total());
    check(std::fabs(w.surface() - double(fs.thickness)) <= 1e-7 && std::fabs(w.islands - double(fs.diagonal)) <= 1e-7 &&
              w.dropped == 1 && w.replaced == 0,
          "the measure: the shutter's surface term is its thickness, its dropped island its diagonal (closed forms)");
    check(px.surface() < 1.0 && px.total() - px.surface() > 0.5,
          "the measure's negative control: without the dropped-island term the vanished shutter reads under 1 px; with "
          "it, its diagonal (the difference over half a pixel)");
}

static void rowNoPopCentre()
{
    measureChecks();
    size_t over = 0;
    for (const auto &m : noPopMeshes()) {
        clusterfix::Fixture f;
        if (!bakeShell(f, m.second, m.first)) continue;
        over += judge(f, kCentre, 1.0, 0.0, m.first + " centre");
    }
    check(over == 0, "THE NO-POP LAW AT THE CENTRE: every flip's switch at most its t (1 px)");
}

/// THE BAKE's STATED TIGHTNESS, READ FROM ITS CODE (never retyped): facetMax closes a piece when its bound is within
/// c x max(stop, best) of its centre's distance (irisgl/import/atomdag/measure.cpp, the line below - an inline literal,
/// no named constant: a finding for plan 3.5). With stop <= the stored step S, every closed piece's bound is <= T + c S
/// (T the true maximum), so S <= T / (1 - c): K = 1 / (1 - c) (the comment's "TIGHT to 1.05x" is the first-order 1 + c).
/// 0 when the line is not there (the row then fails, naming it).
static double bakeTightness(std::string &line)
{
    FILE *fp = std::fopen(JAHSHAKA_TEST_SOURCE_DIR "/import/atomdag/measure.cpp", "r");
    if (!fp) return 0.0;
    char buf[512];
    double c = 0.0;
    while (std::fgets(buf, sizeof(buf), fp)) {
        const char *at = std::strstr(buf, "const float tol = std::max(floorTol, ");
        if (!at || !std::strstr(buf, "* std::max(stop, best));")) continue;
        c = std::atof(at + std::strlen("const float tol = std::max(floorTol, "));
        line = buf;
        while (!line.empty() && (line.back() == '\n' || line.back() == ' ')) line.pop_back();
        break;
    }
    std::fclose(fp);
    return c > 0.0 && c < 1.0 ? 1.0 / (1.0 - c) : 0.0;
}

/// atom.no_pop.measure_agrees.<fixture> (closed_sphere, round_bar, shell_4936: split by fixture, each under the CPU row's
/// 10 s; every group of each) - the bake's step (its group record) beside the independent measure's own world
/// reading, as the bake's stated contract: bake_step >= mine (the bake misses no term: a group below is a red of the BAKE,
/// printed) and bake_step <= K x mine_upper + the bake's floor (K its tightness, read from its code), where both are
/// defined: a reduction (record kind 0), no card merge, a non-empty output, the bake's step above its floor.
static void rowMeasureAgrees(const std::string &only)
{
    std::string line;
    const double K = bakeTightness(line);
    std::printf("   the bake's tightness: K = %.6f from measure.cpp's line \"%s\"\n", K, line.c_str());
    check(K > 1.0, "the bake's facetMax tolerance line is found in irisgl/import/atomdag/measure.cpp");
    if (!(K > 1.0)) return;
    size_t compared = 0, below = 0, above = 0;
    double worstAbove = 0.0, worstBelow = 0.0;
    for (const auto &m : noPopMeshes()) {
        std::string key = m.first;   // the row's suffix spells the fixture with '_' for '-'
        std::replace(key.begin(), key.end(), '-', '_');
        if (key != only) continue;
        clusterfix::Fixture f;
        iris::MeshBake::ClusterDagOptions o;
        o.wantGroups = true;
        const bool ok = clusterfix::bake(f, clusterfix::meshFromShell(m.second), m.first, o) && !f.data.clusters.empty();
        check(ok, m.first + ": bakes to a cluster DAG");
        if (!ok) continue;
        const double zero[3] = { 0.0, 0.0, 0.0 };
        // Each group's reading is independent and deterministic: measured four at a time (the leaf groups' walks are
        // seconds each), printed in group order.
        std::vector<const iris::atomdag::GroupRecord *> todo;
        for (const auto &rec : f.stats.records)
            if (!(rec.dagGroup < 0 || rec.kind != 0 || rec.cards || rec.outTris == 0 || !(rec.step > f.stats.floorLen)))
                todo.push_back(&rec);
        std::vector<sd::Switch> readings(todo.size());
        for (size_t i = 0; i < todo.size(); i += 4) {
            std::vector<std::future<sd::Switch>> jobs;
            for (size_t j = i; j < std::min(todo.size(), i + 4); ++j)
                jobs.push_back(std::async(std::launch::async, [&f, &zero, rec = todo[j]] {
                    return sd::measure(groupTris(f.data, rec->dagGroup, false, zero),
                                       groupTris(f.data, rec->dagGroup, true, zero), nullptr, kWorldRel,
                                       kWorldFloorOfExtent * double(f.extent));
                }));
            for (size_t j = i; j < std::min(todo.size(), i + 4); ++j) readings[j] = jobs[j - i].get();
        }
        for (size_t i = 0; i < todo.size(); ++i) {
            const auto &rec = *todo[i];
            const sd::Switch &s = readings[i];
            ++compared;
            const double step = double(rec.step), lo = s.total(), hi = K * s.upper() + double(f.stats.floorLen);
            const bool isBelow = step < lo, isAbove = step > hi;
            below += isBelow ? 1u : 0u;
            above += isAbove ? 1u : 0u;
            worstBelow = std::max(worstBelow, lo / step);
            worstAbove = std::max(worstAbove, step / s.upper());
            std::printf("   %-13s group %3d (depth %d): the bake's step %.7g (removed %.3g lost %.3g added %.3g island %.3g "
                        "locked %.3g), the measure's %.7g .. %.7g (surface %.7g, islands %.7g): step / upper %.4f%s\n",
                        m.first.c_str(), rec.dagGroup, rec.level, step, double(rec.removedVertex), double(rec.lostFacet),
                        double(rec.addedFacet), double(rec.droppedIsland), double(rec.lostLocked), lo, s.upper(),
                        s.surface(), s.islands, step / s.upper(),
                        isBelow ? "  THE BAKE BELOW THE MEASURE (a missing term)" : (isAbove ? "  PAST K x upper" : ""));
        }
    }
    std::printf("   %zu groups compared: %zu with the bake's step below the measure (worst mine / step %.4f), %zu past K x "
                "the measure's upper bound (worst step / upper %.4f, K %.4f)\n", compared, below, worstBelow, above,
                worstAbove, K);
    enginetest::lawLine("step_over_upper", worstAbove, "x", "<=", K);
    check(compared > 0, "at least one group where both are defined");
    check(below == 0, "the bake's step is never below the independent measure (the bake misses no term)");
    check(above == 0, "the bake's step is within its own stated tightness K of the independent measure's upper bound");
}

static void rowNoPopCorner()
{
    measureChecks();
    size_t over = 0;
    for (const auto &m : noPopMeshes()) {
        clusterfix::Fixture f;
        if (!bakeShell(f, m.second, m.first)) continue;
        over += judge(f, kCorner, 1.0, 0.0, m.first + " corner");
        over += judge(f, kEyeCorner, 1.0, 0.0, m.first + " eye_corner");
    }
    check(over == 0, "THE NO-POP LAW AT THE CORNERS (desktop 45 deg 16:9, the eye's): every flip's switch at most its t");
}

/// Points of one output triangle the drawn surface is read at: its corners are level-0 vertices (the bake moves none), so
/// the centroid, the edges' middles and the three points half way from the centroid to a corner.
static void samplePoints(const sd::Tri &t, std::vector<sd::V3> &out)
{
    const sd::V3 c = sd::mul(sd::add(sd::add(t.p[0], t.p[1]), t.p[2]), 1.0 / 3.0);
    out.push_back(c);
    for (int k = 0; k < 3; ++k) {
        out.push_back(sd::mul(sd::add(t.p[k], t.p[(k + 1) % 3]), 0.5));
        out.push_back(sd::mul(sd::add(c, t.p[k]), 0.5));
    }
}

/// WHERE A RAY OF A DRAWN POINT STARTS, along its own line (0 = the point): the rule of the ray module's origin walk, for
/// one-sided faces. `c` the line's crossings of level 0 in order, `n` their wound normals, N the drawn facet's; the walk
/// sees |t| <= `reach`. (1) THE EXIT: the first face ahead, when it is the back of one - p is inside, and the ray begins
/// past it, at any angle; (2) else p's OWN SHEET: the nearest back within 45 degrees of N; and always past (3) A CREASE: the
/// back of a face whose plane passes p within `own`. None: p itself. `exits` false: without (1), the control.
static double walkStart(const std::vector<sd::Crossing> &c, const std::vector<sd::V3> &n, const sd::V3 &N, double reach,
                        double own, bool exits)
{
    constexpr double kNone = -1e300;
    double mine = kNone, nearest = 1e300, crease = kNone;
    bool ahead = false;
    for (const sd::Crossing &x : c) {
        if (std::fabs(x.t) > reach) continue;
        const bool past = x.t * std::fabs(x.leaves) > own;
        if (exits && past && !ahead && x.leaves > 0.0) { mine = x.t; nearest = -1.0; }
        ahead = ahead || past;
        if (!(x.leaves > 0.0)) continue;
        if (sd::dot(n[size_t(x.tri)], N) > std::sqrt(0.5) && std::fabs(x.t) < nearest) { nearest = std::fabs(x.t); mine = x.t; }
        if (std::fabs(x.t) * x.leaves <= own) crease = std::max(crease, x.t);
    }
    const double at = std::max(mine, crease);
    return at > kNone ? at : 0.0;
}

/// One body's reading: every output facet's seven points, each with its highest exit height, and the lines' counts.
struct DrawnGroup { int g = -1; std::vector<sd::V3> points; std::vector<double> exit; };
struct DrawnReading
{
    std::vector<DrawnGroup> groups;
    size_t facets = 0, slivers = 0;   ///< a sliver: a facet lower than its group's stored error
    size_t lines = 0, buried = 0, pastSliver = 0;
    /// Past 2 x the stored error, no sliver, by the line's cosine to level 0's face nearest the point: under that face (it
    /// runs into the body), leaving it at less than 0.1, and above.
    size_t past[3] = { 0, 0, 0 };
    size_t faults = 0, blackFaults = 0;   ///< the faults past it (the header; slivers in), and those whose start a back follows
    double area = 0.0, areaPast = 0.0;   ///< the facets' area (no sliver), and each's share of lines past it
    size_t black = 0, blackOwnSheet = 0; ///< starts followed first by a back: the rule's, and the control's
    double worst = 0.0;                  ///< the largest exit height over 2 x its group's stored error, no sliver
    std::string worstAt;
};
static DrawnReading readDrawn(const MeshData &d, const sd::Soup &whole, const std::vector<sd::V3> &normals, double own)
{
    // the lines: cosines to the facet's normal from near its axis to grazing, four round it each, turned from point to point
    constexpr double kCosines[3] = { 0.8, 0.4, 0.08 };
    constexpr int kRound = 4;
    const double zero[3] = { 0.0, 0.0, 0.0 };
    std::vector<int> ids;
    for (size_t g = 0; g < d.clusterGroups.size(); ++g)
        if (d.clusterGroups[g].error > 0.0f && d.clusterGroups[g].error < kClusterTerminal) ids.push_back(int(g));
    const auto read = [&](size_t from, size_t stride) {
        DrawnReading r;
        const sd::Soup soup = whole;   // (its search stamps are its own)
        std::vector<sd::Crossing> c, fromTrue;
        for (size_t i = from; i < ids.size(); i += stride) {
            const double error = double(d.clusterGroups[size_t(ids[i])].error), drawn = double(rayOriginDrawnFootprints(1.0f, 0.0f)) * error;
            DrawnGroup out;
            out.g = ids[i];
            std::vector<sd::Tri> shading;
            const std::vector<sd::Tri> facets = groupTris(d, ids[i], true, zero, &shading);
            for (size_t f = 0; f < facets.size(); ++f) {
                const sd::Tri &t = facets[f];
                const sd::V3 w = sd::cross(sd::sub(t.p[1], t.p[0]), sd::sub(t.p[2], t.p[0]));
                if (!(sd::len(w) > 0.0)) continue;   // no area: nothing is drawn there
                const sd::V3 N = sd::mul(w, 1.0 / sd::len(w));
                double longest = 0.0;
                for (int k = 0; k < 3; ++k) longest = std::max(longest, sd::len(sd::sub(t.p[k], t.p[(k + 1) % 3])));
                const bool sliver = sd::len(w) / longest < error;
                const sd::V3 U = sd::mul(sd::sub(t.p[1], t.p[0]), 1.0 / sd::len(sd::sub(t.p[1], t.p[0]))), V = sd::cross(N, U);
                ++r.facets;
                r.slivers += sliver;
                size_t linesPast = 0;
                std::vector<sd::V3> points, shadingAt;
                samplePoints(t, points);
                samplePoints(shading[f], shadingAt);
                for (size_t at = 0; at < points.size(); ++at) {
                    const sd::V3 &p = points[at];
                    double high = 0.0;
                    for (int k = 0; k < 3 * kRound; ++k) {
                        const double mu = kCosines[k / kRound], sine = std::sqrt(1.0 - mu * mu);
                        const double phi = 6.283185307179586 * double(k % kRound) / kRound + 2.399963 * double(r.lines / (3 * kRound));
                        const sd::V3 L = sd::add(sd::mul(N, mu), sd::add(sd::mul(U, sine * std::cos(phi)), sd::mul(V, sine * std::sin(phi))));
                        const double reach = (own + drawn) / mu;
                        sd::crossings(soup, p, L, -reach, 1e300, c);
                        ++r.lines;
                        const auto backFirst = [&](const std::vector<sd::Crossing> &met, double start) {
                            for (const sd::Crossing &x : met)
                                if ((x.t - start) * std::fabs(x.leaves) > own) return x.leaves > 0.0 ? x.t : -1.0;
                            return -1.0;
                        };
                        const double leaves = backFirst(c, 0.0);
                        const bool black = backFirst(c, walkStart(c, normals, N, reach, own, true)) > 0.0;
                        if (leaves > 0.0) {
                            ++r.buried;
                            const double h = leaves * mu;
                            high = std::max(high, h);
                            if (h > drawn && sliver) ++r.pastSliver;
                            if (h > drawn && !sliver) {
                                const double over = sd::dot(L, normals[size_t(soup.nearest(p).tri)]);
                                ++r.past[over <= 0.0 ? 0 : over < 0.1 ? 1 : 2];
                                ++linesPast;
                            }
                            if (h > drawn && sd::dot(L, shadingAt[at]) > 0.0) {
                                // (a hundred times the point's own error off the surface: past the faces that meet there)
                                sd::crossings(soup, sd::add(soup.nearest(p).q, sd::mul(L, 100.0 * own)), L, 0.0, 1e300, fromTrue);
                                const bool fault = !(backFirst(fromTrue, 0.0) > 0.0);
                                r.faults += fault;
                                r.blackFaults += fault && black;
                            }
                            if (!sliver && h / drawn > r.worst) {
                                r.worst = h / drawn;
                                char where[200];
                                std::snprintf(where, sizeof where, "group %d (depth %d, stored %.4g), a facet %.4g long and %.4g high, "
                                              "cosine %.2f, height %.4g", ids[i], d.clusterGroups[size_t(ids[i])].depth, error,
                                              longest, sd::len(w) / longest, mu, h);
                                r.worstAt = where;
                            }
                        }
                        r.black += black;
                        r.blackOwnSheet += backFirst(c, walkStart(c, normals, N, reach, own, false)) > 0.0;
                    }
                    out.points.push_back(p);
                    out.exit.push_back(high);
                }
                if (!sliver) {
                    r.area += 0.5 * sd::len(w);
                    r.areaPast += 0.5 * sd::len(w) * double(linesPast) / double(points.size() * 3 * kRound);
                }
            }
            if (!out.points.empty()) r.groups.push_back(std::move(out));   // (an empty top draws nothing)
        }
        return r;
    };
    constexpr size_t kWorkers = 4;
    std::vector<std::future<DrawnReading>> jobs;
    for (size_t k = 0; k < kWorkers; ++k) jobs.push_back(std::async(std::launch::async, read, k, kWorkers));
    DrawnReading all;
    for (auto &j : jobs) {
        DrawnReading r = j.get();
        for (DrawnGroup &g : r.groups) all.groups.push_back(std::move(g));
        all.facets += r.facets; all.slivers += r.slivers; all.lines += r.lines; all.buried += r.buried;
        for (int k = 0; k < 3; ++k) all.past[k] += r.past[k];
        all.pastSliver += r.pastSliver; all.area += r.area; all.areaPast += r.areaPast;
        all.faults += r.faults; all.blackFaults += r.blackFaults;
        all.black += r.black; all.blackOwnSheet += r.blackOwnSheet;
        if (r.worst > all.worst) { all.worst = r.worst; all.worstAt = r.worstAt; }
    }
    return all;
}

static void rowDrawnBound()
{
    const Lens *lenses[3] = { &kCentre, &kCorner, &kEyeCorner };
    const float wall = 2e-3f;   // under the bound of some groups: asserted below
    std::vector<std::pair<std::string, enginetest::ShellMesh>> meshes;
    meshes.push_back({ "closed-sphere", clustermesh::closedSphere() });
    meshes.push_back({ "thin-sphere", clustermesh::thinSphere(wall) });
    meshes.push_back({ "shell-4936", enginetest::proceduralShell(4936) });
    meshes.push_back({ "boxes", clustermesh::boxes(20, 10, 0.1f) });
    for (const auto &m : meshes) {
        clusterfix::Fixture f;
        if (!bakeShell(f, m.second, m.first)) continue;
        const MeshData &d = f.data;
        // ALL of level 0, what a ray can meet.
        std::vector<sd::Tri> level0;
        std::vector<sd::V3> normals;
        sd::V3 lo = { 1e300, 1e300, 1e300 }, hi = { -1e300, -1e300, -1e300 };
        for (size_t i = 0; i + 2 < d.indices.size(); i += 3) {
            sd::Tri tri;
            for (size_t k = 0; k < 3; ++k)
                for (size_t a = 0; a < 3; ++a) {
                    tri.p[k][a] = double(d.positions[size_t(d.indices[i + k]) * 3 + a]);
                    lo[a] = std::min(lo[a], tri.p[k][a]);
                    hi[a] = std::max(hi[a], tri.p[k][a]);
                }
            const sd::V3 w = sd::cross(sd::sub(tri.p[1], tri.p[0]), sd::sub(tri.p[2], tri.p[0]));
            normals.push_back(sd::mul(w, 1.0 / std::max(sd::len(w), 1e-300)));
            level0.push_back(tri);
        }
        sd::Soup soup;   // (every output's corner is a level-0 vertex: the box holds every sampled point)
        soup.build(std::move(level0), lo, hi);
        const DrawnReading r = readDrawn(d, soup, normals, 1e-9 * double(f.extent));   // (a point's own error: the double's)
        const bool judged = m.first == "boxes";   // (the curved bodies' lines are the open finding: printed)
        const size_t past = r.past[0] + r.past[1] + r.past[2];
        std::printf("   %-14s %zu facets (%zu slivers), %zu lines, %zu from inside: the exit height at most %.4f of 2 x the stored "
                    "error\n      past it %zu (%zu head under level 0's nearest face, %zu leave it at a cosine under 0.1, %zu above; "
                    "%.4f %% by the facets' area) + %zu on slivers; the faults among them %zu, %zu of them black\n"
                    "      starts a back follows %zu, by the own sheet alone %zu\n      the highest: %s\n", m.first.c_str(), r.facets, r.slivers, r.lines, r.buried, r.worst, past, r.past[0], r.past[1],
                    r.past[2], 100.0 * r.areaPast / std::max(r.area, 1e-300), r.pastSliver, r.faults, r.blackFaults, r.black, r.blackOwnSheet, r.worstAt.c_str());
        check(!r.groups.empty() && r.buried > 0, m.first + ": finite groups draw points inside level 0");
        if (judged) {
            check(past + r.pastSliver == 0, m.first + ": every line from inside leaves level 0 within 2 x the stored error");
            check(r.black == 0, m.first + ": no start of a drawn point is followed first by a back (it is outside level 0)");
            check(r.blackOwnSheet > 0, m.first + ": the control - the walk that knows the facet's own sheet alone stays inside");
        }
        if (m.first == "thin-sphere") {
            size_t reaches = 0;
            for (const DrawnGroup &g : r.groups)
                reaches += double(rayOriginDrawnFootprints(1.0f, 0.0f)) * double(d.clusterGroups[size_t(g.g)].error) > double(wall);
            check(reaches > 0, m.first + ": a group's bound reaches the other sheet");
        }
        for (const Lens *l : lenses) {
            for (const double upscale : { 1.0, 2.0 }) {
                // the pass's rows; the picture has `upscale` times as many, and the flip is placed on the picture's pixel
                const Lens picture = sized(*l, l->width * upscale, l->height * upscale);
                const double bound = double(rayOriginDrawnFootprints(1.0f, 0.0f));
                const double perPixel = 2.0 * l->tanY / picture.height, perSample = 2.0 * l->tanY / l->height;
                double worstRule = 0.0, worstDrawn = 0.0, worstNearest = 0.0, worstFlip = 0.0;
                size_t points = 0;
                for (const DrawnGroup &gp : r.groups) {
                    const MeshClusterGroup &gr = d.clusterGroups[size_t(gp.g)];
                    const Placement pl = placeFlip(gr, picture, 1.0);
                    // the product at the pass's own rows with the picture's factor flips there too
                    ClusterCutView v = cutView(*l, pl.translate, 1.0f, 0.0f);
                    v.outputScale = float(upscale);
                    worstFlip = std::max(worstFlip, std::fabs(double(gr.error) / double(clusterGroupFootprint(gr, v)) - 1.0));
                    double c2 = 0.0;
                    for (int a = 0; a < 3; ++a) c2 += std::pow(double(gr.centre[a]) + pl.translate[a], 2.0);
                    // THE CONTROL's distance: the sphere's nearest point, where the old rule would have flipped the group
                    const double nearest = double(gr.error) / perPixel / (std::sqrt(c2) - double(gr.radius));
                    for (size_t i = 0; i < gp.points.size(); ++i) {
                        sd::V3 p = gp.points[i];
                        for (int a = 0; a < 3; ++a) p[size_t(a)] += pl.translate[a];
                        const double D = sd::len(p), z = -p[2], zcos = z * z / D;
                        const double rule = double(gr.error) / (perPixel * zcos);
                        worstRule = std::max(worstRule, rule);
                        worstNearest = std::max(worstNearest, rule / nearest);
                        worstDrawn = std::max(worstDrawn, gp.exit[i] / (bound * perSample * D));
                        ++points;
                    }
                }
                const std::string at = m.first + " " + l->name + (upscale > 1.0 ? " upscaled" : "");
                std::printf("   %-34s %3zu groups, %7zu points: the stored error at most %.4f px, the exit height at most %.4f of "
                            "the bound (%.1f footprints%s); the nearest-point rule's %.4f px\n", at.c_str(),
                            r.groups.size(), points, worstRule, worstDrawn, bound, judged ? "" : "; open, not judged", worstNearest);
                enginetest::lawLine(enginetest::lawName(at + ":rule_px").c_str(), worstRule, "px", "<=", 1.0);
                if (judged) enginetest::lawLine(enginetest::lawName(at + ":exit").c_str(), worstDrawn, "x", "<=", 1.0);
                check(worstFlip < 1e-3, at + ": the product flips every group where the rule stated here does");
                check(worstRule <= 1.0 + 1e-3, at + ": a stored error moves no drawn point more than its pixel");
                if (judged) check(worstDrawn <= 1.0, at + ": a line from a drawn point leaves level 0 within the ray origin's bound");
                if (l != &kCentre)
                    check(worstNearest > 1.05, at + ": the control - the nearest-point rule passes the pixel here");
            }
        }
    }
}

static void rowNoPopEveryTier()
{
    measureChecks();
    const worldmodes::Row *row = worldmodes::row("atomPixelError");
    check(row != nullptr, "the tier row atomPixelError exists");
    if (!row) return;
    const char *names[4] = { "Low", "Medium", "High", "Epic" };
    size_t over = 0;
    for (const auto &m : noPopMeshes()) {
        clusterfix::Fixture f;
        if (!bakeShell(f, m.second, m.first)) continue;
        for (int k = 0; k < 4; ++k)
            over += judge(f, kCentre, double(row->tier[k]), 1.0, m.first + " " + names[k]);
    }
    check(over == 0, "THE OWNER'S LAW AT EVERY TIER: every flip's switch at most 1 px at the tier's tolerance");
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const std::string row = argc > 1 ? argv[1] : "";
    std::printf("== %s ==\n", row.c_str());
    if (row == "atom.cut_partition") rowCutPartition();
    else if (row == "atom.cut_closed") rowCutClosed();
    else if (row == "atom.cut_closed.multi_mesh") rowCutClosedMultiMesh();
    else if (row == "atom.switch_bracket") rowSwitchBracket();
    else if (row == "atom.no_pop.centre") rowNoPopCentre();
    else if (row == "atom.no_pop.corner") rowNoPopCorner();
    else if (row == "atom.no_pop.every_tier") rowNoPopEveryTier();
    else if (row == "atom.drawn_bound") rowDrawnBound();
    else if (row.rfind("atom.no_pop.measure_agrees", 0) == 0)
        rowMeasureAgrees(row.size() > 27 ? row.substr(27) : std::string("(a fixture)"));
    else {
        std::printf("usage: test_atom_cut_laws <atom.cut_partition | atom.cut_closed | atom.cut_closed.multi_mesh | "
                    "atom.switch_bracket | atom.drawn_bound | atom.no_pop.centre | atom.no_pop.corner | atom.no_pop.every_tier | "
                    "atom.no_pop.measure_agrees.<closed_sphere | round_bar | shell_4936>>\n");
        return 2;
    }
    if (gFailures == 0) std::printf("%s: PASSED\n", row.c_str());
    else std::printf("%s: FAILED (%d)\n", row.c_str(), gFailures);
    return gFailures == 0 ? 0 : 1;
}
