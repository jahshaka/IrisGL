// gi.origin_on_line - A RAY LEAVES A TWO-SIDED SHEET ON ITS OWN LINE, SO IT MEETS A SHEET 5 MM ABOVE (the arm photon.module; the lead
// repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P4; jah_ray_origin_line.glsl).
// THE FIXTURE: a two-sided sheet, and two-sided strips in a plane 5 mm before it (a period of 0.15 m, 0.1 m of it strip), nothing
// else, seen square on by the two eyes of a stereo view 2.5 m off: a pixel is 39 mm there, so the drawn surface's bound is many
// times the gap.
// THE CLOSED FORM: about the strips' own direction a uniform draw of the hemisphere is a uniform angle over ( 0, pi ), so from a point
// h under their plane the share of the rays that pass between two strips' edges a < b is ( atan( b / h ) - atan( a / h ) ) / pi, and
// P( x ) is one less the sum over the gaps. A strip's own top sends every ray to the sky: P 0. The probes stand on the picture's
// pixels, each as often as the others: the expected share is P's mean over the pixels, each pixel's line met with the strips' plane.
// THE LAW, both eyes: | the rays that hit / the rays sent - that mean | <= 3 standard errors. The rays of one probe share its place,
// so the error has two parts: sqrt( mean( P ( 1 - P ) ) / rays + var( P ) / probes ).
// RED ONCE: rays.originNew 0, the start lifted over the strips.
#include "photon_stage.h"

namespace {
constexpr double kGap = 0.005, kPeriod = 0.15, kStrip = 0.1, kTurn = 0.3, kEye = 2.5, kHalfIpd = 0.032;
constexpr int kStrips = 107;   // (16 m: past the last the sky stands under 2e-4 of the half circle)
constexpr unsigned kSide = 128u;

/// Two-sided quads in the plane z, `across` wide and `along` long, turned by kTurn about z, their middles `period` apart.
void sheets(Scene *s, double z, int n, double period, double across, double along)
{
    MeshData d;
    const double c = std::cos(kTurn), t = std::sin(kTurn);
    for (int k = 0; k < n; ++k) {
        const double mid = (double(k) - 0.5 * double(n - 1)) * period;
        const unsigned at = unsigned(d.positions.size() / 3u);
        for (int v = 0; v < 4; ++v) {
            const double u = mid + (v == 1 || v == 2 ? 0.5 : -0.5) * across, w = (v >= 2 ? 0.5 : -0.5) * along;
            d.positions.insert(d.positions.end(), { float(c * u - t * w), float(t * u + c * w), float(z) });
            d.normals.insert(d.normals.end(), { 0.0f, 0.0f, 1.0f });
            d.uvs.insert(d.uvs.end(), { v == 1 || v == 2 ? 1.0f : 0.0f, v >= 2 ? 1.0f : 0.0f });
        }
        d.indices.insert(d.indices.end(), { at, at + 1u, at + 2u, at, at + 2u, at + 3u });
    }
    PbrParams p;
    p.albedo = Colour(0.0f, 0.0f, 0.0f);
    p.roughness = 1.0f;
    p.specularColour = Colour(0.0f, 0.0f, 0.0f);
    const NodeId node = s->createNode();
    s->attachMesh(node, s->createMesh(d), s->createPbrMaterial(p));
    s->setNodeFaceCull(node, FaceCull::TwoSided);
}

/// P at `u` across the strips, on the sheet.
double under(double u)
{
    double open = 0.0, from = -1e30;
    for (int k = 0; k <= kStrips; ++k) {
        const double mid = (double(k) - 0.5 * double(kStrips - 1)) * kPeriod, to = k < kStrips ? mid - 0.5 * kStrip : 1e30;
        open += std::atan((to - u) / kGap) - std::atan((from - u) / kGap);
        from = mid + 0.5 * kStrip;
    }
    return 1.0 - open / kPi;
}
}   // namespace

int main()
{
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-origin-on-line-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    run(e, 1);
    Stage g;
    g.view = e->createStereoView("line", kSide, kSide, Colour(0, 0, 0), OffscreenContract::Live);
    g.s = e->createScene("line");
    if (!g.view || !g.s || !enginetest::requireRays(e, "the gather's rays")) { std::printf("FAIL: the stereo view\n"); return 1; }
    g.view->setScene(g.s);
    PostFxDesc fx;
    fx.allowOffscreen = true;
    g.view->setPostFx(fx);
    sheets(g.s, 0.0, 1, 0.0, 16.0, 16.0);
    sheets(g.s, kGap, kStrips, kPeriod, kStrip, 16.0);
    EyePair pair;
    pair.headPosition = Vec3(0.0f, 0.0f, float(kEye));
    for (int i = 0; i < 2; ++i) pair.eye[i].position = Vec3(float(i ? kHalfIpd : -kHalfIpd), 0.0f, 0.0f);
    check(g.view->setEyePair(pair), "the two eyes");
    check(light(e, g), "the light");
    enginetest::declareRoutes(g.view, g.s, enginetest::Routes().gather().cards().photon(), "gi.origin_on_line");

    double mean = 0.0, square = 0.0, coin = 0.0;
    const double pixels = 2.0 * double(kSide) * double(kSide);
    for (int eye = 0; eye < 2; ++eye)
        for (unsigned y = 0; y < kSide; ++y)
            for (unsigned x = 0; x < kSide; ++x) {
                const double foot = eye ? kHalfIpd : -kHalfIpd;
                const double dx = kEye * ((double(x) + 0.5) / (0.5 * kSide) - 1.0), dy = kEye * (1.0 - (double(y) + 0.5) / (0.5 * kSide));
                // (its line at the strips' plane, in periods: a strip's top, or past it the sheet)
                const double k = (std::cos(kTurn) * (foot + dx * (kEye - kGap) / kEye) + std::sin(kTurn) * dy * (kEye - kGap) / kEye) / kPeriod;
                const double p = std::abs(k - std::round(k)) * kPeriod <= 0.5 * kStrip ? 0.0 : under(std::cos(kTurn) * (foot + dx) + std::sin(kTurn) * dy);
                mean += p / pixels;
                square += p * p / pixels;
                coin += p * (1.0 - p) / pixels;
            }
    run(e, 12);
    const auto share = [&](double &rays, double &probes) {
        double hits = 0.0;
        rays = probes = 0.0;
        for (int f = 0; f < 64; ++f) {
            run(e, 1);
            const GatherStatus r = g.s->published().gi.gather;
            rays += double(r.photonRays);
            hits += double(r.photonHits);
        }
        probes = rays / 32.0;   // (half of a probe's 64 directions stand over its surface)
        return rays > 0.0 ? hits / rays : -1.0;
    };
    double rays, probes;
    const double got = share(rays, probes), bar = 3.0 * std::sqrt(coin / rays + (square - mean * mean) / probes);
    std::printf("LAW origin_on_line.share %.6g <= %.6g (%.5f of %.0f rays hit a strip, the strips' share %.5f)\n", std::abs(got - mean), bar, got,
                rays, mean);
    check(rays > 1e5 && std::abs(got - mean) <= bar, "the rays from under the strips meet them");
    e->setArm("rays.originNew", 0.0);
    run(e, 12);
    const double lifted = share(rays, probes);
    std::printf("   from a start lifted along the normal: %.5f\n", lifted);
    check(std::abs(lifted - mean) > 10.0 * bar, "THE CONTROL: a lifted start passes the strips unseen");
    close(e, g);
    std::printf("\ngi.origin_on_line: %s (%d failures, %d frames)\n", failures ? "FAILED" : "PASSED", failures, frames);
    return failures ? 1 : 0;
}
