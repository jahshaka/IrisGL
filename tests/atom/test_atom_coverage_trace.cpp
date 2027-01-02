// atom.coverage_trace (ATOM_REWRITE G2, a row ahead of the rebuild; the archived row was 2,600 frames of the 10k world) - NO
// BLACK FRAME: on every frame of a changing world every pixel shows a lit surface and no object is lost.
//
// THE FRAME COUNT IS DERIVED. What the old passes turn over from frame to frame, F the frames in flight (read: 3):
//   the read-back ring          F + 1 slots, a slot read when it is used again (OgreAtomIdPass.cpp:398-402)          4
//   the growth step             the culls m0 .. m0 + F + 1 overflow before the grown budget's first, one frame after
//                               the change (OgreGpuCull.cpp:164-178; test_atom_cut_overflow.cpp (c))                F + 3 = 6
//   the late list               this frame's pyramid, tested by the next frame's first list (OgreAtomIdPass.cpp:807)  2
//   a retired ring's grave      freed when its age passes 8 frames (OgreAtomIdPass.cpp:376)                           9
// The longest is 9, so each change is followed for twice that, 18 frames, and the row is one phase a change:
//   a jump of the camera · a mesh destroyed under its seven items · the mesh made again · the jump back · the cut's budget
//   forced to the least that still holds every object's root cut (twice the reserve: OgreGpuCull.cpp:109-117), so the stream
//   overflows. The forced budget is LAST: the door leaves the scene's high-water mark unread for good, so a jump after it
//   would be judged on a budget no product view has.
// THE LAWS, on every frame of every phase, the change's own first frame included:
//   (1) every pixel holds an id (two walls of Atom fill the view behind the field) and none is black;
//   (2) every sphere keeps at least half the pixels it has at the phase's last frame, where the change is at rest (a coarse
//       draw moves a silhouette by a few pixels; a lost object reads 0). A sphere under 200 px is not judged.
//   (3) NOT VACUOUS: the jump shows what was hidden (the late list drew), the release and the return reached the split, the
//       forced budget drew coarse.
#include "atom_fixture.h"
#include "cluster_fixtures.h"
#include "../support/clustermesh.h"

#include "EnginePrivate.h"
#include "GpuScene.h"
#include "HlmsAtom.h"
#include "jahshaka/engine/Atom.h"
#include "jahshaka/engine/GiModes.h"
#include "jahshaka/engine/GiParams.h"

#include <algorithm>
#include <cstdio>
#include <vector>

using namespace jahshaka::engine;
using jahshaka::engine::detail::AtomId;
using jahshaka::engine::detail::OgreScene;

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("ok: "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    else { std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); ++failures; } } while (0)

static constexpr int kSettle = 16, kPhase = 18;
static constexpr int kBlack = 8;   // codes: under it a pixel is black (the darkest lit pixel at rest is printed beside it)

int main()
{
    std::printf("== atom.coverage_trace: five changes, %d frames each\n", kPhase);
    clusterfix::Fixture f;
    if (!clusterfix::bake(f, clusterfix::meshFromShell(clustermesh::closedSphere()), "closed-sphere") ||
        f.data.clusterGroups.empty()) { std::printf("FAIL: the closed sphere bakes to no DAG\n"); return 1; }
    atomfix::Rig r;
    if (!atomfix::boot(r, "test-atom-coverage-trace-ogre.log", { atomfix::sized(atomfix::kCentre, 640.0, 360.0) })) {
        std::printf("FAIL: boot: %s\n", r.error.c_str());
        return 1;
    }
    Engine *e = r.engine.get();
    Scene *s = r.scene;
    View *v = r.views[0].view;
    auto *os = static_cast<OgreScene *>(s);
    GiParams gi;
    gi.mode = GiMode::Off;
    s->setGlobalIllumination(gi);
    s->setLodBias(0.5f);   // (finer than a pixel: the ask is well over the root cuts')
    s->setAmbient(Colour(0.5f, 0.5f, 0.5f), Colour(0.5f, 0.5f, 0.5f));
    PbrParams pp;
    pp.albedo = Colour(0.7f, 0.7f, 0.7f);
    pp.roughness = 0.8f;
    const MaterialId mat = s->createPbrMaterial(pp);
    const MeshId keep = s->createMesh(f.data);
    MeshId other = s->createMesh(f.data);
    std::vector<NodeId> nodes, others;
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 7; ++i) {
            const NodeId n = s->createNode();
            s->attachMesh(n, j == 1 ? other : keep, mat);
            s->setNodeTransform(n, Vec3(-2.7f + 0.9f * float(i), -1.2f + 0.8f * float(j), -4.0f - 0.9f * float(j % 2)), Quat(),
                                Vec3(1, 1, 1));
            nodes.push_back(n);
            if (j == 1) others.push_back(n);
        }
    const MeshId cube = s->createMesh(enginetest::unitCubeMesh());
    const auto wall = [&](const Vec3 &p, const Vec3 &size) {
        const NodeId n = s->createNode();
        s->attachMesh(n, cube, mat);
        s->setNodeTransform(n, p, Quat(), size);
    };
    wall(Vec3(0.0f, 0.0f, -9.0f), Vec3(60.0f, 40.0f, 0.5f));    // behind the field, over the whole view from both places
    wall(Vec3(-1.55f, 0.0f, -2.2f), Vec3(2.3f, 2.6f, 0.1f));    // in front of its left part: what the jump uncovers
    const unsigned kItems = unsigned(nodes.size()) + 2u;
    enginetest::addDirectionalLight(s, Vec3(-0.3f, -0.5f, -0.8f), 2.0f);
    const Vec3 here(0.0f, 0.0f, 0.0f), there(-2.6f, 0.0f, 0.0f);
    enginetest::testCameraAt(v, here);
    enginetest::frames(e, kSettle);
    const AtomDrawStatus rest = s->atomDrawStatus();
    const unsigned forced = 2u * rest.cutReserveIndices;
    CHECK(rest.on && rest.atomItems == kItems && rest.cutValid && rest.cutOverflow == 0u && rest.occluded > 0u &&
              rest.cutIndices > forced, "the field at rest: %u Atom items, %u indices (the forced budget %u), %u hidden",
          rest.atomItems, rest.cutIndices, forced, rest.occluded);

    struct Frame { size_t holes = 0, black = 0; int darkest = 255; std::vector<unsigned> px; };
    const char *names[5] = { "the jump", "the mesh destroyed", "the mesh again", "the jump back", "the budget forced" };
    unsigned disoccluded = 0, coarse = 0, missing = 0, released = 0, returned = 0;
    for (int phase = 0; phase < 5; ++phase) {
        if (phase == 0) enginetest::testCameraAt(v, there);
        if (phase == 1) { for (NodeId n : others) s->detachMesh(n); s->destroyMesh(other); }
        if (phase == 2) { other = s->createMesh(f.data); for (NodeId n : others) s->attachMesh(n, other, mat); }
        if (phase == 3) enginetest::testCameraAt(v, here);
        if (phase == 4) s->setAtomCutBudgetForTest(forced);
        std::vector<Frame> trace;
        for (int k = 0; k < kPhase; ++k) {
            enginetest::frames(e, 1);
            Frame fr;
            fr.px.assign(nodes.size(), 0u);
            const atomfix::IdImage ids = atomfix::readIds(r, r.views[0]);
            Image img;
            if (!ids.ok || !v->readPixels(img)) { std::printf("FAIL: a read at frame %d\n", k); return 1; }
            std::vector<unsigned> nodeOf;   // slot -> node index + 1
            os->ensureGpuScene(false);
            const detail::GpuScene &gs = os->gpuScene();
            for (unsigned slot = 0; slot < gs.slotCount(); ++slot) {
                const auto it = std::find(nodes.begin(), nodes.end(), os->nodeOfGpuKey(gs.entry(slot).ids[0]));
                nodeOf.push_back(it == nodes.end() ? 0u : unsigned(it - nodes.begin()) + 1u);
            }
            for (size_t i = 0; i < ids.words.size() / 2; ++i) {
                const int lit = std::max({ img.rgba[4 * i], img.rgba[4 * i + 1], img.rgba[4 * i + 2] });
                fr.darkest = std::min(fr.darkest, lit);
                fr.black += lit < kBlack;
                if (!ids.covered(i)) { ++fr.holes; continue; }
                const uint32_t slot = ids.words[2 * i] & AtomId::kSlotMask;
                if (slot < nodeOf.size() && nodeOf[slot]) ++fr.px[nodeOf[slot] - 1u];
            }
            trace.push_back(std::move(fr));
            const AtomDrawStatus st = s->atomDrawStatus();
            if (phase == 0) disoccluded = std::max(disoccluded, st.disoccluded);
            if (phase == 4) { coarse = std::max(coarse, st.cutOverflow); missing = std::max(missing, st.cutMissing); }
        }
        if (phase == 1) released = s->atomDrawStatus().atomItems;
        if (phase == 2) returned = s->atomDrawStatus().atomItems;
        const Frame &end = trace.back();
        size_t holes = 0, black = 0;
        unsigned lost = 0, judged = 0, lostFrame = 0;
        double least = 1e9;
        for (size_t k = 0; k < trace.size(); ++k) {
            holes = std::max(holes, trace[k].holes);
            black = std::max(black, trace[k].black);
            for (size_t n = 0; n < nodes.size(); ++n) {
                if (end.px[n] < 200u) continue;
                ++judged;
                const double share = double(trace[k].px[n]) / double(end.px[n]);
                least = std::min(least, share);
                if (share < 0.5 && !lost++) lostFrame = unsigned(k);
            }
        }
        CHECK(holes == 0u && black == 0u, "(1) %s: no pixel without an id (at worst %zu) and none black (%zu; the darkest at rest "
              "%d codes)", names[phase], holes, black, end.darkest);
        CHECK(judged > 0u && lost == 0u, "(2) %s: no sphere under half its pixels at rest (%u of %u readings, the first at frame "
              "%u; the least share %.3f)", names[phase], lost, judged, lostFrame, least);
    }
    CHECK(disoccluded > 0u && released == kItems - 7u && returned == kItems && coarse > 0u && missing == 0u,
          "(3) the late list drew %u, the items went %u -> %u -> %u, the forced budget drew %u coarse and %u not at all",
          disoccluded, kItems, released, returned, coarse, missing);
    atomfix::shutdown(r);
    std::printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
