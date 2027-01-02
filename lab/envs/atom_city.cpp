// atom-city / atom-city-heavy — A CITY OF WELDED MULTI-MATERIAL TOWERS UNDER SEVERAL CASTING LAMPS, 1 M and 5 M triangles
// (ATOM_REWRITE S1), and THE FOUR COUNTS the rebuilt draw side is decided on (`jahlab --env-counts`, row atom.city_counts).
//
// THE GEOMETRY. A grid of blocks 32 m apart (10 x 10; heavy 20 x 25). A block is one TOWER (40 m tall, about 7 m round) and
// one TREE. A tower is ONE CLOSED SURFACE of 96 columns x 50 rings (pilasters 0.35 m, a floor band 0.25 m, 0.03 m of
// roughness, a tapered crown), closed by index round its seam, cut at rings 10 and 40 into THREE MESHES of three
// materials (base, shaft, crown) that share their boundary rings at bit-identical positions: a welded multi-material model.
// Three variants (the seed picks the roughness and the pilasters). A tree is 200 cut-out cards (Builder::cutout, two-sided).
// Eight point lamps on the avenue x = 0, and the environments' one sun: several casting lights over heavy clusters.
//
// THE CLOSED FORMS. A tower: 2 x 96 x 50 quads' triangles + 2 caps x 96 = 9,792. A block: 9,792 + 400 = 10,192. The city:
// blocks x 10,192 + the ground's 2 = 1,019,202 (heavy 5,096,002). A curved, rough surface has no closed form for its CUT: the
// environment is not dollied, and what its counts obey is asserted by atomCityCounts below.
#include "envbuild.h"

#include "document/assets/mesh.h"
#include "document/scenegraph/lightnode.h"
#include "document/scenegraph/meshnode.h"
#include "document/scenegraph/scene.h"
#include "document/scenegraph/scenenode.h"
#include "jahshaka/engine/Mesh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <set>

namespace lab {
namespace envs {

namespace {

constexpr int kColumns = 96, kRings = 50, kPieces = 3, kVariants = 3, kLamps = 8;
constexpr int kPieceRing[kPieces + 1] = { 0, 10, 40, kRings };
constexpr unsigned kTreeCards = 200;
constexpr float kPitch = 32.0f, kTowerHeight = 40.0f;
constexpr unsigned kTowerTriangles = 2u * kColumns * kRings + 2u * kColumns;
constexpr unsigned kBlockTriangles = kTowerTriangles + 2u * kTreeCards;

/// A tower's three pieces. The whole surface is made once (its ring positions and its area-weighted normals), then each
/// piece copies its rings: a boundary ring is the same floats in both pieces.
std::array<Arrays, kPieces> tower(unsigned seed)
{
    Lcg rng(seed);
    const int lobes = rng.irange(6, 10);
    std::vector<iris::Vec3> p(size_t(kRings + 1) * kColumns), n(p.size(), iris::Vec3(0, 0, 0));
    const auto at = [](int r, int c) { return size_t(r) * kColumns + size_t(c % kColumns); };
    for (int r = 0; r <= kRings; ++r)
        for (int c = 0; c < kColumns; ++c) {
            const float phi = 6.28318531f * float(c) / float(kColumns);
            const float crown = std::max(0.0f, float(r - 40) / 10.0f);
            const float radius = (7.0f + 0.35f * std::max(0.0f, std::cos(float(lobes) * phi)) +
                                  0.25f * std::cos(6.28318531f * float(r) / 5.0f) + rng.range(-0.03f, 0.03f)) *
                                 (1.0f - 0.5f * crown * crown);
            p[at(r, c)] = iris::Vec3(radius * std::cos(phi), kTowerHeight * float(r) / float(kRings), radius * std::sin(phi));
        }
    // (r, c), (r + 1, c), (r + 1, c + 1), (r, c + 1) turns outwards: +y then +phi
    const auto quad = [&](int r, int c, const std::function<void(size_t, size_t, size_t)> &tri) {
        const size_t a = at(r, c), b = at(r + 1, c), d = at(r + 1, c + 1), e = at(r, c + 1);
        tri(a, b, d);
        tri(a, d, e);
    };
    for (int r = 0; r < kRings; ++r)
        for (int c = 0; c < kColumns; ++c)
            quad(r, c, [&](size_t i, size_t j, size_t k) {
                const iris::Vec3 f = iris::Vec3::crossProduct(p[j] - p[i], p[k] - p[i]);
                n[i] += f; n[j] += f; n[k] += f;
            });
    std::array<Arrays, kPieces> out;
    for (int piece = 0; piece < kPieces; ++piece) {
        Arrays &a = out[size_t(piece)];
        const int r0 = kPieceRing[piece], r1 = kPieceRing[piece + 1];
        const auto vertex = [&](const iris::Vec3 &pos, const iris::Vec3 &nrm, float u, float v) {
            a.p.insert(a.p.end(), { pos.x(), pos.y(), pos.z() });
            a.n.insert(a.n.end(), { nrm.x(), nrm.y(), nrm.z() });
            a.uv.insert(a.uv.end(), { u, v });
            return unsigned(a.p.size() / 3) - 1u;
        };
        for (int r = r0; r <= r1; ++r)
            for (int c = 0; c < kColumns; ++c)
                vertex(p[at(r, c)], n[at(r, c)].normalized(), 8.0f * float(c) / float(kColumns), 8.0f * float(r) / float(kRings));
        const size_t first = at(r0, 0);
        for (int r = r0; r < r1; ++r)
            for (int c = 0; c < kColumns; ++c)
                quad(r, c, [&](size_t i, size_t j, size_t k) {
                    a.idx.insert(a.idx.end(), { unsigned(i - first), unsigned(j - first), unsigned(k - first) });
                });
        for (int end : { 0, kRings }) {
            if (end != r0 && end != r1) continue;
            const unsigned centre = vertex(iris::Vec3(0, end ? kTowerHeight : 0.0f, 0), iris::Vec3(0, end ? 1.0f : -1.0f, 0), 0.5f, 0.5f);
            for (int c = 0; c < kColumns; ++c) {
                const unsigned x = unsigned(at(end, c) - first), y = unsigned(at(end, c + 1) - first);
                if (end) a.idx.insert(a.idx.end(), { centre, y, x });
                else a.idx.insert(a.idx.end(), { centre, x, y });
            }
        }
    }
    return out;
}

/// The directed edges, by position, of the three pieces together that have no reversed twin: 0 = one closed surface.
size_t openEdges(const std::array<Arrays, kPieces> &pieces)
{
    using Key = std::array<float, 3>;
    std::map<std::pair<Key, Key>, int> edges;
    for (const Arrays &a : pieces) {
        const auto key = [&](unsigned v) { return Key{ a.p[v * 3], a.p[v * 3 + 1], a.p[v * 3 + 2] }; };
        for (size_t t = 0; t + 2 < a.idx.size(); t += 3)
            for (int k = 0; k < 3; ++k) ++edges[{ key(a.idx[t + size_t(k)]), key(a.idx[t + size_t((k + 1) % 3)]) }];
    }
    size_t open = 0;
    for (const auto &e : edges) {
        const auto twin = edges.find({ e.first.second, e.first.first });
        open += e.second != 1 || twin == edges.end();
    }
    return open;
}

unsigned variantSeed(unsigned seed, int v) { return seed * 977u + unsigned(v) * 131u + 7u; }

Built build(const char *name, int columns, int rows, unsigned seed, bool bake)
{
    Builder b(name, seed, bake);
    Lcg rng(seed);
    std::array<std::array<iris::MeshPtr, kPieces>, kVariants> meshes;
    for (int v = 0; v < kVariants; ++v) {
        const std::array<Arrays, kPieces> pieces = tower(variantSeed(seed, v));
        for (int k = 0; k < kPieces; ++k) meshes[size_t(v)][size_t(k)] = b.mesh(pieces[size_t(k)]);
    }
    Arrays cards;
    cardSoup(cards, kTreeCards, 0.4f, 2.0f, iris::Vec3(0, 4.0f, 0), seed * 31u + 1u);
    const iris::MeshPtr tree = b.mesh(cards);
    const iris::PbrMaterialPtr mats[kPieces] = { b.material(0.35f, 0.33f, 0.31f), b.material(0.66f, 0.60f, 0.52f, 0.7f),
                                                 b.material(0.55f, 0.56f, 0.58f, 0.35f, 1.0f) };
    const auto leaves = b.cutout(0.18f, 0.32f, 0.12f, 0.8f, 4);
    const char *const pieceName[kPieces] = { "base", "shaft", "crown" };
    for (int i = 0; i < columns * rows; ++i) {
        const iris::Vec3 pos((float(i % columns) - 0.5f * float(columns - 1)) * kPitch, 0.0f,
                             (float(i / columns) - 0.5f * float(rows - 1)) * kPitch);
        const float yaw = rng.range(0.0f, 360.0f), s = rng.range(0.8f, 1.2f);
        for (int k = 0; k < kPieces; ++k)
            b.instance(meshes[size_t(i % kVariants)][size_t(k)], ("tower-" + std::to_string(i) + "-" + pieceName[k]).c_str(),
                       "subject", pos, yaw, iris::Vec3(s, s, s), mats[k]);
        b.instance(tree, ("tree-" + std::to_string(i)).c_str(), "subject", pos + iris::Vec3(11.0f, 0, 11.0f), yaw,
                   iris::Vec3(1, 1, 1), leaves, true, true);
    }
    const float hx = 0.5f * kPitch * float(columns) + 10.0f, hz = 0.5f * kPitch * float(rows) + 10.0f;
    Arrays ground;
    ground.quad(iris::Vec3(-hx, 0, hz), iris::Vec3(hx, 0, hz), iris::Vec3(hx, 0, -hz), iris::Vec3(-hx, 0, -hz), iris::Vec3(0, 1, 0));
    b.instance(b.mesh(ground), "ground", "ground", iris::Vec3(0, 0, 0), 0.0f,
               iris::Vec3(1, 1, 1), b.material(0.3f, 0.3f, 0.3f), false);
    for (int i = 0; i < kLamps; ++i) {
        auto lamp = iris::LightNode::create();
        lamp->setLightType(iris::LightType::Point);
        lamp->setName("lamp-" + std::to_string(i));
        b.built().doc->getRootNode()->addChild(lamp);
        lamp->setLocalPos(iris::Vec3(0, 6.0f, (float(i) - 0.5f * float(kLamps - 1)) * kPitch));
        lamp->setPropertyValue("intensity", kFixtureLampIntensity);
        lamp->setPropertyValue("distance", 40.0f);
    }
    return b.finish();
}

Built buildCity(unsigned seed, bool bake) { return build("atom-city", 10, 10, seed, bake); }
Built buildHeavy(unsigned seed, bool bake) { return build("atom-city-heavy", 20, 25, seed, bake); }

/// The avenue's near end, `d` metres back, looking down it.
template<int Rows> void stop(double d, iris::Vec3 &eye, iris::Vec3 &target)
{
    eye = iris::Vec3(0, 12.0f, 0.5f * kPitch * float(Rows) + float(d));
    target = iris::Vec3(0, 12.0f, 0);
}

double cityTriangles(const Built &b)
{
    double blocks = 0.0;
    for (const Object &o : b.objects) blocks += o.name.endsWith("-shaft") ? 1.0 : 0.0;
    return blocks * double(kBlockTriangles) + 2.0;
}

std::vector<Prediction> expect(const Built &b, const Optics &)
{
    return { { "level0Triangles", cityTriangles(b), "blocks x (2 x 96 x 50 + 2 x 96 + 400) + 2: authored, at every distance", {} } };
}

std::string describe()
{
    return "atom-city / atom-city-heavy: 100 / 500 blocks 32 m apart, each a 9,792-triangle tower welded from three "
           "meshes of three materials and a 200-card cut-out tree, under eight point lamps and the sun: 1,019,202 / "
           "5,096,002 triangles. Its laws are the counts' (`--env-counts`): the cut's triangles at 4 / 3 / 2 / 1 px, the eye "
           "pair's over-spend, the cluster list's bound, the vertex runs of the two draw forms.";
}

// ---- THE FOUR COUNTS -----------------------------------------------------------------------------------------------
using namespace jahshaka::engine;

/// One eye or the desktop: its eye point and its lens's tangents; the head looks down -Z or along its heading.
struct Camera { float eye[3] = {}; float tanX = 1.0f, tanY = 1.0f, height = 1.0f; iris::Vec3 right, up, forward; };

struct CityMesh { MeshData data; std::vector<unsigned> uniqueVertices; size_t leaves = 0; };
struct CityItem { const CityMesh *mesh = nullptr; ClusterCutView view; };

ClusterCutView viewOf(const CityItem &item, const Camera &c, float tolerance)
{
    ClusterCutView v = item.view;
    std::memcpy(v.eye, c.eye, sizeof v.eye);
    v.axis[0] = c.forward.x(); v.axis[1] = c.forward.y(); v.axis[2] = c.forward.z();
    v.tolerance = tolerance;
    v.projScaleY = 1.0f / c.tanY;
    v.viewportHeight = c.height;
    v.cullPlanes = true;
    const iris::Vec3 eye(c.eye[0], c.eye[1], c.eye[2]);
    const iris::Vec3 side[4] = { c.forward * c.tanX + c.right, c.forward * c.tanX - c.right,
                                 c.forward * c.tanY + c.up, c.forward * c.tanY - c.up };
    for (int i = 0; i < 4; ++i) {
        const iris::Vec3 n = side[i].normalized();
        const float p[4] = { n.x(), n.y(), n.z(), -iris::Vec3::dotProduct(n, eye) };
        std::memcpy(v.planes[i], p, sizeof p);
    }
    return v;
}

/// A cut's sums inside the camera's frustum; `whole` = its triangles everywhere. THE ORDER LAWS READ `whole`: a finer cut never
/// has fewer triangles, but its smaller clusters may leave a frustum a coarser one still touches.
struct Sum { unsigned long long whole = 0, triangles = 0, clusters = 0, uniqueVertices = 0; };
void add(Sum &s, const CityMesh &m, unsigned c)
{
    s.triangles += m.data.clusters[c].indexCount / 3u;
    ++s.clusters;
    s.uniqueVertices += m.uniqueVertices[c];
}

/// One camera's own cut. `grow`: metres added to every group's sphere (the pair's upper bound).
Sum cutOf(const std::vector<CityItem> &items, const Camera &c, float tolerance, float grow = 0.0f)
{
    Sum s;
    std::vector<unsigned> cut;
    std::vector<MeshClusterGroup> grown;
    for (const CityItem &it : items) {
        ClusterCutView v = viewOf(it, c, tolerance);
        v.cullPlanes = false;
        const std::vector<MeshClusterGroup> *groups = &it.mesh->data.clusterGroups;
        if (grow > 0.0f) {
            grown = *groups;
            for (MeshClusterGroup &g : grown) g.radius += grow / v.scale;
            groups = &grown;
        }
        s.whole += clusterCut(*groups, it.mesh->data.clusters, v, cut);
        v.cullPlanes = true;
        for (unsigned k : cut)
            if (clusterInFrustum(it.mesh->data.clusters[k], v)) add(s, *it.mesh, k);
    }
    return s;
}

/// THE PAIR's ONE CUT (the plan § 2.1): a group is affordable only if BOTH eyes afford it; the list holds a cluster
/// inside EITHER eye's side planes; `eyes[e]` = what eye e sees of it.
struct PairSum { Sum list, eyes[2]; };
PairSum pairCutOf(const std::vector<CityItem> &items, const Camera (&c)[2], float tolerance)
{
    PairSum s;
    std::vector<unsigned> cut;
    std::vector<unsigned char> affordable;
    for (const CityItem &it : items) {
        const ClusterCutView v[2] = { viewOf(it, c[0], tolerance), viewOf(it, c[1], tolerance) };
        const MeshData &d = it.mesh->data;
        affordable.resize(d.clusterGroups.size());
        for (size_t g = 0; g < affordable.size(); ++g)
            affordable[g] = clusterGroupVerdict(d.clusterGroups[g], v[0]) && clusterGroupVerdict(d.clusterGroups[g], v[1]);
        s.list.whole += clusterCutFromAffordable(d.clusters, affordable, cut);
        for (unsigned k : cut) {
            const bool in[2] = { clusterInFrustum(d.clusters[k], v[0]), clusterInFrustum(d.clusters[k], v[1]) };
            if (in[0] || in[1]) add(s.list, *it.mesh, k);
            for (int e = 0; e < 2; ++e)
                if (in[e]) add(s.eyes[e], *it.mesh, k);
        }
    }
    return s;
}

Camera cameraAt(const iris::Vec3 &eye, const iris::Vec3 &target, float tanX, float tanY, float height, float aside)
{
    Camera c;
    c.forward = (target - eye).normalized();
    c.right = iris::Vec3::crossProduct(c.forward, iris::Vec3(0, 1, 0)).normalized();
    c.up = iris::Vec3::crossProduct(c.right, c.forward);
    const iris::Vec3 p = eye + c.right * aside;
    c.eye[0] = p.x(); c.eye[1] = p.y(); c.eye[2] = p.z();
    c.tanX = tanX; c.tanY = tanY; c.height = height;
    return c;
}

int gBad = 0;
void law(bool ok, const std::string &what)
{
    if (ok) return;
    std::printf("FAIL: %s\n", what.c_str());
    ++gBad;
}

/// One head's pair at 1 px: its list, and what each eye draws over ITS OWN cut (a fraction). Both eyes' laws judged here.
struct PairReading { Sum list; double over[2] = {}; };
PairReading readPair(const std::vector<CityItem> &items, const iris::Vec3 &eye, const iris::Vec3 &target, const std::string &at)
{
    constexpr float kIpd = 0.064f, kTanX = 1.0f, kTanY = kTanX * 1188.0f / 1080.0f;   // an eye of 1080 x 1188, 90 degrees wide
    const Camera eyes[2] = { cameraAt(eye, target, kTanX, kTanY, 1188.0f, -0.5f * kIpd),
                             cameraAt(eye, target, kTanX, kTanY, 1188.0f, 0.5f * kIpd) };
    const PairSum pair = pairCutOf(items, eyes, 1.0f);
    PairReading r;
    r.list = pair.list;
    for (int e = 0; e < 2; ++e) {
        const Sum own = cutOf(items, eyes[e], 1.0f);
        law(pair.list.whole >= own.whole, at + ": the pair's cut is coarser than an eye's own");
        r.over[e] = double(pair.eyes[e].triangles) / double(std::max(1ull, own.triangles)) - 1.0;
        // the other eye stands kIpd away on a parallel axis: seen from it, a group's sphere is this eye's moved by kIpd,
        // which lies inside this eye's grown by kIpd; the rule's least depth and least cosine over a sphere are never more
        // than over one inside it (+ 0.1 mm, the float's own at this city's size)
        law(pair.list.whole <= cutOf(items, eyes[e], 1.0f, kIpd + 1e-4f).whole,
            at + ": the pair spends more than the eye distance explains");
    }
    return r;
}

void countCity(const Env &env, unsigned seed)
{
    constexpr float kDeskTanY = 0.41421356f;   // 45 degrees at 1080 rows
    const Built b = env.build(seed, true);
    std::map<iris::Mesh *, CityMesh> meshes;
    std::vector<CityItem> items;
    for (const iris::SceneNodePtr &n : b.doc->getRootNode()->children()) {
        if (n->getSceneNodeType() != iris::SceneNodeType::Mesh) continue;
        iris::Mesh *m = std::static_pointer_cast<iris::MeshNode>(n)->getMesh().get();
        CityMesh &cm = meshes[m];
        if (cm.data.indices.empty()) {
            law(engineMesh(m, cm.data), std::string(env.name) + ": a mesh has no engine data");
            MeshData &d = cm.data;
            if (d.clusters.empty()) {   // the ground: two triangles, no DAG - the GPU scene's flat one (one leaf, a terminal group)
                d.clusterIndices = d.indices;
                MeshCluster leaf;
                leaf.indexCount = unsigned(d.indices.size());
                leaf.group = 0;
                for (size_t i = 0; i + 2 < d.positions.size(); i += 3)
                    leaf.radius = std::max(leaf.radius, iris::Vec3(d.positions[i], d.positions[i + 1], d.positions[i + 2]).length());
                d.clusters.push_back(leaf);
                MeshClusterGroup top;
                top.error = 3.4e38f;
                d.clusterGroups.push_back(top);
            }
            for (const MeshCluster &c : d.clusters) {
                const auto first = d.clusterIndices.begin() + c.firstIndex;
                cm.uniqueVertices.push_back(unsigned(std::set<unsigned>(first, first + c.indexCount).size()));
                cm.leaves += c.refined < 0;
            }
        }
        CityItem it;
        it.mesh = &cm;
        const iris::Mat4 w = n->getGlobalTransform();
        float s2 = 0.0f;
        for (int k = 0; k < 3; ++k) {
            float column = 0.0f;
            for (int r = 0; r < 3; ++r) column += w(r, k) * w(r, k);
            s2 = std::max(s2, column);
            for (int j = 0; j < 4; ++j) it.view.worldRow[k][j] = w(k, j);
        }
        it.view.scale = std::sqrt(s2);
        items.push_back(it);
    }
    // THE LIST's BOUND: the scene's leaf clusters, known at the commit; the cut that affords nothing draws exactly them.
    unsigned long long authored = 0, bound = 0;
    for (const CityItem &it : items) {
        authored += it.mesh->data.triangleCount();
        bound += it.mesh->leaves;
        std::vector<unsigned> cut;
        const size_t tris = clusterCut(it.mesh->data.clusterGroups, it.mesh->data.clusters, it.view, cut);
        law(tris == it.mesh->data.triangleCount() && cut.size() == it.mesh->leaves,
            std::string(env.name) + ": the cut at tolerance 0 is not the mesh's leaf clusters");
    }
    law(double(authored) == cityTriangles(b), std::string(env.name) + ": authored triangles off their closed form");
    law(authored == b.triangles && bound * 128u >= authored, std::string(env.name) + ": the leaves do not hold level 0");
    std::printf("CITY %s: %llu triangles, %zu instances, %zu lamps + the sun; THE LIST's BOUND %llu clusters = %.3f MB a view\n",
                env.name, authored, items.size(), size_t(kLamps), bound, double(bound) * 8.0 / 1048576.0);
    std::vector<std::pair<std::string, std::pair<iris::Vec3, iris::Vec3>>> poses = {
        { "street", { iris::Vec3(0, 1.7f, 0), iris::Vec3(0, 1.7f, -10.0f) } } };
    for (double d : stops()) {
        std::pair<iris::Vec3, iris::Vec3> p;
        env.stop(d, p.first, p.second);
        poses.push_back({ "d" + std::to_string(int(d)), p });
    }
    for (const auto &pose : poses) {
        const std::string at = std::string(env.name) + " " + pose.first;
        const iris::Vec3 eye = pose.second.first, target = pose.second.second;
        const Camera desk = cameraAt(eye, target, kDeskTanY * 16.0f / 9.0f, kDeskTanY, 1080.0f, 0.0f);
        Sum px[5];
        for (int t = 1; t <= 4; ++t) {
            px[t] = cutOf(items, desk, float(t));
            law(t == 1 || px[t].whole <= px[t - 1].whole, at + ": more triangles at a looser pixel");
            law(px[t].clusters <= bound, at + ": a cut past the list's bound");
        }
        // one pixel of a frame of half the rows is two pixels of this one: the same arithmetic, a power of two apart
        Camera half = desk;
        half.height = 540.0f;
        law(cutOf(items, half, 1.0f).triangles == px[2].triangles, at + ": 2 px at 1080 rows is not 1 px at 540");
        const unsigned long long runs = px[1].clusters * 384u, indexed = px[1].uniqueVertices;
        law(runs >= 3u * px[1].triangles && indexed <= 3u * px[1].triangles, at + ": the vertex runs' order");
        std::printf("CITY %s DESKTOP 1920x1080: cut triangles at 4/3/2/1 px %llu %llu %llu %llu (1 px is %.2fx 4 px); at 1 px %llu "
                    "clusters, vertex runs: instanced %llu (%.2f a triangle), indexed %llu (%.2f)\n", at.c_str(), px[4].triangles,
                    px[3].triangles, px[2].triangles, px[1].triangles, double(px[1].triangles) / double(std::max(1ull, px[4].triangles)),
                    px[1].clusters, runs, double(runs) / double(std::max(1ull, px[1].triangles)), indexed,
                    double(indexed) / double(std::max(1ull, px[1].triangles)));
        const PairReading p = readPair(items, eye, target, at);
        law(p.list.clusters <= bound, at + ": the pair's list past its bound");
        std::printf("CITY %s PAIR 2 x 1080x1188: the list %llu triangles, %llu clusters; over-spend left %.3f %%, right %.3f %%\n",
                    at.c_str(), p.list.triangles, p.list.clusters, 100.0 * p.over[0], 100.0 * p.over[1]);
    }
    // THE OVER-SPEND ALONG A HEAD's PATH: a verdict differs between the eyes only within a hair of a group's threshold, so one
    // pose mostly reads 0; 24 heads a path read how often and how much. Two rings round the shaft nearest the middle, 1 m and
    // 5 m off its widest wall, looking at it; then the avenue, 0.7 m a step.
    const CityItem *near = nullptr;
    const auto off = [](const CityItem &it) { return std::hypot(it.view.worldRow[0][3], it.view.worldRow[2][3]); };
    for (const CityItem &it : items)
        if (it.mesh->data.triangleCount() == 2u * kColumns * (kPieceRing[2] - kPieceRing[1]) && (!near || off(it) < off(*near)))
            near = &it;
    const float wall = 7.63f * near->view.scale;
    double most = 0.0;
    for (int path = 0; path < 3; ++path) {
        const char *const name = path == 0 ? "ring 1 m" : path == 1 ? "ring 5 m" : "avenue";
        constexpr int kHeads = 24;
        double mean = 0.0, worst = 0.0;
        int differ = 0;
        for (int i = 0; i < kHeads; ++i) {
            const float phi = 6.28318531f * float(i) / float(kHeads), ring = wall + (path == 0 ? 1.0f : 5.0f);
            const iris::Vec3 centre(near->view.worldRow[0][3], 1.7f, near->view.worldRow[2][3]);
            const iris::Vec3 eye = path < 2 ? centre + iris::Vec3(ring * std::cos(phi), 0, ring * std::sin(phi))
                                            : iris::Vec3(0, 1.7f, -0.7f * float(i));
            const PairReading p = readPair(items, eye, path < 2 ? centre : eye + iris::Vec3(0, 0, -10.0f),
                                           std::string(env.name) + " " + name + " head " + std::to_string(i));
            for (double o : p.over) {
                mean += o / (2.0 * kHeads);
                worst = std::max(worst, o);
                differ += o != 0.0;
            }
        }
        most = std::max(most, worst);
        std::printf("CITY %s PAIR over %d heads, %s: over-spend mean %.3f %%, worst eye %.3f %%; %d of %d eyes differ\n", env.name,
                    kHeads, name, 100.0 * mean, 100.0 * worst, differ, 2 * kHeads);
    }
    law(most > 0.0, std::string(env.name) + ": no head of the three paths parts the eyes' cuts (the pair's laws are vacuous)");
}

}   // namespace

Env atomCity() { return Env{ "atom-city", describe, buildCity, stop<10>, expect, 1200.0f, false }; }
Env atomCityHeavy() { return Env{ "atom-city-heavy", describe, buildHeavy, stop<25>, expect, 2000.0f, false }; }

int atomCityCounts(unsigned seed)
{
    gBad = 0;
    for (int v = 0; v < kVariants; ++v) {
        std::array<Arrays, kPieces> pieces = tower(variantSeed(seed, v));
        unsigned triangles = 0;
        for (const Arrays &a : pieces) triangles += a.triangles();
        law(triangles == kTowerTriangles, "a tower is not 2 x 96 x 50 + 2 x 96 triangles");
        law(openEdges(pieces) == 0, "a tower's three pieces do not weld into one closed surface");
        pieces[1].p[1] += 0.001f;   // the control: one seam vertex of the shaft moved 1 mm
        law(openEdges(pieces) > 0, "the control: a seam vertex moved 1 mm still reads closed");
    }
    countCity(atomCity(), seed);
    countCity(atomCityHeavy(), seed);
    std::printf("atom.city_counts: %s (%d laws red)\n", gBad ? "FAIL" : "PASS", gBad);
    return gBad ? 1 : 0;
}

}   // namespace envs
}   // namespace lab
