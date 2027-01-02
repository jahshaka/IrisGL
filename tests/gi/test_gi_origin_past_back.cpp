// gi.origin_past_back - A RAY FROM A LEVEL DRAWN INSIDE THE TRACED BODY LEAVES THAT BODY FIRST (jah_ray_origin_line.glsl THE WAY OUT;
// the lead repo's spikes/atom-rewrite/GROUND-drawn-bound.md and TRACE-drawn-bound.md). A view draws a mesh's coarse level, its rays
// trace level 0: a drawn point stands up to the drawn bound under level 0, and its ray must begin past the face it leaves by. Every
// body is seen by the two eyes of a stereo view, its level chosen by the stock rule from the product's bake (or, `tilted`, written here).
//
// boxes: 216 closed boxes in one mesh. Two of a cube's corners are cut by the first level: the facet through a corner's three
//   neighbours stands 54.7 degrees from each of its faces, so none is the facet's own by its plane, and it lies wholly inside the box.
//   The walk is at least as long as a box's diagonal (`budget`), so no line that starts inside one ends there, however its pixel's normal was
//   rebuilt. THE LAW: of the gather's rays none meets a one-sided face from behind. THE CONTROL: with the drawn bound off (rays.originCut 0)
//   they do, so the cut corners are what the view drew. RED ONCE: the way out left out of the walk.
// tilted: a sphere whose coarse level is a zigzag of low facets, each about 40 degrees off the surface it stands for. A point P of it
//   is buried d = 1 - |P|, its interpolated normal is P / |P| (a vertex's normal is its place), and the chord along L to the unit
//   sphere is at most ( 1 - |P|^2 ) / ( 2 |P| L.Ns ) = ( d / L.Ns ) ( 1 + |P| ) / ( 2 |P| ), 1.06 d / L.Ns here; the walk reaches
//   1.29 of the deepest d and more, over L.Ns. So THE LAW: the sun's contact darkens NO pixel. THE CONTROL: the drawn bound off. RED ONCE:
//   the look ahead by the facet's own cosine.
//   (A pixel under a tenth of the brightest's light is not judged, `seen`: a level-0 facet's own normal stands up to half its diagonal's
//   angle, 4.0 degrees or a sine of 0.07, off the vertices', and where the sun is under that facet level 0 shades itself.)
// shell: a bumpy closed shell of 4,936 triangles at each of its levels, six suns. PRINTED, NOT JUDGED: the pixels the contact darkens
//   where level 0's own picture is lit (the dots), and those it leaves lit where level 0's own is dark (light the longer look lets
//   through: a rise the drawn level has lost shades nothing); and the gather's rays that meet a back.
// PROVED FOR VERTEX NORMALS ONLY: a normal map may turn Ns further from the traced face than the vertices' normal is. The look is never
// shorter than the facet's own, so a map can bring a dot back, never add one to the walk without Ns.
#include "../atom/cluster_fixtures.h"
#include "../support/clustermesh.h"
#include "photon_stage.h"

namespace {
constexpr unsigned kSide = 768u;
constexpr double kHalfIpd = 0.032, kTan = 0.12, kDist = 12.0, kFoot = 2.0 * kTan / double(kSide);   // (kFoot: a pixel's width a metre)

/// 6 x 6 x 6 boxes 0.1 m wide, 0.3 m apart, each closed and wound outwards.
enginetest::ShellMesh boxes()
{
    enginetest::ShellMesh m;
    const MeshData cube = enginetest::unitCubeMesh();
    for (int k = 0; k < 216; ++k) {
        const unsigned at = unsigned(m.positions.size() / 3u);
        const float mid[3] = { float(k % 6) * 0.3f - 0.75f, float(k / 6 % 6) * 0.3f - 0.75f, float(k / 36) * 0.3f - 0.75f };
        for (size_t i = 0; i < cube.positions.size(); ++i) m.positions.push_back(mid[i % 3u] + 0.1f * cube.positions[i]);
        m.normals.insert(m.normals.end(), cube.normals.begin(), cube.normals.end());
        for (size_t v = 0; v < cube.positions.size() / 3u; ++v)
            m.uvs.insert(m.uvs.end(), { v % 4u == 1u || v % 4u == 2u ? 1.0f : 0.0f, v % 4u >= 2u ? 1.0f : 0.0f });
        for (unsigned i : cube.indices) m.indices.push_back(at + i);
    }
    return m;
}

/// The unit sphere, and its one coarse level: every 8th vertex of a ring, each ring's half a step beside the last's. `deep`: how far the
/// level's facets lie inside the sphere at most; the table stores 1 / 1.8 of it, inside the bake's law (kLevelDriftOverBound).
MeshData tilted(double &deep)
{
    constexpr int kSeg = 64, kRing = 32, kStep = 8;
    const enginetest::ShellMesh m = clustermesh::closedSphere(kSeg, kRing, 1.0f);
    MeshData d;
    d.positions = m.positions;
    d.normals = m.normals;
    d.uvs = m.uvs;
    d.indices.assign(m.indices.begin(), m.indices.end());
    const auto id = [&](int r, int s) { return r == 0 ? 0u : r == kRing ? unsigned(1 + (kRing - 1) * kSeg) : unsigned(1 + (r - 1) * kSeg + s % kSeg); };
    std::vector<unsigned> level;
    deep = 0.0;
    const auto facet = [&](unsigned a, unsigned b, unsigned c) {
        if (a == b || b == c || a == c) return;
        const auto P = [&](unsigned v, int k) { return double(d.positions[size_t(v) * 3u + size_t(k)]); };
        double e[3], f[3], out = 0.0;
        for (int k = 0; k < 3; ++k) { e[k] = P(b, k) - P(a, k); f[k] = P(c, k) - P(a, k); }
        for (int k = 0; k < 3; ++k) out += (e[(k + 1) % 3] * f[(k + 2) % 3] - e[(k + 2) % 3] * f[(k + 1) % 3]) * P(a, k);
        level.insert(level.end(), { a, out > 0.0 ? b : c, out > 0.0 ? c : b });
        for (int i = 0; i <= 16; ++i)
            for (int j = 0; i + j <= 16; ++j) {
                double l = 0.0;
                for (int k = 0; k < 3; ++k) { const double q = P(a, k) + (e[k] * i + f[k] * j) / 16.0; l += q * q; }
                deep = std::max(deep, 1.0 - std::sqrt(l));
            }
    };
    for (int r = 0; r < kRing; ++r)
        for (int s = 0; s < kSeg; s += kStep) {
            const int a = s + (r & 1) * kStep / 2, c = a + kStep / 2;
            facet(id(r, a), id(r, a + kStep), id(r + 1, c));
            facet(id(r, a + kStep), id(r + 1, c + kStep), id(r + 1, c));
        }
    d.lodIndices.push_back(level);
    d.lodBounds.push_back(float(deep / 1.8));
    d.lodErrors.push_back(float(deep / 1.8));
    return d;
}

bool stage(Engine *e, Stage &g, const MeshData &mesh)
{
    g.view = e->createStereoView("back", kSide, kSide, Colour(0, 0, 0), OffscreenContract::Live);
    g.s = e->createScene("back");
    if (!g.view || !g.s || !enginetest::requireRays(e, "the rays")) return false;
    g.view->setScene(g.s);
    g.view->setShadows(true);
    PostFxDesc fx;
    fx.allowOffscreen = true;
    g.view->setPostFx(fx);
    PbrParams p;
    p.albedo = Colour(0.7f, 0.7f, 0.7f);
    p.roughness = 1.0f;
    p.specularColour = Colour(0.0f, 0.0f, 0.0f);
    const NodeId node = g.s->createNode();
    const MeshId id = g.s->createMesh(mesh);
    if (!node || !id || !g.s->attachMesh(node, id, g.s->createPbrMaterial(p))) return false;
    g.s->setNodeTransform(node, Vec3(0.0f, 0.0f, 0.0f), Quat(0.2391f, 0.2936f, 0.0761f, 0.9226f), Vec3(1.0f, 1.0f, 1.0f));
    EyePair pair;
    pair.headPosition = Vec3(0.0f, 0.0f, float(kDist));
    for (int i = 0; i < 2; ++i) {
        pair.eye[i].position = Vec3(float(i ? kHalfIpd : -kHalfIpd), 0.0f, 0.0f);
        pair.eye[i].left = pair.eye[i].bottom = -float(kTan);
        pair.eye[i].right = pair.eye[i].top = float(kTan);
    }
    return g.view->setEyePair(pair);
}

/// The pixel budget at which the stock rule draws level k + 1, judged at the nearest distance of the body's sphere (its box's half diagonal):
/// `over` its bound, or half way to the next level's where that is nearer. (The boxes' 3 / 2 is a drawn bound of 3 b: b = the edge / sqrt 3, a
/// corner's depth under the cut, so the box's diagonal.)
double budget(const MeshData &d, size_t k, double over = 7.0 / 6.0)
{
    double most[3] = {}, r = 0.0;
    for (size_t i = 0; i < d.positions.size(); ++i) most[i % 3u] = std::max(most[i % 3u], std::abs(double(d.positions[i])));
    for (double m : most) r += m * m;
    const double b = d.lodBounds[k], next = k + 1u < d.lodBounds.size() ? 0.5 * (b + d.lodBounds[k + 1u]) : 1e30;
    return std::min(b * over, next) / (kFoot * (kDist - std::sqrt(r)));
}

/// The gather's rays over 48 frames: how many, and how many of them met a one-sided face from behind.
struct Rays { double sent = 0.0, back = 0.0; };
Rays rays(Engine *e, Stage &g)
{
    Rays o;
    run(e, 8);
    for (int f = 0; f < 48; ++f) {
        run(e, 1);
        const GatherStatus r = g.s->published().gi.gather;
        o.sent += double(r.photonRays);
        o.back += double(r.photonHitsBack);
    }
    return o;
}
bool gatherPart(Engine *e, const MeshData &d, size_t k, const char *name, bool judged)
{
    Stage g;
    if (!stage(e, g, d)) return false;
    g.s->setPixelTolerance(float(budget(d, k, judged ? 1.5 : 7.0 / 6.0)));
    if (!light(e, g)) return false;
    const Rays r = rays(e, g);
    enginetest::declareRoutes(g.view, g.s, enginetest::Routes().gather().cards().photon(), "gi.origin_past_back");
    e->setArm("rays.originCut", 0.0);
    const Rays off = rays(e, g);
    e->setArm("rays.originCut", 1.0);
    std::printf("%s origin_past_back.%s %.0f%s rays of %.0f met a back; with the drawn bound off %.0f of %.0f (level %zu, bound %.4f)\n",
                judged ? "LAW" : "PRINTED, NOT JUDGED", name, r.back, judged ? " <= 0" : "", r.sent, off.back, off.sent, k + 1u, double(d.lodBounds[k]));
    if (judged) {
        check(r.sent > 1e5 && r.back == 0.0, "no ray from a cut corner meets the box it stands in from behind");
        check(off.back > 0.0, "THE CONTROL: the view drew the cut corners, and without the drawn bound their rays stay inside");
    }
    close(e, g);
    return true;
}

struct Suns {
    NodeId node = 0;
    LightDesc desc;
};
bool sun(Scene *s, Suns &o, const Vec3 &to)
{
    if (o.node) s->removeNode(o.node);
    o.node = enginetest::addDirectionalLight(s, Vec3(-to.x, -to.y, -to.z), 6.0f);
    o.desc.type = LightType::Directional;
    o.desc.colour = Colour(1.0f, 1.0f, 1.0f);
    o.desc.intensity = float(6.0 / kPi);
    o.desc.castShadows = true;
    return o.node && s->setLight(o.node, o.desc);
}
bool contact(Engine *e, Stage &g, bool on, Image &img)
{
    SunContactDesc sc;
    sc.enabled = on;
    sc.resolution = SunContactResolution::Full;
    g.s->setSunContact(sc);
    run(e, 5);
    return g.view->readPixels(img) && img.width == 2u * kSide && img.height == kSide;
}
/// By pixel: 2 the contact ray darkened it, 1 lit, 0 under a tenth of the brightest pixel's light without the ray either (the surface all
/// but along the sun's own ray: the head of this file).
std::vector<char> seen(const Image &off, const Image &on)
{
    std::vector<char> v(size_t(off.width) * off.height, 0);
    const auto light = [](int code) { const double c = code / 255.0; return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    int most = 0;
    for (size_t i = 0; i < v.size(); ++i) most = std::max(most, int(off.rgba[i * 4u + 1u]));
    for (size_t i = 0; i < v.size(); ++i) {
        const int a = off.rgba[i * 4u + 1u], b = on.rgba[i * 4u + 1u];
        v[i] = light(a) < 0.1 * light(most) ? 0 : b + 1 < a ? 2 : 1;
    }
    return v;
}
/// The pixels of `what` with nothing else within `wide` pixels of them in their eye.
std::vector<char> inside(const std::vector<char> &v, char what, int wide)
{
    std::vector<char> o(v.size());
    for (size_t i = 0; i < v.size(); ++i) o[i] = v[i] == what;
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<char> was = o;
        for (size_t i = 0; i < v.size(); ++i) {
            const int x = int(i % (2u * kSide)), y = int(i / (2u * kSide)), from = x / int(kSide) * int(kSide);
            for (int k = -wide; k <= wide && o[i]; ++k) {
                const int px = pass ? x : x + k, py = pass ? y + k : y;
                o[i] = px >= from && px < from + int(kSide) && py >= 0 && py < int(kSide) && was[size_t(py) * 2u * kSide + size_t(px)];
            }
        }
    }
    return o;
}
size_t count(const std::vector<char> &v, char what, int eye)
{
    size_t n = 0;
    for (size_t i = 0; i < v.size(); ++i) n += v[i] == what && int(i % (2u * kSide) / kSide) == eye;
    return n;
}

bool tiltedPart(Engine *e)
{
    double deep = 0.0;
    const MeshData d = tilted(deep);
    Stage g;
    if (!stage(e, g, d)) return false;
    g.s->setPixelTolerance(float(budget(d, 0)));
    g.s->setAtomDrawEnabled(false);   // (the visibility buffer draws a mesh without clusters at level 0: test_sun_contact_acne.cpp)
    enginetest::declareRoutes(g.view, g.s, enginetest::Routes(), "gi.origin_past_back");   // (the sun and its ray alone)
    Suns s;
    size_t lit[2] = {}, dark[2] = {}, control = 0;
    for (int k = 0; k < 4; ++k) {
        const double az = 0.7 + k * kPi / 2.0;
        if (!sun(g.s, s, Vec3(float(std::cos(az) * 0.94), float(std::sin(az) * 0.94), 0.34f))) return false;
        Image off, on;
        if (!contact(e, g, false, off) || !contact(e, g, true, on)) return false;
        for (int eye = 0; eye < 2; ++eye) {
            lit[eye] += count(seen(off, on), 1, eye);
            dark[eye] += count(seen(off, on), 2, eye);
        }
        if (k == 0) {
            e->setArm("rays.originCut", 0.0);
            if (!contact(e, g, true, on)) return false;
            e->setArm("rays.originCut", 1.0);
            control = count(seen(off, on), 2, 0) + count(seen(off, on), 2, 1);
        }
    }
    const SunContactStatus st = g.s->published().sunContact;
    check(st.on && st.running, "the contact job ran");
    for (int eye = 0; eye < 2; ++eye)
        std::printf("LAW origin_past_back.tilted.%s %zu <= 0 (pixels the contact darkens; %zu lit; the level lies %.3f m inside)\n", eye ? "right" : "left",
                    dark[eye], lit[eye], deep);
    check(dark[0] == 0u && dark[1] == 0u && lit[0] > 50000u && lit[1] > 50000u, "no ray of a tilted facet stays inside the convex body");
    std::printf("   with the drawn bound off %zu pixels are dark\n", control);
    check(control > 1000u, "THE CONTROL: the view drew the tilted level");
    close(e, g);
    return true;
}

bool shellPart(Engine *e, const MeshData &d)
{
    Stage g;
    constexpr int kNear = 14;   // (the third level's bound, 44 mm, at the nearest surface: a shadow's own edge moves by as much)
    if (!stage(e, g, d)) return false;
    Suns s;
    size_t dots[2] = {}, through[2] = {}, edge[2][2] = {}, both[2] = {}, drawn = 0;
    const size_t levels = std::min<size_t>(d.lodBounds.size(), 3u);
    for (int k = 0; k < 6; ++k) {
        const double az = 0.4 + k * kPi / 3.0;
        if (!sun(g.s, s, Vec3(float(std::cos(az) * 0.94), float(std::sin(az) * 0.94), 0.34f))) return false;
        g.s->setPixelTolerance(1e-4f);
        Image off, on;
        if (!contact(e, g, false, off) || !contact(e, g, true, on)) return false;
        const std::vector<char> truth = seen(off, on), lit0 = inside(truth, 1, kNear), dark0 = inside(truth, 2, kNear);
        for (size_t level = 0; level < levels; ++level) {
            g.s->setPixelTolerance(float(budget(d, level)));
            Image offL, onL;
            if (!contact(e, g, false, offL) || !contact(e, g, true, onL)) return false;
            size_t other = 0;
            for (size_t i = 0; i < off.rgba.size(); i += 4u) other += std::abs(int(offL.rgba[i + 1u]) - int(off.rgba[i + 1u])) > 1;
            drawn += other > 1000u;
            const std::vector<char> now = seen(offL, onL);
            for (size_t i = 0; i < now.size(); ++i) {
                const int eye = int(i % (2u * kSide) / kSide);
                if (!now[i] || !truth[i]) continue;
                ++both[eye];
                dots[eye] += now[i] == 2 && lit0[i];
                through[eye] += now[i] == 1 && dark0[i];
                edge[eye][now[i] == 1] += now[i] != truth[i];
            }
        }
    }
    std::printf("   %zu of %zu pictures of a level differ from level 0's\n", drawn, 6u * levels);
    check(drawn == 6u * levels && both[0] > 100000u && both[1] > 100000u, "the shell's levels are drawn, and seen by both eyes");
    for (int eye = 0; eye < 2; ++eye)
        std::printf("PRINTED, NOT JUDGED origin_past_back.shell.%s dark where level 0 is lit %zu (%.4f %%), lit where level 0 is shaded %zu (%.4f %%), each all about within %d pixels; %zu and %zu by the pixel alone; of %zu pixels at %zu levels, 6 suns\n",
                    eye ? "right" : "left", dots[eye], 100.0 * double(dots[eye]) / double(both[eye]), through[eye],
                    100.0 * double(through[eye]) / double(both[eye]), kNear, edge[eye][0], edge[eye][1], both[eye], levels);
    close(e, g);
    return true;
}
}   // namespace

int main()
{
    clusterfix::Fixture box6, shell;
    const bool baked = clusterfix::bake(box6, clusterfix::meshFromShell(boxes()), "boxes") &&
                       clusterfix::bake(shell, clusterfix::meshFromShell(enginetest::proceduralShell(4936)), "shell-4936");
    check(baked && !box6.data.lodBounds.empty() && !shell.data.lodBounds.empty(), "the two bodies bake to levels");
    if (failures) { std::printf("gi.origin_past_back: FAILED (%d)\n", failures); return 1; }
    for (const auto *f : { &box6, &shell }) {
        std::printf("   %s: %zu triangles; levels' bounds", f->name.c_str(), f->triangles);
        for (size_t k = 0; k < f->data.lodBounds.size(); ++k) std::printf(" %.4f (%zu)", double(f->data.lodBounds[k]), f->data.lodIndices[k].size() / 3u);
        std::printf("\n");
    }
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-origin-past-back-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    run(e, 1);
    check(gatherPart(e, box6.data, 0, "boxes", true), "the boxes' rays are read");
    check(gatherPart(e, shell.data, 0, "shell", false), "the shell's rays are read");
    check(tiltedPart(e), "the tilted sphere is read");
    check(shellPart(e, shell.data), "the shell's suns are read");
    std::printf("\ngi.origin_past_back: %s (%d failures, %d frames)\n", failures ? "FAILED" : "PASSED", failures, frames);
    return failures ? 1 : 0;
}
