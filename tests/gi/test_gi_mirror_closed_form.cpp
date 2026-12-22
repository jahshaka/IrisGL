// gi.mirror_closed_form (PHOTON-7 11-2 (7): A MIRROR WALL CONSERVES ENERGY IN THE STORE) - bounce_series' sealed emitting
// room (card_closed_form's: 8 x 4 x 8 m, 0.3 m slabs, every wall emitting E and carded, a black world, the ray tier at High,
// the cards on) built TWICE in one process: ALL MATTE (rho 0.5, roughness 1), and with its -z wall a NEAR-MIRROR (metal,
// F0 0.95, roughness 0) still emitting E. A card texel is a view-independent cache, so a near-mirror's holds no specular
// (11-2 (7)); the light the mirror reflects reaches the room only through its readers' CONTINUATION - one ray along the
// mirror direction, its hit read by the store (jah_rq_hit_radiance.glsl jahHitMirrorContinue). If a reader went black at
// the mirror the matte walls would lose the room the mirror shows them; if the mirror's card re-emitted its reflection
// alike in every direction the energy would land where the mirror does not send it.
// THE REFERENCE, LOBE-TRUE (GATHER-TRUTH-1 stage 0): tests/gi/reference/mirror_room.ref - the generator's seeded path
// trace of this room ON THE EXACT LOBE (lobe_reference.cpp runMirror, run by hand): a matte point's M = E + (1/pi) INT Lin
// A(mu) cos dw (what a card texel and a half hold), every matte vertex by HlmsPbs BRDF_Default's own lobe (Form B's coupled
// diffuse and the GGX specular, lobe.h), the mirror by its delta, R(mu) = F0 A(mu, 0) + B(mu, 0) (BRDF_Default at alpha
// 1e-3 by direct integration) along the mirror direction - no sphere assumption (in a cube with one mirror the matte walls
// do not hold E / (1 - a')). It holds the five matte faces' grid mean of each room (refcells::mirrorGrid).
// THE LAW IS THE RATIO (the lead's ruling): (the matte faces' area mean with the mirror wall) / (the same faces' area mean
// in the all-matte room, the same build, the same frames) within q of the reference's ratio - the room's own residues
// (bounce_series and card_closed_form are declared at 1 - 3.7 q: the lobe tables, the gather's deficit) cancel in it to
// first order. q is the store's quantum at the mirror room's mean (one half-float step) as a fraction of it. The
// reference's Monte Carlo error (the data file's standard error) is printed, held under q / 4.
// DECLARED (REDS-1, the lead's ruling): law (1) at 1.44 q - the ratio +0.0009 under the cards' RGBA16F Indirect/Flat
// layers; under the old R11G11B10F layers it read 0.09-0.68 q, the 6-bit grid's rounding landing well (the two rooms'
// values sit at different offsets on it): the cards' real bias in the mirror room, the matte walls reading the mirror's
// light 0.09 % high, cause unmeasured (the continuation's read in the cards' gather, or the mirror card's diffuse half).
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
const float kHalfX = 4.0f, kHalfZ = 4.0f, kHeight = 4.0f, kThick = 0.3f;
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
    enginetest::poseRegistry()[s][n] = enginetest::NodePose{};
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
    const double qRel = quantumOf(refMean[1]) / refMean[1];
    std::printf("   the reference (mirror_room.ref): the matte faces' grid mean %.5f +- %.5f all matte, %.5f +- %.5f with the "
                "mirror; the ratio %.5f +- %.5f (q %.5f of it); a' = %.5f (the all-matte Lambertian limit E / (1 - a') = %.5f)\n",
                refMean[0], refErr[0], refMean[1], refErr[1], refRatio, refRatioErr, qRel * refRatio, aP,
                double(kE) / (1.0 - aP));

    // ---- THE ENGINE -----------------------------------------------------------------------------------------------
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-mirror-closed-form-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    int frames = 1;
    const auto run = [&](int n) { enginetest::frames(e, n); frames += n; };
    double mean[2] = { 0, 0 };
    bool ok[2] = { false, false };
    for (int room = 0; room < 2; ++room) {
        View *in = e->createOffscreenView("mirror_in", 128, 128, Colour(0, 0, 0), OffscreenContract::StillPicture);
        Scene *s = e->createScene("mirror_closed_form");
        if (!in || !s) { std::printf("FAIL: view/scene\n"); return 1; }
        in->setScene(s);
        if (!enginetest::requireRays(e, "the cards' gather and the continuation are traced")) return 1;
        {
            PostFxDesc fx;
            fx.allowOffscreen = true;
            fx.ssr = 1;
            in->setPostFx(fx);
        }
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
        enginetest::testCameraLookAt(in, Vec3(3.0f, 0.8f, 3.0f), Vec3(-3.0f, 2.6f, -3.0f));
        GiParams gi;
        gi.mode = GiMode::Vct;
        gi.quality = GiQuality::High;
        gi.ddgi = GiToggle::On;
        gi.cards = true;
        gi.bounces = true;
        gi.updateBudget = 0;
        if (!s->setGlobalIllumination(gi)) { std::printf("FAIL: GI\n"); return 1; }
        int rest = -1;
        unsigned long long relights = ~0ull, admitted = ~0ull;
        for (int f = 0, quiet = 0; f < 600; ++f) {
            run(1);
            const GiStatus g = s->published().gi;
            const bool still = g.cards.relights == relights && g.cards.admitted == admitted && g.cards.queueLength == 0u;
            relights = g.cards.relights;
            admitted = g.cards.admitted;
            quiet = (!g.cascades.empty() && !g.chainOwed && !g.feedbackOwed && !g.ifdWorking && still) ? quiet + 1 : 0;
            if (quiet >= 30) { rest = f + 1 - quiet; break; }
        }
        double sum = 0.0, lo = 1e30, hi = 0.0;
        size_t n = 0;
        bool seen[6] = { false, false, false, false, false, false };
        refcells::mirrorGrid([&](int k, float px, float py, float pz, float nx, float ny, float nz) {
            const Vec3 p(px, py, pz), nrm(nx, ny, nz);
            CardSample cs;
            if (!s->readCardAt(p, nrm, cs, walls[k]) || !cs.ok || !cs.lit) return;
            const double L = std::max(std::max(double(cs.radiance[0]), double(cs.radiance[1])), double(cs.radiance[2]));
            sum += L;
            lo = std::min(lo, L);
            hi = std::max(hi, L);
            ++n;
            seen[k] = true;
        });
        size_t faces = 0;
        for (int k = 0; k < 6; ++k) faces += (k != kMirrorWall && seen[k]) ? 1u : 0u;
        mean[room] = n ? sum / double(n) : 0.0;
        ok[room] = rest >= 0 && faces == 5u;
        std::printf("   ENGINE %s: at rest after %d frames | %zu points on %zu matte faces, the mean %.5f (the reference "
                    "%.5f, %+.3f %%), the texels %.5f .. %.5f\n", m ? "MIRROR room" : "all-matte room", rest, n, faces,
                    mean[room], refMean[room], 100.0 * (mean[room] / refMean[room] - 1.0), n ? lo : 0.0, hi);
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
    std::printf("   THE RATIO: engine %.5f against the reference %.5f: %+.4f (%.2f q; the reference's MC error %.2f q)\n", ratio,
                refRatio, ratio - refRatio, std::fabs(ratio - refRatio) / (qRel * refRatio), refRatioErr / (qRel * refRatio));
    CHECK(refRatioErr <= 0.25 * qRel * refRatio, "(0) the reference's Monte Carlo error under q / 4");
    CHECK(ok[0] && ok[1] && std::fabs(ratio - refRatio) <= qRel * refRatio,
          "(1) A MIRROR WALL CONSERVES ENERGY IN THE STORE: the matte faces' mean, mirror room / all-matte room, within q "
          "of the lobe-true reference's ratio");
    std::printf("\ngi.mirror_closed_form: %d frames, %d failure(s)\n", frames, failures);
    return failures ? 1 : 0;
}
