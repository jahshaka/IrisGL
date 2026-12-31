// gi.card_bounce_fixed_point - THE CARDS' STORED BOUNCE IS THE RADIOSITY SOLUTION OF A SEALED ROOM, AND NOTHING OF IT REACHES
// THE OUTSIDE (the arm photon.module; the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P2). It replaces
// gi.card_closed_form, whose subject was the old cards' gather.
// THE ROOM: 1.6 x 0.8 x 1.6 m, 0.1 m slabs, every seam overlapped, each slab carded; every wall emits E and reflects; no lamp,
// a black world. Small, so that every resident card is visited in every frame (asserted): the visits are then rounds.
// THE CLOSED FORM: a sealed room loses no light, so the light arriving over its walls' area is what leaves them:
//     L = E + a L,   L = E / ( 1 - a ),
// L the mean radiance over a texel's hemisphere (what the bounce layer holds), a the surface's hemispherical albedo.
//   matte  no specular layer: a = rho, the walls send the same light every way, so EVERY texel holds L;
//   lobe   the default dielectric at roughness 1: a = rho ( 1 - Es-bar ) + Es-bar, Es-bar = F0 A-bar + B-bar by direct
//          integration (irisgl/lab/ggx_albedo.h, never the engine's tables). The lobe leans on the view's angle, so a texel's
//          light depends on where it is, and the closed form holds for the AREA's MEAN alone.
// THE VISITS (card_rounds.h, the derivation): v rounds after the last card was admitted a texel is short of L by at most the
// share e( v ). The row waits for the v that brings e( v ) L under half a store step: a count of rounds, never a rest.
// THE ERRORS, each derived: a texel's is the published SE and the store's rounding (card_rounds.h storeVariance) in quadrature;
// SE, the area mean's, sqrt of their squares' sum, over n; the material's step, the albedo's 16-bit code over pi, moves L by L^2 / E times half
// of it; e( v ) L pulls one way, down.
// THE LAWS:
//   (1) THE SIZE: the six inner faces' area mean, a 0.1 m midpoint grid, is within 3 x SE + the step of L, less e( v ) L.
//   (2) THE NOISE (matte): the 99th percentile over the texels of |texel - L| over its error is at most 3 (the family form: a
//       right estimator's own is 2.58).
//   (3) FROM THE OTHER SIDE, NOTHING: the +x wall's outer face, held resident by cards.force and visited as often, holds a
//       bounce of exactly 0 and a direct light of E within a store step.
// RED ONCE: the albedo in photonCardRadiance (jah_photon_hit.glsl) 1 % low.
// ITS LIMIT: every direction carries nearly the same light here, so a wrong pattern of directions cannot turn it red.
// A SESSION (irisgl/tests/support/session.h): one boot, a verdict a room. Counted in frames.
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/GiCards.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Published.h"
#include "../support/enginetesthelpers.h"
#include "../support/session.h"
#include "lab/ggx_albedo.h"
#include "card_rounds.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace jahshaka::engine;

static int failures = 0;
#define CHECK(cond, msg)                                                                                              \
    do {                                                                                                              \
        if (cond) std::printf("  ok   %s\n", msg);                                                                    \
        else { std::printf("  FAIL %s\n", msg); ++failures; }                                                         \
    } while (0)

namespace {
// (E chosen so that L lies inside one binade of the half float, [1, 2): one store step)
const float kE = 0.75f, kRho = 0.5f;
const float kHalf = 0.8f, kHeight = 0.8f, kThick = 0.1f, kStep = 0.1f;
const double kStoreStep = 1.0 / 1024.0;

NodeId slab(Scene *s, const Vec3 &centre, const Vec3 &size, bool lobe)
{
    PbrParams p;
    p.albedo = Colour(kRho, kRho, kRho);
    p.roughness = 1.0f;
    if (!lobe) p.specularColour = Colour(0.0f, 0.0f, 0.0f);
    p.emissive = Colour(kE, kE, kE);
    const NodeId n = s->createNode();
    MeshData d = enginetest::unitCubeMesh();
    d.cards = enginetest::boxCards(0.5f);
    s->attachMesh(n, s->createMesh(d), s->createPbrMaterial(p));
    enginetest::setNodePosition(s, n, centre);
    enginetest::setNodeScale(s, n, size);
    return n;
}
}   // namespace

int main(int argc, char **argv)
{
    if (argc < 3) {
        std::printf("FAIL: usage: test_gi_card_bounce_fixed_point <row> <verdict>... (matte | lobe)\n");
        return 1;
    }
    for (int a = 2; a < argc; ++a)
        if (std::string(argv[a]) != "matte" && std::string(argv[a]) != "lobe") {
            std::printf("FAIL: unknown verdict '%s' (matte | lobe)\n", argv[a]);
            return 1;
        }
    const std::string row = argv[1];
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-card-bounce-fixed-point-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    int frames = 1;
    const auto run = [&](int n) { enginetest::frames(e, n); frames += n; };
    run(1);   // (an arm is taken at the next frame's top, and a scene reads this one when its light is built)
    const auto room = [&](bool lobe) {
        const double a = lobe ? ggxalbedo::coupledLobe(1.0).whole(double(kRho)) : double(kRho);
        const double L = double(kE) / (1.0 - a);
        double left = 1.0;
        const unsigned visits = cardrounds::roundsFor(a, 0.5 * kStoreStep / L, left);
        View *in = e->createOffscreenView("fixed_point", 128, 128, Colour(0, 0, 0), OffscreenContract::StillPicture);
        Scene *s = e->createScene("fixed_point");
        if (!in || !s) { std::printf("FAIL: view/scene\n"); ++failures; return; }
        in->setScene(s);
        if (!enginetest::requireRays(e, "the cards' bounce is traced")) { ++failures; return; }
        PostFxDesc fx;
        fx.allowOffscreen = true;
        in->setPostFx(fx);
        enginetest::declareRoutes(in, s, enginetest::Routes().gather().cards().store().photon(), "gi.card_bounce_fixed_point's view");
        float sh[27] = {};
        s->setAmbientSh(sh);
        const float t = kThick, w = 2.0f * (kHalf + t), h = kHeight + 2.0f * t, far = kHalf + 0.5f * t, mid = 0.5f * kHeight;
        const NodeId walls[6] = {
            slab(s, Vec3(0, -0.5f * t, 0), Vec3(w, t, w), lobe), slab(s, Vec3(0, kHeight + 0.5f * t, 0), Vec3(w, t, w), lobe),
            slab(s, Vec3(-far, mid, 0), Vec3(t, h, w), lobe),    slab(s, Vec3(far, mid, 0), Vec3(t, h, w), lobe),
            slab(s, Vec3(0, mid, -far), Vec3(w, h, t), lobe),    slab(s, Vec3(0, mid, far), Vec3(w, h, t), lobe) };
        e->setArm("cards.force", double(unsigned(walls[3]) * 64u + 63u));   // (nothing in the room reads the wall's outside)
        enginetest::testCameraLookAt(in, Vec3(0.6f, 0.16f, 0.6f), Vec3(-0.6f, 0.52f, -0.6f));
        GiParams gi;
        gi.mode = GiMode::Vct;
        gi.quality = GiQuality::High;
        gi.ddgi = GiToggle::Off;
        gi.cards = true;
        gi.bounces = true;
        if (!s->setGlobalIllumination(gi)) { std::printf("FAIL: GI\n"); ++failures; return; }
        e->waitForAsyncShaders();
        const cardrounds::Rounds r = cardrounds::run(s, visits, 1500, [&] { run(1); });
        const CardCacheStatus::BounceCounts rays = s->published().gi.cards.bounce;
        std::printf("   the rays of %llu dispatches: %llu hits, %llu with no card, %llu backs, %llu to the sky; %llu texels gathered, %llu "
                    "covered\n", rays.dispatches, rays.hits, rays.noCard, rays.back, rays.sky, rays.texels, rays.covered);
        // THE TEXELS
        std::vector<CardSample> inner;
        size_t asked = 0;
        const auto read = [&](std::vector<CardSample> &out, NodeId wall, const Vec3 &p, const Vec3 &n) {
            CardSample cs;
            ++asked;
            if (s->readCardAt(p, n, cs, wall) && cs.ok && cs.lit && cs.bounceVisits >= float(cards::kCapVisits)) out.push_back(cs);
        };
        const int across = int(2.0f * kHalf / kStep + 0.5f), up = int(kHeight / kStep + 0.5f);
        for (int i = 0; i < across; ++i) {
            const float u = -kHalf + kStep * (float(i) + 0.5f);
            for (int j = 0; j < across; ++j) {
                const float v = -kHalf + kStep * (float(j) + 0.5f);
                read(inner, walls[0], Vec3(u, 0, v), Vec3(0, 1, 0));
                read(inner, walls[1], Vec3(u, kHeight, v), Vec3(0, -1, 0));
            }
            for (int j = 0; j < up; ++j) {
                const float y = kStep * (float(j) + 0.5f);
                read(inner, walls[2], Vec3(-kHalf, y, u), Vec3(1, 0, 0));
                read(inner, walls[3], Vec3(kHalf, y, u), Vec3(-1, 0, 0));
                read(inner, walls[4], Vec3(u, y, -kHalf), Vec3(0, 0, 1));
                read(inner, walls[5], Vec3(u, y, kHalf), Vec3(0, 0, -1));
            }
        }
        const size_t askedIn = asked;
        const auto mean3 = [](const float *c) { return (double(c[0]) + double(c[1]) + double(c[2])) / 3.0; };
        const double store = cardrounds::storeVariance(kStoreStep);
        double sum = 0.0, squares = 0.0, lo = 1e30, hi = -1e30;
        for (const CardSample &c : inner) {
            const double x = mean3(c.bounce);
            sum += x;
            squares += double(c.bounceSe) * double(c.bounceSe) + store;
            lo = std::min(lo, x);
            hi = std::max(hi, x);
        }
        const double n = double(std::max<size_t>(inner.size(), 1u)), mean = sum / n;
        const double se = std::sqrt(squares) / n;
        const double step = L * L / double(kE) * 0.5 * 3.14159265358979 / 65535.0;
        const double off = mean - L, below = 3.0 * se + step + left * L, above = 3.0 * se + step;
        std::printf("   %s: a %.6f, L %.6f; %u whole rounds (%u asked) after %d frames, %u cards resident; e(v) L %.6f\n",
                    lobe ? "lobe" : "matte", a, L, r.made, visits, r.frames, r.resident, left * L);
        std::printf("   INNER %zu of %zu texels, their mean %.6f: %+.6f of L (%+.4f %%), allowed -%.6f .. +%.6f (SE %.6f); the texels %.5f .. %.5f\n", inner.size(), askedIn, mean, off, 100.0 * off / L,
                    below, above, se, lo, hi);
        CHECK(r.made >= visits, "every resident card is visited in every frame, for the visits the closed form needs");
        CHECK(inner.size() == askedIn && off >= -below && off <= above,
              "(1) THE SIZE: the inner faces' mean bounce is E / (1 - a) within 3 SE, the material's step and the visits' rest");
        if (!lobe) {
            std::vector<double> z;
            for (const CardSample &c : inner) {
                const double x = mean3(c.bounce), d = x > L ? x - L : std::max(0.0, L - left * L - x);
                z.push_back(d / std::sqrt(double(c.bounceSe) * double(c.bounceSe) + store));
            }
            std::sort(z.begin(), z.end());
            const double p99 = z.empty() ? 1e30 : z[size_t(std::ceil(0.99 * double(z.size()))) - 1u];
            std::printf("   NOISE n %zu: the 99th percentile %.3f, the largest %.3f of the texel's error (the store's part %.6f)\n",
                        z.size(), p99, z.empty() ? 0.0 : z.back(), std::sqrt(store));
            CHECK(p99 <= 3.0, "(2) THE NOISE: the 99th percentile of a texel's distance from L is within 3 of its error");
        }
        std::vector<CardSample> outer;
        asked = 0;
        for (int i = 0; i < across; ++i)
            for (int j = 0; j < up; ++j)
                read(outer, walls[3], Vec3(kHalf + t, kStep * (float(j) + 0.5f), -kHalf + kStep * (float(i) + 0.5f)), Vec3(1, 0, 0));
        double worst = 0.0, direct = 0.0;
        for (const CardSample &c : outer)
            for (int k = 0; k < 3; ++k) {
                worst = std::max(worst, std::fabs(double(c.bounce[k])));
                direct = std::max(direct, std::fabs(double(c.radiance[k]) - double(kE)));
            }
        std::printf("   OUTER %zu of %zu texels: the largest bounce %.8f, the direct light off E by at most %.8f\n", outer.size(),
                    asked, worst, direct);
        CHECK(outer.size() == asked && worst == 0.0 && direct <= kStoreStep,
              "(3) FROM THE OTHER SIDE, NOTHING: the outer face holds no bounce, and E");
        e->setArm("cards.force", 0.0);
        GiParams none;
        none.mode = GiMode::Off;
        s->setGlobalIllumination(none);
        run(2);
        in->setScene(nullptr);
        failures += enginetest::destroyView(e, in);
        e->destroyScene(s);
        run(2);
    };
    enginetest::Session session(row);
    for (int a = 2; a < argc; ++a) {
        const std::string v = argv[a];
        const int before = failures;
        session.begin(v);
        room(v == "lobe");
        session.end(v, failures == before);
    }
    std::printf("\nframes %d\n%s: %s (%d failure%s)\n", frames, row.c_str(), session.exitCode() ? "FAILED" : "PASSED", failures,
                failures == 1 ? "" : "s");
    return session.exitCode();
}
