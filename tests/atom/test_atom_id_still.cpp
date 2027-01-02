// atom.id_still (ATOM_REWRITE G2, a row ahead of the rebuild) - A STILL VIEW's ID IMAGE IS THE SAME WORD FOR WORD OVER 300
// FRAMES. Nothing moves, so nothing the picture is made of may: not the cut, not what the occlusion hides, not which of two
// surfaces at one depth wins (the order of the drawn list).
// THE FIXTURE holds the three places an order or a history could show: a field of spheres partly behind a nearer slab (the
// two-pass occlusion at work), the cut coarser than level 0 and, at the right, TWO INSTANCES AT ONE PLACE: every pixel of
// theirs is a tie, decided by the draw order alone; it is counted apart.
//   (1) every one of 300 frames' id images equals the first's, both words, the tied pixels included;
//   (2) NOT VACUOUS: the occlusion hides something, the tie covers pixels, and the slab moved by 1 cm changes words.
#include "atom_fixture.h"
#include "cluster_fixtures.h"
#include "../support/clustermesh.h"

#include "jahshaka/engine/Atom.h"
#include "jahshaka/engine/GiModes.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/Materials.h"

#include <algorithm>
#include <cstdio>

using namespace jahshaka::engine;

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("ok: "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    else { std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); ++failures; } } while (0)

static constexpr int kSettle = 16, kFrames = 300;

int main()
{
    std::printf("== atom.id_still: a still view's id image over %d frames\n", kFrames);
    clusterfix::Fixture f;
    if (!clusterfix::bake(f, clusterfix::meshFromShell(clustermesh::closedSphere()), "closed-sphere") ||
        f.data.clusterGroups.empty()) { std::printf("FAIL: the closed sphere bakes to no DAG\n"); return 1; }
    atomfix::Rig r;
    if (!atomfix::boot(r, "test-atom-id-still-ogre.log", { atomfix::sized(atomfix::kCentre, 640.0, 360.0) })) {
        std::printf("FAIL: boot: %s\n", r.error.c_str());
        return 1;
    }
    Scene *s = r.scene;
    GiParams gi;
    gi.mode = GiMode::Off;
    s->setGlobalIllumination(gi);
    s->setLodBias(1.0f);
    const MaterialId mat = s->createPbrMaterial(PbrParams());
    const MeshId mesh = s->createMesh(f.data);
    const auto add = [&](const Vec3 &p, float scale) {
        const NodeId n = s->createNode();
        s->attachMesh(n, mesh, mat);
        s->setNodeTransform(n, p, Quat(), Vec3(scale, scale, scale));
        return n;
    };
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 7; ++i) add(Vec3(-3.6f + 0.9f * float(i), -1.2f + 0.8f * float(j), -6.0f - 0.3f * float(j)), 1.0f);
    const NodeId front = s->createNode();   // a slab: what is wholly behind it is hidden
    s->attachMesh(front, s->createMesh(enginetest::unitCubeMesh()), mat);
    const auto placeFront = [&](float x) { s->setNodeTransform(front, Vec3(x, 0.0f, -2.5f), Quat(), Vec3(1.4f, 1.6f, 0.1f)); };
    placeFront(-1.0f);
    const Vec3 tie(2.3f, 0.0f, -4.5f);
    add(tie, 1.2f);
    add(tie, 1.2f);
    enginetest::addDirectionalLight(s, Vec3(-0.3f, -0.5f, -0.8f), 2.0f);
    enginetest::testCameraAt(r.views[0].view, Vec3(0.0f, 0.0f, 0.0f));
    enginetest::frames(r.engine.get(), kSettle);
    const AtomDrawStatus st = s->atomDrawStatus();
    const atomfix::IdImage first = atomfix::readIds(r, r.views[0]);
    size_t covered = 0, tied = 0;
    const auto inTie = [&](size_t i) {   // the tied pair's disc, by its own projection (45 degrees vertical)
        const double k = 180.0 / atomfix::kDeskTanY;
        const double x = double(i % first.width) + 0.5 - 320.0 - k * tie.x / -tie.z, y = double(i / first.width) + 0.5 - 180.0;
        return std::sqrt(x * x + y * y) < k * 0.6 / -tie.z;
    };
    for (size_t i = 0; first.ok && i < first.words.size() / 2; ++i) {
        covered += first.covered(i);
        tied += first.covered(i) && inTie(i);
    }
    CHECK(first.ok && st.on && st.atomItems == 31u && st.occluded > 0u && tied > 1000u,
          "(2) the fixture: %u Atom items, %u hidden by the occlusion, %zu px covered, %zu of them tied", st.atomItems,
          st.occluded, covered, tied);
    if (!first.ok) return 1;
    unsigned movedFrames = 0, firstMoved = 0;
    size_t worst = 0, worstTied = 0;
    for (int k = 1; k < kFrames; ++k) {
        enginetest::frames(r.engine.get(), 1);
        const atomfix::IdImage im = atomfix::readIds(r, r.views[0]);
        size_t differ = 0, differTied = 0;
        for (size_t i = 0; im.ok && i < im.words.size() / 2; ++i)
            if (im.words[2 * i] != first.words[2 * i] || im.words[2 * i + 1] != first.words[2 * i + 1])
                ++(inTie(i) ? differTied : differ);
        if (!im.ok || differ || differTied) {
            if (!movedFrames++) firstMoved = unsigned(k);
            worst = std::max(worst, differ);
            worstTied = std::max(worstTied, differTied);
        }
    }
    CHECK(movedFrames == 0u, "(1) the ids of %d frames are the first's word for word: %u frames differ (the first at %u), at "
          "worst %zu px, and %zu px of the tied pair", kFrames, movedFrames, firstMoved, worst, worstTied);
    placeFront(-0.99f);
    enginetest::frames(r.engine.get(), 2);
    CHECK(atomfix::readIds(r, r.views[0]).words != first.words, "(2) CONTROL: the slab moved by 1 cm changes the words");
    atomfix::shutdown(r);
    std::printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
