// rtreflect.nee_pane_pair_photon - THE LIGHT SAMPLING AND THE LOBE's RAY FIND ONE LIGHT BEHIND A PANE, on the new Photon (the arm photon.module): the
// twin of nee_pane_pair.js, whose fixture and law these are; the switch-over gives it the name. A glossy metal floor, a small bright emitter, a pane of
// throughput 0.5 between it and the camera; with the sampling (reflect.nee) and without, each the mean of sixteen pictures 13 frames apart (past the
// memory of 12), in radiance over the floor's band that holds the emitter's image. THE LAW: the two agree within 4 standard errors of their means
// (a picture gives one number) and a half float's half step. AND THE PANE TAKES ITS SHARE: what the emitter adds through it is half of what it adds
// without, so by the same error. CONTROL: the emitter shows behind the pane, by over 5 of those bars.
const W = 320, H = 180, READS = 16;
host.check({ok: engine.arm({name: "photon.module", value: 1}) && engine.arm({name: "reflect.screenOff", value: 1}), what: "the arms photon.module, reflect.screenOff"});
engine.frames(1);   // (an arm is taken at the next frame's top)
function run(name, nee, pane, light) {
    host.check({ok: engine.arm({name: "reflect.nee", value: nee}), what: name + ": reflect.nee " + nee});
    const view = engine.view.createOffscreen({name, width: W, height: H, background: [0, 0, 0, 1]});
    const scene = engine.scene.create(name);
    engine.view.setScene(view, {scene});
    engine.scene.setAmbient(scene, {upper: [0, 0, 0, 1], lower: [0, 0, 0, 1]});
    const cube = engine.mesh.unitCube(scene);
    const put = (what, position, scale) => {
        const node = engine.node.create(scene);
        host.check({ok: engine.node.attachMesh(scene, node, {mesh: cube, material: engine.material.createPbr(scene, what)}), what: name + ": a surface"});
        engine.node.setTransform(scene, node, {position, scale});
    };
    put({albedo: [0.9, 0.9, 0.9, 1], metalness: 1.0, roughness: 0.3}, [0, -0.1, 0], [12, 0.2, 14]);
    put({albedo: [0, 0, 0, 1], emissive: [light, light, light, 1], roughness: 1.0}, [0, 0.6, -2.0], [0.2, 0.2, 0.2]);
    if (pane) put({albedo: [0, 0, 0, 1], roughness: 1.0, alphaMode: "blend", alpha: 0.5}, [0, 1.5, -1.5], [8, 3, 0.02]);
    host.check({ok: engine.gi.set(scene, {mode: "vct", quality: "epic", bounces: true, cascades: [{halfSize: 16, resolution: 64, stepCells: 0}]}), what: name + ": GI builds"});
    engine.view.setPostFx(view, {allowOffscreen: true, ssr: 2, hdrReadback: true});
    engine.view.lookAt(view, {eye: [0, 1.0, 4.0], target: [0, 0.2, -1]});
    engine.view.declareRoutes(view, {gather: true, reflection: true, store: true, photon: true});
    engine.frames(60);
    const reads = [];
    for (let k = 0; k < READS; ++k) {
        engine.frames(13);
        const shot = engine.view.readPixels({view, content: "radiance"});
        const m = engine.radiance.mean(shot.radiance, {x0: 112, y0: 104, x1: 208, y1: 180});
        reads.push((m[0] + m[1] + m[2]) / 3);
        engine.radiance.release(shot.radiance);
    }
    engine.view.setEnabled(view, false);
    const mean = reads.reduce((s, x) => s + x, 0) / READS;
    return {mean, se2: reads.reduce((s, x) => s + (x - mean) * (x - mean), 0) / (READS - 1) / READS};
}
function within(what, a, b, se2) {
    const bar = 4 * Math.sqrt(se2) + Math.max(a, b) / 2048;
    host.check({ok: Math.abs(a - b) <= bar, what: what + ": " + a.toPrecision(6) + " against " + b.toPrecision(6) + ", apart " +
                                                   Math.abs(a - b).toPrecision(3) + " within " + bar.toPrecision(3)});
    return bar;
}
const on = run("pane_on", 1, true, 20), off = run("pane_off", 0, true, 20), open = run("open_on", 1, false, 20);
const dark = run("pane_dark", 1, true, 0), openDark = run("open_dark", 1, false, 0);
const bar = within("behind the pane, the sampling on and off", on.mean, off.mean, on.se2 + off.se2);
within("the emitter's share through the pane against half of it without", on.mean - dark.mean, 0.5 * (open.mean - openDark.mean),
       on.se2 + dark.se2 + 0.25 * (open.se2 + openDark.se2));
host.check({ok: on.mean - dark.mean > 5 * bar, what: "CONTROL: the emitter shows behind the pane (" + (on.mean - dark.mean).toPrecision(4) + ")"});
