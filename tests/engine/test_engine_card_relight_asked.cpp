// engine.card_relight_asked — THE CARDS' FIRST RELIGHT COMPILES NOTHING IN ITS FRAMES (SHADER-REDS, plan 0.9's
// in-frame compile class; the lead's ruling 2026-11-30). The relight's two jobs (Jahshaka/CardLight, CardSensitivity)
// and the card-to-card accumulation (CardAccumulate) were asked of the background compiler only at a scene's first
// relight, so a world whose cards were never relit while it compiled in the background - the startup gate's, whose
// stand-in view reads no card - left them to the first frames that relit: the editor's (app.window_answers, a script
// run's synchronous scene, parsed all three on the UI thread). The fix: a cache whose captures compile in the
// background and whose cards were never relit asks for them ahead (SurfaceCache::requestRelightJobs), and ON THE NEW PHOTON (the
// last argument `photon`) a card's first visit - its bounce's rays and their fold (PhotonCardFold) - the same way
// (SurfaceCache::bounceCards, a job of no visit).
// THE SCRIPT: one engine on the shared warm cache (every fixture's). One scene - a floor, a sun, the voxels and the
// cards on, the ray tier's readers. PHASE A: the view compiles in the background and looks up at the sky (no reader
// reads a card: none is resident, none relit), frames until the four card jobs' pipelines were built in the
// background (or the cap), each frame's builds waited for: how many frames it takes is no function of a compile's wall-clock. PHASE B: the view compiles blocking (a frame waits on what it lacks) and looks at the floor, frames
// until the cards' first relight and their first visit.
// THE LAW: (1) phase B built no card job (the compile report's entries named Card during phase B, of every kind and
// thread: a pipeline its blocking frames made from the warm cache's code is reported as a render-thread hit, never as
// in a frame - measured, spikes/shader-reds/red-once/engine.card_relight_asked.arm1.txt).
// THE PREMISE: (2) phase A relit no card. THE CONTROL: (3) phase A built the card jobs in the background (its
// report entries named Card, none in a frame) - else (1) proves nothing; (4) phase B relit and visited (the first of each ran).
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/PhotonStatus.h"
#include "jahshaka/engine/Photon.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Published.h"
#include "jahshaka/engine/Shaders.h"
#include "../support/enginetesthelpers.h"
#include <cstdio>
#include <string>
using namespace jahshaka::engine;

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("ok:   "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    else { std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); ++failures; } std::fflush(stdout); } while (0)

/// The card jobs a relight builds: CardLight, CardSensitivity and CardAccumulate (one compute pipeline each); a visit's fold is the fourth.
static constexpr unsigned kCardJobs = 3u;
/// The hang guard of a phase (never a bar).
static constexpr int kPhaseCap = 300;

struct CardCompiles { unsigned all = 0, inFrame = 0, ahead = 0, fold = 0; };

/// The report's entries from `from` on whose name names a card job: all of them, those a frame waited on (`inFrame`),
/// and the compute pipelines no frame waited on (the visits' fold, `fold`, the others, `ahead`). `phase` non-null: each entry printed.
static CardCompiles cardCompiles(const CompileReport &r, size_t from, const char *phase)
{
    CardCompiles c;
    for (size_t i = from; i < r.entries.size(); ++i) {
        const CompileEntry &e = r.entries[i];
        if (e.name.find("Card") == std::string::npos) continue;
        ++c.all;
        if (e.inFrame) ++c.inFrame;
        else if (e.kind == "compute") ++(e.name.find("PhotonCardFold") != std::string::npos ? c.fold : c.ahead);
        if (phase)
            std::printf("    %s: %s %s '%s' (%s)%s\n", phase, e.kind.c_str(), e.outcome.c_str(), e.name.c_str(),
                        e.thread.c_str(), e.inFrame ? " IN A FRAME" : "");
    }
    return c;
}

int main(int argc, char **argv)
{
    std::printf("== engine.card_relight_asked: the cards' first relight compiles nothing in its frames\n");
    EngineConfig cfg = enginetest::testEngineConfig("test-engine-card-relight-asked-ogre.log");
    std::string err;
    auto engine = Engine::create(cfg, err);
    if (!engine) { std::printf("FAIL: engine (%s)\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    if (!enginetest::photonTwin(e, argc, argv)) { std::printf("FAIL: the last argument is photon\n"); return 2; }
    View *view = e->createOffscreenView("cards", 128, 128, Colour(0, 0, 0), OffscreenContract::Live);
    Scene *s = e->createScene("cards");
    if (!view || !s) { std::printf("FAIL: view/scene (%s)\n", e->lastError().c_str()); return 1; }
    view->setScene(s);
    if (!enginetest::requireRays(e, "the cards' relight is the ray tier's")) return 1;
    {
        PostFxDesc fx;   // a reader of the cards (the reflection's ray hits), as gi's card rows draw it
        fx.allowOffscreen = true;
        fx.ssr = 1;
        view->setPostFx(fx);
    }
    view->setAsyncShaders(true);
    s->setAmbient(Colour(0.2f, 0.2f, 0.2f), Colour(0.15f, 0.15f, 0.15f));
    // A CARDED FLOOR AND A CARDED BLOCK ON IT (the gi rows' box: a mesh's cards are its own, boxCards)
    const auto box = [s](const Vec3 &at, const Vec3 &size) {
        PbrParams p;
        p.albedo = Colour(0.6f, 0.6f, 0.6f);
        p.roughness = 0.8f;
        const NodeId n = s->createNode();
        MeshData d = enginetest::unitCubeMesh();
        d.cards = enginetest::boxCards(0.5f);
        if (!n || !s->attachMesh(n, s->createMesh(d), s->createPbrMaterial(p))) return NodeId(0);
        enginetest::poseRegistry()[s][n] = enginetest::NodePose{};
        enginetest::setNodePosition(s, n, at);
        enginetest::setNodeScale(s, n, size);
        return n;
    };
    GiParams gi;
    gi.mode = GiMode::Vct;
    gi.quality = GiQuality::High;
    gi.bounces = true;
    gi.cards = true;
    const bool built = box(Vec3(0.0f, -0.2f, 0.0f), Vec3(12.0f, 0.4f, 12.0f)) &&
                       box(Vec3(0.0f, 1.0f, 0.0f), Vec3(2.0f, 2.0f, 2.0f)) &&
                       enginetest::addDirectionalLight(s, Vec3(0.3f, -1.0f, 0.2f), 2.0f) != 0 &&
                       s->setGlobalIllumination(gi);
    if (!built) { std::printf("FAIL: the scene (%s)\n", e->lastError().c_str()); return 1; }
    enginetest::declareRoutes(view, s, enginetest::Routes().gather().reflection().cards().photon(), "engine.card_relight_asked");
    // PHASE A: in the background, the sky in view, until the four card builds landed ahead (or the cap)
    enginetest::testCameraLookAt(view, Vec3(0.0f, 3.0f, 0.0f), Vec3(0.1f, 50.0f, 0.0f));
    const size_t aFrom = e->compileReport().entries.size();
    int aFrames = 0;
    CardCompiles a;
    for (; aFrames < kPhaseCap; ++aFrames) {
        enginetest::frames(e, 1);
        e->waitForAsyncShaders();
        a = cardCompiles(e->compileReport(), aFrom, nullptr);
        if (a.ahead >= kCardJobs && a.fold) { ++aFrames; break; }
    }
    const unsigned long long aRelights = s->published().gi.cards.relights;
    const CompileReport ra = e->compileReport();
    a = cardCompiles(ra, aFrom, "phase A");
    // PHASE B: blocking, the floor in view, until the first relight and the first visit
    view->setAsyncShaders(false);
    enginetest::testCameraLookAt(view, Vec3(0.0f, 6.0f, 6.0f), Vec3(0.0f, 0.0f, 0.0f));
    const size_t bFrom = ra.entries.size();
    int bFrames = 0;
    const auto cards = [s]() { return s->published().gi.cards; };
    for (; bFrames < kPhaseCap && (!cards().relights || !cards().bounceVisits); ++bFrames) enginetest::frames(e, 1);
    const unsigned long long bRelights = cards().relights, bVisits = cards().bounceVisits;
    const CardCompiles b = cardCompiles(e->compileReport(), bFrom, "phase B");
    std::printf("    phase A: %d frames, relights %llu; phase B: %d frames, relights %llu, visits %llu\n", aFrames, aRelights, bFrames,
                bRelights, bVisits);
    CHECK(aRelights == 0u, "(2) THE PREMISE: phase A (the sky in view) relit no card (%llu)", aRelights);
    CHECK(a.ahead >= kCardJobs && a.fold && a.inFrame == 0u, "(3) THE CONTROL: phase A built the %u relight jobs' pipelines and the "
          "visits' fold in the background (%u, %u; %u entries in a frame)", kCardJobs, a.ahead, a.fold, a.inFrame);
    CHECK(bRelights > 0u && bVisits > 0u, "(4) phase B's cards relit and were visited within %d frames (%llu, %llu)", kPhaseCap, bRelights, bVisits);
    CHECK(b.all == 0u, "(1) the first relight and the first visit built %u card job entries (bar 0: asked ahead)", b.all);
    enginetest::poseRegistry().erase(s);
    engine.reset();
    std::printf("engine.card_relight_asked: %s\n", failures ? "FAIL" : "PASS");
    return enginetest::checkEveryShaderCompiled(failures ? 1 : 0);
}
