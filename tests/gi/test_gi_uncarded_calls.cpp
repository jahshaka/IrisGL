// gi.uncarded_calls - A HIT NO CARD ANSWERS SENDS ONE SHADOW RAY AT MOST, WHATEVER THE LAMPS (the arm photon.module; the lead
// repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P3).
// THE CLOSED FORM (jah_photon_hit.glsl photonUncardedRadiance): the hit's lamps are weighed with no ray and one is drawn, so a hit
// starts one shadow ray, or none where no lamp reaches it. A card's own lamps are read from its store. THE FIXTURE: a roofless
// carded room, a block in it whose mesh has no cards, a sun and three point lamps, no area light: every shadow ray is an
// uncarded hit's.
// THE LAWS, exact integers:
//   (1) the cards' rays: calls - rays - far rays, the shadow rays, are at most the uncarded hits;
//   (2) the screen's, on every frame read back: the same;
//   (3) the cards' calls are at most FarLattice.h's callsARay a ray, and no frame passed its charge and the visits' excess;
//   (4) no ray was refused (every map stands: there is none).
// THE CONTROL: shadow rays and uncarded hits above 0 in both readers.
// RED ONCE: the draw replaced by a shadow ray to every lamp.
// A fixture (the engine alone, one small offscreen view). Counted in frames.
#include "jahshaka/engine/Engine.h"
#include "jahshaka/engine/GiCards.h"
#include "jahshaka/engine/GiParams.h"
#include "jahshaka/engine/GiStatus.h"
#include "jahshaka/engine/Lights.h"
#include "jahshaka/engine/Materials.h"
#include "jahshaka/engine/Mesh.h"
#include "jahshaka/engine/Published.h"
#include "../support/enginetesthelpers.h"
#include "photon/far/FarLattice.h"

#include <cstdio>
using namespace jahshaka::engine;

namespace {
int g_fail = 0;
void check(bool ok, const char *what)
{
    std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
    if (!ok) ++g_fail;
}
void box(Scene *s, const Vec3 &at, const Vec3 &size, MaterialId mat, bool carded = true)
{
    const NodeId node = s->createNode();
    MeshData d = enginetest::unitCubeMesh();
    if (carded) d.cards = enginetest::boxCards(0.5f);
    s->attachMesh(node, s->createMesh(d), mat);
    enginetest::setNodePosition(s, node, at);
    enginetest::setNodeScale(s, node, size);
}
}   // namespace

int main()
{
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-uncarded-calls-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    enginetest::frames(e, 1);   // (an arm is taken at the next frame's top, and a scene reads this one when its light is built)
    View *view = e->createOffscreenView("uncarded_calls", 256, 256, Colour(0, 0, 0), OffscreenContract::StillPicture);
    Scene *scene = e->createScene("uncarded_calls");
    if (!view || !scene) { std::printf("FAIL: view/scene\n"); return 1; }
    view->setScene(scene);
    if (!enginetest::requireRays(e, "the cards' bounce is traced")) return 1;
    PostFxDesc fx;
    fx.allowOffscreen = true;
    view->setPostFx(fx);
    enginetest::declareRoutes(view, scene, enginetest::Routes().gather().cards().store().photon(), "gi.uncarded_calls's view");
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
    box(scene, Vec3(0.6f, 0.4f, -0.5f), Vec3(0.8f, 0.8f, 0.8f), mat, /*carded=*/false);
    for (int k = 0; k < 4; ++k) {
        LightDesc l;
        l.type = k ? LightType::Point : LightType::Directional;
        l.intensity = k ? 2.0f : 1.0f;
        l.range = 12.0f;
        const NodeId lamp = scene->createNode();
        enginetest::setNodePosition(scene, lamp, Vec3(-1.6f + 0.8f * float(k), 2.6f, 1.2f - 0.7f * float(k)));
        if (!scene->setLight(lamp, l)) { std::printf("FAIL: a lamp\n"); return 1; }
    }
    GiParams gi;
    gi.mode = GiMode::Vct;
    gi.quality = GiQuality::High;
    gi.ddgi = GiToggle::Off;
    gi.cards = true;
    gi.bounces = true;
    if (!scene->setGlobalIllumination(gi)) { std::printf("FAIL: the GI builds\n"); return 1; }
    e->waitForAsyncShaders();
    enginetest::testCameraLookAt(view, Vec3(-1.2f, 1.6f, 1.4f), Vec3(1.0f, 0.8f, -1.6f));
    // (the counts come back some frames late: 64 dispatches read back are past the room's first captures)
    CardCacheStatus::BounceCounts c;
    unsigned over = 0u, seen = 0u, refused = 0u;
    int frames = 0;
    for (; frames < 400 && c.dispatches < 64ull; ++frames) {
        enginetest::frames(e, 1);
        const auto pub = scene->published();
        const GatherStatus &g = pub.gi.gather;
        over += g.photonShadowRays > g.photonHitsNoCard ? 1u : 0u;
        seen += g.photonShadowRays ? 1u : 0u;
        refused += g.photonHitsRefused;
        c = pub.gi.cards.bounce;
        if (c.dispatches >= 64ull)
            std::printf("   the screen's last frame: %u shadow rays, %u hits with no card of %u\n", g.photonShadowRays, g.photonHitsNoCard, g.photonHits);
    }
    const unsigned long long shadows = c.calls - c.traced - c.farRays;
    const auto counts = scene->published().gi.cards.traceCalls;
    std::printf("   after %d frames, %llu dispatches: %llu trace calls = %llu rays + %llu far rays + %llu shadow rays; %llu hits with no card "
                "of %llu, %llu refused; frames past their bound %llu of %llu\n", frames, c.dispatches, c.calls, c.traced, c.farRays, shadows,
                c.noCard, c.hits, c.refused, (unsigned long long)counts.over, (unsigned long long)counts.frames);
    check(c.dispatches >= 64ull && shadows > 0ull && c.noCard > 0ull && seen > 0u,
          "THE CONTROL: uncarded hits ask for their lamp, from the cards and from the screen");
    check(shadows <= c.noCard, "(1) the cards' rays: a shadow ray an uncarded hit at most");
    check(over == 0u, "(2) the screen's rays: the same on every frame");
    check(c.calls <= c.traced * far::callsARay(0u) && counts.over == 0u, "(3) a ray's calls and a frame's are within their bounds");
    check(c.refused == 0ull && refused == 0u, "(4) no ray was refused");
    std::printf("\n%s (%d failures, %d frames)\n", g_fail ? "FAIL" : "PASS", g_fail, frames);
    return g_fail ? 1 : 0;
}
