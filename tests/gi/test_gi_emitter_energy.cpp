// gi.emitter_energy (energy is conserved) - AN EMITTER KEEPS ITS LIGHT AT ANY E, in the new Photon (the arm photon.module):
// read from the cards' emissive capture and from the light its probes bring the pixels. (The row held the voxel store's
// merge, which cut every emitter at 16; re-targeted by the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P1.)
// THE FIXTURE: a sealed room (8 x 4 x 8 m, 0.3 m slabs, albedo 0.5), every slab emitting E, no lamp and no sky; two arms,
// E = 100 and 1000, each its own scene. A hit returns E and its card's stored bounce, up to 2 E = 2000: over 1024, the old ray's
// ceiling, and under 65504, what a half float holds and the ray is held at (jah_rq_finite.glsl kMaxStoreRadiance).
// THE LAWS:
//   (1) THE CARDS HOLD THE MATERIAL: at a grid of points on the six inner faces the captured emissive and the card's
//       radiance (its direct light alone, and there is no light but the emission) are E, within the emissive store's half step,
//       a share of the value: RGB9E5 2^-9 (9 bits of mantissa, at least 256 of 512), R11G11B10F 2^-7 in red and green and
//       2^-6 in blue (6 and 5 bits under a leading one). The device's format is the published one.
//   (2) THE PROBES' LIGHT FOLLOWS E: every ray hits a card whose light, its bounce with it, is E times a number of the room and
//       the frame, so a pixel's indirect diffuse is too, and the picture's mean over E is the same in both arms. Both arms draw the same rays (the sequence counts
//       the frames since the scene's bind, and both read at the same frame), so what is left is rounding: two half-float
//       steps, 2 / 1024.
// RED with the ray's ceiling held at 1024: spikes/photon-rewrite/red-once/gi.emitter_energy-ceiling-1024.log (the lead repo's).
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/GiCards.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Overlay.h"
#include "jahshaka/engine/Pictures.h"
#include "jahshaka/engine/PostFx.h"
#include "jahshaka/engine/Published.h"
#include "../support/enginetesthelpers.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

using namespace jahshaka::engine;

static int failures = 0;
#define CHECK(cond, msg)                                                                                              \
    do {                                                                                                              \
        if (cond) std::printf("  ok   %s\n", msg);                                                                    \
        else { std::printf("  FAIL %s\n", msg); ++failures; }                                                         \
    } while (0)

namespace {
const float kRho = 0.5f;
const float kHalfX = 4.0f, kHalfZ = 4.0f, kHeight = 4.0f, kThick = 0.3f;
/// The frame both arms are read at: the cards at rest and the gather's mean long at its cap.
const int kReadAt = 120;

NodeId slab(Scene *s, const Vec3 &centre, const Vec3 &size, float emission)
{
    PbrParams p;
    p.albedo = Colour(kRho, kRho, kRho);
    p.roughness = 1.0f;
    p.emissive = Colour(emission, emission, emission);
    const NodeId n = s->createNode();
    MeshData d = enginetest::unitCubeMesh();
    d.cards = enginetest::boxCards(0.5f);
    s->attachMesh(n, s->createMesh(d), s->createPbrMaterial(p));
    enginetest::setNodePosition(s, n, centre);
    enginetest::setNodeScale(s, n, size);
    return n;
}
}   // namespace

int main(int, char **)
{
    std::string err;
    const auto cfg = enginetest::testEngineConfig("test-gi-emitter-energy-ogre.log");
    auto engine = Engine::create(cfg, err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    int frames = 1;
    const auto run = [&](int n) { enginetest::frames(e, n); frames += n; };
    run(1);   // (an arm is taken at the next frame's top, and a scene reads this one when its light is built)
    const float arms[2] = { 100.0f, 1000.0f };
    double ratio[2] = { -1.0, -1.0 };
    for (int k = 0; k < 2; ++k) {
        const float E = arms[k];
        View *view = e->createOffscreenView("emitter_energy", 128, 128, Colour(0, 0, 0), OffscreenContract::StillPicture);
        Scene *s = e->createScene("emitter_energy");
        if (!view || !s) { std::printf("FAIL: view/scene\n"); return 1; }
        view->setScene(s);
        if (!enginetest::requireRays(e, "the gather's rays")) return 1;
        PostFxDesc fx;
        fx.allowOffscreen = true;
        fx.hdrReadback = true;
        view->setPostFx(fx);
        s->setPhotonView(PhotonView::Diffuse);
        enginetest::declareRoutes(view, s, enginetest::Routes().gather().cards().store().photon(), k ? "E 1000" : "E 100");
        float sh[27] = {};
        s->setAmbientSh(sh);
        const float w = 2.0f * kHalfX + 2.0f * kThick, d = 2.0f * kHalfZ + 2.0f * kThick, h = kHeight + 2.0f * kThick;
        struct Wall { NodeId node; Vec3 at, n, u, v; };   // (the inner face's middle, its normal, its half extents)
        const Wall walls[6] = {
            { slab(s, Vec3(0, -0.5f * kThick, 0), Vec3(w, kThick, d), E), Vec3(0, 0, 0), Vec3(0, 1, 0), Vec3(4, 0, 0), Vec3(0, 0, 4) },
            { slab(s, Vec3(0, kHeight + 0.5f * kThick, 0), Vec3(w, kThick, d), E), Vec3(0, 4, 0), Vec3(0, -1, 0), Vec3(4, 0, 0), Vec3(0, 0, 4) },
            { slab(s, Vec3(-kHalfX - 0.5f * kThick, 2, 0), Vec3(kThick, h, d), E), Vec3(-4, 2, 0), Vec3(1, 0, 0), Vec3(0, 2, 0), Vec3(0, 0, 4) },
            { slab(s, Vec3(kHalfX + 0.5f * kThick, 2, 0), Vec3(kThick, h, d), E), Vec3(4, 2, 0), Vec3(-1, 0, 0), Vec3(0, 2, 0), Vec3(0, 0, 4) },
            { slab(s, Vec3(0, 2, -kHalfZ - 0.5f * kThick), Vec3(w, h, kThick), E), Vec3(0, 2, -4), Vec3(0, 0, 1), Vec3(4, 0, 0), Vec3(0, 2, 0) },
            { slab(s, Vec3(0, 2, kHalfZ + 0.5f * kThick), Vec3(w, h, kThick), E), Vec3(0, 2, 4), Vec3(0, 0, -1), Vec3(4, 0, 0), Vec3(0, 2, 0) } };
        enginetest::testCameraLookAt(view, Vec3(3.0f, 0.8f, 3.0f), Vec3(-3.0f, 2.6f, -3.0f));
        GiParams gi;
        gi.mode = GiMode::Vct;
        gi.quality = GiQuality::High;
        gi.ddgi = GiToggle::Off;
        gi.cards = true;
        gi.bounces = true;
        if (!s->setGlobalIllumination(gi)) { std::printf("FAIL: GI\n"); return 1; }
        e->waitForAsyncShaders();
        run(kReadAt);

        const bool shared = s->published().gi.cards.emissiveFormat == "RGB9E5";
        double worst = 0.0;   // (of the store's half step)
        size_t points = 0u;
        for (const Wall &m : walls)
            for (int i = -3; i <= 3; ++i)
                for (int j = -3; j <= 3; ++j) {
                    const float a = float(i) / 4.0f, b = float(j) / 4.0f;
                    const Vec3 p(m.at.x + a * m.u.x + b * m.v.x, m.at.y + a * m.u.y + b * m.v.y, m.at.z + a * m.u.z + b * m.v.z);
                    CardSample cs;
                    if (!s->readCardAt(p, m.n, cs, m.node) || !cs.ok) continue;
                    for (int c = 0; c < 3; ++c) {
                        const double half = E * std::ldexp(1.0, shared ? -9 : c == 2 ? -6 : -7);
                        worst = std::max({ worst, std::fabs(double(cs.emissive[c]) - E) / half, std::fabs(double(cs.radiance[c]) - E) / half });
                    }
                    ++points;
                }
        ImageF img;
        double sum = 0.0;
        if (view->readPixelsHdr(img))
            for (size_t i = 0; i < size_t(img.width) * img.height; ++i) sum += img.rgba[i * 4u + 1u];
        ratio[k] = img.width ? sum / (double(img.width) * img.height) / E : -1.0;
        const GatherStatus g = s->published().gi.gather;
        std::printf("   E %g: %zu card points, the worst |value - E| %.3f of the half step (%s); the pixels' indirect diffuse / E %.6f; %u hits, %u "
                    "with no valid card\n", E, points, worst, s->published().gi.cards.emissiveFormat.c_str(), ratio[k], g.photonHits, g.photonHitsNoCard);
        char msg[160];
        std::snprintf(msg, sizeof(msg), "(1) E %g: the cards' emissive and radiance hold the material's E within the store's step", E);
        CHECK(points == 6u * 49u && worst <= 1.0, msg);
        CHECK(g.photonHits > 0u && g.photonHitsNoCard == 0u, "every ray's hit is answered by a card");
        GiParams off;
        off.mode = GiMode::Off;
        s->setGlobalIllumination(off);
        run(2);
        view->setScene(nullptr);
        failures += enginetest::destroyView(e, view);
        e->destroyScene(s);
        run(2);
    }
    {
        char msg[160];
        std::snprintf(msg, sizeof(msg), "(2) the pixels' light over E is the same at E 100 and 1000 within two half-float "
                                        "steps (%.6f against %.6f)", ratio[1], ratio[0]);
        CHECK(ratio[0] > 0.0 && ratio[1] > 0.0 && std::fabs(ratio[1] / ratio[0] - 1.0) <= 2.0 / 1024.0, msg);
    }
    std::printf("\nframes %d\ngi.emitter_energy: %s\n", frames, failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
