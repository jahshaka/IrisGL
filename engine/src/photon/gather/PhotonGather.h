// PhotonGather.h - THE NEW PHOTON's SCREEN GATHER (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P1): a view's
// probes, placed per eye, and their rays, answered by the cards' direct light and the sky. The ray tier records it in the
// old gather's place where the scene's arm photon.module is 1 (RayQueryTier::recordGather), from the same inputs.
// A pass that casts rays is the ray tier's (raw Vulkan: Ogre binds no acceleration structure); every other pass is an Ogre
// compute job through photon/PhotonDispatch.h's door.
#pragma once

#include "photon/cards/CardSchedule.h"
#include "photon/far/FarPool.h"
#include "photon/PhotonHost.h"
#include "SurfaceCache.h"

#include <OgrePrerequisites.h>
#include <Vao/OgreAsyncTicket.h>

#include <map>
#include <memory>
#include <string>

namespace jahshaka {
namespace engine {

class PhotonGather {
public:
    explicit PhotonGather(GatherHost &host) : mHost(host) {}
    /// The five ray jobs' pipelines, each built ahead on a worker of the tier's (RayQueryTier's AheadIds) once the render
    /// thread has made what they share; a build that failed turns the module off, by its reason.
    enum class Job : unsigned { Trace, Cards, Far, Glass, Reflect };
    bool makeShared(std::string &err);
    bool makePipeline(Job job, std::string &err);
    void notePipelineFailed(const std::string &why);
    /// The frame's light: the probes placed, traced, filtered and integrated; a frame an input or a pipeline is missing
    /// writes nothing and moves no state of the view. False: put off, one of its Ogre jobs still builds in the background.
    /// `unweighted`: the arm gather.interpUnweighted.
    bool record(const void *key, const GatherInputs &in, bool unweighted);
    /// THE VIEW's LIGHT REGISTERED for the pass that shades with it, when it was made for a target of this size; again for the
    /// frame's capture; and taken away when the pass ends (a view that goes takes its own with it).
    void bind(const void *key, unsigned w, unsigned h);
    void bindAgain(const void *key) const;
    void release(const void *key) const;
    /// THE CARDS' BOUNCE, once a frame for the scene and for both eyes: the visits' rays, then their fold into the Indirect
    /// layer and its moments. False: nothing was dispatched and no visit is made (no view of the scene has recorded yet - its
    /// far plane ends the rays - or an input or a pipeline is missing); its fold still building is told to the scene.
    /// A job of no visit asks for the fold alone, ahead of the first (true: it is built).
    bool recordCards(detail::OgreScene *scene, const HitSetSources &hits, const CardBounceTrace &job);
    /// THE FAR CACHE's FRAME, before any ray of the frame: the marks of some frames ago into its pool (FarPool.h), the visits it
    /// owes, their rays and their fold. Once a frame for the scene and for both eyes.
    void recordFar(detail::OgreScene *scene, const HitSetSources &hits, const FarTrace &job);
    /// The scene's passes bind its far cache FROM ITS FIRST FRAME, before a build or a visit: with no probe yet it reads as no light, and no
    /// material is built twice, for the old stores' passes and for the cache's.
    void bindFarCache(detail::OgreScene *scene);
    /// THE BLENDED PASSES' REFLECTIONS (rq_photon_glass.comp), after the pass that appended `job`'s records and before their add: the
    /// tier's own buffers, the caller's barriers about them. False: nothing was dispatched and the sums stay as they were.
    struct GlassJob {
        VkBuffer list = VK_NULL_HANDLE, sums = VK_NULL_HANDLE, counts = VK_NULL_HANDLE;   ///< counts: a Rays
        VkImageView air = VK_NULL_HANDLE;
        unsigned which = 0u;   ///< the view's list: the blended pass's, the refractives'
        /// rq_photon_glass.comp's Glass block
        struct Block { float list[4] = {}, size[4] = {}, eye[2][4] = {}, fog[8][4] = {}; } block;
    };
    bool recordGlass(const void *key, detail::OgreScene *scene, const HitSetSources &hits, const GlassJob &job);
    void forget(const void *key);
    /// The view's chain is taken down to be made again (a tier, a pass more or less): what was made of its own images goes, the view's light stays.
    void chainGone(const void *key);
    /// The view's images stand, black where new, and its passes bind them (bind) though no light of it was made yet.
    void hold(const void *key, const GatherInputs &in);
    /// Its sky's share, for the fog of its blended pass; null: it holds none.
    Ogre::TextureGpu *skyVisOf(const void *key) const;
    void forgetScene(const detail::OgreScene *scene);
    void close();

    /// One view's rays of its last frame the card has finished: `noCard` of `hits` met no valid card and were shaded from
    /// their material; `refused` are no sample.
    struct Rays {
        uint32_t traced = 0u, hits = 0u, noCard = 0u, sky = 0u, back = 0u, far = 0u, calls = 0u, texels = 0u, covered = 0u, refused = 0u;
    };
    /// The cards' rays of the scene, added up over every dispatch the card has finished, and those dispatches.
    void cardCounts(const detail::OgreScene *scene, CardCacheStatus::BounceCounts &out) const;
    /// ...and each dispatch's trace calls by the cache's frame, those landed since the last call (called once a frame).
    void cardCalls(const detail::OgreScene *scene, std::vector<CardCallCount> &out);
    /// The far cache of the scene: its probes, those read lately, the cells that found no place at the newest marks; the visits
    /// made; the fewest visits since the last change of the light of a probe the rays still read, and the frames that has been a whole cap;
    /// the newest finished dispatch's rays, trace calls and directions refused; its means' relative standard error (-1: none).
    struct FarStatus {
        bool over = false;   ///< more cells wanted than the pool holds (far::visitsAFrame)
        uint32_t probes = 0u, inUse = 0u, unplaced = 0u, least = 0u, atCap = 0u, rays = 0u, calls = 0u, refused = 0u;
        uint32_t round = 0u;   ///< the frames a round of the visits takes
        unsigned long long visits = 0ull;
        float se = -1.0f;
    };
    FarStatus farStatus(const detail::OgreScene *scene) const;
    /// The scene's views: their rays added up, the fewest frames at the mean's cap since an input moved (0: inside the
    /// cap), the largest published relative error (the mean over the probes of jahProbeRelSe; -1: none yet), the most
    /// surface pixels a view found no history for on their plane (added up over its frames), the most its last finished frame
    /// left with no light.
    struct Status {
        Rays rays, reflect;   ///< (the reflection's: `texels` its traced pixels)
        unsigned long long restarts = 0ull;
        unsigned unlit = 0u, farPixels = 0u;
        unsigned cuts = 0u;           ///< the camera cuts a view restarted on, the gather's mean and the reflection's
        unsigned framesAtCap = 0u, meanFrames = 0u;   ///< (the views' fewest: frames since the first cap was full, the mean's own count)
        unsigned reflectAtCap = 0u;   ///< (of the traced reflection's own memory)
        float se = -1.0f, roughSe = -1.0f, reflectSe = -1.0f;   ///< (the rough lobe's, the traced reflection's as shown: the root of the pixels' mean square)
        bool ran = false;
    };
    Status status(const detail::OgreScene *scene) const;
    /// One view's frames since an input moved, and what its parts ask of them (0: no reflection); false: it never ran.
    bool stillOf(const void *key, unsigned &still, unsigned &gatherCap, unsigned &reflectCap) const;

private:
    static constexpr unsigned kRing = cards::kCountRing, kMaxViews = 8u;
    struct Buffer {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void *mapped = nullptr;
        VkDeviceSize bytes = 0u;
    };
    struct View {
        NodeId sceneId = 0u;   ///< OgreScene::historyId: a scene's address can come back, its id never does
        detail::MovingSequence moving;   ///< the rays' sequence (MovingSample.h, the one rule)
        unsigned w = 0u, h = 0u, layers = 0u, stride = 0u, gridW = 0u, gridH = 0u;
        uint32_t frame = 0u, boundFrame = ~0u;   ///< ...and the host's frame its light was last registered in
        Buffer params[kRing], counts[kRing], rowOfSlot[kRing];
        VkDescriptorSet sets[kRing] = {};
        /// THE REFLECTION's: its job's own set, counts and media, and the traced light (8 bytes a pixel an eye), held while the view traces one.
        Buffer reflectCounts[kRing], reflectMedia[kRing];
        VkDescriptorSet reflectSets[kRing] = {};
        Ogre::TextureGpu *traced = nullptr;
        /// ...its mean and that mean's state (jah_reflect_memory.glsl), this frame's and the last's (12 bytes a pixel an eye, twice); the
        /// frame they stand at and the pixels across a ray then: a history of neither is none.
        Ogre::TextureGpu *tracedMean[2] = {}, *tracedState[2] = {};
        unsigned tracedAt = 0u, tracedSide = 0u;
        bool lastPicture = false;   ///< the chain standing drew the view's last frame: its last picture is one
        /// What the ray pass and the Ogre jobs share is Ogre's (the solver orders both kinds of pass): the view's
        /// parameters, the probes, the atlas.
        Ogre::UavBufferPacked *view = nullptr, *probes = nullptr, *sh = nullptr, *errors = nullptr;
        /// ...and the filter's directional light, the atlas's size.
        Ogre::TextureGpu *atlas = nullptr, *directional = nullptr;
        /// The outputs (8 + 1 + 8 bytes a pixel an eye) and the history's two halves (16 each).
        Ogre::TextureGpu *irradiance = nullptr, *skyVis = nullptr, *mean[2] = {}, *surface[2] = {}, *rough[2] = {};
        Ogre::SceneManager *sceneMgr = nullptr;
        Ogre::AsyncTicketPtr errorTickets[kRing];
        float se = -1.0f, roughSe = -1.0f, reflectSe = -1.0f;
        unsigned long long restarts = 0ull;
        unsigned unlit = 0u, farPixels = 0u, cuts = 0u;
        float eyes[2][5][4] = {};          ///< the last recorded frame's
        unsigned long long restartKey = 0ull;
        unsigned long long inputClose = 0ull;   ///< the scene's list of changes last read (PhotonComponent::regionCloseSerial)
        unsigned still = 0u;               ///< frames since an input moved (inputMoved)
        unsigned cap = 0u;                 ///< the mean's cap where it does not rest (kCapFrames, or the arm gather.historyFrames)
        bool rests = false;                ///< converged since the last change: the cap is kRestFrames
        unsigned meanFrames = 0u;          ///< the frames in the mean since the last cut, to its cap
        float meanVar = 1.0f;              ///< the mean's variance over one frame's
        float reach[4] = {};               ///< its rays' ends (PhotonView::reach)
        Rays last, lastReflect;
    };
    /// A scene's cards: this frame's visits and their samples, the job's own ring.
    struct Cards {
        uint32_t frame = 0u;
        Buffer params[kRing], counts[kRing], rowOfSlot[kRing];
        VkDescriptorSet sets[kRing] = {};
        Ogre::UavBufferPacked *view = nullptr, *visits = nullptr, *samples = nullptr, *errors = nullptr;
        Ogre::AsyncTicketPtr errorTickets[kRing];
        bool pending[kRing] = {};
        unsigned long long countOf[kRing] = {};   ///< the cache's frame a count is of
        unsigned age[kRing] = {};                 ///< the frames it has waited
        std::vector<CardCallCount> landed;
        float areas[kRing] = {};          ///< the visited cards' area, added up: what its reflectance is a share of
        unsigned visitsOf[kRing] = {};
        double reflectSum = 0.0, reflectArea = 0.0;   ///< ...over a round so far
        unsigned reflectVisits = 0u, cards = 0u;   ///< (the cards a round visits)
        CardCacheStatus::BounceCounts sum;
    };
    /// A scene's far cache: the atlas and the index every reader binds, the marks every ray job writes, the job's own ring.
    struct Far {
        uint32_t frame = 0u;
        unsigned long long changes = 0ull;   ///< FarTrace::changes, as last heard
        std::unique_ptr<far::Pool> pool;
        std::vector<uint32_t> cleared;   ///< the index's entries that hold nothing any more and still say they do
        far::Point head, markedAbout[kRing];
        Ogre::TextureGpu *atlas = nullptr, *index = nullptr;
        Ogre::UavBufferPacked *view = nullptr, *visits = nullptr, *samples = nullptr, *errors = nullptr, *marks = nullptr;
        Ogre::AsyncTicketPtr markTickets[kRing], errorTickets[kRing];
        Buffer params[kRing], counts[kRing], rowOfSlot[kRing];
        VkDescriptorSet sets[kRing] = {};
        bool pending[kRing] = {};
        FarStatus sum;
        detail::OgreScene *scene = nullptr;   ///< whose passes bind it (OgreScene::bindGiFar)
        /// PhotonView::farHead: no ray marks before the head is known.
        void marksInto(float to[4]) const {
            const double at[4] = { head.x, head.y, head.z, frame ? double(pool->levels()) : 0.0 };
            for (int k = 0; k < 4; ++k) to[k] = float(at[k]);
        }
    };
    /// A view's list of glass records: the job's own ring.
    struct Glass {
        NodeId sceneId = 0u;
        uint32_t frame = 0u;
        Buffer params[kRing], block[kRing], rowOfSlot[kRing];
        VkDescriptorSet sets[kRing] = {};
    };
    void drop(Glass &g);
    struct FarWrite { VkDescriptorBufferInfo marks{}; VkDescriptorImageInfo index{}, atlas{}; };
    bool bindFar(FarWrite &out, VkWriteDescriptorSet *w, VkDescriptorSet set, const Far &f);
    void farTransitions(Ogre::BarrierSolver &solver, Ogre::ResourceTransitionArray &trans, const Far &f);
    /// The scene's, made at its first use (null: no room for another scene's).
    Far *farOf(const detail::OgreScene *scene);
    void drop(Far &f);
    /// The rays' ends of the scene's farthest-reaching view, as it last recorded (null: none has).
    const float *farthestReach(const detail::OgreScene *scene) const;
    bool makeSet(VkDescriptorSet &set, std::string &err);
    void land(Cards &c, unsigned ring);
    void drop(Cards &c);
    bool ensure(View &v, const GatherInputs &in, unsigned stride, std::string &err);
    /// The view's own, made whole for `in`; null with `err` where that failed, null alone past kMaxViews.
    View *viewOf(const void *key, const GatherInputs &in, std::string &err);
    bool fit(Buffer &b, VkDeviceSize bytes, VkBufferUsageFlags usage, bool host, std::string &err);
    void drop(View &v);
    /// What the probes' density sizes: the probes, their light and its atlases.
    void dropGrid(View &v);
    static void unbind(const View &v);
    void dropReflect(View &v);
    /// Whether the frame's rays read a world that changed since the view's last frame: a restart key, or a listed change
    /// (a mover, an edit, a lamp, a card a scene change relit) - a list the view missed counts. Not the voxel store's own
    /// (Slab) nor a card arriving or leaving (Card). `key`, `close`: the scene's as they stand now. It moves nothing.
    static bool inputMoved(const View &v, const GatherInputs &in, unsigned long long key, unsigned long long close);

    GatherHost &mHost;
    std::map<const void *, View> mViews;
    std::map<NodeId, Cards> mCards;   ///< by the scene (OgreScene::historyId)
    std::map<NodeId, Far> mFar;       ///< ...and so
    std::map<std::pair<const void *, unsigned>, Glass> mGlass;   ///< by the view and its list
    bool mFailed = false, mShared = false;
    VkDescriptorSetLayout mLayout = VK_NULL_HANDLE;
    VkPipelineLayout mPipeLayout = VK_NULL_HANDLE;
    VkDescriptorPool mPool = VK_NULL_HANDLE;
    VkShaderModule mModule[5] = {};
    VkPipeline mPipeline[5] = {};   ///< by Job
};

}   // namespace engine
}   // namespace jahshaka
