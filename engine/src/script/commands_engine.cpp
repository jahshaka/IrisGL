// THE SHAPE OF EVERY COMMAND (the lead's rule, 2026-11-22; Registry::validate enforces it, jahshaka/engine/Script.h):
// THE
// TARGETS ARE POSITIONAL — the scene; then the node, view or material it acts on; the picture a reduction reads — and
// EVERYTHING ELSE IS NAMED, in at most one further parameter: one scalar (engine.frames(n), engine.scene.create(name)) or
// ONE options object. A misspelt name FAILS in the strict host; two swapped positional values could not. A command that
// answers a handle names its kind in its doc ("-> scene handle"). Vectors and colours are plain arrays of numbers, their
// length checked by the host.
//
// THE ENGINE'S COMMANDS (SCRIPT-IN-ENGINE-1): the engine registers its `engine.*` commands into the process's script
// host (jahshaka/engine/Script.h, registerEngineCommands), ONE FILE PER FAMILY - commands_scene.cpp (scene, mesh),
// commands_node.cpp, commands_material.cpp, commands_light.cpp, commands_effects.cpp, commands_view.cpp,
// commands_picture.cpp, commands_gi.cpp, commands_gi_read.cpp, commands_atom.cpp, commands_status.cpp, and this file
// (the frames and the arms; the registration of every family: makeEngineCommands) - over the state and helpers of
// commands.h; a family's records in records_<family>.h, their tables in fields_<family>.cpp. Every command calls the PUBLIC engine
// API on the calling thread, which is the engine's (the host calls commands inline; Engine.h's thread affinity).
// EVERY OBJECT IS A TYPED HANDLE (Script.h, THE HANDLES): scenes, views and pictures held by the host; nodes, meshes
// and materials naming the engine's own ids, their existence asked of the engine at every call. A picture is the request shape of PICTURE-REQUEST-1 (view, eyes, content, when); its reductions are
// NATIVE commands (the script language is an interpreter: a pixel loop is never a script's).
//
// THE FRAME's PUBLIC DOOR (2b b3; ruling 6): a frame steps every scene THIS HOST MADE by one grid step through the
// product's own door - its FrameInputScene part's stepSerial (+1 a frame) handed over by Engine::submitFrame before
// renderOneFrame: a script's scenes have no document, so the host that made them is their clock's ONE writer
// (ONE-FRAME-1). A scene the host's owner handed in keeps its owner's clock: this host never stamps it.
//
// ONE READ GOES THROUGH THE FIXTURES' DOOR (EngineInspect.h), and only this, because the C++ fixtures' harness has
// no public equivalent and a script row must give the same route judgement as the fixture it replaces: THE ENGINE's
// OWN CHAIN RECORD (inspect::ViewEcho::routes) that engine.view.declareRoutes' judgement holds the published row against
// (the two doors agree: requireRoutes' law). The pause is the published record's (GiStatus::updateBudget == 0), for the
// fixtures as for the scripts. R11 (source.testing_rules) bars that header from
// Studio's src/ and irisgl/mirror, the hosts; this is the engine's own file.
//
// THE OWNERSHIP LAW (2b; the lead, for the lab's fresh host per Run): an engine object A COMMAND MADE is the host's -
// a scene or a view held OWNED (its release destroys it: engine.scene.destroy / engine.view.destroy, or the host's
// end), a node, mesh or material RECORDED by its scene and removed at the host's end (a scene the host's owner handed
// in outlives the host; what a run made in it must not) - nodes first, then the meshes and materials they drew (trap
// 1's order), then the views, then the scenes (the registry's reverse release). An object the host's OWNER handed in
// (held unowned, by its owner's call) is never destroyed - and IN A HANDED-IN SCENE A SCRIPT CHANGES OR DESTROYS ONLY
// WHAT ITS OWN HOST MADE (Commands::mine: the made record is the authority; the owner's nodes, meshes and materials are
// read-only to it, and the scene's own settings too: Commands::settable); a handed-in VIEW is the script's to drive,
// never to destroy. Every command that changes a node, mesh, material or a scene's settings asks them. THE HOST DIES BEFORE ITS ENGINE (registerEngineCommands'
// contract): a host that ends after its engine is a named fault (stderr; it aborts a debug build) and calls nothing -
// the engine known by its SERIAL (Engine::isLive), never by its address; and a scene or view its owner handed in and
// destroyed first is never read (Engine::scenePresence / viewPresence: a call on it FAILS by name, the end skips it).
// A node, mesh, material, texture or decal image made in a handed-in scene is recorded and removed alike.
#include "script/commands.h"
#include "script/records_engine.h"

#include "jahshaka/engine/EngineInspect.h"
#include "jahshaka/engine/PhotonStatus.h"
#include "jahshaka/engine/Monitor.h"
#include "jahshaka/engine/Published.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include "jahshaka/engine/FrameInput.h"
#include "jahshaka/engine/Ids.h"
#include "jahshaka/engine/Pictures.h"

namespace jahshaka { namespace engine { namespace script {

namespace {
/// False, the end's fault said once, when the host's engine is gone (the deleters then call nothing) - asked of the
/// engine's SERIAL (Engine::isLive), never of the pointer: a dead engine, or another made at its address, is gone.
bool engineLive(EngineState &st)
{
    if (!st.engine || st.engineGone) return false;
    if (Engine::isLive(st.engineSerial)) return true;
    st.engineGone = true;
    std::fprintf(stderr, "FAULT: a script host ended after its engine (registerEngineCommands: the host dies first) - "
                         "nothing it made is destroyed by it\n");
#ifndef NDEBUG
    std::abort();
#endif
    return false;
}
}  // namespace

std::shared_ptr<Scene> ownedScene(const std::shared_ptr<EngineState> &st, Scene *s)
{
    st->ownedScenes.push_back(EngineState::OwnedScene{s, 0});
    return std::shared_ptr<Scene>(s, [st](Scene *dead) {
        forgetScene(*st, dead);
        st->ownedScenes.erase(std::remove_if(st->ownedScenes.begin(), st->ownedScenes.end(),
                                             [dead](const EngineState::OwnedScene &o) { return o.scene == dead; }),
                              st->ownedScenes.end());
        st->declared.erase(std::remove_if(st->declared.begin(), st->declared.end(),
                                          [dead](const DeclaredRoutes &d) { return d.scene == dead; }),
                           st->declared.end());
        if (engineLive(*st)) st->engine->destroyScene(dead);
    });
}

std::shared_ptr<View> ownedView(const std::shared_ptr<EngineState> &st, View *v)
{
    st->ownedViews.push_back(v);
    return std::shared_ptr<View>(v, [st](View *dead) {
        st->ownedViews.erase(std::remove(st->ownedViews.begin(), st->ownedViews.end(), dead), st->ownedViews.end());
        st->declared.erase(std::remove_if(st->declared.begin(), st->declared.end(),
                                          [dead](const DeclaredRoutes &d) { return d.view == dead; }),
                           st->declared.end());
        if (engineLive(*st)) st->engine->destroyView(dead);
    });
}

SceneRecord &sceneRecord(EngineState &st, Scene *scene)
{
    SceneRecord &r = st.scenes[scene];
    if (r.serial != scene->serial()) r = SceneRecord{scene->serial(), {}, {}};   // (a dead scene's, at this address)
    return r;
}

void noteMade(EngineState &st, Scene *scene, MadeKind kind, std::uint32_t id) { sceneRecord(st, scene).made.insert(madeKey(kind, id)); }

void forgetMade(EngineState &st, Scene *scene, MadeKind kind, std::uint32_t id)
{
    const auto it = st.scenes.find(scene);
    if (it == st.scenes.end()) return;
    it->second.made.erase(madeKey(kind, id));
    if (kind == MadeKind::Node)   // its kept records go with it
        for (const KeptKind k : {KeptKind::Light, KeptKind::ParticleSystem}) it->second.kept.erase(std::uint64_t(k) << 32 | id);
    if (it->second.made.empty() && it->second.kept.empty()) st.scenes.erase(it);
}

void forgetScene(EngineState &st, Scene *scene) { st.scenes.erase(scene); }

namespace {
bool ownedBy(const EngineState &st, const Scene *s)
{
    return std::any_of(st.ownedScenes.begin(), st.ownedScenes.end(),
                       [s](const EngineState::OwnedScene &o) { return o.scene == s; });
}
}  // namespace

Engine *Commands::engine(Call &c) const
{
    if (!st->engine) {
        c.fail("the engine did not start: " + st->bootError);
        return nullptr;
    }
    if (!Engine::isLive(st->engineSerial)) {
        c.fail("the engine this host served is gone (the host outlived it: registerEngineCommands' contract)");
        return nullptr;
    }
    return st->engine;
}

namespace {
/// WHAT IS HANDED IN OUTLIVES THE HOST (Script.h), GUARDED: a scene or view the engine no longer holds is never read.
/// Unanswered (a render thread owns the engine: not this host's shape) is taken as held - the owner's duty stands there.
bool held(Scene::Presence p) { return p != Scene::Presence::Absent; }
}  // namespace

Scene *Commands::scene(Call &c, const Value &h) const
{
    Engine *e = engine(c);
    Scene *s = e ? c.object<Scene>(h) : nullptr;
    if (s && !held(e->scenePresence(s, c.registry().identityOf(h.asInt())))) {
        c.fail("the scene this handle names was destroyed by the host's owner, which handed it in (what is handed in "
               "outlives the host)");
        return nullptr;
    }
    return s;
}

View *Commands::view(Call &c, const Value &h) const
{
    Engine *e = engine(c);
    View *v = e ? c.object<View>(h) : nullptr;
    if (v && !held(e->viewPresence(v, NodeId(c.registry().identityOf(h.asInt()))))) {
        c.fail("the view this handle names was destroyed by the host's owner, which handed it in (what is handed in "
               "outlives the host)");
        return nullptr;
    }
    return v;
}

bool Commands::submitScene(Call &c, Scene *s, const std::function<void(FrameInputScene &)> &fill) const
{
    Engine *e = engine(c);
    if (!e || !s || !settable(c, s)) return false;
    FrameInput in = FrameInput::withCause(FrameCause::Scripted);
    FrameInputScene part;
    part.scene = s;
    fill(part);
    in.scenes.push_back(std::move(part));
    e->submitFrame(std::move(in));
    return true;
}

bool Commands::engineWide(Call &c) const
{
    if (!st->host->options().outsideClient) return true;
    c.fail("engine-wide: this host serves an outside client");
    return false;
}

bool Commands::mine(Call &c, Scene *s, MadeKind kind, std::uint32_t id, const char *verb) const
{
    if (ownedBy(*st, s)) return true;
    const auto it = st->scenes.find(s);
    if (it != st->scenes.end() && it->second.serial == s->serial() && it->second.made.count(madeKey(kind, id))) return true;
    static const char *const kWord[] = {"node", "mesh", "material", "texture", "decal image"};
    c.fail(std::string(kWord[int(kind)]) + " " + std::to_string(id) + " is not this host's to " + verb + ": the scene '" +
           s->name() + "' was handed in by the host's owner, and this host did not make it");
    return false;
}

bool Commands::settable(Call &c, const Scene *s) const
{
    if (ownedBy(*st, s)) return true;
    c.fail("the scene '" + s->name() + "' was handed in by the host's owner: its settings are not this host's to change");
    return false;
}

bool Commands::frame(Call &c) const
{
    if (!st->ownedScenes.empty()) {
        FrameInput step = FrameInput::withCause(FrameCause::Scripted);
        for (EngineState::OwnedScene &o : st->ownedScenes) {
            FrameInputScene part;
            part.scene = o.scene;
            part.stepSerial = ++o.stepSerial;
            step.scenes.push_back(std::move(part));
        }
        st->engine->submitFrame(std::move(step));
    }
    st->engine->renderOneFrame();
    std::string broken;
    for (size_t i = 0; i < st->declared.size();) {
        DeclaredRoutes &d = st->declared[i];
        // a handed-in view or scene its owner destroyed is never read (Script.h, WHAT IS HANDED IN): the declaration
        // cannot be judged - a failed law of the verdict, by name
        if (!held(st->engine->viewPresence(d.view, d.viewId)) || !held(st->engine->scenePresence(d.scene, d.sceneSerial))) {
            const std::string line = "a declared view or its scene was destroyed by the host's owner before the "
                                     "declaration was judged (frame " + std::to_string(d.frames) + ")";
            st->host->law(false, line);
            if (broken.empty()) broken = line;
            st->declared.erase(st->declared.begin() + long(i));
            continue;
        }
        RouteWords ran, pub;
        if (const inspect::ViewEcho *ve = inspect::view(d.view)) {
            const inspect::ViewRoutes vr = ve->routes();
            ran.gather = vr.probeGather; ran.reflection = vr.rayReflect;
        }
        const GiStatus g = d.scene->published().gi;
        ran.field = g.ifdBound;
        ran.cards = g.cards.built;
        ran.store = !g.cascades.empty();
        ran.photon = g.gather.photonRan;
        ran.paused = g.updateBudget == 0;
        const ViewFrames row = d.view->published();
        pub.gather = row.routeGather; pub.reflection = row.routeReflect;
        std::string line;
        const RouteJudgement j = judgeRoutes("view '" + d.view->name() + "'", d.words, ran, row.id != 0, pub,
                                             ++d.frames, line);
        if (j == RouteJudgement::Wait) {
            ++i;
            continue;
        }
        st->host->law(j == RouteJudgement::Held, line);
        if (j == RouteJudgement::Broken && broken.empty()) broken = line;
        st->declared.erase(st->declared.begin() + long(i));
    }
    if (broken.empty()) return true;
    c.fail(broken);
    return false;
}

void registerFrameCommands(Host &host, const Commands &k)
{
    Registry &r = host.registry();
    r.add({"engine.arm", {Access::Changes,
                          {object("arm", {arg("name", Kind::String), arg("value", Kind::Number)})}, Kind::Bool},
           "Sets the engine's measuring arm {name, value} (Engine::arms). A TEST arm opens only in a host started with "
           "--test-doors. An arm is engine-wide: a host for an outside client refuses it."},
          [k](Call &c) -> Value {
              if (!k.engineWide(c)) return Value();
              Engine *e = k.engine(c);
              if (!e) return Value();
              const std::string name = c[0]["name"].asString();
              bool known = false, test = false;
              for (const ArmInfo &a : e->arms())
                  if (a.name == name) { known = true; test = a.test; }
              if (!known) return c.fail("no arm is named '" + name + "'");
              if (test && !k.st->testDoors) return c.fail("'" + name + "' is a test arm: the host was not started with --test-doors");
              bool ok = false;
              const double value = c[0]["value"].asNumber();
              e->request([&](Engine &x) { ok = x.setArm(name, value); });
              if (!ok) return c.refuse(e->lastError());
              return Value(true);
          });
    r.add({"engine.frames", {Access::Changes, {arg("n", Kind::Int).atLeast(0).in("frames")}, Kind::Null},
           "Draws n frames in lockstep, each one grid step (1/60 s) of every scene this host made; returns when the "
           "n-th frame is drawn and published."},
          [k](Call &c) -> Value {
              if (!k.engine(c)) return Value();
              const std::int64_t n = c[0].asInt();
              for (std::int64_t i = 0; i < n; ++i) {
                  // THE KEEP-GOING POLL at each frame boundary (Host::keepGoing: a caller's cancel, and its progress)
                  if (!k.st->host->keepGoing(double(i), double(n)))
                      return c.fail("cancelled at frame " + std::to_string(i) + " of " + std::to_string(n));
                  if (!k.frame(c)) return Value();
              }
              k.st->host->keepGoing(double(n), double(n));   // the end, as progress: every frame is drawn
              return Value();
          });

    // THE ENGINE-WIDE COMMANDS (SCRIPT-IN-ENGINE-1 2c, builder Q): the shader service, the display, the error sink, the
    // renderer's reads and its counters' subscriptions. A SETTER here reaches beyond the scenes and views this host made
    // (Commands::engineWide: a host for an outside client refuses it); a READ changes nothing the engine holds.
    r.add({"engine.shaders.wait", {Access::Reads, {}, Kind::Null},
           "Blocks until no shader build is pending, publishing as jobs land (Engine::waitForAsyncShaders): for a test or "
           "a caller that must hand over a finished picture. UNBOUNDED (the verb takes no bound: Engine.h, \"never on an "
           "interactive path\") and it drives every scene's compiles: engine-wide - a host for an outside client refuses "
           "it."},
          [k](Call &c) -> Value {
              if (!k.engineWide(c)) return Value();
              Engine *e = k.engine(c);
              if (e) e->waitForAsyncShaders();
              return Value();
          });
    r.add({"engine.shaders.placeholdersOnly", {Access::Test, {arg("on", Kind::Bool)}, Kind::Null},
           "A TEST DOOR (it changes what the engine draws): while on, an asynchronous view's waiting objects request only "
           "the placeholder of the pass they are drawn in (Engine::setAsyncShaderPlaceholdersOnly: the startup gate's "
           "tier sweep). Engine-wide: a host for an outside client refuses it."},
          [k](Call &c) -> Value {
              if (!k.engineWide(c)) return Value();
              Engine *e = k.engine(c);
              if (e) e->setAsyncShaderPlaceholdersOnly(c[0].asBool());
              return Value();
          });
    r.add({"engine.shaders.saveCache", {Access::Files, {}, Kind::Bool},
           "Serializes the shader cache now and hands its file write to the engine's writer (Engine::saveShaderCache): true "
           "= handed over (not yet on the disk: engine.shaders.flushCache waits), false = nothing handed over (the cache "
           "off, nothing dirty). Engine-wide: a host for an outside client refuses it."},
          [k](Call &c) -> Value {
              if (!k.engineWide(c)) return Value();
              Engine *e = k.engine(c);
              return e ? Value(e->saveShaderCache()) : Value();
          });
    r.add({"engine.shaders.flushCache", {Access::Files, {arg("budgetMs", Kind::Int).range(0, 60000).in("ms")}, Kind::Bool},
           "Waits up to budgetMs for the shader cache's write saveCache handed off (Engine::flushShaderCache): true when the "
           "writer is idle, false on its budget with the write still running. Engine-wide: a host for an outside client "
           "refuses it."},
          [k](Call &c) -> Value {
              if (!k.engineWide(c)) return Value();
              Engine *e = k.engine(c);
              return e ? Value(e->flushShaderCache(unsigned(c[0].asInt()))) : Value();
          });
    r.add({"engine.shaders.prepareRays", {Access::Changes, {}, Kind::Null},
           "Hands every ray-tier pipeline to its build worker now (Engine::prepareRayPipelines; nothing waits: each counts "
           "as pending until joined); a no-op without the ray tier. Engine-wide: a host for an outside client refuses it."},
          [k](Call &c) -> Value {
              if (!k.engineWide(c)) return Value();
              Engine *e = k.engine(c);
              if (e) e->prepareRayPipelines();
              return Value();
          });
    r.add({"engine.shaders.progress", {Access::Reads, {}, Kind::Object},
           "The shader build's progress (Engine::shaderBuildProgress): {compiled, fromCache, expected} - compiled so far, "
           "served from the cache so far, and how many the last saved run needed (0: never saved)."},
          [k](Call &c) -> Value {
              Engine *e = k.engine(c);
              if (!e) return Value();
              unsigned compiled = 0, fromCache = 0, expected = 0;
              e->shaderBuildProgress(compiled, fromCache, expected);
              return Value(Value::Object{{"compiled", Value(compiled)}, {"fromCache", Value(fromCache)}, {"expected", Value(expected)}});
          });
    r.add({"engine.shaders.compileReport", {Access::Reads, {}, Kind::Object},
           "The compile report (Engine::compileReport): {feedback, cap, dropped, entries, totals, layers} - every compile "
           "of this process (a shader, an Hlms parse, a graphics, compute, ray or atom pipeline) with its outcome (miss, hit, "
           "shared, deferred, failed, unknown), the cache layer that would have served it and why it did not (cold, "
           "dropped, new), its thread, whether a frame waited on it and its ms (a pipeline's is the DRIVER's, from "
           "VK_EXT_pipeline_creation_feedback; -1 unknown); the exact totals by kind and outcome past the entries' cap; "
           "each cache layer's read at boot {layer, bytes, readMs, loadMs, loaded}."},
          [k](Call &c) -> Value {
              Engine *e = k.engine(c);
              return e ? toValue(e->compileReport()) : Value();
          });
    r.add({"engine.display.setPeriod", {Access::Changes, {arg("seconds", Kind::Number).atLeast(0).asFloat().in("s")}, Kind::Null},
           "The display's period the host draws at (Engine::setDisplayPeriod; 0 = unknown): a display property the free "
           "render loop paces by - never a scene's clock. Engine-wide: a host for an outside client refuses it."},
          [k](Call &c) -> Value {
              if (!k.engineWide(c)) return Value();
              Engine *e = k.engine(c);
              if (e) e->setDisplayPeriod(float(c[0].asNumber()));
              return Value();
          });
    r.add({"engine.takeLastError", {Access::Changes, {}, Kind::String},
           "The reason of the engine's most recent failing call, AND the sink cleared (Engine::takeLastError: one sink per "
           "process, every scene's and view's): \"\" when nothing failed since the last take. Engine-wide: a host for an "
           "outside client refuses it (it would drain the owner's diagnostics)."},
          [k](Call &c) -> Value {
              if (!k.engineWide(c)) return Value();
              Engine *e = k.engine(c);
              return e ? Value(e->takeLastError()) : Value();
          });
    r.add({"engine.textureMemory", {Access::Reads, {}, Kind::Array},
           "Every texture the renderer's texture manager holds, one record each, unsorted (Engine::textureMemory): name, "
           "resource, width, height, depth, slices, mipmaps, msaa, format, bytes, renderTarget, uav, manual, pooled, "
           "residency. REFUSED without a backend."},
          [k](Call &c) -> Value {
              Engine *e = k.engine(c);
              if (!e) return Value();
              std::vector<TextureMemoryEntry> out;
              if (!e->textureMemory(out)) return c.refuse("the engine has no texture backend to ask");
              return toValue(out);
          });
    r.add({"engine.validation", {Access::Reads, {}, Kind::Object},
           "The validation layer's proof, read now (Engine::validation): {requested, active, layers, drawEntry} - a row "
           "that runs under the layer asserts requested and active."},
          [k](Call &c) -> Value {
              Engine *e = k.engine(c);
              return e ? toValue(e->validation()) : Value();
          });
    r.add({"engine.publishRenderStats", {Access::Changes, {arg("frames", Kind::Int).range(0, 1000000).in("frames")}, Kind::Null},
           "Subscribes the renderer's geometry counting for the next `frames` frames (Engine::publishRenderStats; 0 ends "
           "it): published as the engine's render statistics, the span's first frame reporting none. Engine-wide: a host "
           "for an outside client refuses it."},
          [k](Call &c) -> Value {
              if (!k.engineWide(c)) return Value();
              Engine *e = k.engine(c);
              if (e) e->publishRenderStats(unsigned(c[0].asInt()));
              return Value();
          });
    r.add({"engine.publishShadowStatus", {Access::Changes, {arg("frames", Kind::Int).range(0, 1000000).in("frames")}, Kind::Null},
           "Subscribes the shadow atlas's pass counters for the next `frames` frames (Engine::publishShadowStatus; 0 ends "
           "it): published with the engine's shadow status, the span's first frame not measured. Engine-wide: a host for "
           "an outside client refuses it."},
          [k](Call &c) -> Value {
              if (!k.engineWide(c)) return Value();
              Engine *e = k.engine(c);
              if (e) e->publishShadowStatus(unsigned(c[0].asInt()));
              return Value();
          });
    r.add({"engine.rayQuery", {Access::Reads, {}, Kind::Object},
           "Whether this device traces rays, and why not: {available, why} (Engine::rayQueryAvailable / rayQueryWhy, "
           "fixed when the device was made). why is \"\" when it traces, \"headless\" on the NULL render system, \"no "
           "device yet\" before the first view, else the one sentence a machine without Vulkan ray query is refused "
           "with (there is no rays-off route)."},
          [k](Call &c) -> Value {
              Engine *e = k.engine(c);
              if (!e) return Value();
              Value::Object o;
              o.emplace_back("available", Value(e->rayQueryAvailable()));
              o.emplace_back("why", Value(e->rayQueryWhy()));
              return Value(std::move(o));
          });
}

Commands makeEngineCommands(Host &host, Engine *engine, std::string bootError, bool testDoors)
{
    auto st = std::make_shared<EngineState>();
    st->host = &host;
    st->engine = engine;
    st->engineSerial = engine ? engine->serial() : 0;
    st->bootError = std::move(bootError);
    st->testDoors = testDoors;
    st->pictureBytesCap = host.options().pictureBytesCap;
    // THE TEST DOORS (Access::Test): refused at the call, by name, unless the host was started with --test-doors
    host.registry().openTestDoors(testDoors);
    // THE HOST's END (THE OWNERSHIP LAW above): what the commands made in a scene they do not own, removed - every node
    // first (a node draws a mesh and a material), then the meshes, then the materials, then the textures and the decal
    // images the materials sampled (Scene::destroyTexture: a decal image's atlas slice is released there, refcounted -
    // a run that loaded one and ended leaves the atlas as it found it); the views and scenes they made follow, released
    // by the registry (the last held first). A scene its owner handed in and destroyed before the host's end took what
    // the host made in it along: it is never read (Engine::scenePresence; Script.h, WHAT IS HANDED IN).
    host.registry().atEnd([st] {
        if (!engineLive(*st)) return;
        for (const MadeKind kind : {MadeKind::Node, MadeKind::Mesh, MadeKind::Material, MadeKind::Texture, MadeKind::DecalTexture})
            for (const auto &[scene, record] : st->scenes) {
                if (!held(st->engine->scenePresence(scene, record.serial))) continue;
                for (auto it = record.made.rbegin(); it != record.made.rend(); ++it) {   // (the highest id first)
                    if (MadeKind(*it >> 32) != kind) continue;
                    const std::uint32_t id = std::uint32_t(*it);
                    if (kind == MadeKind::Node) scene->removeNode(NodeId(id));
                    else if (kind == MadeKind::Mesh) scene->destroyMesh(MeshId(id));
                    else if (kind == MadeKind::Material) scene->destroyMaterial(MaterialId(id));
                    else scene->destroyTexture(TextureId(id));
                }
            }
        st->scenes.clear();
    });
    const Commands k(st);
    // THE KINDS BOUND AT REGISTRATION (one kind, one type - never "whoever holds first"): what each held kind's handle
    // names, and the kinds that carry the engine's own ids
    // (a scene and a view carry their IDENTITY from the moment they are held - their serial and id, read while they
    // live: the guard asks the engine for the pointer AND it, so a later one at a dead one's address is not it)
    host.registry().bindKind<Scene>(kScene, [](const void *s) { return std::uint64_t(static_cast<const Scene *>(s)->serial()); });
    host.registry().bindKind<View>(kView, [](const void *v) { return std::uint64_t(static_cast<const View *>(v)->id()); });
    host.registry().bindKind<Image>(kPicture);
    host.registry().bindKind<ImageF>(kRadiance);
    host.registry().nameKind(kNode);
    host.registry().nameKind(kMesh);
    host.registry().nameKind(kMaterial);
    host.registry().nameKind(kTexture);
    host.registry().nameKind(kDecalTexture);
    registerSceneCommands(host, k);
    registerViewCommands(host, k);
    registerNodeCommands(host, k);
    registerGiCommands(host, k);
    registerFrameCommands(host, k);
    registerPictureCommands(host, k);
    registerMaterialCommands(host, k);
    registerLightCommands(host, k);
    registerEffectsCommands(host, k);
    registerAtomCommands(host, k);
    registerStatusCommands(host, k);
    registerGiReadCommands(host, k);
    registerReferenceCommands(host, k);
    // THE EXISTENCE OF THE ENGINE's OWN IDS (THE HANDLES, Script.h; the lead's S1): a node, mesh, material, texture or
    // decal-image handle names the engine's id, and the ENGINE is asked (Scene::nodePresence...; ONE READ PER KIND: a
    // decal image is never a texture) whether its scene - the command's first target - holds it now: a dead or foreign
    // id FAILS by name before the command runs (Scene::setNodeTransform would ignore it). In the render thread's mode
    // the read is unanswered and the call FAILS saying so (the editor client's door, P3). A scene the engine no longer
    // holds (handed in, then destroyed by its owner) is never asked.
    const auto presence = [st](const char *kind, Scene::Presence (*ask)(const Scene &, std::uint32_t)) {
        return [st, kind, ask](const Call &c, std::uint32_t id, std::string &why) {
            const Scene *s = c.info().signature.params.empty() || c.info().signature.params[0].handle != kScene
                                 ? nullptr : c.object<Scene>(c[0]);
            if (!s) {
                why = std::string("a ") + kind + " is named with its scene: this command's first target names no engine "
                      "scene";
                return false;
            }
            if (!st->engine || !Engine::isLive(st->engineSerial) ||
                !held(st->engine->scenePresence(s, c.registry().identityOf(c[0].asInt())))) {
                why = std::string("the ") + kind + "'s scene is gone (its engine ended, or its owner destroyed it)";
                return false;
            }
            const Scene::Presence p = ask(*s, id);
            if (p == Scene::Presence::Present) return true;
            why = p == Scene::Presence::Absent
                      ? std::string(kind) + " " + std::to_string(id) + " is not a " + kind + " of scene '" + s->name() +
                            "' (another scene's, or destroyed)"
                      : std::string("the ") + kind + " cannot be checked: a render thread owns the engine (its "
                        "existence read is unanswered there)";
            return false;
        };
    };
    host.registry().checkKind(kNode, presence(kNode, [](const Scene &s, std::uint32_t id) { return s.nodePresence(id); }));
    host.registry().checkKind(kMesh, presence(kMesh, [](const Scene &s, std::uint32_t id) { return s.meshPresence(id); }));
    host.registry().checkKind(kMaterial, presence(kMaterial, [](const Scene &s, std::uint32_t id) {
                                  return s.materialPresence(id);
                              }));
    host.registry().checkKind(kTexture, presence(kTexture, [](const Scene &s, std::uint32_t id) {
                                  return s.texturePresence(id);
                              }));
    host.registry().checkKind(kDecalTexture, presence(kDecalTexture, [](const Scene &s, std::uint32_t id) {
                                  return s.decalTexturePresence(id);
                              }));
    return k;
}

void registerEngineCommands(Host &host, Engine *engine, std::string bootError, bool testDoors)
{
    makeEngineCommands(host, engine, std::move(bootError), testDoors);
}

}}}  // namespace jahshaka::engine::script
