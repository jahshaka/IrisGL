// engine.camera_record_law - THE CAMERA RECORD IS A PURE FUNCTION OF (desc, sizes, eyes) (ONE-CAMERA-1; CameraRecord.h).
// No device, no Ogre library. Every comparison is of BITS: the law is exact, it has no error to allow for.
//  (a) fill: the aspect is w / h of the INTERNAL target;
//  (b) a letterbox: the authored aspect, and the inner rectangle of the DISPLAY target;
//  (c) the framing hold is verticalFovForFramingAspect at the DISPLAY aspect;
//  (d) the lens shift moves the tangents by shift x 2 x the half-extent, and is exactly 0 when nothing is shifted;
//  (e) orthographic: the half-extents are orthoSize x the record's aspect, and orthoSize;
//  (f) NO HISTORY: a record built at size A and then at B is the one built at B alone;
//  (g) located eyes and a fixed eye pass through;
//  (i) the public pair (EyePair): the head and the eyes in it pass through, and each world eye is head x inHead - a head
//      turned 120 degrees about (1, 1, 1), its quaternion's four parts 0.5: the turn takes (x, y, z) to (z, x, y), no rounding;
//  (h) THE CULL LAW: every corner of both eyes' frusta, at near and at far, lies inside the pair's one cull frustum, on an
//      asymmetric pair whose RIGHT side is the narrower. Its numbers are dyadic, so the comparison has no rounding.
#include "CameraRecord.h"

#include <cstdio>
#include <cstring>

using namespace jahshaka::engine;
using namespace jahshaka::engine::detail;

static int gFail = 0;
static void check(bool ok, const char *what)
{
    std::printf("%s: %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) ++gFail;
}
static bool same(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }
static bool same(const CameraPose &a, const CameraPose &b)
{
    return same(a.position.x, b.position.x) && same(a.position.y, b.position.y) && same(a.position.z, b.position.z) &&
           same(a.orientation.x, b.orientation.x) && same(a.orientation.y, b.orientation.y) &&
           same(a.orientation.z, b.orientation.z) && same(a.orientation.w, b.orientation.w);
}
static bool sameFrustum(const CameraEye &a, const CameraEye &b)
{
    return same(a.left, b.left) && same(a.right, b.right) && same(a.top, b.top) && same(a.bottom, b.bottom);
}
static bool same(const CameraRecord &a, const CameraRecord &b)
{
    bool ok = a.eyes == b.eyes && same(a.head, b.head) && same(a.nearClip, b.nearClip) && same(a.farClip, b.farClip) &&
              a.orthographic == b.orthographic && same(a.aspect, b.aspect) && a.width == b.width && a.height == b.height &&
              a.poseSerial == b.poseSerial;
    for (int i = 0; i < 4; ++i) ok = ok && same(a.letterbox[i], b.letterbox[i]);
    for (int i = 0; i < 2; ++i)
        ok = ok && same(a.eye[i].pose, b.eye[i].pose) && sameFrustum(a.eye[i], b.eye[i]) &&
             same(a.eye[i].pixelAngle, b.eye[i].pixelAngle);
    return ok;
}

/// A builder that keeps its inputs from frame to frame, as a view does.
struct Holder {
    CameraInputs in;
    CameraRecord at(unsigned dw, unsigned dh, unsigned w, unsigned h)
    {
        in.displayWidth = dw; in.displayHeight = dh; in.width = w; in.height = h;
        return makeCameraRecord(in);
    }
};

// `span`, gi.glass_footprint_eye: THE ANGLE A PIXEL OF EACH EYE SPANS (pixelSpan: the finest footprint of a ray sent from glass), by each eye's
// own frustum. Two eyes of different heights read their own; one eye keeps the value the glass read before (2 tan( v / 2 ) over the rows), in its bits.
int span()
{
    volatile float lens[4] = { 45.0f, 60.0f, 90.0f, 37.5f };
    for (float fov : lens)
        for (unsigned rows : { 469u, 720u, 1080u }) {
            CameraInputs in;
            in.desc.fovDegrees = fov;
            in.width = in.displayWidth = rows * 2u;
            in.height = in.displayHeight = rows;
            const float before = 2.0f * std::tan(0.5f * cameraRadians(cameraFovDegrees(in.desc, displayAspectOf(in)))) / float(rows);
            const float now = pixelSpan(makeCameraRecord(in), 0u);
            if (!same(now, before)) std::printf("    %g degrees over %u rows: %.9g, before %.9g\n", double(fov), rows, double(now), double(before));
            check(same(now, before), "one eye's span is the one it had, bit for bit");
        }
    LocatedEyes pair;
    pair.eye[0].top = 1.0f;   pair.eye[0].bottom = -1.25f;
    pair.eye[1].top = 0.75f;  pair.eye[1].bottom = -0.75f;
    CameraInputs in;
    in.width = in.displayWidth = in.height = in.displayHeight = 512u;
    in.located = &pair;
    const CameraRecord r = makeCameraRecord(in);
    check(same(pixelSpan(r, 0u), 2.25f / 512.0f) && same(pixelSpan(r, 1u), 1.5f / 512.0f), "each eye of a pair spans its own tangents over its rows");
    std::printf("gi.glass_footprint_eye: %s (%d)\n", gFail ? "FAILED" : "PASSED", gFail);
    return gFail ? 1 : 0;
}

int main(int argc, char **)
{
    if (argc > 1) return span();
    // the display 1001 x 700 at a render scale of 0.67: 671 x 469 - two DIFFERENT aspects, which is what (a) to (e) tell apart
    // (angles are read at run time: the library's tangent stands on both sides of a comparison, never the compiler's folded one)
    volatile float runtimeLens = 60.0f, runtimeWide = 90.0f;
    CameraDesc desc;
    desc.position = Vec3(1.0f, 2.0f, 3.0f);
    desc.fovDegrees = runtimeLens;
    desc.nearClip = 0.1f;
    desc.farClip = 250.0f;
    Holder h;
    h.in.desc = desc;
    const float display = 1001.0f / 700.0f, internal = 671.0f / 469.0f;
    check(!same(display, internal), "CONTROL: the two sizes' aspects differ in their bits");

    const CameraRecord fill = h.at(1001, 700, 671, 469);
    check(same(fill.aspect, internal), "(a) the aspect is the internal target's w / h");
    check(fill.eyes == 1 && fill.width == 671 && fill.height == 469 && same(fill.head, fill.eye[0].pose),
          "(a) one eye at the head, the internal size");
    const float t60 = std::tan(cameraRadians(desc.fovDegrees) * 0.5f);
    check(same(fill.eye[0].pixelAngle, cameraRadians(desc.fovDegrees) / 469.0f), "(a) a pixel's angle is the lens over the rows");

    CameraInputs box = h.in;
    box.desc.constrainAspect = true;
    box.desc.aspect = 2.39f;
    box.letterbox = true;
    const CameraRecord shot = makeCameraRecord(box);
    float inner[4];
    chain::letterboxRect(2.39f, display, inner);
    check(same(shot.aspect, 2.39f), "(b) a letterbox keeps the authored aspect");
    check(same(shot.letterbox[0], inner[0]) && same(shot.letterbox[1], inner[1]) && same(shot.letterbox[2], inner[2]) &&
              same(shot.letterbox[3], inner[3]) && inner[3] < 1.0f, "(b) the inner rectangle is the display target's");
    check(fill.letterbox[0] == 0.0f && fill.letterbox[1] == 0.0f && fill.letterbox[2] == 1.0f && fill.letterbox[3] == 1.0f,
          "(b) without one it is the whole target");

    CameraInputs wide = h.in;
    wide.desc.framingAspect = 1.2f;   // both sizes are wider than the hold
    const CameraRecord held = makeCameraRecord(wide);
    const float heldFov = verticalFovForFramingAspect(desc.fovDegrees, display, 1.2f);
    check(heldFov < 60.0f && same(held.eye[0].pixelAngle, cameraRadians(heldFov) / 469.0f),
          "(c) the framing hold is taken at the display aspect");
    check(!same(heldFov, verticalFovForFramingAspect(desc.fovDegrees, internal, 1.2f)), "(c) CONTROL: the internal aspect holds another angle");

    // (d) near 1, so a tangent and an extent at the near plane are one number and the identity is exact
    CameraInputs shift = h.in;
    shift.desc.nearClip = 1.0f;
    shift.desc.fovDegrees = runtimeWide;
    shift.displayWidth = shift.width = 128;
    shift.displayHeight = shift.height = 64;
    const CameraEye centred = makeCameraRecord(shift).eye[0];
    check(same(centred.left, -centred.right) && same(centred.bottom, -centred.top),
          "(d) unshifted: the frustum is symmetric, the shift exactly 0");
    shift.desc.lensShiftX = 0.25f;
    shift.desc.lensShiftY = -0.125f;
    float want[2];
    lensShiftOffset(shift.desc, 2.0f, want);
    const float shiftHalf = std::tan(shift.desc.fovDegrees * 0.5f * 3.14159265f / 180.0f);
    check(same(want[0], 0.25f * 2.0f * (shiftHalf * 2.0f)) && same(want[1], -0.125f * 2.0f * shiftHalf),
          "(d) the offset is shift x 2 x the half-extent");
    const CameraEye moved = makeCameraRecord(shift).eye[0];
    check(same(moved.left, centred.left + want[0]) && same(moved.right, centred.right + want[0]) &&
              same(moved.top, centred.top + want[1]) && same(moved.bottom, centred.bottom + want[1]),
          "(d) all four tangents move by it");
    check(same(t60 * internal * 0.1f / 0.1f, fill.eye[0].right), "(d) a perspective half-extent is tan(lens / 2) x the aspect");

    CameraInputs flat = h.in;
    flat.desc.orthographic = true;
    flat.desc.orthoSize = 5.0f;
    flat.desc.lensShiftX = 0.5f;
    const CameraRecord ortho = makeCameraRecord(flat);
    check(ortho.orthographic && same(ortho.eye[0].right, 5.0f * internal) && same(ortho.eye[0].top, 5.0f) &&
              same(ortho.eye[0].left, -ortho.eye[0].right) && same(ortho.eye[0].bottom, -5.0f),
          "(e) orthographic: orthoSize x the record's aspect, orthoSize; no lens shift");

    Holder resized;
    resized.in.desc = desc;
    resized.at(1600, 400, 1072, 268);
    check(same(resized.at(1001, 700, 671, 469), fill), "(f) no history: size A then B is B alone");
    check(!same(h.at(1600, 400, 1072, 268), fill), "(f) CONTROL: the two sizes' records differ");

    volatile float runtimeTop = 1.1f, runtimeBottom = -1.2f;
    LocatedEyes pair;
    pair.head.position = Vec3(0.1f, 1.7f, -0.3f);
    pair.head.orientation = Quat(0.1f, 0.2f, 0.3f, 0.9f);   // not a unit: passed through, never normalised
    for (int i = 0; i < 2; ++i) {
        CameraEye &e = pair.eye[i];
        e.pose.position = Vec3(0.1f + 0.033f * float(i), 1.7f, -0.3f);
        e.pose.orientation = Quat(0.1f, 0.2f, 0.3f, 0.91f);
        e.left = -1.3f + 0.4f * float(i);
        e.right = 0.9f + 0.4f * float(i);
        e.top = runtimeTop;
        e.bottom = runtimeBottom;
    }
    pair.poseSerial = 77;
    CameraInputs vr = resized.in;   // (671 x 469)
    vr.located = &pair;
    const CameraRecord two = makeCameraRecord(vr);
    check(two.eyes == 2 && two.poseSerial == 77 && same(two.head, pair.head), "(g) the head and the pose serial pass through");
    for (int i = 0; i < 2; ++i) {
        check(same(two.eye[i].pose, pair.eye[i].pose) && sameFrustum(two.eye[i], pair.eye[i]), "(g) a located eye passes through");
        check(same(two.eye[i].pixelAngle, (std::atan(pair.eye[i].top) - std::atan(pair.eye[i].bottom)) / 469.0f), "(g) its pixel angle is its own frustum's");
    }
    CameraInputs one = resized.in;
    one.fixed = &pair.eye[1];
    const CameraRecord mono = makeCameraRecord(one);
    check(mono.eyes == 1 && same(mono.eye[0].pose, pair.eye[1].pose) && sameFrustum(mono.eye[0], pair.eye[1]) &&
              same(mono.head, pair.eye[1].pose), "(g) the fixed eye is the one eye and the head");

    {
        EyePair p;
        p.headPosition = Vec3(8.0f, 16.0f, 32.0f);
        p.headOrientation = Quat(0.5f, 0.5f, 0.5f, 0.5f);
        for (int i = 0; i < 2; ++i) {
            p.eye[i].position = Vec3(i ? 0.25f : -0.25f, 0.5f, 0.125f);
            p.eye[i].orientation = Quat(i ? 1.0f : 0.0f, 0.0f, 0.0f, i ? 0.0f : 1.0f);   // (the right eye half a turn about X)
            p.eye[i].left = -1.5f + float(i);
        }
        const LocatedEyes l = locatedEyes(p);
        const CameraPose left = { Vec3(8.125f, 15.75f, 32.5f), p.headOrientation },
                         right = { Vec3(8.125f, 16.25f, 32.5f), Quat(0.5f, 0.5f, -0.5f, -0.5f) };
        check(same(l.head, { p.headPosition, p.headOrientation }) && same(l.inHead[1], { p.eye[1].position, p.eye[1].orientation }) &&
                  same(l.eye[1].left, -0.5f) && same(l.eye[1].top, 1.0f), "(i) the head, the eyes in it and their tangents pass through");
        check(same(l.eye[0].pose, left) && same(l.eye[1].pose, right), "(i) each world eye is head x inHead");
    }
    {
        constexpr float kHalfIpd = 0.03125f, kNear = 0.0625f, kFar = 512.0f;
        CameraEye e[2];
        e[0].left = -1.5f;  e[0].right = 0.25f;
        e[1].left = -1.25f; e[1].right = 0.5f;
        for (CameraEye &x : e) { x.top = 1.0f; x.bottom = -1.25f; }
        const CullFrustum c = cullFrustum(e, kHalfIpd, kNear, kFar);
        bool inside = true;
        for (int i = 0; i < 2; ++i)
            for (float depth : { kNear, kFar })
                for (float tx : { e[i].left, e[i].right })
                    for (float ty : { e[i].bottom, e[i].top }) {
                        const float x = (i ? kHalfIpd : -kHalfIpd) + tx * depth, y = ty * depth, d = depth + c.back;
                        const bool in = x >= c.left * d && x <= c.right * d && y >= c.bottom * d && y <= c.top * d &&
                                        d >= c.nearClip && d <= c.farClip;
                        if (!in)
                            std::printf("    eye %d at depth %g: (%.9g, %.9g) outside [%.9g, %.9g]\n", i, double(depth), double(x),
                                        double(y), double(c.left * d), double(c.right * d));
                        inside = inside && in;
                    }
        check(inside, "(h) the cull frustum holds every corner of both eyes at near and far");
        check(same(c.back, 0.0625f), "(h) its apex stands back by halfIpd over the narrower side's tangent");
    }

    std::printf("engine.camera_record_law: %s (%d)\n", gFail ? "FAILED" : "PASSED", gFail);
    return gFail ? 1 : 0;
}
