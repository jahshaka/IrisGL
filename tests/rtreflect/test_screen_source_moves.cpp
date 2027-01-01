// test_screen_source_moves.cpp - THE SCREEN's ANSWER STANDS WHERE THE RAY's DOES WHEN THE HIT MOVES (the arm photon.module; the lead repo's
// SPECS/PHOTON_REWRITE_SPEC.md section 3, R18). The reflection's ray finds a moving hit where it is; the eye's last picture holds it where it was.
// A striped sheet, lit by a lamp, slides along its stripes' normal over a mirror floor, its lit face toward the eyes, both eyes, the same walk twice: as shipped, and with the
// screen's answer off (reflect.screenOff). The two pictures A and B of a frame are one picture when the hit's last place is right; a wrong
// one moves the screen's part by a frame's slide. So to first order A - B = d dB/dx, and d by least squares over the mirror's pixels,
//     d = - sum( ( A - B ) dB/dx ) / sum( ( dB/dx )^2 ),
// is the shift the screen's answer has, in pixels, in its vouch's share. THE BAR: 1/8 px, the mirror's edge's own (rtreflect.mirror_edge_subpixel).
//   mover (rtreflect.screen_source_moves.mover): the node moves. RED ONCE: reflect.motion 0, the last place taken for this one.
//   posed (rtreflect.screen_source_moves.posed): the node stands, the one bone of its skin moves. RED ONCE: the same arm.
// THE CONTROL: the stripes are there (B's slope is over 0.02 a pixel in the root mean square), and the screen answers: A and B are not one picture bit for bit.
// Counted in frames.
#include "../gi/photon_stage.h"
#include "jahshaka/engine/Camera.h"
#include "jahshaka/engine/PostFx.h"
#include "jahshaka/engine/Skeleton.h"

namespace {
constexpr unsigned kSide = 192u;
constexpr int kWalk = 12;
constexpr float kStep = 0.05f;
const Vec3 kEye(0.0f, 1.2f, 3.0f);
constexpr float kHalfEyes = 0.0315f;
const Vec3 kAt(0.0f, 0.7f, -2.5f), kSize(2.4f, 0.8f, 0.1f);

struct Fixture {
    Stage g;
    NodeId sheet = 0;
    bool posed = false;
};
void place(Fixture &f, float x)
{
    if (f.posed) {
        BonePose pose;
        pose.position = Vec3(x, 0.0f, 0.0f);
        f.g.s->setBonePoses(f.sheet, &pose, 1u);
    } else
        f.g.s->setNodeTransform(f.sheet, Vec3(x, kAt.y, kAt.z), Quat(), kSize);
}
bool make(Engine *e, Fixture &f)
{
    Stage &g = f.g;
    g.view = e->createStereoView("moves", kSide, kSide, Colour(0, 0, 0), OffscreenContract::StillPicture);
    g.s = e->createScene("moves");
    if (!g.view || !g.s || !enginetest::requireRays(e, "the reflection's rays")) return false;
    g.view->setScene(g.s);
    PostFxDesc fx;
    fx.allowOffscreen = true;
    fx.hdrReadback = true;
    fx.ssr = 2;
    g.view->setPostFx(fx);
    g.s->setPhotonView(PhotonView::Reflections);
    box(g.s, Vec3(0, 1.0f, -6.0f), Vec3(8.0f, 2.0f, 0.4f), 0.5f, true);
    {   // the mirror: the floor
        const NodeId node = box(g.s, Vec3(0, -0.2f, 0), Vec3(12.0f, 0.4f, 12.0f), 0.0f, true);
        PbrParams p;
        p.albedo = Colour(1.0f, 1.0f, 1.0f);
        p.metalness = 1.0f;
        p.roughness = 0.02f;
        g.s->attachMesh(node, g.s->createMesh(enginetest::unitCubeMesh()), g.s->createPbrMaterial(p));
    }
    // the sheet: matte stripes across x under a lamp, so nearly all it sends leaves alike toward every side, and the screen answers
    std::vector<unsigned char> stripes(256u * 4u * 4u);
    for (unsigned y = 0; y < 4u; ++y)
        for (unsigned x = 0; x < 256u; ++x) {
            const double wave = 0.5 + 0.5 * std::sin(2.0 * kPi * 8.0 * (x + 0.5) / 256.0);
            for (unsigned k = 0; k < 4u; ++k) stripes[(y * 256u + x) * 4u + k] = k == 3u ? 255 : static_cast<unsigned char>(20.0 + 235.0 * wave);
        }
    PbrParams p;
    p.albedo = Colour(1.0f, 1.0f, 1.0f);
    p.roughness = 1.0f;
    const MaterialId m = g.s->createPbrMaterial(p);
    g.s->setPbrTexture(m, PbrTextureSlot::Albedo, g.s->createTexture(256u, 4u, stripes.data(), false, false));
    MeshData d = enginetest::unitCubeMesh();
    for (int face = 0; face < 6; ++face) d.uvs.insert(d.uvs.end(), { 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f });
    f.sheet = g.s->createNode();
    g.s->setNodeMovable(f.sheet, true);
    if (f.posed) {
        const size_t n = d.positions.size() / 3u;
        for (size_t i = 0; i < n; ++i) {   // (the skin holds the sheet's own size, the node none)
            d.positions[3u * i] *= kSize.x;
            d.positions[3u * i + 1u] *= kSize.y;
            d.positions[3u * i + 2u] *= kSize.z;
        }
        d.blendIndices.assign(n * 4u, 0);
        d.blendWeights.assign(n * 4u, 0.0f);
        for (size_t i = 0; i < n; ++i) d.blendWeights[4u * i] = 1.0f;
        SkeletonDesc rig;
        rig.id = "screen-source-moves";
        BoneDesc root;
        root.name = "root";
        rig.bones.push_back(root);
        if (!g.s->attachSkinnedMesh(f.sheet, g.s->createMesh(d), m, rig)) { std::printf("  the skin: %s\n", e->lastError().c_str()); return false; }
        g.s->setNodeTransform(f.sheet, kAt, Quat(), Vec3(1, 1, 1));
    } else
        g.s->attachMesh(f.sheet, g.s->createMesh(d), m);
    LightDesc l;
    l.intensity = 12.0f;
    l.range = 30.0f;
    l.castShadows = false;
    const NodeId lamp = g.s->createNode();
    g.s->setNodeTransform(lamp, Vec3(0.0f, 2.0f, 0.5f), Quat(), Vec3(1, 1, 1));
    if (!g.s->setLight(lamp, l)) return false;
    place(f, 0.0f);
    EyePair eyes;   // (the face the mirror shows is a face the eye sees)
    eyes.headPosition = kEye;
    for (int i = 0; i < 2; ++i) {
        eyes.eye[i].position = Vec3(i ? kHalfEyes : -kHalfEyes, 0.0f, 0.0f);
        eyes.eye[i].left = eyes.eye[i].bottom = -0.5f;
        eyes.eye[i].right = eyes.eye[i].top = 0.5f;
    }
    g.view->setEyePair(eyes);
    return light(e, g);
}
/// The walk's last picture: from rest at 0, kWalk frames of kStep.
bool walk(Engine *e, Fixture &f, bool screen, ImageF &out)
{
    e->setArm("reflect.screenOff", screen ? 0.0 : 1.0);
    place(f, 0.0f);
    run(e, 30);
    for (int i = 1; i <= kWalk; ++i) {
        place(f, kStep * float(i));
        run(e, 1);
    }
    return f.g.view->readPixelsHdr(out) && out.width == 2u * kSide;
}
void moves(Engine *e, bool posed)
{
    Fixture f;
    f.posed = posed;
    if (!make(e, f)) { check(false, "the view, the scene, the rays"); return; }
    enginetest::declareRoutes(f.g.view, f.g.s, enginetest::Routes().gather().cards().store().reflection().photon(), posed ? "a posed sheet" : "a moving sheet");
    run(e, 60);
    ImageF a, b;
    if (!walk(e, f, true, a) || !walk(e, f, false, b)) { check(false, "the pictures"); return; }
    e->setArm("reflect.screenOff", 0.0);
    const auto at = [](const ImageF &i, unsigned x, unsigned y) { return double(i.rgba[(size_t(y) * i.width + x) * 4u + 1u]); };
    for (unsigned eye = 0; eye < 2u; ++eye) {
        double cross = 0.0, square = 0.0, apart = 0.0;
        size_t n = 0;
        // THE SHEET's IMAGE alone, 3 px inside its border: its lit face at the walk's end, mirrored in the floor's top (y 0). (The eye's
        // half angle has tangent 1 / 2, so a metre at distance z is kSide / z pixels.)
        const double px = kSide / double(kEye.z - (kAt.z + 0.5f * kSize.z)), eyeX = eye ? kHalfEyes : -kHalfEyes;
        const double mid = 0.5 * kSide + (double(kStep) * kWalk - eyeX) * px, half = 0.5 * kSize.x * px - 3.0;
        const double top = 0.5 * kSide + (kEye.y + kAt.y - 0.5 * kSize.y) * px + 3.0, bottom = 0.5 * kSide + (kEye.y + kAt.y + 0.5 * kSize.y) * px - 3.0;
        for (unsigned y = unsigned(top) + 1u; y < unsigned(bottom); ++y)
            for (unsigned x = eye * kSide + unsigned(mid - half) + 1u; x < eye * kSide + unsigned(mid + half); ++x) {
                const double here = at(b, x, y), slope = 0.5 * (at(b, x + 1u, y) - at(b, x - 1u, y));
                const double off = at(a, x, y) - here;
                cross += off * slope;
                square += slope * slope;
                apart += std::fabs(off);
                ++n;
            }
        const double d = square > 0.0 ? -cross / square : 1e30;
        std::printf("LAW screen_source_moves.%s.%s %+.4f px, within 0.125 (%zu pixels, A - B %.5f in the mean)\n", posed ? "posed" : "mover", eye ? "right" : "left", d, n,
                    n ? apart / double(n) : 0.0);
        check(n > 500u && square > 4e-4 * double(n) && apart > 0.0, "THE CONTROL: the mirror shows the sheet, and the screen answers for some of it");
        check(std::fabs(d) <= 0.125, eye ? "the right eye's reflection stands where the ray's does" : "the left eye's reflection stands where the ray's does");
    }
    close(e, f.g);
}
}   // namespace

int main(int argc, char **argv)
{
    const std::string row = argc > 1 ? argv[1] : "";
    if (row != "mover" && row != "posed") { std::printf("FAIL: test_screen_source_moves mover | posed [an arm at 0]\n"); return 2; }
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-screen-source-moves-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    if (argc > 2) check(e->setArm(argv[2], 0.0), argv[2]);   // (the red once)
    run(e, 1);   // (an arm is taken at the next frame's top, and a scene reads this one when its light is built)
    moves(e, row == "posed");
    std::printf("\nrtreflect.screen_source_moves.%s: %s (%d failures, %d frames)\n", row.c_str(), failures ? "FAILED" : "PASSED", failures, frames);
    return failures ? 1 : 0;
}
