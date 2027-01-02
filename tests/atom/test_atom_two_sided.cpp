// atom.two_sided (ATOM_REWRITE G2, a row ahead of the rebuild; the laws of ATOM-TWO-SIDED-1's row, archived) - A TWO-SIDED
// ITEM RIDES ATOM, AND ITS BACK IS DRAWN, LIT AND CASTS. A closed sphere and an OPEN plane, both two-sided (the NODE's face
// cull), over a one-sided floor, the sun from the plane's front side.
//   (a) THE ROUTE: the three are Atom items, two of them two-sided; a front-culled node is not one, and comes back;
//   (b) THE PICTURE, from the front and from behind, against the same frame through stock PBS (the split's door shut), over
//       each object's inner pixels: mean <= 1 code, at most 0.5 % of them over 8 (the archived row's bar, unmoved); from
//       behind the plane is there, and darker than its sunlit front (the normal turned to the eye);
//   (c) THE CLOSED SPHERE's IDS equal its back-culled ones word for word: no back face wins the depth test;
//   (d) THE SHADOW: turned either way to the sun the plane casts the same shadow within 5 %; CONTROL: back-culled with its
//       back to the sun it casts none; its sunlit front reads the back-culled one's to a code (no new acne).
// Every picture is read after kSettle frames and again a frame later: the two agree to a code or the row says so.
#include "atom_fixture.h"
#include "../support/clustermesh.h"

#include "EnginePrivate.h"
#include "GpuScene.h"
#include "HlmsAtom.h"
#include "jahshaka/engine/Atom.h"
#include "jahshaka/engine/GiModes.h"
#include "jahshaka/engine/GiParams.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace jahshaka::engine;
using jahshaka::engine::detail::AtomId;
using jahshaka::engine::detail::OgreScene;

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("ok: "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    else { std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); ++failures; } } while (0)

namespace {

constexpr unsigned kW = 960, kH = 540;
constexpr int kSettle = 8;
using Mask = std::vector<uint8_t>;

/// An open square in the XY plane, 8 x 8 quads, its front (normal) +Z.
MeshData openPlane(float size)
{
    MeshData d;
    const unsigned n = 8;
    for (unsigned j = 0; j <= n; ++j)
        for (unsigned i = 0; i <= n; ++i) {
            const float u = float(i) / float(n), v = float(j) / float(n);
            d.positions.insert(d.positions.end(), { (u - 0.5f) * size, (v - 0.5f) * size, 0.0f });
            d.normals.insert(d.normals.end(), { 0.0f, 0.0f, 1.0f });
            d.uvs.insert(d.uvs.end(), { u, v });
        }
    for (unsigned j = 0; j < n; ++j)
        for (unsigned i = 0; i < n; ++i) {
            const unsigned a = j * (n + 1) + i, c = a + n + 1;
            d.indices.insert(d.indices.end(), { a, a + 1, c, a + 1, c + 1, c });   // counter-clockwise seen from +Z
        }
    return d;
}

int codeDiff(const Image &a, const Image &b, size_t p)
{
    int m = 0;
    for (size_t c = 0; c < 3; ++c) m = std::max(m, std::abs(int(a.rgba[p * 4 + c]) - int(b.rgba[p * 4 + c])));
    return m;
}
double luma(const Image &i, size_t p) { return 0.2126 * i.rgba[p * 4] + 0.7152 * i.rgba[p * 4 + 1] + 0.0722 * i.rgba[p * 4 + 2]; }

struct Stat { size_t n = 0, beyond = 0; double mean = 0.0; int worst = 0; };
/// Over the mask's inner pixels (its four neighbours in it too: an edge pixel is the rasteriser's tie, not the shading).
Stat compare(const Image &a, const Image &b, const Mask &m)
{
    Stat s;
    for (size_t p = kW; p + kW < m.size(); ++p) {
        if (!m[p] || !m[p - 1] || !m[p + 1] || !m[p - kW] || !m[p + kW]) continue;
        const int d = codeDiff(a, b, p);
        ++s.n;
        s.mean += d;
        s.worst = std::max(s.worst, d);
        s.beyond += d > 8;
    }
    if (s.n) s.mean /= double(s.n);
    return s;
}
bool within(const Stat &s) { return s.n > 5000u && s.mean <= 1.0 && double(s.beyond) <= 0.005 * double(s.n); }

}  // namespace

int main()
{
    std::printf("== atom.two_sided: a two-sided item on Atom\n");
    atomfix::Rig r;
    if (!atomfix::boot(r, "test-atom-two-sided-ogre.log", { atomfix::sized(atomfix::kCentre, kW, kH) })) {
        std::printf("FAIL: boot: %s\n", r.error.c_str());
        return 1;
    }
    Engine *e = r.engine.get();
    Scene *s = r.scene;
    View *v = r.views[0].view;
    auto *os = static_cast<OgreScene *>(s);
    v->setShadows(true);
    GiParams gi;
    gi.mode = GiMode::Off;
    s->setGlobalIllumination(gi);
    s->setAmbient(Colour(0.10f, 0.11f, 0.13f), Colour(0.05f, 0.05f, 0.05f));
    const auto item = [&](const MeshData &d, const Colour &albedo, const Vec3 &p, FaceCull cull) {
        PbrParams pp;
        pp.albedo = albedo;
        pp.roughness = 0.45f;
        const NodeId n = s->createNode();
        s->attachMesh(n, s->createMesh(d), s->createPbrMaterial(pp));
        enginetest::setNodePosition(s, n, p);
        s->setNodeFaceCull(n, cull);
        return n;
    };
    const clustermesh::Mesh ball = clustermesh::closedSphere(48, 24, 0.6f);
    MeshData sphereData;
    sphereData.positions = ball.positions;
    sphereData.normals = ball.normals;
    sphereData.uvs = ball.uvs;
    sphereData.indices.assign(ball.indices.begin(), ball.indices.end());
    const NodeId sphere = item(sphereData, Colour(0.70f, 0.55f, 0.35f), Vec3(-1.3f, 0.8f, 0.0f), FaceCull::TwoSided);
    const NodeId plane = item(openPlane(1.6f), Colour(0.35f, 0.60f, 0.70f), Vec3(1.2f, 1.0f, 0.0f), FaceCull::TwoSided);
    MeshData g;
    g.positions = { -20, 0, -20, 20, 0, -20, 20, 0, 20, -20, 0, 20 };
    g.normals = { 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0 };
    g.uvs = { 0, 0, 1, 0, 1, 1, 0, 1 };
    g.indices = { 0, 2, 1, 0, 3, 2 };
    const NodeId floor = item(g, Colour(0.55f, 0.55f, 0.55f), Vec3(0, 0, 0), FaceCull::Back);
    enginetest::addDirectionalLight(s, Vec3(-0.25f, -0.80f, -0.55f), 2.2f);

    unsigned unsettled = 0;
    const auto shot = [&] {
        Image a, b;
        enginetest::frames(e, kSettle);
        const bool ra = v->readPixels(a);
        enginetest::frames(e, 1);
        const bool rb = v->readPixels(b);
        int worst = ra && rb ? 0 : 255;
        for (size_t p = 0; ra && rb && p < size_t(kW) * kH; ++p) worst = std::max(worst, codeDiff(a, b, p));
        unsettled += worst > 1;
        return b;
    };
    const auto slotOf = [&](NodeId n) {
        os->ensureGpuScene(false);
        for (unsigned k = 0; k < os->gpuScene().slotCount(); ++k)
            if (os->nodeOfGpuKey(os->gpuScene().entry(k).ids[0]) == n) return k;
        return ~0u;
    };
    const auto maskOf = [&](const atomfix::IdImage &ids, NodeId n) {
        Mask m(size_t(kW) * kH, 0u);
        const unsigned slot = slotOf(n);
        for (size_t p = 0; ids.ok && p < m.size(); ++p) m[p] = ids.covered(p) && (ids.words[2 * p] & AtomId::kSlotMask) == slot;
        return m;
    };
    const auto ids = [&] { return atomfix::readIds(r, r.views[0]); };

    const Vec3 front(0.0f, 1.6f, 6.5f), back(0.0f, 1.6f, -6.5f), target(0.0f, 0.8f, 0.0f);
    enginetest::testCameraLookAt(v, front, target);
    enginetest::frames(e, kSettle);
    AtomDrawStatus st = s->atomDrawStatus();
    CHECK(st.on && st.atomItems == 3u && st.atomTwoSided == 2u && st.pbsItems == 0u && st.cullFront == 0u,
          "(a) three Atom items, two of them two-sided (%u, %u; %u on stock PBS)", st.atomItems, st.atomTwoSided, st.pbsItems);
    s->setNodeFaceCull(sphere, FaceCull::Front);
    enginetest::frames(e, 3);
    st = s->atomDrawStatus();
    CHECK(st.cullFront == 1u && st.atomItems == 2u && st.atomTwoSided == 1u, "(a) a front-culled node leaves it (%u on Atom)", st.atomItems);
    s->setNodeFaceCull(sphere, FaceCull::TwoSided);

    double frontLuma = 0.0;
    for (int side = 0; side < 2; ++side) {
        const char *name = side ? "behind" : "the front";
        enginetest::testCameraLookAt(v, side ? back : front, target);
        const Image atom = shot();
        const atomfix::IdImage two = ids();
        const Mask sphereMask = maskOf(two, sphere), planeMask = maskOf(two, plane);
        s->setNodeFaceCull(sphere, FaceCull::Back);
        enginetest::frames(e, kSettle);
        const atomfix::IdImage one = ids();
        const Mask oneMask = maskOf(one, sphere);
        s->setNodeFaceCull(sphere, FaceCull::TwoSided);
        size_t covered = 0, differ = 0;
        for (size_t p = 0; two.ok && one.ok && p < sphereMask.size(); ++p) {
            if (!sphereMask[p] && !oneMask[p]) continue;
            ++covered;
            differ += two.words[2 * p] != one.words[2 * p] || two.words[2 * p + 1] != one.words[2 * p + 1];
        }
        CHECK(covered > 5000u && differ == 0u, "(c) from %s: the closed sphere's ids are its back-culled ones (%zu of %zu px differ)",
              name, differ, covered);
        s->setAtomDrawEnabled(false);
        const Image stock = shot();
        CHECK(!ids().ok, "(b) from %s: the frame it is held against carries no id image", name);
        s->setAtomDrawEnabled(true);
        const Stat a = compare(atom, stock, sphereMask), b = compare(atom, stock, planeMask);
        CHECK(within(a), "(b) from %s: the sphere is stock PBS's (%zu px, mean %.3f, worst %d, %zu over 8)", name, a.n, a.mean, a.worst, a.beyond);
        CHECK(within(b), "(b) from %s: the plane is stock PBS's (%zu px, mean %.3f, worst %d, %zu over 8)", name, b.n, b.mean, b.worst, b.beyond);
        double sum = 0.0;
        size_t n = 0;
        for (size_t p = 0; p < planeMask.size(); ++p)
            if (planeMask[p]) { sum += luma(atom, p); ++n; }
        sum = n ? sum / double(n) : 0.0;
        if (!side) frontLuma = sum;
        else CHECK(n > 5000u && sum > 1.0 && sum < frontLuma - 10.0, "(b) the plane is there from behind, lit as its back (%zu px, luma "
                   "%.1f against the front's %.1f)", n, sum, frontLuma);
    }

    // (d) from behind and above, where the plane's shadow falls on the floor
    enginetest::testCameraLookAt(v, Vec3(0.5f, 5.0f, -5.5f), Vec3(0.8f, 0.0f, -0.8f));
    s->setNodeVisible(sphere, false);
    s->setNodeVisible(plane, false);
    const Image bare = shot();
    s->setNodeVisible(plane, true);
    const auto shadowed = [&](bool turned, FaceCull cull) {
        s->setNodeTransform(plane, Vec3(1.2f, 1.0f, 0.0f), turned ? Quat(0, 1, 0, 0) : Quat(), Vec3(1, 1, 1));
        s->setNodeFaceCull(plane, cull);
        const Image img = shot();
        const Mask m = maskOf(ids(), floor);
        size_t n = 0;
        for (size_t p = 0; p < m.size(); ++p) n += m[p] && luma(img, p) < luma(bare, p) - 20.0;
        return n;
    };
    const size_t s1 = shadowed(false, FaceCull::TwoSided), s2 = shadowed(true, FaceCull::TwoSided), s3 = shadowed(true, FaceCull::Back);
    CHECK(s1 > 1000u && s2 > 1000u && double(std::max(s1, s2) - std::min(s1, s2)) <= 0.05 * double(s1),
          "(d) the plane casts one shadow whichever side the sun is on (%zu and %zu px)", s1, s2);
    CHECK(double(s3) < 0.01 * double(s1), "(d) CONTROL: back-culled, its back to the sun, it casts none (%zu px)", s3);
    s->setNodeTransform(plane, Vec3(1.2f, 1.0f, 0.0f), Quat(), Vec3(1, 1, 1));
    enginetest::testCameraLookAt(v, front, target);
    const Image culled = shot();
    s->setNodeFaceCull(plane, FaceCull::TwoSided);
    const Image twice = shot();
    const Stat acne = compare(twice, culled, maskOf(ids(), plane));
    CHECK(acne.n > 5000u && acne.worst <= 1, "(d) the plane's sunlit front is the back-culled one's (worst %d codes)", acne.worst);
    CHECK(unsettled == 0u, "every picture is still at its second read (%u are not)", unsettled);
    atomfix::shutdown(r);
    std::printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
