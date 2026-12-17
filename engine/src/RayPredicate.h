#pragma once
// THE ONE RAY PREDICATE AS A PURE FUNCTION (NO-RAY-CUT-1 stages 2 and 5; no Ogre, no device): there is no rays-off route,
// so whether the engine traces is the DEVICE's answer alone, and that answer is EVERY fact the ray tier needs of the device
// - the facts RayQueryTier::open once refused itself, after the view was made, are asked here, before it (stage 5: a
// device between the two predicates drew with no ray tier). OgreEngine::deviceRayQuery measures the facts, noteDevice
// fixes Engine::rayQueryAvailable / rayQueryWhy from this answer, every path that makes the device refuses with its
// sentence, and tests/engine test_ray_predicate.cpp holds it (engine.ray_predicate).
#include <cstring>

namespace jahshaka::engine::detail {

/// THE DEVICE FACTS THE RAY TIER NEEDS, in the order they are asked (a later fact is measured only on a device that holds
/// the earlier ones: no ray query, no acceleration-structure entry points to load).
enum class RayFact : unsigned {
    Vulkan,           ///< the engine runs on the Vulkan render system
    Vulkan12,         ///< the device's API is 1.2 or newer (the tier's SPIR-V 1.4 module needs it)
    RayQuery,         ///< the device enabled VK_KHR_ray_query
    AsEntryPoints,    ///< every VK_KHR_acceleration_structure entry point the tier calls loads
    SubgroupOps,      ///< compute subgroups with the ballot / vote / arithmetic / shuffle operations (rq_reflect.comp)
    FramesInFlight,   ///< the render system's frames in flight fit the tier's rings
    StorageFormats,   ///< the device stores to the tier's history formats (RGBA16F, RG32UI)
    DescriptorIndexing,   ///< the device enabled the four descriptor-indexing bits the bindless reads need (PHOTON-S1 a)
    Count
};
inline constexpr unsigned kRayFactCount = unsigned(RayFact::Count);

/// A fact's name (the test door JAHSHAKA_RAY_DENY names one) and THE SENTENCE a machine that fails it is told at
/// start-up (Studio's one dialog shows it as written): one sentence, naming the fact.
struct RayFactText {
    const char *name = "";
    const char *sentence = "";
};
#define JAH_RAY_REFUSAL(fact)                                                                                          \
    "This graphics device or driver does not support Vulkan ray query as Jahshaka needs it to render (" fact          \
    "): update the graphics driver, or use a GPU with hardware ray tracing."
inline constexpr RayFactText kRayFacts[kRayFactCount] = {
    { "vulkan", JAH_RAY_REFUSAL("the engine is not running on Vulkan") },
    { "vulkan-1.2", JAH_RAY_REFUSAL("the device reports a Vulkan version below 1.2") },
    { "ray-query", JAH_RAY_REFUSAL("the driver does not advertise VK_KHR_ray_query") },
    { "as-entry-points", JAH_RAY_REFUSAL("a VK_KHR_acceleration_structure entry point is missing") },
    { "subgroup-ops", JAH_RAY_REFUSAL("its compute subgroups lack the ballot, vote, arithmetic or shuffle operations") },
    { "frames-in-flight", JAH_RAY_REFUSAL("it keeps more frames in flight than the ray tier's rings hold") },
    { "storage-formats", JAH_RAY_REFUSAL("it cannot store to the ray tier's RGBA16F and RG32UI history images") },
    { "descriptor-indexing", JAH_RAY_REFUSAL("it lacks a descriptor-indexing feature: runtime descriptor arrays, "
                                             "non-uniform sampled-image indexing, partially bound or variable-count "
                                             "bindings") },
};
#undef JAH_RAY_REFUSAL
/// ...and the NULL render system's reason (a headless engine renders nothing; it is never refused).
inline constexpr const char *kRayQueryHeadless = "headless";

/// What the device was measured to hold, fact by fact (OgreEngine::deviceRayQuery); a fact not measured is not held.
struct RayDeviceFacts {
    bool held[kRayFactCount] = {};
};

struct RayQueryAnswer {
    bool available = false;   ///< the engine traces
    const char *why = "";     ///< empty when it does; else kRayQueryHeadless or the first fact's sentence
    bool refused = false;     ///< a RENDERING device that fails a fact: the hard error
};

/// `headless`: the NULL render system; `facts`: the device's. The first fact not held names the refusal.
constexpr RayQueryAnswer rayQueryAnswer(bool headless, const RayDeviceFacts &facts)
{
    if (headless) return RayQueryAnswer{ false, kRayQueryHeadless, false };
    for (unsigned i = 0; i < kRayFactCount; ++i)
        if (!facts.held[i]) return RayQueryAnswer{ false, kRayFacts[i].sentence, true };
    return RayQueryAnswer{ true, "", false };
}

/// THE DOOR's ONE NAME THAT IS NOT A DEVICE FACT: JAHSHAKA_RAY_DENY=tier-open fails the ray tier's OWN open (as its
/// pipelines' failure would: RayQueryTier::open) on a device that holds every fact - the latch's row
/// (engine.ray_tier_latch). denyRayFact names no fact by it: the predicate is untouched.
inline constexpr const char *kRayDenyTierOpen = "tier-open";

/// THE TEST DOOR's pure half (JAHSHAKA_RAY_DENY=<a fact's name>: fault injection, the refusal's only door on a device that
/// holds every fact - a measurement switch for engine.ray_refusal, not a mode): the named fact is taken as not held.
/// False when `name` names no fact (nothing is denied).
inline bool denyRayFact(RayDeviceFacts &facts, const char *name)
{
    for (unsigned i = 0; i < kRayFactCount; ++i)
        if (name && std::strcmp(name, kRayFacts[i].name) == 0) {
            facts.held[i] = false;
            return true;
        }
    return false;
}

}   // namespace jahshaka::engine::detail
