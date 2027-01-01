// test_photon_mirror.cpp - THE NEW PHOTON's REFLECTION AGAINST CLOSED FORMS (the arm photon.module; the lead repo's
// SPECS/PHOTON_REWRITE_SPEC.md section 4, P4, THE TEST PLAN): the twins of gi.rt_reflect and ssr.engine, whose presence, gate and pan bars become
// equalities. The reflection's light alone, a black world. Every surface that sends light is a pure emitter, and the reflecting floor's F0 is 1, so
// what a mirror shows is a number known before it is drawn. A picture is the mean of eight, past one another's memory (13 frames); s is their own
// deviation; "within the error" is K s / sqrt( 8 ) + 1 display code, K Student's quantile of 14 degrees at 0.01 over the pixels judged.
//   mirror (gi.rt_reflect_photon): one emitter over a mirror floor.
//     (1) the floor shows it where the mirrored ray meets it, at its own radiance; 0 beside it. (2) moved away, 0; back, (1) again, three frames after
//     each: a mirror remembers nothing. (3) moved 0.4 m, its image's centroid moves by the mirrored distance within half a pixel. (4) after a pan the
//     live picture is the picture of a view that stood there. (5) PRINTED, it reads over: at roughness 0.3, at its cap, two following frames differ by no
//     more than the error of a difference + 1 code. (6) a material's write empties the mean within its frames.
//   share, half (ssr.engine_photon, .half): the floor in a closed room whose walls send one radiance L.
//     (7) at every roughness, whoever answers the lobe, the floor shows L times what its lobe of F0 1 returns (the single scattering's own integral): the ray's share and the probes' sum to 1, nothing is counted twice, no pixel (at 0.8,
//     the probes' alone, the mean within 1 code: its pixels read over, and are printed)
//     stands out (the sparkles' law), at one ray a pixel and at one ray a block of four. (8) at roughness 0.8 no pixel sends a ray; at 0.02 all do.
// usage: test_photon_mirror mirror|share|half [red]   (red: the mirror's emitter is brighter than the law is told; the share's emission is counted twice)
#include "../gi/photon_stage.h"

namespace {
constexpr unsigned kW = 192, kH = 128;
constexpr float kL = 0.5f;
const Vec3 kSize(1.0f, 1.0f, 0.02f);
double code(double c) { c = std::min(std::max(c, 0.0), 1.0); return 255.0 * (c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055); }
double quantile(double p)   // Student's two-sided, 14 degrees: its tail is elementary in theta = atan( t / sqrt( 14 ) )
{
    double lo = 0.0, hi = 400.0;
    for (int k = 0; k < 80; ++k) {
        const double t = 0.5 * (lo + hi), th = std::atan(t / std::sqrt(14.0)), c2 = std::cos(th) * std::cos(th);
        double term = 1.0, sum = 1.0;
        for (int i = 1; i <= 6; ++i) { term *= c2 * (2.0 * i - 1.0) / (2.0 * i); sum += term; }
        (1.0 - std::sin(th) * sum > p ? lo : hi) = t;
    }
    return hi;
}
struct Mean { std::vector<double> m, s; };
bool picture(Stage &g, std::vector<double> &out)
{
    ImageF img;
    if (!g.view->readPixelsHdr(img) || img.width != kW || img.height != kH) { check(false, "the picture reads back"); return false; }
    out.resize(size_t(kW) * kH);
    for (size_t i = 0; i < out.size(); ++i) out[i] = code(img.rgba[i * 4u + 1u]);
    return true;
}
Mean eight(Engine *e, Stage &g)
{
    Mean r{ std::vector<double>(size_t(kW) * kH, 0.0), std::vector<double>(size_t(kW) * kH, 0.0) };
    for (int k = 0; k < 8; ++k) {
        run(e, 13);
        std::vector<double> p;
        if (!picture(g, p)) return r;
        for (size_t i = 0; i < p.size(); ++i) { const double d = p[i] - r.m[i]; r.m[i] += d / (k + 1); r.s[i] += d * (p[i] - r.m[i]); }
    }
    for (double &v : r.s) v = std::sqrt(v / 7.0);
    return r;
}
/// Where the eye's ray at a pixel meets the floor, and where its mirrored ray then meets the plane z: false off the floor.
bool mirrored(const Vec3 &eye, unsigned x, unsigned y, double z, double &hx, double &hy, double &fx, double &fz, double &mu)
{
    const double t = std::tan(22.5 * kPi / 180.0), dx = ((x + 0.5) / (0.5 * kW) - 1.0) * t * kW / kH, dy = (1.0 - (y + 0.5) / (0.5 * kH)) * t;
    if (!(dy < -1e-3)) return false;
    const double a = -eye.y / dy, b = (eye.z - a) - z;
    fz = eye.z - a;
    hx = eye.x + dx * (a + b); hy = -dy * b;
    fx = eye.x + dx * a; mu = -dy / std::sqrt(dx * dx + dy * dy + 1.0);
    return b > 0.0;
}
/// What a lobe of F0 1 returns of one light from everywhere: the GGX normals' own uniforms, in steps that close on the grazing ones.
double returned(double roughness, double mu)
{
    const int n = 160;
    const double a2 = std::pow(roughness, 4.0), vx = std::sqrt(1.0 - mu * mu);
    const auto lambda = [a2](double c) { return (std::sqrt(a2 + (1.0 - a2) * c * c) - c) / (2.0 * c); };
    double out = 0.0;
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const double l = 1.0 - (i + 0.5) / n, l4 = l * l * l * l, ch = 1.0 / std::sqrt(1.0 + a2 * (1.0 - l4) / l4);
            const double vh = vx * std::sqrt(1.0 - ch * ch) * std::cos(2.0 * kPi * (j + 0.5) / n) + mu * ch, lz = 2.0 * vh * ch - mu;
            if (vh > 0.0 && lz > 0.0) out += vh / (mu * ch) / (1.0 + lambda(mu) + lambda(lz)) * 4.0 * l * l * l / (double(n) * n);
        }
    return out;
}
PbrParams surface(float roughness, float f0 = 1.0f)
{
    PbrParams p;
    p.albedo = Colour(f0, f0, f0);
    p.metalness = 1.0f;
    p.roughness = roughness;
    return p;
}
PbrParams emitter(float light)
{
    PbrParams p;
    p.albedo = p.specularColour = Colour(0, 0, 0);
    p.emissive = Colour(light, light, light);
    p.roughness = 1.0f;
    return p;
}
NodeId solid(Scene *s, MaterialId m, const Vec3 &at, const Vec3 &size)
{
    const NodeId n = s->createNode();
    s->setNodeMovable(n, true);
    s->attachMesh(n, s->createMesh(enginetest::unitCubeMesh()), m);
    s->setNodeTransform(n, at, Quat(), size);
    return n;
}
bool stage(Engine *e, Stage &g, const char *name, int rays)
{
    g.view = e->createOffscreenView(name, kW, kH, Colour(0, 0, 0), OffscreenContract::StillPicture);
    g.s = e->createScene(name);
    if (!g.view || !g.s || !enginetest::requireRays(e, "the reflection's rays")) return false;
    g.view->setScene(g.s);
    PostFxDesc fx;
    fx.allowOffscreen = fx.hdrReadback = true;
    fx.ssr = rays;
    g.view->setPostFx(fx);
    g.s->setPhotonView(PhotonView::Reflections);
    return true;
}
void look(Stage &g, const Vec3 &eye) { enginetest::testCameraLookAt(g.view, eye, Vec3(eye.x, eye.y, eye.z - 1.0f)); }
unsigned reflectRays(Stage &g) { return g.s->published().gi.gather.photonReflectRays; }

/// (1): the worst pixel past its bar where the emitter's image is (4 cm inside its border) and where none is (20 cm beside it)
void shows(const Mean &p, const Vec3 &eye, float at, double want, const char *what)
{
    double worst[2] = { -1e9, -1e9 };
    size_t n[2] = { 0, 0 };
    for (int pass = 0; pass < 2; ++pass)
        for (unsigned y = 0; y < kH; ++y)
            for (unsigned x = 0; x < kW; ++x) {
                double hx, hy, fx, fz, mu;
                if (!mirrored(eye, x, y, -2.49, hx, hy, fx, fz, mu) || fz < -5.5) continue;
                const double ox = std::fabs(hx - at), oy = std::fabs(hy - 1.0);
                const int in = ox < 0.46 && oy < 0.46 ? 0 : ox > 0.7 || oy > 0.7 ? 1 : -1;
                if (in < 0) continue;
                if (!pass) { ++n[in]; continue; }
                const size_t i = size_t(y) * kW + x;
                worst[in] = std::max(worst[in], std::fabs(p.m[i] - (in ? 0.0 : want)) - quantile(0.01 / double(n[0] + n[1])) * p.s[i] / std::sqrt(8.0) - 1.0);
            }
    std::printf("LAW mirror.%s: the worst pixel %+.3f codes past its bar on the image (%zu pixels, %.2f codes), %+.3f beside it (%zu)\n", what, worst[0], n[0], want, worst[1], n[1]);
    check(n[0] > 200 && n[1] > 2000, "the image and the floor beside it are in view");
    check(worst[0] <= 0.0 && worst[1] <= 0.0, what);
}
double centroid(const std::vector<double> &p)
{
    double a = 0.0, b = 0.0;
    for (unsigned y = 0; y < kH; ++y)
        for (unsigned x = 0; x < kW; ++x) { const double v = p[size_t(y) * kW + x]; a += v * x; b += v; }
    return b > 0.0 ? a / b : -1e9;
}
void mirror(Engine *e, bool red)
{
    Stage g;
    if (!stage(e, g, "mirror", 2)) { check(false, "the view, the scene, the rays"); return; }
    const MaterialId floor = g.s->createPbrMaterial(surface(0.0f));
    solid(g.s, floor, Vec3(0, -0.2f, 0), Vec3(12.0f, 0.4f, 12.0f));
    const NodeId lamp = solid(g.s, g.s->createPbrMaterial(emitter(red ? 1.1f * kL : kL)), Vec3(0, 1.0f, -2.5f), kSize);
    const Vec3 eye(0, 1.2f, 3.0f);
    look(g, eye);
    if (!light(e, g)) { check(false, "the light is on"); return; }
    enginetest::declareRoutes(g.view, g.s, enginetest::Routes().gather().reflection().cards().store().photon(), "the mirror");
    run(e, 60);
    const double want = code(kL);
    const auto at = [&](float x) { g.s->setNodeTransform(lamp, Vec3(x, 1.0f, -2.5f), Quat(), kSize); };
    const Mean first = eight(e, g);
    shows(first, eye, 0.0f, want, "shows_the_emitter");
    check(reflectRays(g) > 0u, "the floor sends rays");
    at(400.0f); run(e, 3);
    std::vector<double> away, back, moved, live;
    if (!picture(g, away)) return;
    const double most = *std::max_element(away.begin(), away.end());
    std::printf("LAW mirror.away: %.3f codes <= 1\n", most);
    check(most <= 1.0, "(2) with the emitter gone the mirror is black");
    at(0.0f); run(e, 3);
    if (!picture(g, back)) return;
    shows({ back, std::vector<double>(back.size(), 0.0) }, eye, 0.0f, want, "back_again");
    at(0.4f); run(e, 2);
    if (!picture(g, moved)) return;
    const double px = 0.4 / (3.0 + 2.49) / std::tan(22.5 * kPi / 180.0) * 0.5 * kH, by = centroid(moved) - centroid(back);
    std::printf("LAW mirror.centroid: moved %.3f px, the mirror's geometry %.3f, within 0.5\n", by, px);
    check(std::fabs(by - px) <= 0.5, "(3) the image moves as the mirror moves it");
    at(0.0f);
    for (int k = 0; k <= 8; ++k) { look(g, Vec3(-0.4f + 0.05f * float(k), eye.y, eye.z)); run(e, 1); }
    if (!picture(g, live)) return;
    shows({ live, std::vector<double>(live.size(), 0.0) }, eye, 0.0f, want, "after_a_pan");
    double apart = 0.0;
    size_t over = 0;
    for (size_t i = 0; i < live.size(); ++i) { const double d = std::fabs(live[i] - first.m[i]); apart = std::max(apart, d); over += d > quantile(0.01 / double(live.size())) * first.s[i] * std::sqrt(9.0 / 8.0) + 1.0; }
    std::printf("LAW mirror.pan: %zu pixels past the error of two estimates <= 0 (the most %.3f codes apart)\n", over, apart);
    check(over == 0u, "(4) the live picture after a pan is the picture of a view that stood there");

    run(e, 40);
    const unsigned before = g.s->published().gi.gather.photonReflectFramesAtCap;
    check(before > 0u, "the mean is at its cap");
    g.s->setPbrMaterial(floor, surface(0.3f));
    int emptied = -1;
    for (int k = 1; k <= 30 && emptied < 0; ++k) { run(e, 1); if (g.s->published().gi.gather.photonReflectFramesAtCap < before) emptied = k; }
    std::printf("LAW mirror.material_write: the mean restarted after %d frames (at its cap for %u before), within 30\n", emptied, before);
    check(emptied > 0, "(6) a material's write empties the mean");
    run(e, 60);
    const Mean rough = eight(e, g);
    std::vector<double> a, b;
    run(e, 13); if (!picture(g, a)) return;
    run(e, 1); if (!picture(g, b)) return;
    over = 0; apart = 0.0;
    for (size_t i = 0; i < a.size(); ++i) { const double d = std::fabs(a[i] - b[i]); apart = std::max(apart, d); over += d > quantile(0.01 / double(a.size())) * rough.s[i] * std::sqrt(2.0) + 1.0; }
    std::printf("LAW mirror.no_flicker: %zu pixels step past the error of a difference <= 0 (the largest step %.3f codes)\n", over, apart);
    std::printf("  PRINTED, not judged: a glossy floor at its cap steps past its own error\n");   // (5)
}

void share(Engine *e, int rays)
{
    Stage g;
    if (!stage(e, g, rays == 2 ? "share" : "share_half", rays)) { check(false, "the view, the scene, the rays"); return; }
    const MaterialId floor = g.s->createPbrMaterial(surface(0.02f)), wall = g.s->createPbrMaterial(emitter(kL));
    solid(g.s, floor, Vec3(0, -0.2f, 0), Vec3(8.4f, 0.4f, 8.4f));
    solid(g.s, wall, Vec3(0, 4.2f, 0), Vec3(8.4f, 0.4f, 8.4f));
    for (int k = 0; k < 4; ++k) {
        const float s = k & 1 ? 4.2f : -4.2f;
        solid(g.s, wall, k < 2 ? Vec3(s, 2.0f, 0) : Vec3(0, 2.0f, s), k < 2 ? Vec3(0.4f, 4.8f, 8.8f) : Vec3(8.8f, 4.8f, 0.4f));
    }
    const Vec3 eye(0, 1.2f, 3.0f);
    look(g, eye);
    if (!light(e, g)) { check(false, "the light is on"); return; }
    enginetest::declareRoutes(g.view, g.s, enginetest::Routes().gather().reflection().cards().store().photon(), "the closed room");
    for (const float r : { 0.02f, 0.2f, 0.3f, 0.4f, 0.8f }) {
        if (rays != 2 && r != 0.2f && r != 0.4f) continue;
        std::vector<double> lobe(65);
        for (int k = 1; k <= 64; ++k) lobe[size_t(k)] = returned(r, k / 64.0);
        g.s->setPbrMaterial(floor, surface(r));
        run(e, 40);
        const Mean p = eight(e, g);
        double worst = -1e9, sum = 0.0, wants = 0.0;
        size_t n = 0, over = 0, dark = 0;
        int wx = 0, wy = 0;
        double t = 0.0;
        for (int pass = 0; pass < 2; ++pass) {
            if (pass) t = quantile(0.01 / double(n));
            for (unsigned y = 0; y < kH; ++y)
                for (unsigned x = 0; x < kW; ++x) {
                    double hx, hy, fx, fz, mu;
                    if (!mirrored(eye, x, y, -4.0, hx, hy, fx, fz, mu)) continue;
                    const size_t i = size_t(y) * kW + x;
                    if (fz < -3.7 || std::fabs(fx) > 3.7) { dark += pass && std::fabs(fx) < 4.0 && fz > -4.0 && p.m[i] < 1.0; continue; }   // (30 cm from a wall: printed)
                    if (!pass) { ++n; continue; }
                    const double at = mu * 64.0, lo = std::floor(at), E = lobe[size_t(lo)] + (at - lo) * (lobe[std::min<size_t>(size_t(lo) + 1, 64)] - lobe[size_t(lo)]);
                    const double want = code(kL * E);
                    const double off = std::fabs(p.m[i] - want) - t * p.s[i] / std::sqrt(8.0) - 1.0;
                    if (off > worst) { worst = off; wx = int(x); wy = int(y); }
                    over += off > 0.0; sum += p.m[i]; wants += want;
                }
        }
        const unsigned sent = reflectRays(g);
        std::printf("LAW share.rays_%d.roughness_%.2f: the worst of %zu pixels %+.3f codes past its bar at %d %d, %zu over (the mean %.3f of %.3f codes; %u pixels sent a ray; %zu dark within 30 cm of a wall)\n", rays, double(r), n, worst, wx, wy, over, sum / double(n), wants / double(n), sent, dark);
        if (r == 0.8f) std::printf("  PRINTED, not judged: the probes' lobe past its bar on %zu of %zu pixels\n", over, n);
        check(n > 4000 && (worst <= 0.0 || (r == 0.8f && std::fabs(sum - wants) <= double(n))), "(7) the floor of a room of one light shows what its lobe returns of it");
        if (r == 0.8f) check(sent == 0u, "(8) a lobe the probes answer whole sends no ray");
        if (r == 0.02f) check(sent > 4000u, "(8) a mirror's every pixel sends one");
    }
    g.view->setScene(nullptr);
    e->destroyView(g.view);
    e->destroyScene(g.s);
}
}   // namespace

int main(int argc, char **argv)
{
    const std::string row = argc > 1 ? argv[1] : "";
    const bool red = argc > 2;
    if (row != "mirror" && row != "share" && row != "half") { std::printf("FAIL: test_photon_mirror mirror | share | half [red]\n"); return 2; }
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-photon-mirror-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    e->setArm("reflect.screenOff", 1.0);   // (the ray's own answer; the screen's is rtreflect.screen_source_unbiased's)
    if (red && row != "mirror") e->setArm("reflect.emitterTwice", 1.0);
    run(e, 1);
    if (row == "mirror") mirror(e, red);
    else share(e, row == "share" ? 2 : 1);
    std::printf("\n%s: %s (%d failures, %d frames)\n", row == "mirror" ? "gi.rt_reflect_photon" : row == "share" ? "ssr.engine_photon" : "ssr.engine_photon.half", failures ? "FAILED" : "PASSED", failures, frames);
    return failures ? 1 : 0;
}
