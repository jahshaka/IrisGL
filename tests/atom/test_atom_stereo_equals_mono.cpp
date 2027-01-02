// atom.stereo_equals_mono (ATOM_REWRITE G2, a row ahead of the rebuild) - THE EYE PAIR DRAWS ONE CUT, AND EACH EYE SEES WHAT A
// MONO EYE WOULD. The exit law of the rebuild (its plan, § 2.1):
//   (a) each eye's id image equals a mono render from that eye GIVEN THE PAIR's CUT, word for word;
//   (b) no cluster of the pair is coarser than that eye's own mono cut.
// THE PAIR's CUT is the rule's: a group is affordable only if both eyes afford it. It is taken here on the CPU (Mesh.h
// clusterGroupVerdict a group an eye, the verdicts ANDed, clusterCutFromAffordable), and three placements of one mesh are
// found by it:
//   SAME: coarser than level 0, and the pair's cut is each eye's own: there the mono render from an eye IS the render given the
//         pair's cut, so (a) is asked word for word with no door into the engine's cut;
//   SPLIT, one on each side: the eyes' own cuts differ. A group off to one side is judged harder by the eye that sees it at
//         the wider angle (Mesh.h: the least cosine), so the pair's cut is the RIGHT eye's on the left and the LEFT eye's on
//         the right: one eye's cut for both, or a cut an eye, each fails on a side. There every id of the pair must name a
//         cluster of the ANDed cut, which is never coarser than either eye's (an AND only takes affordable groups away): (b).
// The pair has no headset (createStereoPairView, setLocatedEyes); the mono eyes are setFixedEye's, the same CameraEye.
// THE PAIR's IMAGE: readAtomIds gives one eye's width and height and the two layers' words, the left eye's first.
// RED ON THE OLD PASSES BY ITS NATURE: a stereo view carries no id pass, its Atom items go through stock PBS
// (AtomDrawStatus::stereoViews). Everything the row needs beside the pair's ids is checked before it and must be green.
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
#include <set>
#include <vector>

using namespace jahshaka::engine;
using namespace jahshaka::engine::detail;

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("ok: "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    else { std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); ++failures; } } while (0)

namespace {

constexpr unsigned kSide = 512;
constexpr int kSettle = 12;

/// A headset's eye: 64 mm apart, the tangents wider outward.
CameraEye eyeAt(int i)
{
    CameraEye e;
    e.pose.position = Vec3(i ? 0.032f : -0.032f, 0.0f, 0.0f);
    e.left = i ? -0.9f : -1.1f;
    e.right = i ? 1.1f : 0.9f;
    e.top = 1.0f;
    e.bottom = -1.0f;
    return e;
}

using Cut = std::set<unsigned>;
/// The cuts of an instance at `p`: each eye's own, and the pair's.
void cutsAt(const MeshData &d, const Vec3 &p, Cut eye[2], Cut &pair)
{
    std::vector<unsigned char> both(d.clusterGroups.size(), 1);
    std::vector<unsigned> out;
    for (int i = 0; i < 2; ++i) {
        const CameraEye e = eyeAt(i);
        ClusterCutView v;
        v.worldRow[0][3] = p.x;
        v.worldRow[1][3] = p.y;
        v.worldRow[2][3] = p.z;
        v.eye[0] = e.pose.position.x;
        v.tolerance = 1.0f;
        v.projScaleY = 2.0f / (e.top - e.bottom);
        v.viewportHeight = float(kSide);
        std::vector<unsigned char> own(both.size(), 0);
        for (size_t g = 0; g < own.size(); ++g) {
            own[g] = clusterGroupVerdict(d.clusterGroups[g], v) ? 1 : 0;
            both[g] = both[g] && own[g];
        }
        clusterCutFromAffordable(d.clusters, own, out);
        eye[i] = Cut(out.begin(), out.end());
    }
    clusterCutFromAffordable(d.clusters, both, out);
    pair = Cut(out.begin(), out.end());
}

struct Count { size_t px = 0, wrong = 0; };
/// The pixels of `slot` in a layer whose cluster is not in `cut`.
Count outside(const uint32_t *words, size_t n, unsigned slot, const Cut &cut)
{
    Count c;
    for (size_t i = 0; i < n; ++i) {
        if (words[2 * i] == AtomId::kEmpty || (words[2 * i] & AtomId::kSlotMask) != slot) continue;
        ++c.px;
        c.wrong += !cut.count(words[2 * i + 1] >> 8);
    }
    return c;
}
/// The pixels either layer gives `slot` whose two words differ.
Count differ(const uint32_t *a, const uint32_t *b, size_t n, unsigned slot)
{
    Count c;
    for (size_t i = 0; i < n; ++i) {
        const auto has = [&](const uint32_t *w) { return w[2 * i] != AtomId::kEmpty && (w[2 * i] & AtomId::kSlotMask) == slot; };
        if (!has(a) && !has(b)) continue;
        ++c.px;
        c.wrong += a[2 * i] != b[2 * i] || a[2 * i + 1] != b[2 * i + 1];
    }
    return c;
}

}  // namespace

int main()
{
    std::printf("== atom.stereo_equals_mono: the pair's ids against each eye's mono render\n");
    clusterfix::Fixture f;
    if (!clusterfix::bake(f, clusterfix::meshFromShell(clustermesh::closedSphere()), "closed-sphere") ||
        f.data.clusterGroups.empty()) { std::printf("FAIL: the closed sphere bakes to no DAG\n"); return 1; }
    size_t leaves = 0;
    for (const MeshCluster &c : f.data.clusters) leaves += c.refined < 0;
    // THE PLACEMENTS, each walked away from the eyes until its cuts are the kind wanted.
    constexpr int kItems = 3;
    const char *kinds[kItems] = { "SAME", "SPLIT left", "SPLIT right" };
    const float x[kItems] = { 0.0f, -1.3f, 1.3f };
    Vec3 at[kItems];
    Cut eye[kItems][2], pair[kItems];
    for (int kind = 0; kind < kItems; ++kind) {
        bool found = false;
        for (int k = 0; k < 2000 && !found; ++k) {
            at[kind] = Vec3(x[kind], 0.0f, -2.0f - 0.002f * float(k));
            cutsAt(f.data, at[kind], eye[kind], pair[kind]);
            size_t coarse = 0;
            for (unsigned c : pair[kind]) coarse += f.data.clusters[c].refined >= 0;
            const bool same = eye[kind][0] == eye[kind][1];
            const int harder = kind == 1 ? 1 : 0;   // the eye whose cut the pair's is
            found = coarse > 0u && (kind ? !same && pair[kind] == eye[kind][harder] : same);
        }
        CHECK(found, "%s at z %.3f: the pair's cut %zu clusters of %zu leaves, the eyes' own %zu and %zu", kinds[kind],
              double(at[kind].z), pair[kind].size(), leaves, eye[kind][0].size(), eye[kind][1].size());
        if (!found) return 1;
    }

    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-atom-stereo-equals-mono-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    const Colour black(0, 0, 0);
    View *mono[2] = { e->createOffscreenView("left", kSide, kSide, black, OffscreenContract::Live),
                      e->createOffscreenView("right", kSide, kSide, black, OffscreenContract::Live) };
    OgreView *two = static_cast<OgreEngine *>(e)->createStereoPairView("pair", kSide, kSide, black);
    Scene *s = e->createScene("pair");
    if (!mono[0] || !mono[1] || !two || !s) { std::printf("FAIL: the views: %s\n", e->lastError().c_str()); return 1; }
    two->setStereo(true);
    PostFxDesc fx;
    fx.allowOffscreen = true;
    LocatedEyes located;
    for (int i = 0; i < 2; ++i) {
        mono[i]->setScene(s);
        mono[i]->setPostFx(fx);
        static_cast<OgreView *>(mono[i])->setFixedEye(eyeAt(i));
        located.eye[i] = eyeAt(i);
        located.inHead[i].position = eyeAt(i).pose.position;
    }
    located.poseSerial = 1;
    two->setScene(s);
    two->setPostFx(fx);
    two->setLocatedEyes(located);
    GiParams gi;
    gi.mode = GiMode::Off;
    s->setGlobalIllumination(gi);
    s->setLodBias(1.0f);
    s->setPixelTolerance(1.0f);
    const MaterialId mat = s->createPbrMaterial(PbrParams());
    const MeshId mesh = s->createMesh(f.data);
    NodeId nodes[kItems];
    for (int k = 0; k < kItems; ++k) {
        nodes[k] = s->createNode();
        s->attachMesh(nodes[k], mesh, mat);
        s->setNodeTransform(nodes[k], at[k], Quat(), Vec3(1, 1, 1));
    }
    enginetest::addDirectionalLight(s, Vec3(-0.3f, -0.5f, -0.8f), 2.0f);
    enginetest::frames(e, kSettle);

    auto *os = static_cast<OgreScene *>(s);
    unsigned slot[kItems] = { ~0u, ~0u, ~0u };
    os->ensureGpuScene(false);
    for (unsigned k = 0; k < os->gpuScene().slotCount(); ++k)
        for (int n = 0; n < kItems; ++n)
            if (os->nodeOfGpuKey(os->gpuScene().entry(k).ids[0]) == nodes[n]) slot[n] = k;
    std::vector<uint32_t> ids[2], both;
    unsigned w = 0, h = 0;
    const size_t texels = size_t(kSide) * kSide;
    bool read = true;
    for (int i = 0; i < 2; ++i) read = e->readAtomIds(mono[i], ids[i], w, h) && w == kSide && h == kSide && read;
    CHECK(read, "the mono eyes' id images");
    if (!read) return 1;
    for (int i = 0; i < 2; ++i)
        for (int k = 0; k < kItems; ++k) {
            const Count c = outside(ids[i].data(), texels, slot[k], eye[k][i]);
            CHECK(c.px > 1000u && c.wrong == 0u, "the %s mono eye draws %s by its own cut (%zu of %zu px outside it)",
                  i ? "right" : "left", kinds[k], c.wrong, c.px);
        }
    CHECK(differ(ids[0].data(), ids[1].data(), texels, slot[0]).wrong > 0u, "CONTROL: the two eyes' images are not one image");

    const bool pairRead = e->readAtomIds(two, both, w, h);
    CHECK(pairRead && w == kSide && h == kSide && both.size() == texels * 4u,
          "the pair has an id image of two layers (read %d, %ux%u, %zu words; %u stereo views draw Atom's items through PBS)",
          int(pairRead), w, h, both.size(), s->atomDrawStatus().stereoViews);
    if (pairRead && both.size() == texels * 4u)
        for (int i = 0; i < 2; ++i) {
            const uint32_t *layer = both.data() + texels * 2u * size_t(i);
            const Count a = differ(layer, ids[i].data(), texels, slot[0]);
            CHECK(a.px > 1000u && a.wrong == 0u, "(a) the %s layer equals its mono eye, word for word (%zu of %zu px differ)",
                  i ? "right" : "left", a.wrong, a.px);
            for (int k = 1; k < kItems; ++k) {
                const Count b = outside(layer, texels, slot[k], pair[k]);
                CHECK(b.px > 1000u && b.wrong == 0u, "(b) the %s layer draws %s by the pair's one cut, no coarser than its own "
                      "(%zu of %zu px outside it)", i ? "right" : "left", kinds[k], b.wrong, b.px);
            }
        }
    for (View *v : mono) e->destroyView(v);
    e->destroyView(two);
    e->destroyScene(s);
    std::printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
