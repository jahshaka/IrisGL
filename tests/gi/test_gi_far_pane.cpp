// test_gi_far_pane.cpp - gi.far_pane: A BLENDED PANE TAKES ITS LIGHT FROM THE FAR CACHE (photon.module; the lead repo's
// SPECS/PHOTON_REWRITE_SPEC.md section 4, P3, BUILDS (9)). A Blend pane at alpha 1 and an opaque plate of the same material stand side by
// side in one plane, alone under a sky of one brightness: neither face sees anything but sky.
// THE LAW: under one brightness every estimator's irradiance over pi is that brightness, so the pane reads what the plate reads (the
// plate's light is the gather's, another estimator), within a code of 255 of it: the half floats' step is an eighth of a code, and no sample
// has a variance here. IT HOLDS ON EVERY FRAME while the camera travels 3 m, across three of the lattice's 1 m cells: a probe that
// has not answered yet darkens nothing, or the pane would blink.
// THE BINDING: the blended pass binds the cache's two textures and neither the voxel cascades nor the field.
// THE CONTROL (red once): with every read of the cache 0 (the arm far.off) the pane is black and the plate is not.
#include "photon_stage.h"

#include "jahshaka/engine/PhotonStatus.h"

int main()
{
    std::string err;
    auto engine = Engine::create(enginetest::testEngineConfig("test-gi-far-pane-ogre.log"), err);
    if (!engine) { std::printf("FAIL: engine: %s\n", err.c_str()); return 1; }
    Engine *e = engine.get();
    e->setArm("photon.module", 1.0);
    run(e, 1);
    Stage g;
    if (!open(e, g)) { std::printf("FAIL: the view, the scene, the rays\n"); return 1; }
    g.s->setPhotonView(PhotonView::Off);
    SkyDesc sky;
    sky.mode = SkyMode::Cubemap;
    std::vector<unsigned char> face(8 * 8 * 4, 255);
    for (int f = 0; f < 6; ++f) sky.faces[f] = g.s->createTexture(8, 8, face.data(), true, false);
    check(g.s->setSky(sky), "the sky");
    for (int pane = 0; pane < 2; ++pane) {
        const NodeId node = box(g.s, Vec3(pane ? 1.0f : -1.0f, 2.0f, 0.0f), Vec3(1.8f, 1.8f, 0.04f), 0.5f, !pane);
        if (!pane) continue;
        PbrParams p;
        p.albedo = Colour(0.5f, 0.5f, 0.5f);
        p.roughness = 0.9f;
        p.specularColour = Colour(0.0f, 0.0f, 0.0f);
        p.alphaMode = PbrAlphaMode::Blend;
        g.s->attachMesh(node, g.s->createMesh(enginetest::unitCubeMesh()), g.s->createPbrMaterial(p));
    }
    const auto look = [&](float z) { enginetest::testCameraLookAt(g.view, Vec3(0.0f, 2.0f, z), Vec3(0.0f, 2.0f, 0.0f)); };
    look(3.2f);
    check(light(e, g), "the light");
    enginetest::declareRoutes(g.view, g.s, kRoutes, "gi.far_pane");
    // (the middle of each: the mean of 9 x 9 pixels, the farthest of them from it)
    struct Read { double mean = 0.0, off = 0.0; };
    const auto read = [&](bool pane) {
        ImageF img;
        Read r;
        if (!g.view->readPixelsHdr(img) || !img.width) { check(false, "the picture is read"); return r; }
        const unsigned cx = pane ? img.width * 5u / 8u : img.width * 3u / 8u, cy = img.height / 2u;
        for (int pass = 0; pass < 2; ++pass)
            for (unsigned y = cy - 4u; y <= cy + 4u; ++y)
                for (unsigned x = cx - 4u; x <= cx + 4u; ++x) {
                    const double v = img.rgba[(size_t(y) * img.width + x) * 4u + 1u];
                    if (pass) r.off = std::max(r.off, std::abs(v - r.mean));
                    else r.mean += v / 81.0;
                }
        return r;
    };
    run(e, 200);
    resetPhotonPassBindings();
    run(e, 1);
    bool far = false, store = false;
    for (const PhotonPassBindingRecord &r : photonPassBindings())
        for (const std::string &b : r.bound) {
            far = far || b == "jahFarAtlas";
            store = store || b.rfind("vctProbe", 0) == 0 || b.rfind("ifd", 0) == 0;
        }
    check(far && !store, "the passes that read the world's light bind the far cache and neither store");
    const Read plate = read(false), rest = read(true);
    const double code = plate.mean / 255.0;
    std::printf("LAW far_pane.rest %.6g <= %.6g (the plate %.6f, the pane %.6f)\n", std::abs(rest.mean - plate.mean), code, plate.mean, rest.mean);
    check(plate.mean > 0.01 && std::abs(rest.mean - plate.mean) <= code, "the pane reads the plate's light");
    double worst = 0.0;
    int at = -1;
    for (int f = 1; f <= 60; ++f) {
        look(3.2f + 0.05f * float(f));
        run(e, 1);
        const Read r = read(true);
        const double off = std::abs(r.mean - rest.mean) + r.off;
        if (off > worst) { worst = off; at = f; }
    }
    std::printf("LAW far_pane.travel %.6g <= %.6g (the worst of 60 frames, frame %d)\n", worst, code, at);
    check(worst <= code, "the pane holds its light on every frame of the travel");
    e->setArm("far.off", 1.0);
    run(e, 60);
    const Read off = read(true), stays = read(false);
    std::printf("   with every read of the cache 0: the pane %.6f, the plate %.6f\n", off.mean, stays.mean);
    check(off.mean <= code && stays.mean > 0.5 * plate.mean, "THE CONTROL: the pane's light is the cache's");
    close(e, g);
    std::printf("\ngi.far_pane: %s (%d failures, %d frames)\n", failures ? "FAILED" : "PASSED", failures, frames);
    return failures ? 1 : 0;
}
