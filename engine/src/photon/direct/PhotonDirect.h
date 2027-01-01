// PhotonDirect.h - THE NEW PHOTON's DIRECT LIGHT ON THE SCREEN (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P5): what a pixel
// sees of the sun at its contacts, by one ray an eye, and of the area lights, by a bit a stratum. The ray tier finds the view's inputs and registers the answers for the pass
// (RayQueryTier::recordSunContact, recordAreaBits); the jobs and what they keep are here.
#pragma once

#include "photon/PhotonHost.h"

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
    /// The forward area lights in HlmsPbs's order (EnginePrivate.h forwardLtcLights), the strata a side, the casters' mask, the prepass'
    /// roughness.
    struct Area { const std::vector<const Ogre::Light *> *lights = nullptr; unsigned strata = 8u, mask = 0u; Ogre::TextureGpu *roughness = nullptr; };
    /// The area lights' visible shares into `out` (RG32_UINT at the target's size, a layer an eye: the diffuse and the specular share of
    /// light i in byte i).
    bool recordArea(const void *key, const Screen &in, const Area &area, Ogre::TextureGpu *out, std::string &why);
    /// What a view's store takes, in bytes.
    unsigned long long areaBytes(const void *key) const;
    void forgetArea(const void *key);
    void forget(const void *key);
    void close();

private:
    static constexpr unsigned kRing = 3u, kMaxViews = 8u, kBindings = 15u;
    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void *mapped = nullptr;
        VkDeviceSize bytes = 0u;
    };
    /// One job of one view: what the card may still read of its last frames.
    struct Work {
        uint32_t frame = 0u;
        Buffer params[kRing], rowOfSlot[kRing], area[kRing];
        VkDescriptorSet sets[kRing] = {};
    };
    /// ...and what the area visibility keeps of a view (jah_area_bits.glsl): the bits, the surfaces, this frame's shares.
    struct AreaWork : Work {
        Ogre::TextureGpu *bits[2] = {}, *surface[2] = {}, *share = nullptr;
        unsigned now = 0u;
        bool holds = false;
        float last[2][5][4] = {};
        const detail::OgreScene *scene = nullptr;
        std::vector<const Ogre::Light *> lights;
        std::vector<float> placed;      ///< the lights' places and the material edits: a change asks every stratum again
        unsigned long long closeSeen = 0ull;
    };
    enum Job { kSunJob = 0, kAreaBitsJob, kAreaResolveJob, kJobs };
    bool make(Job job, std::string &err);
    /// The ring's next set with the block and the prepass in it; `extra`: the job's own bindings (their infos stand until it returns).
    bool bind(Work &w, const Screen &in, const Sun &sun, const float (*last)[5][4], std::vector<VkWriteDescriptorSet> extra,
              const std::vector<Ogre::TextureGpu *> &written, const std::vector<Ogre::TextureGpu *> &read, std::string &why);
    void dispatch(VkCommandBuffer cmd, const Work &w, Job job, unsigned x, unsigned y, unsigned layers);
    void dropImages(AreaWork &w);
    bool fit(Buffer &b, VkDeviceSize bytes, VkBufferUsageFlags usage, std::string &err);
    void drop(Work &w);
    GatherHost &mHost;
    std::map<const void *, Work> mSun;
    std::map<const void *, AreaWork> mArea;
    VkDescriptorSetLayout mLayout = VK_NULL_HANDLE;
    VkPipelineLayout mPipeLayout = VK_NULL_HANDLE;
    VkDescriptorPool mPool = VK_NULL_HANDLE;
    VkShaderModule mModule[kJobs] = {};
    VkPipeline mPipeline[kJobs] = {};
    std::string mFailed;   ///< why a job cannot be made on this device; asked once
};

}}   // namespace jahshaka::engine
