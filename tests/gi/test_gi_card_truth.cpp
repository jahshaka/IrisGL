// gi.card_truth - WHAT A CARD GATHERS OF A LAMP-LIT WALL, AGAINST THE WALL'S EXACT RADIANCE (the new Photon: the last argument `photon`). A wall in a
// black world, read by a small reader patch's card: the bounce it holds - the mean radiance over each texel's hemisphere, by the
// card's own rays and the wall's own card - against a brute-force hemisphere over the analytic fixture.
// gi.card_bounce_fixed_point judges the same layer's SIZE where every direction carries the same light; here one wall alone is lit,
// unevenly, so a wrong pattern of directions, a wrong frame or a wrong read of the wall's card turns it red.
// (It replaced, on the same fixture, the laws of the old module's two caches: the cascades' answer, the frozen gather's readback and the
// cards' fixed ray set, none of which the new module has.)
// THE FIXTURE: a wall 4 x 8 m (its +x face at x = 0.2: albedo 0.6, roughness 1, the default dielectric's lobe) lit by a
// point lamp (I 4 at (1.5, 2, 0), range 12, source 0.05 m); the reader, a 0.2 m matte patch (albedo 0.1) at x = 3.2
// facing the wall, shaded from the lamp by a matte black blocker (0.24 m square at x = 2.0-2.1); the sky black. The
// wall's hemisphere sees the void, the blocker's dark side and the patch (its feedback onto the wall 0.004 % of the
// wall's radiance), so the wall's radiance is the lamp's direct alone, in closed form:
//     L(P -> V) = E [ rho g(N.L, N.V) + Vis ( F0 (1 - Fc) + w Fc ) ],   E = I mu atten(d), Vis = 1 / ( 2 (N.L + N.V) ), Fc = (1 - V.H)^5
// - HlmsPbs's BRDF_Default toward V: the coupled diffuse lobe (g = (1 - Es(N.L)) (1 - Es(N.V)) / (1 - Es-bar), A and B integrated here
// from the GGX lobe, irisgl/lab/ggx_albedo.h's CoupledLobe, never read from the engine's tables) and the GGX lobe itself at
// roughness 1 (alpha 1: D = 1 / pi, the height-correlated visibility as above). The wall's F0 and w are its card's, read back.
// THE LAWS, over the patch's texels (each at its own point, CardSample::position), where the view has converged:
//   (1) EACH TEXEL's bounce is its own hemisphere's within z(n) errors: the published SE (CardSample::bounceSe) and the store's rounding
//       (card_rounds.h storeVariance) in quadrature, z the normal's two-sided quantile at 0.01 over the n texels; and the old light the wait
//       leaves, 1 / 255 of it (ConvergedStatus).
//   (2) THEIR MEAN is the hemispheres' mean within 3 SE of that mean, and the same old light.
//   THE READ's OWN ERROR, in both: the wall's card is read at its texel's centre (1/64 m texels: a premise), not at the hit: the
//       hemisphere is traced both ways and the difference is granted.
// RED ONCE: the lamp's intensity in the closed form 5 % high, a flipped input.
// A fixture (the engine alone, one 192 x 192 offscreen view). Counted in frames.
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/PhotonStatus.h"
#include "jahshaka/engine/Photon.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Published.h"
#include "../support/enginetesthelpers.h"
#include "lab/ggx_albedo.h"
#include "../support/lightfalloff.h"
#include "referee/lawline.h"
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
const double kAlb = 0.6, kI = 4.0, kRange = 12.0, kSrc = 0.05, kHalf = 0.1, kWallX = 0.2, kPatchX = 3.2;
const double kLamp[3] = { 1.5, 2.0, 0.0 };
const double kTexel = 1.0 / 64.0;   // the wall face's card texel (a premise, checked)
double gF0 = 0.04, gW = 1.0;        // the wall's stored lobe (read back, checked)

double quantumOf(double R) { return R > 0.0 ? std::ldexp(1.0, int(std::floor(std::log2(R))) - 10) : 0.0; }
double dot3(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
void norm3(double a[3])
{
    const double l = std::sqrt(dot3(a, a));
    for (int i = 0; i < 3; ++i) a[i] /= l;
}

/// THE WALL'S EXACT RADIANCE from P (on its +x face) toward the unit V
double wallRadiance(const double P[3], const double V[3])
{
    double L[3] = { kLamp[0] - P[0], kLamp[1] - P[1], kLamp[2] - P[2] };
    const double d = std::sqrt(dot3(L, L));
    norm3(L);
    const double mu = std::max(0.0, L[0]), v = V[0];
    if (!(mu > 0.0) || !(v > 0.0)) return 0.0;
    const double E = kI * mu * lightFalloff(d, kRange, kSrc);
    // (A and B at r = 1, integrated once at 257 cosines, the wall's stored lobe as read back)
    static ggxalbedo::CoupledLobe lobe = ggxalbedo::coupledLobe(1.0, gF0, gW, 257);
    double H[3] = { L[0] + V[0], L[1] + V[1], L[2] + V[2] };
    norm3(H);
    const double fc = std::pow(1.0 - dot3(V, H), 5.0);
    return E * (kAlb * lobe.g(mu, v) + (gF0 * (1.0 - fc) + gW * fc) / (2.0 * (mu + v)));
}

/// the normal's two-sided quantile: erfc( z / sqrt 2 ) = p
double twoSided(double p)
{
    double lo = 0.0, hi = 20.0;
    for (int i = 0; i < 60; ++i) (std::erfc(0.5 * (lo + hi) / std::sqrt(2.0)) > p ? lo : hi) = 0.5 * (lo + hi);
    return hi;
}

/// a ray against an axis-aligned box: its entry distance, or -1
double rayBox(const double o[3], const double d[3], const double mn[3], const double mx[3])
{
    double t0 = 0.0, t1 = 1e30;
    for (int a = 0; a < 3; ++a) {
        if (std::fabs(d[a]) < 1e-15) {
            if (o[a] < mn[a] || o[a] > mx[a]) return -1.0;
            continue;
        }
        double ta = (mn[a] - o[a]) / d[a], tb = (mx[a] - o[a]) / d[a];
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
    }
    return t0 <= t1 ? t0 : -1.0;
}

const double kBlockMn[3] = { 2.0, 1.88, -0.12 }, kBlockMx[3] = { 2.1, 2.12, 0.12 };

/// THE WALL CARD'S TEXEL CENTRE under a point of its +x face: 1/64 m texels, u from z = -4, v from y = 4 down (the
/// premise reads the grid back)
void texelCentre(const double P[3], double Q[3])
{
    Q[0] = P[0];
    Q[1] = 4.0 - (std::floor((4.0 - P[1]) / kTexel) + 0.5) * kTexel;
    Q[2] = -4.0 + (std::floor((P[2] + 4.0) / kTexel) + 0.5) * kTexel;
}

/// what a ray from the patch point O along the unit D returns: the wall's +x face at its exact point (or, `snap`, at
/// its card texel's centre - the card read's), 0 for the blocker, the wall's unlit sides and the black sky
double traceFromPatch(const double O[3], const double D[3], bool snap)
{
    if (!(D[0] < 0.0)) return 0.0;
    const double t = (O[0] - kWallX) / -D[0];
    const double tb = rayBox(O, D, kBlockMn, kBlockMx);
    if (tb >= 0.0 && tb < t) return 0.0;
    double P[3] = { kWallX, O[1] + D[1] * t, O[2] + D[2] * t };
    if (P[1] < 0.0 || P[1] > 4.0 || P[2] < -4.0 || P[2] > 4.0) return 0.0;
    double V[3] = { -D[0], -D[1], -D[2] };
    if (snap) {
        texelCentre(P, P);
        V[0] = O[0] - P[0]; V[1] = O[1] - P[1]; V[2] = O[2] - P[2];
        norm3(V);
    }
    return wallRadiance(P, V);
}

/// THE BRUTE-FORCE HEMISPHERE: the cosine-weighted mean radiance over m x m stratified directions (Malley)
double hemisphere(const double O[3], int m, bool snap)
{
    double sum = 0.0;
    for (int a = 0; a < m; ++a)
        for (int c = 0; c < m; ++c) {
            const double u = (double(a) + 0.5) / double(m), ph = 6.283185307179586 * (double(c) + 0.5) / double(m);
            const double rr = std::sqrt(u);
            const double D[3] = { -std::sqrt(std::max(1.0 - u, 0.0)), rr * std::sin(ph), rr * std::cos(ph) };
            sum += traceFromPatch(O, D, snap);
        }
    return sum / double(m) / double(m);
}

NodeId box(Scene *s, const Vec3 &at, const Vec3 &size, float alb, bool matte)
{
    PbrParams p;
    p.albedo = Colour(alb, alb, alb);
    p.roughness = 1.0f;
    if (matte) {
        p.workflow = PbrParams::Workflow::Specular;
        p.ior = 1.0f;
        p.specularColour = Colour(0.0f, 0.0f, 0.0f);
    }
    const NodeId n = s->createNode();
    MeshData d = enginetest::unitCubeMesh();
    d.cards = enginetest::boxCards(0.5f);
    s->attachMesh(n, s->createMesh(d), s->createPbrMaterial(p));
    enginetest::poseRegistry()[s][n] = enginetest::NodePose{};
    enginetest::setNodePosition(s, n, at);
    enginetest::setNodeScale(s, n, size);
    return n;
}
}   // namespace

int main(int argc, char **argv)
{
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-card-truth-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    if (!enginetest::photonTwin(e, argc, argv)) { std::printf("FAIL: the last argument is photon\n"); return 2; }
    View *view = e->createOffscreenView("card_truth", 192, 192, Colour(0, 0, 0), OffscreenContract::StillPicture);
    Scene *s = e->createScene("card_truth");
    if (!view || !s) { std::printf("FAIL: view/scene\n"); return 1; }
    view->setScene(s);
    if (!enginetest::requireRays(e, "the cards' bounce is traced")) return 1;
    {
        PostFxDesc fx;
        fx.allowOffscreen = true;
        view->setPostFx(fx);
    }
    float sh[27] = { 0 };
    s->setAmbientSh(sh);   // a black world
    const NodeId wall = box(s, Vec3(0.0f, 2.0f, 0.0f), Vec3(0.4f, 4.0f, 8.0f), float(kAlb), false);
    const NodeId patch =
        box(s, Vec3(3.4f, 2.0f, 0.0f), Vec3(0.4f, 2.0f * float(kHalf), 2.0f * float(kHalf)), 0.1f, true);
    box(s, Vec3(2.05f, 2.0f, 0.0f), Vec3(0.1f, 0.24f, 0.24f), 0.0f, true);   // the blocker (kBlockMn / kBlockMx)
    {
        const NodeId lamp = s->createNode();
        LightDesc l;
        l.type = LightType::Point;
        l.intensity = float(kI);
        l.range = float(kRange);
        l.sourceRadius = float(kSrc);
        l.colour = Colour(1, 1, 1);
        l.castShadows = true;
        s->setNodeTransform(lamp, Vec3(float(kLamp[0]), float(kLamp[1]), float(kLamp[2])), Quat(), Vec3(1, 1, 1));
        s->setLight(lamp, l);
    }
    // THE PATCH's CARDS ARE HELD RESIDENT (cards.force: nothing else reads them); its gather's rays read the wall's
    enginetest::testCameraLookAt(view, Vec3(2.75f, 2.0f, 0.0f), Vec3(3.2f, 2.0f, 0.0f));
    e->setArm("cards.force", double(unsigned(patch) * 64u + 63u));
    GiParams gi;
    gi.mode = GiMode::Vct;
    gi.quality = GiQuality::High;
    gi.ddgi = GiToggle::Off;
    gi.cards = true;
    gi.bounces = true;
    gi.updateBudget = 0;
    if (!s->setGlobalIllumination(gi)) { std::printf("FAIL: GI\n"); return 1; }
    e->waitForAsyncShaders();
    enginetest::declareRoutes(view, s, enginetest::Routes().gather().cards().photon().paused(), "gi.card_truth");
    const int rest = enginetest::converge(e, view, s, "the patch");
    // THE PREMISES: the wall's stored lobe and its card's texel grid
    CardSample wallAt;
    const bool okLobe = s->readCardAt(Vec3(0.2f, 2.0f, 0.0f), Vec3(1, 0, 0), wallAt, wall) && wallAt.ok;
    if (okLobe) { gF0 = wallAt.specularF0[1]; gW = wallAt.specularWeight; }
    double gridMiss = 0.0;
    unsigned gridN = 0;
    for (const float y : { 0.71f, 1.333f, 2.5f, 3.31f })
        for (const float z : { -3.1f, -0.77f, 0.42f, 2.9f }) {
            CardSample c;
            if (!s->readCardAt(Vec3(0.2f, y, z), Vec3(1, 0, 0), c, wall) || !c.ok) continue;
            ++gridN;
            const double P[3] = { kWallX, y, z };
            double Q[3];
            texelCentre(P, Q);
            gridMiss = std::max(gridMiss, std::max(std::fabs(c.position[1] - Q[1]), std::fabs(c.position[2] - Q[2])));
        }
    std::printf("   the wall's lobe F0 %.4f w %.4f; %u of 16 texel centres on the 1/64 m grid within %.6f m\n", gF0, gW, gridN, gridMiss);
    CHECK(rest >= 0 && okLobe && gridN == 16u && gridMiss < 1e-4, "premise: converged; the wall's lobe read; its card's texels on the 1/64 m grid");
    // THE PATCH's TEXELS, a centimetre in from its edges, each once
    struct Texel { double got, truth, snapped, se; };
    std::vector<Texel> texels;
    std::vector<std::pair<unsigned, unsigned>> seen;
    for (int a = 0; a < 24; ++a)
        for (int b = 0; b < 24; ++b) {
            CardSample c;
            if (!s->readCardAt(Vec3(3.2f, 1.91f + 0.18f * (float(a) + 0.5f) / 24.0f, -0.09f + 0.18f * (float(b) + 0.5f) / 24.0f), Vec3(-1, 0, 0), c, patch) ||
                !c.ok || !(c.bounceSe >= 0.0f)) continue;
            const std::pair<unsigned, unsigned> at(c.texelX, c.texelY);
            if (std::find(seen.begin(), seen.end(), at) != seen.end()) continue;
            seen.push_back(at);
            const double O[3] = { c.position[0], c.position[1], c.position[2] };
            texels.push_back({ double(c.bounce[1]), hemisphere(O, 256, false), hemisphere(O, 256, true), double(c.bounceSe) });
        }
    const double n = double(std::max<size_t>(texels.size(), 1u)), z = twoSided(0.01 / n);
    double got = 0.0, truth = 0.0, snap = 0.0, squares = 0.0, worst = 0.0;
    for (const Texel &x : texels) {
        const double error = std::sqrt(x.se * x.se + cardrounds::storeVariance(quantumOf(x.truth)));
        const double granted = std::fabs(x.snapped - x.truth) + x.truth / 255.0;
        worst = std::max(worst, std::max(std::fabs(x.got - x.truth) - granted, 0.0) / error);
        got += x.got / n;
        truth += x.truth / n;
        snap += x.snapped / n;
        squares += error * error;
    }
    const double se = std::sqrt(squares) / n, granted = std::fabs(snap - truth) + truth / 255.0;
    std::printf("   the patch: %zu texels; their bounce's mean %.6f, the hemispheres' %.6f (%+.3f %%), its error %.6f, the texel-exact read's "
                "%+.6f\n", texels.size(), got, truth, truth > 0.0 ? 100.0 * (got / truth - 1.0) : 0.0, se, snap - truth);
    enginetest::lawLine("card_truth.texel", worst, "errors", "<=", z);
    CHECK(texels.size() >= 50u && worst <= z, "(1) each texel of the patch's card holds its own hemisphere's mean radiance");
    enginetest::lawLine("card_truth.mean", std::max(std::fabs(got - truth) - granted, 0.0) / se, "errors", "<=", 3.0);
    CHECK(truth > 0.0 && std::fabs(got - truth) <= 3.0 * se + granted, "(2) ...and so does their mean");
    std::printf("\ngi.card_truth: %d frames, %d failure(s)\n", rest, failures);
    return failures ? 1 : 0;
}
