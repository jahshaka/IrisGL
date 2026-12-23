// engine.camera_record - ONE RECORD GIVES EVERY EYE (ONE-CAMERA-1; CameraRecord.h, OgreCameraRecord.cpp). The builder writes
// each view's record and its Ogre camera from the same values once a frame; here the camera is read back and the picture is
// measured against the record's closed form.
//  (1) THE CAMERA IS THE RECORD's IMAGE: aspect, lens, extents, clip planes and pose read back in the record's bits, on three
//      views of one scene (wide, square, wide: a view after another shape in both orders), at render scale 1 and 0.67. The
//      projection matrix is compared with eyeProjection's: both take the same tangents through at most 8 correctly rounded
//      operations, so an element is off by at most 8 x 2^-24 of the element (the off-axis ones: of 1, (|l| + |r|) / w).
//  (2) A RESIZE's FIRST FRAME IS SQUARE: 4:3 resized to 1:1 shows a world square on the same number of columns and rows. Its
//      edges lie on pixel boundaries, half a pixel from any centre, so the counts are exact.
//  (3) A STEREO PAIR WITH NO HEADSET: a view handed a located pair of asymmetric eyes (setLocatedEyes) draws two layers, and
//      each shows a world edge at the pixel ITS eye's tangents give - (5)'s bar, in both layers of one frame.
//  (4) A CAMERA THAT RIDES A NODE: the record's pose is the camera's at pass time, bit for bit, the node moved every frame.
//  (5) THE FIXED EYE (the headset's mono control, OgreVrSession.cpp eyeScreenshot): an asymmetric eye's picture has a world
//      edge at the pixel its tangents give. The edges are placed 0.25 pixel off a pixel centre: far above the arithmetic's
//      rounding (2^-18 pixel) and the rasteriser's 2^-8, so the index is exact.
#include "EnginePrivate.h"

#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Pictures.h"
#include "../support/enginetesthelpers.h"

#include <OgreCamera.h>

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace jahshaka::engine;
using namespace jahshaka::engine::detail;

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("ok:   "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    else { std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); ++failures; } std::fflush(stdout); } while (0)

namespace {

bool same(float a, float b) { return a == b; }
OgreView *viewOf(View *v) { return static_cast<OgreView *>(v); }

/// (1)'s comparison; false names the first difference.
bool readsBack(View *v, const char *what)
{
    const CameraRecord &r = viewOf(v)->cameraRecord();
    const Ogre::Camera *c = viewOf(v)->camera();
    const CameraEye &e = r.eye[0];
    Ogre::Real l = 0, rr = 0, t = 0, b = 0;
    c->getFrustumExtents(l, rr, t, b, r.orthographic ? Ogre::FET_PROJ_PLANE_POS : Ogre::FET_TAN_HALF_ANGLES);
    const bool shape = same(c->getAspectRatio(), r.aspect) && !c->getAutoAspectRatio() &&
                       same(c->getFOVy().valueRadians() / float(r.height), e.pixelAngle) &&
                       same(c->getNearClipDistance(), r.nearClip) && same(c->getFarClipDistance(), r.farClip);
    const bool extents = same(l, e.left) && same(rr, e.right) && same(t, e.top) && same(b, e.bottom);
    const Ogre::Vector3 p = c->getDerivedPosition();
    const Ogre::Quaternion q = c->getDerivedOrientation();
    const bool pose = same(p.x, r.head.position.x) && same(p.y, r.head.position.y) && same(p.z, r.head.position.z) &&
                      same(q.x, r.head.orientation.x) && same(q.y, r.head.orientation.y) &&
                      same(q.z, r.head.orientation.z) && same(q.w, r.head.orientation.w);
    bool projection = true;
    if (!r.orthographic) {
        float m[4][4];
        eyeProjection(e, r.nearClip, r.farClip, m);
        const Ogre::Matrix4 &got = c->getProjectionMatrix();
        constexpr float kOps = 8.0f / 16777216.0f;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                projection = projection && std::fabs(got[i][j] - m[i][j]) <=
                                               kOps * (j == 2 && i < 2 ? 1.0f : std::fabs(m[i][j]));
    }
    std::printf("    %s: %ux%u aspect %.9g / %.9g, extents (%.9g %.9g %.9g %.9g) / (%.9g %.9g %.9g %.9g)\n", what, r.width,
                r.height, double(r.aspect), double(c->getAspectRatio()), double(e.left), double(e.right), double(e.top),
                double(e.bottom), double(l), double(rr), double(t), double(b));
    if (!shape) std::printf("    %s: aspect, lens or clip planes differ\n", what);
    if (!extents) std::printf("    %s: extents differ\n", what);
    if (!pose) std::printf("    %s: pose differs\n", what);
    if (!projection) std::printf("    %s: projection differs\n", what);
    return shape && extents && pose && projection;
}

bool lit(const Image &img, unsigned x, unsigned y) { return img.rgba[(size_t(y) * img.width + x) * 4u] > 127u; }
/// The lit pixels of a row over columns [x0, x1), or of a column over the whole height.
unsigned litInRow(const Image &img, unsigned y, unsigned x0, unsigned x1)
{
    unsigned n = 0;
    for (unsigned x = x0; x < x1; ++x) n += lit(img, x, y) ? 1u : 0u;
    return n;
}
unsigned litInColumn(const Image &img, unsigned x)
{
    unsigned n = 0;
    for (unsigned y = 0; y < img.height; ++y) n += lit(img, x, y) ? 1u : 0u;
    return n;
}

/// A thin white unlit slab: front face in the plane z = 0, over [x0, x1] x [y0, y1].
bool addSlab(Scene *s, float x0, float x1, float y0, float y1)
{
    constexpr float kThick = 0.0625f;
    const NodeId n = s->createNode();
    const MeshId mesh = s->createMesh(enginetest::unitCubeMesh());
    const MaterialId mat = s->createUnlitMaterial(Colour(1.0f, 1.0f, 1.0f, 1.0f), true);
    if (!n || !mesh || !mat || !s->attachMesh(n, mesh, mat)) return false;
    s->setNodeTransform(n, Vec3((x0 + x1) * 0.5f, (y0 + y1) * 0.5f, -kThick * 0.5f), Quat(),
                        Vec3(x1 - x0, y1 - y0, kThick));
    return true;
}

const Colour kBlack(0.0f, 0.0f, 0.0f, 1.0f);

/// THE EYES OF (5): 64 x 64, 2 units of tangent across (32 pixels a unit), 2 m in front of the slab: 16 pixels a metre.
constexpr unsigned kEyeSide = 64;
constexpr float kEdgeX = 0.296875f, kEdgeY = 0.234375f;   // the slab's right and top edges
CameraEye eyeAt(int i)
{
    CameraEye e;
    e.pose.position = Vec3(i ? 0.5f : -0.5f, 0.0f, 2.0f);
    e.left = i ? -0.75f : -1.25f;
    e.right = i ? 1.25f : 0.75f;
    e.top = 0.875f;
    e.bottom = -1.125f;
    return e;
}
/// The slab's edges in an eye's picture, in pixels, by the record's tangents.
void edgesIn(const CameraEye &e, float &u, float &v)
{
    u = ((kEdgeX - e.pose.position.x) / e.pose.position.z - e.left) / (e.right - e.left) * float(kEyeSide);
    v = (e.top - (kEdgeY - e.pose.position.y) / e.pose.position.z) / (e.top - e.bottom) * float(kEyeSide);
}
/// One eye's picture at columns [x0, x0 + 64): lit left of u and below v, each edge at its exact pixel.
bool showsTheEdges(const Image &img, unsigned x0, const CameraEye &e, const char *what)
{
    float u = 0.0f, v = 0.0f;
    edgesIn(e, u, v);
    const unsigned columns = litInRow(img, kEyeSide - 1u, x0, x0 + kEyeSide), rows = litInColumn(img, x0);
    const unsigned wantColumns = unsigned(std::floor(u + 0.5f)), wantRows = kEyeSide - unsigned(std::floor(v + 0.5f));
    std::printf("    %s: the edge at column %.2f, row %.2f; lit %u columns (%u), %u rows (%u)\n", what, double(u), double(v),
                columns, wantColumns, rows, wantRows);
    return columns == wantColumns && rows == wantRows && lit(img, x0 + wantColumns - 1u, kEyeSide - 1u) &&
           !lit(img, x0 + wantColumns, kEyeSide - 1u);
}

}   // namespace

int main()
{
    std::printf("== engine.camera_record: one record gives every eye\n");
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-engine-camera-record-ogre.log"), err);
    CHECK(engine != nullptr, "engine created (%s)", err.c_str());
    if (!engine) return 1;
    Engine *e = engine.get();

    // ---- (1) three views of one scene, then the same at render scale 0.67
    Scene *scene = e->createScene("record");
    View *views[3] = { e->createOffscreenView("wide", 96, 64, kBlack, OffscreenContract::StillPicture),
                       e->createOffscreenView("square", 64, 64, kBlack, OffscreenContract::StillPicture),
                       e->createOffscreenView("wide2", 96, 64, kBlack, OffscreenContract::StillPicture) };
    if (!scene || !views[0] || !views[1] || !views[2]) { std::printf("FAIL: setup (%s)\n", e->lastError().c_str()); return 1; }
    CHECK(addSlab(scene, -0.5f, 0.5f, -0.5f, 0.5f), "a unit square in the plane z = 0");
    CameraDesc desc = enginetest::testCameraDescLookAt(Vec3(1.2f, 0.7f, 2.9f), Vec3(0.1f, 0.0f, 0.0f));
    desc.fovDegrees = 53.0f;
    desc.framingAspect = 1.2f;   // the wide views are held, the square one is not
    desc.lensShiftX = 0.11f;
    desc.lensShiftY = -0.07f;
    for (View *v : views) { v->setScene(scene); v->setCamera(desc); }
    enginetest::frames(e, 1);
    const char *names[3] = { "wide", "square", "wide again" };
    for (int i = 0; i < 3; ++i) CHECK(readsBack(views[i], names[i]), "(1) %s: the camera reads back the record", names[i]);
    for (View *v : views) {
        PostFxDesc fx;
        fx.allowOffscreen = true;
        fx.hdr = true;
        fx.renderScale = 0.67f;
        v->setPostFx(fx);
    }
    enginetest::frames(e, 1);
    CHECK(viewOf(views[0])->cameraRecord().width == 65u && viewOf(views[0])->cameraRecord().height == 43u,
          "(1) CONTROL: at render scale 0.67 the record's size is the internal one");
    for (int i = 0; i < 3; ++i)
        CHECK(readsBack(views[i], names[i]), "(1) %s at scale 0.67: the camera reads back the record", names[i]);
    CameraDesc flat = desc;
    flat.orthographic = true;
    flat.orthoSize = 1.7f;
    views[0]->setCamera(flat);
    enginetest::frames(e, 1);
    CHECK(readsBack(views[0], "orthographic"), "(1) orthographic: the camera reads back the record");
    for (View *v : views) { v->setScene(nullptr); e->destroyView(v); }

    // ---- (2) the resize, handed over in the frame's record as the app does
    View *view = e->createOffscreenView("resized", 96, 72, kBlack, OffscreenContract::StillPicture);
    view->setScene(scene);
    CameraDesc front;
    front.position = Vec3(0.0f, 0.0f, 2.0f);
    front.fovDegrees = 90.0f;
    view->setCamera(front);
    enginetest::frames(e, 2);
    FrameInput in;
    FrameInputView part;
    part.view = view;
    part.size = std::make_pair(72u, 72u);
    in.views.push_back(part);
    e->submitFrame(in);
    enginetest::frames(e, 1);
    Image img;
    const bool read = view->readPixels(img) && img.width == 72u && img.height == 72u;
    const unsigned columns = read ? litInRow(img, 36, 0, 72) : 0u, rows = read ? litInColumn(img, 36) : 0u;
    CHECK(read && columns == 18u && rows == 18u, "(2) the resize's first frame draws the square on %u columns and %u rows (18)",
          columns, rows);
    CHECK(readsBack(view, "resized"), "(2) the camera reads back the record");

    // ---- (4) the camera on a node
    const NodeId rig = scene->createNode(), seat = scene->createNode(rig);
    CHECK(rig && seat && view->setCameraNode(seat), "a camera on a node");
    bool ridden = true;
    for (int f = 0; f < 3; ++f) {
        const float a = 0.37f + 0.21f * float(f);
        scene->setNodeTransform(rig, Vec3(0.3f * float(f), 0.1f, 2.0f), Quat(0.0f, std::sin(a), 0.0f, std::cos(a)), Vec3(1, 1, 1));
        scene->setNodeTransform(seat, Vec3(0.17f, 0.23f, 0.41f), Quat(std::sin(a * 0.3f), 0.0f, 0.0f, std::cos(a * 0.3f)),
                                Vec3(1, 1, 1));
        enginetest::frames(e, 1);
        ridden = readsBack(view, "ridden") && ridden;
    }
    CHECK(ridden && viewOf(view)->cameraRecord().head.position.x != 0.0f,
          "(4) a node-ridden view's record holds the camera's pose at pass time");
    view->setScene(nullptr);
    e->destroyView(view);

    // ---- (5) the fixed eye
    Scene *plane = e->createScene("edges");
    CHECK(plane && addSlab(plane, -8.0f, kEdgeX, -8.0f, kEdgeY), "a slab with two edges");
    View *control = e->createOffscreenView("eye", kEyeSide, kEyeSide, kBlack, OffscreenContract::StillPicture);
    control->setScene(plane);
    for (int i = 0; i < 2; ++i) {
        viewOf(control)->setFixedEye(eyeAt(i));
        enginetest::frames(e, 1);
        CHECK(control->readPixels(img) && showsTheEdges(img, 0, eyeAt(i), i ? "the right eye" : "the left eye"),
              "(5) the fixed eye's picture has the edges where its tangents put them");
        CHECK(same(viewOf(control)->camera()->getDerivedPosition().x, eyeAt(i).pose.position.x), "(5) the camera is at the eye");
    }
    control->setScene(nullptr);
    e->destroyView(control);

    // ---- (3) the pair: the same two eyes, in one frame, with no session
    OgreView *pair = static_cast<OgreEngine *>(e)->createStereoPairView("pair", kEyeSide, kEyeSide, kBlack);
    CHECK(pair != nullptr, "a stereo pair view (%s)", e->lastError().c_str());
    if (!pair) return 1;
    pair->setStereo(true);
    pair->setScene(plane);
    LocatedEyes located;
    located.head.position = Vec3(0.0f, 0.0f, 2.0f);
    for (int i = 0; i < 2; ++i) {
        located.eye[i] = eyeAt(i);
        located.inHead[i].position = Vec3(i ? 0.5f : -0.5f, 0.0f, 0.0f);
    }
    located.poseSerial = 7;
    pair->setLocatedEyes(located);
    enginetest::frames(e, 1);
    CHECK(pair->readPixels(img) && img.width == 2u * kEyeSide && img.height == kEyeSide, "(3) one frame of two layers");
    for (int i = 0; i < 2; ++i)
        CHECK(showsTheEdges(img, unsigned(i) * kEyeSide, eyeAt(i), i ? "the right layer" : "the left layer"),
              "(3) the layer has the edges where its own eye's tangents put them");
    const CameraRecord &two = pair->cameraRecord();
    CHECK(two.eyes == 2u && two.width == kEyeSide && two.poseSerial == 7u && same(two.eye[1].left, eyeAt(1).left),
          "(3) the record holds the pair, at one eye's size");
    pair->setScene(nullptr);
    e->destroyView(pair);
    e->destroyScene(plane);
    e->destroyScene(scene);
    std::printf("engine.camera_record: %s (%d)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
