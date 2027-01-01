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
// THE ROW gi.card_trace_calls.area (the command's word `area`): FOUR AREA LIGHTS over rough carded surfaces, closed by a roof, every frame on its own counts:
//   (5) the shadow calls, calls - rays - far rays, are at most FarLattice.h's kAreaRaysAHit x the carded front hits, hits - no card
//       - backs, and one for each of the others (gi.uncarded_calls' law: before every card is lit there are some): the shader's bound is
//       the header's (red once: the shader's loop one longer);
//   (6) with no card captured or relit, a frame's published charge is the schedule's bounceCharge of that frame's texels (gathered or
//       covered) at four area lights, exact, and its calls are at most it (red once: no area light handed to the schedule). The charge is
//       published with its own frame's calls (CardCacheStatus::traceCalls), which name the frame among the counts read back.
// A fixture (the engine alone, one small offscreen view). Counted in frames.
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/GiCards.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/Lights.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Monitor.h"
#include "jahshaka/engine/Published.h"
#include "../support/enginetesthelpers.h"
#include "photon/cards/CardSchedule.h"

#include <algorithm>
#include <cstdio>
#include <string>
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
/// (5) and (6): the open room closed by a roof, four area lights under it.
int areas(Engine *e, View *view, Scene *scene)
{
    for (int k = 0; k < 4; ++k) {
        LightDesc l;
        l.type = LightType::Area;
        l.colour = Colour(1.0f, 1.0f, 1.0f);
        l.intensity = 2.0f + float(k);
        l.range = 1000.0f;
        l.rectWidth = l.rectHeight = 0.4f;
        const NodeId lamp = scene->createNode();
        scene->setLight(lamp, l);
        enginetest::setNodePosition(scene, lamp, Vec3(k & 1 ? 1.0f : -1.0f, 2.7f, k & 2 ? 1.0f : -1.0f));
    }
    e->waitForAsyncShaders();
    enginetest::testCameraLookAt(view, Vec3(-1.2f, 1.6f, 1.4f), Vec3(1.0f, 0.8f, -1.6f));
    CardCacheStatus::BounceCounts last;
    unsigned long long shadow = 0ull, most = 0ull, relights = ~0ull;
    struct Counted { unsigned long long calls, texels; };
    std::vector<Counted> counted;
    int frames = 0, judged = 0, still = 0, charged = 0;
    bool bounded = true, exact = true, within = true;
    for (; frames < 400 && charged < 32; ++frames) {
        enginetest::frames(e, 1);
        const CardCacheStatus st = scene->published().gi.cards;
        const CardCacheStatus::BounceCounts c = st.bounce;
        const unsigned long long calls = c.calls - last.calls, own = calls - (c.traced - last.traced) - (c.farRays - last.farRays);
        const unsigned long long others = (c.noCard - last.noCard) + (c.back - last.back), carded = (c.hits - last.hits) - others;
        const unsigned long long texels = (c.texels - last.texels) + (c.covered - last.covered), dispatches = c.dispatches - last.dispatches;
        const bool held = st.cardsResident && st.relights == relights;
        still = held ? still + 1 : 0;
        relights = st.relights;
        last = c;
        if (!dispatches) continue;
        ++judged;
        shadow += own;
        most = std::max(most, carded && own > others ? (own - others) * 1000ull / carded : 0ull);
        bounded = bounded && own <= (unsigned long long)far::kAreaRaysAHit * carded + others;
        if (dispatches == 1ull) counted.push_back(Counted{ calls, texels });
        // (a count comes back some frames after its dispatch: none of the frames before the last card's relight is judged)
        const unsigned long long charge = st.traceCalls.charge, started = st.traceCalls.calls;
        const auto its = std::find_if(counted.rbegin(), counted.rend(), [&](const Counted &f) { return f.calls == started; });
        if (still < 24 || its == counted.rend()) continue;
        ++charged;
        exact = exact && charge == cards::bounceCharge(its->texels, 4u);
        within = within && started <= charge;
        if (charged == 1)
            std::printf("   a still frame: %llu texels visited, charged %llu calls (the header's %llu), %llu counted\n", its->texels, charge,
                        (unsigned long long)cards::bounceCharge(its->texels, 4u), started);
    }
    std::printf("   after %d frames, %d judged, %d charged: %llu shadow calls, at most %.3f a carded front hit in any frame, the others' one each taken off (the header's %u)\n",
                frames, judged, charged, shadow, double(most) / 1000.0, far::kAreaRaysAHit);
    check(judged >= 32 && charged >= 32 && most > 2000ull, "THE CONTROL: the frames are counted, and a hit asks more than two lights");
    check(bounded, "(5) no frame's hits ask more lights than the header charges");
    check(exact, "(6) a frame is charged the header's calls for its texels and its four area lights");
    check(within, "(6) ...and starts no more than that");
    return frames;
}
}   // namespace

int main(int argc, char **argv)
{
    const bool area = argc > 1 && std::string(argv[1]) == "area";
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
    if (!area) matte.specularColour = Colour(0.0f, 0.0f, 0.0f);   // (an area light is asked by a hit's specular lobe alone)
    const MaterialId mat = scene->createPbrMaterial(matte);
    box(scene, Vec3(0.0f, -0.2f, 0.0f), Vec3(4.8f, 0.4f, 4.8f), mat);
    box(scene, Vec3(-2.2f, 1.5f, 0.0f), Vec3(0.4f, 3.0f, 4.0f), mat);
    box(scene, Vec3(2.2f, 1.5f, 0.0f), Vec3(0.4f, 3.0f, 4.0f), mat);
    box(scene, Vec3(0.0f, 1.5f, -2.2f), Vec3(4.8f, 3.0f, 0.4f), mat);
    box(scene, Vec3(0.0f, 1.5f, 2.2f), Vec3(4.8f, 3.0f, 0.4f), mat);
    box(scene, Vec3(0.6f, 0.4f, -0.5f), Vec3(0.8f, 0.8f, 0.8f), mat);
    if (area) box(scene, Vec3(0.0f, 3.2f, 0.0f), Vec3(4.8f, 0.4f, 4.8f), mat);
    GiParams gi;
    gi.mode = GiMode::Vct;
    gi.quality = GiQuality::High;
    gi.ddgi = GiToggle::Off;
    gi.cards = true;
    gi.bounces = true;
    if (!area) e->setFrameMonitor(MonitorLevel::Review);
    if (!scene->setGlobalIllumination(gi)) { std::printf("FAIL: the GI builds\n"); return 1; }
    if (area) {
        const int frames = areas(e, view, scene);
        std::printf("\n%s (%d failures, %d frames)\n", g_fail ? "FAIL" : "PASS", g_fail, frames);
        return g_fail ? 1 : 0;
    }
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
