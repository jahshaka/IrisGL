#pragma once
// THE ONE RAY PREDICATE AS A PURE FUNCTION (NO-RAY-CUT-1 stage 2; no Ogre, no device): there is no rays-off route, so
// whether the engine traces is the DEVICE's answer alone. OgreEngine::noteDevice fixes Engine::rayQueryAvailable /
// rayQueryWhy from it, prepareDevice refuses with its sentence, and tests/engine test_ray_predicate.cpp holds it
// (engine.ray_predicate).

namespace jahshaka::engine::detail {

/// THE SENTENCE a machine without Vulkan ray query is told at start-up (Studio's one dialog shows it as written).
inline constexpr const char *kRayQueryRefusal =
    "This graphics device or driver does not support Vulkan ray query, which Jahshaka needs to render: "
    "update the graphics driver, or use a GPU with hardware ray tracing.";
/// ...and the NULL render system's reason (a headless engine renders nothing; it is never refused).
inline constexpr const char *kRayQueryHeadless = "headless";

struct RayQueryAnswer {
    bool available = false;   ///< the engine traces
    const char *why = "";     ///< empty when it does; else kRayQueryHeadless or kRayQueryRefusal
    bool refused = false;     ///< a RENDERING device without ray query: the hard error
};

/// `headless`: the NULL render system; `deviceRays`: the device enabled the ray extensions and features at
/// vkCreateDevice and stores to the tier's history formats (OgreEngine::deviceRayQuery).
constexpr RayQueryAnswer rayQueryAnswer(bool headless, bool deviceRays)
{
    return headless     ? RayQueryAnswer{ false, kRayQueryHeadless, false }
           : deviceRays ? RayQueryAnswer{ true, "", false }
                        : RayQueryAnswer{ false, kRayQueryRefusal, true };
}

}   // namespace jahshaka::engine::detail
