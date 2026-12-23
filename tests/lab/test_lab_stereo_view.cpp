// lab.stereo_view (PHOTON P1, commit 6; the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4) - EACH EYE OF A STEREO VIEW IS
// THAT EYE's OWN CAMERA. A view of Engine::createStereoView with its pair pushed (View::setEyePair: the head turned and
// raised, the eyes 0.4 m apart in ITS axes, the right one with an off-centre frustum), over the furnace of lab.reference_verb with a
// lamp in it, so the two eyes' pictures differ. The reference is taken of both eyes in one dispatch (View::referenceCamera,
// eye 0 and 1), then of each eye alone.
//   camera - each eye's origin is head x inHead and its ray at the picture's corner the one its tangents give, by the closed
//            form of a head turned 90 degrees about +Y, within 1e-6 (the float's arithmetic on numbers under 2);
//   take   - the pair's picture of an eye equals the eye's own WITHIN THEIR ERROR: over blocks of 8 x 8 pixels the summed
//            difference is under 5 standard errors (the two takes' own SEs; 2 eyes x 64 blocks x 3 channels = 384 bounds at
//            5.7e-7 each, a false red in 4500 runs; 64 pixels of 31 degrees of freedom each: no Student tail). Not
//            equal bits: the kernel's draw holds the camera's index;
//   CONTROL - the left eye's picture against the right eye's own fails the same bound.
// A mono view's second eye is refused by name.
// RED ONCE (the lead repo's spikes/photon-rewrite/red-once/lab.stereo_view.txt): the two eye cameras set equal.
#include "jahshaka/engine/Camera.h"
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/Lights.h"
#include "jahshaka/engine/Reference.h"
#include "../support/enginetesthelpers.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace jahshaka::engine;

static int gFailures = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("ok:   "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    else { std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); ++gFailures; } std::fflush(stdout); } while (0)

namespace {

constexpr unsigned kSide = 64u, kBlock = 8u;

/// The worst block's difference in standard errors: eye `ea` of `a` against eye `eb` of `b`, the whole picture's term.
double worstBlock(const ReferenceAnswer &a, unsigned ea, const ReferenceAnswer &b, unsigned eb)
{
    const size_t whole = size_t(ReferenceTerm::Whole), eye = size_t(kSide) * kSide * 3u;
    double worst = 0.0;
    for (unsigned by = 0; by < kSide; by += kBlock)
        for (unsigned bx = 0; bx < kSide; bx += kBlock)
            for (unsigned c = 0; c < 3u; ++c) {
                double d = 0.0, var = 0.0;
                for (unsigned y = by; y < by + kBlock; ++y)
                    for (unsigned x = bx; x < bx + kBlock; ++x) {
                        const size_t i = (size_t(y) * kSide + x) * 3u + c;
                        const double sa = a.se[whole][ea * eye + i], sb = b.se[whole][eb * eye + i];
                        d += a.mean[whole][ea * eye + i] - b.mean[whole][eb * eye + i];
                        var += sa * sa + sb * sb;
                    }
                worst = std::max(worst, std::fabs(d) / std::sqrt(std::max(var, 1e-30)));
            }
    return worst;
}

double off(const float (&got)[3], double x, double y, double z)
{
    return std::max({ std::fabs(got[0] - x), std::fabs(got[1] - y), std::fabs(got[2] - z) });
}

}   // namespace

int main()
{
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-lab-stereo-view-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    View *view = e->createStereoView("pair", kSide, kSide, Colour(0, 0, 0), OffscreenContract::Live);
    if (!view) { std::printf("FAIL: createStereoView: %s\n", e->lastError().c_str()); return 1; }
    Scene *scene = e->createScene("pair");
    view->setScene(scene);
    scene->setAmbient(Colour(0, 0, 0), Colour(0, 0, 0));
    if (!enginetest::requireRays(e, "the reference traces the scene's own structure")) return 1;

    PbrParams wall;
    wall.albedo = Colour(0.5f, 0.5f, 0.5f);
    wall.metalness = 0.0f;
    wall.roughness = 1.0f;
    wall.specularColour = Colour(0.0f, 0.0f, 0.0f);
    wall.emissive = Colour(0.05f, 0.05f, 0.05f);
    const MaterialId mat = scene->createPbrMaterial(wall);
    const MeshId cube = scene->createMesh(enginetest::unitCubeMesh());
    for (int axis = 0; axis < 3; ++axis)
        for (float side : { -1.1f, 1.1f }) {
            const NodeId n = scene->createNode();
            scene->attachMesh(n, cube, mat);
            scene->setNodeTransform(n, Vec3(axis == 0 ? side : 0.0f, axis == 1 ? side : 0.0f, axis == 2 ? side : 0.0f), Quat(),
                                    Vec3(axis == 0 ? 0.2f : 2.4f, axis == 1 ? 0.2f : 2.4f, axis == 2 ? 0.2f : 2.4f));
        }
    const NodeId lamp = scene->createNode();
    scene->setNodeTransform(lamp, Vec3(-0.3f, 0.5f, -0.4f), Quat(), Vec3(1, 1, 1));
    LightDesc l;
    l.type = LightType::Point;
    l.intensity = 0.5f;
    l.range = 10.0f;
    l.sourceRadius = 0.05f;
    l.castShadows = true;
    if (!scene->setLight(lamp, l)) { std::printf("FAIL: setLight\n"); return 1; }

    // the head at (0.1, 0.2, 0.3), turned 90 degrees about +Y: its right (+X) is the world's -Z, its forward (-Z) the world's -X
    EyePair pair;
    const float s = std::sqrt(0.5f);
    pair.headPosition = Vec3(0.1f, 0.2f, 0.3f);
    pair.headOrientation = Quat(0.0f, s, 0.0f, s);
    for (int i = 0; i < 2; ++i) {
        EyePair::Eye &x = pair.eye[i];
        x.position = Vec3(i ? 0.2f : -0.2f, 0.0f, 0.0f);
        x.left = i ? -0.5f : -1.0f;
        x.right = 1.0f;
        x.bottom = -1.0f;
        x.top = 1.0f;
    }
    CHECK(view->setEyePair(pair), "the pair is pushed (%s)", e->lastError().c_str());
    enginetest::frames(e, 3);   // the structure is built in a frame; the camera is the last drawn frame's

    ReferenceQuestion q;
    q.width = q.height = kSide;
    q.samplesPerBatch = 256u;
    q.cameras = 2u;
    const bool cams = view->referenceCamera(q.camera[0], 0u) && view->referenceCamera(q.camera[1], 1u);
    CHECK(cams, "both eyes' cameras (%s)", cams ? "" : e->lastError().c_str());
    double worst = 0.0;
    for (int i = 0; i < 2; ++i) {   // the ray at ndc (-1, 1): forward + right x left + up x top
        const ReferenceCamera &c = q.camera[i];
        const float corner[3] = { c.z[0] - c.x[0] + c.y[0], c.z[1] - c.x[1] + c.y[1], c.z[2] - c.x[2] + c.y[2] };
        worst = std::max({ worst, off(c.origin, 0.1, 0.2, i ? 0.1 : 0.5), off(corner, -1.0, 1.0, i ? 0.5 : 1.0) });
    }
    std::printf("LAW lab.stereo_view.camera %.3g x <= 1e-06\n", worst);
    CHECK(worst <= 1e-6, "camera: each eye is head x inHead with its own tangents, off by %.3g", worst);

    ReferenceAnswer both, alone[2];
    bool ok = scene->reference(q, both) && both.refusals.empty();
    for (int i = 0; i < 2; ++i) {
        ReferenceQuestion one = q;
        one.cameras = 1u;
        one.camera[0] = q.camera[i];
        ok = ok && scene->reference(one, alone[i]) && alone[i].refusals.empty();
    }
    CHECK(ok, "the three takes (%s)", ok ? "" : e->lastError().c_str());
    if (ok) {
        const double left = worstBlock(both, 0u, alone[0], 0u), right = worstBlock(both, 1u, alone[1], 0u),
                     crossed = worstBlock(both, 0u, alone[1], 0u);
        std::printf("LAW lab.stereo_view.left %.3f SE <= 5\nLAW lab.stereo_view.right %.3f SE <= 5\n", left, right);
        CHECK(left <= 5.0 && right <= 5.0, "take: each eye of the pair is its own take, the worst block %.2f and %.2f SE", left, right);
        CHECK(crossed > 5.0, "CONTROL: the left eye against the right eye's own take, %.1f SE", crossed);
    }

    View *mono = e->createOffscreenView("mono", kSide, kSide, Colour(0, 0, 0), OffscreenContract::Live);
    ReferenceCamera none;
    CHECK(mono && !mono->referenceCamera(none, 1u) && !mono->setEyePair(pair), "a mono view has no second eye and takes no pair (%s)",
          e->lastError().c_str());

    std::printf("%s\n", gFailures ? ("lab.stereo_view: FAILED (" + std::to_string(gFailures) + ")").c_str() : "lab.stereo_view: PASSED");
    return gFailures ? 1 : 0;
}
