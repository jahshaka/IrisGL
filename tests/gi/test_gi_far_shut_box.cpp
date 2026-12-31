// test_gi_far_shut_box.cpp - gi.far_shut_box: A SHUT BOX THE COARSE PROBES HARDLY SEE STAYS DARK (photon.module; the lead repo's
// spikes/photon-rewrite/LEAD-RULINGS-RUN.md 15). One direction of a far-cache probe covers 0.25 rad either side of its middle; a box of
// 0.8 m stands in less than one direction of a probe 4 m away, so its rays mostly pass beside it, and what it stores says open
// sky for that direction and for those beside it. The box is 0.7 m inside, its walls 0.05 m, its middle half a cell from every 1 m probe:
// no probe stands in it. The camera is inside, the sky bright, no lamp, every hit reads the far cache (the arm cards.refuse).
// THE LAW: no light enters a shut box: every pixel is 0, exactly, on every frame from the first.
// THE CONTROL: with no plane asked (the arm far.distanceOff) the inside is lit: the probes about it do hold sky.
// RED ONCE: a mean's first ray drawn at random in its cell (0.0030 on the probes' first frame, 10 % less a frame after it).
#include "photon_stage.h"

int main()
{
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-far-shut-box-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    e->setArm("cards.refuse", 1.0);
    run(e, 1);
    Stage g;
    if (!open(e, g)) { std::printf("FAIL: the view, the scene, the rays\n"); return 1; }
    SkyDesc sky;
    sky.mode = SkyMode::Cubemap;
    std::vector<unsigned char> face(8 * 8 * 4, 255);
    for (int f = 0; f < 6; ++f) sky.faces[f] = g.s->createTexture(8, 8, face.data(), true, false);
    check(g.s->setSky(sky), "the sky");
    // (the 1 m probes stand at n + 0.41421)
    const Vec3 c(0.91421f, 1.91421f, 0.91421f);
    const float in = 0.35f, t = 0.05f, mid = in + 0.5f * t, w = 2.0f * (in + t);
    for (float k : { -1.0f, 1.0f }) {
        box(g.s, Vec3(c.x + k * mid, c.y, c.z), Vec3(t, w, w), 0.7f, true);
        box(g.s, Vec3(c.x, c.y + k * mid, c.z), Vec3(w, t, w), 0.7f, true);
        box(g.s, Vec3(c.x, c.y, c.z + k * mid), Vec3(w, w, t), 0.7f, true);
    }
    enginetest::testCameraLookAt(g.view, Vec3(c.x + 0.2f, c.y + 0.2f, c.z + 0.2f), Vec3(c.x - 0.3f, c.y - 0.25f, c.z - 0.3f));
    check(light(e, g), "the light");
    enginetest::declareRoutes(g.view, g.s, kRoutes, "gi.far_shut_box");
    const auto brightest = [&] {
        ImageF img;
        if (!g.view->readPixelsHdr(img) || !img.width) return -1.0f;
        float most = 0.0f;
        for (size_t i = 0; i < size_t(img.width) * img.height; ++i)
            for (int k = 0; k < 3; ++k) most = std::max(most, img.rgba[i * 4u + size_t(k)]);
        return most;
    };
    int lit = 0, first = -1;
    float most = 0.0f;
    for (int f = 0; f < 240; ++f) {
        run(e, 1);
        const float b = brightest();
        if (b < 0.0f) { check(false, "the picture is read"); break; }
        if (b > 0.0f) { ++lit; if (first < 0) first = f; }
        most = std::max(most, b);
    }
    const auto gather = g.s->published().gi.gather;
    std::printf("LAW far_shut_box.light %.6g <= 0 (lit on %d of 240 frames, first %d); %llu visits of %u probes, %u rays hit a frame\n", most, lit, first,
                gather.farVisits, gather.farInUse, gather.photonHits);
    check(most == 0.0f, "no light enters the shut box");
    e->setArm("far.distanceOff", 1.0);
    run(e, 60);
    const float open_ = brightest();
    std::printf("   with no plane asked: %.5f\n", open_);
    check(gather.farVisits > 0u && gather.photonHits > 0u && open_ > 0.0f, "THE CONTROL: with no plane asked the inside is lit");
    close(e, g);
    std::printf("\ngi.far_shut_box: %s (%d failures, %d frames)\n", failures ? "FAILED" : "PASSED", failures, frames);
    return failures ? 1 : 0;
}
