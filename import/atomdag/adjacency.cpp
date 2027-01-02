/**************************************************************************
This file is part of IrisGL
http://www.irisgl.org
Copyright (c) 2016-2026 EXEDOS LLC (www.exedos.com)

This is free software: you may copy, redistribute
and/or modify it under the terms of the MIT License

For more information see the LICENSE file
*************************************************************************/

#include "import/atomdag/adjacency.h"

#include "meshoptimizer.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace iris
{
namespace atomdag
{

std::vector<unsigned> weldByPosition(const MeshView &mesh)
{
    // ±0 folded (Nanite's HashPosition): the canonical copy is what meshoptimizer's exact position remap reads.
    std::vector<float> canon(mesh.nv * 3);
    for (size_t v = 0; v < mesh.nv; ++v)
        for (int k = 0; k < 3; ++k) {
            const float f = mesh.positions[v * size_t(mesh.posComps) + size_t(k)];
            canon[v * 3 + size_t(k)] = f == 0.0f ? 0.0f : f;
        }
    std::vector<unsigned> weld(mesh.nv);
    meshopt_generatePositionRemap(weld.data(), canon.data(), mesh.nv, sizeof(float) * 3);
    return weld;
}

std::vector<std::vector<size_t>> weldedSets(const std::vector<Part> &meshes)
{
    std::vector<float> positions;
    std::vector<size_t> first;
    for (const Part &m : meshes) {
        first.push_back(positions.size() / 3);
        for (size_t v = 0; v < m.view.nv; ++v) {
            const Vec3 p = m.view.position(unsigned(v));
            positions.insert(positions.end(), { p.x(), p.y(), p.z() });
        }
    }
    MeshView all;
    all.positions = positions.data();
    all.nv = positions.size() / 3;
    const std::vector<unsigned> weld = weldByPosition(all);

    using At = std::pair<unsigned, unsigned>;                    // (weld id, mesh)
    std::vector<At> uses, border;
    std::vector<std::pair<std::uint64_t, unsigned>> open;        // (directed edge, mesh)
    for (size_t m = 0; m < meshes.size(); ++m) {
        std::vector<unsigned> tris(meshes[m].base);
        for (unsigned &v : tris) {
            v += unsigned(first[m]);
            uses.push_back({ weld[v], unsigned(m) });
        }
        EdgeTable table;
        table.build(tris.data(), tris.size() / 3, weld);
        for (const EdgeTable::Edge &e : table.edges) {
            const unsigned wa = unsigned(e.key >> 32), wb = unsigned(e.key & 0xffffffffu);
            bool twinned = false;
            table.forTwins(wa, wb, [&](unsigned, unsigned) { twinned = true; });
            if (twinned) continue;
            open.push_back({ e.key, unsigned(m) });
            border.push_back({ wa, unsigned(m) });
            border.push_back({ wb, unsigned(m) });
        }
    }
    const auto unique = [](auto &v) { std::sort(v.begin(), v.end()); v.erase(std::unique(v.begin(), v.end()), v.end()); };
    unique(uses);
    unique(border);
    unique(open);

    std::set<At> meet, apart;   // mesh pairs, the lower first
    for (const auto &e : open) {
        const std::uint64_t twin = edgeKey(unsigned(e.first & 0xffffffffu), unsigned(e.first >> 32));
        for (auto it = std::lower_bound(open.begin(), open.end(), std::make_pair(twin, 0u));
             it != open.end() && it->first == twin; ++it)
            if (e.second < it->second) meet.insert({ e.second, it->second });
    }
    const auto onBorder = [&](const At &at) { return std::binary_search(border.begin(), border.end(), at); };
    for (size_t i = 0; i < uses.size();) {
        size_t j = i;
        while (j < uses.size() && uses[j].first == uses[i].first) ++j;
        for (size_t a = i; a < j; ++a)
            for (size_t b = a + 1; b < j; ++b)
                if (!onBorder(uses[a]) || !onBorder(uses[b])) apart.insert({ uses[a].second, uses[b].second });
        i = j;
    }

    std::vector<size_t> parent(meshes.size());
    for (size_t m = 0; m < parent.size(); ++m) parent[m] = m;
    const auto root = [&](size_t x) { while (parent[x] != x) x = parent[x] = parent[parent[x]]; return x; };
    for (const At &p : meet) {
        if (apart.count(p)) continue;
        const size_t a = root(p.first), b = root(p.second);
        parent[std::max(a, b)] = std::min(a, b);
    }
    std::vector<std::vector<size_t>> sets;
    std::vector<size_t> setOf(meshes.size());
    for (size_t m = 0; m < meshes.size(); ++m) {
        if (root(m) == m) { setOf[m] = sets.size(); sets.emplace_back(); }
        sets[setOf[root(m)]].push_back(m);
    }
    return sets;
}

Islands findIslands(const float *positions, int posComps, size_t nv, const std::vector<unsigned> &base)
{
    MeshView view;
    view.positions = positions;
    view.posComps = posComps;
    view.nv = nv;
    return findIslands(weldByPosition(view), positions, posComps, nv, base);
}

Islands findIslands(const std::vector<unsigned> &weld, const float *positions, int posComps, size_t nv,
                    const std::vector<unsigned> &base)
{
    // ONE POSITION CLASS FOR EVERY RULE (the stage-1 read's finding 2): the islands are unions over the adjacency's own
    // weld ids (+-0 folded), so a mirrored seam at x = +-0 is one surface to D1 AND one island to the cap and drop rules.
    Islands is;
    const std::vector<unsigned> &remap = weld;
    std::vector<unsigned> parent(nv);
    for (size_t v = 0; v < nv; ++v) parent[v] = unsigned(v);
    const auto root = [&](unsigned x) {
        while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; }
        return x;
    };
    for (size_t t = 0; t < base.size() / 3; ++t) {
        const unsigned a = root(remap[base[t * 3]]);
        for (int k = 1; k < 3; ++k) {
            const unsigned b = root(remap[base[t * 3 + size_t(k)]]);
            if (a != b) parent[b] = a;
        }
    }
    // Numbered in first-use order of the index list: deterministic.
    constexpr unsigned kNone = std::numeric_limits<unsigned>::max();
    std::vector<unsigned> idOfRoot(nv, kNone);
    std::vector<Vec3> lo, hi;
    is.compOf.assign(nv, kNone);
    for (unsigned v : base) {
        const unsigned r = root(remap[v]);
        if (idOfRoot[r] == kNone) {
            idOfRoot[r] = unsigned(lo.size());
            lo.emplace_back(FLT_MAX, FLT_MAX, FLT_MAX);
            hi.emplace_back(-FLT_MAX, -FLT_MAX, -FLT_MAX);
        }
        const unsigned c = idOfRoot[r];
        is.compOf[v] = c;
        const float *p = positions + size_t(v) * size_t(posComps);
        lo[c] = Vec3(std::min(lo[c].x(), p[0]), std::min(lo[c].y(), p[1]), std::min(lo[c].z(), p[2]));
        hi[c] = Vec3(std::max(hi[c].x(), p[0]), std::max(hi[c].y(), p[1]), std::max(hi[c].z(), p[2]));
    }
    const size_t n = lo.size();
    is.extent.resize(n);
    for (size_t c = 0; c < n; ++c) is.extent[c] = (hi[c] - lo[c]).length();
    is.triangles.assign(n, 0);
    for (size_t t = 0; t < base.size() / 3; ++t) ++is.triangles[is.compOf[base[t * 3]]];
    is.capOf.assign(nv, std::numeric_limits<float>::infinity());
    is.vertStart.assign(n + 1, 0);
    for (size_t v = 0; v < nv; ++v)
        if (is.compOf[v] != kNone) { is.capOf[v] = is.extent[is.compOf[v]]; ++is.vertStart[is.compOf[v] + 1]; }
    for (size_t c = 0; c < n; ++c) is.vertStart[c + 1] += is.vertStart[c];
    is.verts.resize(is.vertStart[n]);
    std::vector<unsigned> fill(is.vertStart.begin(), is.vertStart.end() - 1);
    for (size_t v = 0; v < nv; ++v)
        if (is.compOf[v] != kNone) is.verts[fill[is.compOf[v]]++] = unsigned(v);
    return is;
}

void EdgeTable::build(const unsigned *tris, size_t triCount, const std::vector<unsigned> &weld)
{
    edges.clear();
    edges.reserve(triCount * 3);
    for (size_t t = 0; t < triCount; ++t)
        for (unsigned k = 0; k < 3; ++k) {
            const unsigned wa = weld[tris[t * 3 + k]], wb = weld[tris[t * 3 + (k + 1) % 3]];
            if (wa == wb) continue;
            edges.push_back({ edgeKey(wa, wb), unsigned(t), k });
        }
    std::sort(edges.begin(), edges.end());
}

Graph makeGraph(size_t nodes, const EdgeList &edges, std::vector<Vec3> centres)
{
    Graph g;
    g.centre = std::move(centres);
    struct Half { unsigned a = 0, b = 0; int w = 0; };
    std::vector<Half> h;
    h.reserve(edges.list.size() * 2);
    for (const EdgeList::E &e : edges.list) {
        h.push_back({ e.a, e.b, e.w });
        h.push_back({ e.b, e.a, e.w });
    }
    std::sort(h.begin(), h.end(), [](const Half &l, const Half &r) { return l.a != r.a ? l.a < r.a : l.b < r.b; });
    g.start.assign(nodes + 1, 0u);
    g.adj.reserve(h.size());
    g.w.reserve(h.size());
    for (size_t i = 0; i < h.size();) {
        size_t j = i;
        int w = 0;
        while (j < h.size() && h[j].a == h[i].a && h[j].b == h[i].b) w += h[j++].w;
        g.adj.push_back(h[i].b);
        g.w.push_back(w);
        ++g.start[size_t(h[i].a) + 1];
        i = j;
    }
    for (size_t n = 0; n < nodes; ++n) g.start[n + 1] += g.start[n];
    return g;
}

void addLocalityLinks(const std::vector<Vec3> &centres, const std::vector<unsigned> &islandOf, int weight,
                      EdgeList &edges)
{
    const size_t n = centres.size();
    if (n < 2) return;
    std::vector<float> pts(n * 3);
    for (size_t i = 0; i < n; ++i) { pts[i * 3] = centres[i].x(); pts[i * 3 + 1] = centres[i].y(); pts[i * 3 + 2] = centres[i].z(); }
    std::vector<unsigned> remap(n);
    meshopt_spatialSortRemap(remap.data(), pts.data(), n, sizeof(float) * 3);
    std::vector<unsigned> order(n);
    for (size_t i = 0; i < n; ++i) order[remap[i]] = unsigned(i);
    // Runs of one island along the curve: only a node in a SHORT run (< 128) looks for links (Nanite's rule: a
    // large connected surface needs none, its adjacency holds it together).
    std::vector<unsigned> runLength(n, 0u);
    for (size_t i = 0; i < n;) {
        size_t j = i;
        while (j < n && islandOf[order[j]] == islandOf[order[i]]) ++j;
        for (size_t k = i; k < j; ++k) runLength[k] = unsigned(j - i);
        i = j;
    }
    constexpr int kSearch = 16;
    constexpr size_t kMaxLinks = 5;
    std::vector<std::pair<float, unsigned>> near;
    for (size_t i = 0; i < n; ++i) {
        if (runLength[i] >= 128u) continue;
        const unsigned a = order[i];
        near.clear();
        const size_t lo = i >= size_t(kSearch) ? i - size_t(kSearch) : 0, hi = std::min(n, i + size_t(kSearch) + 1);
        for (size_t j = lo; j < hi; ++j) {
            const unsigned b = order[j];
            if (j == i || islandOf[b] == islandOf[a]) continue;
            near.push_back({ (centres[b] - centres[a]).lengthSquared(), b });
        }
        std::sort(near.begin(), near.end());
        for (size_t k = 0; k < near.size() && k < kMaxLinks; ++k) edges.add(a, near[k].second, weight);
    }
}

}   // namespace atomdag
}   // namespace iris
