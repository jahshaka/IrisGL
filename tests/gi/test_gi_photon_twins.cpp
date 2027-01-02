// test_gi_photon_twins.cpp - THE NEW PHOTON's TWINS of rows whose fixtures read the voxel store (the arm photon.module; the lead
// repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P3, ROWS RE-MADE). Each takes its old row's name at the switch-over.
//
// `refused` (gi.refused_hits; gi.hit_list_demand's): A REFUSED HIT IS NO SAMPLE, never a black ray. A closed carded room under one
// lamp, twice: as it is, and with the arm photon.refuseHits taking a third of the hits at random. A mean that leaves them out
// has the same expectation, so the two are two estimates of one picture:
//   (1) every wall texel holds light and a whole cap of visits: a visit whose every ray was refused (one in nine) keeps them;
//   (2) the texels' bounce, texel by texel: the 99th percentile of |a - b| over its error is at most 3 (a correct estimator leaves
//       0.27 % of them past it), and the mean of a - b is within 3 errors of 0. The error: both published ones and the store's
//       rounding in quadrature; beside it the light the visits leave stale (card_rounds.h), as a share of the bounce;
//   (3) the pixels' indirect light, the mean of kReadings readings a run: the same two laws, a pixel's error its readings' own
//       spread. kApart frames apart the gather's mean keeps 0.9^kApart of itself. For the mean, whose pixels share probes, the
//       error is the spread of the readings' own picture means.
//   THE CONTROL: a third of the second run's hits is refused (within 5 binomial deviations), and none of the first's.
//   RED ONCE, twice: the refused hit written as a black ray; the card's refused sample written with w 0.
//
// `bus` (gi.mover_sky; gi.mover_bus_sky's): A MOVER TAKES ITS SHARE OF THE FLOOR's SKY, AND GIVES IT BACK. A floor under a uniform
// sky L; a box with no cards drives 3 m and stops. A floor point then sees L less over the box's form factor F, and the box's own
// radiance there, at most its albedo times the brightest light round it, L. So the share it loses lies in
//       [ (1 - albedo) F, F ],
// F the rectangle's closed form (its two corners' angles), averaged over the pixels judged: the floor 0.5 to 3 m before the
// box's long face, inside its ends. (1) the measured share, within 3 errors of the readings; (2) with the box gone the picture is
// the empty court's: the mean of the difference within 3 errors and a half float's step, and no pixel off by more than 1 %.
//   RED ONCE: the box out of the rays' mask (the hit taken for a miss).
//
// `window` (gi.window_light; gi.photon_window's): A PANE PASSES WHAT ITS MATERIAL PASSES, ON EVERY RAY. A shut carded room whose one light is a
// uniform sky through a 1.4 m hole in its roof, twice: the hole open, and a black Blend pane of coverage 1/2 lying over it. Every path
// into the room crosses the pane once (the back of its one-sided box is culled, and nothing outside sends light back), and transport is
// linear, so the picture is T times the open one's, T = 1024 / 2047 (the pane word's 1 less the coverage): in the mean, and pixel by pixel (the 99th percentile
// of the misfit over its error at most 3), by `refused`'s errors. THE CONTROL: the open room is lit.
//   RED ONCE: the pane taken for a wall (the ray's loop without its pane branch).
// Counted in frames.
#include "photon_stage.h"

#include "jahshaka/engine/Skeleton.h"

namespace {
// ---- refused --------------------------------------------------------------------------------------------------------
constexpr float kHalf = 2.0f, kHigh = 3.0f, kThick = 0.4f, kAlbedo = 0.4f;
struct Session {
    std::vector<CardSample> texels;
    size_t asked = 0u, empty = 0u;
    Picture picture;
    double hits = 0.0, refused = 0.0, left = 1.0;
    bool ok = false;
};
void refusedSession(Engine *e, double share, Session &out)
{
    e->setArm("photon.refuseHits", share);
    run(e, 1);
    Stage g;
    if (!open(e, g)) return;
    const float w = 2.0f * (kHalf + kThick), h = kHigh + 2.0f * kThick, far = kHalf + 0.5f * kThick, mid = 0.5f * kHigh;
    const NodeId walls[6] = {
        box(g.s, Vec3(0, -0.5f * kThick, 0), Vec3(w, kThick, w), kAlbedo, true), box(g.s, Vec3(0, kHigh + 0.5f * kThick, 0), Vec3(w, kThick, w), kAlbedo, true),
        box(g.s, Vec3(-far, mid, 0), Vec3(kThick, h, w), kAlbedo, true),         box(g.s, Vec3(far, mid, 0), Vec3(kThick, h, w), kAlbedo, true),
        box(g.s, Vec3(0, mid, -far), Vec3(w, h, kThick), kAlbedo, true),         box(g.s, Vec3(0, mid, far), Vec3(w, h, kThick), kAlbedo, true) };
    LightDesc l;
    l.type = LightType::Point;
    l.intensity = 4.0f;
    l.range = 12.0f;
    const NodeId lamp = g.s->createNode();
    enginetest::setNodePosition(g.s, lamp, Vec3(0.5f, 2.2f, -0.4f));
    if (!g.s->setLight(lamp, l)) return;
    enginetest::testCameraLookAt(g.view, Vec3(1.6f, 1.7f, 1.6f), Vec3(-1.0f, 0.4f, -1.0f));
    if (!light(e, g)) return;
    enginetest::declareRoutes(g.view, g.s, kRoutes, share > 0.0 ? "gi.refused_hits, a third refused" : "gi.refused_hits");
    // (a refused visit counts for its card and not for its texel: the visits are asked for over the share that is kept)
    const unsigned rounds = unsigned(std::ceil(cardrounds::roundsFor(kAlbedo, 3e-3, out.left) / (1.0 - share * share)));
    int waited = 0;
    for (; waited < 3000 && g.s->published().gi.cards.bounceVisitsLeast < rounds; ++waited) run(e, 1);
    const unsigned least = g.s->published().gi.cards.bounceVisitsLeast;
    out.ok = least >= rounds && readPicture(e, g.view, out.picture, [](unsigned, unsigned) { return true; });
    const auto pub = g.s->published();
    const CardCacheStatus::BounceCounts c = pub.gi.cards.bounce;
    out.hits = double(c.hits);
    out.refused = double(c.refused);
    std::printf("   %.3f asked for: the cards' rays: %llu hits, %llu refused, %llu to the sky; the screen's last frame: %u hits, %u refused; every "
                "card visited %u times since the last change (%u asked) in %d frames\n", share, c.hits, c.refused, c.sky, pub.gi.gather.photonHits, pub.gi.gather.photonHitsRefused, least, rounds,
                waited);
    const auto read = [&](NodeId wall, const Vec3 &p, const Vec3 &n) {
        CardSample cs;
        ++out.asked;
        const bool got = g.s->readCardAt(p, n, cs, wall) && cs.ok;
        if (!got || cs.bounceVisits < float(cards::kCapVisits) || !(cs.bounce[1] > 0.0f)) ++out.empty;
        out.texels.push_back(cs);
    };
    for (float u = -1.75f; u < 1.8f; u += 0.5f) {
        for (float v = -1.75f; v < 1.8f; v += 0.5f) {
            read(walls[0], Vec3(u, 0, v), Vec3(0, 1, 0));
            read(walls[1], Vec3(u, kHigh, v), Vec3(0, -1, 0));
        }
        for (float y = 0.25f; y < kHigh; y += 0.5f) {
            read(walls[2], Vec3(-kHalf, y, u), Vec3(1, 0, 0));
            read(walls[3], Vec3(kHalf, y, u), Vec3(-1, 0, 0));
            read(walls[4], Vec3(u, y, -kHalf), Vec3(0, 0, 1));
            read(walls[5], Vec3(u, y, kHalf), Vec3(0, 0, -1));
        }
    }
    close(e, g);
}
void refused(Engine *e)
{
    Session a, b;
    refusedSession(e, 0.0, a);
    refusedSession(e, 1.0 / 3.0, b);
    e->setArm("photon.refuseHits", 0.0);
    check(a.ok && b.ok, "both rooms come to rest and are read");
    // (`hits` holds the refused ones)
    const double share = b.hits > 0.0 ? b.refused / b.hits : 0.0, dev = std::sqrt(2.0 / 9.0 / std::max(b.hits, 1.0));
    std::printf("   the refused share %.6f of %.0f hits (1/3 within %.6f)\n", share, b.hits, 5.0 * dev);
    check(a.refused == 0.0 && a.hits > 0.0 && std::fabs(share - 1.0 / 3.0) <= 5.0 * dev, "THE CONTROL: a third of the hits is refused, and none without the arm");
    std::printf("   %zu texels a run, without light or a cap of visits: %zu and %zu\n", a.asked, a.empty, b.empty);
    check(a.asked == b.asked && a.asked && !a.empty && !b.empty, "(1) every wall texel holds its light and its visits");
    if (!a.ok || !b.ok) return;
    std::vector<double> z;
    double sum = 0.0, squares = 0.0, level = 0.0;
    for (size_t i = 0; i < std::min(a.texels.size(), b.texels.size()); ++i) {
        const CardSample &x = a.texels[i], &y = b.texels[i];
        const double d = double(y.bounce[1]) - x.bounce[1], stale = a.left * std::max(x.bounce[1], y.bounce[1]);
        const double var = double(x.bounceSe) * x.bounceSe + double(y.bounceSe) * y.bounceSe +
                           2.0 * cardrounds::storeVariance(std::ldexp(std::max(double(x.bounce[1]), 6.1e-5), -10));
        z.push_back(std::max(std::fabs(d) - stale, 0.0) / std::sqrt(var));
        sum += d;
        squares += var;
        level += x.bounce[1];
    }
    const double n = double(z.size()), bar = 3.0 * std::sqrt(squares) / n + a.left * level / n;
    std::printf("LAW refused.texel_p99 %.3f <= 3; refused.texel_mean %+.6f, allowed %.6f, of a bounce of %.5f\n", percentile99(z), sum / n, bar, level / n);
    check(percentile99(z) <= 3.0 && std::fabs(sum / n) <= bar, "(2) the walls' bounce is the unrefused room's, texel by texel and in the mean");
    z.clear();
    for (size_t i = 0; i < a.picture.mean.size(); ++i) {
        const double d = b.picture.mean[i] - a.picture.mean[i], step = std::ldexp(a.picture.mean[i], -10);
        const double var = a.picture.se[i] * a.picture.se[i] + b.picture.se[i] * b.picture.se[i] + step * step / 12.0;
        z.push_back(std::max(std::fabs(d) - a.left * a.picture.mean[i], 0.0) / std::sqrt(std::max(var, 1e-20)));
    }
    const double off = b.picture.all - a.picture.all, allowed = 3.0 * std::hypot(a.picture.allSe, b.picture.allSe) + a.left * a.picture.all;
    std::printf("LAW refused.pixel_p99 %.3f <= 3 (%zu pixels); refused.pixel_mean %+.6f, allowed %.6f, of %.5f\n", percentile99(z), z.size(), off, allowed, a.picture.all);
    check(percentile99(z) <= 3.0 && std::fabs(off) <= allowed, "(3) the pixels' indirect light is the unrefused room's, pixel by pixel and in the mean");
}

// ---- window --------------------------------------------------------------------------------------------------------
bool windowSession(Engine *e, bool pane, Picture &out, double &left)
{
    Stage g;
    if (!open(e, g)) return false;
    SkyDesc sky;
    sky.mode = SkyMode::Cubemap;
    std::vector<unsigned char> face(8 * 8 * 4, 255);
    for (int f = 0; f < 6; ++f) sky.faces[f] = g.s->createTexture(8, 8, face.data(), true, false);
    if (!g.s->setSky(sky)) return false;
    const float w = 2.0f * (kHalf + kThick), h = kHigh + 2.0f * kThick, far = kHalf + 0.5f * kThick, mid = 0.5f * kHigh, hole = 0.7f;
    const float rim = 0.5f * w - hole, off = hole + 0.5f * rim, roof = kHigh + 0.5f * kThick;
    box(g.s, Vec3(0, -0.5f * kThick, 0), Vec3(w, kThick, w), kAlbedo, true);
    for (float side : { -1.0f, 1.0f }) {
        box(g.s, Vec3(side * far, mid, 0), Vec3(kThick, h, w), kAlbedo, true);
        box(g.s, Vec3(0, mid, side * far), Vec3(w, h, kThick), kAlbedo, true);
        box(g.s, Vec3(side * off, roof, 0), Vec3(rim, kThick, w), kAlbedo, true);
        box(g.s, Vec3(0, roof, side * off), Vec3(2.0f * hole, kThick, rim), kAlbedo, true);
    }
    if (pane) {
        const NodeId node = box(g.s, Vec3(0, kHigh + kThick + 0.03f, 0), Vec3(1.8f, 0.04f, 1.8f), 0.5f, false);
        PbrParams p;
        p.albedo = Colour(0.0f, 0.0f, 0.0f);
        p.specularColour = Colour(0.0f, 0.0f, 0.0f);
        p.alphaMode = PbrAlphaMode::Blend;
        p.alpha = 0.5f;
        g.s->attachMesh(node, g.s->createMesh(enginetest::unitCubeMesh()), g.s->createPbrMaterial(p));
    }
    enginetest::testCameraLookAt(g.view, Vec3(1.6f, 1.7f, 1.6f), Vec3(-1.0f, 0.4f, -1.0f));
    if (!light(e, g)) return false;
    enginetest::declareRoutes(g.view, g.s, kRoutes, pane ? "gi.window_light, the pane" : "gi.window_light, the hole");
    const unsigned rounds = unsigned(std::ceil(cardrounds::roundsFor(kAlbedo, 3e-3, left)));
    int waited = 0;
    for (; waited < 3000 && g.s->published().gi.cards.bounceVisitsLeast < rounds; ++waited) run(e, 1);
    const bool ok = waited < 3000 && readPicture(e, g.view, out, [](unsigned, unsigned) { return true; });
    std::printf("   %s: %d frames to %u visits, the picture's mean %.6f +- %.6f\n", pane ? "the pane" : "the hole", waited, rounds, out.all, out.allSe);
    close(e, g);
    return ok;
}
void window(Engine *e)
{
    Picture hole, pane;
    double left = 1.0;
    const bool ok = windowSession(e, false, hole, left) && windowSession(e, true, pane, left);
    check(ok && hole.all > 0.01, "THE CONTROL: both rooms come to rest, and the open one is lit");
    if (!ok) return;
    const double T = 1024.0 / 2047.0, off = pane.all - T * hole.all, bar = 3.0 * std::hypot(pane.allSe, T * hole.allSe) + left * T * hole.all;
    std::vector<double> z;
    for (size_t i = 0; i < hole.mean.size(); ++i) {
        const double level = T * hole.mean[i], step = std::ldexp(level, -10);
        const double var = pane.se[i] * pane.se[i] + T * T * hole.se[i] * hole.se[i] + step * step / 6.0;
        z.push_back(std::max(std::fabs(pane.mean[i] - level) - left * level, 0.0) / std::sqrt(std::max(var, 1e-20)));
    }
    std::printf("LAW window_light.mean %+.6f, allowed %.6f, of %.6f (the ratio %.5f, T %.5f); window_light.p99 %.3f <= 3\n", off, bar, T * hole.all,
                pane.all / hole.all, T, percentile99(z));
    check(std::fabs(off) <= bar, "(1) the room behind the pane holds T of the open room's light");
    check(percentile99(z) <= 3.0, "(2) and so does each pixel");
}

// ---- bus -----------------------------------------------------------------------------------------------------------
constexpr float kBusAlbedo = 0.35f, kBusLong = 10.0f, kBusHigh = 2.5f, kBusDeep = 2.5f;
/// The share of a floor point's cosine hemisphere behind an upright rectangle standing on the floor at distance `d`, `high` tall,
/// from the point's foot to `along` on one side: ( atan( along / d ) - d / m atan( along / m ) ) / 2 pi, m = sqrt( d^2 + high^2 ).
double behind(double d, double high, double along)
{
    const double m = std::sqrt(d * d + high * high);
    return (std::atan(along / d) - d / m * std::atan(along / m)) / (2.0 * kPi);
}
/// The point of the floor (y = 0) the middle of a pixel of the 128 x 128 picture sees.
Vec3 floorUnder(const ReferenceCamera &c, unsigned x, unsigned y)
{
    const float u = 2.0f * (float(x) + 0.5f) / 128.0f - 1.0f, v = 1.0f - 2.0f * (float(y) + 0.5f) / 128.0f;
    float d[3];
    for (int k = 0; k < 3; ++k) d[k] = c.x[k] * u + c.y[k] * v + c.z[k];
    const float t = -c.origin[1] / d[1];
    return Vec3(c.origin[0] + t * d[0], 0.0f, c.origin[2] + t * d[2]);
}
void bus(Engine *e)
{
    Stage g;
    if (!open(e, g)) { check(false, "the view, the scene, the rays"); return; }
    SkyDesc sky;
    sky.mode = SkyMode::Cubemap;
    std::vector<unsigned char> face(8 * 8 * 4, 200);
    for (size_t k = 3; k < face.size(); k += 4) face[k] = 255;
    for (int f = 0; f < 6; ++f) sky.faces[f] = g.s->createTexture(8, 8, face.data(), true, false);
    if (!g.s->setSky(sky)) { check(false, "the sky"); return; }
    box(g.s, Vec3(0.0f, -0.5f, 0.0f), Vec3(60.0f, 1.0f, 60.0f), 0.7f, true);
    // the camera looks straight down at the floor before the box's long face (z = -10 + kBusDeep / 2)
    const float faceZ = -10.0f + 0.5f * kBusDeep, high = 6.0f;
    const Vec3 eye(0.0f, high, faceZ + 1.75f);
    enginetest::testCameraLookAt(g.view, eye, Vec3(0.0f, 0.0f, faceZ + 1.7f));
    if (!light(e, g)) { check(false, "the GI"); return; }
    enginetest::declareRoutes(g.view, g.s, kRoutes, "gi.mover_sky");
    run(e, 1);   // (the camera of the last drawn frame)
    ReferenceCamera cam;
    if (!g.view->referenceCamera(cam)) { check(false, "the camera"); return; }
    // the floor under a pixel, and what it loses to the box where it is judged
    std::vector<double> loses(128u * 128u, -1.0);
    double form = 0.0, kept = 0.0;
    for (unsigned y = 0; y < 128u; ++y)
        for (unsigned x = 0; x < 128u; ++x) {
            const Vec3 at = floorUnder(cam, x, y);
            const double d = double(at.z) - faceZ;
            if (!(d > 0.5 && d < 3.0) || std::fabs(at.x) > 0.5f * kBusLong - 0.5f) continue;
            const double f = behind(d, kBusHigh, 0.5 * kBusLong - at.x) + behind(d, kBusHigh, 0.5 * kBusLong + at.x);
            loses[y * 128u + x] = f;
            form += f;
            kept += 1.0;
        }
    form /= std::max(kept, 1.0);
    const auto judged = [&](unsigned x, unsigned y) { return loses[y * 128u + x] >= 0.0; };
    const auto rest = [&] {   // (the floor reads no card: only the gather's mean is waited for)
        int n = 0;
        for (; n < 1500; ++n) {
            run(e, 1);
            if (g.s->published().gi.gather.photonFramesAtCap >= 100u) break;
        }
        return n < 1500;
    };
    Picture empty, with, after;
    bool ok = rest() && readPicture(e, g.view, empty, judged);
    Vec3 at(-3.0f, 0.5f * kBusHigh, -10.0f);
    const Vec3 size(kBusLong, kBusHigh, kBusDeep);
    const NodeId mover = box(g.s, at, size, kBusAlbedo, false, true);
    run(e, 2);
    for (int f = 1; f <= 30; ++f) {
        at.x = -3.0f + 0.1f * float(f);
        g.s->setNodeTransform(mover, at, Quat(), size);
        run(e, 1);
    }
    ok = ok && rest() && readPicture(e, g.view, with, judged);
    const unsigned uncarded = g.s->published().gi.gather.photonHitsNoCard;
    g.s->removeNode(mover);
    ok = ok && rest() && readPicture(e, g.view, after, judged);
    std::printf("   rested %d, %.0f pixels judged, %u uncarded hits\n", int(ok), kept, uncarded);
    check(ok && kept > 1000.0 && uncarded > 0u, "THE CONTROL: the court rests three times, and rays meet the box, which has no card");
    if (ok) {
        const double lost = 1.0 - with.all / empty.all, se = 3.0 * std::hypot(with.allSe, empty.allSe) / empty.all;
        std::printf("LAW mover_sky.share %.5f in [%.5f, %.5f], +- %.5f (F %.5f over %.0f pixels; the empty floor %.5f, %u uncarded hits a frame)\n", lost,
                    (1.0 - kBusAlbedo) * form, form, se, form, kept, empty.all, uncarded);
        check(lost >= (1.0 - kBusAlbedo) * form - se && lost <= form + se, "(1) the floor loses the sky behind the box, less at most the box's own light");
        double worst = 0.0;
        for (size_t i = 0; i < empty.mean.size(); ++i)
            if (loses[i] >= 0.0) worst = std::max(worst, std::fabs(after.mean[i] / empty.mean[i] - 1.0));
        const double off = after.all / empty.all - 1.0, bar = 3.0 * std::hypot(after.allSe, empty.allSe) / empty.all + 1.0 / 1024.0;
        std::printf("LAW mover_sky.back %+.6f, allowed %.6f; the worst pixel %.5f <= 0.01\n", off, bar, worst);
        check(std::fabs(off) <= bar && worst <= 0.01, "(2) with the box gone the floor is the empty court's");
    }
    close(e, g);
}

// ---- gi.cardless_scene - A SCENE WHERE NOTHING HAS A CARD HAS ITS FAR LIGHT (LEAD-RULINGS-RUN.md 21) ----------------------------------
// A spot lights the floor alone; a wall beside it is seen, whose light is the floor's and what goes to and fro between them. THE LAW: the
// wall of the scene with no card is the wall of the carded scene with every card refused (the arm cards.refuse): one estimator twice, so equal
// within 3 errors of the two means and one code of 255. THE CONTROL: with the far cache's light left out (far.off) the cardless wall is darker
// by more than that: the light judged is the cache's. RED ONCE: the cache makes no visit.
void cardless(Engine *e)
{
    double all[2] = {}, se[2] = {}, off = 0.0;
    unsigned long long visits = 0ull;
    e->setArm("cards.refuse", 1.0);
    run(e, 1);
    for (int k = 1; k >= 0; --k) {   // (the cardless scene first: no card was ever made)
        const bool carded = k == 0;
        Stage g;
        if (!open(e, g)) { check(false, "the view, the scene, the rays"); return; }
        box(g.s, Vec3(0.0f, -0.5f, 0.0f), Vec3(8.0f, 1.0f, 8.0f), 0.8f, carded);
        box(g.s, Vec3(0.0f, 2.0f, -2.5f), Vec3(8.0f, 4.0f, 1.0f), 0.8f, carded);
        box(g.s, Vec3(0.0f, 2.0f, 2.5f), Vec3(8.0f, 4.0f, 1.0f), 0.8f, carded);
        const NodeId lamp = g.s->createNode();
        g.s->setNodeTransform(lamp, Vec3(0.0f, 5.0f, 0.0f), Quat(), Vec3(1, 1, 1));   // (it shines down its node's -Y)
        LightDesc l;
        l.type = LightType::Spot;
        l.intensity = 60.0f;
        l.range = 20.0f;
        l.spotAngleDegrees = 30.0f;
        l.castShadows = true;
        check(g.s->setLight(lamp, l), "the lamp");
        enginetest::testCameraLookAt(g.view, Vec3(0.0f, 1.8f, 1.7f), Vec3(0.0f, 1.6f, -2.0f));
        if (!light(e, g)) { check(false, "the GI"); return; }
        enginetest::declareRoutes(g.view, g.s, carded ? kRoutes : enginetest::Routes().gather().store().photon(), carded ? "gi.cardless_scene, carded" : "gi.cardless_scene");
        run(e, 700);   // (the cards' and the probes' means at their caps, the floor's light gone to and fro)
        Picture p;
        const auto judged = [](unsigned, unsigned y) { return y < 96u; };
        if (!readPicture(e, g.view, p, judged)) { check(false, "the picture"); return; }
        all[k] = p.all;
        se[k] = p.allSe;
        if (!carded) {
            const GatherStatus s = g.s->published().gi.gather;
            visits = s.farVisits;
            check(s.photonHitsNoCard == s.photonHits && s.photonHits > 0u, "no hit of the cardless scene meets a card");
            e->setArm("far.off", 1.0);
            run(e, 300);
            Picture dark;
            if (!readPicture(e, g.view, dark, judged)) { check(false, "the picture"); return; }
            off = dark.all;
            e->setArm("far.off", 0.0);
        }
        close(e, g);
    }
    const double bar = 3.0 * std::hypot(se[0], se[1]) + all[0] / 255.0;
    std::printf("LAW cardless_scene.wall %.6f <= %.6f (no card %.6f +- %.6f, every card refused %.6f +- %.6f; %llu visits; the cache's light out %.6f)\n",
                std::fabs(all[1] - all[0]), bar, all[1], se[1], all[0], se[0], visits, off);
    check(visits > 0ull, "a scene with no card visits its far cache");
    check(all[0] > 0.001 && std::fabs(all[1] - all[0]) <= bar, "the wall of a cardless scene is lit as where every card is refused");
    check(all[1] - off > bar, "THE CONTROL: the light judged is the far cache's");
}

// ---- gi.mirror_far_copy - A MIRROR SHOWS WHAT STANDS PAST THE NEAR RAY ---------------------------------------------------------------
// A floor before a polished wall, under a uniform sky; a black wall stands before the polished one, past the near query's end (192 m) in one
// session, inside it in the other, its sizes as its distance. THE LAW: the floor gathers the same light in both, within 3 errors of the two
// means and 1 %. WHY THEY ARE ONE PICTURE: scaled about the polished wall's plane, the wall seen from a point 1.2 m before it, directly and by the
// image 1.2 m behind it, is off its angle by 1.2 / 130 less 1.2 / 260 of the tangent, in opposite senses: 0.5 % of a part that is itself a
// tenth of the light. THE CONTROL: with the black wall gone the floor is lighter by more than three times that bar.
// RED ONCE: the continued ray without its far query (`leg == 0 &&`): the mirror shows the sky there.
void farCopy(Engine *e)
{
    double all[3] = {}, se[3] = {};   // past the near ray, inside it, gone
    for (int k = 0; k < 2; ++k) {
        Stage g;
        if (!open(e, g)) { check(false, "the view, the scene, the rays"); return; }
        SkyDesc sky;
        sky.mode = SkyMode::Cubemap;
        std::vector<unsigned char> face(8 * 8 * 4, 255);
        for (int f = 0; f < 6; ++f) sky.faces[f] = g.s->createTexture(8, 8, face.data(), true, false);
        check(g.s->setSky(sky), "the sky");
        box(g.s, Vec3(1.0f, -0.25f, 0.0f), Vec3(5.0f, 0.5f, 5.0f), 0.5f, true);
        const NodeId mirror = box(g.s, Vec3(-1.75f, 2.0f, 0.0f), Vec3(0.5f, 4.0f, 10.0f), 1.0f, true);   // (its face at x = -1.5)
        PbrParams p;
        p.albedo = Colour(1.0f, 1.0f, 1.0f);
        p.metalness = 1.0f;
        p.roughness = 0.02f;
        MeshData d = enginetest::unitCubeMesh();
        d.cards = enginetest::boxCards(0.5f);
        g.s->attachMesh(mirror, g.s->createMesh(d), g.s->createPbrMaterial(p));
        const float away = k ? 130.0f : 260.0f;
        const NodeId wall = box(g.s, Vec3(away - 1.0f, 0.25f * away, 0.0f), Vec3(1.0f, 0.9f * away, 1.4f * away), 0.0f, false);
        enginetest::testCameraLookAt(g.view, Vec3(0.1f, 2.5f, 0.0f), Vec3(-0.3f, 0.0f, 0.0f));
        if (!light(e, g)) { check(false, "the GI"); return; }
        enginetest::declareRoutes(g.view, g.s, kRoutes, k ? "gi.mirror_far_copy, inside the near ray" : "gi.mirror_far_copy");
        const auto judged = [](unsigned x, unsigned y) { return x >= 32u && x < 96u && y >= 32u && y < 96u; };
        run(e, 700);
        Picture q;
        if (!readPicture(e, g.view, q, judged)) { check(false, "the picture"); return; }
        all[k] = q.all;
        se[k] = q.allSe;
        if (!k) {
            g.s->removeNode(wall);
            run(e, 700);
            Picture bare;
            if (!readPicture(e, g.view, bare, judged)) { check(false, "the picture"); return; }
            all[2] = bare.all;
            se[2] = bare.allSe;
        }
        close(e, g);
    }
    const double bar = 3.0 * std::hypot(se[0], se[1]) + 0.01 * all[1];
    std::printf("LAW mirror_far_copy.floor %.6f <= %.6f (the wall at 260 m %.6f +- %.6f, at 130 m %.6f +- %.6f; no wall %.6f +- %.6f)\n",
                std::fabs(all[0] - all[1]), bar, all[0], se[0], all[1], se[1], all[2], se[2]);
    check(all[1] > 0.01 && std::fabs(all[0] - all[1]) <= bar, "the floor gathers the wall past the near ray as the wall inside it, by the mirror too");
    check(all[2] - all[0] > 3.0 * bar, "THE CONTROL: the sky in the wall's place lights the floor");
}

// ---- gi.rigged_bounce - THE ASSET's TYPE NEVER DECIDES ITS BOUNCE -------------------------------------------------------------------
// A spot lights a bright slab held before a dark floor: once a static mesh, once the same triangles skinned to one bone and held at one
// pose. To the rendering equation they are one scene. LINE 1, THE LAW, with every card refused (the arm cards.refuse) the two are one estimator
// twice: the floor's pixels equal by `refused`'s laws (3), and both views come to rest (a held skin is no mover). LINE 2, PRINTED: the same with
// the cards, the static slab's its own: they differ by the cache's interpolation, which no error covers. THE CONTROL: with the slab gone the
// floor is darker by more than the bar. RED ONCE: a hit on a skinned mesh left black.
void rigged(Engine *e)
{
    Picture p[2][2];   // (cards refused, cards) x (static, skinned)
    double gone = 1e30;
    bool rested = true;
    const auto judged = [](unsigned, unsigned y) { return y >= 32u; };
    for (int k = 0; k < 4; ++k) {
        const bool carded = k >= 2, skinned = k % 2 == 1;
        e->setArm("cards.refuse", carded ? 0.0 : 1.0);
        run(e, 1);
        Stage g;
        if (!open(e, g)) { check(false, "the view, the scene, the rays"); return; }
        box(g.s, Vec3(0.0f, -0.5f, 0.0f), Vec3(10.0f, 1.0f, 8.0f), 0.3f, true);
        const Vec3 at(0.0f, 1.5f, -1.6f), size(3.0f, 2.0f, 0.3f);
        NodeId slab = 0;
        if (!skinned) slab = box(g.s, at, size, 0.9f, true);
        else {
            MeshData d = enginetest::unitCubeMesh();
            const size_t n = d.positions.size() / 3u;
            for (size_t i = 0; i < n; ++i) {   // (the skin holds the slab's own size, the node none)
                d.positions[3u * i] *= size.x;
                d.positions[3u * i + 1u] *= size.y;
                d.positions[3u * i + 2u] *= size.z;
            }
            d.blendIndices.assign(n * 4u, 0);
            d.blendWeights.assign(n * 4u, 0.0f);
            for (size_t i = 0; i < n; ++i) d.blendWeights[4u * i] = 1.0f;
            SkeletonDesc rig;
            rig.id = "rigged-bounce";
            BoneDesc root;
            root.name = "root";
            rig.bones.push_back(root);
            PbrParams m;
            m.albedo = Colour(0.9f, 0.9f, 0.9f);
            m.roughness = 0.9f;
            m.specularColour = Colour(0.0f, 0.0f, 0.0f);
            slab = g.s->createNode();
            check(g.s->attachSkinnedMesh(slab, g.s->createMesh(d), g.s->createPbrMaterial(m), rig), "the skin");
            g.s->setNodeTransform(slab, at, Quat(), Vec3(1, 1, 1));
            const BonePose pose;
            g.s->setBonePoses(slab, &pose, 1u);
        }
        LightDesc l;
        l.type = LightType::Spot;
        l.intensity = 60.0f;
        l.range = 20.0f;
        l.spotAngleDegrees = 20.0f;
        l.castShadows = true;
        const NodeId lamp = g.s->createNode();
        const float half = 0.5f * 70.0f * float(kPi) / 180.0f;   // (down the node's -Y, turned to the slab)
        g.s->setNodeTransform(lamp, Vec3(0.0f, 3.0f, 2.5f), Quat(std::sin(half), 0.0f, 0.0f, std::cos(half)), Vec3(1, 1, 1));
        check(g.s->setLight(lamp, l), "the lamp");
        enginetest::testCameraLookAt(g.view, Vec3(0.0f, 3.0f, 2.0f), Vec3(0.0f, 0.0f, 0.0f));
        if (!light(e, g)) { check(false, "the GI"); return; }
        enginetest::declareRoutes(g.view, g.s, kRoutes, skinned ? "gi.rigged_bounce, skinned" : "gi.rigged_bounce");
        run(e, 300);
        int waited = 0;
        for (; waited < 1500 && g.s->published().gi.gather.photonFramesAtCap < 100u; ++waited) run(e, 1);
        rested = rested && waited < 1500;
        if (!readPicture(e, g.view, p[carded][skinned], judged)) { check(false, "the picture"); return; }
        std::printf("   %s, %s: the floor %.6f +- %.6f, at rest %d frames after the first 300\n", carded ? "cards" : "no card", skinned ? "skinned" : "static",
                    p[carded][skinned].all, p[carded][skinned].allSe, waited);
        if (k == 1) {
            g.s->removeNode(slab);
            run(e, 500);
            Picture bare;
            if (!readPicture(e, g.view, bare, judged)) { check(false, "the picture"); return; }
            gone = bare.all;
        }
        close(e, g);
    }
    e->setArm("cards.refuse", 0.0);
    check(rested, "every view comes to rest: a held skin is no mover");
    const auto against = [&](const Picture &a, const Picture &b, double &p99) {
        std::vector<double> z;
        for (size_t i = 0; i < std::min(a.mean.size(), b.mean.size()); ++i) {
            if (!judged(unsigned(i % 128u), unsigned(i / 128u))) continue;
            const double step = std::ldexp(a.mean[i], -10), code = a.mean[i] / 255.0;
            z.push_back(std::max(std::fabs(b.mean[i] - a.mean[i]) - code, 0.0) / std::sqrt(std::max(a.se[i] * a.se[i] + b.se[i] * b.se[i] + step * step / 12.0, 1e-20)));
        }
        p99 = percentile99(z);
        return 3.0 * std::hypot(a.allSe, b.allSe) + a.all / 255.0;
    };
    double p99 = 0.0, p99Cards = 0.0;
    const double bar = against(p[0][0], p[0][1], p99), cards = against(p[1][0], p[1][1], p99Cards);
    std::printf("LAW rigged_bounce.mean %.6f <= %.6f; rigged_bounce.p99 %.3f <= 3 (every card refused; the slab gone %.6f)\n", std::fabs(p[0][1].all - p[0][0].all), bar, p99, gone);
    std::printf("   PRINTED, NOT JUDGED: rigged_bounce.cards %.6f against %.6f, the 99th percentile %.3f\n", std::fabs(p[1][1].all - p[1][0].all), cards, p99Cards);
    check(p[0][0].all > 0.0 && std::fabs(p[0][1].all - p[0][0].all) <= bar && p99 <= 3.0, "the held skin lights the floor as the same static triangles do");
    check(p[0][1].all - gone > 3.0 * bar, "THE CONTROL: the slab lights the floor");
}

// ---- gi.far_world_anchored - A PROBE's LIGHT IS ITS PLACE's, WHEREVER THE HEAD STANDS ----------------------------------------------------
// The lattice follows the head, and a probe's value is a function of its world cell alone. A room lit from one side, every card refused, so what
// a wall gathers past the floor's first light is the cache's; two sessions, the head 2 m apart along the wall, each with its own lattice
// built from nothing. THE CACHE's PART is the picture less the picture without the cache's light (the arm far.off). THE LAW, at the wall's
// points both heads see, which the finest level covers at full weight from both (22 m): the same part, by `refused`'s laws (3), each pixel's
// error its four pictures' and the cache's published one on that part (a probe's mean stands still over the readings).
// THE SAME POINTS: the two cameras look along -z from 4 m, a pixel 1 / 16 m of the wall, so 2 m are 32 columns, two of the screen probes'
// cells. Judged two cells in from the picture's sides: a pixel's probes and their filter reach no further, and nearer the side they stand on one
// side of it alone. (The whole light is NOT compared: a cell is 1 m of this wall, and the screen's own first light reads 2 to 6 % apart
// from the two cameras; the cache's part, within 1 %.)
// THE CONTROL: that part is more than three times the bar. RED ONCE: the head's place fed into where a probe stands.
void anchored(Engine *e)
{
    constexpr unsigned kShift = 32u, kSide = 32u;
    e->setArm("cards.refuse", 1.0);
    run(e, 1);
    Picture p[2], q[2];   // (as shipped, the cache's light out)
    double told[2] = {};
    const auto judged = [](unsigned k, unsigned x, unsigned y) { return y >= 40u && y < 88u && (k ? x >= kSide && x < 128u - kSide - kShift : x >= kSide + kShift && x < 128u - kSide); };
    for (unsigned k = 0; k < 2u; ++k) {
        Stage g;
        if (!open(e, g)) { check(false, "the view, the scene, the rays"); return; }
        box(g.s, Vec3(0.0f, -0.5f, 0.0f), Vec3(14.0f, 1.0f, 8.0f), 0.7f, true);
        box(g.s, Vec3(0.0f, 2.0f, -2.5f), Vec3(14.0f, 4.0f, 1.0f), 0.7f, true);
        box(g.s, Vec3(0.0f, 2.0f, 3.5f), Vec3(14.0f, 4.0f, 1.0f), 0.7f, true);
        const NodeId lamp = g.s->createNode();
        g.s->setNodeTransform(lamp, Vec3(-2.0f, 5.0f, 0.5f), Quat(), Vec3(1, 1, 1));   // (it shines down its node's -Y)
        LightDesc l;
        l.type = LightType::Spot;
        l.intensity = 60.0f;
        l.range = 20.0f;
        l.spotAngleDegrees = 30.0f;
        l.castShadows = true;
        check(g.s->setLight(lamp, l), "the lamp");
        CameraDesc c;
        c.position = Vec3(k ? 1.0f : -1.0f, 2.0f, 2.0f);
        c.fovDegrees = 90.0f;
        g.view->setCamera(c);
        if (!light(e, g)) { check(false, "the GI"); return; }
        enginetest::declareRoutes(g.view, g.s, kRoutes, k ? "gi.far_world_anchored, 2 m on" : "gi.far_world_anchored");
        const auto state = [&] { return g.view->published().converged; };   // (the light gone to and fro: every probe's visits since it changed)
        int waited = 0;
        do { run(e, 1); ++waited; } while (!state().converged && waited < int(std::max(state().bound, 600u)));
        check(state().converged, "the view converges by its bound");
        std::printf("   converged after %d frames (bound %u), %u probes in use\n", waited, state().bound, g.s->published().gi.gather.farInUse);
        if (!readPicture(e, g.view, p[k], [&](unsigned x, unsigned y) { return judged(k, x, y); })) { check(false, "the picture"); return; }
        told[k] = std::max(double(g.s->published().gi.gather.farSe), 0.0) / std::sqrt(24.0);   // (an irradiance's directions: test_gi_far_pane.cpp)
        e->setArm("far.off", 1.0);
        run(e, 300);
        if (!readPicture(e, g.view, q[k], [&](unsigned x, unsigned y) { return judged(k, x, y); })) { check(false, "the picture"); return; }
        e->setArm("far.off", 0.0);
        close(e, g);
    }
    e->setArm("cards.refuse", 0.0);
    std::vector<double> z;
    for (unsigned y = 0; y < 128u; ++y)
        for (unsigned x = 0; x + kShift < 128u; ++x) {
            if (!judged(1u, x, y)) continue;
            const size_t a = y * 128u + x + kShift, b = y * 128u + x;
            const double v = p[0].mean[a] - q[0].mean[a], step = std::ldexp(p[0].mean[a], -10), cache = v * std::hypot(told[0], told[1]);
            const double var = p[0].se[a] * p[0].se[a] + q[0].se[a] * q[0].se[a] + p[1].se[b] * p[1].se[b] + q[1].se[b] * q[1].se[b] + cache * cache + step * step / 3.0;
            z.push_back(std::fabs(p[1].mean[b] - q[1].mean[b] - v) / std::sqrt(std::max(var, 1e-20)));
        }
    const double part[2] = { p[0].all - q[0].all, p[1].all - q[1].all }, off = std::fabs(part[1] - part[0]);
    const double bar = 3.0 * std::hypot(std::hypot(p[0].allSe, p[1].allSe), std::hypot(q[0].allSe, q[1].allSe)) + p[0].all / 255.0;
    std::printf("LAW far_world_anchored.mean %.6f <= %.6f; far_world_anchored.p99 %.3f <= 3 (%zu points; the cache's part %.6f and %.6f of %.6f and %.6f; its errors %.5f, %.5f)\n",
                off, bar, percentile99(z), z.size(), part[0], part[1], p[0].all, p[1].all, told[0], told[1]);
    check(!z.empty() && off <= bar && percentile99(z) <= 3.0, "the cache's light at the wall is the same from both places of the head");
    check(part[0] > 3.0 * bar, "THE CONTROL: the cache lights the wall");
}
}   // namespace

int main(int argc, char **argv)
{
    const std::string row = argc > 1 ? argv[1] : "";
    if (row != "refused" && row != "bus" && row != "window" && row != "cardless" && row != "far_copy" && row != "rigged" && row != "anchored") { std::printf("FAIL: test_gi_photon_twins refused | bus | window | cardless | far_copy | rigged | anchored\n"); return 2; }
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-photon-twins-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    run(e, 1);   // (an arm is taken at the next frame's top, and a scene reads this one when its light is built)
    if (row == "refused") refused(e); else if (row == "bus") bus(e); else if (row == "cardless") cardless(e);
    else if (row == "far_copy") farCopy(e); else if (row == "rigged") rigged(e); else if (row == "anchored") anchored(e); else window(e);
    std::printf("\n%s: %s (%d failures, %d frames)\n", row == "refused" ? "gi.refused_hits" : row == "bus" ? "gi.mover_sky" : row == "cardless" ? "gi.cardless_scene" :
                row == "far_copy" ? "gi.mirror_far_copy" : row == "rigged" ? "gi.rigged_bounce" : row == "anchored" ? "gi.far_world_anchored" : "gi.window_light", failures ? "FAILED" : "PASSED", failures, frames);
    return failures ? 1 : 0;
}
