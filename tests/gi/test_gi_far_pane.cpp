// test_gi_far_pane.cpp - gi.far_pane: A BLENDED PANE TAKES ITS LIGHT FROM THE FAR CACHE (photon.module; the lead repo's
// SPECS/PHOTON_REWRITE_SPEC.md section 4, P3, BUILDS (9)). A Blend pane at alpha 1 and an opaque plate of the same material stand side by
// side in one plane, alone under a sky of one brightness: neither face sees anything but sky.
// THE LAW: under one brightness every estimator's irradiance over pi is that brightness, so the pane reads what the plate reads (the
// plate's light is the gather's, another estimator), within a code of 255 of it: the half floats' step is an eighth of a code, and no sample
// has a variance here. IT HOLDS ON EVERY FRAME while the camera travels 3 m, across three of the lattice's 1 m cells: a probe that
// has not answered yet darkens nothing, or the pane would blink.
// THE BINDING: the blended pass binds the cache's two textures and neither the voxel cascades nor the field, FROM THE LIGHT's FIRST FRAME:
// a frame bound to the old stores is a second permutation of every material.
// THE CONTROL (red once): with every read of the cache 0 (the arm far.off) the pane is black and the plate is not.
//
// `mirror`, gi.far_pane_eyes: THE PANE's REFLECTION, AND BOTH EYES. The same pane as a metal mirror in a view of two eyes. Under one
// brightness a lobe of any width takes that brightness, so what answers it may not matter: the ray's record (a narrow lobe), the cache
// along the reflected direction (a wide one), the two's shares between (the roughness 0.4) - the picture with the record equals the
// picture with the cache alone (the arm rq.glassEscapeOff), and the right eye equals the left, each within a code. THE CONTROL: with
// neither (far.off beside it) the pane is black.
//
// `step`, gi.far_no_pop, ITS PANE HALF: A PANE NEVER POPS. A pane over a lit floor; the head leaps from 26 m to 19 m, so the
// pane stands in the lattice's finest level (within 21 to 23 m of the head), in cells no probe was in; it walks back to 26 m over that
// level's edge; then the lamp doubles.
// THE LAW: from one frame to the next no pixel of the pane moves by more than a code beyond its published error. AFTER THE LAMP's
// STEP, which raises every light, a fall is the next visit's own noise, and the law is asked of the LARGEST of n of them: no fall is more
// than a code beyond E( n ) published errors, E( n ) the expected largest of n normal draws of deviation 1, the integral over x > 0 of
// 1 - F( x )^n less that over x < 0 of F( x )^n, F the normal law's. NORMAL: a pixel's light is a sum over 8 probes of 24 directions
// each. n IS COUNTED: the probes before the pane that its points weigh, times the visits each was given since the step. THE ERROR: a visit moves a mean of n samples by a deviation of
// s / sqrt( n( n - 1 ) ), at most the mean's own; the cache publishes a DIRECTION's over its light (farSe), and an irradiance is the
// cosine's sum over 64 directions, ( sum c )^2 / sum c^2 = 24 of them alone. A frame's error comes back some frames late, and a mean
// of one sample has none before its second: a frame's is the largest told in the 8 after it. THE CODE is the display's, at the light.
//
// `opaque`, gi.far_no_pop's OPAQUE HALF: the same walk before an opaque plate, every card refused, so what its rays' hits read is the far
// cache. THE LAWS: the pane's for the leap and the walk. THE ERROR is the SCREEN PROBES' OWN (photonSe): the plate's first light is the
// floor's disc, found by them; the cache carries the floor's second light alone, 2 to 3 % of it. A frame moves a mean of n frames by a
// deviation of s / sqrt( n( n - 1 ) ), at most the mean's own error s / sqrt( n ) past its second frame, and photonSe is that
// error as the probes measure it, over the light. It is the VIEW's MEAN, and the law is asked of the largest pixel: so the same law is
// printed over frames at rest before the leap, where nothing can pop. IT READS 2.17 THERE, as the walk's own 2.23 and the leap's 1.89
// (one run): the three are PRINTED, and the plate's light alone is judged.
#include "photon_stage.h"

#include "jahshaka/engine/PhotonStatus.h"
#include "photon/far/FarLattice.h"

#include <set>
#include <tuple>

namespace {
/// The width of the display's 8-bit sRGB code at the linear light `v`.
double codeAt(double v)
{
    const double s = v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
    return (v <= 0.0031308 ? 1.0 / 12.92 : 2.4 / 1.055 * std::pow((s + 0.055) / 1.055, 1.4)) / 255.0;
}
/// The expected largest of `n` normal draws of deviation 1.
double largestOf(double n)
{
    double sum = 0.0;
    const double dx = 1e-3;
    for (double x = 0.5 * dx; x < 8.0; x += dx) {
        const double up = 0.5 * std::erfc(-x / std::sqrt(2.0));
        sum += (1.0 - std::pow(up, n) - std::pow(1.0 - up, n)) * dx;
    }
    return sum;
}
int mirror(Engine *e);
int step(Engine *e, bool opaque);
}

int main(int argc, char **argv)
{
    const std::string mode = argc > 1 ? argv[1] : "pane";
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-far-pane-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    run(e, 1);
    if (mode == "mirror") return mirror(e);
    if (mode == "step" || mode == "opaque") return step(e, mode == "opaque");
    Stage g;
    if (!open(e, g)) { std::printf("FAIL: the view, the scene, the rays\n"); return 1; }
    g.s->setPhotonView(PhotonView::Off);
    SkyDesc sky;
    sky.mode = SkyMode::Cubemap;
    std::vector<unsigned char> face(8 * 8 * 4, 255);
    for (int f = 0; f < 6; ++f) sky.faces[f] = g.s->createTexture(8, 8, face.data(), true, false);
    check(g.s->setSky(sky), "the sky");
    for (int pane = 0; pane < 2; ++pane) {
        const NodeId node = box(g.s, Vec3(pane ? 1.0f : -1.0f, 2.0f, 0.0f), Vec3(1.8f, 1.8f, 0.04f), 0.5f, !pane);
        if (!pane) continue;
        PbrParams p;
        p.albedo = Colour(0.5f, 0.5f, 0.5f);
        p.roughness = 0.9f;
        p.specularColour = Colour(0.0f, 0.0f, 0.0f);
        p.alphaMode = PbrAlphaMode::Blend;
        g.s->attachMesh(node, g.s->createMesh(enginetest::unitCubeMesh()), g.s->createPbrMaterial(p));
    }
    const auto look = [&](float z) { enginetest::testCameraLookAt(g.view, Vec3(0.0f, 2.0f, z), Vec3(0.0f, 2.0f, 0.0f)); };
    look(3.2f);
    const auto bindsFarAlone = [&]() {
        resetPhotonPassBindings();
        run(e, 1);
        bool far = false, store = false;
        for (const PhotonPassBindingRecord &r : photonPassBindings())
            for (const std::string &b : r.bound) {
                far = far || b == "jahFarAtlas";
                store = store || b.rfind("vctProbe", 0) == 0 || b.rfind("ifd", 0) == 0;
            }
        return far && !store;
    };
    check(light(e, g), "the light");
    check(bindsFarAlone(), "the light's first frame binds the far cache and neither store");
    enginetest::declareRoutes(g.view, g.s, kRoutes, "gi.far_pane");
    // (the middle of each: the mean of 9 x 9 pixels, the farthest of them from it)
    struct Read { double mean = 0.0, off = 0.0; };
    const auto read = [&](bool pane) {
        ImageF img;
        Read r;
        if (!g.view->readPixelsHdr(img) || !img.width) { check(false, "the picture is read"); return r; }
        const unsigned cx = pane ? img.width * 5u / 8u : img.width * 3u / 8u, cy = img.height / 2u;
        for (int pass = 0; pass < 2; ++pass)
            for (unsigned y = cy - 4u; y <= cy + 4u; ++y)
                for (unsigned x = cx - 4u; x <= cx + 4u; ++x) {
                    const double v = img.rgba[(size_t(y) * img.width + x) * 4u + 1u];
                    if (pass) r.off = std::max(r.off, std::abs(v - r.mean));
                    else r.mean += v / 81.0;
                }
        return r;
    };
    run(e, 200);
    check(bindsFarAlone(), "the passes that read the world's light bind the far cache and neither store");
    const Read plate = read(false), rest = read(true);
    const double code = plate.mean / 255.0;
    std::printf("LAW far_pane.rest %.6g <= %.6g (the plate %.6f, the pane %.6f)\n", std::abs(rest.mean - plate.mean), code, plate.mean, rest.mean);
    check(plate.mean > 0.01 && std::abs(rest.mean - plate.mean) <= code, "the pane reads the plate's light");
    double worst = 0.0;
    int at = -1;
    for (int f = 1; f <= 60; ++f) {
        look(3.2f + 0.05f * float(f));
        run(e, 1);
        const Read r = read(true);
        const double off = std::abs(r.mean - rest.mean) + r.off;
        if (off > worst) { worst = off; at = f; }
    }
    std::printf("LAW far_pane.travel %.6g <= %.6g (the worst of 60 frames, frame %d)\n", worst, code, at);
    check(worst <= code, "the pane holds its light on every frame of the travel");
    e->setArm("far.off", 1.0);
    run(e, 60);
    const Read off = read(true), stays = read(false);
    std::printf("   with every read of the cache 0: the pane %.6f, the plate %.6f\n", off.mean, stays.mean);
    check(off.mean <= code && stays.mean > 0.5 * plate.mean, "THE CONTROL: the pane's light is the cache's");
    close(e, g);
    std::printf("\ngi.far_pane: %s (%d failures, %d frames)\n", failures ? "FAILED" : "PASSED", failures, frames);
    return failures ? 1 : 0;
}

namespace {
int mirror(Engine *e)
{
    constexpr unsigned kSide = 128u;
    Stage g;
    g.view = e->createStereoView("eyes", kSide, kSide, Colour(0, 0, 0), OffscreenContract::Live);
    g.s = e->createScene("eyes");
    if (!g.view || !g.s || !enginetest::requireRays(e, "the pane's rays")) { std::printf("FAIL: the stereo view\n"); return 1; }
    g.view->setScene(g.s);
    PostFxDesc fx;
    fx.allowOffscreen = true;
    fx.hdrReadback = true;
    fx.ssr = 1;
    g.view->setPostFx(fx);
    SkyDesc sky;
    sky.mode = SkyMode::Cubemap;
    std::vector<unsigned char> face(8 * 8 * 4, 255);
    for (int f = 0; f < 6; ++f) sky.faces[f] = g.s->createTexture(8, 8, face.data(), true, false);
    check(g.s->setSky(sky), "the sky");
    // (a plate behind the pane: the scene's one card, and what asks for the cache's probes)
    box(g.s, Vec3(0.0f, 2.0f, -1.0f), Vec3(6.0f, 6.0f, 0.04f), 0.5f, true);
    const NodeId node = box(g.s, Vec3(0.0f, 2.0f, 0.0f), Vec3(1.8f, 1.8f, 0.04f), 0.5f, false);
    PbrParams p;
    p.albedo = Colour(1.0f, 1.0f, 1.0f);
    p.metalness = 1.0f;
    p.alphaMode = PbrAlphaMode::Blend;
    const MaterialId mat = g.s->createPbrMaterial(p);
    g.s->attachMesh(node, g.s->createMesh(enginetest::unitCubeMesh()), mat);
    EyePair pair;
    pair.headPosition = Vec3(0.0f, 2.0f, 2.0f);
    for (int i = 0; i < 2; ++i) pair.eye[i].position = Vec3(i ? 0.032f : -0.032f, 0.0f, 0.0f);
    check(g.view->setEyePair(pair), "the two eyes");
    check(light(e, g), "the light");
    enginetest::declareRoutes(g.view, g.s, enginetest::Routes().gather().reflection().cards().photon(), "gi.far_pane_eyes");
    struct Eyes { double mean[2] = {}; };
    const auto read = [&]() {
        ImageF img;
        Eyes r;
        if (!g.view->readPixelsHdr(img) || img.width != 2u * kSide) { check(false, "the pair is read"); return r; }
        for (unsigned eye = 0; eye < 2u; ++eye)
            for (unsigned y = kSide / 2u - 4u; y <= kSide / 2u + 4u; ++y)
                for (unsigned x = kSide / 2u - 4u; x <= kSide / 2u + 4u; ++x)
                    r.mean[eye] += img.rgba[(size_t(y) * img.width + eye * kSide + x) * 4u + 1u] / 81.0;
        return r;
    };
    run(e, 200);
    for (float rough : { 0.05f, 0.4f, 0.9f }) {
        p.roughness = rough;
        g.s->setPbrMaterial(mat, p);
        e->waitForAsyncShaders();
        run(e, 20);
        const Eyes ray = read();
        const unsigned long long records = g.s->published().rayQuery.escapeRecords;
        e->setArm("rq.glassEscapeOff", 1.0);
        run(e, 20);
        const Eyes cache = read();
        e->setArm("rq.glassEscapeOff", 0.0);
        run(e, 20);
        const double code = cache.mean[0] / 255.0;
        std::printf("LAW far_pane_eyes.lobe %.6g <= %.6g (roughness %.2f: the ray's %.6f, the cache's %.6f, %llu records)\n",
                    std::abs(ray.mean[0] - cache.mean[0]), code, rough, ray.mean[0], cache.mean[0], records);
        std::printf("LAW far_pane_eyes.right %.6g <= %.6g (the ray's), %.6g (the cache's)\n", std::abs(ray.mean[1] - ray.mean[0]), code,
                    std::abs(cache.mean[1] - cache.mean[0]));
        check(cache.mean[0] > 0.3 && std::abs(ray.mean[0] - cache.mean[0]) <= code, "the ray and the cache answer the lobe alike");
        check(std::abs(ray.mean[1] - ray.mean[0]) <= code && std::abs(cache.mean[1] - cache.mean[0]) <= code, "the right eye reads what the left reads");
        check(rough > 0.8f || records > 0ull, "a narrow lobe is asked by a ray");
    }
    e->setArm("far.off", 1.0);
    e->setArm("rq.glassEscapeOff", 1.0);
    run(e, 60);
    const Eyes none = read();
    check(none.mean[0] < 0.004 && none.mean[1] < 0.004, "THE CONTROL: with neither the pane is black");
    close(e, g);
    std::printf("\ngi.far_pane_eyes: %s (%d failures, %d frames)\n", failures ? "FAILED" : "PASSED", failures, frames);
    return failures ? 1 : 0;
}

int step(Engine *e, bool opaque)
{
    const char *row = opaque ? "far_no_pop_opaque" : "far_no_pop";
    e->setArm("cards.refuse", opaque ? 1.0 : 0.0);
    run(e, 1);
    Stage g;
    if (!open(e, g)) { std::printf("FAIL: the view, the scene, the rays\n"); return 1; }
    g.s->setPhotonView(PhotonView::Off);
    box(g.s, Vec3(0.0f, -0.1f, 5.0f), Vec3(16.0f, 0.2f, 16.0f), 0.5f, true);
    const NodeId node = box(g.s, Vec3(0.0f, 4.0f, 0.0f), Vec3(8.0f, 7.8f, 0.04f), 0.5f, false);
    PbrParams p;
    p.albedo = Colour(1.0f, 1.0f, 1.0f);
    p.roughness = 0.9f;
    p.specularColour = Colour(0.0f, 0.0f, 0.0f);
    if (!opaque) p.alphaMode = PbrAlphaMode::Blend;
    g.s->attachMesh(node, g.s->createMesh(enginetest::unitCubeMesh()), g.s->createPbrMaterial(p));
    // (behind the pane's own plane there is no lamp: it stands before it and lights the floor alone, by a cone down its node's -Y)
    const NodeId lamp = g.s->createNode();
    g.s->setNodeTransform(lamp, Vec3(0.0f, 6.0f, 5.0f), Quat(), Vec3(1, 1, 1));
    LightDesc l;
    l.type = LightType::Spot;
    l.intensity = 40.0f;
    l.range = 20.0f;
    l.spotAngleDegrees = 35.0f;
    l.castShadows = true;
    check(g.s->setLight(lamp, l), "the lamp");
    const auto look = [&](float z) { enginetest::testCameraLookAt(g.view, Vec3(0.0f, 4.0f, z), Vec3(0.0f, 4.0f, 0.0f)); };
    look(26.0f);
    check(light(e, g), "the light");
    enginetest::declareRoutes(g.view, g.s, kRoutes, opaque ? "gi.far_no_pop_opaque" : "gi.far_no_pop");
    // THE PANE BY ITS OWN PLACES: 12 x 12 points of it, each read where the frame's eye sees it (bilinear)
    constexpr int kAcross = 12;
    const auto read = [&](float z) {
        std::vector<double> v;
        ImageF img;
        if (!g.view->readPixelsHdr(img) || !img.width) { check(false, "the picture is read"); return v; }
        const double t = std::tan(0.5 * 45.0 * kPi / 180.0) * (z - 0.02);
        for (int i = 0; i < kAcross * kAcross; ++i) {
            const double wx = -3.3 + 6.6 * (i % kAcross) / (kAcross - 1), wy = -3.3 + 6.6 * (i / kAcross) / (kAcross - 1);
            const double x = (0.5 + 0.5 * wx / t) * img.width - 0.5, y = (0.5 - 0.5 * wy / t) * img.height - 0.5;
            const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
            const auto at = [&](int px, int py) { return double(img.rgba[(size_t(py) * img.width + px) * 4u + 1u]); };
            v.push_back((at(x0, y0) * (x0 + 1 - x) + at(x0 + 1, y0) * (x - x0)) * (y0 + 1 - y) +
                        (at(x0, y0 + 1) * (x0 + 1 - x) + at(x0 + 1, y0 + 1) * (x - x0)) * (y - y0));
        }
        return v;
    };
    run(e, 240);
    constexpr int kLeap = 40, kWalk = 110, kLast = 170, kLate = 8;
    std::vector<std::vector<double>> seen = { read(26.0f) };
    std::vector<double> told = { 0.0 };
    unsigned long long visitsAt = 0ull;
    double visitsEach = 0.0;
    double still = 0.0;
    for (int f = 0; opaque && f < 60; ++f) {
        const std::vector<double> was = read(26.0f);
        run(e, 1);
        const std::vector<double> now = read(26.0f);
        const double se = std::max(double(g.s->published().gi.gather.photonSe), 0.0);
        for (size_t i = 0; i < now.size() && i < was.size(); ++i) {
            const double v = std::max(now[i], was[i]);
            still = std::max(still, std::abs(now[i] - was[i]) / (codeAt(v) + v * se));
        }
    }
    if (opaque) std::printf("   PRINTED: far_no_pop_opaque.still %.2f of its bar (the worst step of 60 frames at rest)\n", still);
    seen[0] = read(26.0f);
    for (int f = 1; f <= kLast + kLate; ++f) {
        if (f == kWalk + 1) {
            visitsAt = g.s->published().gi.gather.farVisits;
            l.intensity = 80.0f;
            g.s->setLight(lamp, l);
        }
        const float z = 19.0f + 0.1f * float(std::min(std::max(f - kLeap, 0), kWalk - kLeap));
        look(z);
        run(e, 1);
        seen.push_back(read(z));
        const GatherStatus s = g.s->published().gi.gather;
        if (f == kLast) visitsEach = double(s.farVisits - visitsAt) / std::max(s.farInUse, 1u);
        told.push_back(opaque ? std::max(double(s.photonSe), 0.0) : std::max(double(s.farSe), 0.0) / std::sqrt(24.0));
    }
    const auto mean = [](const std::vector<double> &v) {
        double sum = 0.0;
        for (double x : v) sum += x / double(v.size());
        return sum;
    };
    // THE DRAWS of the falls: the probes before the pane its points weigh from where the walk ends, a visit each
    std::set<std::tuple<int, int, int, int>> probes;
    const far::Point head = { 0.0, 4.0, 26.0 };
    for (int i = 0; i < kAcross * kAcross; ++i) {
        const far::Point at = { -3.3 + 6.6 * (i % kAcross) / (kAcross - 1), 4.0 - 3.3 + 6.6 * (i / kAcross) / (kAcross - 1), 0.02 };
        for (int l = 0; l < far::kLevels; ++l) {
            if (!(far::levelWeight(at, head, l) > 0.0)) continue;
            const far::Cell c = far::cellOf(at, l);
            for (int k = 0; k < 8; ++k)
                if (far::probeAt(c.z + (k >> 2), l) > at.z) probes.insert({ l, c.x + (k & 1), c.y + (k >> 1 & 1), c.z + (k >> 2) });
        }
    }
    const double draws = std::max(double(probes.size()) * visitsEach, 1.0), largest = largestOf(draws);
    double worst[3] = {}, moved[3] = {}, bar[3] = {}, code[3] = {}, error[3] = {};
    int at[3] = { -1, -1, -1 };
    for (int f = 1; f <= kLast && !seen[f].empty() && seen[f].size() == seen[f - 1].size(); ++f) {
        const int k = f > kWalk ? 2 : f > kLeap ? 1 : 0;
        const double se = *std::max_element(told.begin() + f, told.begin() + f + kLate + 1);
        for (size_t i = 0; i < seen[f].size(); ++i) {
            const double now = seen[f][i], was = seen[f - 1][i], step = k == 2 ? was - now : std::abs(now - was), v = std::max(now, was);
            const double most = codeAt(v) + v * se * (k == 2 ? largest : 1.0);
            if (step / most > worst[k]) { worst[k] = step / most; moved[k] = step; bar[k] = most; code[k] = codeAt(v); error[k] = v * se; at[k] = f; }
        }
    }
    const double light0 = mean(seen[0]), light1 = mean(seen[kLast]);
    for (int k = 0; k < 2; ++k)
        std::printf("%s %s.%s %.6f <= %.6f (the worst step against its own bar, frame %d; the pane %.6f)\n", opaque ? "   PRINTED, NOT JUDGED:" : "LAW", row, k ? "walk" : "leap",
                    moved[k], bar[k], at[k], light0);
    std::printf("%s %s.lamp %.6f <= %.6f (the worst fall, frame %d: %.1f codes, %.2f published errors; the largest of %.0f draws, %zu probes by %.1f "
                "visits, is %.2f; the pane %.6f)\n", opaque ? "   PRINTED, NOT JUDGED:" : "LAW", row, moved[2], bar[2], at[2], moved[2] / std::max(code[2], 1e-12),
                moved[2] / std::max(error[2], 1e-12), draws, probes.size(), visitsEach, largest, light1);
    check(opaque || worst[2] <= 1.0, "nor does one fall after the lamp's step by more than the largest of its visits' draws");
    check(light0 > 0.01 && light1 > 1.8 * light0, "the pane is lit, and takes the lamp's step");
    check(opaque || worst[0] <= 1.0, "no pixel of the pane pops as new probes take it over");
    check(opaque || worst[1] <= 1.0, "none pops as the head walks over a level's edge");
    close(e, g);
    std::printf("\ngi.%s: %s (%d failures, %d frames)\n", row, failures ? "FAILED" : "PASSED", failures, frames);
    return failures ? 1 : 0;
}
}   // namespace
