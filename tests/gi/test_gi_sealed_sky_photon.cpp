// gi.sealed_sky, gi.sealed_sky_epic - THE SKY CANNOT LIGHT A SEALED ROOM, on the new Photon (the arm photon.module; L9: no light of any type
// passes a wall). A closed box (4 x 3 x 4 m inside, 0.4 m walls, albedo 0.6) under a uniform white sky of radiance 1 and nothing
// else, at High (argv[1] "ray") and at Epic ("epic"); every read where the view has converged, but (8).
// It replaced the laws of the same names on the old module, whose stores (the voxel halves, the field, the cards' TLAS gather) are not the
// new one's: test_gi_sealed_sky.cpp keeps them for gi.sealed_sky_shift and leaves with it.
//
// THE EXACT ANSWER INSIDE IS 0: every ray from a point of the room ends on the shell. THE LAWS, the bounce on:
//   (1) THE CONTROL - the sky is on: the bounce the roof's cards hold (the mean radiance over a texel's hemisphere: CardSample::bounce; the
//       roof sees the sky alone, so every sample is 1) is 1 within a store step a visit's rounding can leave, and R, the roof's light the
//       bars stand on, is the albedo times it;
//   (2) THE CARDS - the card a ray would read at every point of an 8 x 8 grid on each of the room's six faces (0.15 m in from its
//       edges) was visited and holds no light at all: its bounce and its direct light are 0;
//   (7) THE PIXEL - the composed HDR picture inside: the matte middle, two METAL panels on the back wall (metalness 1: the specular term
//       alone), a smooth one (roughness 0.05) and a rough one (0.5), and their borders: each one's brightest pixel under q;
//   (8) THE TELEPORT INTO THE BOX - the camera jumps from the pose above the box to the one inside, and EVERY frame until the view has converged is
//       read: the picture's middle, its brightest pixel at most q (no probe of the far cache, no card and no last picture brings the sky in);
//   (9) THE CAPTURED CUBE (Epic) - the same sky as a CUBEMAP of radiance 1 (the environment cube the specular reads): (7) again.
// q IS ONE STEP OF THE STORES' HALF FLOAT AT R, 2^(floor(log2 R) - 10): what the readback can resolve against the scene's own light.
// RED ONCE: the far cache's planes not asked while every hit reads it (the last argument photon:far.distanceOff=1, with cards.refuse).
// A fixture (the engine alone, one small offscreen view). Counted in frames.
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/PhotonStatus.h"
#include "jahshaka/engine/Photon.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Pictures.h"
#include "jahshaka/engine/Published.h"
#include "jahshaka/engine/Sky.h"
#include "../support/enginetesthelpers.h"
#include "referee/lawline.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>
using namespace jahshaka::engine;

namespace {
int g_fail = 0;
double quantumOf(double R) { return R > 0.0 ? std::ldexp(1.0, int(std::floor(std::log2(R))) - 10) : 0.0; }
/// THE LAW LINES (irisgl/referee/lawline.h): in % of R against the bar, named <tier>.<law>.
std::string g_pass = "high";
void law(const char *what, double v, double R)
{
    const std::string n = g_pass + "." + what;
    enginetest::lawLine(n.c_str(), R > 0.0 ? 100.0 * v / R : -1.0, "%R", "<", R > 0.0 ? 100.0 * quantumOf(R) / R : 0.0);
}
void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
    if (!ok) ++g_fail;
}
NodeId box(Scene *s, const Vec3 &at, const Vec3 &size, const PbrParams &p)
{
    const NodeId node = s->createNode();
    MeshData d = enginetest::unitCubeMesh();
    d.cards = enginetest::boxCards(0.5f);
    const MeshId mesh = s->createMesh(d);
    const MaterialId mat = s->createPbrMaterial(p);
    if (!node || !mesh || !mat || !s->attachMesh(node, mesh, mat)) return 0;
    enginetest::poseRegistry()[s][node] = enginetest::NodePose{};
    enginetest::setNodePosition(s, node, Vec3(at.x, at.y, at.z));
    enginetest::setNodeScale(s, node, size);
    return node;
}
}   // namespace

int main(int argc, char **argv)
{
    const std::string mode = argc > 1 ? argv[1] : "";
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-sealed-sky-photon-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    int frames = 1;
    if ((mode != "ray" && mode != "epic") || !enginetest::photonTwin(e, argc, argv)) {
        std::printf("FAIL: usage: test_gi_sealed_sky_photon ray|epic photon[:<arm>=<value>]\n");
        return 2;
    }
    const auto run = [&](int n) { enginetest::frames(e, n); frames += n; };
    View *view = e->createOffscreenView("sealed_sky", 256, 256, Colour(0, 0, 0), OffscreenContract::StillPicture);
    Scene *scene = e->createScene("sealed_sky");
    if (!view || !scene) { std::printf("FAIL: view/scene\n"); return 1; }
    view->setScene(scene);
    {
        PostFxDesc fx;
        fx.allowOffscreen = true;
        fx.ssr = 1;
        fx.hdrReadback = true;
        view->setPostFx(fx);
    }
    const float kAlbedo = 0.6f;
    PbrParams matte;
    matte.albedo = Colour(kAlbedo, kAlbedo, kAlbedo);
    matte.roughness = 0.9f;
    // the room
    box(scene, Vec3(0.0f, -0.2f, 0.0f), Vec3(4.8f, 0.4f, 4.8f), matte);
    const NodeId roof = box(scene, Vec3(0.0f, 3.2f, 0.0f), Vec3(4.8f, 0.4f, 4.8f), matte);
    box(scene, Vec3(-2.2f, 1.5f, 0.0f), Vec3(0.4f, 3.0f, 4.0f), matte);
    box(scene, Vec3(2.2f, 1.5f, 0.0f), Vec3(0.4f, 3.0f, 4.0f), matte);
    box(scene, Vec3(0.0f, 1.5f, -2.2f), Vec3(4.8f, 3.0f, 0.4f), matte);
    box(scene, Vec3(0.0f, 1.5f, 2.2f), Vec3(4.8f, 3.0f, 0.4f), matte);
    box(scene, Vec3(0.0f, -0.6f, 0.0f), Vec3(20.0f, 0.4f, 20.0f), matte);   // the ground the box stands on
    // (7)'s SPECULAR: two metal panels on the back wall's inside, 4 cm thick, their front face 5 cm off the wall, filling
    // the inside camera's middle - the smooth one on the left (x < 0), the rough one on the right
    struct Panel { float x0, x1, y0, y1, z; const char *name; };
    const Panel panels[2] = { { -1.05f, -0.05f, 0.6f, 1.8f, -1.95f, "the smooth panel (roughness 0.05)" },
                              { 0.05f, 1.05f, 0.6f, 1.8f, -1.95f, "the rough panel (roughness 0.5)" } };
    for (int k = 0; k < 2; ++k) {
        PbrParams metal;
        metal.albedo = Colour(0.9f, 0.9f, 0.9f);
        metal.metalness = 1.0f;
        metal.roughness = k == 0 ? 0.05f : 0.5f;
        const Panel &q = panels[k];
        box(scene, Vec3(0.5f * (q.x0 + q.x1), 0.5f * (q.y0 + q.y1), q.z - 0.02f),
            Vec3(q.x1 - q.x0, q.y1 - q.y0, 0.04f), metal);
    }
    float sh[27] = { 0 };
    sh[0] = sh[1] = sh[2] = 1.0f;   // a uniform white sky of radiance 1
    scene->setAmbientSh(sh);

    // until the view has converged, `each` after every frame
    const auto settle = [&](const char *what, const std::function<void(int)> &each = {}) {
        int f = 0;
        const int n = enginetest::converge(e, view, scene, what, [&] { if (each) each(f); ++f; });
        frames += std::max(n, 0);
        return n;
    };
    // THE INSIDE CAMERA and where a world point lands in its picture (testCameraDescLookAt's basis, 45 degrees vertical,
    // the view's square aspect; top-left origin)
    const Vec3 inPos(0.0f, 1.5f, 1.4f), inAt(0.0f, 1.0f, -2.0f);
    const auto toPixel = [&](const Vec3 &w, unsigned W, unsigned H, double &px, double &py) {
        double f[3] = { inAt.x - inPos.x, inAt.y - inPos.y, inAt.z - inPos.z };
        const double fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
        for (double &c : f) c /= fl;
        double r[3] = { -f[2], 0.0, f[0] };   // f x (0, 1, 0)
        const double rl = std::sqrt(r[0] * r[0] + r[2] * r[2]);
        r[0] /= rl; r[2] /= rl;
        const double u[3] = { r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0] };
        const double d[3] = { w.x - inPos.x, w.y - inPos.y, w.z - inPos.z };
        const double xc = d[0] * r[0] + d[1] * r[1] + d[2] * r[2], yc = d[0] * u[0] + d[1] * u[1] + d[2] * u[2],
                     zc = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
        const double t = std::tan(0.5 * 45.0 * 3.14159265358979 / 180.0), aspect = double(W) / double(H);
        px = (0.5 + 0.5 * xc / (zc * t * aspect)) * W;
        py = (0.5 - 0.5 * yc / (zc * t)) * H;
    };
    // a panel's pixels: the rectangle inside its four projected corners, 3 px in (`outer`: the corners' bounds, 2 px out)
    struct Rect { int x0 = 0, y0 = 0, x1 = -1, y1 = -1; bool has(int x, int y) const { return x >= x0 && x <= x1 && y >= y0 && y <= y1; } };
    const auto panelRect = [&](const Panel &q, unsigned W, unsigned H, bool outer) {
        double ax[4], ay[4];
        const Vec3 c[4] = { Vec3(q.x0, q.y0, q.z), Vec3(q.x1, q.y0, q.z), Vec3(q.x0, q.y1, q.z), Vec3(q.x1, q.y1, q.z) };
        for (int k = 0; k < 4; ++k) toPixel(c[k], W, H, ax[k], ay[k]);
        Rect r;
        if (outer) {
            r.x0 = int(std::floor(std::min(std::min(ax[0], ax[1]), std::min(ax[2], ax[3])))) - 2;
            r.x1 = int(std::ceil(std::max(std::max(ax[0], ax[1]), std::max(ax[2], ax[3])))) + 2;
            r.y0 = int(std::floor(std::min(std::min(ay[0], ay[1]), std::min(ay[2], ay[3])))) - 2;
            r.y1 = int(std::ceil(std::max(std::max(ay[0], ay[1]), std::max(ay[2], ay[3])))) + 2;
        } else {
            r.x0 = int(std::ceil(std::max(ax[0], ax[2]))) + 3;   // the left corners' innermost
            r.x1 = int(std::floor(std::min(ax[1], ax[3]))) - 3;
            r.y0 = int(std::ceil(std::max(ay[2], ay[3]))) + 3;   // the top corners (y1) lie higher: smaller rows
            r.y1 = int(std::floor(std::min(ay[0], ay[1]))) - 3;
        }
        return r;
    };
    // (7)'s read of one picture: the matte middle's brightest pixel (the panels left out) and each panel's
    struct PixRead {
        bool ok = false;
        double diffuse = 0.0, spec[2] = { 0.0, 0.0 }, border = 0.0, middle = 0.0;
        unsigned specPx[2] = { 0u, 0u };
        int borderAt[2] = { -1, -1 };
    };
    const auto readPicture = [&]() {
        PixRead r;
        ImageF pic;
        if (!view->readPixelsHdr(pic) || pic.width < 64u || pic.height < 64u) return r;
        r.ok = true;
        const Rect in[2] = { panelRect(panels[0], pic.width, pic.height, false), panelRect(panels[1], pic.width, pic.height, false) };
        const Rect out[2] = { panelRect(panels[0], pic.width, pic.height, true), panelRect(panels[1], pic.width, pic.height, true) };
        for (unsigned y = 0; y < pic.height; ++y)
            for (unsigned x = 0; x < pic.width; ++x) {
                const Colour c = pic.at(x, y);
                const double v = std::max(c.r, std::max(c.g, c.b));
                const bool mid = x >= pic.width / 4u && x < pic.width * 3u / 4u && y >= pic.height / 4u && y < pic.height * 3u / 4u;
                if (mid) r.middle = std::max(r.middle, v);
                bool inner = false, outerHit = false;
                for (int k = 0; k < 2; ++k) {
                    if (in[k].has(int(x), int(y))) { r.spec[k] = std::max(r.spec[k], v); ++r.specPx[k]; inner = true; }
                    outerHit = outerHit || out[k].has(int(x), int(y));
                }
                // THE PANELS' BORDERS: their edges and side faces (metal, seen at a grazing angle) and the wall beside them
                if (outerHit && !inner && v > r.border) { r.border = v; r.borderAt[0] = int(x); r.borderAt[1] = int(y); }
                if (mid && !outerHit) r.diffuse = std::max(r.diffuse, v);
            }
        return r;
    };
    // (7) THE PIXEL inside, diffuse and specular, against R
    const auto pixelLaw = [&](double R, const char *tier) {
        const PixRead p = readPicture();
        std::printf("   (7) %s, the picture inside at rest: the matte middle's brightest %.6f (%.4f %% of R); %s %.6f "
                    "(%.4f %%, %u px), %s %.6f (%.4f %%, %u px); the panels' borders %.6f (%.4f %%) at (%d, %d)\n", tier,
                    p.diffuse, R > 0.0 ? 100.0 * p.diffuse / R : -1.0, panels[0].name, p.spec[0],
                    R > 0.0 ? 100.0 * p.spec[0] / R : -1.0, p.specPx[0], panels[1].name, p.spec[1],
                    R > 0.0 ? 100.0 * p.spec[1] / R : -1.0, p.specPx[1], p.border, R > 0.0 ? 100.0 * p.border / R : -1.0,
                    p.borderAt[0], p.borderAt[1]);
        law("pixel_diffuse", p.diffuse, R);
        law("pixel_spec0", p.spec[0], R);
        law("pixel_spec1", p.spec[1], R);
        law("pixel_border", p.border, R);
        check(p.ok && R > 0.0 && p.diffuse < quantumOf(R),
              "(7) THE PIXEL'S DIFFUSE: no matte pixel inside the sealed room reads one store step of the roof's");
        check(p.ok && R > 0.0 && p.specPx[0] > 100u && p.specPx[1] > 100u && p.spec[0] < quantumOf(R) && p.spec[1] < quantumOf(R),
              "(7) THE PIXEL'S SPECULAR: no pixel of either metal panel inside the sealed room reads one store step of the roof's");
        check(p.ok && R > 0.0 && p.border < quantumOf(R),
              "(7) THE PANELS' BORDERS (their grazing edges and the wall beside them) read under one store step of the roof's");
    };
    // (8) THE TELEPORT WINDOW: the camera jumps inside, and every frame until the view has converged is read
    struct Window { int frames = 0, worstFrame = -1, laterFrame = -1; double worst = 0.0, first = -1.0, later = 0.0, last = 0.0; bool ok = true; };
    const auto teleportIn = [&](Window &w) {
        enginetest::testCameraLookAt(view, inPos, inAt);
        return settle("inside", [&](int f) {
            const PixRead p = readPicture();
            w.ok = w.ok && p.ok;
            ++w.frames;
            if (p.middle > w.worst) { w.worst = p.middle; w.worstFrame = f; }
            if (f == 0) w.first = p.middle;
            else if (p.middle > w.later) { w.later = p.middle; w.laterFrame = f; }
            w.last = p.middle;
        });
    };
    const auto teleportLaw = [&](const Window &w, double R, const char *tier) {
        const double k = R > 0.0 ? 100.0 / R : -1.0;
        std::printf("   (8) %s, the teleport into the box: %d frames read to rest, the picture's middle at its brightest %.6f "
                    "(%.4f %% of R) at frame %d after the jump; the first frame %.4f %%, the brightest later %.4f %% (frame "
                    "%d), the last %.4f %%\n", tier, w.frames, w.worst, k * w.worst, w.worstFrame, k * w.first,
                    k * w.later, w.laterFrame, k * w.last);
        {   // (the teleport's bar is <= one step)
            const std::string n = g_pass + ".teleport";
            enginetest::lawLine(n.c_str(), R > 0.0 ? 100.0 * w.worst / R : -1.0, "%R", "<=",
                                R > 0.0 ? 100.0 * quantumOf(R) / R : 0.0);
        }
        check(w.ok && w.frames > 0 && R > 0.0 && w.worst <= quantumOf(R),
              "(8) THE TELEPORT INTO THE BOX: no frame of the window until rest reads one store step of the roof's");
    };

    // (9) THE CAPTURED CUBE: a uniform white cubemap sky (radiance 1, the SH's sky as a cube), the camera where it stands
    const auto cubeLaw = [&](double R, const char *tier) {
        SkyDesc sky;
        sky.mode = SkyMode::Cubemap;
        std::vector<unsigned char> face(8 * 8 * 4, 255);
        for (int f = 0; f < 6; ++f) sky.faces[f] = scene->createTexture(8, 8, face.data(), true, false);
        const bool set = scene->setSky(sky);
        int f = 0;
        for (; f < 600 && scene->published().environmentPending; ++f) run(1);
        const int rest = settle("the cube");
        const PixRead p = readPicture();
        std::printf("   (9) %s, the captured cube (landed in %d frames, at rest after %d): the matte middle's brightest %.6f "
                    "(%.4f %% of R); %s %.6f (%.4f %%), %s %.6f (%.4f %%); the panels' borders %.6f (%.4f %%)\n", tier, f, rest,
                    p.diffuse, R > 0.0 ? 100.0 * p.diffuse / R : -1.0, panels[0].name, p.spec[0],
                    R > 0.0 ? 100.0 * p.spec[0] / R : -1.0, panels[1].name, p.spec[1], R > 0.0 ? 100.0 * p.spec[1] / R : -1.0,
                    p.border, R > 0.0 ? 100.0 * p.border / R : -1.0);
        law("cube_diffuse", p.diffuse, R);
        law("cube_spec", std::max(p.spec[0], p.spec[1]), R);
        law("cube_border", p.border, R);
        check(set && rest >= 0 && p.ok && R > 0.0 && p.diffuse < quantumOf(R),
              "(9) THE CAPTURED CUBE, THE DIFFUSE: no matte pixel inside the sealed room reads one store step of the roof's");
        check(set && rest >= 0 && p.ok && R > 0.0 && p.spec[0] < quantumOf(R) && p.spec[1] < quantumOf(R),
              "(9) THE CAPTURED CUBE, THE SPECULAR: no pixel of either metal panel inside the sealed room reads one store step of the roof's");
        check(set && rest >= 0 && p.ok && R > 0.0 && p.border < quantumOf(R),
              "(9) THE CAPTURED CUBE, THE PANELS' BORDERS read under one store step of the roof's");
    };

    g_pass = mode == "epic" ? "epic" : "high";
    const char *tier = mode == "epic" ? "Epic" : "High";
    enginetest::testCameraLookAt(view, Vec3(6.0f, 7.0f, 6.0f), Vec3(0.0f, 1.0f, 0.0f));
    e->setArm("cards.force", double(unsigned(roof) * 64u + 63u));   // (no ray reads the roof's top: nothing stands over it)
    GiParams gi;
    gi.mode = GiMode::Vct;
    gi.quality = mode == "epic" ? GiQuality::Epic : GiQuality::High;
    gi.ddgi = GiToggle::Off;
    gi.cards = true;
    gi.bounces = true;
    gi.updateBudget = 0;
    if (!scene->setGlobalIllumination(gi)) { std::printf("FAIL: the GI builds\n"); return 1; }
    e->waitForAsyncShaders();
    enginetest::declareRoutes(view, scene, enginetest::Routes().gather().reflection().cards().photon().paused(), "gi.sealed_sky");
    // a face's 8 x 8 points, 0.15 m in from its edges, as a ray's hit reads them
    struct Inner { Vec3 o, u, v, n; const char *name; };
    struct Read { unsigned points = 0; double least = 1e30, peak = 0.0, direct = 0.0, sum = 0.0; };
    const auto readFace = [&](const Inner &f) {
        Read r;
        for (int a = 0; a < 8; ++a)
            for (int b = 0; b < 8; ++b) {
                const float ua = (a + 0.5f) / 8.0f, vb = (b + 0.5f) / 8.0f;
                CardSample cs;
                if (!scene->readCardAt(Vec3(f.o.x + f.u.x * ua + f.v.x * vb, f.o.y + f.u.y * ua + f.v.y * vb, f.o.z + f.u.z * ua + f.v.z * vb), f.n, cs) ||
                    !cs.ok || !(cs.bounceVisits > 0.0f)) continue;
                ++r.points;
                for (int c = 0; c < 3; ++c) {
                    r.least = std::min(r.least, double(cs.bounce[c]));
                    r.peak = std::max(r.peak, double(cs.bounce[c]));
                    r.direct = std::max(r.direct, double(cs.radiance[c]));
                }
                r.sum += cs.bounce[1];
            }
        return r;
    };
    // (1) THE CONTROL
    const int restOut = settle("above the box");
    const Read top = readFace({ Vec3(-1.85f, 3.4f, -1.85f), Vec3(3.7f, 0, 0), Vec3(0, 0, 3.7f), Vec3(0, 1, 0), "the roof" });
    const double R = top.points ? double(kAlbedo) * top.sum / top.points : 0.0;
    std::printf("   (1) the roof's top: %u of 64 points visited, their bounce %.6f to %.6f: R %.6f\n", top.points, top.least, top.peak, R);
    check(restOut >= 0 && top.points == 64u && std::fabs(top.least - 1.0) <= 1.0 / 1024.0 && std::fabs(top.peak - 1.0) <= 1.0 / 1024.0,
          "(1) THE CONTROL - THE SKY IS ON: the light the roof's cards hold is the sky's, 1 within a store step");
    // (8) THE TELEPORT, then the room where it has converged
    Window win;
    const int restIn = teleportIn(win);
    const Inner faces[6] = {
        { Vec3(-1.85f, 0.0f, -1.85f), Vec3(3.7f, 0, 0), Vec3(0, 0, 3.7f), Vec3(0, 1, 0), "the floor" },
        { Vec3(-1.85f, 3.0f, -1.85f), Vec3(3.7f, 0, 0), Vec3(0, 0, 3.7f), Vec3(0, -1, 0), "the ceiling" },
        { Vec3(-2.0f, 0.15f, -1.85f), Vec3(0, 2.7f, 0), Vec3(0, 0, 3.7f), Vec3(1, 0, 0), "the -x wall" },
        { Vec3(2.0f, 0.15f, -1.85f), Vec3(0, 2.7f, 0), Vec3(0, 0, 3.7f), Vec3(-1, 0, 0), "the +x wall" },
        { Vec3(-1.85f, 0.15f, -2.0f), Vec3(3.7f, 0, 0), Vec3(0, 2.7f, 0), Vec3(0, 0, 1), "the -z wall" },
        { Vec3(-1.85f, 0.15f, 2.0f), Vec3(3.7f, 0, 0), Vec3(0, 2.7f, 0), Vec3(0, 0, -1), "the +z wall" } };
    double worst = 0.0;
    unsigned points = 0u;
    for (const Inner &f : faces) {
        const Read r = readFace(f);
        std::printf("   (2) %-11s %u of 64 points visited: the largest bounce %.8f, direct light %.8f\n", f.name, r.points, r.peak, r.direct);
        points += r.points;
        worst = std::max(worst, std::max(r.peak, r.direct));
    }
    enginetest::lawLine((g_pass + ".cards").c_str(), worst, "radiance", "<=", 0.0);
    check(restIn >= 0 && points == 384u && worst == 0.0, "(2) THE CARDS: every point of the sealed room's six faces was visited and holds no light");
    pixelLaw(R, tier);
    teleportLaw(win, R, tier);
    if (mode == "epic") cubeLaw(R, tier);
    std::printf("\n%s (%d failures, %d frames)\n", g_fail ? "FAIL" : "PASS", g_fail, frames);
    return g_fail ? 1 : 0;
}
