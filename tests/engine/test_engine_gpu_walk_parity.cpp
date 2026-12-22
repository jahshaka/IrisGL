#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/FrameInput.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GpuSceneRecords.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Published.h"
#include "jahshaka/engine/Skeleton.h"
#include "jahshaka/engine/EngineInspect.h"
#include "../support/enginetesthelpers.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace jahshaka::engine;

static int failures = 0;
#define CHECK(cond, ...)                                                        \
    do {                                                                        \
        char m_[512]; std::snprintf(m_, sizeof m_, __VA_ARGS__);                \
        if (cond) std::printf("ok: %s\n", m_);                                  \
        else { std::printf("FAIL: %s\n", m_); ++failures; }                     \
    } while (0)

// engine.gpuscene_identity (`--compose-identity`, ENGINE-UPGRADE-U4 stage 4): THE PARALLEL COMPOSE IS THE SERIAL ONE, BYTE
// FOR BYTE. The compose runs inside the compare's task (each worker share stages its own slots' rows) and replays what
// is not lane-local — the Atom route, the material store's queue, the observers — after the barrier in slot order. The
// arm gpuscene.serialCompose composes after the barrier on the frame's thread instead. A scene with 8 workers and 1,024
// moving cubes (>= 512 named slots: the walk goes wide) is walked with the digest on (every composed slot's index, row
// and tail, in replay order), the poses alternating between two states so frame f and f + 2 compose the same input: the
// pairs are compared serial against parallel, A B B A. The row also runs under the clang TSan arm (tsan-render).
// THE RAY FEED (RAY-FEED-OBSERVER-1): the ray tier LIVE on the view (the viewport's post chain), so its change feed is
// an observer with a lane half and its traced set — records, keys, pending key events, sets, words, rows — is folded
// into the digest after the replay; the scene holds the four kinds of slot it keeps apart, every one changing with the
// pose: a CHAINED slot (a two-level cube 2.5 m from the camera or 400 m away, its scale alternating so the far copy's
// hand-over width moves and the slot owes the ordered body in the lane - its near copy is level 0 wherever it stands
// since PHOTON-7 stage 6, ONE RAY LEVEL PER MESH), an ALPHA slot (a Cutout cube), a
// RIGGED slot (a GPU-skinned cube) and a MESH SWAP (a cube re-attached to the other of two meshes every frame).
static int composeIdentityArm()
{
    std::string err;
    const auto cfg = enginetest::testEngineConfig("test-engine-gpuscene-identity-ogre.log");
    auto engine = Engine::create(cfg, err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    View *view = e->createOffscreenView("identity", 96, 96, Colour(0.05f, 0.06f, 0.08f, 1.0f), jahshaka::engine::OffscreenContract::Live);
    Scene *scene = e->createScene("identity", 8u);
    if (!view || !scene) { std::printf("FAIL: view/scene: %s\n", e->lastError().c_str()); return 1; }
    view->setScene(scene);
    scene->setAmbient(Colour(0.3f, 0.3f, 0.3f), Colour(0.3f, 0.3f, 0.3f));
    enginetest::addDirectionalLight(scene, Vec3(-0.4f, -1.0f, -0.35f), 3.0f);
    enginetest::testCameraLookAt(view, Vec3(0.0f, 30.0f, 40.0f), Vec3(0.0f, 0.0f, 0.0f));
    const MeshId cubeMesh = scene->createMesh(enginetest::unitCubeMesh());
    const int kCubes = 1024;
    std::vector<NodeId> cubes;
    for (int i = 0; i < kCubes; ++i) {
        const NodeId n = scene->createDocumentNode(reserveNodeId());
        PbrParams p;
        p.albedo = Colour(0.2f + 0.0005f * float(i), 0.5f, 0.6f);
        p.roughness = 0.4f + 0.0004f * float(i);
        scene->attachMesh(n, cubeMesh, scene->createPbrMaterial(p));
        cubes.push_back(n);
    }
    // THE RAY TIER LIVE: the viewport's post chain on the offscreen view (the editor screenshot's door).
    PostFxDesc fx;
    fx.allowOffscreen = true;
    fx.ssr = 2;
    view->setPostFx(fx);
    if (!enginetest::requireRays(e, "the ray feed's digest is folded on the ray tier")) return 1;
    MeshData chained = enginetest::unitCubeMesh();
    chained.lodIndices.push_back(chained.indices);
    chained.lodBounds.push_back(0.3f);
    const MeshId chainMesh = scene->createMesh(chained);
    const MeshId swapA = scene->createMesh(enginetest::unitCubeMesh()), swapB = scene->createMesh(enginetest::unitCubeMesh());
    MeshData skinned = enginetest::unitCubeMesh();
    {
        const size_t nv = skinned.positions.size() / 3;
        skinned.blendIndices.assign(nv * 4, 0);
        skinned.blendWeights.assign(nv * 4, 0.0f);
        for (size_t v = 0; v < nv; ++v) skinned.blendWeights[v * 4] = 1.0f;
    }
    const MeshId skinMesh = scene->createMesh(skinned);
    SkeletonDesc skel;
    skel.id = "identity/rig";
    BoneDesc bone;
    bone.name = "root";
    skel.bones.push_back(bone);
    PbrParams cut;
    cut.alphaMode = PbrAlphaMode::Cutout;
    cut.alphaCutoff = 0.5f;
    const MaterialId plainMat = scene->createPbrMaterial(PbrParams()), cutMat = scene->createPbrMaterial(cut);
    const NodeId chainedNode = scene->createDocumentNode(reserveNodeId());
    scene->attachMesh(chainedNode, chainMesh, plainMat);
    const NodeId alphaNode = scene->createDocumentNode(reserveNodeId());
    scene->attachMesh(alphaNode, cubeMesh, cutMat);
    const NodeId rigNode = scene->createDocumentNode(reserveNodeId());
    scene->attachSkinnedMesh(rigNode, skinMesh, plainMat, skel);
    const NodeId swapNode = scene->createDocumentNode(reserveNodeId());   // the last slot: its free moves no other slot
    scene->attachMesh(swapNode, swapA, plainMat);
    GiParams gi;
    gi.mode = GiMode::Vct;
    gi.quality = GiQuality::Medium;
    gi.bounces = true;
    gi.ddgi = GiToggle::Off;
    gi.updateBudget = 0;
    unsigned long long step = 0;
    const auto record = [&](int pose, bool send = true) {
        FrameInput in;
        FrameInputScene part;
        part.scene = scene;
        part.stepSerial = send ? ++step : step;   // a frame that sends nothing is no new step (it would interpolate)
        part.stepPeriod = 1.0f / 60.0f;
        part.gi = gi;
        for (int i = 0; send && i < kCubes; ++i) {
            NodeRecord r;
            r.id = cubes[size_t(i)];
            r.fields = NodeRecord::Trs;
            r.position = Vec3(float(i % 32) * 1.2f - 19.0f, 0.3f + 0.05f * float(pose), float(i / 32) * 1.2f - 19.0f);
            r.rotation = Quat(0.0f, 0.0f, 0.0f, 1.0f);
            r.scale = Vec3(0.5f, 0.5f, 0.5f);
            part.nodes.push_back(r);
            part.changes.moved.push_back(r.id);
        }
        if (send) {
            // The ray feed's four slots: the chained cube 2.5 m from the camera or 400 m away (its scale alternating), the
            // alpha and the rigged cubes stepping with the pose, the swap re-attached to the pose's mesh.
            const auto place = [&](NodeId id, const Vec3 &at, float scale) {
                NodeRecord r;
                r.id = id;
                r.fields = NodeRecord::Trs;
                r.position = at;
                r.rotation = Quat(0.0f, 0.0f, 0.0f, 1.0f);
                r.scale = Vec3(scale, scale, scale);
                part.nodes.push_back(r);
                part.changes.moved.push_back(id);
            };
            place(chainedNode, pose ? Vec3(0.0f, 29.0f, -360.0f) : Vec3(0.0f, 28.5f, 38.0f), pose ? 0.7f : 0.5f);
            place(alphaNode, Vec3(-21.0f, 0.3f + 0.05f * float(pose), 0.0f), 0.5f);
            place(rigNode, Vec3(21.0f, 0.3f + 0.05f * float(pose), 0.0f), 0.5f);
            place(swapNode, Vec3(0.0f, 0.3f + 0.05f * float(pose), 21.0f), 0.5f);
            scene->attachMesh(swapNode, pose ? swapB : swapA, plainMat);
        }
        in.scenes.push_back(part);
        enginetest::frames(e, 1, in);
    };
    for (int f = 0; f < 6; ++f) record(f % 2);
    const inspect::SceneEcho *echo = inspect::scene(scene);
    CHECK(echo && e->setArm("gpuscene.composeDigest", 1.0), "the compose's digest arm");
    if (!echo) return 1;
    // THE PATTERN (decision 18.4): the OLD compose (gpuscene.serialCompose: per slot compose -> tail -> stage -> every
    // observer whole) on frames 0-1 and 8-9, the parallel one on 2-7 — with a THROW in a worker's share on frame 4 and in
    // the frame thread's share on frame 5 (gpuscene.throwInLane, decision 18.3: recomposed on the frame's thread). The
    // poses alternate, so every even frame composes the same input after the same input, and every odd one: the
    // digests of a parity class — the staged rows, the tails and the observers' notifies, in their order — must all be
    // equal, serial against parallel against recovered.
    const int pattern[10] = { 1, 1, 0, 0, 0, 0, 0, 0, 1, 1 };
    // share + 1 (9 = the frame thread's share 8) throws before its first stage; 17 + share throws AFTER it (decision
    // 22.4 a: the row staged, its tail and lane halves not collected — the redo starts the share over, the row kept).
    const int throwAt[10] = { 0, 0, 0, 0, 3, 9, 0, 20, 0, 0 };
    unsigned long long digest[10] = {}, recomposes[10] = {}, raysTold[10] = {}, raysOwed[10] = {};
    unsigned composed[10] = {}, shares[10] = {}, atoms[10] = {}, queues[10] = {};
    const auto raysOf = [](const inspect::SceneEcho::GpuWalk &g, unsigned long long &told, unsigned long long &owed) {
        for (const inspect::SceneEcho::GpuWalk::Observer &o : g.observers)
            if (o.name == "rays" && o.laneHalf) { told = o.told; owed = o.owed; return true; }
        return false;
    };
    unsigned long long told0 = 0, owed0 = 0;
    const bool raysLive = raysOf(echo->gpuWalk(), told0, owed0);
    for (int f = 0; f < 10; ++f) {
        e->setArm("gpuscene.serialCompose", double(pattern[f]));
        e->setArm("gpuscene.throwInLane", double(throwAt[f]));
        record(f % 2);
        const inspect::SceneEcho::GpuWalk g = echo->gpuWalk();
        unsigned long long told = 0, owed = 0;
        raysOf(g, told, owed);
        raysTold[f] = told - told0;
        raysOwed[f] = owed - owed0;
        told0 = told;
        owed0 = owed;
        digest[f] = g.composeDigest;
        composed[f] = g.slotsComposed;
        shares[f] = g.shares;
        atoms[f] = g.tailAtoms;
        queues[f] = g.tailQueues;
        recomposes[f] = g.shareRecomposes;
    }
    e->setArm("gpuscene.throwInLane", 0.0);
    e->setArm("gpuscene.serialCompose", 0.0);
    e->setArm("gpuscene.composeDigest", 0.0);
    for (int f = 0; f < 10; ++f)
        std::printf("   frame %d (%s%s): %u slots composed on %u shares, tails %u atom / %u queued, recomposes %llu, "
                    "digest %016llx\n", f, pattern[f] ? "serial" : "parallel",
                    throwAt[f] ? (throwAt[f] == 9 ? ", the frame thread's share throws"
                                                  : throwAt[f] > 16 ? ", a worker's share throws after its stage"
                                                                    : ", a worker's share throws") : "",
                    composed[f], shares[f], atoms[f], queues[f], recomposes[f], digest[f]);
    for (int f = 0; f < 10; ++f)
        if (!pattern[f])
            CHECK(composed[f] >= 512u && shares[f] == 9u, "frame %d went wide: %u slots on %u shares", f, composed[f],
                  shares[f]);
    // THE RAY FEED IN THE DIGEST (RAY-FEED-OBSERVER-1): live, lane-split, its lane halves answering the movers and its
    // ordered half replaying the slots whose facts moved (the chained slot's far hand-over width).
    CHECK(raysLive, "the ray tier is live: its change feed is a registered observer with a lane half ('rays')");
    for (int f = 0; f < 10; ++f) {
        std::printf("   frame %d: the ray feed handed %llu composed slots, owed %llu\n", f, raysTold[f], raysOwed[f]);
        if (pattern[f] || throwAt[f]) continue;   // a serial frame tells every slot whole; a throw's redo varies
        CHECK(raysTold[f] >= 512u && raysOwed[f] >= 1u && raysOwed[f] * 10u <= raysTold[f],
              "frame %d: the ray feed's lane halves answered the movers (%llu of %llu owed the ordered body: the "
              "chained slot's moved hand-over width, never the transform-only movers)", f, raysOwed[f], raysTold[f]);
    }
    for (int f = 2; f < 10; ++f)
        CHECK(digest[f] == digest[f % 2], "frame %d (%s) folds what frame %d (serial) folded: the same rows, tails and "
              "notifies in the same order (%016llx / %016llx)", f, pattern[f] ? "serial" : "parallel", f % 2, digest[f],
              digest[f % 2]);
    CHECK(recomposes[4] == recomposes[3] + 1u && recomposes[5] == recomposes[4] + 1u && recomposes[6] == recomposes[5] &&
          recomposes[7] == recomposes[6] + 1u && recomposes[9] == recomposes[7],
          "each throw recomposed its one share on the frame's thread, and nothing after it (%llu, %llu, %llu, %llu)",
          recomposes[3], recomposes[4], recomposes[5], recomposes[7]);
    CHECK(digest[6] == digest[0] && digest[8] == digest[0] && digest[9] == digest[1], "...and the frames after the throws "
          "composed whole: every barrier paired");

    // THE SHARE THAT THROWS EVERY TIME (decision 22.4 b): share 3 throws in its lane AND in the frame thread's redo on
    // frame 10 (pose 0). The frame says so, every other share's replay runs, and the share's slots are owed to the next
    // compose (MARKED: a frame nothing moves in runs no walk, so a name would wait): frame 11 sends NOTHING and is no
    // new step — only the marks compose there (to pose 0) — and frames 12 (pose 1) and 13 (pose 0) fold exactly what
    // frames 1 and 0 folded: the table caught up. (Unmarked, the share's slots keep pose 1 in the table while Ogre holds
    // pose 0; frame 12's compare then finds them equal and frame 12 folds 910 slots, not 1024 — measured with names.)
    const unsigned long long giveUps0 = echo->gpuWalk().shareGiveUps;
    e->setArm("gpuscene.composeDigest", 1.0);
    record(1);   // from pose 1: frame 10's pose 0 moves every slot
    e->setArm("gpuscene.throwInLane", 36.0);   // 33 + share 3
    record(0);
    const inspect::SceneEcho::GpuWalk g10 = echo->gpuWalk();
    const std::string err10 = e->published().frameError;
    e->setArm("gpuscene.throwInLane", 0.0);
    record(0, false);
    record(1);
    const unsigned long long d12 = echo->gpuWalk().composeDigest;
    record(0);
    const unsigned long long d13 = echo->gpuWalk().composeDigest;
    e->setArm("gpuscene.composeDigest", 0.0);
    std::printf("   frame 10 (share 3 throws every time): %u composed, give-ups %llu -> %llu; the frame's error: %s\n"
                "   frame 11 (nothing sent, no step: nothing moves, no walk runs — only the marks compose); frames 12 / 13 "
                "digests %016llx / %016llx\n", g10.slotsComposed, giveUps0, g10.shareGiveUps, err10.c_str(), d12, d13);
    CHECK(g10.shareGiveUps == giveUps0 + 1u, "the share that threw twice gave up once (%llu -> %llu)", giveUps0,
          g10.shareGiveUps);
    CHECK(err10.find("again on the frame's thread") != std::string::npos, "...and the frame said so");
    CHECK(g10.slotsComposed > 0u && g10.slotsComposed < unsigned(kCubes), "...while every other share composed "
          "(%u of %d)", g10.slotsComposed, kCubes);
    CHECK(d12 == digest[1] && d13 == digest[0], "...and the table caught up: frames 12 and 13 fold what frames 1 and 0 "
          "folded (%016llx / %016llx)", d12, d13);
    view->setScene(nullptr);
    e->destroyScene(scene);
    e->destroyView(view);
    enginetest::frames(e, 1);
    std::printf(failures ? "engine.gpuscene_identity: FAILED\n" : "engine.gpuscene_identity: PASS\n");
    return failures ? 1 : 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && std::string(argv[1]) == "--compose-identity") return composeIdentityArm();
    std::printf("FAIL: usage: test_engine_gpu_walk_parity --compose-identity\n");
    return 2;
}
