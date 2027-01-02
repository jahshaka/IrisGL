#include "labreference.h"

#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/Config.h"
#include "jahshaka/engine/PhotonStatus.h"
#include "jahshaka/engine/Overlay.h"
#include "jahshaka/engine/Pictures.h"
#include "jahshaka/engine/Published.h"
#include "jahshaka/engine/Reference.h"
#include "referee/displaycode.h"
#include "referee/referencelaw.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <type_traits>
#include <vector>

using namespace jahshaka::engine;

namespace lab {

namespace {

constexpr size_t kTerms = size_t(ReferenceTerm::Count);

/// A stored take as the file holds it (labreference.h THE FILE).
struct Take {
    std::string key;
    unsigned width = 0, height = 0, cameras = 1, batches = 0, samples = 0;
    uint32_t seed = 1;
    unsigned bounces = 0;       ///< the path's cap (ReferenceQuestion::bounces)
    unsigned long long counts[4] = { 0, 0, 0, 0 };
    std::vector<uint8_t> pure;
    std::vector<double> mean[kTerms], se[kTerms], even[kTerms];
    std::vector<double> hits;   ///< the expected BRDF lamp hits a pixel (ReferenceAnswer::lampHits)
    ReferenceEnvironment env;   ///< the driver and the card it was traced on
};

constexpr int kJrefVersion = 3;

std::string takePath(const ReferenceContext &ctx, const std::string &file)
{
    return !file.empty() && file[0] == '/' ? file : ctx.dir + "/" + file + ".jref";
}

ReferenceOutcome refused(const std::string &why)
{
    ReferenceOutcome o;
    o.refused = true;
    o.why = why;
    o.laws = false;
    std::printf("LAB REFUSED reference: %s\n", why.c_str());
    std::fflush(stdout);
    return o;
}

std::string refusalNames(const ReferenceAnswer &a)
{
    std::string s;
    for (const ReferenceRefused &r : a.refusals) s += std::string(s.empty() ? "" : ", ") + referenceRefusalName(r.what);
    return s;
}

/// THE FIRST EYE of a command (0 left, 1 right; `both` starts at the left).
unsigned firstEye(const std::string &eye) { return eye == "right" ? 1u : 0u; }

/// The question of the view's whole picture (the command's eye or eyes, its clear colour), at the context's size; false
/// (why) when the view gives no such camera.
bool viewQuestion(const ReferenceContext &ctx, const std::string &eye, unsigned width, unsigned height, ReferenceQuestion &q,
                  std::string &why)
{
    q = ReferenceQuestion();
    q.width = width;
    q.height = height;
    q.cameras = eye == "both" ? 2u : 1u;
    for (unsigned k = 0; k < q.cameras; ++k)
        if (!ctx.view->referenceCamera(q.camera[k], firstEye(eye) + k)) {
            why = "the view's camera: " + ctx.engine->lastError();
            return false;
        }
    const Colour bg = ctx.view->pushedBackground();
    q.background[0] = bg.r;
    q.background[1] = bg.g;
    q.background[2] = bg.b;
    return true;
}

/// THE KEY of an answer's parts, by the one law's framing (referencelaw.h referenceKey); "" (why) when it has none.
std::string keyOf(const ReferenceAnswer &a, std::string &why)
{
    if (!a.refusals.empty()) { why = "the scene is refused: " + refusalNames(a); return std::string(); }
    if (!a.keyWhy.empty()) { why = a.keyWhy; return std::string(); }
    std::vector<enginetest::RefKeyPart> parts;
    for (const ReferenceKeyPart &p : a.keyParts) parts.push_back({ p.name, p.bytes });
    const std::string key = enginetest::referenceKey(parts);
    if (key.empty()) why = "the engine's key parts are not the law's (a part missing, extra or out of order)";
    return key;
}

bool writeTake(const std::string &path, const Take &t)
{
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f << "jref " << kJrefVersion << "\nkey " << t.key << "\nsize " << t.width << ' ' << t.height << "\ncameras " << t.cameras << "\nbatches "
      << t.batches << "\nsamples " << t.samples << "\nseed " << t.seed << "\nbounces "
      << t.bounces << "\ncounts " << t.counts[0] << ' ' << t.counts[1] << ' ' << t.counts[2] << ' ' << t.counts[3]
      << "\ndriver " << t.env.driver << "\ngpu " << t.env.gpu << "\nend\n";
    f.write(reinterpret_cast<const char *>(t.pure.data()), std::streamsize(t.pure.size()));
    for (size_t k = 0; k < kTerms; ++k)
        for (const std::vector<double> *v : { &t.mean[k], &t.se[k], &t.even[k] })
            f.write(reinterpret_cast<const char *>(v->data()), std::streamsize(v->size() * sizeof(double)));
    f.write(reinterpret_cast<const char *>(t.hits.data()), std::streamsize(t.hits.size() * sizeof(double)));
    return bool(f);
}

bool readTake(const std::string &path, Take &t, std::string &why)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) { why = "no take " + path; return false; }
    std::string line;
    bool magic = false, ended = false;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        std::string w;
        in >> w;
        if (w == "jref") { int v = 0; in >> v; magic = v == kJrefVersion; }
        else if (w == "key") in >> t.key;
        else if (w == "size") in >> t.width >> t.height;
        else if (w == "cameras") in >> t.cameras;
        else if (w == "batches") in >> t.batches;
        else if (w == "samples") in >> t.samples;
        else if (w == "seed") in >> t.seed;
        else if (w == "bounces") in >> t.bounces;
        else if (w == "counts") in >> t.counts[0] >> t.counts[1] >> t.counts[2] >> t.counts[3];
        else if (w == "driver" || w == "gpu") {   // the rest of the line (a card's ids hold spaces)
            std::string v;
            std::getline(in >> std::ws, v);
            (w == "driver" ? t.env.driver : t.env.gpu) = v;
        } else if (w == "end") { ended = true; break; }
    }
    const size_t pixels = size_t(t.width) * t.height * t.cameras;
    if (!magic || !ended || !pixels || t.env.driver.empty() || t.env.gpu.empty()) {
        why = path + " is not a jref " + std::to_string(kJrefVersion) + " take (another version is taken again, never read)";
        return false;
    }
    t.pure.resize(pixels);
    f.read(reinterpret_cast<char *>(t.pure.data()), std::streamsize(pixels));
    for (size_t k = 0; k < kTerms; ++k)
        for (std::vector<double> *v : { &t.mean[k], &t.se[k], &t.even[k] }) {
            v->resize(pixels * 3u);
            f.read(reinterpret_cast<char *>(v->data()), std::streamsize(v->size() * sizeof(double)));
        }
    t.hits.resize(pixels);
    f.read(reinterpret_cast<char *>(t.hits.data()), std::streamsize(pixels * sizeof(double)));
    if (!f) { why = path + " is short of its doubles"; return false; }
    return true;
}

/// The view's radiance, three takes apart by THE GAP (labreference.h: 5 x the gather's published history, read live;
/// its floor when none is published) - referencelaw.h's E1, E2, E3. THEIR NOISE IS INDEPENDENT: a converged view's mean goes on
/// lengthening and its takes would share their frames, so they are drawn at the first cap (the arm gather.historyFrames), one gap after it is set.
bool engineTakes(const ReferenceContext &ctx, ImageF (&takes)[3], std::string &why)
{
    const unsigned h = ctx.scene->published().gi.gather.historyFrames;
    const int gap = h ? kReferenceTakeHistories * int(h) : kReferenceTakeGapFloorFrames;
    std::printf("LAB REFERENCE the takes %d frames apart (the gather's history %u)\n", gap, h);
    std::fflush(stdout);
    double before = 0.0;
    for (const ArmInfo &a : ctx.engine->arms())
        if (a.name == "gather.historyFrames") before = a.value;
    bool read = true;
    const auto hold = [&](double v) { ctx.engine->request([&](Engine &e) { read = e.setArm("gather.historyFrames", v) && read; }); };
    hold(before > 0.0 ? before : double(h ? h : 10u));
    for (int k = 0; k < 3 && read; ++k) {
        ctx.frames(gap);
        read = ctx.view->readPixelsHdr(takes[k]);
    }
    if (!read) why = "the view's radiance: " + ctx.engine->lastError();
    hold(before);
    return read;
}

/// The planes of one channel over a region [x0, x1) x [y0, y1) of a w-wide picture.
enginetest::RefPlane crop(const std::vector<double> &rgb, unsigned w, const unsigned (&r)[4], int ch)
{
    enginetest::RefPlane p;
    p.w = int(r[2] - r[0]);
    p.h = int(r[3] - r[1]);
    for (unsigned y = r[1]; y < r[3]; ++y)
        for (unsigned x = r[0]; x < r[2]; ++x) p.v.push_back(rgb[(size_t(y) * w + x) * 3u + size_t(ch)]);
    return p;
}

/// Eye `eye`'s half (a mono view's whole picture) of the view's radiance, w x h; false when the picture is another size.
bool rgbOf(const ImageF &img, unsigned eye, unsigned w, unsigned h, std::vector<double> &v)
{
    if (img.height != h || img.width % w || eye >= img.width / w) return false;
    v.resize(size_t(w) * h * 3u);
    for (size_t y = 0; y < h; ++y)
        for (size_t x = 0; x < w; ++x)
            for (size_t c = 0; c < 3u; ++c) v[(y * w + x) * 3u + c] = double(img.rgba[(y * img.width + eye * w + x) * 4u + c]);
    return true;
}

/// THE GLINT (`glint x0,y0,x1,y1`; printed, it judges nothing): a window's light over its own median, summed over the three
/// channels - the bright spot without what stands behind it: its energy and its centroid (pixels), the picture's against the take's.
void printGlint(const std::string &name, unsigned w, const unsigned (&r)[4], const std::vector<double> &mean, const std::vector<double> (&takes)[3])
{
    double at[2][3] = {};   // [the take, the picture]: energy, x, y
    for (int side = 0; side < 2; ++side) {
        std::vector<double> v;
        for (unsigned y = r[1]; y < r[3]; ++y)
            for (unsigned x = r[0]; x < r[2]; ++x) {
                double s = 0.0;
                for (size_t c = 0; c < 3u; ++c) {
                    const size_t i = (size_t(y) * w + x) * 3u + c;
                    s += side ? (takes[0][i] + takes[1][i] + takes[2][i]) / 3.0 : mean[i];
                }
                v.push_back(s);
            }
        std::vector<double> sorted = v;
        std::nth_element(sorted.begin(), sorted.begin() + std::ptrdiff_t(sorted.size() / 2u), sorted.end());
        const double median = sorted[sorted.size() / 2u];
        for (size_t i = 0; i < v.size(); ++i) {
            const double e = std::max(v[i] - median, 0.0);
            at[side][0] += e;
            at[side][1] += e * double(r[0] + i % (r[2] - r[0]));
            at[side][2] += e * double(r[1] + i / (r[2] - r[0]));
        }
        for (int k = 1; k < 3; ++k) at[side][k] /= std::max(at[side][0], 1e-30);
    }
    std::printf("LAB REFERENCE %s the glint in %u,%u,%u,%u: energy %.4g against %.4g (%+.2f %%), centroid %.2f %.2f against %.2f %.2f "
                "(dx %+.3f dy %+.3f px)\n", name.c_str(), r[0], r[1], r[2], r[3], at[1][0], at[0][0],
                100.0 * (at[1][0] / std::max(at[0][0], 1e-30) - 1.0), at[1][1], at[1][2], at[0][1], at[0][2], at[1][1] - at[0][1],
                at[1][2] - at[0][2]);
}

/// The one law over each channel of `term` (the reference: mean, SE, its even half; the odd half 2 x mean - even) against
/// three engine takes, the LAW lines `ref.<name>.<r|g|b>.*` printed. OUTSIDE is printed and gates nothing.
/// THE PRECONDITION: both bars are a 1 % floor and the takes' own noise; the comparison judges only while the noise adds at
/// most the floor again to BIAS's bar (a miss of twice the floor always fails) and leaves STRUCTURE's at its floor at every
/// lag (a wide bar at a lag that is not the reported one hides a pattern there). Else
/// it is REFUSED, never judged on the wider bar (more paths a take, a larger region) - and only said when it is a `measure`.
ReferenceOutcome judge(const std::string &name, unsigned w, unsigned h, const unsigned (&r)[4], unsigned batches,
                       const std::vector<double> &mean, const std::vector<double> &se, const std::vector<double> &even,
                       const std::vector<uint8_t> &pure, const std::vector<double> &hits,
                       const std::vector<double> (&takes)[3], const std::string &storedKey, const std::string &liveKey,
                       bool measure)
{
    ReferenceOutcome o;
    std::vector<double> odd(mean.size());
    for (size_t i = 0; i < mean.size(); ++i) odd[i] = 2.0 * mean[i] - even[i];
    std::vector<double> pureRgb(size_t(w) * h * 3u), hitsRgb(size_t(w) * h * 3u, 0.0);
    for (size_t i = 0; i < size_t(w) * h; ++i) pureRgb[i * 3u] = pure[i];
    for (size_t i = 0; i < hits.size() && i < size_t(w) * h; ++i) hitsRgb[i * 3u] = hits[i];
    static const char *const kChannel[] = { "r", "g", "b" };
    constexpr double kFloor = 1.0;   // %, both laws' (referencelaw.h BIAS, STRUCTURE)
    std::string noisy;
    for (int c = 0; c < 3; ++c) {
        enginetest::RefLawInput in;
        in.ref = crop(mean, w, r, c);
        in.refSe = crop(se, w, r, c);
        in.refHalfA = crop(even, w, r, c);
        in.refHalfB = crop(odd, w, r, c);
        in.refBatches = int(batches);
        in.take1 = crop(takes[0], w, r, c);
        in.take2 = crop(takes[1], w, r, c);
        in.take3 = crop(takes[2], w, r, c);
        in.halfCode = in.ref;
        for (double &v : in.halfCode.v) v = 0.5 * enginetest::oneCodeAt(v);
        for (double v : crop(pureRgb, w, r, 0).v) in.pure.push_back(uint8_t(v != 0.0));
        if (!hits.empty()) in.hits = crop(hitsRgb, w, r, 0);
        in.storedKey = storedKey;
        in.liveKey = liveKey;
        const enginetest::RefLawResult res = enginetest::judgeAgainstReference(in);
        enginetest::printReferenceLaws(name + "." + kChannel[c], res);
        if (res.refused) {   // a refusal is the comparison's, never a channel's: said once
            o.refused = true;
            o.why = res.why;
            o.laws = false;
            return o;
        }
        std::printf("LAB REFERENCE %s.%s the bias with its sign %+.3f %%\n", name.c_str(), kChannel[c], res.bias);
        if (noisy.empty() && !(res.biasBar - kFloor <= kFloor && res.structureBarWidest <= kFloor)) {
            char s[256];
            std::snprintf(s, sizeof s, "takes too noisy to judge (%s: the noise's part of the bias bar %.3g %%, the structure "
                          "bar %.3g %%, each at most %g; an error the takes share on a few pixels widens it too)", kChannel[c], res.biasBar - kFloor, res.structureBarWidest, kFloor);
            noisy = s;
        }
        o.laws = o.laws && res.biasOk() && res.structureOk();
        if (res.outsideRefused) o.outsideWhy = res.outsideWhy;
        o.bias = res.bias;
        o.outside = res.outside;
    }
    if (!noisy.empty() && !measure) return refused(name + ": " + noisy);
    if (!noisy.empty()) std::printf("LAB REFERENCE %s: %s\n", name.c_str(), noisy.c_str());
    o.laws = o.laws || measure;
    return o;
}

/// THE ENGINE's PICTURE OF A TERM (the lead's ruling, PHOTON-S0S: a term is judged against that term, never against the
/// whole picture): `whole` the picture itself (PhotonView::Off), `indirect_d` THE OPAQUE SURFACES' indirect diffuse alone
/// (PhotonView::Diffuse), `indirect_s` their specular environment alone (PhotonView::Reflections) - each the one lighting
/// text's own term, written before the tonemap the HDR readback reads (Overlay.h). emit, direct_d and direct_s have no
/// picture of their own in the engine: REFUSED by name (the raster's direct light is judged by reference.material_parity).
bool showTerm(const ReferenceContext &ctx, const std::string &term, std::string &why)
{
    PhotonView v;
    if (term == "whole") v = PhotonView::Off;
    else if (term == "indirect_d") v = PhotonView::Diffuse;
    else if (term == "indirect_s") v = PhotonView::Reflections;
    else { why = "the engine has no picture of " + term + " alone (its direct light: reference.material_parity)"; return false; }
    // (PublishedFrame::photonViewRefusals is not read: it speaks of the PRESENTED overlay - an offscreen view is erased from
    // its list, OgrePhotonView.cpp:230 - while the term is written on the view's own chain, ChainDesc::photonTerm)
    if (!ctx.showTerm) {
        why = "no term view here (the context shows none): only `self` compares";
        return false;
    }
    if (!ctx.showTerm(v)) { why = "the engine's picture of " + term + " was not shown and rested"; return false; }
    return true;
}

ReferenceOutcome take(const ReferenceContext &ctx, const ReferenceCommand &cmd)
{
    ReferenceQuestion q;
    std::string why;
    if (!viewQuestion(ctx, cmd.eye, ctx.width, ctx.height, q, why)) return refused(why);
    q.batches = cmd.batches;
    q.samplesPerBatch = cmd.paths;
    q.bounces = cmd.bounces;
    q.key = true;
    ReferenceAnswer a;
    if (!ctx.scene->reference(q, a)) return refused("Scene::reference: " + ctx.engine->lastError());
    Take t;
    t.key = keyOf(a, why);
    if (t.key.empty()) return refused("take " + cmd.file + ": " + why);
    t.width = a.width;
    t.height = a.height;
    t.cameras = a.cameras;
    t.batches = a.batches;
    t.samples = a.samplesPerBatch;
    t.seed = q.seed;
    t.bounces = q.bounces;
    t.counts[0] = a.cutPaths;
    t.counts[1] = a.nonFinite;
    t.counts[2] = a.strays;
    t.counts[3] = a.skyEscapes;
    t.pure = a.pure;
    for (size_t k = 0; k < kTerms; ++k) {
        t.mean[k] = a.mean[k];
        t.se[k] = a.se[k];
        t.even[k] = a.evenMean[k];
    }
    t.hits = a.lampHits;
    t.env = referenceEnvironment(*ctx.engine);
    const std::string path = takePath(ctx, cmd.file);
    if (!writeTake(path, t)) return refused("take " + cmd.file + ": " + path + " could not be written");
    std::printf("LAB REFERENCE TAKE %s key %s eye %s size %ux%u batches %u of %u paths (%u paths a pixel), bounces %u%s; driver %s "
                "gpu %s\n", path.c_str(), t.key.c_str(), cmd.eye.c_str(), t.width, t.height, t.batches, t.samples, t.batches * t.samples,
                t.bounces, t.bounces ? "" : " (uncut)", t.env.driver.c_str(), t.env.gpu.c_str());
    std::fflush(stdout);
    return ReferenceOutcome();
}

size_t termIndex(const std::string &term)
{
    const std::vector<std::string> &n = referenceTermNames();
    for (size_t k = 0; k < n.size(); ++k)
        if (n[k] == term) return k;
    return kTerms - 1u;
}

ReferenceOutcome compare(const ReferenceContext &ctx, const ReferenceCommand &cmd)
{
    Take t;
    std::string why;
    if (!readTake(takePath(ctx, cmd.file), t, why)) return refused("compare " + cmd.file + ": " + why);
    // THE ENVIRONMENT: a take is the truth of the driver and the card it was traced on, as every card record is
    const ReferenceEnvironment here = referenceEnvironment(*ctx.engine);
    if (!(t.env == here))
        return refused("compare " + cmd.file + ": another environment - the take's driver " + t.env.driver + " gpu " +
                       t.env.gpu + ", this run's driver " + here.driver + " gpu " + here.gpu + " (take it again here)");
    // THE LIVE KEY: the same question asked of the scene now (its size and seed the take's, the view's camera now)
    std::string liveKey;
    ReferenceQuestion q;
    if (viewQuestion(ctx, cmd.eye, t.width, t.height, q, why)) {
        q.seed = t.seed;
        q.bounces = t.bounces;
        q.keyOnly = true;
        ReferenceAnswer a;
        if (!ctx.scene->reference(q, a)) why = "Scene::reference: " + ctx.engine->lastError();
        else liveKey = keyOf(a, why);
    }
    if (liveKey.empty()) std::printf("LAB REFERENCE no live key: %s\n", why.c_str());
    const size_t k = termIndex(cmd.term);
    // ONE EYE's PART of a stored array, camera-major
    const auto eyeOf = [&](const auto &all, unsigned eye) {
        const size_t n = all.size() / t.cameras;
        return std::remove_cv_t<std::remove_reference_t<decltype(all)>>(all.begin() + std::ptrdiff_t(eye * n),
                                                                        all.begin() + std::ptrdiff_t((eye + 1u) * n));
    };
    std::vector<double> takes[2][3];
    if (cmd.self) {
        for (unsigned eye = 0; eye < t.cameras; ++eye)
            for (std::vector<double> &e : takes[eye]) e = eyeOf(t.mean[k], eye);
    } else if (liveKey == t.key) {   // the view's takes only for a comparison that can stand
        ImageF img[3];
        if (!showTerm(ctx, cmd.term, why) || !engineTakes(ctx, img, why)) return refused("compare " + cmd.file + ": " + why);
        for (unsigned eye = 0; eye < t.cameras; ++eye)
            for (int j = 0; j < 3; ++j)
                if (!rgbOf(img[j], firstEye(cmd.eye) + eye, t.width, t.height, takes[eye][j]))
                    return refused("compare " + cmd.file + ": the view's picture is " + std::to_string(img[j].width) + "x" +
                                   std::to_string(img[j].height) + ", the take " + std::to_string(t.width) + "x" +
                                   std::to_string(t.height));
    } else {   // the law refuses on the key first
        for (unsigned eye = 0; eye < t.cameras; ++eye)
            for (std::vector<double> &e : takes[eye]) e.assign(t.mean[k].size() / t.cameras, 0.0);
    }
    unsigned r[4] = { 0, 0, t.width, t.height };
    if (cmd.hasRegion) {
        if (cmd.region[2] > t.width || cmd.region[3] > t.height) return refused("compare: the region lies outside the take");
        std::memcpy(r, cmd.region, sizeof r);
    }
    if (cmd.hasGlint && (cmd.glint[2] > t.width || cmd.glint[3] > t.height)) return refused("compare: the glint's window lies outside the take");
    // THE NEW MODULE's RAYS (photon.module): a hit with no valid card gives no light, so one such hit fails the comparison
    // below, a `measure` too (`uncarded` alone prints it): its light is missing from the picture, whatever the laws read
    const GatherStatus g = ctx.scene->published().gi.gather;
    if (g.photonHits)
        std::printf("LAB REFERENCE the gather's rays: %u hit, %u of them no valid card (%.4f %%), %u a one-sided back; %u shadow rays\n",
                    g.photonHits, g.photonHitsNoCard, 100.0 * double(g.photonHitsNoCard) / double(g.photonHits), g.photonHitsBack,
                    g.photonShadowRays);
    if (g.photonHits)
        std::printf("LAB REFERENCE the gather's mean: %u frames at its cap, its published error %.3f %%; %u pixels (%.3f %%) lit by the far "
                    "cache at their own point\n", g.photonFramesAtCap, 100.0 * double(g.photonSe), g.photonFarPixels,
                    100.0 * double(g.photonFarPixels) / std::max(double(g.targetW) * double(g.targetH), 1.0));
    // the LAW lines' name: the take's own (a stored take named by its path: its stem, ref.<scene>.<term>.<c>.*)
    const std::string name = std::filesystem::path(cmd.file).stem().string() + "." + cmd.term;
    ReferenceOutcome out;
    if (g.photonHitsNoCard && !cmd.uncarded) {
        out.laws = false;
        std::printf("LAB FAILED reference %s: %u of the gather's %u hits had no valid card (0 expected)\n", name.c_str(),
                    g.photonHitsNoCard, g.photonHits);
    }
    for (unsigned eye = 0; eye < t.cameras; ++eye) {
        const ReferenceOutcome one =
            judge(t.cameras == 2u ? name + (eye ? ".right" : ".left") : name, t.width, t.height, r, t.batches, eyeOf(t.mean[k], eye),
                  eyeOf(t.se[k], eye), eyeOf(t.even[k], eye), eyeOf(t.pure, eye), eyeOf(t.hits, eye), takes[eye], t.key, liveKey,
                  cmd.measure);
        if (one.refused) return one;
        if (cmd.hasGlint) printGlint(t.cameras == 2u ? name + (eye ? ".right" : ".left") : name, t.width, cmd.glint, eyeOf(t.mean[k], eye), takes[eye]);
        const bool laws = out.laws && one.laws;
        out = one;
        out.laws = laws;
    }
    return out;
}

ReferenceOutcome region(const ReferenceContext &ctx, const ReferenceCommand &cmd)
{
    if (cmd.region[2] > ctx.width || cmd.region[3] > ctx.height) return refused("region: it lies outside the picture");
    ReferenceQuestion q;
    std::string why;
    if (!showTerm(ctx, cmd.term, why)) return refused("region: " + why);
    if (!viewQuestion(ctx, cmd.eye, ctx.width, ctx.height, q, why)) return refused(why);
    const unsigned *g = cmd.region;
    q.camera[0] = referenceRegionCamera(q.camera[0], ctx.width, ctx.height, g[0], g[1], g[2], g[3]);
    q.width = g[2] - g[0];
    q.height = g[3] - g[1];
    q.batches = cmd.batches;
    ReferenceAnswer a;
    if (!ctx.scene->reference(q, a)) return refused("Scene::reference: " + ctx.engine->lastError());
    if (!a.refusals.empty()) return refused("region: the scene is refused: " + refusalNames(a));
    ImageF img[3];
    if (!engineTakes(ctx, img, why)) return refused("region: " + why);
    std::vector<double> takes[3];
    const unsigned whole[4] = { g[0], g[1], g[2], g[3] };
    for (int j = 0; j < 3; ++j) {
        std::vector<double> rgb;
        if (!rgbOf(img[j], 0u, ctx.width, ctx.height, rgb)) return refused("region: the view's picture is not its size");
        std::vector<double> &e = takes[j];
        for (unsigned y = whole[1]; y < whole[3]; ++y)
            for (unsigned x = whole[0]; x < whole[2]; ++x)
                for (int c = 0; c < 3; ++c) e.push_back(rgb[(size_t(y) * ctx.width + x) * 3u + size_t(c)]);
    }
    const size_t k = termIndex(cmd.term);
    const unsigned all[4] = { 0, 0, q.width, q.height };
    return judge("region." + cmd.term, q.width, q.height, all, a.batches, a.mean[k], a.se[k], a.evenMean[k], a.pure,
                 a.lampHits, takes, "live", "live", false);
}

}   // namespace

ReferenceEnvironment referenceEnvironment(const Engine &engine)
{
    ReferenceEnvironment e;
    e.driver = engine.deviceInfo().driverVersion;
    if (e.driver.empty()) e.driver = "?";
    // every display-class PCI device (class 0x03xxxx) in bus order, as the records' card field names it
    std::vector<std::string> devices;
    std::error_code ec;
    for (const auto &d : std::filesystem::directory_iterator("/sys/bus/pci/devices", ec)) devices.push_back(d.path().string());
    std::sort(devices.begin(), devices.end());
    const auto word = [](const std::string &path) {
        std::ifstream f(path);
        std::string w;
        f >> w;
        return w.size() > 2 ? w.substr(2) : std::string();   // "0x10de" -> "10de"
    };
    for (const std::string &d : devices) {
        std::ifstream c(d + "/class");
        std::string cls;
        c >> cls;
        if (cls.compare(0, 4, "0x03") != 0) continue;
        const std::string ids = word(d + "/vendor") + ":" + word(d + "/device") + " " + word(d + "/subsystem_vendor") + ":" +
                                word(d + "/subsystem_device");
        e.gpu += (e.gpu.empty() ? "[" : ";[") + ids + "]";
    }
    if (e.gpu.empty()) e.gpu = "?";
    return e;
}

ReferenceOutcome runReference(const ReferenceContext &ctx, const ReferenceCommand &cmd)
{
    if (!ctx.engine || !ctx.scene || !ctx.view) return refused("no engine, scene or view");
    switch (cmd.mode) {
    case ReferenceMode::Take: return take(ctx, cmd);
    case ReferenceMode::Compare: return compare(ctx, cmd);
    case ReferenceMode::Region: return region(ctx, cmd);
    }
    return refused("no such mode");
}

}   // namespace lab
