// gi.card_trace_calls - THE CARDS' BOUNCE COUNTS ITS TRACE CALLS, AND THE COUNT IS CONSERVED (the arm photon.module; the lead
// repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P2).
// THE UNIT: the cards' schedule charges a card in TRACE CALLS (photon/cards/CardSchedule.h) - every ray query the bounce's ray
// job starts, counted where the query starts (jah_rq_alpha.glsl's JAH_RQ_INIT under JAH_RQ_COUNT_TRACES) and read back some
// frames later as a COUNT (CardCacheStatus::bounce), never a clock.
// THE CLOSED FORM (jah_photon_ray.glsl, read at its lines): a ray starts its near query; one that leaves it with no hit starts
// the far copies' query; nothing else starts one. THE FIXTURE: a 4 x 3 x 4 m room of 0.4 m slabs with no roof and a block on
// its floor, matte: rays that hit and rays that leave. Every surface is flat and its normal its card's axis, so no direction
// of a texel's hemisphere lies under the surface and every texel sends all its rays.
// THE LAWS, exact integers over every dispatch read back:
//   (1) calls = rays + far rays: the counter misses no query and adds none;
//   (2) rays = CardSchedule.h's rays a texel x the texels gathered: the charge's own count;
//   (3) hits + the sky's = rays: every ray is answered once;
//   (4) calls <= the schedule's charge of those texels.
// THE CONTROL: hits, far rays and sky rays all above 0, so no term of (1) and (3) is empty.
// RED ONCE: the far query's own count (count.far, jah_photon_ray.glsl) dropped.
// IT PRINTS the GPU time a call (the monitor's photon.cards.trace spans over the calls of as many dispatches): a MEASURE.
// A fixture (the engine alone, one small offscreen view). Counted in frames.
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/GiCards.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Monitor.h"
#include "jahshaka/engine/Published.h"
#include "../support/enginetesthelpers.h"
#include "photon/cards/CardSchedule.h"

#include <cstdio>
#include <vector>
using namespace jahshaka::engine;

namespace {
int g_fail = 0;
void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
    if (!ok) ++g_fail;
}
void box(Scene *s, const Vec3 &at, const Vec3 &size, MaterialId mat)
{
    const NodeId node = s->createNode();
    MeshData d = enginetest::unitCubeMesh();
    d.cards = enginetest::boxCards(0.5f);
    s->attachMesh(node, s->createMesh(d), mat);
    enginetest::setNodePosition(s, node, at);
    enginetest::setNodeScale(s, node, size);
}
}   // namespace

int main()
{
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-card-trace-calls-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    enginetest::frames(e, 1);   // (an arm is taken at the next frame's top, and a scene reads this one when its light is built)
    View *view = e->createOffscreenView("card_trace_calls", 256, 256, Colour(0, 0, 0), OffscreenContract::StillPicture);
    Scene *scene = e->createScene("card_trace_calls");
    if (!view || !scene) { std::printf("FAIL: view/scene\n"); return 1; }
    view->setScene(scene);
    if (!enginetest::requireRays(e, "the cards' bounce is traced")) return 1;
    PostFxDesc fx;
    fx.allowOffscreen = true;
    view->setPostFx(fx);
    enginetest::declareRoutes(view, scene, enginetest::Routes().gather().cards().store().photon(), "gi.card_trace_calls's view");
    PbrParams matte;
    matte.albedo = Colour(0.6f, 0.6f, 0.6f);
    matte.roughness = 0.9f;
    matte.specularColour = Colour(0.0f, 0.0f, 0.0f);
    const MaterialId mat = scene->createPbrMaterial(matte);
    box(scene, Vec3(0.0f, -0.2f, 0.0f), Vec3(4.8f, 0.4f, 4.8f), mat);
    box(scene, Vec3(-2.2f, 1.5f, 0.0f), Vec3(0.4f, 3.0f, 4.0f), mat);
    box(scene, Vec3(2.2f, 1.5f, 0.0f), Vec3(0.4f, 3.0f, 4.0f), mat);
    box(scene, Vec3(0.0f, 1.5f, -2.2f), Vec3(4.8f, 3.0f, 0.4f), mat);
    box(scene, Vec3(0.0f, 1.5f, 2.2f), Vec3(4.8f, 3.0f, 0.4f), mat);
    box(scene, Vec3(0.6f, 0.4f, -0.5f), Vec3(0.8f, 0.8f, 0.8f), mat);
    GiParams gi;
    gi.mode = GiMode::Vct;
    gi.quality = GiQuality::High;
    gi.ddgi = GiToggle::Off;
    gi.cards = true;
    gi.bounces = true;
    e->setFrameMonitor(MonitorLevel::Review);
    if (!scene->setGlobalIllumination(gi)) { std::printf("FAIL: the GI builds\n"); return 1; }
    e->waitForAsyncShaders();
    enginetest::testCameraLookAt(view, Vec3(-1.2f, 1.6f, 1.4f), Vec3(1.0f, 0.8f, -1.6f));
    // (the counts come back some frames late: 64 dispatches read back are past the room's first captures)
    double ms = 0.0;
    unsigned long long spans = 0ull;
    CardCacheStatus::BounceCounts c;
    int frames = 0;
    for (; frames < 400 && c.dispatches < 64ull; ++frames) {
        enginetest::frames(e, 1);
        std::vector<MonitorRecord> records;
        while (e->popMonitorRecords(records) > 0) {}
        for (const MonitorRecord &r : records)
            for (const CacheWork &w : r.cacheWork)
                if (w.detail == "photon.cards.trace" && w.gpuMs >= 0.0f) { ms += double(w.gpuMs); ++spans; }
        c = scene->published().gi.cards.bounce;
    }
    e->setFrameMonitor(MonitorLevel::Off);
    std::printf("   after %d frames, %llu dispatches: %llu trace calls = %llu rays + %llu far rays + %lld more; %llu texels gathered, "
                "%llu covered; %llu hits (%llu with no card, %llu backs), %llu to the sky\n", frames, c.dispatches, c.calls, c.traced,
                c.farRays, (long long)c.calls - (long long)(c.traced + c.farRays), c.texels, c.covered, c.hits, c.noCard, c.back, c.sky);
    if (spans && c.dispatches && c.calls)
        std::printf("   MEASURE %.4f ms a dispatch over %llu spans, %.0f calls a dispatch: %.3f ns a call\n", ms / double(spans), spans,
                    double(c.calls) / double(c.dispatches),
                    1.0e6 * (ms / double(spans)) / (double(c.calls) / double(c.dispatches)));
    check(c.dispatches >= 64ull && c.hits > 0ull && c.farRays > 0ull && c.sky > 0ull,
          "THE CONTROL: the cards' rays hit, ask the far copies and reach the sky");
    check(c.calls == c.traced + c.farRays, "(1) every trace call is a ray's near query or its far one");
    check(c.traced == cards::kBounceRays * c.texels, "(2) every texel gathered sends the schedule's rays");
    check(c.hits + c.sky == c.traced, "(3) every ray is answered once");
    check(c.calls <= cards::bounceCharge(c.texels, 0u), "(4) the calls are within the schedule's charge");
    std::printf("\n%s (%d failures, %d frames)\n", g_fail ? "FAIL" : "PASS", g_fail, frames);
    return g_fail ? 1 : 0;
}
