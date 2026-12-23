// THE CAMERA RECORD's ONE WRITER (ONE-CAMERA-1; CameraRecord.h says what the record is and holds its law).
//
// Every view, every frame, right after its resize: the record is built from the stored CameraDesc, the target's two
// sizes and the eyes the view was handed (setLocatedEyes, setFixedEye), and the Ogre camera is written ONCE from the
// same values. NOTHING ELSE SHAPES A VIEW's CAMERA (source.camera_one_writer): the aspect is explicit always - Ogre's
// automatic one is off, so no pass over a target of another shape (the hit list's, an editor shot's) can re-aspect the
// camera behind a reader. The picture-in-picture inset's camera has its own single writer (OgreView::applyPip).
#include "EnginePrivate.h"

#include <OgreCamera.h>

namespace jahshaka { namespace engine { namespace detail {

namespace {
Ogre::Quaternion orientationOf(const Quat &q) { return Ogre::Quaternion(q.w, q.x, q.y, q.z); }

Ogre::Matrix4 projectionOf(const CameraEye &e, float zNear, float zFar)
{
    float m[4][4];
    eyeProjection(e, zNear, zFar, m);
    return Ogre::Matrix4(m[0][0], m[0][1], m[0][2], m[0][3], m[1][0], m[1][1], m[1][2], m[1][3],
                         m[2][0], m[2][1], m[2][2], m[2][3], m[3][0], m[3][1], m[3][2], m[3][3]);
}
}   // namespace

void OgreView::buildCameraRecord(unsigned long long frame)
{
    if (!mCamera) return;
    Ogre::TextureGpu *t = target();
    CameraInputs in;
    in.desc = mCameraDesc;
    // ONE EYE's sizes (a layered target's own width). The display size is the REAL target's, read here every frame: a
    // window mid-resize projects through the size it has.
    in.displayWidth = t ? t->getWidth() : mWidth;
    in.displayHeight = t ? t->getHeight() : mHeight;
    in.width = t ? chain::internalExtent(t->getWidth(), mChainRenderScale) : mWidth;
    in.height = renderHeight();
    in.letterbox = chainDesc().letterbox;
    in.located = mStereo && mLocatedEyes ? &*mLocatedEyes : nullptr;
    in.fixed = mFixedEye ? &*mFixedEye : nullptr;
    mCameraRecord = makeCameraRecord(in);
    mCameraRecord.frame = frame;

    const CameraRecord &r = mCameraRecord;
    mCamera->setNearClipDistance(r.nearClip);
    mCamera->setFarClipDistance(r.farClip);
    mCamera->setProjectionType(mCameraDesc.orthographic ? Ogre::PT_ORTHOGRAPHIC : Ogre::PT_PERSPECTIVE);
    mCamera->setFOVy(Ogre::Degree(cameraFovDegrees(mCameraDesc, displayAspectOf(in))));
    if (mCameraDesc.orthographic)
        mCamera->setOrthoWindow(2.0f * mCameraDesc.orthoSize * r.aspect, 2.0f * mCameraDesc.orthoSize);
    mCamera->setAspectRatio(r.aspect);
    float shift[2];
    lensShiftOffset(mCameraDesc, shotAspectOf(in), shift);
    mCamera->setFrustumOffset(Ogre::Vector2(shift[0], shift[1]));

    if (in.located) return;   // THE SESSION WRITES A LOCATED VIEW's pose and projection (applyEyeViews), this frame
    if (in.fixed) {
        mCamera->setPosition(toOgre(r.head.position));
        mCamera->setOrientation(orientationOf(r.head.orientation));
        // through the one call that converts it for this render system
        mCamera->setCustomProjectionMatrix(true, projectionOf(r.eye[0], r.nearClip, r.farClip));
        return;
    }
    mCamera->setCustomProjectionMatrix(false);
    if (mCameraNode) {
        // THE CAMERA RIDES A NODE: the node is the pose and the desc's two fields are stale by definition. The scene graph
        // has not run yet this frame, so the parent chain is walked now (the free loop has just interpolated it).
        if (Ogre::Node *parent = mCamera->getParentNode()) parent->_getDerivedPositionUpdated();
        copyRiddenPose();
    } else {
        mCamera->setPosition(toOgre(mCameraDesc.position));
        mCamera->setOrientation(orientationOf(mCameraDesc.orientation));
    }
}

// THE POSE OF A CAMERA THAT RIDES A NODE, copied into the record: by the builder above, and again at the head of
// `engine.plan`, where the scene graph has given the camera the pose its passes draw - the recomputed value and the
// graph's differ in the last bits.
void OgreView::copyRiddenPose()
{
    if (!mCamera || !mCameraNode) return;
    const Ogre::Vector3 p = mCamera->getDerivedPosition();
    const Ogre::Quaternion q = mCamera->getDerivedOrientation();
    CameraRecord &r = mCameraRecord;
    r.head.position = Vec3(float(p.x), float(p.y), float(p.z));
    r.head.orientation = Quat(float(q.x), float(q.y), float(q.z), float(q.w));
    r.eye[0].pose = r.eye[1].pose = r.head;
}

}}}   // namespace jahshaka::engine::detail
