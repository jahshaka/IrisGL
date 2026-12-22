// threading.staging_race — the render loop must not walk a scene manager some
// other thread is writing (THREADING_ADOPTION_SPEC.md P3, gate G3-c).
//
// THE BUG THIS PINS. Until P3, `OgreEngine::renderOneFrame` ended in
// `Root::renderOneFrame()`, and upstream's body (OgreRoot.cpp:1101-1126)
// iterates EVERY SceneManager in the process and calls `updateSceneGraph()` on
// each — including the document's STAGING managers, which nothing ever draws.
// The asset-import worker builds its fragments in exactly those managers while
// the main thread renders. So the render thread sat inside
// `SceneManager::updateAllTransforms`, reading the SoA pools that the worker's
// `ArrayMemoryManager::createNewSlot` frees whenever it grows them
// (OgreArrayMemoryManager.cpp:167-215). A use-after-free, not a torn value.
//
// P3 closes it structurally: the frame updates only the scenes an ENABLED View
// draws, and a staging manager never feeds a View.
//
//   THE GATE, deterministic. Two engine scenes, one drawn by an
//   enabled offscreen view and one drawn by nobody, plus the staging managers.
//   `app.engineObjects().updatedScenes` (ObjectCounts::updatedScenes) must
//   report exactly the drawn ones, and must follow setEnabled both ways — the
//   over-gating check matters as much as the under-gating one, because a scene
//   whose workspace renders MUST have been updated in the same frame.
#include <cstdio>
#include <string>

#include <QGuiApplication>

#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/Stats.h"
#include "../support/enginetesthelpers.h"

using namespace jahshaka::engine;

static int failures = 0;
#define CHECK(cond, msg) do { if (cond) std::printf("ok:   %s\n", msg); \
                              else { std::printf("FAIL: %s\n", msg); ++failures; } } while (0)

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);

    const auto cfg = enginetest::testEngineConfig("test_staging_race-ogre.log");
    std::string err;
    auto engine = Engine::create(cfg, err);
    CHECK(engine != nullptr, "engine created");
    if (!engine) { std::printf("    %s\n", err.c_str()); return 1; }

    Scene *drawn = engine->createScene("drawn");
    Scene *hidden = engine->createScene("hidden");
    View *view = engine->createOffscreenView("drawn-view", 96, 96, Colour(0, 0, 0.5f), jahshaka::engine::OffscreenContract::Live);
    CHECK(drawn && hidden && view, "two scenes + one offscreen view");
    if (!drawn || !hidden || !view) return 1;
    view->setScene(drawn);
    drawn->setAmbient(Colour(0.3f, 0.3f, 0.3f), Colour(0.2f, 0.2f, 0.2f));
    hidden->setAmbient(Colour(0.3f, 0.3f, 0.3f), Colour(0.2f, 0.2f, 0.2f));
    enginetest::testCameraLookAt(view, Vec3(2.2f, 1.8f, 2.6f), Vec3(0, 0, 0));
    enginetest::addTestCube(drawn, Colour(0.8f, 0.3f, 0.2f), 0.0f, 0.5f);
    enginetest::addTestCube(hidden, Colour(0.8f, 0.3f, 0.2f), 0.0f, 0.5f);

    // ---- the gate -----------------------------------------------------------
    ObjectCounts counts;
    enginetest::frames(engine, 1);
    CHECK(engine->objectCounts(counts), "objectCounts read");
    std::printf("    scenes=%u updatedScenes=%u views=%u enabledViews=%u\n",
                counts.scenes, counts.updatedScenes, counts.views, counts.enabledViews);
    CHECK(counts.scenes == 2, "two engine scenes exist");
    CHECK(counts.updatedScenes == 1,
          "the frame updated ONLY the scene an enabled view draws");

    View *second = engine->createOffscreenView("hidden-view", 64, 64, Colour(0, 0, 0), jahshaka::engine::OffscreenContract::Live);
    CHECK(second != nullptr, "second offscreen view");
    if (second) {
        second->setScene(hidden);
        enginetest::testCameraLookAt(second, Vec3(2.2f, 1.8f, 2.6f), Vec3(0, 0, 0));
        enginetest::frames(engine, 1);
        engine->objectCounts(counts);
        CHECK(counts.updatedScenes == 2,
              "a scene gains its update the moment an enabled view draws it (no over-gating)");
        second->setEnabled(false);
        enginetest::frames(engine, 1);
        engine->objectCounts(counts);
        CHECK(counts.updatedScenes == 1, "disabling the view takes the scene back out");
        second->setEnabled(true);
        enginetest::frames(engine, 1);
        engine->objectCounts(counts);
        CHECK(counts.updatedScenes == 2, "and re-enabling puts it back");
        engine->destroyView(second);
    }
    enginetest::frames(engine, 1);
    engine->objectCounts(counts);
    CHECK(counts.updatedScenes == 1, "destroying the view takes the scene back out");

    engine.reset();
    std::printf("%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? 1 : 0;
}
