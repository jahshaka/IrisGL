// PhotonGather.h - THE NEW PHOTON's SCREEN GATHER (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P1): a view's
// probes, placed per eye, and their rays, answered by the cards' direct light and the sky. The ray tier records it in the
// old gather's place where the scene's arm photon.module is 1 (RayQueryTier::recordGather), from the same inputs.
// A pass that casts rays is the ray tier's (raw Vulkan: Ogre binds no acceleration structure); every other pass is an Ogre
// compute job through photon/PhotonDispatch.h's door.
#pragma once

#include "ScreenProbeGather.h"

#include <map>
#include <string>

namespace jahshaka {
namespace engine {

class PhotonGather {
public:
    explicit PhotonGather(GatherHost &host) : mHost(host) {}
    /// The frame's placement and trace; a frame an input or a pipeline is missing writes nothing.
    void record(const void *key, const GatherInputs &in);
    void forget(const void *key);
    void forgetScene(const detail::OgreScene *scene);
    void close();

    /// One view's rays of its last frame the card has finished: `noCard` of `hits` met no valid card and gave no light.
    struct Rays {
        uint32_t traced = 0u, hits = 0u, noCard = 0u, sky = 0u;
    };
    /// The scene's views added up.
    Rays rays(const detail::OgreScene *scene) const;

private:
    static constexpr unsigned kRing = 3u, kMaxViews = 8u;
    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void *mapped = nullptr;
        VkDeviceSize bytes = 0u;
    };
    struct View {
        const detail::OgreScene *scene = nullptr;
        unsigned w = 0u, h = 0u, layers = 0u, stride = 0u, gridW = 0u, gridH = 0u;
        uint32_t frame = 0u;
        Buffer params[kRing], counts[kRing], rowOfSlot[kRing];
        VkDescriptorSet sets[kRing] = {};
        /// What the ray pass and the Ogre jobs share is Ogre's (the solver orders both kinds of pass): the view's
        /// parameters, the probes, the atlas.
        Ogre::UavBufferPacked *view = nullptr, *probes = nullptr;
        Ogre::TextureGpu *atlas = nullptr;
        Rays last;
    };
    bool makePipeline(std::string &err);
    bool ensure(View &v, const GatherInputs &in, unsigned stride, std::string &err);
    bool fit(Buffer &b, VkDeviceSize bytes, VkBufferUsageFlags usage, bool host, std::string &err);
    void drop(View &v);

    GatherHost &mHost;
    std::map<const void *, View> mViews;
    bool mFailed = false;
    VkDescriptorSetLayout mLayout = VK_NULL_HANDLE;
    VkPipelineLayout mPipeLayout = VK_NULL_HANDLE;
    VkDescriptorPool mPool = VK_NULL_HANDLE;
    VkShaderModule mModule = VK_NULL_HANDLE;
    VkPipeline mTrace = VK_NULL_HANDLE;
};

}   // namespace engine
}   // namespace jahshaka
