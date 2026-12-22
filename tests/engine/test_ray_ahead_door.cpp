// engine.ray_ahead_door (SHADER-SYSTEM-1 stage 7, call 3; the lead's ruling P1; CPU, no engine) - THE RAY CONSUMER's DOOR
// (irisgl engine/src/RayAheadDoor.h says why). The laws:
//   (1) A BUILD STILL RUNNING IN A SCENE ON THE SERVICE IS NEVER JOINED: NotThisFrame (RED before stage 7: a Complete frame -
//       the editor's, the startup gate's tails - joined a cold driver compile on the render thread);
//   (2) a SYNCHRONOUS scene (a script, MCP, the selftest, a fixture) joins it, on purpose (the control:
//       the door does join where the law says it must);
//   (3) a FINISHED build is joined at once in any scene (no wait), unless the test door holds it (running);
//   (4) no build pending (joined already, or never started) runs the consumer: Run;
//   (5) P3 (A ROUTE JOINS A FRAME ONLY WHEN ITS PIPELINE AND ITS LANDED SET ARE BOTH BUILT): in a scene on the service a
//       route whose landed set is not built is refused - its build finished, joined or never started (RED before P3: a
//       finished build joined and its consumer ran, the landed pass's permutations not built: the gather's black cut);
//       a synchronous scene never reads the set (its pass compiles in its frame: the control).
#include "RayAheadDoor.h"

#include <cstdio>

static int gFailures = 0;
#define CHECK(cond, ...) do { if (cond) { std::printf("ok:   "); std::printf(__VA_ARGS__); std::printf("\n"); } \
    else { std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); ++gFailures; } std::fflush(stdout); } while (0)

using namespace jahshaka::engine::rayahead;

int main()
{
    CHECK(door(true, true, true, true) == Door::NotThisFrame,
          "(1) a running build, the scene on the service: NOT THIS FRAME (never joined)");
    CHECK(door(true, true, false, true) == Door::Join,
          "(2) a running build, a synchronous scene: JOINED, on purpose (the control)");
    CHECK(door(true, false, true, true) == Door::Join && door(true, false, false, true) == Door::Join,
          "(3) a finished build: joined at once in either scene");
    CHECK(door(false, true, true, true) == Door::Run && door(false, false, false, true) == Door::Run,
          "(4) no build pending: the consumer runs");
    CHECK(door(true, false, true, false) == Door::NotThisFrame &&
              door(false, false, true, false) == Door::NotThisFrame &&
              door(true, true, true, false) == Door::NotThisFrame,
          "(5) the landed set not built, the scene on the service: NOT THIS FRAME (finished, joined or "
          "running)");
    CHECK(door(true, false, false, false) == Door::Join && door(false, false, false, false) == Door::Run,
          "(5) the landed set not built, a synchronous scene: the set is not read (the control)");
    if (gFailures) std::printf("\nengine.ray_ahead_door: FAILED (%d)\n", gFailures);
    else std::printf("\nengine.ray_ahead_door: PASSED\n");
    return gFailures ? 1 : 0;
}
