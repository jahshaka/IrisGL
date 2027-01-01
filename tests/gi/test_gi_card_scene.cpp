// gi.card_scene - THE CARDS' LIGHT IS THE SCENE's OWN (the arm photon.module; the lead repo's
// spikes/photon-rewrite/LEAD-RULINGS-P2-PREFLIGHT.md, 5): what the voxel rows gi.voxel_casters.*, gi.light_order and
// gi.soft_mover_ghost hold of the voxel store, held of the cards, and the open fraction beside a still caster that moved. The
// voxel rows die with the voxels. What is read is the floor's cards at the points of a grid (Scene::readCardAt): their direct
// light (`radiance`, alone at this arm), their bounce and its standard error, their open fraction.
//   object    what casts in the raster sun casts on the cards and nothing else: a floor of one normal and one albedo under a sun
//             has ONE direct light, so under a slab that casts no shadow it is the open floor's (>= 0.98 of it), and under one
//             that casts it is 0 (<= 0.02).
//   light     the same floor, the sun's castShadows off: both patches the open floor's.
//   order     60 lamps of one rank, more than a card's table of 48, between pillars: which 48 have a visibility of their own is the
//             tie's, broken by the world. Created in one order and then in the reverse, the floor's direct light is the same, bit
//             for bit.
//   ghost     a still door in a sunlit court is made Movable and slid 1.6 m open. At rest the floor is A FRESH SCENE's, made with the
//             door where it ended (the GI off and on again is no oracle: the cards outlive it): (1) its direct light and its open fraction within one store step at every point, (2)
//             its bounce within 3 of the two means' standard error, over the closed door's footprint and over the whole grid.
//             CONTROL: the closed door's floor is neither.
//   open_lamp a still block standing on the floor is moved to another place, no sun in the scene; the texels it covered open, those
//             it covers now close: at rest the floor's open fraction is a fresh scene's at every point (one 8-bit step), its direct
//             light too, and no card but the block's own was captured again (the re-trace, not a re-capture, did it).
//             CONTROL: the block covered texels of the grid in both places.
//   open_sun  the same under a sun alone.
//   buried    THE FRAME's BUDGET UNDER WORK THAT NEVER ENDS: fins stand deep in a closed block, a rod in it moves through them all on
//             every frame, and a plate slides over them under the sun: each frame owes their large cards the still trace, the open
//             fraction again (where no sub-point is open: the dearest texels) and the mover's trace, several frames' worth of T.
//             (1) what a frame's budget charged is traced on it: no card paid for its sun trace and got none. (2) A frame's calls, as
//             the GPU counted them, are at most T + 16 x the texels judged on it (24 calls at the dearest against 8 charged). (3) Any 8
//             frames' are at most 8 T + the worst of those excesses x THE LAG, the frames until a count reaches the schedule, which
//             takes what was spent past the charge from the direct work that follows (CardSchedule.h kCountLag, kOpenExcess).
//             CONTROL: cards waited for both traces on every frame of motion, the texels were dear (over 16 calls each), and every
//             frame was counted.
//   image     A POLISHED WALL SENDS ON ITS IMAGE, not the mean of what it gathers. A plate faces the wall with its back to a dark
//             receiver, which sees the plate's light only in the wall (a metal of F0 1, roughness 0.1: narrower than a ray's floor).
//             THE CLOSED FORM: the receiver's gathered light is that of the plate's mirror image, L x the integral of cos cos' /
//             (pi r^2) over it. On the receiver's near half and its far half the mean is that within 3 SE, the store's rounding and
//             1 % (read where the whole image is seen: past x = 1.16 the plate's dark underside hides its top; the plate's own 4 % lobe lit by its image, 0.04 x 0.17 of its light). A wall that sends its reflection alike in
//             every direction reads 1.02 of it on the near half and 0.72 on the far one.
//   back      THE BACK OF A ONE-SIDED SURFACE CARRIES NO LIGHT and is no uncarded hit. Two glowing sheets, one-sided, over two dark
//             receivers, a dark wall between, no higher than they (the one that shines up lights nothing): the sheet that faces its receiver lights it, L x the integral of cos cos' / (pi r^2)
//             (the mean over its middle within 3 SE, the store's rounding and 1 %); under the one that turns its back the receiver
//             holds 0 at every point, exact, rays met that back, and no ray of the scene hit without a valid card.
//   area      A GLOSSY SURFACE SENDS ON AN AREA LIGHT BY ITS LOBE. A rectangle of radiance I lights a metal plane (F0 1, roughness 0.6:
//             wider than a ray's floor, so the lobe is read as it is) from above, no occluder between; over the light, behind its dark
//             side, a black receiver looks down at the plane. Nothing else gives light and a metal has no diffuse part, so what the
//             receiver gathers is the plane's lobe of the light alone. THE CLOSED FORM, by midpoint quadrature over the receiver, the
//             plane and the rectangle (reference/lobe.h's GGX, never the shader's text): the mean over the plane's cosine-weighted
//             solid angle of L = the integral of I f( l, v ) cos cos' / d^2 over the rectangle. The mean over the receiver's middle is
//             that within 3 SE, the store's rounding and 1 % (the roughness' 8-bit step and the quadrature).
//   area_narrow  ...AND BY ITS TRUE LOBE WHERE THAT IS NARROWER THAN THE RAY. `area` with a strip of plane at roughness 0.3, under a card ray's
//             floor, about the receiver's mirror point, and a smaller rectangle (the floored lobe brings 0.82 of this light; an endless
//             plane would give back from elsewhere what it spreads): the ray is continued by a draw of the lobe, which meets the rectangle or not. The same closed form at the same bar
//             (its quadrature finer). Red once: the arm hit.areaFloored, the lobe asked from the light's side at the floor.
//   areas     ...AND BY WHAT IT SEES OF SEVERAL. The same rectangle cut into five lights of the same radiance, a sheet 0.1 m under them, its
//             black face down, hiding those (and the part of one) at x < 0; the plane a strip (roughness 0.45, still over a card ray's floor)
//             whose mirror directions end on the hidden half. THE CLOSED FORM is `area`'s over the pairs of points the sheet's edge leaves
//             in sight. A card's stored visibility, one average over all its lights, would send on 1.37 times it (the same quadrature);
//             the two exact and the one drawn at a hit sum to the five.
//   legs      THE TWO LEGS OF A CONTINUED RAY DRAW APART. A black receiver looks down at a narrow plane (metal, roughness 0.3) and sees in
//             it a second surface above (black but for its 4 % lobe, roughness 0.5) that one rectangle under it lights, its dark side to
//             the plane. The first leg draws the plane's lobe, the second a point on the light: the mean of their product is the product
//             of their closed forms where the draws are independent. THE CLOSED FORM, by midpoint quadrature over the receiver, the
//             plane about each pair's mirror point, the second surface and the rectangle: printed beside 3 SE and the store's
//             rounding, and beside the same under the arm hit.legsShared, both legs on one pair of numbers. A MEASURE: the arm moves the mean
//             by less than its noise here, so no law of this line could fail for the legs' sake; it gates that every point is read.
//   pair      (the row gi.feedback_facing_pair) TWO CARDED PLANES FACE EACH OTHER AND FEED EACH OTHER: 1.2 m squares 0.4 m apart, albedo
//             0.9, no specular layer, a black world; the lower emits E. Each reads the other's stored bounce, so what they hold is the
//             fixed point of the pair, B1 = E + rho K B2, B2 = rho K B1, K the integral of cos cos' / (pi r^2) over the other square,
//             solved here by Gauss quadrature (its own error under 0.01 %). (1) Over each plane's middle and over the ring about it
//             the light gathered is K B of the other within 3 SE, the store's rounding, the visits' rest (card_rounds.h) and that error.
//             (2) The emission doubled in play, it is twice that, by the same bars: the end does not depend on the way.
// RED, each verdict once: the lead repo's spikes/photon-rewrite/red-once/gi.card_scene.txt.
// A SESSION (irisgl/tests/support/session.h): one boot, a verdict a scene. Counted in frames.
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/GiCards.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/Lights.h"
#include "jahshaka/engine/Published.h"
#include "jahshaka/engine/Sky.h"
#include "../support/enginetesthelpers.h"
#include "../support/session.h"
#include "card_rounds.h"
#include "reference/lobe.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace jahshaka::engine;

static int failures = 0;
static void check(bool ok, const char *what)
{
    std::printf(ok ? "  ok   %s\n" : "  FAIL %s\n", what);
    if (!ok) ++failures;
}

namespace {
const char *const kVerdicts[] = { "object", "light", "order", "ghost", "open_lamp", "open_sun", "buried", "image", "back", "area", "area_narrow", "areas", "legs", "pair" };
const Colour kGrey(0.6f, 0.6f, 0.6f);
const Vec3 kSun(0.2f, -1.0f, 0.1f);

struct World {
    Engine *e;
    int *frames;
    View *view = nullptr;
    Scene *s = nullptr;
    NodeId floor = 0;

    void run(int n) { enginetest::frames(e, n); *frames += n; }
    bool open(const Vec3 &eye, const Vec3 &target)
    {
        view = e->createOffscreenView("card_scene", 128, 128, Colour(0, 0, 0), OffscreenContract::StillPicture);
        s = e->createScene("card_scene");
        if (!view || !s || !enginetest::requireRays(e, "the cards are traced")) { check(false, "the view, the scene, the rays"); return false; }
        view->setScene(s);
        view->setShadows(true);
        enginetest::testCameraLookAt(view, eye, target);
        floor = box(Vec3(0.0f, -0.2f, 0.0f), Vec3(8.0f, 0.4f, 8.0f), kGrey);
        return floor != 0;
    }
    NodeId box(const Vec3 &at, const Vec3 &size, const Colour &albedo, bool carded = true) { return enginetest::leakroom::addSlab(s, albedo, at, size, carded); }
    /// The GI on, and the cards at rest: none waits, no card arrived or was relit for 30 frames, and,
    /// where the bounce is read, every mean at its cap.
    bool light(bool bounce)
    {
        GiParams gi;
        gi.mode = GiMode::Vct;
        gi.quality = GiQuality::High;
        gi.ddgi = GiToggle::Off;
        gi.cards = true;
        if (!s->setGlobalIllumination(gi)) return false;
        enginetest::declareRoutes(view, s, enginetest::Routes().gather().cards().store().photon(), "gi.card_scene's view");
        e->waitForAsyncShaders();
        return rest(bounce);
    }
    bool rest(bool bounce)
    {
        unsigned long long relights = ~0ull, admitted = ~0ull;
        int quiet = 0;
        for (int f = 0; f < 1200 && quiet < 30; ++f) {
            run(1);
            const CardCacheStatus c = s->published().gi.cards;
            const bool still = c.built && c.cardsResident && !c.queueLength && c.relights == relights && c.admitted == admitted &&
                               (!bounce || c.bounceFramesAtCap);
            relights = c.relights;
            admitted = c.admitted;
            quiet = still ? quiet + 1 : 0;
        }
        return quiet >= 30;
    }
    /// The floor's cards at the points of a grid of `step`; false: a point no lit card holds.
    bool read(std::vector<CardSample> &out, float x0, float z0, float x1, float z1, float step)
    {
        out.clear();
        for (int j = 0; z0 + (float(j) + 0.5f) * step < z1; ++j)
            for (int i = 0; x0 + (float(i) + 0.5f) * step < x1; ++i) {
                CardSample c;
                if (!s->readCardAt(Vec3(x0 + (float(i) + 0.5f) * step, 0.0f, z0 + (float(j) + 0.5f) * step), Vec3(0, 1, 0), c, floor) ||
                    !c.ok || !c.lit) return false;
                out.push_back(c);
            }
        return !out.empty();
    }
    NodeId sun(bool shadows)
    {
        const NodeId n = enginetest::addDirectionalLight(s, kSun, 3.0f);
        LightDesc l;   // (as addDirectionalLight made it)
        l.type = LightType::Directional;
        l.colour = Colour(1.f, 1.f, 1.f);
        l.intensity = 3.0f / 3.14159265358979323846f;
        l.castShadows = shadows;
        return n && s->setLight(n, l) ? n : 0;
    }
    NodeId lamp(const Vec3 &at, float intensity, float range)
    {
        const NodeId n = s->createNode();
        LightDesc l;
        l.type = LightType::Point;
        l.colour = Colour(1.0f, 0.9f, 0.8f);
        l.intensity = intensity;
        l.range = range;
        l.castShadows = true;
        enginetest::setNodePosition(s, n, at);
        return s->setLight(n, l) ? n : 0;
    }
    void close()
    {
        GiParams off;
        off.mode = GiMode::Off;
        if (s) s->setGlobalIllumination(off);
        run(2);
        if (view) { view->setScene(nullptr); failures += enginetest::destroyView(e, view); }
        if (s) e->destroyScene(s);
        view = nullptr;
        s = nullptr;
        run(2);
    }
};

double mean3(const float *c) { return (double(c[0]) + double(c[1]) + double(c[2])) / 3.0; }
double meanDirect(const std::vector<CardSample> &c)
{
    double sum = 0.0;
    for (const CardSample &x : c) sum += mean3(x.radiance);
    return sum / double(std::max<size_t>(c.size(), 1u));
}
/// The points whose direct light is more than one half-float step apart, and whose open fraction is more than one 8-bit step.
void apart(const std::vector<CardSample> &a, const std::vector<CardSample> &b, size_t &light, size_t &opens)
{
    light = opens = a.size() == b.size() ? 0u : a.size() + b.size();
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        bool off = false;
        for (int k = 0; k < 3; ++k)
            off = off || std::fabs(a[i].radiance[k] - b[i].radiance[k]) > std::ldexp(std::max(a[i].radiance[k], b[i].radiance[k]), -10);
        light += off ? 1u : 0u;
        opens += std::fabs(a[i].open - b[i].open) > 1.001f / 255.0f ? 1u : 0u;
    }
}

void casters(World &w, bool sunCasts)
{
    if (!w.open(Vec3(0.0f, 2.5f, 3.5f), Vec3(0.0f, 0.0f, 0.5f))) return;
    const NodeId caster = w.box(Vec3(-1.0f, 0.85f, 0.0f), Vec3(1.2f, 0.1f, 1.2f), kGrey);
    const NodeId other = w.box(Vec3(1.0f, 0.85f, 0.0f), Vec3(1.2f, 0.1f, 1.2f), kGrey);
    w.s->setNodeCastShadow(other, false);
    check(caster && other && w.sun(sunCasts) && w.light(false), "the slabs and the sun are up, the cards at rest");
    // (each patch the shadow's footprint, the slab displaced by 0.8 m x the sun's slope, less 0.3 m; the open floor past both)
    const float sx = 0.8f * kSun.x / -kSun.y, sz = 0.8f * kSun.z / -kSun.y;
    std::vector<CardSample> under, beside, open;
    check(w.read(under, -1.0f + sx - 0.3f, sz - 0.3f, -1.0f + sx + 0.3f, sz + 0.3f, 0.06f) &&
              w.read(beside, 1.0f + sx - 0.3f, sz - 0.3f, 1.0f + sx + 0.3f, sz + 0.3f, 0.06f) &&
              w.read(open, -1.5f, 1.3f, 1.5f, 1.8f, 0.1f) && meanDirect(open) > 0.0, "every patch is read, the open floor lit");
    const double whole = std::max(meanDirect(open), 1e-30), rc = meanDirect(under) / whole, rn = meanDirect(beside) / whole;
    std::printf("   the open floor %.6f; under the caster %.4f of it, under the slab that casts nothing %.4f\n", whole, rc, rn);
    if (sunCasts) check(rc <= 0.02, "control: under the slab that casts the direct light is 0 (<= 0.02 of the open floor's)");
    else check(rc >= 0.98, "a sun that casts no shadow lights the floor under the casting slab (>= 0.98)");
    check(rn >= 0.98, "the slab that casts no shadow takes no light from the floor under it (>= 0.98)");
}

void order(World &w)
{
    if (!w.open(Vec3(0.0f, 2.5f, 3.5f), Vec3(0.0f, 0.0f, 0.0f))) return;
    for (int k = 0; k < 6; ++k) {
        const float a = 6.2831853f * (float(k) + 0.3f) / 6.0f;
        check(w.box(Vec3(1.4f * std::cos(a), 0.5f, 1.4f * std::sin(a)), Vec3(0.3f, 1.0f, 0.3f), kGrey) != 0, "a pillar");
    }
    const int kLamps = 60;
    std::vector<CardSample> read[2];
    unsigned most = 0u, table = 0u;
    for (int turn = 0; turn < 2; ++turn) {
        std::vector<NodeId> lamps;
        for (int i = 0; i < kLamps; ++i) {
            const int k = turn ? kLamps - 1 - i : i;
            const float a = 6.2831853f * float(k) / float(kLamps);
            lamps.push_back(w.lamp(Vec3(2.6f * std::cos(a), 0.7f + 0.05f * float(k % 7), 2.6f * std::sin(a)), 0.2f, 12.0f));
        }
        check(w.light(false) && w.read(read[turn], -2.0f, -2.0f, 2.0f, 2.0f, 0.3f), "the lamps are up, the cards at rest and read");
        most = w.s->published().gi.cards.cardLampsMax;
        if (!read[turn].empty()) table = read[turn][0].lampCount;
        for (NodeId n : lamps) w.s->removeNode(n);
        w.run(2);
    }
    size_t apartFloats = 0u, lit = 0u;
    for (size_t i = 0; i < std::min(read[0].size(), read[1].size()); ++i)
        for (int k = 0; k < 3; ++k) {
            apartFloats += std::memcmp(&read[0][i].radiance[k], &read[1][i].radiance[k], 4) != 0 ? 1u : 0u;
            lit += read[0][i].radiance[k] > 0.0f ? 1u : 0u;
        }
    std::printf("   %u lamps reach a card, its table holds %u; %zu of %zu floats lit, %zu differ between the orders\n", most, table,
                lit, read[0].size() * 3u, apartFloats);
    check(most == unsigned(kLamps) && table == 48u, "control: more lamps reach the floor's card than its table holds");
    check(2u * lit > read[0].size() * 3u && read[0].size() == read[1].size() && apartFloats == 0u,
          "the floor's direct light is the same, bit for bit, whatever order the lamps were made in");
}

void ghost(World &w)
{
    const Vec3 size(1.0f, 2.0f, 0.1f);
    const auto court = [&](const Vec3 &doorAt, bool movable) -> NodeId {   // the court at rest, its door
        if (!w.open(Vec3(0.0f, 1.6f, 3.0f), Vec3(0.4f, 0.4f, -1.0f))) return 0;
        SkyDesc sky;
        sky.mode = SkyMode::Cubemap;
        std::vector<unsigned char> face(8 * 8 * 4, 200);
        for (int f = 0; f < 6; ++f) sky.faces[f] = w.s->createTexture(8, 8, face.data(), true, false);
        const NodeId n = w.box(doorAt, size, Colour(0.9f, 0.2f, 0.1f));
        if (movable) w.s->setNodeMovable(n, true);
        return w.s->setSky(sky) && n && w.sun(true) && w.light(true) ? n : 0;
    };
    Vec3 at(0.0f, 1.0f, -0.95f);   // (a row of the grid under its middle)
    const NodeId door = court(at, false);
    check(door != 0, "the court and its closed door are up and at rest");
    if (!door) return;
    const auto read = [&](std::vector<CardSample> &out) { return w.read(out, -1.0f, -1.6f, 2.6f, -0.4f, 0.1f); };
    std::vector<CardSample> closed, moved, fresh;
    check(read(closed), "the closed door's floor is read");
    w.s->setNodeMovable(door, true);
    for (int f = 1; f <= 32; ++f) {
        at.x = 0.05f * float(f);
        w.s->setNodeTransform(door, at, Quat(), size);
        w.run(1);
    }
    check(w.rest(true) && read(moved), "the opened door comes to rest, its floor read");
    w.close();
    check(court(at, true) && read(fresh), "a fresh court with its door open comes to rest, its floor read");
    if (closed.size() != fresh.size() || moved.size() != fresh.size()) { check(false, "the three readings are one grid"); return; }
    size_t light = 0u, opens = 0u, lightWas = 0u, opensWas = 0u;
    apart(moved, fresh, light, opens);
    apart(closed, fresh, lightWas, opensWas);
    const auto bounce = [&](const std::vector<CardSample> &a, bool foot, double &off, double &se) {
        double sum = 0.0, squares = 0.0;
        size_t n = 0u;
        for (size_t i = 0; i < a.size(); ++i) {
            const float *p = fresh[i].position;
            if (foot && (std::fabs(p[0]) > 0.6f || std::fabs(p[2] + 0.95f) > 0.3f)) continue;
            sum += mean3(a[i].bounce) - mean3(fresh[i].bounce);
            for (const CardSample *c : { &a[i], static_cast<const CardSample *>(&fresh[i]) })
                squares += double(c->bounceSe) * c->bounceSe + cardrounds::storeVariance(std::ldexp(std::max(mean3(c->bounce), 6.1e-5), -10));
            ++n;
        }
        off = sum / double(std::max<size_t>(n, 1u));
        se = std::sqrt(squares) / double(std::max<size_t>(n, 1u));
    };
    double off[2], se[2], offWas, seWas;
    bounce(moved, true, off[0], se[0]);
    bounce(moved, false, off[1], se[1]);
    bounce(closed, true, offWas, seWas);
    std::printf("   %zu points: %zu apart in direct light and %zu in their open fraction (closed: %zu and %zu); the bounce off the fresh "
                "court's by %+.6f at the closed door's foot, %+.6f over the grid (SE %.6f, %.6f; closed: %+.6f, SE %.6f)\n",
                fresh.size(), light, opens, lightWas, opensWas, off[0], off[1], se[0], se[1], offWas, seWas);
    check(lightWas > 0u && opensWas > 0u && std::fabs(offWas) > 3.0 * seWas, "control: the closed door's floor is another in all three");
    check(light == 0u && opens == 0u, "(1) no closed door in the floor's direct light or its open fraction");
    check(std::fabs(off[0]) <= 3.0 * se[0] && std::fabs(off[1]) <= 3.0 * se[1], "(2) nor in its bounce, within 3 of the means' error");
}

void opened(World &w, bool sun)
{
    const Vec3 size(0.8f, 0.8f, 0.8f), first(-0.97f, 0.4f, 0.02f), last(0.94f, 0.4f, 0.02f);
    const auto stand = [&](const Vec3 &at) -> NodeId {   // the scene at rest, its block
        if (!w.open(Vec3(0.0f, 2.5f, 3.5f), Vec3(0.0f, 0.0f, 0.0f))) return 0;
        const NodeId n = w.box(at, size, kGrey);
        return n && (sun ? w.sun(true) : w.lamp(Vec3(0.0f, 2.5f, 1.0f), 2.0f, 12.0f)) && w.light(false) ? n : 0;
    };
    const NodeId block = stand(first);
    check(block != 0, "the block and its light are up, the cards at rest");
    if (!block) return;
    const auto read = [&](std::vector<CardSample> &out) { return w.read(out, -1.6f, -0.7f, 1.6f, 0.7f, 0.1f); };
    std::vector<CardSample> before, moved, fresh;
    check(read(before), "the floor is read");
    const CardCacheStatus was = w.s->published().gi.cards;
    w.s->setNodeTransform(block, last, Quat(), size);
    check(w.rest(false) && read(moved), "the block stands elsewhere, the cards at rest and read");
    const unsigned long long captured = w.s->published().gi.cards.captures - was.captures;
    w.close();
    check(stand(last) && read(fresh), "a fresh scene with the block there is at rest and read");
    size_t light = 0u, opens = 0u, lightWas = 0u, opensWas = 0u, covered[2] = {};
    apart(moved, fresh, light, opens);
    apart(before, fresh, lightWas, opensWas);
    for (const CardSample &c : before) covered[0] += c.open < 0.9f && c.position[0] < 0.0f ? 1u : 0u;
    for (const CardSample &c : fresh) covered[1] += c.open < 0.9f && c.position[0] > 0.0f ? 1u : 0u;
    std::printf("   %zu points: %zu apart in their open fraction, %zu in direct light (before the move: %zu and %zu); the block covered %zu "
                "of them, then %zu; %llu cards captured\n", fresh.size(), opens, light, opensWas, lightWas, covered[0], covered[1], captured);
    check(covered[0] > 0u && covered[1] > 0u && opensWas >= covered[0] + covered[1] && lightWas > 0u,
          "control: the block covered the floor in both places");
    check(captured <= 6u, "control: no card but the block's six was captured again");
    check(opens == 0u, "the floor's open fraction is a fresh scene's at every point");
    check(light == 0u, "...and its direct light");
}

void buried(World &w)
{
    if (!w.open(Vec3(0.0f, 2.6f, 3.4f), Vec3(0.0f, 1.0f, 0.0f))) return;
    for (int k = 0; k < 9; ++k)
        check(w.box(Vec3(0.0f, 1.0f, -1.6f + 0.4f * float(k)), Vec3(3.0f, 2.0f, 0.1f), kGrey) != 0, "a fin");
    // (the block from under the floor's top to 0.3 m under the fins'; the fins alone have cards by the rod: the block's own would be
    // judged beside theirs, in the open, at 8)
    check(w.box(Vec3(0.0f, 0.85f, 0.0f), Vec3(3.6f, 1.7f, 4.2f), kGrey, false) != 0, "the block");
    const Vec3 rodSize(0.02f, 0.02f, 3.6f), plateSize(3.6f, 0.05f, 4.2f);
    const NodeId rod = w.box(Vec3(0.0f, 0.85f, 0.0f), rodSize, kGrey, false),
                 plate = w.box(Vec3(0.0f, 3.2f, 0.0f), plateSize, kGrey, false);
    w.s->setNodeMovable(plate, true);
    check(rod && plate && w.sun(true) && w.light(false), "the rod, the plate and the sun are up, the cards at rest");
    const CardCacheStatus was = w.s->published().gi.cards;
    unsigned stillLeast = ~0u, moverLeast = ~0u;
    std::vector<std::pair<unsigned long long, unsigned long long>> frames;   // (a counted frame's calls, its dearest texels' excess)
    unsigned long long seen = was.traceCalls.frames;
    bool every = true;
    for (int f = 0; f < 56; ++f) {   // (40 of motion; the last ones' counts land in the rest)
        if (f < 40) {
            const float x = f % 2 ? 0.0f : 0.01f;
            w.s->setNodeTransform(rod, Vec3(x, 0.85f, 0.0f), Quat(), rodSize);
            w.s->setNodeTransform(plate, Vec3(x, 3.2f, 0.0f), Quat(), plateSize);
        }
        w.run(1);
        const CardCacheStatus c = w.s->published().gi.cards;
        every = every && c.traceCalls.frames == ++seen;
        frames.emplace_back(c.traceCalls.calls, cards::kOpenExcess * c.traceCalls.openTexelsLast);
        if (f < 4 || f >= 40) continue;
        stillLeast = std::min(stillLeast, c.stillPending);
        moverLeast = std::min(moverLeast, c.moverPending);
    }
    const CardCacheStatus now = w.s->published().gi.cards;
    const unsigned long long texels = now.traceCalls.openTexels - was.traceCalls.openTexels, unpaid = now.paidUntraced - was.paidUntraced;
    const double dear = double(now.traceCalls.openCalls - was.traceCalls.openCalls) / double(std::max(texels, 1ull));
    std::printf("   %llu still traces, %llu movers' traces, %u and %u cards waiting at the least; %llu texels judged at %.2f calls each; "
                "%llu cards charged and not traced\n", now.stillTraces - was.stillTraces, now.moverTraces - was.moverTraces, stillLeast,
                moverLeast, texels, dear, unpaid);
    const long long T = now.traceBudget;
    long long over = -(1ll << 62), eight = over;
    for (size_t i = 0; i < frames.size(); ++i) {
        over = std::max(over, (long long)(frames[i].first) - T - (long long)(frames[i].second));
        if (i + 8u > frames.size()) continue;
        unsigned long long calls = 0ull, worst = 0ull;
        for (size_t k = i; k < i + 8u; ++k) { calls += frames[k].first; worst = std::max(worst, frames[k].second); }
        eight = std::max(eight, (long long)(calls) - 8 * T - (long long)(cards::kCountLag * worst));
    }
    std::printf("   T %lld; a frame's calls less its bound at most %lld, 8 frames' %lld\n", T, over, eight);
    check(stillLeast > 0u && moverLeast > 0u && dear > 16.0, "control: cards waited on every frame, the texels dear (over 16 calls each)");
    check(every && T > 0, "control: every frame was counted");
    check(unpaid == 0u, "(1) every card the budget charged a sun trace was traced on that frame");
    check(over <= 0, "(2) no frame's calls pass T and its dearest texels' excess");
    check(eight <= 0, "(3) no 8 frames' calls pass 8 T and the excess of the frames before a count lands");
}

void image(World &w)
{
    if (!w.open(Vec3(2.2f, 1.2f, 1.6f), Vec3(0.6f, 0.2f, 0.0f))) return;
    w.s->removeNode(w.floor);   // (nothing but what the closed form names returns light)
    const float sh[27] = {};
    w.s->setAmbientSh(sh);
    const Colour black(0.0f, 0.0f, 0.0f);
    const float kL = 4.0f, back = 0.5f, y0 = 0.5f, y1 = 1.1f, half = 0.6f, top = 0.02f;
    const auto solid = [&](const Vec3 &at, const Vec3 &size, const PbrParams &p) -> NodeId {
        const NodeId n = w.s->createNode();
        MeshData d = enginetest::unitCubeMesh();
        d.cards = enginetest::boxCards(0.5f);
        if (!n || !w.s->attachMesh(n, w.s->createMesh(d), w.s->createPbrMaterial(p))) return 0;
        w.s->setNodeTransform(n, at, Quat(), size);
        return n;
    };
    PbrParams wall, plate;
    wall.albedo = Colour(1.0f, 1.0f, 1.0f);
    wall.metalness = 1.0f;
    wall.roughness = 0.1f;
    plate.albedo = black;
    plate.roughness = 1.0f;
    plate.emissive = Colour(kL, kL, kL);
    const NodeId receiver = w.box(Vec3(1.02f, 0.5f * top, 0.0f), Vec3(0.6f, top, 1.1f), black);
    check(receiver && solid(Vec3(-0.05f, 1.0f, 0.0f), Vec3(0.1f, 2.0f, 4.0f), wall) &&
              solid(Vec3(back + 0.05f, 0.5f * (y0 + y1), 0.0f), Vec3(0.1f, y1 - y0, 2.0f * half), plate) &&
              w.box(Vec3(back + 0.125f, 0.5f * (y0 + y1) - 0.025f, 0.0f), Vec3(0.05f, y1 - y0 + 0.05f, 2.0f * half), black) &&
              w.box(Vec3(back + 0.05f, y0 - 0.025f, 0.0f), Vec3(0.1f, 0.05f, 2.0f * half), black) && w.light(true),
          "the wall, the plate, its dark back and the receiver are up, every mean at its cap");
    bool all = true, holds = true;
    double r[2] = {}, bar[2] = {};
    for (int part = 0; part < 2; ++part) {
        const int nx = 20, nz = 50, m = 32;
        double sum = 0.0, squares = 0.0, truth = 0.0;
        for (int i = 0; i < nx; ++i)
            for (int j = 0; j < nz; ++j) {
                const double x = 0.74 + 0.21 * part + 0.21 * (i + 0.5) / nx, z = -0.5 + (j + 0.5) / nz;
                CardSample c;
                if (!w.s->readCardAt(Vec3(float(x), top, float(z)), Vec3(0, 1, 0), c, receiver) || !c.ok || !c.lit) { all = false; continue; }
                sum += mean3(c.bounce);
                squares += double(c.bounceSe) * c.bounceSe + cardrounds::storeVariance(std::ldexp(std::max(mean3(c.bounce), 6.1e-5), -10));
                const double X = x + back;
                for (int a = 0; a < m; ++a)
                    for (int b = 0; b < m; ++b) {
                        const double Y = y0 + (y1 - y0) * (a + 0.5) / m - top, Z = half * (2.0 * (b + 0.5) / m - 1.0) - z, r2 = X * X + Y * Y + Z * Z;
                        truth += kL * X * Y / (3.14159265358979 * r2 * r2) * (y1 - y0) * 2.0 * half / (m * m);
                    }
            }
        r[part] = sum / truth;
        bar[part] = 3.0 * std::sqrt(squares) / truth + 0.01;
        holds = holds && std::fabs(r[part] - 1.0) <= bar[part];
    }
    std::printf("   the receiver's gathered light over the plate's image's: %.4f on the near half (allowed %.4f off 1), %.4f on the far (%.4f)\n",
                r[0], bar[0], r[1], bar[1]);
    check(all && bar[0] < 0.093 && bar[1] < 0.093, "control: every point is read, the bars under a third of what an even reflection is off by (0.28)");
    check(holds, "the receiver holds the light of the plate's image");
}

/// A square sheet with a back, its one card on its face: 2 x half a side, facing up or down.
MeshData sheetMesh(float half, bool up)
{
    MeshData d;   // (two triangles, wound for the way they face: a surface with a back)
    const float ny = up ? 1.0f : -1.0f;
    for (int k = 0; k < 4; ++k) {
        const float px = k & 1 ? half : -half, pz = k & 2 ? half : -half;
        for (float v : { px, 0.0f, pz }) d.positions.push_back(v);
        for (float v : { 0.0f, ny, 0.0f }) d.normals.push_back(v);
        for (float v : { px / half * 0.5f + 0.5f, pz / half * 0.5f + 0.5f }) d.uvs.push_back(v);
    }
    d.indices = up ? std::vector<unsigned>{ 0, 2, 1, 1, 2, 3 } : std::vector<unsigned>{ 0, 1, 2, 1, 3, 2 };
    MeshCardDesc c;
    c.axis = up ? 2 : 3;
    c.halfU = c.halfV = half;
    c.halfDepth = 0.02f;
    d.cards.push_back(c);
    return d;
}

void back(World &w)
{
    if (!w.open(Vec3(0.0f, 1.0f, 3.2f), Vec3(0.0f, 0.2f, 0.0f))) return;
    w.s->removeNode(w.floor);
    const float sh[27] = {};
    w.s->setAmbientSh(sh);
    const Colour black(0.0f, 0.0f, 0.0f);
    const float kL = 4.0f, top = 0.02f, high = 0.6f, half = 0.4f;
    const auto sheet = [&](float x, bool up) -> NodeId {
        PbrParams p;
        p.albedo = black;
        p.roughness = 1.0f;
        p.emissive = Colour(kL, kL, kL);
        const NodeId n = w.s->createNode();
        if (!n || !w.s->attachMesh(n, w.s->createMesh(sheetMesh(half, up)), w.s->createPbrMaterial(p))) return 0;
        w.s->setNodeTransform(n, Vec3(x, high, 0.0f), Quat(), Vec3(1.0f, 1.0f, 1.0f));
        return n;
    };
    const Vec3 size(0.8f, top, 0.8f);
    const NodeId under[2] = { w.box(Vec3(-1.0f, 0.5f * top, 0.0f), size, black), w.box(Vec3(1.0f, 0.5f * top, 0.0f), size, black) };
    check(under[0] && under[1] && sheet(-1.0f, true) && sheet(1.0f, false) &&
              w.box(Vec3(0.0f, 0.5f * high, 0.0f), Vec3(0.1f, high, 4.0f), black) && w.light(true),
          "the two sheets, their receivers and the wall are up, every mean at its cap");
    double sum[2] = {}, squares = 0.0, truth = 0.0, most = 0.0;
    bool all = true;
    const int n = 20, m = 32;
    for (int side = 0; side < 2; ++side)
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j) {
                const double x = -0.2 + 0.4 * (i + 0.5) / n, z = -0.2 + 0.4 * (j + 0.5) / n;
                CardSample c;
                if (!w.s->readCardAt(Vec3(float(x) + (side ? 1.0f : -1.0f), top, float(z)), Vec3(0, 1, 0), c, under[side]) || !c.ok || !c.lit) { all = false; continue; }
                sum[side] += mean3(c.bounce);
                if (!side) { most = std::max(most, mean3(c.bounce)); continue; }
                squares += double(c.bounceSe) * c.bounceSe + cardrounds::storeVariance(std::ldexp(std::max(mean3(c.bounce), 6.1e-5), -10));
                for (int a = 0; a < m; ++a)
                    for (int b = 0; b < m; ++b) {
                        const double X = half * (2.0 * (a + 0.5) / m - 1.0) - x, Z = half * (2.0 * (b + 0.5) / m - 1.0) - z, Y = high - top,
                                     r2 = X * X + Y * Y + Z * Z;
                        truth += kL * Y * Y / (3.14159265358979 * r2 * r2) * 4.0 * half * half / (m * m);
                    }
            }
    // (the counts add up from the first visit, when cards were still to come: what is read is 30 frames of the scene at rest)
    CardCacheStatus::BounceCounts rays = w.s->published().gi.cards.bounce;
    w.run(30);
    const CardCacheStatus::BounceCounts now = w.s->published().gi.cards.bounce;
    rays.back = now.back - rays.back;
    rays.hits = now.hits - rays.hits;
    rays.noCard = now.noCard - rays.noCard;
    const double r = sum[1] / truth, bar = 3.0 * std::sqrt(squares) / truth + 0.01;
    std::printf("   under the sheet's front %.4f of its light (allowed %.4f off 1), under the other's back at most %g; %llu of %llu hits a back, "
                "%llu no valid card\n", r, bar, most, rays.back, rays.hits, rays.noCard);
    check(all && std::fabs(r - 1.0) <= bar && bar < 0.1, "control: the sheet that faces its receiver lights it by its size and place");
    check(rays.back > 0ull && rays.noCard == 0ull, "the back was met and is no uncarded hit");
    check(most == 0.0, "under the back no light at any point");
}

void area(World &w, bool parted, bool narrow)
{
    if (!w.open(Vec3(-0.6f, 0.7f, 2.6f), Vec3(0.4f, 0.8f, 0.0f))) return;
    w.s->removeNode(w.floor);
    const float sh[27] = {};
    w.s->setAmbientSh(sh);
    const float top = 0.02f, side = 2.0f, lampY = 1.2f, wide = narrow ? 0.4f : 0.8f, deep = 0.5f, under = 1.6f, at = 0.6f, rough = parted ? 0.45f : narrow ? 0.3f : 0.6f, kI = 6.0f, plateY = 1.1f;
    const float sideX = parted || narrow ? 0.3f : side, midX = parted ? 0.1f : narrow ? 0.26f : 0.0f;
    const int lamps = parted ? 5 : 1;
    PbrParams metal;
    metal.albedo = Colour(1.0f, 1.0f, 1.0f);
    metal.metalness = 1.0f;
    metal.roughness = rough;
    const NodeId plane = w.s->createNode();
    MeshData d = enginetest::unitCubeMesh();
    d.cards = enginetest::boxCards(0.5f);
    bool up = plane && w.s->attachMesh(plane, w.s->createMesh(d), w.s->createPbrMaterial(metal));
    w.s->setNodeTransform(plane, Vec3(midX, 0.5f * top, 0.0f), Quat(), Vec3(sideX, top, side));
    if (parted) {   // (a sheet that turns its back to the lights: the receiver over them sees no light on it)
        const NodeId plate = w.s->createNode();
        PbrParams black;
        black.albedo = Colour(0.0f, 0.0f, 0.0f);
        up = plate && w.s->attachMesh(plate, w.s->createMesh(sheetMesh(0.5f, false)), w.s->createPbrMaterial(black)) && up;
        w.s->setNodeTransform(plate, Vec3(-0.5f, plateY, 0.0f), Quat(), Vec3(1.0f, 1.0f, 1.0f));
    }
    LightDesc l;
    l.type = LightType::Area;
    l.colour = Colour(1.0f, 1.0f, 1.0f);
    l.intensity = kI;
    l.range = 1000.0f;   // (its window is 1 to a millionth over this scene)
    l.rectWidth = wide / lamps;
    l.rectHeight = deep;
    for (int i = 0; i < lamps; ++i) {
        const NodeId lamp = w.s->createNode();
        enginetest::setNodePosition(w.s, lamp, Vec3(wide * ((i + 0.5f) / lamps - 0.5f), lampY, 0.0f));
        up = lamp && w.s->setLight(lamp, l) && up;
    }
    const NodeId receiver = w.box(Vec3(at, under + 0.01f, 0.0f), Vec3(0.6f, 0.02f, 0.6f), Colour(0.0f, 0.0f, 0.0f));
    check(up && receiver && w.light(true), "the plane, the light and the receiver are up, every mean at its cap");
    const int n = 30;
    double sum = 0.0, squares = 0.0;
    bool all = true;
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) {
            CardSample c;
            if (!w.s->readCardAt(Vec3(at - 0.25f + 0.5f * (float(i) + 0.5f) / n, under, -0.25f + 0.5f * (float(j) + 0.5f) / n), Vec3(0, -1, 0), c, receiver) ||
                !c.ok || !c.lit) { all = false; continue; }
            sum += mean3(c.bounce) / (n * n);
            squares += (double(c.bounceSe) * c.bounceSe + cardrounds::storeVariance(std::ldexp(std::max(mean3(c.bounce), 6.1e-5), -10))) / (double(n * n) * (n * n));
        }
    lobe::Material m;
    m.r = rough;
    m.F0 = 1.0;
    m.diffuse = false;
    const int nr = narrow ? 4 : 6, np = narrow ? 48 : 32, nl = narrow ? 32 : parted ? 24 : 8;
    const double H = under - top, D = lampY - top;
    double truth = 0.0;
    for (int k = 0; k < nr * nr; ++k)
        for (int p = 0; p < np * np; ++p) {
            const double x = midX + sideX * ((p % np + 0.5) / np - 0.5), z = side * ((p / np + 0.5) / np - 0.5);
            const double vx = at - 0.25 + 0.5 * (k % nr + 0.5) / nr - x, vz = -0.25 + 0.5 * (k / nr + 0.5) / nr - z, v2 = vx * vx + H * H + vz * vz;
            double L = 0.0;
            for (int q = 0; q < nl * nl; ++q) {
                const double lx = wide * ((q % nl + 0.5) / nl - 0.5) - x, lz = deep * ((q / nl + 0.5) / nl - 0.5) - z, l2 = lx * lx + D * D + lz * lz;
                if (parted && x + lx * (plateY - top) / D < 0.0) continue;   // (the sheet hides it)
                const double flat = std::sqrt((lx * lx + lz * lz) * (vx * vx + vz * vz));
                L += lobe::eval(m, D / std::sqrt(l2), H / std::sqrt(v2), flat > 0.0 ? (lx * vx + lz * vz) / flat : 1.0) * D * D / (l2 * l2);
            }
            truth += kI * L * (double(wide) * deep / (nl * nl)) * H * H / (3.14159265358979 * v2 * v2) * (double(sideX) * side / (np * np)) / (nr * nr);
        }
    const double r = sum / truth, bar = 3.0 * std::sqrt(squares) / truth + 0.01;
    std::printf("   the receiver's gathered light %.5f, the lobe's integral over the light %.5f: %.4f of it (allowed %.4f off 1)\n", sum, truth, r, bar);
    check(all && bar < (parted ? 0.2 : narrow ? 0.18 : 0.1), parted ? "control: every point is read, the bar under a fifth" : narrow ? "control: every point is read, the bar under what the floored lobe is off by (0.18)" : "control: every point is read, the bar under a tenth");
    check(std::fabs(r - 1.0) <= bar, parted ? "the receiver holds the plane's lobe of what it sees of the five" : "the receiver holds the plane's lobe of the area light");
}

void legs(World &w)
{
    if (!w.open(Vec3(0.3f, 0.9f, 2.6f), Vec3(0.3f, 0.8f, 0.0f))) return;
    w.s->removeNode(w.floor);
    const float sh[27] = {};
    w.s->setAmbientSh(sh);
    const float top = 0.02f, side = 2.4f, high = 1.5f, half = 0.25f, lampY = 1.2f, wide = 0.5f, at = 0.9f, off = -0.3f, kI = 60.0f;
    const auto surface = [&](const Vec3 &where, const Vec3 &size, float metal, float rough, float white) -> NodeId {
        PbrParams p;
        p.albedo = Colour(white, white, white);
        p.metalness = metal;
        p.roughness = rough;
        MeshData d = enginetest::unitCubeMesh();
        d.cards = enginetest::boxCards(0.5f);
        const NodeId n = w.s->createNode();
        if (!n || !w.s->attachMesh(n, w.s->createMesh(d), w.s->createPbrMaterial(p))) return 0;
        w.s->setNodeTransform(n, where, Quat(), size);
        return n;
    };
    bool up = surface(Vec3(0.3f, 0.5f * top, 0.0f), Vec3(side, top, side), 1.0f, 0.3f, 1.0f) != 0;
    up = surface(Vec3(off, high + 0.01f, 0.0f), Vec3(2.0f * half, 0.02f, 2.0f * half), 0.0f, 0.5f, 0.0f) != 0 && up;
    LightDesc l;
    l.type = LightType::Area;
    l.colour = Colour(1.0f, 1.0f, 1.0f);
    l.intensity = kI;
    l.range = 1000.0f;
    l.rectWidth = l.rectHeight = wide;
    const NodeId lamp = w.s->createNode();
    w.s->setNodeTransform(lamp, Vec3(off, lampY, 0.0f), Quat(0.0f, 0.0f, 1.0f, 0.0f), Vec3(1.0f, 1.0f, 1.0f));   // (half a turn about z: it shines up)
    up = lamp && w.s->setLight(lamp, l) && up;
    const NodeId receiver = w.box(Vec3(at, high + 0.01f, 0.0f), Vec3(0.6f, 0.02f, 0.6f), Colour(0.0f, 0.0f, 0.0f));
    check(up && receiver && w.light(true), "the plane, the second surface, the light and the receiver are up, every mean at its cap");
    const int n = 30;
    const auto gathered = [&](double &squares) {
        double sum = 0.0;
        squares = 0.0;
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j) {
                CardSample c;
                if (!w.s->readCardAt(Vec3(at - 0.25f + 0.5f * (float(i) + 0.5f) / n, high, -0.25f + 0.5f * (float(j) + 0.5f) / n), Vec3(0, -1, 0), c, receiver) ||
                    !c.ok || !c.lit) return -1.0;
                sum += mean3(c.bounce) / (n * n);
                squares += (double(c.bounceSe) * c.bounceSe + cardrounds::storeVariance(std::ldexp(std::max(mean3(c.bounce), 6.1e-5), -10))) / (double(n * n) * (n * n));
            }
        return sum;
    };
    lobe::Material mirror, sheen;
    mirror.r = 0.3;
    mirror.F0 = 1.0;
    sheen.r = 0.5;
    sheen.F0 = 0.04;
    mirror.diffuse = sheen.diffuse = false;
    // (the plane about the mirror point of a receiver's and a surface's point: its lobe's tail is under 1e-4 past `reach`)
    const int nr = 3, ns = 8, ng = 40, nl = 8;
    const double H = high - top, D = high - lampY, reach = 1.6;
    double truth = 0.0;
    for (int k = 0; k < nr * nr; ++k)
        for (int q = 0; q < ns * ns; ++q) {
            const double rx = at - 0.25 + 0.5 * (k % nr + 0.5) / nr, rz = -0.25 + 0.5 * (k / nr + 0.5) / nr;
            const double sx = off + half * (2.0 * (q % ns + 0.5) / ns - 1.0), sz = half * (2.0 * (q / ns + 0.5) / ns - 1.0);
            for (int g = 0; g < ng * ng; ++g) {
                const double gx = 0.5 * (rx + sx) + reach * ((g % ng + 0.5) / ng - 0.5), gz = 0.5 * (rz + sz) + reach * ((g / ng + 0.5) / ng - 0.5);
                if (std::fabs(gx - 0.3) > 0.5 * side || std::fabs(gz) > 0.5 * side) continue;
                const double vx = rx - gx, vz = rz - gz, v2 = vx * vx + H * H + vz * vz, lx = sx - gx, lz = sz - gz, l2 = lx * lx + H * H + lz * lz;
                const double flat = std::sqrt((lx * lx + lz * lz) * (vx * vx + vz * vz));
                const double f = lobe::eval(mirror, H / std::sqrt(l2), H / std::sqrt(v2), flat > 0.0 ? (lx * vx + lz * vz) / flat : 1.0);
                if (!(f > 1e-7)) continue;
                double L = 0.0;   // (the second surface's light toward the plane)
                for (int a = 0; a < nl * nl; ++a) {
                    const double ax = off + wide * ((a % nl + 0.5) / nl - 0.5) - sx, az = wide * ((a / nl + 0.5) / nl - 0.5) - sz, a2 = ax * ax + D * D + az * az;
                    const double plan = std::sqrt((ax * ax + az * az) * (lx * lx + lz * lz));
                    L += lobe::eval(sheen, D / std::sqrt(a2), H / std::sqrt(l2), plan > 0.0 ? -(ax * lx + az * lz) / plan : 1.0) * D * D / (a2 * a2);
                }
                L *= kI * wide * wide / (nl * nl);
                truth += f * L * H * H / (l2 * l2) * (4.0 * half * half / (ns * ns)) * H * H / (3.14159265358979 * v2 * v2) * (reach * reach / (ng * ng)) / (nr * nr);
            }
        }
    double squares;
    const double sum = gathered(squares), r = sum / truth, bar = 3.0 * std::sqrt(squares) / truth;
    std::printf("   the receiver's gathered light %.6f, the two legs' closed form %.6f: %.4f of it (3 standard errors: %.4f)\n", sum, truth, r, bar);
    w.e->setArm("hit.legsShared", 1.0);
    w.run(4);
    const cardrounds::Rounds again = cardrounds::run(w.s, 128u, 1500, [&] { w.run(1); });
    double more;
    const double shared = gathered(more);
    w.e->setArm("hit.legsShared", 0.0);
    w.run(2);
    std::printf("   both legs on one pair of numbers: %.4f of it, %.1f standard errors off (%u rounds)\n", shared / truth,
                (shared - sum) / std::sqrt(squares + more), again.made);
    check(sum > 0.0 && shared > 0.0, "every point is read, with the legs' own numbers and with one pair");
}

void pair(World &w)
{
    if (!w.open(Vec3(0.9f, 0.45f, 1.7f), Vec3(0.0f, 0.2f, 0.0f))) return;
    w.s->removeNode(w.floor);
    const float sh[27] = {};
    w.s->setAmbientSh(sh);
    const float half = 0.6f, gap = 0.4f, thick = 0.1f;
    const double rho = 0.9, E = 1.0;
    const auto material = [&](float e) {
        PbrParams p;
        p.albedo = Colour(float(rho), float(rho), float(rho));
        p.roughness = 1.0f;
        p.specularColour = Colour(0.0f, 0.0f, 0.0f);
        p.emissive = Colour(e, e, e);
        return w.s->createPbrMaterial(p);
    };
    NodeId plane[2];
    MeshData d = enginetest::unitCubeMesh();
    d.cards = enginetest::boxCards(0.5f);
    bool up = true;
    for (int k = 0; k < 2; ++k) {
        plane[k] = w.s->createNode();
        up = up && plane[k] && w.s->attachMesh(plane[k], w.s->createMesh(d), material(k ? 0.0f : float(E)));
        w.s->setNodeTransform(plane[k], Vec3(0.0f, k ? gap + 0.5f * thick : -0.5f * thick, 0.0f), Quat(), Vec3(2.0f * half, thick, 2.0f * half));
    }
    check(up && w.light(true), "the two planes are up, every mean at its cap");
    // THE FIXED POINT: B on n x n points of each plane (three Gauss points in each of n / 3 strips a side), by iteration
    const int n = 24;
    const auto at = [&](int i) { return half * ((2.0 * (i / 3) + 1.0 + (i % 3 - 1) * std::sqrt(0.6)) / (n / 3) - 1.0); };
    const auto weight = [&](int i) { return half * (i % 3 == 1 ? 8.0 : 5.0) / 9.0 / (n / 3); };
    const auto gathered = [&](const std::vector<double> &B, double x, double z) {
        double sum = 0.0;
        for (int a = 0; a < n; ++a)
            for (int b = 0; b < n; ++b) {
                const double X = at(a) - x, Z = at(b) - z, r2 = X * X + double(gap) * gap + Z * Z;
                sum += B[size_t(a * n + b)] * weight(a) * weight(b) / (r2 * r2);
            }
        return sum * double(gap) * gap / 3.14159265358979;
    };
    std::vector<double> B[2] = { std::vector<double>(size_t(n * n), E), std::vector<double>(size_t(n * n), 0.0) };
    // (the pair's slowest bounce ratio: no more than rho times what a plane's centre sees of the other)
    const double ratio = rho * gathered(std::vector<double>(size_t(n * n), 1.0), 0.0, 0.0);
    for (int step = 0; step < 20; ++step)
        for (int k = 1; k >= 0; --k)
            for (int a = 0; a < n; ++a)
                for (int b = 0; b < n; ++b) B[k][size_t(a * n + b)] = (k ? 0.0 : E) + rho * gathered(B[1 - k], at(a), at(b));
    double left = 1.0;
    const unsigned visits = cardrounds::roundsFor(ratio, 3e-3, left);
    for (int doubled = 0; doubled < 2; ++doubled) {
        if (doubled) w.s->setNodeMaterial(plane[0], material(2.0f * float(E)));
        w.run(4);
        const cardrounds::Rounds r = cardrounds::run(w.s, visits, 1500, [&] { w.run(1); });
        bool all = r.made >= visits, holds = true;
        double worst = 0.0;
        for (int k = 0; k < 2; ++k) {
            double sum[2] = {}, squares[2] = {}, truth[2] = {};
            const int m = 40;
            for (int i = 0; i < m; ++i)
                for (int j = 0; j < m; ++j) {
                    const double x = -0.5 + (i + 0.5) / m, z = -0.5 + (j + 0.5) / m;
                    const int ring = std::max(std::fabs(x), std::fabs(z)) > 0.25 ? 1 : 0;
                    CardSample c;
                    if (!w.s->readCardAt(Vec3(float(x), k ? gap : 0.0f, float(z)), Vec3(0.0f, k ? -1.0f : 1.0f, 0.0f), c, plane[k]) || !c.ok || !c.lit) { all = false; continue; }
                    sum[ring] += mean3(c.bounce);
                    squares[ring] += double(c.bounceSe) * c.bounceSe + cardrounds::storeVariance(std::ldexp(std::max(mean3(c.bounce), 6.1e-5), -10));
                    truth[ring] += (doubled ? 2.0 : 1.0) * gathered(B[1 - k], x, z);
                }
            for (int ring = 0; ring < 2; ++ring) {
                const double off = sum[ring] / truth[ring] - 1.0, bar = 3.0 * std::sqrt(squares[ring]) / truth[ring] + left + 1e-4;
                std::printf("   E %d, the %s plane's %s: %+.3f %% off the fixed point (allowed %.3f %%)\n", doubled ? 2 : 1, k ? "upper" : "lower",
                            ring ? "ring" : "middle", 100.0 * off, 100.0 * bar);
                holds = holds && std::fabs(off) <= bar;
                worst = std::max(worst, bar);
            }
        }
        std::printf("   %u whole rounds of %u asked, %u cards, %d frames\n", r.made, visits, r.resident, r.frames);
        // (the light that went round the pair is over a quarter of what either plane gathers: E K alone is under 0.74 of the upper's)
        check(all && worst < 0.02, "control: every card was visited on every frame for the visits asked, every point is read, the bars under 2 %");
        check(holds, doubled ? "(2) the emission doubled in play, the pair rests at twice its fixed point" : "(1) each plane gathers the pair's fixed point");
    }
}
}   // namespace

int main(int argc, char **argv)
{
    if (argc < 3) { std::printf("FAIL: usage: test_gi_card_scene <row> <verdict>...\n"); return 1; }
    for (int a = 2; a < argc; ++a)
        if (std::none_of(std::begin(kVerdicts), std::end(kVerdicts), [&](const char *v) { return std::string(argv[a]) == v; })) {
            std::printf("FAIL: unknown verdict '%s'\n", argv[a]);
            return 1;
        }
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-card-scene-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine create: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    int frames = 1;
    enginetest::frames(e, 1);   // (an arm is taken at the next frame's top)
    enginetest::Session session(argv[1]);
    for (int a = 2; a < argc; ++a) {
        const std::string v = argv[a];
        const int before = failures;
        session.begin(v);
        World w;
        w.e = e;
        w.frames = &frames;
        if (v == "object" || v == "light") casters(w, v == "object");
        else if (v == "order") order(w);
        else if (v == "ghost") ghost(w);
        else if (v == "buried") buried(w);
        else if (v == "image") image(w);
        else if (v == "back") back(w);
        else if (v == "area") area(w, false, false);
        else if (v == "area_narrow") area(w, false, true);
        else if (v == "areas") area(w, true, false);
        else if (v == "legs") legs(w);
        else if (v == "pair") pair(w);
        else opened(w, v == "open_sun");
        w.close();
        session.end(v, failures == before);
    }
    std::printf("\nframes %d\n%s: %s (%d failure%s)\n", frames, argv[1], session.exitCode() ? "FAILED" : "PASSED", failures,
                failures == 1 ? "" : "s");
    return session.exitCode();
}
