// PhotonDirect.h - THE NEW PHOTON's DIRECT LIGHT ON THE SCREEN (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P5): what a pixel
// sees of the sun at its contacts, by one ray an eye. The ray tier finds the view's inputs and registers the answers for the pass
// (RayQueryTier::recordSunContact); the jobs and what they keep are here.
#pragma once

#include "ScreenProbeGather.h"

#include <map>
#include <string>
#include <vector>

namespace jahshaka {
namespace engine {

class PhotonDirect {
public:
    explicit PhotonDirect(GatherHost &host) : mHost(host) {}
    /// ONE VIEW's FRAME as both jobs read it: an eye a layer of every screen texture, its camera the eye's own.
    struct Screen {
        const detail::OgreScene *scene = nullptr;
        Ogre::TextureGpu *normals = nullptr, *depth = nullptr;
        unsigned width = 0u, height = 0u, eyes = 1u;
        float eye[2][5][4] = {};        ///< jah_photon_eye.glsl's PhotonEye
        float viewAxis[3][4] = {};      ///< the rendering camera's, for both eyes: the normals are in its space
        float proj[4] = {};             ///< the depth's A and B, the rasteriser's snap in pixels, the drawn surface's footprints
        VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
        const std::vector<uint32_t> *geomRowOfSlot = nullptr;
        uint64_t alphaTable = 0u;
    };
    /// Toward the sun and the contact's range; the share of it handed over to the map; the shadow casters' mask; pixels across a ray.
    struct Sun { float toward[4] = {}; float fade = 0.0f; unsigned mask = 0u, side = 1u; };
    /// The sun's visibility into `out` (R8, a layer an eye), left readable by nobody: the caller orders its reader. False: nothing was
    /// dispatched, by `why`.
    bool recordSun(const void *key, const Screen &in, const Sun &sun, Ogre::TextureGpu *out, std::string &why);
    void forget(const void *key);
    void close();

private:
    static constexpr unsigned kRing = 3u, kMaxViews = 8u, kBindings = 8u;
    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void *mapped = nullptr;
        VkDeviceSize bytes = 0u;
    };
    /// One job of one view: what the card may still read of its last frames.
    struct Work {
        uint32_t frame = 0u;
        Buffer params[kRing], rowOfSlot[kRing];
        VkDescriptorSet sets[kRing] = {};
    };
    bool make(std::string &err);
    bool fit(Buffer &b, VkDeviceSize bytes, VkBufferUsageFlags usage, std::string &err);
    void drop(Work &w);
    GatherHost &mHost;
    std::map<const void *, Work> mSun;
    VkDescriptorSetLayout mLayout = VK_NULL_HANDLE;
    VkPipelineLayout mPipeLayout = VK_NULL_HANDLE;
    VkDescriptorPool mPool = VK_NULL_HANDLE;
    VkShaderModule mModule = VK_NULL_HANDLE;
    VkPipeline mPipeline = VK_NULL_HANDLE;
    std::string mFailed;   ///< why the jobs cannot be made on this device; asked once
};

}}   // namespace jahshaka::engine
