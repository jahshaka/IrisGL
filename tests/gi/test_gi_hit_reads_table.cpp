// gi.hit_reads_table (PHOTON-REBUILD P3) - A RAY's HIT READS THE MATERIAL THE RASTER SHADES WITH: jah_photon_material.glsl,
// the text the new module's rays decode a hit by, asked by one ray a question (Scene::hitMaterials) over quads whose
// materials say who they are.
// THE LAWS:
//   (1) THE ROW: the card's decode of a material's row is the host's (decodeMaterialRow, through materialTableParity), field
//       for field and bit for bit: both sides do one multiply a field on the same words. (The pre-multiplied modes divide;
//       only panes have them, and no ray commits a hit on a pane.)
//   (2) THE TEXEL: at a ray of no width through a texel's centre of a 1024-texel map, that texel's code. The map's green and
//       blue name its column and row (mod 256), its red is a checker. The bar 255 x 4u: the albedo's round trip through the
//       record (x 1/pi, x pi) and the map's own c / 255, half a rounding each; the filter's weights have 8 bits, and the
//       uv's error, 2^-13 of a texel, rounds to none.
//   (3) THE LEVEL: a cone of half angle c at distance t square on a quad of side L, whose uv goes 0 to 1, covers
//       2 t tan c / L of the map: the level's log2 of it, within 2^-10 (float logs).
//   (4) THE TANGENT: a flat normal map tilts the normal along the vertex tangent T and B = cross( N, T ) w.
//   (5) UNLIT: the colour times its map, emitted; nothing reflected.
//   (6) NO SAMPLE: a material whose map is not written in the bound set refuses every hit on it, each one counted; the other
//       materials' hits stand.
//   (7) THE CUT-OUT AND THE SHEET's BACK: a ray passes a hole; at a solid texel it reads that texel from both sides, and N
//       stands on the ray's side.
//   (8) THE ADDRESS MODE: a 16-texel map laid from -1 to 2 each way, read at 64 texels' centres in each of the four modes: the texel
//       Vulkan's own rule names (wrap i mod 16, clamp to 0 .. 15, mirror -1 - i and 31 - i, border black outside), within (2)'s bar; the mode
//       moved on a live material is read moved; and a clamped cut-out passes a ray where the clamped texel is a hole.
// A CONTROL: the plain quad's texel is not its neighbour's (a comparison that can fail).
// RED ONCE (spikes/photon-rewrite/red-once/gi.hit_reads_table.txt): the written mask not asked (law 6 alone fails), and the
// tangent's handedness dropped (law 4 alone fails); (8) every map read through the wrap sampler, and the mask wrapped (law 8 alone fails).
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/Materials.h"
#include "../support/enginetesthelpers.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace jahshaka::engine;

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("ok:   "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    else { std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); ++failures; } std::fflush(stdout); } while (0)

namespace {

constexpr int kSide = 1024;
constexpr double kU = 1.0 / 16777216.0;

int finish()
{
    std::printf(failures ? "gi.hit_reads_table: FAILED (%d)\n" : "gi.hit_reads_table: PASSED\n", failures);
    std::fflush(stdout);
    return failures ? 1 : 0;
}

/// A quad of side 1 facing up, uv 0 to 1 along x and z, its tangent +x with handedness `w`.
MeshData quad(float w)
{
    MeshData d;
    d.positions = {-0.5f, 0, -0.5f, 0.5f, 0, -0.5f, 0.5f, 0, 0.5f, -0.5f, 0, 0.5f};
    d.normals = {0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0};
    d.uvs = {0, 0, 1, 0, 1, 1, 0, 1};
    d.tangents = {1, 0, 0, w, 1, 0, 0, w, 1, 0, 0, w, 1, 0, 0, w};
    d.indices = {0, 2, 1, 0, 3, 2};
    return d;
}

int code(int i, int j, int c) { return c == 0 ? ((i ^ j) & 1) * 255 : c == 1 ? (i & 255) : (j & 255); }

/// A ray at texel (i, j) of a map of `side` texels on the quad at `x`: from above, or from below.
HitMaterialAsk ask(float x, int i, int j, int side, float cone = 0.0f, bool below = false)
{
    HitMaterialAsk a;
    a.from[0] = x - 0.5f + (float(i) + 0.5f) / float(side);
    a.from[1] = below ? -1.0f : 1.0f;
    a.from[2] = -0.5f + (float(j) + 0.5f) / float(side);
    a.dir[1] = below ? 1.0f : -1.0f;
    a.cone = cone;
    a.reach = 10.0f;
    return a;
}

/// The fields of two decodes that differ in any bit.
int differ(const char *who, const MaterialRowFields &a, const MaterialRowFields &b)
{
    int n = 0;
    const auto cmp = [&](const char *what, float x, float y) {
        if (std::memcmp(&x, &y, sizeof x) == 0) return;
        ++n;
        std::printf("    %s: %s card %.9g host %.9g\n", who, what, double(x), double(y));
    };
    for (int c = 0; c < 3; ++c) {
        cmp("albedo", a.albedo[c], b.albedo[c]);
        cmp("f0", a.f0[c], b.f0[c]);
        cmp("specular", a.specular[c], b.specular[c]);
        cmp("emissive", a.emissive[c], b.emissive[c]);
    }
    cmp("metalness", a.metalness, b.metalness);
    cmp("roughness", a.roughness, b.roughness);
    cmp("normal weight", a.normalMapWeight, b.normalMapWeight);
    cmp("alpha cutoff", a.alphaCutoff, b.alphaCutoff);
    for (int c = 0; c < 2; ++c) {
        cmp("uv scale", a.uvScale[c], b.uvScale[c]);
        cmp("uv bias", a.uvBias[c], b.uvBias[c]);
    }
    cmp("uv cos", a.uvCos, b.uvCos);
    cmp("uv sin", a.uvSin, b.uvSin);
    cmp("cutout", a.cutout, b.cutout);
    cmp("lightmap", a.emissiveAsLightmap, b.emissiveAsLightmap);
    cmp("maps", float(a.baseMaps), float(b.baseMaps));
    cmp("maps in the set", float(a.baseMapsInSet), float(b.baseMapsInSet));
    return n;
}

}   // namespace

int main()
{
    std::printf("== gi.hit_reads_table: a ray's hit reads the material the raster shades with\n");
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-hit-reads-table-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); ++failures; return finish(); }
    Engine *e = engine.get();
    View *view = e->createOffscreenView("hit-table", 64u, 64u, Colour(0, 0, 0), OffscreenContract::Live);
    if (!view) { std::printf("FAIL: the view: %s\n", e->lastError().c_str()); ++failures; return finish(); }
    Scene *scene = e->createScene("hit-table");
    view->setScene(scene);
    enginetest::declareRoutes(view, scene, enginetest::Routes(), "gi.hit_reads_table's view");

    std::vector<unsigned char> px(size_t(kSide) * kSide * 4u, 255u);
    for (int j = 0; j < kSide; ++j)
        for (int i = 0; i < kSide; ++i)
            for (int c = 0; c < 3; ++c) px[(size_t(j) * kSide + i) * 4u + c] = (unsigned char)code(i, j, c);
    const TextureId map = scene->createTexture(kSide, kSide, px.data(), false);
    // the cut-out's: 64 texels, solid where the column's bit 3 is clear, its colour its place
    std::vector<unsigned char> hp(64u * 64u * 4u);
    for (int j = 0; j < 64; ++j)
        for (int i = 0; i < 64; ++i) {
            unsigned char *p = &hp[(size_t(j) * 64u + i) * 4u];
            p[0] = (unsigned char)(i * 4); p[1] = (unsigned char)(j * 4); p[2] = 77; p[3] = (i & 8) ? 0 : 255;
        }
    const TextureId holes = scene->createTexture(64u, 64u, hp.data(), false);
    // the tilt: x and y both non-zero and unlike, so a lost axis or sign shows
    std::vector<unsigned char> np(8u * 8u * 4u, 255u);
    for (size_t i = 0; i < 64u; ++i) { np[i * 4u] = 204; np[i * 4u + 1u] = 166; }
    const TextureId tilt = scene->createTexture(8u, 8u, np.data(), false);
    CHECK(map && holes && tilt, "the three maps (%s)", e->lastError().c_str());

    // (8)'s: a texel says its place
    std::vector<unsigned char> sp(16u * 16u * 4u, 255u);
    for (int j = 0; j < 16; ++j)
        for (int i = 0; i < 16; ++i) { unsigned char *s = &sp[(size_t(j) * 16u + i) * 4u]; s[0] = (unsigned char)(i * 15 + 20); s[1] = (unsigned char)(j * 15 + 20); s[2] = 99; }
    const TextureId small = scene->createTexture(16u, 16u, sp.data(), false);

    enum { Plain, Other, Metal, Fresnel, Tilted, Turned, UnlitMap, Sheet, Wrap, Clamp, Mirror, Border, ClampSheet, Count };
    const char *const name[Count] = {"textured", "textured, its own map", "metal, uv transform", "fresnel, emissive",
                                     "normal map", "normal map, w -1", "unlit", "cut-out sheet", "wrap", "clamp", "mirror",
                                     "border", "clamped cut-out"};
    PbrParams p[Count];
    for (PbrParams &q : p) { q.albedo = Colour(1, 1, 1); q.metalness = 0.0f; q.roughness = 0.5f; }
    p[Metal].metalness = 0.7f; p[Metal].albedo = Colour(0.3f, 0.6f, 0.9f); p[Metal].roughness = 0.2f;
    p[Metal].uvScale[0] = 2.0f; p[Metal].uvScale[1] = 3.0f; p[Metal].uvOffset[0] = 0.25f; p[Metal].uvRotation = 30.0f;
    p[Fresnel].workflow = PbrParams::Workflow::SpecularAsFresnel;
    p[Fresnel].useFresnelColour = p[Fresnel].separateFresnel = true;
    p[Fresnel].fresnelColour = Colour(0.05f, 0.07f, 0.09f);
    p[Fresnel].specularColour = Colour(0.9f, 0.8f, 0.7f);
    p[Fresnel].emissive = Colour(2.0f, 1.0f, 0.5f);
    p[UnlitMap].shadingModel = ShadingModel::Unlit;
    p[UnlitMap].albedo = Colour(0.5f, 0.25f, 0.75f);
    p[UnlitMap].emissive = Colour(3, 3, 3);   // (not shown)
    p[Sheet].alphaMode = PbrAlphaMode::Cutout; p[Sheet].alphaCutoff = 0.5f;
    for (int k = Wrap; k < Count; ++k) {
        p[k].uvScale[0] = p[k].uvScale[1] = 3.0f;
        p[k].uvOffset[0] = p[k].uvOffset[1] = -1.0f;
        p[k].address[size_t(PbrTextureSlot::Albedo)] = k == ClampSheet ? PbrParams::AddressMode::Clamp : PbrParams::AddressMode(k - Wrap);
    }
    p[ClampSheet].alphaMode = PbrAlphaMode::Cutout; p[ClampSheet].alphaCutoff = 0.5f;
    // (its own array: `Other`'s texture is outside Ogre's pools, so withholding one material's map withholds no other's)
    const TextureId second = scene->createTexture(kSide, kSide, px.data(), false);
    MaterialId id[Count] = {};
    bool up = second != 0;
    for (int k = 0; k < Count; ++k) {
        id[k] = scene->createPbrMaterial(p[k]);
        const NodeId node = scene->createNode();
        const MeshId mesh = scene->createMesh(quad(k == Turned ? -1.0f : 1.0f));
        up = up && id[k] && scene->attachMesh(node, mesh, id[k]);
        scene->setNodeTransform(node, Vec3{2.0f * float(k), 0, 0}, Quat(), Vec3{1, 1, 1});
        if (k == Sheet) scene->setNodeFaceCull(node, FaceCull::TwoSided);
    }
    up = up && scene->setPbrTexture(id[Plain], PbrTextureSlot::Albedo, map) &&
         scene->setPbrTexture(id[Other], PbrTextureSlot::Albedo, second) &&
         scene->setPbrTexture(id[UnlitMap], PbrTextureSlot::Albedo, second) &&
         scene->setPbrTexture(id[Sheet], PbrTextureSlot::Albedo, holes) &&
         scene->setPbrTexture(id[Tilted], PbrTextureSlot::Normal, tilt) &&
         scene->setPbrTexture(id[Turned], PbrTextureSlot::Normal, tilt) &&
         scene->setPbrTexture(id[ClampSheet], PbrTextureSlot::Albedo, holes);
    for (int k = Wrap; k <= Border; ++k) up = up && small && scene->setPbrTexture(id[k], PbrTextureSlot::Albedo, small);
    CHECK(up, "the quads and their materials (%s)", e->lastError().c_str());

    // THE QUESTIONS: 64 texels a textured quad, spread over it; one ray on each of the others; the sheet from both sides
    std::vector<HitMaterialAsk> q;
    std::vector<std::pair<int, int>> at;
    for (int k = 0; k < 64; ++k) at.emplace_back((k * 397 + 11) % kSide, (k * 613 + 5) % kSide);
    const auto X = [](int k) { return 2.0f * float(k); };
    for (int k : {int(Plain), int(Other), int(UnlitMap)})
        for (const auto &t : at) q.push_back(ask(X(k), t.first, t.second, kSide));
    const size_t others = q.size();
    for (int k : {int(Metal), int(Fresnel), int(Tilted), int(Turned)}) q.push_back(ask(X(k), 300, 700, kSide));
    const size_t wide = q.size();
    constexpr float kCone = 0.2507f;
    q.push_back(ask(X(Plain), 512, 300, kSide, kCone));
    const size_t sheet = q.size();
    for (const auto &t : at)
        for (bool below : {false, true}) q.push_back(ask(X(Sheet), t.first % 64, t.second % 64, 64, 0.0f, below));

    const size_t modes = q.size();
    for (int k = Wrap; k <= Border; ++k)
        for (const auto &t : at) q.push_back(ask(X(k), t.first % 48, t.second % 48, 48));
    const size_t clamped = q.size();
    for (const auto &t : at) q.push_back(ask(X(ClampSheet), t.first % 192, t.second % 192, 192));

    // A BOUNDED SETTLE: the structure, the tables, and the cut-out's mask (pending, it lets every ray through)
    std::vector<HitMaterialAnswer> a;
    unsigned refused = 0u, frames = 0u;
    bool ready = false;
    constexpr unsigned kMost = 24u;
    while (frames < kMost && !ready) {
        enginetest::frames(e, 1);
        ++frames;
        ready = scene->hitMaterials(q, 0, a, refused);
        for (size_t i = 0; ready && i < q.size(); ++i) ready = (i >= sheet && i < modes) || i >= clamped || a[i].hit;
        bool any = false, edge = false;
        for (size_t i = sheet; ready && i < modes; ++i) any = any || a[i].hit;
        for (size_t i = clamped; ready && i < q.size(); ++i) edge = edge || a[i].hit;
        ready = ready && any && edge && refused == 0u;
    }
    CHECK(ready, "every quad answers after %u frame(s), none refused (%u; bound %u; %s)", frames, refused, kMost,
          e->lastError().c_str());
    if (!ready || a.size() != q.size()) { engine.reset(); return finish(); }

    // (1) the row
    const size_t rayOf[Count] = {0, 64, others, others + 1, others + 2, others + 3, 128, sheet, modes, modes + 64, modes + 128, modes + 192, clamped};
    for (int k = 0; k < Count; ++k) {
        MaterialRowFields host, reference;
        const bool read = scene->materialTableParity(id[k], host, reference);
        size_t r = rayOf[k];
        while ((k == Sheet || k == ClampSheet) && r + 1 < q.size() && !a[r].hit) ++r;
        const int n = read ? differ(name[k], a[r].row, host) : -1;
        CHECK(n == 0, "(1) %s: the card's decode is the host's on every field (%d off)", name[k], n);
    }

    // (2) the texel, (5) the unlit
    const double bar = 255.0 * 4.0 * kU;
    double worst[3] = {}, emitted = 0.0, reflected = 0.0, control = 0.0;
    const float *const tint = &p[UnlitMap].albedo.r;
    for (size_t t = 0; t < at.size(); ++t)
        for (int c = 0; c < 3; ++c) {
            const int want = code(at[t].first, at[t].second, c);
            worst[0] = std::max(worst[0], std::fabs(255.0 * double(a[t].albedo[c]) - want));
            worst[1] = std::max(worst[1], std::fabs(255.0 * double(a[64 + t].albedo[c]) - want));
            const HitMaterialAnswer &u = a[128 + t];
            emitted = std::max(emitted, std::fabs(255.0 * double(u.emissive[c]) - double(tint[c]) * want));
            reflected = std::max({reflected, double(u.albedo[c]), double(u.row.f0[c]), double(u.row.specular[c])});
            control = std::max(control, std::fabs(255.0 * double(a[t].albedo[c]) - code(at[t].first + 1, at[t].second, c)));
        }
    CHECK(worst[0] <= bar && worst[1] <= bar, "(2) LAW hit_table.texel %.3g and %.3g of a code <= %.3g, 64 texels each of two maps",
          worst[0], worst[1], bar);
    CHECK(control > 200.0, "control: against the next texel %.3g codes", control);
    CHECK(emitted <= bar && reflected == 0.0, "(5) LAW hit_table.unlit emits its colour x its map within %.3g of a code <= %.3g, reflects %.3g = 0",
          emitted, bar, reflected);

    // (3) the level
    const double level = std::log2(2.0 * std::tan(double(kCone)));
    CHECK(std::fabs(double(a[wide].lod) - level) <= 1.0 / 1024.0, "(3) LAW hit_table.level %.5f, the cone's %.5f", double(a[wide].lod), level);

    // (4) the tangent: N = +y, T = +x, B = cross( N, T ) w = -z w
    for (int k : {int(Tilted), int(Turned)}) {
        const HitMaterialAnswer &r = a[rayOf[k]];
        const double x = 2.0 * 204.0 / 255.0 - 1.0, y = 2.0 * 166.0 / 255.0 - 1.0, z = std::sqrt(1.0 - x * x - y * y);
        const double want[3] = {x, z, k == Turned ? y : -y};
        double off = 0.0;
        for (int c = 0; c < 3; ++c) off = std::max(off, std::fabs(double(r.normal[c]) - want[c]));
        CHECK(off <= 16.0 * kU, "(4) LAW hit_table.tangent %s: N (%.5f %.5f %.5f) off %.3g <= %.3g", name[k], double(r.normal[0]),
              double(r.normal[1]), double(r.normal[2]), off, 16.0 * kU);
    }

    // (7) the cut-out, both sides
    int solid = 0, wrongHole = 0, wrongSide = 0;
    double texel = 0.0;
    for (size_t t = 0; t < at.size(); ++t)
        for (int side = 0; side < 2; ++side) {
            const int i = at[t].first % 64, j = at[t].second % 64;
            const HitMaterialAnswer &r = a[sheet + 2 * t + side];
            if (r.hit != !(i & 8)) { ++wrongHole; continue; }
            if (!r.hit) continue;
            ++solid;
            wrongSide += r.normal[1] == (side ? -1.0f : 1.0f) && r.facing[1] == (side ? -1.0f : 1.0f) ? 0 : 1;
            const int want[3] = {i * 4, j * 4, 77};
            for (int c = 0; c < 3; ++c) texel = std::max(texel, std::fabs(255.0 * double(r.albedo[c]) - want[c]));
        }
    CHECK(solid > 0 && wrongHole == 0 && wrongSide == 0 && texel <= bar,
          "(7) LAW hit_table.cutout %d solid answers, %d wrong at a hole, %d with N on the wrong side, the texel within %.3g of a code <= %.3g",
          solid, wrongHole, wrongSide, texel, bar);

    // (8) the address mode
    const auto texelOf = [](int i, int n, int mode) {   // (i from -n to 2 n - 1; -1 the border)
        return mode == 0 ? (i + n) % n : mode == 1 ? std::min(std::max(i, 0), n - 1) : mode == 2 ? (i < 0 ? -1 - i : i >= n ? 2 * n - 1 - i : i)
               : i < 0 || i >= n ? -1 : i;
    };
    const auto offOf = [&](const std::vector<HitMaterialAnswer> &x, int k, int mode) {
        double off = 0.0;
        for (size_t t = 0; t < at.size(); ++t) {
            const HitMaterialAnswer &r = x[modes + 64u * size_t(k - Wrap) + t];
            const int i = texelOf(at[t].first % 48 - 16, 16, mode), j = texelOf(at[t].second % 48 - 16, 16, mode);
            const bool out = i < 0 || j < 0;
            const int want[3] = {out ? 0 : i * 15 + 20, out ? 0 : j * 15 + 20, out ? 0 : 99};
            for (int c = 0; c < 3; ++c) off = std::max(off, std::fabs(255.0 * double(r.albedo[c]) - want[c]));
        }
        return off;
    };
    for (int k = Wrap; k <= Border; ++k) {
        const double off = offOf(a, k, k - Wrap);
        CHECK(off <= bar, "(8) LAW hit_table.address %s: within %.3g of a code <= %.3g", name[k], off, bar);
    }
    CHECK(offOf(a, Wrap, 1) > 10.0 && offOf(a, Mirror, 0) > 10.0, "control: the modes read other texels");
    int edges = 0, edgeWrong = 0;
    for (size_t t = 0; t < at.size(); ++t) {
        const bool solidThere = !(texelOf(at[t].first % 192 - 64, 64, 1) & 8);
        edges += solidThere;
        edgeWrong += a[clamped + t].hit != solidThere;
    }
    CHECK(edges > 0 && edges < 64 && edgeWrong == 0, "(8) LAW hit_table.address_mask: %d of 64 rays wrong at a clamped cut-out (%d solid)", edgeWrong, edges);
    p[Clamp].address[size_t(PbrTextureSlot::Albedo)] = PbrParams::AddressMode::Mirror;
    std::vector<HitMaterialAnswer> moved;
    unsigned none = 0u;
    bool live = scene->setPbrMaterial(id[Clamp], p[Clamp]);
    enginetest::frames(e, 2);
    live = live && scene->hitMaterials(q, 0, moved, none) && moved.size() == q.size();
    CHECK(live && offOf(moved, Clamp, 2) <= bar, "(8) LAW hit_table.address_moved: the clamp made a mirror is read mirrored");

    // (6) no sample
    std::vector<HitMaterialAnswer> w;
    unsigned counted = 0u;
    const bool ran = scene->hitMaterials(q, id[Plain], w, counted);
    unsigned plain = 0u, elsewhere = 0u, dropped = 0u;
    for (size_t i = 0; ran && i < q.size(); ++i) {
        const bool own = i < 64u || i == wide;
        plain += own && w[i].hit && w[i].refused;
        elsewhere += !own && w[i].refused;
        dropped += w[i].hit != a[i].hit;
    }
    CHECK(ran && plain == 65u && counted == 65u && elsewhere == 0u && dropped == 0u,
          "(6) LAW hit_table.no_sample %u of 65 hits refused, %u counted, %u elsewhere, %u hits changed (%s)", plain, counted,
          elsewhere, dropped, e->lastError().c_str());
    engine.reset();
    return finish();
}
