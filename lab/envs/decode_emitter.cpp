// decode-emitter - A PURE EMITTER SEEN IN A MIRROR (rtreflect.decode_emitter).
//
// photon-room's shell (envbuild.h roomShell) with:
//   * THE MIRROR: a white metal panel (base colour 1, F0 1), one-sided, facing +z at z = kMirrorZ, in two halves: its lower one of roughness 0
//     (its ray is the lobe's centre), its upper one of kRough (its ray is a draw, and the emitter is sampled too);
//   * A PURE EMITTER (Builder::pureEmitter: its emission alone), one-sided, 0.5 m before the mirror and facing it, its middle on the two
//     halves' seam, off the camera's axis: seen in both.
// THE LAW: F0 is 1, so the mirror shows the emitter's light: what the camera reflected about the panel's plane sees through the culled
// panel. The rough half's lobe has a tail past the emitter's border: the row takes its share from GGX's own closed form.
#include "envbuild.h"

#include "document/scenegraph/scene.h"
#include "document/scenegraph/scenenode.h"

#include <cmath>

namespace lab {
namespace envs {

namespace {

constexpr float kMirrorZ = -1.0f;
constexpr float kMirrorX0 = -1.0f, kMirrorX1 = 1.0f, kMirrorY0 = 0.4f, kMirrorY1 = 1.8f;
/// the emitter: centre, half extents in x and y, its plane's z (it faces -z, the mirror)
constexpr float kEmitX = 0.6f, kEmitY = 1.2f, kEmitHalfX = 0.2f, kEmitHalfY = 0.15f, kEmitZ = -0.5f;
/// its emission: twice it still reads under the display's top
constexpr float kEmission = 0.1f;
constexpr float kRough = 0.1f;

Built buildDecodeEmitter(unsigned seed, bool bake)
{
    Builder b("decode-emitter", seed, bake);
    const iris::MeshPtr unit = unitBox(b);
    roomShell(b, unit, b.material(0.5f, 0.5f, 0.5f, 1.0f));
    using V = iris::Vec3;
    for (int half = 0; half < 2; ++half) {
        const float y0 = half ? kEmitY : kMirrorY0, y1 = half ? kMirrorY1 : kEmitY;
        Arrays panel;
        panel.quad(V(kMirrorX0, y0, kMirrorZ), V(kMirrorX1, y0, kMirrorZ), V(kMirrorX1, y1, kMirrorZ), V(kMirrorX0, y1, kMirrorZ), V(0, 0, 1));
        b.instance(b.mesh(panel), half ? "mirror-rough" : "mirror", "subject", V(0, 0, 0), 0.0f, V(1, 1, 1),
                   b.material(1.0f, 1.0f, 1.0f, half ? kRough : 0.0f, 1.0f));
    }
    // THE EMITTER, facing -z: counter-clockwise seen from -z
    Arrays glow;
    glow.quad(V(kEmitX + kEmitHalfX, kEmitY - kEmitHalfY, kEmitZ), V(kEmitX - kEmitHalfX, kEmitY - kEmitHalfY, kEmitZ),
              V(kEmitX - kEmitHalfX, kEmitY + kEmitHalfY, kEmitZ), V(kEmitX + kEmitHalfX, kEmitY + kEmitHalfY, kEmitZ),
              V(0, 0, -1));
    b.instance(b.mesh(glow), "emitter", "subject", V(0, 0, 0), 0.0f, V(1, 1, 1), b.pureEmitter(kEmission));
    return b.finish();
}

/// THE CAMERA: in front of the mirror and left of the emitter, level with it (the mirrored camera: z -> 2 kMirrorZ - z)
void stopDecodeEmitter(double, iris::Vec3 &eye, iris::Vec3 &target)
{
    eye = iris::Vec3(-0.3f, 1.2f, 0.6f);
    target = iris::Vec3(0.15f, 1.2f, kMirrorZ);
}

/// The emitter's image in the mirror: its four corners reflected about the mirror's plane and projected (the shoelace area).
std::vector<Prediction> expectDecodeEmitter(const Built &, const Optics &o)
{
    const iris::Vec3 f = (o.target - o.eye).normalized();
    const iris::Vec3 right = iris::Vec3::crossProduct(f, iris::Vec3(0, 1, 0)).normalized();
    const iris::Vec3 up = iris::Vec3::crossProduct(right, f);
    const double s = o.pixelScale();
    const float zr = 2.0f * kMirrorZ - kEmitZ;   // the emitter's mirror image lies behind the panel
    const iris::Vec3 c[4] = { iris::Vec3(kEmitX - kEmitHalfX, kEmitY - kEmitHalfY, zr),
                              iris::Vec3(kEmitX + kEmitHalfX, kEmitY - kEmitHalfY, zr),
                              iris::Vec3(kEmitX + kEmitHalfX, kEmitY + kEmitHalfY, zr),
                              iris::Vec3(kEmitX - kEmitHalfX, kEmitY + kEmitHalfY, zr) };
    double px[4], py[4];
    for (int i = 0; i < 4; ++i) {
        const iris::Vec3 v = c[i] - o.eye;
        const double z = iris::Vec3::dotProduct(v, f);
        px[i] = s * iris::Vec3::dotProduct(v, right) / z;
        py[i] = s * iris::Vec3::dotProduct(v, up) / z;
    }
    double area = 0.0;
    for (int i = 0; i < 4; ++i) area += px[i] * py[(i + 1) % 4] - px[(i + 1) % 4] * py[i];
    return { { "emitterImagePixels", std::fabs(0.5 * area),
               "the emitter's image in the mirror: its corners reflected about z -1 and projected (the shoelace area)" } };
}

std::string describeDecodeEmitter()
{
    return "decode-emitter: photon-room's shell, a white metal panel (2 x 1.4 m, one-sided, facing +z at z -1; its lower half of "
           "roughness 0, its upper of 0.1) and a pure emitter (0.4 x 0.3 m) 0.5 m in front of it, facing it. THE LAW: the emitter's image in "
           "the mirror is the emitter's light (F0 1). Predicts its image's pixels.";
}

}   // namespace

Env decodeEmitter() { return Env{ "decode-emitter", describeDecodeEmitter, buildDecodeEmitter, stopDecodeEmitter,
                                  expectDecodeEmitter, 500.0f, false }; }

}   // namespace envs
}   // namespace lab
