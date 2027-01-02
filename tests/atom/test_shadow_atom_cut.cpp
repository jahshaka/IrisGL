// shadow.atom_cut (ATOM_REWRITE G2, a row ahead of the rebuild: it reads the maps and no pass of Atom's) - AN OPAQUE
// CASTER DRAWN THROUGH THE LIGHT's CUT CASTS ITS LEVEL-0 SHADOW TO ONE TEXEL OF THE MAP.
//
// THE BAR. A map is a depth image sampled at texel centres, so a texel's depth is a POINT of the drawn surface. The cut
// draws a group only where its error is under one texel of that map (OgreAtomCasterPass.cpp, pixelTolerance = 1 x the LOD
// bias), so that point lies within one texel, in world units, of the surface it stands for. The old proof read the DEPTH
// difference instead (spikes/atom-shadows-1/EVIDENCE.md: p99 0.433 texel, max 685): a displacement d seen on a slope of
// angle a to the light reads d / cos a, so its max has no bound and only a percentile could be barred. Here the caster is a
// SPHERE and the displacement is read along its own radius: no slope in it, so EVERY texel is barred at 1, not 99 %.
//   Level 0's facets lie between its inscribed radius r0 (the least distance of a facet's plane from the centre) and R.
//   A texel that shows the sphere at distance p from the centre reads max(p - R, r0 - p, 0) / texel; a texel inside the
//   r0 disc that shows the ground reads (r0 - its distance from the axis) / texel: the recessed silhouette.
// THE CASTER's CONSTANT BIAS moves every depth of a map alike along the light: it is read off the ground plane, whose place
// is known, in the same map, and taken out.
//   (1) CONTROL, the level-0 shadow (the same mesh handed over with no DAG: one flat level): every texel reads at most the
//       rasteriser's snap, sqrt(2) / 256 of a texel, and the depth's own step;
//   (2) THE LAW, the cut's shadow: every texel of every split reads at most 1;
//   (3) NOT VACUOUS: the maps' cut drew fewer triangles than level 0 and some texel reads over the control's bar.
// The sun's three splits (orthographic maps). Frames, never time.
#include "cluster_fixtures.h"
#include "../support/clustermesh.h"
#include "../support/enginetesthelpers.h"

#include "EnginePrivate.h"
#include "jahshaka/engine/Atom.h"
#include "jahshaka/engine/GiModes.h"
#include "jahshaka/engine/GiParams.h"

#include <Compositor/OgreCompositorShadowNode.h>
#include <Compositor/OgreCompositorShadowNodeDef.h>
#include <Compositor/OgreCompositorWorkspace.h>
#include <OgreImage2.h>
#include <OgreLight.h>
#include <OgreTextureBox.h>
#include <OgreTextureGpu.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

using namespace jahshaka::engine;
using jahshaka::engine::detail::OgreView;

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("ok: "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    else { std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); ++failures; } } while (0)

namespace {

constexpr float kRadius = 0.5f, kScale = 1.6f;
constexpr double kSnap = 1.4142135623730951 / 256.0;
const Vec3 kCentres[3] = { Vec3(0.0f, 2.0f, -3.0f), Vec3(0.0f, 2.0f, -18.0f), Vec3(0.0f, 2.0f, -45.0f) };
constexpr int kSettle = 12;   // frames an arm: the scene's tables, the cut and the maps at rest

struct Reading
{
    unsigned split = 0;
    size_t texels = 0;        // of a sphere's disc
    double texel = 0.0;       // world units
    double step = 0.0;        // the depth's own step, texels
    double worst = 0.0;       // texels
    double bias = 0.0, biasSpread = 0.0;   // world units along the light
};

double dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/// Every split of the sun, read against the spheres' closed form.
bool readSplits(OgreView *v, const double light[3], double r0, double R, std::vector<Reading> &out)
{
    Ogre::CompositorWorkspace *ws = v->workspace();
    Ogre::CompositorShadowNode *sn = ws ? ws->findShadowNode(Ogre::IdString(OgreView::kShadowNodeName)) : nullptr;
    Ogre::TextureGpu *tex = sn ? sn->getDefinedTexture(Ogre::IdString("atlas0")) : nullptr;
    if (!tex) return false;
    Ogre::Image2 img;
    img.convertFromTexture(tex, 0u, 0u);
    const Ogre::TextureBox box = img.getData(0u);
    const unsigned W = tex->getWidth(), H = tex->getHeight();
    for (size_t m = 0; m < sn->getDefinition()->getNumShadowTextureDefinitions(); ++m) {
        if (!sn->isShadowMapIdxActive(m)) continue;
        const Ogre::Light *l = sn->getLightAssociatedWith(m);
        if (!l || l->getType() != Ogre::Light::LT_DIRECTIONAL) continue;
        const Ogre::Matrix4 vp = sn->getViewProjectionMatrix(m), inv = vp.inverse();
        const auto row = [&](int r) { return std::sqrt(double(vp[r][0]) * vp[r][0] + double(vp[r][1]) * vp[r][1] + double(vp[r][2]) * vp[r][2]); };
        Reading rd;
        rd.split = unsigned(m);
        rd.texel = std::max(1.0 / (row(0) * W), 1.0 / (row(1) * H));
        rd.step = (1.0 / 8388608.0) / row(2) / rd.texel;
        const Ogre::ShadowTextureDefinition *td = sn->getDefinition()->getShadowTextureDefinition(m);
        const unsigned x0 = unsigned(td->uvOffset.x * float(W)), y0 = unsigned(td->uvOffset.y * float(H));
        const unsigned mw = unsigned(td->uvLength.x * float(W)), mh = unsigned(td->uvLength.y * float(H));
        struct Hit { double p[3]; double r; int sphere; };   // r: the distance from the sphere's axis along the light
        std::vector<Hit> discs;
        std::vector<double> ground;
        for (unsigned y = y0; y < y0 + mh; ++y)
            for (unsigned x = x0; x < x0 + mw; ++x) {
                float d = 0.0f;
                std::memcpy(&d, static_cast<const char *>(box.at(0, y, 0)) + size_t(x) * sizeof(float), sizeof(float));
                const double c[4] = { (x + 0.5) / W, (y + 0.5) / H, double(d), 1.0 };
                Hit h;
                for (int r = 0; r < 3; ++r) h.p[r] = inv[r][0] * c[0] + inv[r][1] * c[1] + inv[r][2] * c[2] + inv[r][3] * c[3];
                h.sphere = -1;
                double nearest = 1e30;
                for (int s = 0; s < 3; ++s) {
                    const double q[3] = { h.p[0] - kCentres[s].x, h.p[1] - kCentres[s].y, h.p[2] - kCentres[s].z };
                    const double a = dot(q, light), r = std::sqrt(std::max(0.0, dot(q, q) - a * a));
                    if (r < nearest) { nearest = r; h.sphere = s; }
                }
                h.r = nearest;
                if (nearest < 1.5 * R) discs.push_back(h);
                else if (nearest > 3.0 * R && std::fabs(h.p[1]) < 0.5 && ((x ^ y) & 15u) == 0u) ground.push_back(-h.p[1] / light[1]);
            }
        if (ground.size() < 100u || discs.empty()) continue;   // (a split that holds no sphere)
        std::sort(ground.begin(), ground.end());
        rd.bias = ground[ground.size() / 2];
        rd.biasSpread = ground[ground.size() * 99 / 100] - ground[ground.size() / 100];
        for (const Hit &h : discs) {
            const Vec3 &C = kCentres[h.sphere];
            const double q[3] = { h.p[0] + rd.bias * light[0] - C.x, h.p[1] + rd.bias * light[1] - C.y,
                                  h.p[2] + rd.bias * light[2] - C.z };
            const double p = std::sqrt(dot(q, q));
            if (p < 1.5 * R && dot(q, light) < 0.5 * R) rd.worst = std::max(rd.worst, std::max(p - R, r0 - p) / rd.texel);
            else rd.worst = std::max(rd.worst, (r0 - h.r) / rd.texel);
            rd.texels += h.r < R;
        }
        out.push_back(rd);
    }
    return !out.empty();
}

}  // namespace

int main()
{
    std::printf("== shadow.atom_cut: a caster through the light's cut casts its level-0 shadow to one texel of the map\n");
    clusterfix::Fixture f;
    if (!clusterfix::bake(f, clusterfix::meshFromShell(clustermesh::closedSphere(200, 200, kRadius)), "sphere-79600") ||
        f.data.clusterGroups.empty()) { std::printf("FAIL: the sphere bakes to no DAG\n"); return 1; }
    MeshData flat;   // the same surface, one level
    flat.positions = f.data.positions;
    flat.normals = f.data.normals;
    flat.uvs = f.data.uvs;
    flat.indices = f.data.indices;
    double r0 = kRadius;
    for (size_t i = 0; i + 2 < flat.indices.size(); i += 3) {
        double p[3][3];
        for (int k = 0; k < 3; ++k) for (int a = 0; a < 3; ++a) p[k][a] = flat.positions[size_t(flat.indices[i + k]) * 3 + a];
        const double u[3] = { p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2] };
        const double w[3] = { p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2] };
        const double n[3] = { u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0] };
        const double len = std::sqrt(dot(n, n));
        if (len > 0.0) r0 = std::min(r0, std::fabs(dot(n, p[0])) / len);
    }

    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-shadow-atom-cut-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    View *v = e->createOffscreenView("shadow-cut", 640, 360, Colour(0, 0, 0), OffscreenContract::Live);
    Scene *s = e->createScene("shadow-cut");
    if (!v || !s) { std::printf("FAIL: the view\n"); return 1; }
    v->setScene(s);
    v->setShadows(true);
    PostFxDesc fx;
    fx.allowOffscreen = true;
    v->setPostFx(fx);
    GiParams gi;
    gi.mode = GiMode::Off;
    s->setGlobalIllumination(gi);
    s->setLodBias(1.0f);
    s->setShadowReceiverCull(false);   // the whole lit half is read, not only what the camera's surfaces can receive
    PbrParams pp;
    pp.roughness = 0.8f;
    const MaterialId mat = s->createPbrMaterial(pp);   // ONE material: the caster's bias is a material's
    MeshData g;
    g.positions = { -150, 0, -150, 150, 0, -150, 150, 0, 150, -150, 0, 150 };
    g.normals = { 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0 };
    g.uvs = { 0, 0, 1, 0, 1, 1, 0, 1 };
    g.indices = { 0, 2, 1, 0, 3, 2 };
    s->attachMesh(s->createNode(), s->createMesh(g), mat);
    const MeshId level0 = s->createMesh(flat), dag = s->createMesh(f.data);
    NodeId nodes[3];
    for (int i = 0; i < 3; ++i) {
        nodes[i] = s->createNode();
        s->setNodeTransform(nodes[i], kCentres[i], Quat(), Vec3(kScale, kScale, kScale));
    }
    const Vec3 dir(-0.45f, -0.8f, -0.4f);
    const double n = std::sqrt(double(dir.x) * dir.x + double(dir.y) * dir.y + double(dir.z) * dir.z);
    const double light[3] = { dir.x / n, dir.y / n, dir.z / n };
    enginetest::addDirectionalLight(s, dir, 2.2f);
    v->setCamera(enginetest::testCameraDescLookAt(Vec3(0.0f, 2.2f, 4.0f), Vec3(0.0f, 0.8f, -30.0f)));

    unsigned long long triangles[2] = {};
    double worst = 0.0;
    for (int arm = 0; arm < 2; ++arm) {
        for (NodeId node : nodes) {
            if (arm) s->detachMesh(node);
            s->attachMesh(node, arm ? dag : level0, mat);
        }
        enginetest::frames(e, kSettle);
        const AtomDrawStatus st = s->atomDrawStatus();
        triangles[arm] = st.casterTriangles;
        CHECK(st.on && st.atomItems == 4u && st.casterValid && st.casterMissing == 0u && st.casterOverflow == 0u,
              "%s: the ground and three spheres are Atom casters (%u), none coarse or missing; %llu triangles over the maps",
              arm ? "the cut" : "level 0", st.atomItems, st.casterTriangles);
        std::vector<Reading> rs;
        CHECK(readSplits(static_cast<OgreView *>(v), light, r0 * kScale, double(kRadius) * kScale, rs) && rs.size() >= 2u,
              "%s: %zu splits hold a sphere and the ground", arm ? "the cut" : "level 0", rs.size());
        for (const Reading &r : rs) {
            std::printf("   %-7s split %u: %7zu texels of a sphere, the texel %.5f m, the bias %.5f m (spread %.2g), the worst "
                        "displacement %.4f texel\n", arm ? "cut" : "level 0", r.split, r.texels, r.texel, r.bias, r.biasSpread,
                        r.worst);
            if (arm) CHECK(r.worst <= 1.0, "(2) split %u: every texel lies within one texel of level 0 (%.4f)", r.split, r.worst);
            else CHECK(r.worst <= kSnap + 2.0 * r.step, "(1) CONTROL split %u: level 0's own shadow reads the closed form "
                       "(%.5f of %.5f texel)", r.split, r.worst, kSnap + 2.0 * r.step);
            if (arm) worst = std::max(worst, r.worst);
        }
    }
    CHECK(triangles[1] < triangles[0] && worst > 2.0 * kSnap,
          "(3) the maps' cut is coarser than level 0 (%llu of %llu triangles) and its displacement is read (%.4f texel)",
          triangles[1], triangles[0], worst);
    e->destroyView(v);
    e->destroyScene(s);
    std::printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
