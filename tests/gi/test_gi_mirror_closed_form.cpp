// gi.mirror_closed_form - A MIRROR WALL CONSERVES ENERGY IN THE CARDS' BOUNCE (the arm photon.module; the lead repo's
// SPECS/PHOTON_REWRITE_SPEC.md section 4, P2). A SEALED EMITTING ROOM (every wall emitting E and carded, a black world) built
// TWICE in one process: ALL MATTE (rho 0.5, roughness 1), and with its -z wall a NEAR-MIRROR (metal, F0 0.95, roughness 0)
// still emitting E. If a reader went black at the mirror the matte walls would lose the room the mirror shows them.
// ITS LIMIT: the law is on the walls' mean, so it sees how much light the mirror returns and not where to: a mirror's card that
// sends its reflection alike in every direction (what a ray reads until it is continued at a mirror) passes it.
// RED ONCE: the stored bounce sent on by the albedo alone, without the lobe's directional albedo (jah_photon_hit.glsl).
// THE REFERENCE, LOBE-TRUE (GATHER-TRUTH-1 stage 0): tests/gi/reference/mirror_room.ref - the generator's seeded path
// trace of this room ON THE EXACT LOBE (lobe_reference.cpp runMirror, run by hand): a matte point's M = E + (1/pi) INT Lin
// A(mu) cos dw (what a card texel and a half hold), every matte vertex by HlmsPbs BRDF_Default's own lobe (Form B's coupled
// diffuse and the GGX specular, lobe.h), the mirror by its delta, R(mu) = F0 A(mu, 0) + B(mu, 0) (BRDF_Default at alpha
// 1e-3 by direct integration) along the mirror direction - no sphere assumption (in a cube with one mirror the matte walls
// do not hold E / (1 - a')). It holds the five matte faces' grid mean of each room (refcells::mirrorGrid).
// THE ROOM is the reference's at a fifth of its size, 1.6 x 0.8 x 1.6 m: nothing in it has a length of its own, so the light is
// the same, and every resident card is visited in every frame (card_rounds.h).
// WHAT IS READ: the reference's M is the card's direct light and its stored bounce by the surface's hemispherical albedo a',
// by direct integration (irisgl/lab/ggx_albedo.h), never the engine's tables.
// THE LAW IS THE RATIO (the matte faces' area mean with the mirror wall) / (the same mean in the all-matte room):
//     | ratio - refRatio | <= 3 x sqrt( SE_ratio^2 + refRatioErr^2 ) + q x refRatio,
//     SE_ratio = ratio x sqrt( ( SE_1 / mean_1 )^2 + ( SE_0 / mean_0 )^2 )   (a quotient's first-order propagation),
// SE each room's: a texel's is the published error and the store's rounding (card_rounds.h storeVariance) in quadrature, by a';
// the mean's sqrt of their squares' sum, over n; refRatioErr the data file's; q the two rooms' half-float roundings, half a step each, as a share.
// THE VISITS: enough that the slower room is within half a store step of its fixed point. Its slowest ratio is the two groups'
// (the matte faces and the mirror, s = the mirror's area over the matte faces'): x^2 - ( 1 - s ) a' x - s F0 a' = 0.
// A fixture (the engine alone, one 128 x 128 offscreen view; 10 s budget). Counted in frames.
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/GiCards.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Published.h"
#include "../support/enginetesthelpers.h"
#include "lab/ggx_albedo.h"
#include "card_rounds.h"
#include "reference/ref_cells.h"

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
const float kE = 1.0f, kRho = 0.5f, kF0 = 0.95f;
const float kSize = 0.2f;   // of the reference's 8 x 4 x 8 m
const float kHalfX = 4.0f * kSize, kHalfZ = 4.0f * kSize, kHeight = 4.0f * kSize, kThick = 0.1f;
const int kMirrorWall = 4;   // the -z wall (walls[] below)

double quantumOf(double R) { return R > 0.0 ? std::ldexp(1.0, int(std::floor(std::log2(R))) - 10) : 0.0; }

NodeId slab(Scene *s, const Vec3 &centre, const Vec3 &size, bool mirror)
{
    PbrParams p;
    p.albedo = mirror ? Colour(kF0, kF0, kF0) : Colour(kRho, kRho, kRho);
    p.metalness = mirror ? 1.0f : 0.0f;
    p.roughness = mirror ? 0.0f : 1.0f;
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

int main(int, char **)
{
    // ---- THE REFERENCE (the generator's data files) ------------------------------------------------------------
    refcells::Table mref;
    {
        std::string err;
        if (!refcells::load(std::string(JAH_GI_REFERENCE_DIR) + "mirror_room.ref", mref, err) ||
            !mref.singles.count("G0") || !mref.singles.count("G1")) {
            std::printf("FAIL: the reference: %s\n", err.empty() ? "mirror_room.ref has no grid rows" : err.c_str());
            return 1;
        }
    }
    const double refMean[2] = { mref.singles["G0"].first, mref.singles["G1"].first };
    const double refErr[2] = { mref.singles["G0"].second, mref.singles["G1"].second };
    const double aP = ggxalbedo::coupledLobe(1.0).whole(double(kRho));
    const double refRatio = refMean[1] / refMean[0];
    const double refRatioErr = refRatio * std::sqrt(std::pow(refErr[0] / refMean[0], 2) + std::pow(refErr[1] / refMean[1], 2));
    const double qRel = 0.5 * (quantumOf(refMean[0]) / refMean[0] + quantumOf(refMean[1]) / refMean[1]);
    const double share = kHeight / (4.0 * kHalfZ + 2.0 * kHeight + kHeight), b = (1.0 - share) * aP;
    const double slowest = 0.5 * (b + std::sqrt(b * b + 4.0 * share * double(kF0) * aP));
    double left = 1.0;
    const unsigned visits = cardrounds::roundsFor(slowest, 0.5 * qRel, left);
    std::printf("   the reference (mirror_room.ref): the matte faces' grid mean %.5f +- %.5f all matte, %.5f +- %.5f with the "
                "mirror; the ratio %.5f +- %.5f; a' = %.5f (the all-matte Lambertian limit E / (1 - a') = %.5f); %u visits\n",
                refMean[0], refErr[0], refMean[1], refErr[1], refRatio, refRatioErr, aP, double(kE) / (1.0 - aP), visits);

    // ---- THE ENGINE -----------------------------------------------------------------------------------------------
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-mirror-closed-form-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    int frames = 1;
    const auto run = [&](int n) { enginetest::frames(e, n); frames += n; };
    run(1);   // (an arm is taken at the next frame's top, and a scene reads this one when its light is built)
    double mean[2] = { 0, 0 }, se[2] = { 0, 0 };
    bool ok[2] = { false, false };
    for (int room = 0; room < 2; ++room) {
        View *in = e->createOffscreenView("mirror_in", 128, 128, Colour(0, 0, 0), OffscreenContract::StillPicture);
        Scene *s = e->createScene("mirror_closed_form");
        if (!in || !s) { std::printf("FAIL: view/scene\n"); return 1; }
        in->setScene(s);
        if (!enginetest::requireRays(e, "the cards' bounce is traced")) return 1;
        {
            PostFxDesc fx;
            fx.allowOffscreen = true;
            in->setPostFx(fx);
        }
        enginetest::declareRoutes(in, s, enginetest::Routes().gather().cards().store().photon(), "gi.mirror_closed_form's view");
        float sh[27] = { 0 };
        s->setAmbientSh(sh);   // the black world
        const float t = kThick;
        const bool m = room == 1;
        const NodeId walls[6] = {
            slab(s, Vec3(0.0f, -0.5f * t, 0.0f), Vec3(2.0f * kHalfX + 2.0f * t, t, 2.0f * kHalfZ + 2.0f * t), false),
            slab(s, Vec3(0.0f, kHeight + 0.5f * t, 0.0f), Vec3(2.0f * kHalfX + 2.0f * t, t, 2.0f * kHalfZ + 2.0f * t), false),
            slab(s, Vec3(-kHalfX - 0.5f * t, 0.5f * kHeight, 0.0f), Vec3(t, kHeight + 2.0f * t, 2.0f * kHalfZ + 2.0f * t), false),
            slab(s, Vec3(kHalfX + 0.5f * t, 0.5f * kHeight, 0.0f), Vec3(t, kHeight + 2.0f * t, 2.0f * kHalfZ + 2.0f * t), false),
            slab(s, Vec3(0.0f, 0.5f * kHeight, -kHalfZ - 0.5f * t), Vec3(2.0f * kHalfX + 2.0f * t, kHeight + 2.0f * t, t), m),
            slab(s, Vec3(0.0f, 0.5f * kHeight, kHalfZ + 0.5f * t), Vec3(2.0f * kHalfX + 2.0f * t, kHeight + 2.0f * t, t), false) };
        // inside, from a lower corner up across the room toward the -z wall
        enginetest::testCameraLookAt(in, Vec3(0.6f, 0.16f, 0.6f), Vec3(-0.6f, 0.52f, -0.6f));
        GiParams gi;
        gi.mode = GiMode::Vct;
        gi.quality = GiQuality::High;
        gi.ddgi = GiToggle::Off;
        gi.cards = true;
        gi.bounces = true;
        if (!s->setGlobalIllumination(gi)) { std::printf("FAIL: GI\n"); return 1; }
        e->waitForAsyncShaders();
        const cardrounds::Rounds r = cardrounds::run(s, visits, 1500, [&] { run(1); });
        double sum = 0.0, squares = 0.0, lo = 1e30, hi = 0.0;
        size_t n = 0;
        bool seen[6] = { false, false, false, false, false, false };
        refcells::mirrorGrid([&](int k, float px, float py, float pz, float nx, float ny, float nz) {
            const Vec3 p(px * kSize, py * kSize, pz * kSize), nrm(nx, ny, nz);
            CardSample cs;
            if (!s->readCardAt(p, nrm, cs, walls[k]) || !cs.ok || !cs.lit || cs.bounceVisits < float(cards::kCapVisits)) return;
            const double L = double(cs.radiance[1]) + aP * double(cs.bounce[1]);
            sum += L;
            squares += aP * aP * (double(cs.bounceSe) * double(cs.bounceSe) + cardrounds::storeVariance(quantumOf(cs.bounce[1])));
            lo = std::min(lo, L);
            hi = std::max(hi, L);
            ++n;
            seen[k] = true;
        });
        size_t faces = 0;
        for (int k = 0; k < 6; ++k) faces += (k != kMirrorWall && seen[k]) ? 1u : 0u;
        mean[room] = n ? sum / double(n) : 0.0;
        se[room] = n ? std::sqrt(squares) / double(n) : 0.0;
        ok[room] = r.made >= visits && faces == 5u;
        std::printf("   ENGINE %s: %u rounds of %u cards in %d frames | %zu points on %zu matte faces, the mean %.5f +- %.5f (the reference "
                    "%.5f, %+.3f %%), the texels %.5f .. %.5f\n", m ? "MIRROR room" : "all-matte room", r.made, r.resident, r.frames, n, faces,
                    mean[room], se[room], refMean[room], 100.0 * (mean[room] / refMean[room] - 1.0), n ? lo : 0.0, hi);
        GiParams off;
        off.mode = GiMode::Off;
        s->setGlobalIllumination(off);
        run(2);
        in->setScene(nullptr);
        e->destroyView(in);
        e->destroyScene(s);
        run(2);
    }
    const double ratio = mean[0] > 0.0 ? mean[1] / mean[0] : 0.0;
    const double seRatio = mean[0] > 0.0 && mean[1] > 0.0 ? ratio * std::hypot(se[1] / mean[1], se[0] / mean[0]) : 0.0;
    const double bar = 3.0 * std::hypot(seRatio, refRatioErr) + qRel * refRatio;
    std::printf("   THE RATIO: engine %.5f +- %.5f against the reference %.5f +- %.5f: %+.5f, allowed %.5f\n", ratio, seRatio, refRatio,
                refRatioErr, ratio - refRatio, bar);
    CHECK(ok[0] && ok[1] && std::fabs(ratio - refRatio) <= bar,
          "A MIRROR WALL CONSERVES ENERGY IN THE BOUNCE: the matte faces' mean, mirror room / all-matte room, is the lobe-true "
          "reference's ratio within 3 SE and the store's rounding");
    std::printf("\ngi.mirror_closed_form: %d frames, %d failure(s)\n", frames, failures);
    return failures ? 1 : 0;
}
