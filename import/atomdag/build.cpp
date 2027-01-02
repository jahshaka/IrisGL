/**************************************************************************
This file is part of IrisGL
http://www.irisgl.org
Copyright (c) 2016-2026 EXEDOS LLC (www.exedos.com)

This is free software: you may copy, redistribute
and/or modify it under the terms of the MIT License

For more information see the LICENSE file
*************************************************************************/

#include "import/atomdag/build.h"

#include "import/atomdag/groups.h"
#include "import/atomdag/ladder.h"
#include "import/atomdag/leaves.h"
#include "import/bakeshared.h"

#include "meshoptimizer.h"

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <map>

namespace iris
{
namespace atomdag
{
namespace
{

/// The arithmetic floor of a measured length: 1e-5 of the mesh's largest axis (meshbake.cpp's kBoundFloorRel —
/// a distance between two float surfaces finer than ~100 ULPs of the coordinate scale is noise).
constexpr float kFloorRel = 1e-5f;
/// The re-runs of a level where every group was carried (each doubles the budgets): 2^48 x the floor passes any extent.
constexpr int kMaxReruns = 48;
/// A within-budget result that needs as many clusters as its input is re-simplified at 3/4 of its count at most this
/// many times (0.75^8 = a tenth) before the group is carried.
constexpr int kMaxShrinks = 8;

using Clock = std::chrono::steady_clock;
double msSince(Clock::time_point t0) { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }

struct Sphere { Vec3 c; float r = 0.0f; };

/// The cluster under construction.
struct Cl
{
    std::vector<unsigned> tris;   ///< mesh vertex ids
    unsigned part = 0;            ///< its mesh
    int refined = -1;
    int group = -1;
    float stored = 0.0f;          ///< its generating group's error (0 for a leaf)
    float ask = 0.0f;             ///< the budget it asks of its next group (ladder.h): 2 x stored for a new parent;
                                  ///< after a carry its group's E (cluster count) or 2E (budget); 0 = a leaf never granted one
    Vec3 lo, hi;                  ///< its box
    Sphere cull;                  ///< its own bounding sphere
    Sphere lod;                   ///< its generating group's LOD sphere (its own for a leaf)
    std::vector<quint32> region;  ///< wantRegions: level-0 triangles
};

void boundsOf(const MeshView &m, Cl &c)
{
    std::vector<unsigned> v(c.tris);
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    std::vector<float> pts(v.size() * 3);
    c.lo = c.hi = m.position(v[0]);
    for (size_t i = 0; i < v.size(); ++i) {
        const Vec3 p = m.position(v[i]);
        pts[i * 3] = p.x(); pts[i * 3 + 1] = p.y(); pts[i * 3 + 2] = p.z();
        c.lo = Vec3(std::min(c.lo.x(), p.x()), std::min(c.lo.y(), p.y()), std::min(c.lo.z(), p.z()));
        c.hi = Vec3(std::max(c.hi.x(), p.x()), std::max(c.hi.y(), p.y()), std::max(c.hi.z(), p.z()));
    }
    const meshopt_Bounds b = meshopt_computeSphereBounds(pts.data(), v.size(), sizeof(float) * 3, nullptr, 0);
    c.cull.c = Vec3(b.center[0], b.center[1], b.center[2]);
    c.cull.r = b.radius;
    // the sphere must hold every vertex in float, exactly as the runtime evaluates it
    for (size_t i = 0; i < v.size(); ++i) c.cull.r = std::max(c.cull.r, (m.position(v[i]) - c.cull.c).length());
}

/// D7: the sphere enclosing the members' LOD spheres; grown where float rounding leaves a member out (counted).
Sphere enclose(const std::vector<Sphere> &s, int *grown)
{
    std::vector<float> c(s.size() * 3), r(s.size());
    for (size_t i = 0; i < s.size(); ++i) { c[i * 3] = s[i].c.x(); c[i * 3 + 1] = s[i].c.y(); c[i * 3 + 2] = s[i].c.z(); r[i] = s[i].r; }
    const meshopt_Bounds b = meshopt_computeSphereBounds(c.data(), s.size(), sizeof(float) * 3, r.data(), sizeof(float));
    Sphere out { Vec3(b.center[0], b.center[1], b.center[2]), b.radius };
    bool g = false;
    for (const Sphere &m : s) {
        const float need = (m.c - out.c).length() + m.r;
        if (out.r < need) { out.r = need; g = true; }
    }
    if (g) { out.r *= 1.0f + 1e-6f; if (grown) ++*grown; }
    return out;
}

/// THE CARD QUADS' VERTICES (D9, the only vertices the DAG adds): the mesh's positions, normals and first UV set are
/// copied the first time a card group merges (never for a mesh without one), and every quad corner is appended to them;
/// `source` names each appended vertex's original mesh vertex (its other buffers copy that one's).
struct Store
{
    const MeshView base;
    bool active = false;
    size_t nv = 0;
    std::vector<float> P, N, U;
    std::vector<unsigned> part;
    std::vector<unsigned char> shared;
    std::vector<unsigned> source;   ///< per appended vertex: its original mesh vertex
    std::vector<CardCorner> corners;

    explicit Store(const MeshView &m) : base(m), nv(m.nv) {}
    MeshView view() const
    {
        if (!active) return base;
        MeshView v = base;
        v.positions = P.data();
        v.posComps = 3;
        v.nv = nv;
        v.normals = N.empty() ? nullptr : N.data();
        v.nrmComps = 3;
        v.uvs = U.empty() ? nullptr : U.data();
        v.part = part.empty() ? nullptr : part.data();
        v.shared = shared.empty() ? nullptr : shared.data();
        return v;
    }
    unsigned append(const CardCorner &c, unsigned sourceVertex)
    {
        if (!active) {
            active = true;
            P.resize(base.nv * 3);
            for (size_t v = 0; v < base.nv; ++v)
                for (int k = 0; k < 3; ++k) P[v * 3 + size_t(k)] = base.positions[v * size_t(base.posComps) + size_t(k)];
            if (base.normals) {
                N.resize(base.nv * 3);
                for (size_t v = 0; v < base.nv; ++v)
                    for (int k = 0; k < 3; ++k) N[v * 3 + size_t(k)] = base.normals[v * size_t(base.nrmComps) + size_t(k)];
            }
            if (base.uvs) U.assign(base.uvs, base.uvs + base.nv * size_t(base.uvComps));
            if (base.part) {
                part.assign(base.part, base.part + base.nv);
                shared.assign(base.shared, base.shared + base.nv);
            }
        }
        const unsigned id = unsigned(nv++);
        P.insert(P.end(), c.pos, c.pos + 3);
        if (!N.empty()) N.insert(N.end(), c.nrm, c.nrm + 3);
        if (!U.empty()) {
            const size_t at = U.size();
            for (int k = 0; k < base.uvComps; ++k) U.push_back(U[size_t(sourceVertex) * size_t(base.uvComps) + size_t(k)]);
            U[at] = c.uv[0];
            U[at + 1] = c.uv[1];
        }
        if (!part.empty()) {
            const unsigned p = part[sourceVertex];   // (by value: the push may move the buffer)
            part.push_back(p);
            shared.push_back(0u);
        }
        source.push_back(sourceVertex < base.nv ? sourceVertex : source[sourceVertex - base.nv]);
        corners.push_back(c);
        return id;
    }
};

/// THE MODEL AS ONE VIEW: one mesh is its own view; several are copied one after another (a mesh without normals or UVs
/// beside one with them gets zeros: every attribute's weight is tiny, simplify.h).
struct Joined
{
    std::vector<float> P, N, U;
    std::vector<unsigned> part, base;
    std::vector<unsigned char> shared;
    std::vector<size_t> first;   ///< per mesh: its first vertex
    MeshView view;

    explicit Joined(const std::vector<Part> &model)
    {
        bool normals = false, uvs = false;
        size_t nv = 0;
        for (const Part &m : model) {
            first.push_back(nv);
            nv += m.view.nv;
            normals = normals || m.view.normals;
            uvs = uvs || m.view.uvs;
            for (unsigned v : m.base) base.push_back(unsigned(first.back()) + v);
        }
        if (model.size() == 1) { view = model[0].view; return; }
        for (size_t p = 0; p < model.size(); ++p) {
            const MeshView &m = model[p].view;
            for (size_t v = 0; v < m.nv; ++v) {
                for (size_t k = 0; k < 3; ++k) P.push_back(m.positions[v * size_t(m.posComps) + k]);
                if (normals) for (size_t k = 0; k < 3; ++k) N.push_back(m.normals ? m.normals[v * size_t(m.nrmComps) + k] : 0.0f);
                if (uvs) for (size_t k = 0; k < 2; ++k) U.push_back(m.uvs ? m.uvs[v * size_t(m.uvComps) + k] : 0.0f);
            }
            part.insert(part.end(), m.nv, unsigned(p));
        }
        shared.assign(nv, 0u);
        view.positions = P.data();
        view.nv = nv;
        view.normals = normals ? N.data() : nullptr;
        view.uvs = uvs ? U.data() : nullptr;
        view.part = part.data();
        view.shared = shared.data();
    }
    /// The positions two or more meshes' triangles use (`weld`: the view's weld ids).
    void markShared(const std::vector<unsigned> &weld)
    {
        if (part.empty()) return;
        constexpr unsigned kNone = ~0u, kMany = ~0u - 1u;
        std::vector<unsigned> user(weld.size(), kNone);
        for (unsigned v : base) {
            unsigned &u = user[weld[v]];
            u = u == kNone || u == part[v] ? part[v] : kMany;
        }
        for (size_t v = 0; v < weld.size(); ++v) shared[v] = user[weld[v]] == kMany ? 1u : 0u;
    }
};

/// A LEVEL NEVER GROWS (build.h): whether an output of clusters of the meshes `out` is a step up from the members' `in`.
bool levelStep(const std::vector<unsigned> &in, const std::vector<unsigned> &out, size_t inTris, size_t outTris)
{
    std::map<unsigned, int> left;
    for (unsigned p : in) ++left[p];
    for (unsigned p : out) if (--left[p] < 0) return false;
    if (out.size() < in.size()) return true;
    return left.size() > 1 && left.size() == in.size() && outTris * 4 <= inTris * 3;
}

/// The parent clusters of an accepted group's output (D4's re-split: the leaves' bisection on the output).
struct Split
{
    std::vector<std::vector<unsigned>> parts;   ///< per parent: triangle indices into the output
};

}   // namespace

QVector<float> configRecord()
{
    return QVector<float>{
        2.0f,   // the builder: atomdag (1 was clusterlod's record shape)
        float(kClusterTriangles), float(kClusterVertices), float(kClusterTarget), float(kSharedEdgeWeight),
        float(kLocalityWeight), float(kGroupMin), float(kGroupMax), float(kGroupTarget), float(kGroupEdgeWeight),
        float(kGroupSiblingWeight), float(kGroupEdgeBase), kLadderFactor, float(kRetries), 1.0f /* fewer clusters */,
        float(kMaxLevels), 1e-6f /* every attribute's weight */, kFloorRel };
}

bool build(const std::vector<Part> &model, std::vector<MeshClusterDag> *out, Stats *stats, const Options &options,
           std::vector<Appended> *appended)
{
    out->assign(model.size(), MeshClusterDag());
    if (appended) appended->assign(model.size(), Appended());
    if (model.empty()) return false;
    Joined joined(model);
    const MeshView &input = joined.view;
    const std::vector<unsigned> &base = joined.base;
    const Clock::time_point t0 = Clock::now();
    const size_t baseTris = base.size() / 3;
    if (baseTris == 0 || !input.positions || input.nv == 0) return false;
    const float extent = meshopt_simplifyScale(input.positions, input.nv, sizeof(float) * size_t(input.posComps));
    if (!(extent > 0.0f) || !std::isfinite(extent)) return false;
    const float floorLen = extent * kFloorRel;
    if (stats) stats->floorLen = floorLen;

    Store store(input);
    MeshView mesh = store.view();
    std::vector<unsigned> weld = weldByPosition(mesh);
    joined.markShared(weld);
    Islands islands = findIslands(weld, mesh.positions, mesh.posComps, mesh.nv, base);
    // THE MESH'S OWN EXTENT (D8: the empty top is priced at the island rule on the WHOLE mesh — the level-0 box's
    // diagonal, never the last cluster's: with nothing locked at the top the extreme corners collapse away, and a
    // 10 m tree whose root box is 3 m would stop drawing while it still covers pixels — a pop out; the read's finding 1)
    float meshDiagonal = 0.0f;
    Vec3 boxLo = mesh.position(base[0]), boxHi = boxLo;   // level 0's box (the empty top's price)
    {
        for (unsigned v : base) {
            const Vec3 p = mesh.position(v);
            boxLo = Vec3(std::min(boxLo.x(), p.x()), std::min(boxLo.y(), p.y()), std::min(boxLo.z(), p.z()));
            boxHi = Vec3(std::max(boxHi.x(), p.x()), std::max(boxHi.y(), p.y()), std::max(boxHi.z(), p.z()));
        }
        meshDiagonal = (boxHi - boxLo).length();
    }
    const auto islandsOf = [&](const std::vector<unsigned> &tris) {
        std::vector<unsigned> is(tris.size() / 3);
        for (size_t t = 0; t < is.size(); ++t) is[t] = islands.compOf[tris[t * 3]];
        return is;
    };

    // D2: THE LEAVES.
    std::vector<Cl> cl;
    {
        const Clock::time_point tl = Clock::now();
        const std::vector<std::vector<unsigned>> parts = buildClusters(mesh, weld, base, islandsOf(base));
        cl.resize(parts.size());
        for (size_t c = 0; c < parts.size(); ++c) {
            Cl &x = cl[c];
            for (unsigned t : parts[c]) {
                x.tris.insert(x.tris.end(), { base[size_t(t) * 3], base[size_t(t) * 3 + 1], base[size_t(t) * 3 + 2] });
                if (options.wantRegions) x.region.push_back(quint32(t));
            }
            x.part = mesh.part ? mesh.part[x.tris[0]] : 0u;
            boundsOf(mesh, x);
            x.lod = x.cull;
        }
        if (stats) { stats->msLeaves = msSince(tl); stats->leaves = int(cl.size()); }
    }

    std::vector<MeshClusterDag::Group> groups;
    std::vector<int> pool(cl.size());
    for (size_t c = 0; c < cl.size(); ++c) pool[c] = int(c);
    int level = 0;
    const int width = bakepool::width();
    while (pool.size() > 1) {
        // THE DEPTH CAP NEVER MEANS "NO DAG" (the stage-3 read's finding 1: a mesh without one draws its level 0 at
        // every distance): the chain closes here with the empty top over the WHOLE remaining pool (below); the bake
        // logs the cap (stats->depthCapHit).
        if (level >= options.maxLevels) {
            if (stats) stats->depthCapHit = true;
            break;
        }
        // D3: THE GROUPS of this level.
        const Clock::time_point tg = Clock::now();
        std::vector<PoolView> view(pool.size());
        for (size_t i = 0; i < pool.size(); ++i) {
            const Cl &c = cl[size_t(pool[i])];
            view[i].tris = &c.tris;
            view[i].refined = c.refined;
            view[i].boxCentre = (c.lo + c.hi) * 0.5f;
        }
        const Grouping grouping = groupPool(view, weld);
        if (stats) stats->msGroups += msSince(tg);

        // D4 + D6: every group reduced on the bake's threads, each into its own slot.
        const size_t ng = grouping.groups.size();
        std::vector<GroupResult> results(ng);
        std::vector<Split> splits(ng);
        std::vector<float> childStored(ng, 0.0f), ask(ng, 0.0f);
        std::vector<unsigned char> countCarry(ng, 0u);
        std::vector<double> splitMs(ng, 0.0);
        // THE RECORD of a group in pass `pass` of this level (the members are the DAG cluster ids it was given).
        const auto recordOf = [&](size_t g, int pass) {
            const GroupResult &r = results[g];
            GroupRecord rec;
            rec.level = level;
            rec.pass = pass;
            rec.members = int(grouping.groups[g].size());
            for (unsigned p : grouping.groups[g]) {
                rec.inTris += int(cl[size_t(pool[p])].tris.size() / 3);
                rec.memberClusters.push_back(pool[p]);
            }
            rec.childStored = childStored[g];
            rec.ask = ask[g];
            rec.budget = r.budget;
            rec.step = r.step;
            rec.measured = r.terms.step;
            rec.estimate = r.estimate;
            rec.depth0Estimate = r.depth0Estimate;
            rec.attempts = r.attempts;
            rec.pruned = r.pruned;
            rec.removedVertex = r.terms.removedVertex;
            rec.lostFacet = r.terms.lostFacet;
            rec.addedFacet = r.terms.addedFacet;
            rec.droppedIsland = r.terms.droppedIsland;
            rec.lostLocked = r.terms.lostLocked;
            rec.islandsDropped = r.terms.islandsDropped;
            rec.lockedLost = r.terms.lockedLost;
            rec.countCarry = countCarry[g] != 0u;
            rec.cards = r.cards;
            if (options.wantLocks) rec.external = grouping.external[g];
            return rec;
        };
        const Clock::time_point tr = Clock::now();
        // AN ALL-CARRIED LEVEL is not emitted to the DAG: the pool and therefore its grouping would be the same at the
        // next level, so the level re-runs here with every member asking twice its group's budget — the one place a
        // level's budgets double — and each such pass is RECORDED (GroupRecord::pass) so the law sees every doubling.
        int pass = 0;
        bool spent = false;
        for (;; ++pass) {
            std::fill(childStored.begin(), childStored.end(), 0.0f);
            std::fill(ask.begin(), ask.end(), 0.0f);
            std::fill(countCarry.begin(), countCarry.end(), 0u);
            for (Split &sp : splits) sp.parts.clear();
            bakepool::forRange(bakepool::Range(ng, 1), width, [&](size_t, size_t begin, size_t end, int) {
                for (size_t g = begin; g < end; ++g) {
                    std::vector<unsigned> in, inParts;
                    for (unsigned p : grouping.groups[g]) {
                        const Cl &c = cl[size_t(pool[p])];
                        inParts.push_back(c.part);
                        in.insert(in.end(), c.tris.begin(), c.tris.end());
                        childStored[g] = std::max(childStored[g], c.stored);
                        ask[g] = std::max(ask[g], c.ask);
                    }
                    // THE TARGET: Nanite's parent count — and a group already at it that would not merge into FEWER
                    // clusters (the vertex cap: 126 loose triangles are 378 vertices, two clusters again) halves instead,
                    // or the level would repeat itself for ever (Nanite's answer is the same: a split that fails retries
                    // at a smaller target, dossier 1.5).
                    const size_t inCount = in.size() / 3;
                    const auto steps = [&](const MeshView &v, const std::vector<unsigned> &tris) {
                        std::vector<unsigned> outParts;
                        for (const std::vector<unsigned> &part : splits[g].parts)
                            outParts.push_back(v.part ? v.part[tris[size_t(part[0]) * 3]] : 0u);
                        return levelStep(inParts, outParts, inCount, tris.size() / 3);
                    };
                    size_t target = parentTarget(inCount);
                    if (inCount <= target) {
                        splits[g].parts = buildClusters(mesh, weld, in, islandsOf(in));
                        if (!steps(mesh, in)) {
                            splits[g].parts.clear();
                            target = std::max<size_t>(1, inCount / 2);
                        }
                    }
                    // A TRUE LEVEL STEP needs fewer clusters than the group's input: a result within the budget that
                    // still needs as many (the 256-vertex cap binds before the 128-triangle one on seamed or boxy
                    // content) is simplified again to three quarters of its own count, as Nanite answers a failed
                    // split with a smaller target (dossier 1.5), until it fits fewer clusters or nothing within the
                    // budget does. A group carried after a result within its budget is carried for its CLUSTER COUNT
                    // (its members ask the same budget again); one with none is carried for its BUDGET (they ask 2E).
                    bool within = false;
                    int attempts = 0;
                    double msSimplify = 0.0, msMeasure = 0.0, msExact = 0.0;
                    for (int shrink = 0;; ++shrink) {
                        results[g] = reduceGroup(mesh, weld, islands, in, grouping.external[g], ask[g], floorLen, target);
                        GroupResult &r = results[g];
                        attempts += r.attempts;
                        msSimplify += r.msSimplify; msMeasure += r.msMeasure; msExact += r.msExact;
                        if (!r.accepted || !r.simplified) break;   // carried, or merged as it was (split above)
                        within = true;
                        const Clock::time_point ts = Clock::now();
                        std::vector<unsigned> isl(r.out.size() / 3);
                        for (size_t t = 0; t < isl.size(); ++t) isl[t] = r.space.comp[r.out[t * 3]];
                        splits[g].parts = buildClusters(r.space.view(), r.space.weld, r.out, isl);
                        splitMs[g] += msSince(ts);
                        if (steps(r.space.view(), r.out)) break;
                        splits[g].parts.clear();
                        const size_t outCount = r.out.size() / 3;
                        if (shrink >= kMaxShrinks || outCount <= 1) { r.accepted = false; break; }
                        target = std::max<size_t>(1, outCount * 3 / 4);
                    }
                    GroupResult &r = results[g];
                    r.attempts = attempts;
                    r.msSimplify = msSimplify; r.msMeasure = msMeasure; r.msExact = msExact;
                    if (!r.accepted && within) countCarry[g] = 1u;
                    // the output in MESH ids; the group's scratch and local space are released here (a card
                    // group's corners get their ids in the serial outcome below, from its scratch's map)
                    if (r.accepted && !r.cards) for (unsigned &v : r.out) v = r.scratch.globalOf[v];
                    if (!r.cards) r.scratch = GroupScratch();
                    r.space = LocalSpace();
                }
            });
            bool any = false;
            for (const GroupResult &r : results) any = any || r.accepted;
            if (any || pass >= kMaxReruns) break;
            if (stats) {
                ++stats->levelsAllCarried;
                for (size_t g = 0; g < ng; ++g) {
                    stats->retries += std::max(0, results[g].attempts - 1);
                    stats->msSimplify += results[g].msSimplify; stats->msMeasure += results[g].msMeasure;
                    stats->msExact += results[g].msExact;
                    if (options.wantGroups) {
                        GroupRecord rec = recordOf(g, pass);
                        rec.kind = 1;
                        stats->records.push_back(std::move(rec));
                    }
                }
            }
            // A SPENT LEVEL: every group was carried at a budget of the whole model's extent. Nothing costs more (the
            // island rule), so no larger budget accepts what this one did not: the chain closes here with the empty top.
            spent = true;
            for (const GroupResult &r : results) spent = spent && r.budget >= meshDiagonal;
            if (spent) break;
            for (size_t g = 0; g < ng; ++g)
                for (unsigned p : grouping.groups[g]) cl[size_t(pool[p])].ask = kLadderFactor * results[g].budget;
        }
        if (stats) {
            if (ng <= 2) stats->msFewGroups += msSince(tr);
            stats->msReduce += msSince(tr);
            for (double ms : splitMs) stats->msSplit += ms;
            for (const GroupResult &r : results) { stats->msSimplify += r.msSimplify; stats->msMeasure += r.msMeasure; stats->msExact += r.msExact; }
        }

        if (spent) break;

        // The level's outcome, in group order (deterministic ids).
        std::vector<int> next;
        for (size_t g = 0; g < ng; ++g) {
            const GroupResult &r = results[g];
            GroupRecord rec = recordOf(g, pass);
            if (stats) {
                stats->retries += std::max(0, r.attempts - 1);
                stats->prunedPieces += r.pruned;
            }
            if (!r.accepted) {
                rec.kind = 1;
                for (unsigned p : grouping.groups[g]) {
                    Cl &c = cl[size_t(pool[p])];
                    c.ask = countCarry[g] ? r.budget : kLadderFactor * r.budget;
                    next.push_back(pool[p]);
                }
                if (stats) { ++stats->carried; if (options.wantGroups) stats->records.push_back(std::move(rec)); }
                continue;
            }
            // THE DAG GROUP (D7).
            const int id = int(groups.size());
            MeshClusterDag::Group G;
            G.depth = level;
            G.error = std::max(std::max(childStored[g], r.step), floorLen);
            G.estimate = r.estimate;
            std::vector<Sphere> lods;
            for (unsigned p : grouping.groups[g]) {
                Cl &c = cl[size_t(pool[p])];
                c.group = id;
                lods.push_back(c.lod);
            }
            const Sphere lod = enclose(lods, stats ? &stats->sphereGrown : nullptr);
            for (int k = 0; k < 3; ++k) G.centre[k] = k == 0 ? lod.c.x() : (k == 1 ? lod.c.y() : lod.c.z());
            G.radius = lod.r;
            groups.push_back(G);
            rec.kind = r.simplified ? 0 : 3;
            rec.dagGroup = id;
            rec.stored = G.error;
            rec.outTris = int(r.out.size() / 3);
            if (stats) { if (r.simplified) ++stats->reductions; else ++stats->notSimplified; }

            // THE OUTPUT IN MESH IDS: a card group's quad corners are appended to the mesh here, in group order
            // (deterministic ids), each its own position class and every quad its own island.
            std::vector<unsigned> outGlobal = r.out;
            if (r.cards) {
                const size_t n = r.scratch.size();
                std::vector<unsigned> cornerId(r.merge.corners.size());
                for (size_t c = 0; c < r.merge.corners.size(); ++c) {
                    const CardCorner &k = r.merge.corners[c];
                    if (c % 4 == 0) {
                        islands.extent.push_back(k.diagonal);
                        islands.triangles.push_back(2);
                    }
                    cornerId[c] = store.append(k, r.scratch.globalOf[k.source]);
                    weld.push_back(cornerId[c]);
                    islands.compOf.push_back(unsigned(islands.extent.size() - 1));
                    islands.capOf.push_back(k.diagonal);
                }
                for (unsigned &v : outGlobal) v = v < n ? r.scratch.globalOf[v] : cornerId[v - n];
                mesh = store.view();
                rec.cardSets = r.merge.sets;
                rec.cardsMerged = r.merge.cardsMerged;
                rec.cardSourceArea = float(r.merge.sourceArea);
                rec.cardQuadArea = float(r.merge.quadArea);
                rec.cardReach = r.merge.maxCentreDistance;
                rec.cardPrice = r.merge.step;
                if (stats) {
                    stats->cardSets += r.merge.sets;
                    stats->cardsMerged += r.merge.cardsMerged;
                    stats->appendedVertices += r.merge.corners.size();
                }
            }
            // The parents.
            const size_t firstParent = cl.size();
            for (const std::vector<unsigned> &part : splits[g].parts) {
                Cl c;
                for (unsigned t : part)
                    c.tris.insert(c.tris.end(), { outGlobal[size_t(t) * 3], outGlobal[size_t(t) * 3 + 1], outGlobal[size_t(t) * 3 + 2] });
                c.part = mesh.part ? mesh.part[c.tris[0]] : 0u;
                c.refined = id;
                c.stored = G.error;
                c.ask = kLadderFactor * G.error;
                boundsOf(mesh, c);
                c.lod = lod;
                cl.push_back(std::move(c));
                next.push_back(int(cl.size() - 1));
            }
            // THE PROVENANCE (wantRegions): the members' level-0 triangles partitioned over the parents, each to the
            // parent nearest its centroid (a partition per group is what makes "one cut covers every level-0
            // triangle once" countable).
            if (options.wantRegions && cl.size() > firstParent) {
                std::vector<unsigned> parentOf(outGlobal.size() / 3, 0u);
                for (size_t k = 0; k < splits[g].parts.size(); ++k)
                    for (unsigned t : splits[g].parts[k]) parentOf[t] = unsigned(k);
                Vec3 lo = mesh.position(outGlobal[0]), hi = lo;
                for (unsigned v : outGlobal) {
                    const Vec3 p = mesh.position(v);
                    lo = Vec3(std::min(lo.x(), p.x()), std::min(lo.y(), p.y()), std::min(lo.z(), p.z()));
                    hi = Vec3(std::max(hi.x(), p.x()), std::max(hi.y(), p.y()), std::max(hi.z(), p.z()));
                }
                surface::TriangleGrid grid;
                grid.build(mesh.positions, mesh.posComps, outGlobal, lo, hi, 32);
                surface::TriangleGrid::Query q;
                for (unsigned p : grouping.groups[g])
                    for (quint32 t : cl[size_t(pool[p])].region) {
                        const Vec3 c = (mesh.position(base[size_t(t) * 3]) + mesh.position(base[size_t(t) * 3 + 1]) +
                                        mesh.position(base[size_t(t) * 3 + 2])) * (1.0f / 3.0f);
                        unsigned tri = 0;
                        grid.closest(q, c, nullptr, nullptr, &tri);
                        cl[firstParent + parentOf[std::min<size_t>(tri, parentOf.size() - 1)]].region.push_back(t);
                    }
            }
            if (stats && options.wantGroups) stats->records.push_back(std::move(rec));
        }
        pool.swap(next);
        ++level;
    }

    // D8: THE EMPTY TOP over the last cluster — or, at the depth cap or a spent level, over every one the pool still holds: its
    // error the island rule on the whole mesh (at least the largest stored error it closes over), its LOD sphere the
    // one enclosing theirs.
    if (!pool.empty()) {
        const int id = int(groups.size());
        MeshClusterDag::Group G;
        G.depth = level;
        float stored = 0.0f;
        int rootTris = 0;
        std::vector<Sphere> lods;
        for (int p : pool) {
            Cl &c = cl[size_t(p)];
            stored = std::max(stored, c.stored);
            rootTris += int(c.tris.size() / 3);
            lods.push_back(c.lod);
            c.group = id;
        }
        G.error = std::max(std::max(stored, meshDiagonal), floorLen);
        G.estimate = 0.0f;
        const Sphere lod = pool.size() == 1 ? lods[0] : enclose(lods, stats ? &stats->sphereGrown : nullptr);
        for (int k = 0; k < 3; ++k) G.centre[k] = k == 0 ? lod.c.x() : (k == 1 ? lod.c.y() : lod.c.z());
        G.radius = lod.r;
        groups.push_back(G);
        if (stats) {
            stats->rootError = G.error;
            stats->rootTriangles = rootTris;
            if (options.wantGroups) {
                GroupRecord rec;
                rec.level = level;
                rec.dagGroup = id;
                rec.kind = 2;
                rec.members = int(pool.size());
                for (int p : pool) rec.memberClusters.push_back(p);
                rec.inTris = rootTris;
                rec.stored = G.error;
                rec.step = G.error;
                stats->records.push_back(std::move(rec));
            }
        }
    }

    int maxDepth = 0;
    for (const MeshClusterDag::Group &g : groups) maxDepth = std::max(maxDepth, int(g.depth));

    // THE APPENDED VERTICES, each its own mesh's (ids past that mesh's own).
    std::vector<unsigned> appendedId(store.source.size());
    std::vector<Appended> grown(model.size());
    for (size_t p = 0; p < model.size(); ++p) grown[p].nv0 = model[p].view.nv;
    for (size_t i = 0; i < store.source.size(); ++i) {
        const size_t p = input.part ? input.part[store.source[i]] : 0u;
        Appended &a = grown[p];
        appendedId[i] = unsigned(a.nv0 + a.count());
        a.source.push_back(store.source[i] - unsigned(joined.first[p]));
        a.corners.push_back(store.corners[i]);
    }

    // EACH MESH'S DAG: its clusters, and the groups they are in or come from (a mesh has an output of a group only where it
    // has a member, so the ids keep their order: children first).
    std::vector<std::vector<size_t>> clustersOf(model.size());
    for (size_t c = 0; c < cl.size(); ++c) clustersOf[cl[c].part].push_back(c);
    for (size_t p = 0; p < model.size(); ++p) {
        MeshClusterDag &dag = (*out)[p];
        std::vector<int> ids;
        for (size_t c : clustersOf[p]) ids.push_back(cl[c].group);
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        for (int g : ids) dag.groups.push_back(groups[size_t(g)]);
        const auto groupId = [&](int g) {
            return g < 0 ? -1 : int(std::lower_bound(ids.begin(), ids.end(), g) - ids.begin());
        };
        // THE FORMAT: meshlet-local (per cluster its vertices in first-use order, three 8-bit locals per triangle).
        dag.clusters.resize(clustersOf[p].size());
        for (size_t k = 0; k < clustersOf[p].size(); ++k) {
            const Cl &x = cl[clustersOf[p][k]];
            MeshClusterDag::Cluster &o = dag.clusters[k];
            o.vertexOffset = quint32(dag.vertices.size());
            o.triangleOffset = quint32(dag.triangles.size() / 3);
            std::vector<unsigned> local;
            for (unsigned v : x.tris) {
                auto it = std::find(local.begin(), local.end(), v);
                const size_t l = size_t(it - local.begin());
                if (it == local.end()) local.push_back(v);
                dag.triangles.push_back(char(quint8(l)));
            }
            for (unsigned v : local)
                dag.vertices.push_back(quint32(v < input.nv ? v - joined.first[p] : appendedId[v - input.nv]));
            o.vertexCount = quint16(local.size());
            o.triangleCount = quint16(x.tris.size() / 3);
            o.group = groupId(x.group);
            o.refined = groupId(x.refined);
            o.centre[0] = x.cull.c.x(); o.centre[1] = x.cull.c.y(); o.centre[2] = x.cull.c.z();
            o.radius = x.cull.r;
        }
    }
    if (appended) *appended = std::move(grown);
    if (stats) {
        stats->clusters = int(cl.size());
        stats->groups = int(groups.size());
        stats->depth = maxDepth;
        stats->levels = level;
        stats->msTotal = msSince(t0);
        if (options.wantRegions) {
            stats->clusterRegions.resize(int(cl.size()));
            for (size_t c = 0; c < cl.size(); ++c)
                stats->clusterRegions[int(c)] = QVector<quint32>(cl[c].region.begin(), cl[c].region.end());
        }
    }
    return true;
}

}   // namespace atomdag
}   // namespace iris
