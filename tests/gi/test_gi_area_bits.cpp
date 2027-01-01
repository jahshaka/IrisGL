// gi.area_bits_still - THE AREA LIGHTS' VISIBILITY IS STILL, IN BOTH EYES (jah_area_bits.glsl: a bit a stratum, nothing averaged).
// photon-area's light, plate and strip (lab/envs/photon_area.cpp) from its stop, in a view of two eyes, the new answer alone armed.
// THE LAW: on a still scene and camera, n^2 frames after the last change the product jahAreaVis is BIT-EQUAL from one frame to the next,
// in both eyes, exact: a stratum's ray has one place for ever, so every trace again finds the bit that is there.
// Then the plate lifts by a tenth: the product changes, and is still again n^2 frames later (the law held on a scene that moved).
// THE CONTROLS: the penumbra is in both eyes (a law on shares of 0 and 1 alone would say nothing), and the lift changed it.
// Frames: 1 + 120 + 64 + 8 + 24 + 64 + 8 + 24 = 313.
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/GiGather.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Published.h"
#include "../support/enginetesthelpers.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

using namespace jahshaka::engine;

static int failures = 0;
static void check(bool ok, const char *what) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", what); failures += !ok; }

static NodeId box(Scene *s, const Vec3 &lo, const Vec3 &hi, float albedo, float rough, float metal, bool movable)
{
    const NodeId node = s->createNode();
    if (movable) s->setNodeMovable(node, true);
    MeshData d = enginetest::unitCubeMesh();
    d.cards = enginetest::boxCards(0.5f);
    PbrParams p;
    p.albedo = Colour(albedo, albedo, albedo);
    p.roughness = rough;
    p.metalness = metal;
    if (!s->attachMesh(node, s->createMesh(d), s->createPbrMaterial(p))) return 0;
    enginetest::setNodePosition(s, node, Vec3(0.5f * (lo.x + hi.x), 0.5f * (lo.y + hi.y), 0.5f * (lo.z + hi.z)));
    enginetest::setNodeScale(s, node, Vec3(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z));
    return node;
}

int main()
{
    std::string err;
    const auto cfg = enginetest::testEngineConfig("test-gi-area-bits-ogre.log");
    auto engine = Engine::create(cfg, err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    constexpr unsigned kSide = 256u;
    View *v = e->createStereoView("areabits", kSide, kSide, Colour(0, 0, 0), OffscreenContract::Live);
    Scene *s = e->createScene("areabits");
    if (!v || !s || !enginetest::requireRays(e, "the strata are rays")) { std::printf("FAIL: the stereo view\n"); return 1; }
    v->setScene(s);
    PostFxDesc fx;
    fx.allowOffscreen = true;
    v->setPostFx(fx);
    box(s, Vec3(-3.5f, -0.1f, -3.5f), Vec3(3.5f, 0.0f, 3.5f), 0.5f, 0.9f, 0.0f, false);
    box(s, Vec3(-3.5f, 0.0f, -3.6f), Vec3(3.5f, 3.2f, -3.5f), 0.5f, 0.9f, 0.0f, false);
    box(s, Vec3(-3.0f, 0.0f, -1.8f), Vec3(3.0f, 0.02f, -1.2f), 0.9f, 0.3f, 1.0f, false);
    const NodeId plate = box(s, Vec3(-3.5f, 1.8f, -3.5f), Vec3(0.0f, 1.85f, 0.5f), 0.5f, 0.9f, 0.0f, true);
    const NodeId lamp = s->createNode();
    LightDesc l;
    l.type = LightType::Area;
    l.rectWidth = 2.0f;
    l.rectHeight = 1.0f;
    l.intensity = 6.0f;
    l.range = 12.0f;
    s->setNodeTransform(lamp, Vec3(0.0f, 3.0f, -1.5f), Quat(), Vec3(1, 1, 1));
    s->setLight(lamp, l);
    GiParams gi;
    gi.mode = GiMode::Vct;
    gi.quality = GiQuality::High;
    gi.cards = true;
    gi.updateBudget = 0;
    check(plate && s->setGlobalIllumination(gi), "the scene builds");
    e->setArm("photon.areaBits", 1.0);
    e->setArm("area.visReadback", 1.0);
    const CameraDesc at = enginetest::testCameraDescLookAt(Vec3(2.0f, 1.4f, 2.5f), Vec3(0.0f, 0.0f, -1.5f));
    EyePair pair;
    pair.headPosition = at.position;
    pair.headOrientation = at.orientation;
    for (int i = 0; i < 2; ++i) {
        pair.eye[i].position = Vec3(i ? 0.0315f : -0.0315f, 0.0f, 0.0f);
        pair.eye[i].left = pair.eye[i].bottom = -0.5f;
        pair.eye[i].right = pair.eye[i].top = 0.5f;
    }
    check(v->setEyePair(pair), "the two eyes");
    enginetest::frames(e, 120);
    enginetest::declareRoutes(v, s, enginetest::Routes().gather().cards().store().paused(), "gi.area_bits_still");

    const AreaVisStatus a = s->published().areaVis;
    const unsigned strata = a.strata * a.strata;
    std::printf("   the visibility %s: %u light(s), %u strata, the trace %ux%u, %.1f MB\n", a.running ? "running" : a.reason.c_str(),
                a.lights, strata, a.traceW, a.traceH, double(a.vramBytes) / 1e6);
    check(a.running && a.lights == 1u && strata == 64u, "the new answer runs in the two eyes");
    const size_t eyeBytes = size_t(kSide) * kSide * 8u;
    const auto still = [&](const char *name) {
        enginetest::frames(e, int(strata) + 8);   // (the readback is a few frames late)
        const std::vector<unsigned char> first = s->published().areaVis.vis;
        size_t moved = 0;
        for (int f = 0; f < 24; ++f) {
            enginetest::frames(e, 1);
            const std::vector<unsigned char> now = s->published().areaVis.vis;
            if (now.size() != first.size()) { ++moved; continue; }
            for (size_t i = 0; i < now.size(); ++i) moved += now[i] != first[i];
        }
        std::printf("LAW %s %zu <= 0 bytes (of %zu, 24 frames)\n", name, moved, first.size());
        check(first.size() == 2u * eyeBytes && moved == 0u, "the product is bit-equal from frame to frame in both eyes");
        return first;
    };
    const std::vector<unsigned char> before = still("area_bits_still.rest");
    for (unsigned eye = 0; eye < 2u && before.size() == 2u * eyeBytes; ++eye) {
        size_t partial = 0;
        for (size_t i = 0; i < eyeBytes; i += 8u) partial += before[eye * eyeBytes + i] > 8u && before[eye * eyeBytes + i] < 247u;
        std::printf("   eye %u: %zu pixels in a penumbra\n", eye, partial);
        check(partial > 1000u, "THE CONTROL: the eye sees the penumbra");
    }
    enginetest::setNodePosition(s, plate, Vec3(-1.75f, 2.005f, -1.5f));
    const std::vector<unsigned char> after = still("area_bits_still.moved");
    size_t changed[2] = {};
    for (size_t i = 0; i < before.size() && after.size() == before.size(); ++i) changed[i / eyeBytes] += before[i] != after[i];
    check(changed[0] > 1000u && changed[1] > 1000u, "THE CONTROL: the lifted plate moved its shadow in each eye");
    std::printf("gi.area_bits_still: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
