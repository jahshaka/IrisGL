// photon_stage.h - WHAT THE NEW PHOTON's C++ ROWS SHARE (the arm photon.module): the count of failures and frames, a box with or
// without cards, an offscreen view of the diffuse light, the light switched on, a picture read as a mean over readings.
#pragma once
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/GiCards.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/Lights.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Overlay.h"
#include "jahshaka/engine/Pictures.h"
#include "jahshaka/engine/Published.h"
#include "jahshaka/engine/Reference.h"
#include "jahshaka/engine/Sky.h"
#include "../support/enginetesthelpers.h"
#include "card_rounds.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace jahshaka::engine;

namespace {
constexpr int kReadings = 16, kApart = 30;
constexpr double kPi = 3.14159265358979;
int failures = 0, frames = 0;
void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
    if (!ok) ++failures;
}
void run(Engine *e, int n) { enginetest::frames(e, n); frames += n; }

NodeId box(Scene *s, const Vec3 &at, const Vec3 &size, float albedo, bool carded, bool movable = false)
{
    const NodeId node = s->createNode();
    if (movable) s->setNodeMovable(node, true);
    MeshData d = enginetest::unitCubeMesh();
    if (carded) d.cards = enginetest::boxCards(0.5f);
    PbrParams p;
    p.albedo = Colour(albedo, albedo, albedo);
    p.roughness = 0.9f;
    p.specularColour = Colour(0.0f, 0.0f, 0.0f);
    s->attachMesh(node, s->createMesh(d), s->createPbrMaterial(p));
    enginetest::poseRegistry()[s][node] = enginetest::NodePose{};
    s->setNodeTransform(node, at, Quat(), size);
    return node;
}

struct Stage {
    View *view = nullptr;
    Scene *s = nullptr;
};
const auto kRoutes = enginetest::Routes().gather().cards().store().photon();
bool open(Engine *e, Stage &g)
{
    g.view = e->createOffscreenView("twins", 128, 128, Colour(0, 0, 0), OffscreenContract::StillPicture);
    g.s = e->createScene("twins");
    if (!g.view || !g.s || !enginetest::requireRays(e, "the gather's rays")) return false;
    g.view->setScene(g.s);
    PostFxDesc fx;
    fx.allowOffscreen = true;
    fx.hdrReadback = true;
    g.view->setPostFx(fx);
    g.s->setPhotonView(PhotonView::Diffuse);
    return true;
}
/// (each fixture declares its own route after it, source.testing_rules R16: `kRoutes`)
bool light(Engine *e, Stage &g)
{
    GiParams gi;
    gi.mode = GiMode::Vct;
    gi.quality = GiQuality::High;
    gi.ddgi = GiToggle::Off;
    gi.cards = true;
    gi.bounces = true;
    if (!g.s->setGlobalIllumination(gi)) return false;
    e->waitForAsyncShaders();
    return true;
}
void close(Engine *e, Stage &g)
{
    GiParams off;
    off.mode = GiMode::Off;
    g.s->setGlobalIllumination(off);
    run(e, 2);
    g.view->setScene(nullptr);
    failures += enginetest::destroyView(e, g.view);
    e->destroyScene(g.s);
    run(e, 2);
}

/// The green channel over kReadings readings: a pixel's mean and its error, and the same of the mean over the pixels `judged` keeps.
struct Picture {
    std::vector<double> mean, se;
    double all = 0.0, allSe = 0.0;
};
template <class Judged>
bool readPicture(Engine *e, View *view, Picture &out, const Judged &judged)
{
    std::vector<double> squares, means;
    for (int k = 0; k < kReadings; ++k) {
        run(e, kApart);
        ImageF img;
        if (!view->readPixelsHdr(img) || !img.width) return false;
        const size_t n = size_t(img.width) * img.height;
        out.mean.resize(n, 0.0);
        squares.resize(n, 0.0);
        double sum = 0.0, kept = 0.0;
        for (size_t i = 0; i < n; ++i) {
            const double v = img.rgba[i * 4u + 1u];
            out.mean[i] += v / kReadings;
            squares[i] += v * v / kReadings;
            if (judged(unsigned(i % img.width), unsigned(i / img.width))) { sum += v; kept += 1.0; }
        }
        means.push_back(kept > 0.0 ? sum / kept : 0.0);
    }
    for (size_t i = 0; i < squares.size(); ++i)
        out.se.push_back(std::sqrt(std::max(squares[i] - out.mean[i] * out.mean[i], 0.0) / (kReadings - 1)));
    for (double m : means) out.all += m / kReadings;
    double off = 0.0;
    for (double m : means) off += (m - out.all) * (m - out.all);
    out.allSe = std::sqrt(off / (kReadings - 1) / kReadings);
    return true;
}
double percentile99(std::vector<double> z)
{
    if (z.empty()) return 1e30;
    std::sort(z.begin(), z.end());
    return z[size_t(std::ceil(0.99 * double(z.size()))) - 1u];
}
}   // namespace
