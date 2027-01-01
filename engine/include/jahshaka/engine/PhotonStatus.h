// PHOTON'S DISPATCH COUNT — the test door of ENGINE-UPGRADE-2B stage 3 (ONE GI REGION: every Photon
// compute dispatch is made inside PhotonComponent's GI region; its Compute span is compute-legal).
// Counters only, process-wide (the dispatch sites are the voxel classes, which know no scene).
#ifndef JAHSHAKA_ENGINE_PHOTONSTATUS_H
#define JAHSHAKA_ENGINE_PHOTONSTATUS_H

#include <string>
#include <vector>

namespace jahshaka {
namespace engine {

/// A VIEW HAS CONVERGED (ViewFrames::converged): a statement for a shot and for a test; it stops no work. True when its frame was
/// complete; its gather and its reflection are at their caps since the last change of the scene or of the view; every resident card
/// and every far probe the rays read has had `visitsAsked` visits since the last change of the light, which leaves at most
/// 1 / 255 of a bounce old; and a smoothed SMAA has drawn its own count of frames since.
struct ConvergedStatus {
    bool converged = false;
    /// What is still owed: bit 0 the frame, 1 the gather, 2 the reflection, 3 the cards, 4 the far probes, 5 the SMAA.
    unsigned owed = 1u;
    unsigned still = 0u;             ///< the view's frames since the last change
    unsigned visitsLeast = 0u, visitsAsked = 0u;
    float    staleShare = 1.0f;      ///< the old light left in the bounce, at most
    float    reflectance = -1.0f;    ///< the light a bounce returns: the cards' mean diffuse, by area (-1: not read yet)
    unsigned bound = 0u;             ///< the frames from a change of the scene by which it is due (0: not known yet)
};

struct PhotonDispatchStatus {
    /// Photon compute dispatches made inside the GI region, ever.
    unsigned long long inRegion = 0;
    /// ...and outside every region (an event, a tool, a path the region does not cover): the bar is 0.
    unsigned long long outsideRegion = 0;
    /// The mip chains' dispatches (ENGINE-UPGRADE-ASYNC-3 stage 1: one a level, through the door), ever.
    unsigned long long mipDispatches = 0;
    /// The mip jobs ever pooled (one per format, volume size and level: a rebuild adds none).
    unsigned long long mipJobs = 0;
    /// Brackets the region check opened (setPhotonRegionBracketCheck), ever.
    unsigned long long regionBrackets = 0;
    /// THE COMPUTE REGION'S TWO COUNTS (ENGINE-UPGRADE-ASYNC-3 stage 1): the door's dispatches made
    /// while a Compute region was open, and the RENDER SYSTEM's own dispatches recorded in the same
    /// spans (the fork's VulkanRenderSystem count) - equal when nothing dispatches around the door.
    unsigned long long doorInCompute = 0;
    unsigned long long renderSystemInCompute = 0;
};
PhotonDispatchStatus photonDispatchStatus();

/// THE REGION'S BRACKET CHECK (ENGINE-UPGRADE-ASYNC-3 stage 1) — stage 1's acceptance instrument for
/// gi.region_compute_only, the row's door and not a shipped path (nothing in the product sets it): while on, the
/// outermost open of every GI region opens the fork's async compute bracket on its IN-ORDER arm (the
/// graphics queue still records; the queue's async arm is switched off while the check runs) and its
/// close ends it. The fork refuses every graphics-only command inside a bracket in either arm (an
/// Ogre exception naming it, logged), so a region that records one is seen. Off restores the arm.
void setPhotonRegionBracketCheck(bool on);

/// THE GI BINDING BY READER (ENGINE-UPGRADE-ASYNC-3 stage 2): a scene's GI (its voxel volumes, its
/// field) is bound only on the passes that sample it. Counts of the PBS/Atom pass preparations, ever,
/// for a pass whose scene HAS a GI binding: on a reader pass (bound) and on a pass marked as sampling
/// none (the G-buffer prepasses, the card capture, the overlays: not bound).
struct PhotonBindingStatus {
    unsigned long long readerPrepares = 0;
    unsigned long long nonReaderPrepares = 0;
};
PhotonBindingStatus photonBindingStatus();

/// THE OPAQUE PASSES' PHOTON BINDINGS (PHOTON-7 stage 7, 7-1; L4: the opaque passes read ONLY screen-space products,
/// all made before them; the world caches feed the traces only). One record per (pass, host) the listener prepared:
/// every Photon texture the pass binds, by the register name its pieces declare it at. The WORLD CACHES are listed per
/// register family with their count (`vctProbes x4` - the voxel cascades' ten light volumes a cascade; `ifdColour`,
/// `ifdDepth` - the irradiance field); the SCREEN PRODUCTS by their one name (photonScreenProducts()). A pass whose
/// scene has no Photon binding at all lists nothing. Process-wide, written on the render thread at each colour pass's
/// preparation (the newest preparation of a pass replaces its record), read under a lock.
struct PhotonPassBindingRecord {
    /// The compositor pass's profiling id ("Jahshaka opaque", "Jahshaka atom decode", "Jahshaka refractives",
    /// "Jahshaka hit decode", ...): the chain names every pass it builds.
    std::string pass;
    /// The Hlms host that prepared it: "HlmsPbs" or "HlmsAtom".
    std::string host;
    /// Root's frame number at that preparation.
    unsigned long long frame = 0;
    /// Every Photon texture bound, in binding order.
    std::vector<std::string> bound;
};
std::vector<PhotonPassBindingRecord> photonPassBindings();
/// Forget every record (a row reads the frames after it).
void resetPhotonPassBindings();
/// L4's allowed list: the five SCREEN products an opaque pass may read (the diffuse, the rough specular, the
/// reflection, the sun contact, the area lights' visibility), by the names photonPassBindings()
/// lists them under.
const std::vector<std::string> &photonScreenProducts();

class Scene;
/// THE IRRADIANCE FIELD'S VARIANCE STOP (ENGINE-UPGRADE-2B stage 4): the generation job's own
/// counts, read back from the GPU (lagging a few frames). Zero when the scene has no field.
struct PhotonFieldStatus {
    bool field = false;
    unsigned probes = 0;
    /// Probes integrations made, ever (the job's own count: a stopped or converged probe a
    /// refinement skips is not one).
    unsigned long long integrations = 0;
    /// Probes stopped by the variance stop, by the last reading, less those restarted after it (the per-slot ledger).
    unsigned probesStopped = 0;
    /// The stop's rule: the fewest samples (0: the stop is off) and the precision (the 95 % Student-t interval / mean).
    unsigned stopMinSamples = 0;
    float stopPrecision = 0.0f;
};
PhotonFieldStatus photonFieldStatus(const Scene &scene);

}  // namespace engine
}  // namespace jahshaka

#endif  // JAHSHAKA_ENGINE_PHOTONSTATUS_H
