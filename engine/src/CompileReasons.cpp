// THE COMPILE REPORT's CLASSIFIERS (SHADER-SYSTEM-1 stage 8; Shaders.h; the CPU row engine.compile_reasons). Pure:
// the fork's raw facts of a compile (OgreRenderSystem.h JahCompileKind, JahCreateResult, JahFeedbackBits) to the
// report's words, and a miss's reason from its cache layer's read at boot.
#include "jahshaka/engine/Shaders.h"

namespace jahshaka { namespace engine {

const char *compileKindName(unsigned kind) {
    static const char *const kNames[] = {"shader", "parse", "graphics", "compute", "ray", "atom"};
    return kind < 6u ? kNames[kind] : "unknown";
}

const char *compileOutcome(unsigned kind, unsigned result, unsigned feedbackBits) {
    if (result == 3u) return "shared";     // served by an equal pipeline made already: no create
    if (result == 1u) return "deferred";   // a deadline past: the driver's COMPILE_REQUIRED, or never asked - never a miss
    if (result == 2u) return "failed";
    if (kind < 2u) return "miss";          // a shader compiled or a recipe parsed: nothing served it
    // A pipeline without the driver's account (no extension, or its VALID bit clear) is unknown, never a miss or a hit
    if (!(feedbackBits & 1u) || !(feedbackBits & 2u)) return "unknown";
    return (feedbackBits & 4u) ? "hit" : "miss";
}

const char *compileLayerOf(unsigned kind) {
    return kind == 0u ? "microcode" : kind == 1u ? "hlms" : kind < 6u ? "pipeline" : "unknown";
}

const char *compileReason(const std::string &outcome, bool layerLoaded, unsigned long long layerBytes) {
    if (outcome != "miss") {
        static const char *const kPass[] = {"hit", "shared", "deferred", "failed", "unknown"};
        for (const char *p : kPass)
            if (outcome == p) return p;
        return "unknown";
    }
    if (layerLoaded) return "new";                 // the layer stood and this one was not in it
    return layerBytes == 0 ? "cold" : "dropped";   // nothing on disk / on disk but not taken (a moved key, a refusal)
}

}}  // namespace jahshaka::engine
