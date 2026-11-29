#pragma once
// THE RAW CREATES' ONE NOTE (SHADER-SYSTEM-1 stage 8): the engine's own pipeline creates - the ray tier's compute
// (RayQueryTier::createComputePipeline) and the Atom's graphics (OgreAtomIdPass.cpp, OgreAtomCasterPass.cpp) - write
// the compile report's entry through the fork's one note (VulkanDevice::jahFeedbackBegin before the call chains the
// driver's creation feedback; this after it), exactly as the render system's own two sites do.
#include "OgreVulkanDevice.h"

namespace jahshaka { namespace engine { namespace detail {

/// After the create: its entry (the driver's ms and cache hit, the result); a ray create that made its pipeline is
/// also the pipeline layer's dirt (ShaderCache::notePipelineDirt). Any thread; never throws.
void noteCreate(const Ogre::VulkanDevice::JahFeedback &fb, Ogre::uint8 kind, const char *name, VkResult result,
                Ogre::uint32 aheadId = UINT32_MAX);

}}}  // namespace jahshaka::engine::detail
