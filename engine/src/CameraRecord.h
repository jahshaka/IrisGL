#pragma once
// THE CAMERA RECORD (ONE-CAMERA-1; the lead repo's SPECS/ONE_CAMERA_1_SPEC.md) - what one view looks through this frame:
// its head and its one or two eyes, as plain floats. ONE RECORD PER VIEW PER FRAME, built by OgreView::buildCameraRecord
// (OgreCameraRecord.cpp) right after the view's resize and before anything reads a camera; the Ogre camera is the
// record's IMAGE, written once from it. A reader that builds an eye's basis or reads per-eye data reads the record, by
// eye index - a mono view has one eye, a headset two.
// THE LAW BELOW IS A PURE FUNCTION of (the desc, the two sizes, the eyes handed over): no history, no Ogre, no Vulkan
// (engine.camera_record_law drives it alone). It answers in the bits Ogre's own frustum reads back, so its arithmetic is
// Frustum::calcProjectionParameters' (OgreFrustum.cpp), written out and kept in its order.
// NOT IN IT: a projection matrix (eyeProjection derives it), the cull frustum (cullFrustum does), a previous-frame eye
// (a history may skip frames: each keeps a COPY of the eye it was written with), jitter.
#include <algorithm>
#include <cmath>
#include "jahshaka/engine/Camera.h"

namespace jahshaka { namespace engine { namespace detail {

struct CameraPose {
    Vec3 position;
    Quat orientation;   // looks down its local -Z
};

/// ONE EYE, in world space.
struct CameraEye {
    CameraPose pose;
    /// Its frustum: tangents of the half-angles (left and bottom negative; asymmetric in a headset), or half-extents in
    /// metres when the record is orthographic.
    float left = 0.0f, right = 0.0f, top = 0.0f, bottom = 0.0f;
    /// The angle one row of the internal target subtends, radians. The record's: an input's is not read.
    float pixelAngle = 0.0f;
};

/// THE LOCATED EYE PAIR a stereo view is handed (OgreView::setLocatedEyes: the VR session, each frame it locates them; a
/// fixture with no session). Its eyes and its head enter the record bit for bit.
struct LocatedEyes {
    CameraPose head;   ///< the rendering camera's pose: the point between the eyes
    CameraEye  eye[2];
    /// Each eye in the HEAD's axes, world units (the world scale applied): VrData's eye-to-head. Handed over, not derived
    /// from the world poses: at 1 km from the origin a world position is held to 0.06 mm, the pair's own 33 mm offset
    /// must not be.
    CameraPose inHead[2];
    unsigned long long poseSerial = 0;   ///< the session's count of located poses (0: no session)
};

/// THE PUBLIC PAIR's (Camera.h EyePair) located form: each world eye is head x inHead, the one place it is derived. The
/// other way round would lose the pair's offset far from the origin (above).
inline LocatedEyes locatedEyes(const EyePair &p)
{
    LocatedEyes l;
    const Quat &h = p.headOrientation;
    l.head = { p.headPosition, h };
    for (int i = 0; i < 2; ++i) {
        const EyePair::Eye &from = p.eye[i];
        const Vec3 &v = from.position;
        const Quat &q = from.orientation;
        l.inHead[i] = { v, q };
        // the head's turn of v: v + 2 u x (u x v + w v), u the quaternion's vector part
        const Vec3 a(h.y * v.z - h.z * v.y + h.w * v.x, h.z * v.x - h.x * v.z + h.w * v.y, h.x * v.y - h.y * v.x + h.w * v.z);
        CameraEye &e = l.eye[i];
        e.pose.position = Vec3(p.headPosition.x + (v.x + 2.0f * (h.y * a.z - h.z * a.y)),
                               p.headPosition.y + (v.y + 2.0f * (h.z * a.x - h.x * a.z)),
                               p.headPosition.z + (v.z + 2.0f * (h.x * a.y - h.y * a.x)));
        e.pose.orientation = Quat(h.w * q.x + h.x * q.w + h.y * q.z - h.z * q.y, h.w * q.y + h.y * q.w + h.z * q.x - h.x * q.z,
                                  h.w * q.z + h.z * q.w + h.x * q.y - h.y * q.x, h.w * q.w - h.x * q.x - h.y * q.y - h.z * q.z);
        e.left = from.left;
        e.right = from.right;
        e.top = from.top;
        e.bottom = from.bottom;
    }
    return l;
}

struct CameraRecord {
    unsigned   eyes = 1;   ///< 1 or 2
    CameraEye  eye[2];     ///< eye[1] is eye[0] in a mono view
    /// THE RENDERING CAMERA's axes. In stereo both eyes' G-buffer normals are in the HEAD's view space (one view matrix a
    /// pass), so a kernel that reads a normal needs it; in mono it is eye[0]'s pose.
    CameraPose head;
    float nearClip = 0.0f, farClip = 0.0f;
    bool  orthographic = false;
    float aspect = 1.0f;             ///< the INTERNAL target's w / h; the authored one under a letterbox
    unsigned width = 0, height = 0;  ///< ONE eye's internal target
    /// The letterbox's inner rectangle in the display target (x, y, w, h, normalised); the whole target without one.
    float letterbox[4] = { 0.0f, 0.0f, 1.0f, 1.0f };
    /// COPIED from their sources, never counted here: the frame being drawn (PublishedEngineFrame::frame, as it will
    /// close) and the located pair's pose serial.
    unsigned long long frame = 0, poseSerial = 0;
};

/// WHAT A RECORD IS BUILT FROM. Two sizes: the DISPLAY target's (one eye's) decides the framing hold, the lens shift and
/// the letterbox's rectangle; the INTERNAL one's (the 3D frame at the render scale) is the picture's shape.
struct CameraInputs {
    CameraDesc desc;
    unsigned displayWidth = 0, displayHeight = 0;
    unsigned width = 0, height = 0;
    bool     letterbox = false;             ///< the chain draws one (ChainDesc::letterbox)
    const LocatedEyes *located = nullptr;   ///< the eye pair of a stereo view, when it has one
    const CameraEye   *fixed = nullptr;     ///< the one eye the headset's mono control draws
};

inline float displayAspectOf(const CameraInputs &in)
{
    return in.displayHeight ? float(in.displayWidth) / float(in.displayHeight) : 1.0f;
}
/// The aspect the framing hold's lens shift is authored against: the letterbox's, else the display target's.
inline float shotAspectOf(const CameraInputs &in) { return in.letterbox ? in.desc.aspect : displayAspectOf(in); }

inline float cameraNear(const CameraDesc &c) { return std::max(c.nearClip, 0.001f); }
inline float cameraFar(const CameraDesc &c) { return std::max(c.farClip, c.nearClip + 0.01f); }

/// The vertical angle drawn, degrees: the authored one through the framing hold (Camera.h), held to 1..179.
inline float cameraFovDegrees(const CameraDesc &c, float displayAspect)
{
    return std::max(1.0f, std::min(verticalFovForFramingAspect(c.fovDegrees, displayAspect, c.framingAspect), 179.0f));
}
/// Ogre's Degree -> Radian (Math::fDeg2Rad), in its bits.
inline float cameraRadians(float degrees) { return degrees * (3.14159265358979323846f / 180.0f); }

/// LENS SHIFT (CAMERA_LENS_SPEC § 3): the document authors a FRACTION OF THE FRAME, a projection wants an offset at the
/// near plane, and only a view knows the aspect it draws at. The answer is Frustum::setFrustumOffset's x and y, which
/// Ogre scales by near / focal length (1, the default: nothing here calls setFocalLength) - so tangents: shift x 2 x the
/// half-extent. Zero for an orthographic camera: the pin ignores the offset there. The document does the same arithmetic
/// for its own projection (iris::lens::nearOffsetFromShift), so a pick ray lands in the shifted image.
inline void lensShiftOffset(const CameraDesc &c, float aspect, float out[2])
{
    out[0] = out[1] = 0.0f;
    if (c.orthographic || (c.lensShiftX == 0.0f && c.lensShiftY == 0.0f)) return;
    const float nearDist = cameraNear(c);
    const float fovDeg = std::max(1.0f, std::min(c.fovDegrees, 179.0f));
    const float halfH = std::tan(fovDeg * 0.5f * 3.14159265f / 180.0f) * nearDist;
    const float halfW = halfH * (aspect > 0.0f ? aspect : 1.0f);
    out[0] = (c.lensShiftX * 2.0f * halfW) / nearDist;
    out[1] = (c.lensShiftY * 2.0f * halfH) / nearDist;
}

namespace chain {
/// The inner rectangle for a letterboxed view: the largest `aspect`-shaped
/// rectangle centred in a target of `targetAspect`. Normalised coordinates.
inline void letterboxRect(float aspect, float targetAspect, float inner[4])
{
    inner[0] = 0.0f; inner[1] = 0.0f; inner[2] = 1.0f; inner[3] = 1.0f;
    if (!(aspect > 0.0f) || !(targetAspect > 0.0f)) return;
    if (aspect > targetAspect) {          // wider than the target: bars top and bottom
        const float h = targetAspect / aspect;
        inner[1] = (1.0f - h) * 0.5f;
        inner[3] = h;
    } else {                               // taller: bars left and right
        const float w = aspect / targetAspect;
        inner[0] = (1.0f - w) * 0.5f;
        inner[2] = w;
    }
}
}   // namespace chain

/// The tangent one row of an eye's internal target spans, the eye's own (a pair's may differ); 0 when the record is orthographic.
inline float pixelSpan(const CameraRecord &r, unsigned eye)
{
    const CameraEye &e = r.eye[eye];
    return r.orthographic ? 0.0f : (e.top - e.bottom) / float(std::max(r.height, 1u));
}

/// THE LAW.
inline CameraRecord makeCameraRecord(const CameraInputs &in)
{
    const CameraDesc &c = in.desc;
    CameraRecord r;
    r.nearClip = cameraNear(c);
    r.farClip = cameraFar(c);
    r.width = in.width;
    r.height = in.height;
    r.aspect = in.letterbox ? c.aspect : float(in.width) / float(std::max(in.height, 1u));
    if (in.letterbox) chain::letterboxRect(c.aspect, displayAspectOf(in), r.letterbox);
    const float rows = float(std::max(in.height, 1u));

    if (in.located || in.fixed) {   // the runtime's eyes: passed through bit for bit
        r.eyes = in.located ? 2u : 1u;
        r.eye[0] = in.located ? in.located->eye[0] : *in.fixed;
        r.eye[1] = in.located ? in.located->eye[1] : *in.fixed;
        for (CameraEye &e : r.eye) e.pixelAngle = (std::atan(e.top) - std::atan(e.bottom)) / rows;
        r.head = in.located ? in.located->head : in.fixed->pose;
        r.poseSerial = in.located ? in.located->poseSerial : 0ull;
        return r;
    }

    r.orthographic = c.orthographic;
    CameraEye &e = r.eye[0];
    e.pose.position = c.position;
    // (Camera::setOrientation normalises what it is given: Quaternion::normalise)
    const Quat &q = c.orientation;
    const float unit = 1.0f / std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    e.pose.orientation = Quat(unit * q.x, unit * q.y, unit * q.z, unit * q.w);
    const float fov = cameraRadians(cameraFovDegrees(c, displayAspectOf(in)));
    e.pixelAngle = fov / rows;
    if (c.orthographic) {   // orthoSize is the HALF vertical extent; Ogre's window is the full one
        const float window = 2.0f * c.orthoSize;
        e.right = (window * r.aspect) * 0.5f;
        e.top = window * 0.5f;
        e.left = -e.right;
        e.bottom = -e.top;
    } else {
        const float tanY = std::tan(fov * 0.5f), tanX = tanY * r.aspect;
        const float halfW = tanX * r.nearClip, halfH = tanY * r.nearClip;
        float shift[2];
        lensShiftOffset(c, shotAspectOf(in), shift);
        const float offX = shift[0] * r.nearClip, offY = shift[1] * r.nearClip;
        e.left = (-halfW + offX) / r.nearClip;
        e.right = (halfW + offX) / r.nearClip;
        e.bottom = (-halfH + offY) / r.nearClip;
        e.top = (halfH + offY) / r.nearClip;
    }
    r.eye[1] = e;
    r.head = e.pose;
    return r;
}

/// ONE EYE's PROJECTION, row-major: the standard OpenXR asymmetric one in OGRE's convention ([-1,1] depth, +Y up).
/// RenderSystem::_convertProjectionMatrix applies the Vulkan clip-space correction and our reverse depth, so this
/// pre-applies neither.
inline void eyeProjection(const CameraEye &e, float zNear, float zFar, float m[4][4])
{
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) m[r][c] = 0.0f;
    const float w = e.right - e.left, h = e.top - e.bottom;
    m[0][0] = 2.0f / w;   m[0][2] = (e.right + e.left) / w;
    m[1][1] = 2.0f / h;   m[1][2] = (e.top + e.bottom) / h;
    m[2][2] = -(zFar + zNear) / (zFar - zNear);
    m[2][3] = -(2.0f * zFar * zNear) / (zFar - zNear);
    m[3][2] = -1.0f;
}

/// THE CULL FRUSTUM OF A PAIR: one frustum that contains both eyes', so they cull and light alike. The union of the
/// tangents holds two frusta that share an apex; these stand halfIpd either side of the head, so the apex is pulled
/// BACK along the head's +Z by halfIpd / the NARROWER side's tangent - the distance at which the tighter side swallows
/// its eye - and near and far move with it.
struct CullFrustum {
    float left = 0.0f, right = 0.0f, top = 0.0f, bottom = 0.0f;   ///< tangents
    float back = 0.0f;                                            ///< the apex behind the head
    float nearClip = 0.0f, farClip = 0.0f;
};
inline CullFrustum cullFrustum(const CameraEye eye[2], float halfIpd, float zNear, float zFar)
{
    CullFrustum c;
    c.left = std::min(eye[0].left, eye[1].left);
    c.right = std::max(eye[0].right, eye[1].right);
    c.top = std::max(eye[0].top, eye[1].top);
    c.bottom = std::min(eye[0].bottom, eye[1].bottom);
    const float narrow = std::min(std::fabs(c.left), std::fabs(c.right));
    c.back = narrow > 1e-6f ? halfIpd / narrow : 0.0f;
    c.nearClip = std::max(zNear + c.back, 0.001f);
    c.farClip = zFar + c.back;
    return c;
}

}}}   // namespace jahshaka::engine::detail
