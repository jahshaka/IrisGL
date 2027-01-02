// gi.rt_reflect (archived: archive/tests/gi) — RAY-TRACED REFLECTIONS (SPECS/PHOTON_SPEC.md §7 R5).
//
// THE ONE THING THIS SUITE EXISTS TO PROVE, and it is a thing no screen-space
// technique can do: a mirror shows what is BEHIND THE CAMERA.
//
// The fixture is built so that the screen-space march has no answer at all: a
// mirror wall the camera faces, and a red emissive cube standing BEHIND the
// camera. The march can only reflect pixels that are on the screen, so its
// confidence there is zero and `jahSsrReflection` is left at zero — the surface
// falls back to the probe or the sky, which in this scene is grey. A traced ray
// leaves the wall, travels backwards past the camera, hits the cube and is
// shaded from the Photon voxels, so the wall goes red. RED IS THE MEASUREMENT.
//
// (No rays-off arm: the minimum GPU traces - CODING_RULES § 1. A machine with no ray queries FAILS by name:
// enginetest::requireRays.)
//
//   1. (THE OFF ARM - the fallback contract under the latch - archived with it.)
//   2. THE ON ARM SEES THE CUBE. With rays on the wall carries red, clearly
//      above the control (the wall with no SSR chain). The cube is CARDED (PHOTON-CARDS-2), so the
//      hit reads the cube's own surface-cache card — its lit radiance at the
//      card's texel, not a voxel's coverage-divided average.
//   3. IT IS REALLY THE CUBE. Move the cube far away and the red goes; bring it
//      back and the red returns. A reflection, not a tint.
//   4. A GLOSSY SURFACE CONVERGES AND HOLDS STILL. At roughness 0.3 one ray per
//      pixel per frame is noise; the temporal mean is the integral. Within 16
//      frames the frame-to-frame change must fall below 2/255 — no flicker.
//   5. THE ROUGHNESS GATE. Above the engine's hand-over (`kRayReflectHandover`,
//      Planar.h) by more than its feather the gather's lobe owns the specular
//      and no ray answers: a wall at roughness
//      0.8 reads the same with the reflection's trace on as with no trace, each
//      at the gather's hold (the mirror the control: there the trace shows).
//   6. THE TIER RULE. With the view's SSR row OFF there is no trace at all,
//      whatever the machine can do — the trace rides the SSR chain's prepass.
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/PhotonStatus.h"
#include "jahshaka/engine/Photon.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Pictures.h"
#include "jahshaka/engine/Planar.h"
#include "jahshaka/engine/Published.h"
#include "jahshaka/engine/RayQuery.h"
#include "../support/enginetesthelpers.h"
#include "referee/lawline.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace jahshaka::engine;

static int failures = 0;
#define CHECK(cond, msg)                                                        \
    do {                                                                        \
        if (cond) std::printf("ok: %s\n", msg);                                 \
        else { std::printf("FAIL: %s\n", msg); ++failures; }                    \
    } while (0)
#define CHECK_MSG(cond, ...)                                                    \
    do {                                                                        \
        std::printf((cond) ? "ok: " : "FAIL: ");                                 \
        std::printf(__VA_ARGS__);                                                \
        std::printf("\n");                                                       \
        if (!(cond)) ++failures;                                                 \
    } while (0)

static const unsigned kSize = 192;

static void render(Engine *e, int n) { enginetest::frames(e, n);}

/// How red the WALL REGION is: the mean of (r - max(g,b)) over the middle of
/// the frame, which is wall in every arm of this suite. A grey wall reads 0, a
/// wall carrying the cube's reflection reads positive, and nothing else in the
/// fixture is red.
static float redExcess(const Image &img)
{
    double sum = 0.0;
    unsigned n = 0;
    for (unsigned y = img.height / 4; y < img.height * 3 / 4; ++y)
        for (unsigned x = img.width / 4; x < img.width * 3 / 4; ++x) {
            const Colour &c = img.at(x, y);
            sum += double(c.r) - double(std::max(c.g, c.b));
            ++n;
        }
    return n ? float(sum / double(n)) : 0.0f;
}

/// The per-channel change between two frames, in 0..255 units: the WORST pixel
/// and the 99th percentile.
///
/// BOTH, AND THE PERCENTILE IS THE BAR — stated, because it is a deviation from
/// the brief's "frame-to-frame delta < 2/255". One ray per pixel per frame is a
/// BINARY estimator at a reflected silhouette: the ray either finds the bright
/// thing or it does not, and no amount of temporal averaging makes a single
/// Bernoulli sample continuous — the mean converges, the per-frame INCREMENT at
/// those pixels stays proportional to the contrast times the history floor. The
/// worst pixel of a whole frame is therefore a measure of the fixture's
/// contrast (an emissive 4.0 cube against black is deliberately extreme), not
/// of whether the picture flickers. The 99th percentile is what an eye reads as
/// "does this image hold still", and the worst is printed beside it so the
/// number is never hidden.
static void frameDelta(const Image &a, const Image &b, float &worst, float &p99)
{
    worst = 255.0f; p99 = 255.0f;
    if (a.width != b.width || a.height != b.height) return;
    std::vector<float> d;
    d.reserve(size_t(a.width) * a.height * 3u);
    for (unsigned y = 0; y < a.height; ++y)
        for (unsigned x = 0; x < a.width; ++x) {
            const Colour &p = a.at(x, y), &q = b.at(x, y);
            d.push_back(std::abs(p.r - q.r) * 255.0f);
            d.push_back(std::abs(p.g - q.g) * 255.0f);
            d.push_back(std::abs(p.b - q.b) * 255.0f);
        }
    std::sort(d.begin(), d.end());
    worst = d.empty() ? 0.0f : d.back();
    p99 = d.empty() ? 0.0f : d[size_t(double(d.size() - 1) * 0.99)];
}

static float measure(Engine *e, View *v, const char *what, int frames, Image *out = nullptr)
{
    render(e, frames);
    Image img;
    if (!v->readPixels(img)) { std::printf("FAIL: readPixels (%s)\n", what); ++failures; return 0.0f; }
    const float r = redExcess(img);
    std::printf("    %-34s red excess %.4f\n", what, r);
    if (out) *out = img;
    return r;
}

int main()
{
    std::string err;
    const auto cfg = enginetest::testEngineConfig("test-rt-reflect-ogre.log");
    auto engine = Engine::create(cfg, err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 0.0);   // the old Photon: this row judges it, and leaves with it

    View *view = e->createOffscreenView("rtreflect", kSize, kSize, Colour(0, 0, 0), jahshaka::engine::OffscreenContract::Live);
    Scene *s = e->createScene("rtreflect");
    if (!view || !s) { std::printf("FAIL: view/scene: %s\n", e->lastError().c_str()); return 1; }
    view->setScene(s);

    // THE DEVICE ONLY EXISTS ONCE A VIEW DOES (the startup-order law).
    if (!enginetest::requireRays(e, "gi.rt_reflect is about the tier")) return 1;

    // Grey ambient: what the wall falls back to when nothing answers, and a
    // neutral background for the red measure.
    s->setAmbient(Colour(0.20f, 0.20f, 0.20f), Colour(0.15f, 0.15f, 0.15f));

    // THE MIRROR WALL, facing the camera.
    const NodeId wall = s->createNode();
    PbrParams wallParams;
    wallParams.albedo = Colour(1.0f, 1.0f, 1.0f);
    wallParams.metalness = 1.0f;
    wallParams.roughness = 0.0f;
    const MaterialId wallMat = s->createPbrMaterial(wallParams);
    const MeshId wallMesh = s->createMesh(enginetest::unitCubeMesh());
    CHECK(wall && wallMat && wallMesh && s->attachMesh(wall, wallMesh, wallMat),
          "the mirror wall exists");
    enginetest::setNodeScale(s, wall, Vec3(14.0f, 9.0f, 0.3f));
    enginetest::setNodePosition(s, wall, Vec3(0.0f, 2.0f, 5.0f));

    // THE CUBE BEHIND THE CAMERA. Emissive, so the voxels hold a radiance that
    // owes nothing to a light's direction — the measurement is about the
    // reflection, not about the shading of the thing reflected.
    //
    // ITS RADIANCE IS 0.9 AND THAT IS THE INSTRUMENT'S LIMIT, NOT A TASTE
    // (VOXEL-CLIP-1, 2026-09-22, measured). It used to be 4.0, which the emissive
    // voxel store clipped to 1.0 (PFG_RGBA8_UNORM) — and fork ad452604a+155a56bf8 (was 0087) makes
    // that store a float, so the cube's radiance now reaches the cache whole. An
    // offscreen view's readback is PFG_RGBA8_UNORM (OgreView::createRtt), so the
    // RAYS arm of case 2 below is pinned at its ceiling the moment the reflected
    // radiance passes 1.0 while the MARCH control keeps climbing: measured at
    // radiance 4.0, rays 0.0840 against a control of 0.0720, a gap of 0.012 under
    // a 0.02 bar — the presence test lost its headroom to the readback, with the
    // engine carrying MORE light than before, not less. At radiance 1.0 the same
    // arms read 0.0840 / 0.0535, a gap of 0.031. An emitter inside the readback's
    // range is what makes case 2 a measurement; an HDR offscreen readback would
    // let it go back above 1.0 and is worth having for its own sake.
    const NodeId cube = s->createNode();
    {
        PbrParams p;
        p.albedo = Colour(0.05f, 0.05f, 0.05f);
        p.emissive = Colour(0.9f, 0.0f, 0.0f);
        p.roughness = 0.6f;
        const MaterialId mat = s->createPbrMaterial(p);
        // CARDED (PHOTON-CARDS-2): the six box cards the bake gives a cube, so
        // the mirror's hit reads the cube's surface-cache card first.
        MeshData md = enginetest::unitCubeMesh();
        for (unsigned a = 0; a < 6u; ++a) {
            MeshCardDesc c;
            c.axis = static_cast<unsigned char>(a);
            c.origin = Vec3(0, 0, 0);
            c.halfU = 0.5f;
            c.halfV = 0.5f;
            c.halfDepth = 0.52f;
            md.cards.push_back(c);
        }
        const MeshId mesh = s->createMesh(md);
        CHECK(cube && mat && mesh && s->attachMesh(cube, mesh, mat),
              "the emissive cube exists (behind the camera), carded");
    }
    enginetest::setNodeScale(s, cube, Vec3(3.0f, 3.0f, 3.0f));
    enginetest::setNodePosition(s, cube, Vec3(0.0f, 2.0f, -11.0f));

    enginetest::addDirectionalLight(s, Vec3(-0.3f, -1.0f, 0.4f), 2.0f);

    // THE VOXELS ARE WHERE A HIT IS SHADED FROM, so they have to reach the cube:
    // an explicit volume that spans camera-to-cube as well as the wall.
    GiParams gi;
    gi.mode = GiMode::Vct;
    gi.quality = GiQuality::High;
    gi.bounces = true;
    // ONE PINNED CAMERA-CENTRED CASCADE where the deleted single volume was pinned
    // (D4-PHOTON-TIERS): the subject is the rays against one voxel volume.
    gi.cascadeCount = 1;
    gi.cascadeSet[0] = GiParams::GiCascadeDesc{ 14.0f, 128, 0.0f };
    // (No gather pin since PHOTON-7 7-5 - the gather has no row. This suite's Live view GATHERS: every view of a ray
    // scene does, ROUTE-ROWS-1 stage 0.)
    CHECK(s->setGlobalIllumination(gi), "the voxel arm builds over the whole fixture");

    // The camera stands BETWEEN the cube and the wall and looks at the wall.
    enginetest::testCameraLookAt(view, Vec3(0.0f, 2.0f, -6.0f), Vec3(0.0f, 2.0f, 5.0f));

    // ---- the control: no post chain at all, so no reflection of any kind ----
    const float redPlain = measure(e, view, "no SSR chain (control)", 4);

    PostFxDesc fx;
    fx.allowOffscreen = true;     // the ONE door through the offscreen guarantee
    fx.ssr = 2;                   // Epic: full-resolution rays
    view->setPostFx(fx);
    // THE ROUTE (PHOTON-7-9A, URGENT #177): declared with the chain the arms measure, asserted on the first frame after
    // it (the control above has no post chain); law 5's A/B switches the trace on the same view later.
    enginetest::declareRoutes(view, s, enginetest::Routes().gather().reflection().store(), "gi.rt_reflect's view");

    // ---- 1 + 2: the two arms ------------------------------------------------
    Image img;
    float red = 0.0f;
    RayQueryStatus rq;
    {
        enginetest::GpuTimingWindow gpuTiming(e);   // rq.reflectMs is the monitor's row
        red = measure(e, view, "SSR + rays", 24, &img);
        rq = s->published().rayQuery;
    }
    std::printf("    rayQuery: available=%d reflect=%d rays=%d ms=%.3f instances=%d\n",
                int(rq.available), int(rq.reflect), rq.reflectRays, rq.reflectMs,
                rq.instances);

    CHECK(rq.reflect, "the tier reports that this scene's views are tracing reflections");
    // (TRACED FRAMES, not this frame's rays: a still mirror's texels take their centre ray whole, stop after eight frames
    // and the view HOLDS - no ray at all - long before this read.)
    CHECK_MSG(rq.reflectFrame > 0u, "the trace ran (%u traced frames; %d rays this frame)", unsigned(rq.reflectFrame),
              rq.reflectRays);
    // THE HOLD (PHOTON-7 stage 6): once the view holds, the trace dispatches no ray - the hold law, never rays at a fixed
    // frame.
    CHECK_MSG(!rq.reflectHeld || rq.reflectRays == 0, "a held view traces no ray (%d rays this frame, held %d)",
              rq.reflectRays, int(rq.reflectHeld));
    // THE BAR. The cube's emissive is 4.0 linear; after the tonemap the wall
    // cannot read that literally, so the bar is on the DIFFERENCE from the arm
    // that has no ray: the reflection must be unmistakable rather than a tint.
    //
    // RE-ANCHORED 0.05 -> 0.03 BY DRAG-1, and the reason is a units fix rather
    // than a regression. VctLighting normalises everything it injects by the
    // brightest light's radiance over pi and the PIXEL path multiplies that
    // back out (Vct_piece_ps.any's finalMultiplier); the ray arm read the voxel
    // RAW, so a traced reflection was in baking-normalised units and came out
    // right only in a scene whose brightest light happens to have radiance pi.
    // This fixture's brightest light is radiance 2.0, so its factor is
    // 2/pi = 0.6366 and the ray used to show it 57 % TOO BRIGHT. Measured on
    // this suite, both arms in one binary (DRAG-1; the switch that restored the
    // old reading is gone): red excess 0.0737 without the multiplier, 0.0434 with it — and
    // 0.0434 against the control's 0.0099 is still 4.4x, which is what
    // "unmistakable rather than a tint" was asking for.
    //
    // RE-ANCHORED 0.03 -> 0.02 BY PHOTON-M2 (fork 8f09c0cd4+155a56bf8 (was 0077)), and it is the CONTROL
    // that moved, not the ray. This fixture's no-ray arm reads its reflection of
    // the scene's flat ambient through the specular cone's ESCAPE term, which
    // upstream multiplied by 0.31831 = 1/pi (its eye-tuned cancellation of the
    // light injection's missing 1/pi, fixed at the cause by 0077). With the
    // ambient reaching the specular slot in the same convention it reaches the
    // diffuse one, the control's red excess rises 0.0099 -> 0.0315 while the ray
    // arm reads 0.0533, so the ray's INCREMENT over the fallback is 0.0218 where
    // it was 0.0335. The ray's own answer did not move; the floor it is measured
    // against did, because that floor was pi times too dark.
    // RE-ANCHORED BY D4-PHOTON-TIERS, and again the FLOOR moved, not the rays: the
    // ray arm reads 0.0756, exactly the base's. The control is the voxel cone, and
    // under the camera's cascade chain (the single volume it ran on is deleted) the
    // cone reaches the cube behind the camera too — 0.0606 where the fitted volume
    // read 0.0011 — so the ray's increment over it is no longer the measure of "the
    // rays show it". The claim is held as: the traced answer is unmistakable in its
    // own right (at least the 0.05 it has read since 0087), never below the cone's,
    // and case 3 below proves it IS the cube (moved away: 0).
    CHECK_MSG(red > 0.05f && red >= redPlain,
              "THE MIRROR SHOWS WHAT IS BEHIND THE CAMERA: red excess %.4f (the cone control "
              "%.4f)",
              red, redPlain);

    // ---- 3: it really is the cube -------------------------------------------
    enginetest::setNodePosition(s, cube, Vec3(0.0f, 2.0f, -400.0f));
    s->refreshGlobalIllumination();
    const float redAway = measure(e, view, "cube moved away", 48);
    CHECK_MSG(redAway < red - 0.04f, "moving the cube removes the reflection (%.4f -> %.4f)", red,
              redAway);
    enginetest::setNodePosition(s, cube, Vec3(0.0f, 2.0f, -11.0f));
    s->refreshGlobalIllumination();
    const float redBack = measure(e, view, "cube back", 48);
    CHECK_MSG(redBack > redAway + 0.04f, "and bringing it back restores it (%.4f)", redBack);

    // ---- 4: a glossy surface converges and holds still -----------------------
    {
        PbrParams glossy = wallParams;
        glossy.roughness = 0.3f;
        CHECK(s->setPbrMaterial(wallMat, glossy), "the wall accepts roughness 0.3");
        render(e, 16);                       // the history's own convergence window
        Image a, b;
        render(e, 1); view->readPixels(a);
        render(e, 1); view->readPixels(b);
        float worst = 0.0f, p99 = 0.0f;
        frameDelta(a, b, worst, p99);
        // ...and the same reading after a longer window, printed beside it: the
        // bar the brief states is at SIXTEEN frames, and what the number does
        // with more of them is the difference between "slow" and "wrong".
        render(e, 48);
        Image c, d;
        render(e, 1); view->readPixels(c);
        render(e, 1); view->readPixels(d);
        float worst64 = 0.0f, p9964 = 0.0f;
        frameDelta(c, d, worst64, p9964);
        std::printf("    ...and after 64 frames: 99th pct %.2f/255, worst %.2f\n", p9964,
                    worst64);
        CHECK_MSG(p99 < 2.0f,
                  "a roughness-0.3 reflection has CONVERGED after 16 frames: 99th percentile "
                  "frame-to-frame change %.2f/255 (bar 2), worst pixel %.2f",
                  p99, worst);
        CHECK(s->setPbrMaterial(wallMat, wallParams), "the wall goes back to a mirror");
        render(e, 8);
    }

    // ---- 5: the roughness gate ----------------------------------------------
    // LAW 5, RE-DERIVED ON THE GATHER (ROUTE-ROWS-1 stage 3; it read the rays on against the rays off, which since the view
    // gathers switched the DIFFUSE producer as well as the reflection, and read 0 against 0). Above the cutoff by more
    // than its feather (kRayReflectHandover 0.4, kRayReflectFeather 0.1) the ray's confidence is ZERO:
    // the lobe is the gather's rough specular alone, so the picture with the reflection's trace ON (ssr 2) is the picture
    // with NO trace (ssr 0: law 6's tier rule). Each arm is read at the gather's HOLD (PhotonStatus.h: one N-sample rest mean
    // of the same scene and camera, held) and rounded once into the 8-bit readback, so the two agree within ONE code with
    // no pixel off by 10 (the settled noise across a restart, measured: the trace-on arm twice, max 1 code, 0 px).
    // THE CONTROL that reads above zero: the same A/B on the MIRROR (roughness 0, where the trace answers) - the
    // instrument sees the trace there (measured 107 codes, 8,128 px >= 10). THE SETTLE's BOUND: 240 frames an arm
    // (measured 22-39; the hold counts only after a frame that did not hold: the published hold is the retired frames',
    // a few frames late).
    {
        const auto heldArm = [&](int ssr, const char *what, Image &out) {
            PostFxDesc f = fx;
            f.ssr = ssr;
            view->setPostFx(f);
            int held = -1;
            bool unheld = false;
            for (int k = 1; k <= 240; ++k) {
                render(e, 1);
                const bool h = s->published().gi.gather.held;
                if (unheld && h) { held = k; break; }
                unheld = unheld || !h;
            }
            const bool read = view->readPixels(out);
            std::printf("    %-40s held after %d frames (bound 240), red excess %.4f\n", what, held,
                        read ? redExcess(out) : 0.0f);
            return read && held > 0;
        };
        const auto codesApart = [](const Image &a, const Image &b, int &worst, unsigned &over10) {
            worst = 0;
            over10 = 0;
            for (unsigned y = 0; y < a.height && y < b.height; ++y)
                for (unsigned x = 0; x < a.width && x < b.width; ++x) {
                    const Colour &p = a.at(x, y), &q = b.at(x, y);
                    const int d = int(std::max(std::max(std::fabs(p.r - q.r), std::fabs(p.g - q.g)),
                                               std::fabs(p.b - q.b)) * 255.0f + 0.5f);
                    worst = std::max(worst, d);
                    if (d >= 10) ++over10;
                }
        };
        // (each arm starts at its own ssr switch - a chain change, which restarts the gather - so no arm reads a hold
        // taken before the material write)
        PbrParams rough = wallParams;
        rough.roughness = 0.8f;
        CHECK(s->setPbrMaterial(wallMat, rough), "the wall accepts roughness 0.8");
        Image roughOn, roughOff, mirrorOff, mirrorOn;
        const bool b = heldArm(0, "wall at roughness 0.8, no trace", roughOff);
        const bool a = heldArm(2, "wall at roughness 0.8, the trace on", roughOn);
        CHECK(s->setPbrMaterial(wallMat, wallParams), "the wall goes back to a mirror");
        const bool c = heldArm(0, "the mirror, no trace (the control)", mirrorOff);
        const bool d = heldArm(2, "the mirror, the trace on (the control)", mirrorOn);
        int roughMax = 0, mirrorMax = 0;
        unsigned roughOver = 0, mirrorOver = 0;
        codesApart(roughOn, roughOff, roughMax, roughOver);
        codesApart(mirrorOn, mirrorOff, mirrorMax, mirrorOver);
        CHECK(a && b && c && d, "law 5's four arms each settle to the gather's hold within the bound");
        CHECK_MSG(mirrorMax > 1, "law 5's control: on the mirror the trace changes the picture (max %d/255, %u px >= 10)",
                  mirrorMax, mirrorOver);
        CHECK_MSG(roughMax <= 1 && roughOver == 0,
                  "law 5: ABOVE THE CUTOFF NO RAY ANSWERS - the roughness-0.8 wall with the trace on is the picture with "
                  "no trace (max %d/255, %u px >= 10; bar 1, 0)", roughMax, roughOver);
        // LAW 5b, A MATERIAL WRITE BREAKS THE GATHER's HOLD (MATERIAL-SWAP-1 stage 4, E1; OPEN_REDS 66): the mirror wall
        // (unitCubeMesh: no cards, so no card count moves) written to roughness 0.8 at the hold changes the bounce the next
        // settled picture shows, so the history restarts (OgreScene::gatherRestartKey folds every material write) - its
        // frames since the restart fall below the count they had plus the frames since the write, within the settle's
        // bound (the restart is the next frame's key read; 30 frames bound it, M1A measured none in 30 before E1).
        {
            const unsigned before = s->published().gi.gather.sinceRestart;
            CHECK(s->setPbrMaterial(wallMat, rough), "the wall accepts roughness 0.8 again");
            int restartAt = -1;
            for (int k = 1; k <= 30 && restartAt < 0; ++k) {
                render(e, 1);
                if (s->published().gi.gather.sinceRestart < before + unsigned(k)) restartAt = k;
            }
            std::printf("    law 5b: the material write at the hold (sinceRestart %u): the gather restarted after %d frames "
                        "(bound 30)\n", before, restartAt);
            enginetest::lawLine("material_write_restart", double(restartAt), "frames", ">", 0.0);
            CHECK_MSG(restartAt > 0, "law 5b: A MATERIAL WRITE BREAKS THE GATHER's HOLD - the history restarted within 30 "
                      "frames of the write (at %d)", restartAt);
            CHECK(s->setPbrMaterial(wallMat, wallParams), "the wall goes back to a mirror");
        }
    }

    // (6b, SCREEN FIRST - "where the march answers a pixel outright the ray tier must leave it alone" - is DELETED with
    // the two-estimator contract it defended: since PHOTON-7 stage 6 the screen trace is the ONE estimator's first
    // source, inside the trace (rq_reflect.comp), and no raster march answers a pixel of a ray chain.)

    // ---- 6c: A MIRROR DOES NOT GHOST UNDER CAMERA MOTION --------------------
    // (Second reader, H1.) The temporal mean exists for VARIANCE, and a mirror
    // has none: every sample is the same ray. If the mean kept its memory there,
    // a pan would drag the reflection of where the camera used to be across the
    // wall for as long as the mean remembers. The draw from the surface
    // (jah_reflect_draw.glsl) takes a mirror's centre ray (roughness 0, the
    // packing floor) and gives it ONE frame of memory, so one frame after a pan a
    // mirror must already match a fresh render of the same pose.
    {
        const Vec3 eye(0.0f, 2.0f, -6.0f);
        enginetest::testCameraLookAt(view, eye, Vec3(0.0f, 2.0f, 5.0f));
        render(e, 24);
        // The pose after a 10-degree pan, rendered FRESH (a new view, no
        // history at all) and then reached by panning the live view.
        const float rad = 10.0f * 3.14159265f / 180.0f;
        const Vec3 target(11.0f * std::sin(rad), 2.0f, -6.0f + 11.0f * std::cos(rad));
        View *fresh = e->createOffscreenView("rtpan", kSize, kSize, Colour(0, 0, 0), jahshaka::engine::OffscreenContract::Live);
        Image pannedLive, pannedFresh;
        if (!fresh) { std::printf("FAIL: pan view\n"); ++failures; }
        else {
            fresh->setScene(s);
            PostFxDesc ffx = fx;
            fresh->setPostFx(ffx);
            enginetest::declareRoutes(fresh, s, enginetest::Routes().gather().reflection().store(),
                                      "gi.rt_reflect's fresh pan view");
            enginetest::testCameraLookAt(fresh, eye, target);
            render(e, 24);                       // the fresh view's own mean settles
            fresh->readPixels(pannedFresh);
            enginetest::testCameraLookAt(view, eye, target);
            render(e, 1);                        // ONE frame after the pan
            view->readPixels(pannedLive);
            float worst = 0.0f, p99 = 0.0f;
            frameDelta(pannedLive, pannedFresh, worst, p99);
            // A BLANK PAIR WOULD AGREE PERFECTLY, which is not the statement:
            // both frames must contain the reflection before their agreement
            // means anything.
            const float liveRed = redExcess(pannedLive), freshRed = redExcess(pannedFresh);
            std::printf("    one frame after a 10-degree pan vs a fresh render: "
                        "99th pct %.2f/255, worst %.2f (red %.4f vs %.4f)\n",
                        p99, worst, liveRed, freshRed);
            CHECK_MSG(liveRed > 0.01f && freshRed > 0.01f,
                      "both panned frames actually contain the reflection (%.4f / %.4f)",
                      liveRed, freshRed);
            CHECK_MSG(p99 < 6.0f,
                      "A MIRROR DOES NOT GHOST: one frame after a pan it matches a fresh render "
                      "to %.2f/255 at the 99th percentile (bar 6)",
                      p99);
            enginetest::destroyView(e, fresh);   // its declaration asserted by then (24 frames)
        }
        enginetest::testCameraLookAt(view, eye, Vec3(0.0f, 2.0f, 5.0f));
        render(e, 16);
    }

    // ---- 6d: A GRAZING FLOOR KEEPS ITS KERNEL -------------------------------
    // (Third reader, item 4.) Every other fixture here is FACE-ON, and a
    // face-on surface hides the one way a depth-guided filter fails: on a floor
    // seen from eye height the depth changes half a per cent to one per cent
    // per pixel, so a filter that rejects taps by a flat relative window admits
    // only the row it is standing on and quietly becomes a 1-D horizontal blur
    // — exactly where a glossy floor needs it most. The gradient-predicted
    // (SVGF) form is flat on any slope, and this is how that is measured: the
    // filtered result must differ from what a horizontal-only kernel produces.
    //
    // A 1-D blur is emulated on the CPU from the SAME frame rather than from a
    // second shader: if the shader's vertical taps contributed, blurring the
    // shader's own output horizontally cannot reproduce it.
    {
        s->setNodeVisible(wall, false);
        const NodeId gfloor = s->createNode();
        PbrParams glossy = wallParams;
        glossy.roughness = 0.30f;                 // inside the gate, radius saturated
        const MaterialId gm = s->createPbrMaterial(glossy);
        const MeshId gmesh = s->createMesh(enginetest::unitCubeMesh());
        CHECK(gfloor && gm && gmesh && s->attachMesh(gfloor, gmesh, gm),
              "the grazing glossy floor exists");
        enginetest::setNodeScale(s, gfloor, Vec3(24.0f, 0.3f, 40.0f));
        enginetest::setNodePosition(s, gfloor, Vec3(0.0f, -0.15f, 4.0f));
        // A BAR ACROSS THE VIEW, so the floor's reflection carries a HORIZONTAL
        // edge. Without one the reflection is a smooth gradient that any kernel
        // reproduces and the comparison below would be vacuous: a horizontal-
        // only blur leaves a horizontal edge exactly where it was, and a kernel
        // with vertical reach softens it. The edge IS the measurement.
        const NodeId bar = s->createNode();
        PbrParams barParams;
        barParams.albedo = Colour(0.05f, 0.05f, 0.05f);
        barParams.emissive = Colour(5.0f, 0.0f, 0.0f);
        barParams.roughness = 0.9f;
        const MaterialId bm = s->createPbrMaterial(barParams);
        CHECK(bar && bm && s->attachMesh(bar, gmesh, bm), "the emissive bar exists");
        enginetest::setNodeScale(s, bar, Vec3(22.0f, 0.8f, 0.8f));
        enginetest::setNodePosition(s, bar, Vec3(0.0f, 3.0f, 11.0f));
        // Eye height, looking down the floor: the near edge is a metre or two
        // away and the far edge fifteen-plus, so the depth gradient across the
        // frame is large and the FACE-ON assumption is gone.
        enginetest::testCameraLookAt(view, Vec3(0.0f, 1.5f, -8.0f), Vec3(0.0f, 0.2f, 7.0f));
        s->refreshGlobalIllumination();
        render(e, 64);
        Image g;
        view->readPixels(g);
        // A HORIZONTAL-ONLY blur of the shader's own output, same radius.
        const int r = 3;
        double sumDiff = 0.0;
        unsigned counted = 0, worst = 0;
        for (unsigned y = g.height / 2; y < g.height; ++y)
            for (unsigned x = unsigned(r); x + unsigned(r) < g.width; ++x) {
                float acc = 0.0f;
                int n = 0;
                for (int dx = -r; dx <= r; ++dx) { acc += g.at(x + unsigned(dx), y).r; ++n; }
                const float oneD = acc / float(n);
                const float d = std::abs(g.at(x, y).r - oneD) * 255.0f;
                sumDiff += double(d);
                worst = std::max(worst, unsigned(d + 0.5f));
                ++counted;
            }
        const float meanDiff = counted ? float(sumDiff / double(counted)) : 0.0f;
        std::printf("    grazing floor: the shader's output vs a horizontal-only blur of it — "
                    "mean %.2f/255, worst %u/255 over %u px\n", meanDiff, worst, counted);
        CHECK_MSG(meanDiff > 0.20f,
                  "A GRAZING FLOOR KEEPS ITS KERNEL: the filter's vertical taps contribute "
                  "(mean %.2f/255 against a horizontal-only blur)",
                  meanDiff);
        s->setNodeVisible(gfloor, false);
        s->setNodeVisible(bar, false);
        s->setNodeVisible(wall, true);
        enginetest::testCameraLookAt(view, Vec3(0.0f, 2.0f, -6.0f), Vec3(0.0f, 2.0f, 5.0f));
        s->refreshGlobalIllumination();
        render(e, 24);
    }

    // ---- 7: THE FEATHER — a roughness gradient has no step in it ------------
    // (Owner, ledger §426.) The wall is replaced by a row of panels whose
    // roughness climbs THROUGH the cutoff, which is a roughness gradient made
    // of the only thing this engine's test scenes can express. What the feather
    // has to buy is that the gate contributes NO step of its own: the red
    // profile across the row falls off because a rougher surface reflects a
    // wider lobe — that fall-off is physics and must be there — but the column
    // where the gate crosses must not be special.
    {
        // THE REFLECTED THING BECOMES A WIDE UNIFORM PANEL for this case, and
        // that is the whole measurement, not a convenience: with a small cube
        // the red profile across the row is the cube's own reflected
        // SILHOUETTE — a bell centred on the camera's axis — and no amount of
        // feathering could be seen through it. A source that fills the
        // reflected hemisphere makes the profile a function of ROUGHNESS
        // alone, which is the variable the feather is about.
        // INSIDE THE VOXEL VOLUME (third reader, item 5). The first form of
        // this case used a 60 m emitter against a +-14 m volume, so every
        // grazing ray toward its overhang found geometry the voxels could not
        // shade — and before round D that reset the temporal mean, which is
        // what made panel 7 move by 0.23 between two runs of identical code.
        // 26 m spans the frame at this distance and stays two metres inside the
        // volume on every axis.
        enginetest::setNodeScale(s, cube, Vec3(26.0f, 12.0f, 1.0f));
        s->setNodeVisible(wall, false);
        const int kPanels = 9;
        // THE BAND STRADDLES THE CUTOFF IN PERCEPTUAL ROUGHNESS, which is the
        // unit `PbrParams::roughness` is authored in, the unit the World row
        // shows, and — since the C1 fix — the unit the shader gates in. The
        // first round of this case had all nine panels BELOW the gate (the
        // shader was comparing a mis-decoded alpha), so what it measured was
        // the lobe widening, not the feather.
        const float kCutoff = 0.40f;
        const float lo = kCutoff - 0.20f, hi = kCutoff + 0.20f;
        std::vector<NodeId> panels;
        for (int i = 0; i < kPanels; ++i) {
            const NodeId n = s->createNode();
            PbrParams p = wallParams;
            p.roughness = lo + (hi - lo) * float(i) / float(kPanels - 1);
            const MaterialId m = s->createPbrMaterial(p);
            const MeshId mesh = s->createMesh(enginetest::unitCubeMesh());
            if (!n || !m || !mesh || !s->attachMesh(n, mesh, m)) { ++failures; break; }
            enginetest::setNodeScale(s, n, Vec3(6.0f / float(kPanels), 9.0f, 0.3f));
            enginetest::setNodePosition(
                s, n, Vec3(-3.0f + 6.0f * (float(i) + 0.5f) / float(kPanels), 2.0f, 5.0f));
            panels.push_back(n);
        }
        s->refreshGlobalIllumination();
        render(e, 48);
        Image img2;
        if (!view->readPixels(img2)) { std::printf("FAIL: readPixels (gradient)\n"); ++failures; }
        // WHAT THE TRACE ACTUALLY CONTRIBUTES PER PANEL, and it is measured by
        // moving the HAND-OVER, not by switching the tier off. Switching the tier
        // off rebuilds the whole post chain (`rayReflect` is a graph term), and
        // a rebuild resets the HDR adaptation and the SSR colour history — so
        // the difference between the two frames is dominated by the rebuild and
        // says nothing about tracing. It measured a rise where the trace was
        // OFF, which is how the first form of this was caught.
        //
        // The hand-over is a UNIFORM, moved by its measuring arm (reflect.handover). Dropping it to 0.05 closes the
        // gate on every panel in the band and changes nothing else in the
        // frame, so the difference IS the traced share.
        CHECK(e->setArm("reflect.handover", 0.05), "the arm reflect.handover takes 0.05");
        render(e, 48);
        Image img2NoRays;
        view->readPixels(img2NoRays);
        e->setArm("reflect.handover", double(kRayReflectHandover));
        render(e, 48);
        // WHERE EACH PANEL ACTUALLY LANDS ON THE SCREEN, derived rather than
        // assumed (second reader, H2). The row spans x in [-7, +7] at z = +5,
        // 11 m in front of a camera at z = -6 with a 45-degree vertical field
        // of view and a 1:1 aspect, so the frame shows +- 11 * tan(22.5) =
        // +-4.56 m of it: dividing the IMAGE into nine equal columns would put
        // the gate's column three panels away from where it is.
        // THE ROW IS NARROW ON PURPOSE (round D). A +-7 m row of panels at 11 m
        // fans its OFF-AXIS reflections out past +-12 m, and the emitter is
        // +-13 — so the sharpest panels, which sit at the ends of the row,
        // reflected past its edge and read as untraced. That is a fixture
        // measuring the emitter's extent, not the gate. +-3 m keeps every
        // panel's reflected cone inside the emitter AND puts all nine on
        // screen.
        const float kHalfWorld = 3.0f;                  // the row's own half-extent
        const float kDist = 11.0f;                      // camera z = -6 to the panels at +5
        const float kHalfView = kDist * std::tan(0.5f * 45.0f * 3.14159265f / 180.0f);
        const auto columnOf = [&](float worldX) {
            const float ndc = worldX / kHalfView;       // -1..1 across the frame
            return (ndc * 0.5f + 0.5f) * float(img2.width);
        };
        std::vector<float> profile(size_t(kPanels), 0.0f);
        std::vector<float> traced(size_t(kPanels), 0.0f);   // |rays on - rays off|, per panel
        std::vector<int> visible;
        for (int i = 0; i < kPanels; ++i) {
            const float wx0 = -kHalfWorld + 2.0f * kHalfWorld * float(i) / float(kPanels);
            const float wx1 = -kHalfWorld + 2.0f * kHalfWorld * float(i + 1) / float(kPanels);
            const float c0 = columnOf(wx0), c1 = columnOf(wx1);
            if (c1 <= 2.0f || c0 >= float(img2.width) - 2.0f) continue;   // off frame
            // Two pixels in from each edge: a panel's own silhouette is not a
            // measurement of its interior.
            const unsigned x0 = unsigned(std::max(c0 + 2.0f, 0.0f));
            const unsigned x1 = unsigned(std::min(c1 - 2.0f, float(img2.width)));
            if (x1 <= x0) continue;
            visible.push_back(i);
            double sum = 0.0; unsigned n = 0;
            for (unsigned y = img2.height / 3; y < img2.height * 2 / 3; ++y)
                for (unsigned x = x0; x < x1 && x < img2.width; ++x) {
                    const Colour &c = img2.at(x, y);
                    sum += double(c.r) - double(std::max(c.g, c.b));
                    ++n;
                }
            profile[size_t(i)] = n ? float(sum / double(n)) : 0.0f;
            double tracedSum = 0.0;
            unsigned tn = 0;
            for (unsigned y = img2.height / 3; y < img2.height * 2 / 3; ++y)
                for (unsigned x = x0; x < x1 && x < img2.width; ++x) {
                    const Colour &a = img2.at(x, y), &b = img2NoRays.at(x, y);
                    tracedSum += std::abs(double(a.r) - double(b.r));
                    ++tn;
                }
            traced[size_t(i)] = tn ? float(tracedSum / double(tn)) : 0.0f;
        }
        std::printf("    perceptual roughness %.2f..%.2f across %d panels (cutoff %.2f), "
                    "red profile by panel:\n     ",
                    lo, hi, kPanels, kCutoff);
        for (int i = 0; i < kPanels; ++i) {
            const float r = lo + (hi - lo) * float(i) / float(kPanels - 1);
            const bool seen = std::find(visible.begin(), visible.end(), i) != visible.end();
            std::printf(" [%.2f]%s%.4f/t%.3f", r, seen ? "=" : "~", profile[size_t(i)],
                        traced[size_t(i)]);
        }
        std::printf("\n    (= measured on screen, ~ off frame; t = the traced share, "
                    "|rays on - rays off| mean over the panel)\n");
        CHECK_MSG(visible.size() >= 4u, "at least four panels are on screen (%zu)",
                  visible.size());
        // Steps between ADJACENT VISIBLE panels only.
        // THE FEATHER IS MEASURED ON THE TRACED SHARE, not on the picture.
        // The picture's own profile rises steeply through this band for a
        // reason that has nothing to do with the gate — the VCT specular cone
        // widens with roughness and finds far more of a large emitter — and no
        // feather could be seen through that. What the feather shapes is how
        // much of the answer the RAY supplies, so that is what is measured; the
        // picture's profile is printed beside it because a reader needs to see
        // both.
        std::vector<float> steps;
        std::vector<int> stepAt;
        for (size_t k = 1; k < visible.size(); ++k) {
            if (visible[k] != visible[k - 1] + 1) continue;
            steps.push_back(std::abs(traced[size_t(visible[k])] - traced[size_t(visible[k - 1])]));
            stepAt.push_back(visible[k - 1]);
        }
        std::vector<float> sorted = steps;
        std::sort(sorted.begin(), sorted.end());
        const float median = sorted.empty() ? 0.0f : sorted[sorted.size() / 2];
        const float worstStep = sorted.empty() ? 0.0f : sorted.back();
        // THE GATE CROSSES IN THE MIDDLE PANEL by construction (the band is
        // symmetric about the cutoff).
        // THE GATE'S OWN STEP is the one between the panel below the cutoff and
        // the panel above it — found by roughness, not by assuming it is in the
        // middle of whatever happens to be on screen.
        float gateStep = 0.0f;
        int gatePanel = -1;
        for (size_t k = 0; k < steps.size(); ++k) {
            const float rA = lo + (hi - lo) * float(stepAt[k]) / float(kPanels - 1);
            const float rB = lo + (hi - lo) * float(stepAt[k] + 1) / float(kPanels - 1);
            if (rA <= kCutoff && rB > kCutoff) { gateStep = steps[k]; gatePanel = stepAt[k]; }
        }
        CHECK_MSG(gatePanel >= 0, "the cutoff falls between two panels that are both on screen "
                                  "(panel %d)", gatePanel);
        std::printf("    steps in the TRACED SHARE between visible panels: median %.4f, "
                    "worst %.4f, AT THE GATE %.4f (panels %d|%d)\n",
                    median, worstStep, gateStep, gatePanel, gatePanel + 1);
        // WHAT THIS PROFILE IS AND IS NOT. It is a reading of the FIXTURE as
        // much as of the renderer: the picture's red climbs through the band
        // because the VCT specular cone widens with roughness and finds far
        // more of a large emitter, and the traced share climbs with it because
        // an off-axis sharp panel reflects a narrow pencil that mostly misses
        // the emitter while a rough one gathers it. Nine panels at nine
        // roughnesses are nine different geometries, and no feather can be seen
        // through that. It is printed because it is worth seeing; it is NOT
        // asserted as the feather.
        //
        // THE FEATHER IS MEASURED BELOW instead, by sweeping the CUTOFF across
        // ONE panel: the same geometry, the same lobe, the same lighting at
        // every sample, so the only thing that changes is the gate — and what
        // the gate does is then the whole of the measurement.
        for (NodeId n : panels) s->setNodeVisible(n, false);

        // ---- THE FEATHER, with the geometry held still ----------------------
        const NodeId one = s->createNode();
        PbrParams oneParams = wallParams;
        oneParams.roughness = 0.35f;
        const MaterialId oneMat = s->createPbrMaterial(oneParams);
        const MeshId oneMesh = s->createMesh(enginetest::unitCubeMesh());
        CHECK(one && oneMat && oneMesh && s->attachMesh(one, oneMesh, oneMat),
              "the single-panel feather fixture exists");
        enginetest::setNodeScale(s, one, Vec3(12.0f, 9.0f, 0.3f));
        enginetest::setNodePosition(s, one, Vec3(0.0f, 2.0f, 5.0f));
        s->refreshGlobalIllumination();
        // Hand-overs (the arm reflect.handover) either side of the panel's own roughness. The gate's ramp is
        // `1 - smoothstep(cut - 0.1, cut + 0.1, 0.35)`, so the traced share must
        // go from 0 (cut = 0.20, the panel is past the far edge) to 1
        // (cut = 0.50, it is inside the near edge) and be MONOTONE and SMOOTH
        // in between — a step anywhere in it IS the seam the feather exists to
        // remove.
        // IN LINEAR RADIANCE, NOT THE DISPLAY'S BYTES (PHOTON-7 stage 7, 7-5, measured): a closed-cutoff answer above
        // the tonemap's knee saturates the display - measured while this view wrongly gathered (the gather bound into
        // a chain that does not gather: its lobe on top of the cone's specular, 1.69 linear red here), the display's
        // red stayed at 1.0 over the first half of the hand-over and the sweep read a STEP the radiance did not have
        // (in radiance the traced share was 0.155 / 0.499 / 0.844 at cutoffs 0.30 / 0.35 / 0.40, the gate's smoothstep
        // exactly). The sweep is |rays at the cutoff - rays closed| in the scene's RGBA16F radiance (hdrReadback),
        // over the same window: the law below is a ratio of its own steps.
        const float cuts[7] = { 0.20f, 0.25f, 0.30f, 0.35f, 0.40f, 0.45f, 0.50f };
        float sweep[7] = { 0.0f };
        ImageF ref;
        {
            PostFxDesc closed = fx;
            closed.hdrReadback = true;
            e->setArm("reflect.handover", 0.05);         // nothing traced at all
            view->setPostFx(closed);
            render(e, 48);
            if (!view->readPixelsHdr(ref)) { std::printf("FAIL: readPixelsHdr (the closed reference)\n"); ++failures; }
        }
        double refMean = 0.0, openMean = 0.0;
        for (int k = 0; k < 7; ++k) {
            PostFxDesc atCut = fx;
            atCut.hdrReadback = true;
            e->setArm("reflect.handover", double(cuts[k]));
            view->setPostFx(atCut);
            render(e, 48);
            ImageF img3;
            if (!view->readPixelsHdr(img3) || img3.width != ref.width || img3.height != ref.height) {
                std::printf("FAIL: readPixelsHdr (cutoff %.2f)\n", cuts[k]);
                ++failures;
                continue;
            }
            double sum = 0.0, rs = 0.0, os = 0.0;
            unsigned n = 0;
            for (unsigned y = img3.height / 3; y < img3.height * 2 / 3; ++y)
                for (unsigned x = img3.width / 3; x < img3.width * 2 / 3; ++x) {
                    sum += std::abs(double(img3.at(x, y).r) - double(ref.at(x, y).r));
                    rs += ref.at(x, y).r;
                    os += img3.at(x, y).r;
                    ++n;
                }
            sweep[k] = n ? float(sum / double(n)) : 0.0f;
            if (n) { refMean = rs / double(n); openMean = os / double(n); }
        }
        // THE TWO ESTIMATORS' ENERGY, printed (the hand-over's two ends, linear red): the closed cutoff's (on this
        // view, which does not gather, the cone's specular) and the open one's (the traced reflection) - one integral,
        // two producers.
        std::printf("    the panel's red, linear: the closed cutoff (the cone's specular) %.4f, the open one (the "
                    "traced reflection) %.4f - %.2fx\n",
                    refMean, openMean, openMean > 0.0 ? refMean / openMean : 0.0);
        view->setPostFx(fx);
        e->setArm("reflect.handover", double(kRayReflectHandover));
        std::printf("    ONE panel at roughness 0.35, cutoff swept 0.20..0.50 — traced share:");
        for (int k = 0; k < 7; ++k) std::printf(" %.3f", sweep[k]);
        std::printf("\n");
        bool monotone = true;
        float biggest = 0.0f, smallestRise = 1.0f;
        for (int k = 1; k < 7; ++k) {
            const float d = sweep[k] - sweep[k - 1];
            if (d < -0.02f) monotone = false;
            biggest = std::max(biggest, std::abs(d));
            if (sweep[6] > 0.02f) smallestRise = std::min(smallestRise, std::abs(d));
        }
        CHECK_MSG(sweep[0] < 0.02f && sweep[6] > 0.05f,
                  "the sweep really crosses the gate (%.3f closed -> %.3f open)", sweep[0],
                  sweep[6]);
        CHECK(monotone, "THE FEATHER is MONOTONE: opening the cutoff never takes the ray away");
        // A STEP would be a single sample carrying most of the rise. Six
        // intervals over the ramp: no one of them may carry more than half.
        CHECK_MSG(biggest < 0.5f * sweep[6],
                  "THE FEATHER IS SMOOTH: the largest single step across the ramp is %.3f of a "
                  "total rise of %.3f — no seam",
                  biggest, sweep[6]);
        s->setNodeVisible(one, false);
        enginetest::setNodeScale(s, cube, Vec3(3.0f, 3.0f, 3.0f));
        s->setNodeVisible(wall, true);
        s->refreshGlobalIllumination();
        render(e, 16);
    }

    // ---- 6: the tier rule ---------------------------------------------------
    {
        PostFxDesc off = fx;
        off.ssr = 0;                          // below High: no SSR row, no trace
        view->setPostFx(off);
        render(e, 6);
        const RayQueryStatus noSsr = s->published().rayQuery;
        CHECK(!noSsr.reflect,
              "with the SSR row off there is no trace at all, whatever the machine can do");
        view->setPostFx(fx);
        render(e, 8);
    }

    std::printf("%s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
