/*
-----------------------------------------------------------------------------
This source file is part of OGRE-Next
    (Object-oriented Graphics Rendering Engine)
For the latest info, see http://www.ogre3d.org/

Copyright (c) 2000-present Torus Knot Software Ltd

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
-----------------------------------------------------------------------------
*/
#ifndef JAH_PHOTON_VOXEL_LIGHTING_H
#define JAH_PHOTON_VOXEL_LIGHTING_H

#include "OgreHlmsPbsPrerequisites.h"

#include "OgreId.h"
#include "OgreResourceTransition.h"
#include "OgreShaderParams.h"
#include "OgreTextureGpuListener.h"
#include "Vao/OgreAsyncTicket.h"

#include <algorithm>
#include <functional>
#include <vector>

#include "SceneLightList.h"
#include "photon/voxel/PhotonParamArray.h"

#include "OgreHeaderPrefix.h"

namespace Ogre
{
    class PhotonVoxelLighting;
    class UavBufferPacked;
    /// THE SIDES' TLAS GATHER'S JOB (PHOTON-7 stage 10, 10-2b; rayquery/rq_voxel_sides.comp): a cascade's pass - its
    /// list and indirect arguments (8 groups of 4^3 a listed brick), its bricks along x and y, the chain's scratch - and
    /// the rays (the count, the reach in metres, the start's lift: the cascade's level bound in metres).
    struct PhotonVoxelSideTrace
    {
        const PhotonVoxelLighting *lighting = nullptr;
        UavBufferPacked *list = nullptr;
        UavBufferPacked *args = nullptr;
        UavBufferPacked *scratch = nullptr;
        uint32 brickDims[3] = { 0u, 0u, 0u };
        uint32 rays = 16u;
        float reach = 0.0f;
        float lift = 0.0f;   ///< the cascade's level bound, metres (setCacheRays; the shader's knobs.z)
        /// VOXEL-R13 stage 1: the cascade's halves' own faces per axis (PhotonVoxelizerSourceBase.h) - each half's gather
        /// starts on its faces along their normal
        TextureGpu *halfSide[3] = { nullptr, nullptr, nullptr };
        TextureGpu *halfNrm[3] = { nullptr, nullptr, nullptr };
        /// GATHER-TRUTH-1 stage 1: the cascade's hidden halves' mark (PhotonVoxelizerSourceBase.h): the gather reads it
        TextureGpu *halfMark = nullptr;
        /// ...and THE JUDGE (the lead's ruling F1): the job in its mode that WRITES the mark - the one writer - over the
        /// bricks [judgeLo, judgeHi) (no list, no arguments, no scratch: PhotonVoxelLighting::judgeHalfMarks)
        bool judge = false;
        uint32 judgeLo[3] = { 0u, 0u, 0u };
        uint32 judgeHi[3] = { 0u, 0u, 0u };
        /// MATERIAL-SWAP-1 stage 5 (the lead's ruling (i)): a REGION rebuild's in-frame pass - the ring's last class,
        /// served only from what the judge's and the frame's own feedback's calls leave (RayQueryTier::gatherVoxelSides)
        bool region = false;
    };

    class PhotonVoxelizerSourceBase;
    class PhotonVoxelVisualizer;
    struct PhotonShaderVoxelLight;

    /** THE DELTA'S LIGHT (PHOTON-7 stage 2, AB S4/A7; PREFLIGHT_1_2 W1; stage 4): what the next update() does when it
        re-injects the direct term over a part of a volume whose light is kept - at a scroll's commit (after the store
        and the light were shifted in place), in the cascades inside a committed one, and where a lamp changed.
        `delta`: the direct term is re-injected AS A DELTA - total += D_new - D_old and back += Db_new - Db_old (the
        direct terms written whole as always) - so the bounces the shifted total holds are kept and a voxel whose
        direct did not change keeps every bit; a slab voxel's old terms are the shift's zeros. The voxels written
        are COUNTED (takeCommitCount): those outside [keepLo, keepHi) (the slab) and those inside (the changed
        direct set: the band).
        `injectBoxes`: the direct term is computed over these boxes of cells only (each aligned to the injection's
        4^3 groups; they may overlap - a delta is idempotent): the committed cascade's CHANGED-DIRECT SET lies
        within its own-cell march of the two faces a shift moved (the slab's side and the trailing face); a cascade
        inside it, within ITS march's reach of those faces; a lamp's, inside its old and new range spheres. None =
        the whole volume. No bounce runs in an update: the bricks whose direct term changed resume the feedback
        (PhotonBrickFeedback_cs.glsl).
        Null: a whole injection (a new placement, a first build). Cleared by the update it shapes. */
    struct PhotonCommitLight
    {
        bool delta = false;
        uint32 keepLo[3] = { 0u, 0u, 0u }, keepHi[3] = { 0u, 0u, 0u };
        /// two faces per moved axis, or an inner re-march's regions (PHOTON-7 stage 4's read R4); the dispatches mark each
        /// 4^3 group once (LightInjection's union: a group an earlier box covered is skipped)
        static constexpr uint32 kMaxInjectBoxes = 16u;
        uint32 numInjectBoxes = 0u;
        uint32 injectLo[kMaxInjectBoxes][3] = {}, injectHi[kMaxInjectBoxes][3] = {};
    };

    /** THE FEEDBACK'S ACTIVATIONS for one frame's pass (PHOTON-7 stage 4; PhotonVoxelLighting::feedbackActivate): every
        brick (`all`: a new placement, the sky or the sun changed), or the bricks [lo, hi) of up to kMaxBoxes boxes a
        listed region meets - beside the bricks whose direct term an injection changed this frame (the mask's own
        word, always). `freshBoxes`, bit b: box b is a MATERIAL SWAP's - its bricks' sensitivity measured the old
        material, so PRE marks them FRESH in their state (PhotonBrickFeedback_cs.glsl, the box's w word into FB_FRESH)
        and wakes them whatever it read, until their next pass measures it; sent under `all` too (its only boxes). */
    struct PhotonFeedbackActivation
    {
        bool all = false;
        static constexpr uint32 kMaxBoxes = 16u;
        uint32 numBoxes = 0u;
        uint32 lo[kMaxBoxes][3] = {}, hi[kMaxBoxes][3] = {};
        uint32 freshBoxes = 0u;
    };
    /// ONE LANDED READING OF THE FEEDBACK'S COUNTS (PhotonVoxelLighting::takeFeedbackReading): the frame it was taken in
    /// (the host's number), the bricks the frame's pass ran, those active after it, its stops and resumes, and the
    /// bricks whose pass count saturated (255: a door for a brick that never stops, never a stop condition).
    struct PhotonFeedbackReading
    {
        uint64 frame = 0u;
        uint32 ran = 0u, activeAfter = 0u, stops = 0u, resumes = 0u, saturated = 0u;
        /// ...and the active bricks the frame's budget CARRIED (active at the selection, not passed: PHOTON-7 stage 4's
        /// hitch fix, GiQualityFacts::lightWorkFrames).
        uint32 carried = 0u;
        /// ...and the bricks STOPPED ON THE OPERATOR'S BOUND after it: their r was never measured (PHOTON-7 stage 5's read
        /// A2; PhotonBrickFeedback_cs.glsl's word 2) - a door.
        uint32 onPrior = 0u;
        /// ...and the passes the frame's region rebuilds ran over their own bricks before their convergence stopped
        /// them (PHOTON-7 8A, A2: PhotonBrickFeedback_cs.glsl's REGION mode, args [3]).
        uint32 regionPasses = 0u;
        /// ...and the STOPPED bricks the frame's activation met and left stopped: they cannot move - no voxel re-emitted
        /// at their last pass (MATERIAL-SWAP-1 stage 1: PhotonBrickFeedback_cs.glsl's PRE, args [16]) - a door.
        uint32 refused = 0u;
        /// ...and THE BAND's r: the largest operator bound a' (a voxel's most re-emitted of what it gathers) the passes met
        /// since the cascade's last whole build (MATERIAL-SWAP-1 stage 4: LightVctBounceInject's args [17]).
        float bandPrior = 0.0f;
    };

    class PhotonVoxelLighting : public IdObject, public TextureGpuListener
    {
    public:

    protected:
        /// mLightVoxel[0] contains mip 0 (and its whole chain only under the specular SDF
        /// quality, which the empty-space skip reads) - ONE LIGHT STORE AT EVERY TIER
        /// (PHOTON-MARCH-1: the isotropic store Low kept is deleted; its colour per unit of
        /// opacity mixed every surface in a texel, a wall read 0.87 L beside a floor):
        ///  * mLightVoxel[1] contains mipmaps in -X and +X
        ///  * mLightVoxel[2] contains mipmaps in -Y and +Y
        ///  * mLightVoxel[3] contains mipmaps in -Z and +Z
        ///
        /// The negative axis is in
        ///     [0; mLightVoxel[1]->getWidth() / 2)
        /// and the positive axis is in
        ///     [mLightVoxel[1]->getWidth() / 2; mLightVoxel[1]->getWidth())
        ///
        /// We don't put all mips in the same texture (i.e. making mLightVoxel[2]) because we
        /// would need mLightVoxel[1] to be of resolution:
        ///     mLightVoxel[1].width  = mLightVoxel[0].width
        ///     mLightVoxel[1].height = mLightVoxel[0].height / 2
        ///     mLightVoxel[1].depth  = mLightVoxel[0].depth * 1.5
        ///
        /// Since most GPUs out there only support up to 2048 resolution in any axis,
        /// we wouldn't be able to support anisotropic mips for high resolution voxels.
        /// But more importantly, we would waste 1/4th of memory (actually 1/2 of memory
        /// because GPUs like GCN round memory consumption to the next power of 2).
        ///
        /// Jahshaka (PHOTON-VOXEL-3/-4): mLightVoxel[4..7] are the voxelizer's COVERAGE PER HALF-AXIS
        /// (coverageIndex(0 / 1): the faces looking +a / -a) and its SURFACE POSITION per
        /// half (positionIndex(0 / 1)), NOT owned here: every reader of the light volumes
        /// reads the opacity along its ray from the coverage and the origin plane from the
        /// position, so they ride the same list and every reader that binds
        /// getNumVoxelTextures() volumes per cascade binds them too.
        ///
        /// VOXEL-R13 stage 2: entry 0 is THE HALF STORE (mHalfLight: level 0's six half lights, jah_voxel_halves.glsl) and
        /// entry 8 (halfDirectIndex()) its DIRECT TERMS (mHalfDirect; the half store itself without a bounce) - list
        /// entries only, the half store's members own them (destroyTextures). The two sides, their direct copies and the
        /// voxeliser's normal a reader chose a side by are deleted.
        TextureGpu             *mLightVoxel[9];
        HlmsSamplerblock const *mSamplerblockTrilinear;

        PhotonVoxelizerSourceBase *mVoxelizer;
        bool                    mVoxelizerTexturesChanged;
        bool                    mVoxelizerListenersRemoved;

        HlmsComputeJob    *mLightInjectionJob;
        ConstBufferPacked *mLightsConstBuffer;

        /// Anisotropic mipmap generation consists of 2 main steps:
        ///
        /// Step 1 takes mLightVoxel[0] and computes
        /// mLightVoxel[1].mip[0], mLightVoxel[2].mip[0] & mLightVoxel[3].mip[0]
        ///
        /// Step 2 takes mLightVoxel[i].mip[n] and computes mLightVoxel[i].mip[n+1]
        /// where i is in range [1; 3] and n is the number of mipmaps in those textures.
        /// Jahshaka (PHOTON-VOXEL-5): step 0 is the BOUNCE'S part of the directional level 0 -
        /// the injection composites the direct part itself (into mLightDirectDir when a bounce
        /// follows); after every bounce this job adds the bounce's part per half-axis to it.
        /// Created with the bounce textures.
        /// POOLED, NOT OWNED (BUGS-6 stage 3): one job per (aniso volume size, format, step,
        /// level), shared by every lighting of that size - every cascade, every rebuild - its
        /// textures bound per dispatch; see pooledMipStep in the .cpp. Released by
        /// releaseMipStepPool before the compute Hlms dies.
        HlmsComputeJob             *mAnisoGeneratorStep0;
        FastArray<HlmsComputeJob *> mAnisoGeneratorStep1;

        HlmsComputeJob *mLightVctBounceInject;
        /// The bounce pass's TARGET (PHOTON-7 stage 2): a pass writes the new total here and the region it covered is
        /// copied back into mLightVoxel[0] - the textures' identities never change (the old ping-pong swapped them and
        /// every reader had to be rebound).
        TextureGpu     *mLightBounce;
        /// THE SIDES' TLAS GATHER (PHOTON-7 stage 10, 10-2b): the chain's scratch (on its innermost cascade: 512 voxels x 6
        /// halves x two packHalf2x16 words a listed brick, VOXEL-R13) and the ray tier's trace.
        UavBufferPacked *mSideGather = nullptr;
        uint32           mSideGatherBricks = 0u;
        std::function<int( const PhotonVoxelSideTrace & )> mSideTracer;
        /// the chain's innermost cascade, as the frame's selection named it (feedbackSelect): its scratch is the one bound
        PhotonVoxelLighting *mFeedbackChain = nullptr;
        /// set while feedbackRegionPasses runs its passes: their side gathers are the ring's last class (MATERIAL-SWAP-1 S5)
        bool mRegionPasses = false;

        /// THE FEEDBACK (PHOTON-7 stage 4; PhotonBrickFeedback_cs.glsl): the bricks' solver state (kFbWords a brick, two
        /// buffers - a scroll commit's SHIFT reads one and writes the other), the frame's list of ACTIVE bricks, the
        /// indirect arguments and counts (kFbArgWords), their read-backs (a ring, never waited on), the two jobs (shared by
        /// name, their bindings asserted per dispatch) and the frame the mask and the arguments were last cleared in.
        HlmsComputeJob   *mFeedbackJob = nullptr;
        HlmsComputeJob   *mFeedbackCopyJob = nullptr;
        UavBufferPacked  *mBrickState[2] = { nullptr, nullptr };
        uint32            mBrickStateCur = 0u;
        UavBufferPacked  *mBrickList = nullptr;
        UavBufferPacked  *mBrickArgs = nullptr;
        /// THE CHAIN'S WORDS (PhotonBrickFeedback_cs.glsl U8: the pool's brick-passes left at its cut bin, the chain's
        /// 64-bin histogram of the bricks no floor takes): the INNERMOST cascade's is the chain's, every cascade's HIST and
        /// SELECT bind it; each volume keeps one so the slot is always bound to a buffer of its own outside a selection.
        UavBufferPacked  *mFbChain = nullptr;
        static constexpr uint32 kFbChainWords = 65u;
        /// The feedback's state words a brick (PhotonBrickFeedback_cs.glsl's FB_W: [0] .. [9]; every reader strides by it).
        static constexpr uint32 kFbWords = 10u;
        /// The arguments' and counts' words (PhotonBrickFeedback_cs.glsl's THE ARGUMENTS: [0] .. [16], CLEAR's loop; [17] the
        /// band's a' - LightVctBounceInject's, cleared by resetBrickState alone).
        static constexpr uint32 kFbArgWords = 18u;
        struct FeedbackTicket
        {
            AsyncTicketPtr ticket;
            /// the host's frame it was issued in: the reading is TAKEN a fixed count of host frames later
            uint64 frame = 0u;
        };
        /// (the readings in flight: the take's lag - the dynamic buffer multiplier + 1 - and one spare)
        static constexpr uint32 kFeedbackReadingSlots = 8u;
        FeedbackTicket    mFeedbackReadings[kFeedbackReadingSlots];
        uint32            mFeedbackNextIssue = 0u, mFeedbackNextTake = 0u;
        uint64            mBrickClearFrame = ~0ull;
        bool              mCarriedRouteDoor = false;
        bool              mJacobiDoor = false;
        float             mOrbitStepsDoor = 0.0f;
        /// THE HOST'S FRAME (setLightFrame): the frame the CLEAR and the readings' lag are counted in.
        uint64            mLightFrame = 0u;
        bool              mFeedbackOn = true;
        /// THE CACHE RAYS (PHOTON-7 stage 10, 10-1; setCacheRays): the last world shell, metres, the rays a side and the
        /// cascade's level bound, metres.
        float             mCacheRayShell = 0.0f;
        float             mCacheRayLevelBound = 0.0f;
        uint32            mCacheRays = 16u;
        /// One dispatch of the feedback job in `mode` (PhotonBrickFeedback_cs.glsl), one thread per brick unless the
        /// mode says otherwise; `source` and `activation` for ACCUM and PRE, `shift` for SHIFT.
        void dispatchFeedback( uint32 mode, const PhotonVoxelLighting *source = nullptr,
                               const PhotonFeedbackActivation *activation = nullptr, const int32 *shift = nullptr,
                               const uint32 *select = nullptr, UavBufferPacked *chain = nullptr );
        /// The frame's brick mask and arguments, cleared once a frame before the first light work that writes them.
        void beginLightFrame();

        /// JAHSHAKA fork ae2ed529f+155a56bf8 (was 0076): THE DIRECT TERM, KEPT.
        ///
        /// The bounce is a fixed-point iteration over the radiance in the volume,
        /// L = D + rho * G( L ), and it needs D -- the light INJECTED from the
        /// scene's lamps, before any bounce -- at every pass. Upstream's bounce job
        /// re-read the running TOTAL and added to it (L_n = L_n-1 + rho * G( L_n-1 )),
        /// which is a binomial series in (1 + rho*G) and never contracts: the first
        /// bounce's energy is counted again at every later pass. Every pass rebuilds
        /// the total from D (written into mLightBounce, copied back into
        /// mLightVoxel[0]), so D cannot be recovered from the total after the
        /// first pass.
        ///
        /// That is mHalfDirect below (VOXEL-R13: the half store's direct terms) and,
        /// per axis, the directional level 0's direct part (mLightDirectDir: half
        /// resolution, both signs packed along x like mLightVoxel[1..3]): mip 0 only
        /// (the bounce reads them with a Load3D at its own voxel, never filtered),
        /// written by the light-injection job's second UAV in the
        /// same dispatch that writes the total -- so keeping it costs one image
        /// store per voxel and no copy, no readback and no CPU path. It lives
        /// exactly as long as mLightBounce does (see setAllowMultipleBounces): a
        /// volume that cannot bounce has no use for it.
        TextureGpu *mLightDirectDir[3];
        /// VOXEL-R13: THE HALF STORE - level 0's six HALF LIGHTS (jah_voxel_halves.glsl): ONE volume six times the voxels
        /// wide - axis a's -a half's light in [2a W, (2a + 1) W), its +a half's in [(2a + 1) W, (2a + 2) W) - RGBA16F
        /// (radiance x k, k) with k the half's capped coverage, each half lit and gathered from its own faces; one volume so
        /// every reader binds it in one slot a cascade (the light list's entry 0). The directional chain's level 0 is
        /// composited from it (AnisotropicMipVctStep0). mHalfDirect: its direct terms, the same layout (born with the
        /// bounce: the fixed point per half, a delta's old term, a hit's bounce share). 48 B a voxel each.
        TextureGpu *mHalfLight = nullptr;
        TextureGpu *mHalfDirect = nullptr;
        ShaderParams::Param *mInjectHigherMipHalfWidth;
        /// Jahshaka (PHOTON-7 stage 1): the injection's chain - this cascade's entry and, per entry, its box
        /// corner relative to this one's with its cell and its resolution with its shell's end (setChainIndex).
        ShaderParams::Param *mInjectChainSelf = nullptr;
        ShaderParams::Param *mInjectChainOrigin = nullptr;
        ShaderParams::Param *mInjectChainRes = nullptr;
        /// THE COMMIT'S LIGHT (setCommitLight) while one is set, its counter and its read-back.
        struct CommitLightState
        {
            bool on = false;
            PhotonCommitLight light;
        } mCommit;
        UavBufferPacked *mCommitCountBuf = nullptr;    ///< four words, cumulative (created zeroed)
        AsyncTicketPtr   mCommitTicket;                ///< the read-back in flight
        bool             mCommitDownloadOwed = false;  ///< a delta injection ran while a read-back was in flight
        uint32           mCommitSeen[4] = { 0u, 0u, 0u, 0u };   ///< the counter's words at the last landed reading
        /// THE BRICK MASK (PHOTON-7 stage 3; GiBrickMask): two words per 8^3 brick of this cascade's cells - [0] the most
        /// a voxel's direct term changed in the frame's injections, [1] the most the frame's feedback pass moved the
        /// total (PHOTON-7 stage 4: the per-brick change) - each the float bits of a relative change
        /// (LightInjection_cs.glsl's jahBrickChange), cleared once a frame (beginLightFrame) and read back without a wait
        /// through a ring of tickets (a frame whose reading finds every slot in flight is counted, not read).
        UavBufferPacked *mBrickBuffer = nullptr;
        uint32 mBrickDims[3] = { 0u, 0u, 0u };
        std::vector<uint32> mBrickZeros;
        static constexpr uint32 kBrickReadingSlots = 4u;
        struct BrickReading
        {
            AsyncTicketPtr ticket;
            Vector3 origin = Vector3::ZERO;
            uint64 frame = 0u;   ///< the light frame whose mask it holds (NONDET-1's detector)
        };
        BrickReading mBrickReadings[kBrickReadingSlots];
        uint32 mBrickNextIssue = 0u, mBrickNextTake = 0u;
        uint64 mBrickUpdates = 0u, mBrickReadingsSkipped = 0u;
        ShaderParams::Param *mInjectBrickDims = nullptr;
        ShaderParams::Param *mBounceBrickMark = nullptr;
        ShaderParams::Param *mBounceOrbitSteps = nullptr;
        void ensureBrickMask();
        void requestBrickReading();
        ShaderParams::Param *mInjectKeepLo = nullptr;
        ShaderParams::Param *mInjectKeepHi = nullptr;
        ShaderParams::Param *mInjectOrigin = nullptr;
        ShaderParams::Param *mInjectPrior = nullptr;
        ShaderParams::Param *mInjectBoxLo = nullptr;
        ShaderParams::Param *mInjectBoxHi = nullptr;
        /// This cascade's place in the scene's chain (0 = the innermost; the cascades outside it are
        /// mExtraCascades): the injection binds the whole chain and marches from this entry outward.
        uint32 mChainIndex = 0u;
        /// THE CHAIN'S CELLS, innermost first (setChainIndex): what the shells' ends sum - the WORLD's chain's, the
        /// cascades inside this one included (this lighting holds only those outside it).
        std::vector<float> mChainCells;
        /// The shell ends the last update() marched (getLastShellEnds).
        std::vector<float> mLastShellEnds;

        /// The scene's chain is this one cascade (the constructor's; the SDF skip's condition).
        bool  mChainOfOne;

        /// THE ONE ENVIRONMENT, FOR THE BOUNCE (Jahshaka, PHOTON-ENV-1): what a bounce
        /// cone that escapes the voxels sees - the host's disc-free sky cube (or null:
        /// no sky) read at the cone's aperture, times the environment light's gain, or
        /// with no cube the environment's nine-band SH in the cone's direction. It
        /// REPLACES the two-colour hemisphere pair this class used to hand the pixel
        /// shader (upstream's setAmbient): every escape in the renderer now reads one
        /// environment (jah_environment.glsl), and the pixel shader binds its own copy
        /// of it per pass. Set by the host before update(); read only by the bounce job.
        TextureGpu *mEnvCube;
        float       mEnvSh[27];  ///< world basis {1,y,z,x,xy,yz,3z^2-1,zx,x^2-y^2}, radiance units

        /// When we do multiple bounces, cascades can be used to improve accuracy
        FastArray<PhotonVoxelLighting *> mExtraCascades;

        ShaderParams::Param *mNumLights;
        /// Jahshaka (PHOTON-7 stage 1): the injection's per-voxel light count (the first of the order that reach it).
        ShaderParams::Param *mLightsPerVoxel = nullptr;
        ShaderParams::Param *mAreaStrata = nullptr;   ///< the measuring arm gi.voxelAreaStrata (setAreaStrata)
        uint32 mAreaStrataValue = 0u;
        /// THE LAST INJECTION'S LIGHTS (P1C-LIGHT-LIST): the selection from the scene's
        /// one light list, and its counts — the lights whose range reaches this
        /// cascade's box, how many took a slot, how many the budget could not hold.
        jahshaka::engine::SceneLightList::Selection mSelection;
        uint32 mLastLightsInRange = 0u;
        uint32 mLastLightsInjected = 0u;
        uint32 mLastLightsOverBudget = 0u;
        /// THE BOX OVER ITS LIGHT SLOTS (PHOTON-7 stage 1's read F4), over this lighting's life: the most lights in
        /// range of its box at any injection, and the injections whose box held more than kLightSlots - where a coarse
        /// voxel (its budget the slots: lightBudgetFor) takes the box's first 128 rather than its own first K (L1 broken
        /// there).
        uint32 mLightsInRangeMax = 0u;
        uint64 mInjectionsOverSlots = 0u;
        uint32 mLightBudget = 16u;   ///< this cascade's budget (lightBudgetFor), set by update()
        bool   mOverBudgetLogged = false;
        ShaderParams::Param *mVoxelCellSize;
        ShaderParams::Param *mInvVoxelResolution;
        ShaderParams        *mShaderParams;

        typedef vector<ShaderParams::Param>::type ParamVec;
        ParamVec                                  mLocalBounceShaderParams;
        ShaderParams::Param                      *mBounceVoxelCellSize;
        ShaderParams::Param                      *mBounceInvVoxelResolution;
        ShaderParams::Param                      *mBounceIterationDampening;
        ShaderParams::Param                      *mBounceInvResMaxLod;
        ShaderParams::Param *mBounceFromPreviousProbeToNext;  ///< Used when cascades > 1
        ShaderParams::Param *mBounceEnvMips;      ///< Jahshaka (PHOTON-ENV-1): w the cube's mips (xyz the pad)
        ShaderParams::Param *mBounceEnvSh;        ///< Jahshaka (PHOTON-ENV-1): nine float4 (radiance)
        /// THE BOUNCE'S LONG ARRAYS' VALUES (NONDET-1 D2, PhotonParamArray): the local parameters point here.
        PhotonParamArray<float, 4u * 8u> mBounceInvResMaxLodBlock;
        PhotonParamArray<float, 36u>     mBounceEnvShBlock;
        PhotonParamArray<float, 7u * 2u * 4u> mBounceFromPreviousProbeToNextBlock;   ///< (cascades - 1) x 2 float4, at 8
        ShaderParams        *mBounceShaderParams;

        ResourceTransitionArray mResourceTransitions;

    public:
        /** When roughness is close to 0.02, specular cone tracing becomes path tracing.
            This is very slow. However we can greatly speed it up by skipping gaps of empty
            voxels.

            We use the alpha (opacity) component of the higher mips to approximate
            the SDF (Signed Distance Field) and thus know how much to skip. This is
            theoretically wrong, but not very wrong because the mips are very close to
            its true SDF representation thus in it works practice.

            Some of these formulas have been empirically tuned to match a good
            performance/quality ratio

            Once the roughness is higher, this formula starts hurting quality (produces
            noticeable artifacts) and thus we disable it.

            This formula has tweakable parameters to leverage performance vs quality

            Recommended range is [0; 1] where 1 is high quality and 0 is high performance
            (artifacts may appear).

            However you can go outside that range.
        @remarks
            When resolution is <= 32; we completely disable this hack as it only hurts
            performance (fetching the opacity is more expensive than skipping pixels)

            PUBLIC VARIABLE. This variable can be altered directly.
            Changes are reflected immediately.
        */
        float mSpecularSdfQuality;

    protected:
        PhotonVoxelVisualizer *mDebugVoxelVisualizer;

        ShaderParams::Param *addLocalBounceShaderParam( const char *name );


        void addLight( PhotonShaderVoxelLight *RESTRICT_ALIAS vctLight, Light *light, const Vector3 &voxelOrigin );

        void createTextures();
        void destroyTextures();
        void checkTextures();
        /// Re-derives the bounce injection job's texture UNIT COUNT and writes every
        /// slot it reads from the CURRENT textures. `bSetSamplerRefs` false skips the
        /// OpenGL-only samplerblock reference-counting, which makes the call safe to
        /// repeat per dispatch (the textures move under it; the samplers do not).
        void setupBounceTextures( bool bSetSamplerRefs = true );
        void setupGlslTextureUnits();

        /// The directional levels from level 0 (step 0 with a bounce, then step 1 per level) - over the cells
        /// [regionLo, regionHi) of level 0 and what covers them at every coarser level (PHOTON-7 stage 2), or whole;
        /// or (`brickList`, PHOTON-7 stage 4) over the feedback's listed bricks, an indirect dispatch per level.
        void generateAnisotropicMips( const uint32 *regionLo = nullptr, const uint32 *regionHi = nullptr,
                                      bool brickList = false );

        /// THE FEEDBACK'S BOUNCE PASS (PHOTON-7 stage 4): new = direct + rho * ( G( total ) + the sky in the cones'
        /// escape ) over the frame's ACTIVE bricks only (an indirect dispatch, 8 groups of 4^3 a brick), from the
        /// CURRENT total, written into mLightBounce and copied back over the same bricks (in place would race: the
        /// hashes would stop being reproducible), the directional levels regenerated over them. JAHSHAKA fork
        /// ae2ed529f+155a56bf8 (was 0076): every pass is the same operator - no pass index, no dampening.
        /// FALSE when the sides' TLAS gather did not trace this pass (it WAITED): A WAITING SIDE KEEPS ITS LAST VALUE
        /// (NO-RAY-CUT-1 stage 3) - nothing is dispatched (no inject, no copy-back, no mips), the store is untouched.
        bool runFeedbackPass();
        /// The injection job's UAV slots, its slot count and its two properties, as update() dispatches it - the
        /// delta's (a scroll's commit: four slots read-write, the counter last) or a whole injection's.
        void bindInjectionUavs( bool delta );

    public:
        /// `chainOfOne`: the scene's cascade chain is this one cascade (the specular SDF skip's
        /// condition: shouldEnableSpecularSdfQuality).
        PhotonVoxelLighting( IdType id, PhotonVoxelizerSourceBase *voxelizer, bool chainOfOne );
        ~PhotonVoxelLighting() override;

        /// Used by a host's cascade chain (upstream's VctCascadedVoxelizer is not in
        /// this fork). By having extra cascade info, we can calculate multiple bounces
        /// with extra info
        ///
        /// This function calls mExtraCascades.reserve
        void reserveExtraCascades( size_t numExtraCascades );

        /// Used by a host's cascade chain (upstream's VctCascadedVoxelizer is not in
        /// this fork). By having extra cascade info, we can calculate multiple bounces
        /// with extra info
        void addCascade( PhotonVoxelLighting *cascade );

        /** The bounce volumes: the feedback pass's target and the direct terms a delta injection replaces (PHOTON-7
            stages 2 and 4) - created here, the size of the light volume each. Every cascade of a chain holds them.
        @param bAllowMultipleBounces
            True to allow multiple bounces, and consume more memory.
            False to no longer allow multiple bounces, and release memory.
        */
        void setAllowMultipleBounces( bool bAllowMultipleBounces );
        bool getAllowMultipleBounces() const;

        /// Jahshaka (BOUNCES-ZERO-1; PHOTON-7 stage 4): whether this volume's bounces run (the feedback). Off is the
        /// document's bounces off - THE DIRECT STORE ALONE: the lamps' direct light and nothing a surface re-emits of
        /// the sky or of another surface (no pass ever runs, and update() reads the brick mask back itself).
        void setFeedbackOn( bool on ) { mFeedbackOn = on; }
        /// THE CACHE RAYS (PHOTON-7 stage 10, 10-1): the side job gathers each half by `rays` TLAS rays
        /// (rq_voxel_sides.comp), read to the world shell `lastShellMetres` (the outermost cascade's guaranteed radius:
        /// PhotonComponent::rayLastShellMetres); `levelBoundMetres` THIS cascade's voxelised level against the traced
        /// level 0 (CascadeLevelBound.h), the host's term of each half's lift - the shader adds the half's own position
        /// quantum and its distance behind its own surface (GATHER-TRUTH-1 stage 6).
        void setCacheRays( float lastShellMetres, uint32 rays, float levelBoundMetres )
        {
            mCacheRayShell = lastShellMetres;
            mCacheRays = rays;
            mCacheRayLevelBound = levelBoundMetres;
        }
        bool getFeedbackOn() const { return mFeedbackOn; }
        /// THE SIDES' GATHER BY TLAS RAYS (PHOTON-7 stage 10, 10-2b): the ray tier's trace of a pass's listed bricks
        /// (PhotonVoxelSideTrace) before its bounce, which then reads the scratch in place of its voxel rays. The answer:
        /// 1 traced; 0 (no cascade of the hit set's chain) or 2 (the structure is not there this pass, counted by the
        /// tracer) not traced: the pass keeps its last value (a waiting side, NO-RAY-CUT-1 stage 3).
        void setSideTracer( std::function<int( const PhotonVoxelSideTrace & )> tracer ) { mSideTracer = std::move( tracer ); }
        /// THE HIDDEN HALVES' JUDGE (GATHER-TRUTH-1 stage 1, the lead's ruling F1): the side tracer in its judge mode over
        /// the bricks holding the cells [cellLo, cellHi) - every voxel there still UNJUDGED (its geometry written since its
        /// last judge: PhotonVoxelizerSourceBase.h kHalfMarkUnjudged) gets its mark; a judged one is left. The tracer's
        /// answer (1 judged; 0 or 2 not: the caller keeps the cells owed - PhotonComponent::injectCascade).
        int judgeHalfMarks( const uint32 cellLo[3], const uint32 cellHi[3] );
        /// the chain's side-gather scratch for at least `bricks` listed bricks (the frame's brick-pass count; grown once a
        /// frame BEFORE the selections, on the innermost cascade)
        void ensureSideGather( uint32 bricks );
        UavBufferPacked *sideGather() const
        {
            return mFeedbackChain && mFeedbackChain->mSideGather ? mFeedbackChain->mSideGather : mSideGather;
        }

        /// THE LIGHT SLOTS (P1C-LIGHT-LIST): the const buffer and LightInjection_piece_cs's
        /// array (vct_light_budget) hold kLightSlots lights in every cascade.
        /// Destroys the pooled anisotropic mip-step jobs (BUGS-6 stage 3) - the engine's teardown.
        static void releaseMipStepPool();
        /// Frees the shared jobs' parameter blocks (NONDET-1 D2, PhotonParamArray) - the engine's teardown, before Root.
        static void releaseParamBlocks();
        /// Mip-step jobs ever cloned, process-wide (a pooled one is cloned once per kind).
        static unsigned long long numMipStepJobs();

        static constexpr uint32 kLightSlots = 128u;
        /// THE PER-CASCADE LIGHT BUDGET, by measurement (spikes/p1c-light-list): a lamp costs
        /// the injection its march over the voxels inside its range, ~0.06 ms per million
        /// voxels at High (RTX 4080 SUPER, Debug). The budget bounds a cascade's worst case — every
        /// lamp reaching every voxel — at what 16 lamps cost a 128^3 cascade (~2 ms): 16 x 128^3
        /// voxel-lamps, so 16 at 128^3 and 128 (the slots) at 64^3; never under the old 16.
        static constexpr uint64 kLightBudgetVoxelLamps = 16ull * 128ull * 128ull * 128ull;
        static uint32 lightBudgetFor( uint32 voxels )
        {
            const uint64 b = voxels ? kLightBudgetVoxelLamps / voxels : kLightSlots;
            return static_cast<uint32>( std::min<uint64>( kLightSlots, std::max<uint64>( 16u, b ) ) );
        }
        /// The last update()'s light reading: lights whose range reaches this cascade,
        /// lights injected, lights over the budget (inRange - injected), the budget.
        uint32 getLastLightsInRange() const { return mLastLightsInRange; }
        uint32 getLastLightsInjected() const { return mLastLightsInjected; }
        uint32 getLastLightsOverBudget() const { return mLastLightsOverBudget; }
        uint32 getLightsInRangeMax() const { return mLightsInRangeMax; }
        uint64 getInjectionsOverSlots() const { return mInjectionsOverSlots; }
        uint32 getLightCapacity() const { return mLightBudget; }
        /// PHOTON-7 stage 5's 5-3 fix, a MEASURING ARM (gi.voxelAreaStrata): an area light's visibility at a voxel's
        /// half-face over n x n stratified marches, the ratio of their form-factor weights (0: one march to its centre,
        /// shipped). Read at the next injection.
        void setAreaStrata( uint32 n ) { mAreaStrataValue = n; }

        /** THE DIRECT TERM'S INJECTION (PHOTON-7 stage 4: never a bounce - the feedback converges those): whole
            (total := D, a new placement) or, under setCommitLight, a DELTA over its boxes (total += D_new - D_old),
            then the directional levels and the mip chains.
        @remarks
            Jahshaka (PHOTON-VOXEL-5): the injection's shadow march is exact - a 3D-DDA over
            the level-0 voxels from each half's face - so upstream's thinWallCounter and
            rayMarchStepScale (a stepped march's wall counter and step length) are gone.
        */
        void update( SceneManager *sceneManager, uint32 lightMask = 0xffffffff );

        /** THE FEEDBACK, ONE FRAME (PHOTON-7 stage 4; PhotonBrickFeedback_cs.glsl). The host calls, per frame, for every
            cascade that owes it: feedbackActivate (the activations, then the cascade's bins past its floor into the
            chain's histogram - `chain` the innermost cascade, whose buffer holds the chain's words; `first` on the
            frame's first call; `pool` the chain's pool, brick-passes; `floor` the passes this cascade takes whatever the
            pool holds: FeedbackBudgetLaw.h), then, after EVERY cascade's activation, feedbackSelect (the frame's list of
            active bricks: its floor's highest bins and the pool's, PhotonBrickFeedback_cs.glsl's THE BUDGET), then
            feedbackRun (the bounce pass over the listed bricks, the copy-back, the directional levels), then - after
            every cascade's pass - feedbackAccumulate once with this cascade as the source and once per other cascade
            that ran a pass this frame (what their moves could move this cascade's bricks by), then feedbackEnd (the stop
            and resume rules, the read-backs). The host has set the environment the pass's escapes read
            (setEnvironment). */
        void feedbackActivate( const PhotonFeedbackActivation &activation, PhotonVoxelLighting *chain, bool first,
                               uint32 pool, uint32 floor );
        void feedbackSelect( PhotonVoxelLighting *chain, bool first, uint32 pool, uint32 floor );
        /// false: the pass WAITED (runFeedbackPass) - the caller treats the cascade as not run this frame (no accumulation
        /// from it, no POST: its bricks neither stop nor advance their series on a move the pass never made)
        bool feedbackRun();
        /** A REGION REBUILD'S OWN PASSES (PHOTON-7 stage 8A, A2): `passes` bounce passes over every brick inside `boxes`
            (their bricks, active or not), in the frame the region was re-voxelised and injected - a moving object's
            bounce belongs to the frame of its geometry - the last one's moves folded into the frame's injection words so
            the stopped bricks' and the cards' accumulations see them (PhotonBrickFeedback_cs.glsl's REGION mode). No
            chain word, no stop rule: the frame's own feedback runs after it as ever. `chain` the innermost
            cascade (at the ray tier its sides' gather holds the rows: the host grows it to the region's bricks first). */
        void feedbackRegionPasses( const PhotonFeedbackActivation &boxes, uint32 passes, PhotonVoxelLighting *chain );
        void feedbackAccumulate( const PhotonVoxelLighting *source );
        void feedbackEnd( uint64 frame );
        /** A SCROLL COMMIT'S STATE (PHOTON-7 stage 4): the store moved so that the new cell n holds the old cell n +
            shift; every brick's state takes the old bricks its cells came from (merged conservatively), and a brick the
            shift brought in starts fresh and active. Called after the store's shift, before the commit's injection. */
        void shiftBrickState( const int32 shift[3] );
        /// A NEW PLACEMENT'S STATE (a whole build): every brick fresh (the host activates them all at its next pass).
        void resetBrickState();
        /// The oldest reading of the feedback's counts, taken once its frame is past the frame fences (a fixed lag of
        /// the dynamic buffer multiplier + 1 frames: the host decides on it, so it never depends on the GPU's pace);
        /// false while none is that old.
        bool takeFeedbackReading( PhotonFeedbackReading &out, uint64 frame );
        /// THE HOST'S FRAME (PHOTON-7 stage 4's read R2): the engine frame this volume's light work is in - set by the host
        /// before an injection and before the feedback; the once-a-frame CLEAR and the readings' lag count it.
        void setLightFrame( uint64 frame ) { mLightFrame = frame; }
        /// THE BRICK MASK AS THE FRAME's LIGHT WORK LEFT IT (PHOTON-7 stage 8B, B1: the gather's resume reads it on the
        /// device, in the frame): the buffer (two words a brick, ensureBrickMask's), its bricks per axis, and the host
        /// frame of its last clear - its content is that frame's changes (null before the first light work).
        UavBufferPacked *getBrickMaskBuffer() const { return mBrickBuffer; }
        const uint32 *getBrickMaskDims() const { return mBrickDims; }
        uint64 getBrickMaskFrame() const { return mBrickClearFrame; }
        /// THE TEST DOOR gi.feedbackCarriedRoute (PHOTON-7 stage 5's read A2 (i)): while set, the selection never passes a
        /// brick its injection moved this frame and the accumulation reads the selection's carried section alone.
        void setCarriedRouteDoor( bool on ) { mCarriedRouteDoor = on; }
        /// THE MEASURING DOOR gi.bounceJacobi on this cascade (GATHER-TRUTH-1 stage 0): while set, the bounce writes every
        /// half's target as the store rounds it - the write hold lifted (LightVctBounceInject_piece_cs.any) - so the
        /// door's passes iterate the operator itself.
        void setJacobiDoor( bool on ) { mJacobiDoor = on; }
        /// THE TEST DOOR gi.orbitSteps (REDS-C2 (5)): N > 0 forces the bounce's rounding orbit to N store steps in every
        /// brick (LightVctBounceInject_piece_cs.any jahOrbitSteps); 0 = the brick's measured contraction.
        void setOrbitStepsDoor( float steps ) { mOrbitStepsDoor = steps; }
        /// THE FEEDBACK'S BRICK STATE as it stands (kFbWords a brick, PhotonBrickFeedback_cs.glsl) and its bricks per axis -
        /// the cards' indirect accumulation reads it (PHOTON-7 stage 5); null before the volume's first light work.
        UavBufferPacked *feedbackBrickState( unsigned dims[3] ) const
        {
            for( int a = 0; a < 3; ++a )
                dims[a] = mBrickDims[a];
            return mBrickState[mBrickStateCur];
        }

        /// THE COMMIT'S LIGHT for the next update() (PhotonCommitLight); null a whole injection.
        void setCommitLight( const PhotonCommitLight *commit );
        /** THE DIRECTIONAL LEVELS, WHOLE, FROM THE LEVEL-0 LIGHT AS IT STANDS (PHOTON-7 stage 2's read D1; the test door
            gi.regenerateDirectional): step 0 (with a bounce) and step 1 over the whole volume - nothing else written. */
        void regenerateDirectional() { generateAnisotropicMips(); }
        /** THE BRICK MASK'S OLDEST LANDED READING (PHOTON-7 stage 3), taken: `words` two per brick (x fastest over `dims`),
            `origin` the box corner the update ran at. False while none has landed. */
        bool takeBrickReading( std::vector<uint32> &words, Vector3 &origin, uint32 dims[3], uint64 *frame = nullptr );
        uint32 getNumBricks() const { return mBrickDims[0] * mBrickDims[1] * mBrickDims[2]; }
        /// Frames that wrote a mask, and those whose reading was skipped (every slot in flight).
        uint64 getBrickUpdates() const { return mBrickUpdates; }
        uint64 getBrickReadingsSkipped() const { return mBrickReadingsSkipped; }
        /// Is the delta injection's shader built (never compiled in the frame: a permutation not built is handed to the
        /// background compiler and the answer is false until it is)? Asked when a scroll is planned and at its commit.
        bool commitLightReady();
        /// THE DELTA INJECTIONS' COUNTS since the last reading that landed (never a wait; the counter on the device is
        /// cumulative, so no injection's count is lost to a read-back in flight): voxels lit outside the kept box (the
        /// slab), inside it (the changed direct set), the injections and (PHOTON-7 stage 4) the voxels MARCHED - every
        /// voxel a delta computed, changed or not. False while no new reading landed.
        bool takeCommitCount( uint32 &litInSlab, uint32 &litOutside, uint32 &injections, uint32 &marched );

        /// THE INJECTION'S PARTS, NAMED AS THEY ARE RECORDED (PHOTON-7 stage 1, the split rows): a
        /// host that times an injection hands a listener, and update() opens each part before it
        /// records it and closes it after - the direct term's dispatch, the directional levels and
        /// the mip chains after it. A host files each as a row of its own (PhotonComponent::injectCascade:
        /// vct.inject.*N), which is how an injection is priced part by part. Null: nothing is named. (The sky
        /// pass and the bounce passes left update() with PHOTON-7 stage 4: the feedback's pass is its own row.)
        enum class Phase
        {
            Direct,
            Mips
        };
        class PhaseListener
        {
        public:
            virtual ~PhaseListener() {}
            virtual void phaseBegin( Phase phase ) = 0;
            virtual void phaseEnd() = 0;
        };
        void setPhaseListener( PhaseListener *listener ) { mPhaseListener = listener; }

    protected:
        /// setPhaseListener (PHOTON-7 stage 1): who names the injection's parts, or null.
        PhaseListener *mPhaseListener = nullptr;

    public:

        size_t getNumCascades() const { return mExtraCascades.size() + 1u; }

        /// THE INJECTION'S CHAIN (PHOTON-7 stage 1, L1): this cascade's place in the scene's chain, innermost 0
        /// (the chain's builder sets it; a lone cascade is 0). The injection binds the WHOLE chain's geometry - its
        /// cascades inside this one too, never read - so one permutation serves every cascade of a chain length.
        /// THE SHELLS' ENDS (PHOTON-7 stage 1's read F1): D_j = the sum of 8 cells of every cascade up to j, over the
        /// WORLD's chain - the same numbers at every cascade - so the builder hands in every cascade's cell, innermost
        /// first (`chainCells`, the chain's length); a cascade's own lighting cannot see the cascades inside it.
        void setChainIndex( uint32 index, const std::vector<float> &chainCells )
        {
            mChainIndex = index;
            mChainCells = chainCells;
        }
        /// The shell ends D_0 .. D_{n-2} (metres from the march's start) the last update() handed its march: a door
        /// (GiStatus::CascadeStatus::shellEnds) - every cascade of a chain reads the same list.
        const std::vector<float> &getLastShellEnds() const { return mLastShellEnds; }
        uint32 getChainIndex() const { return mChainIndex; }
        /// The chain's length: the cascades inside this one, this one and those outside it.
        uint32 getChainLength() const { return mChainIndex + 1u + static_cast<uint32>( mExtraCascades.size() ); }
        /// Entry j of the chain (j <= this cascade's index: this one - an inner entry is bound, never marched).
        const PhotonVoxelLighting *getChainCascade( uint32 j ) const
        {
            return j <= mChainIndex ? this : mExtraCascades[size_t( j - mChainIndex - 1u )];
        }
        /// THE CHAIN THE SHADOW MARCH RUNS THROUGH, from THIS cascade as the march's own entry (LightInjection_cs.glsl's
        /// chainOrigin / chainRes; PHOTON-7 stage 1, L1): per entry j its box corner relative to this cascade's
        /// (metres; w its cell) and its resolution (xyz) with the world distance its shell ends at (w: D_j, the sum of
        /// 8 cells of every cascade of the WORLD's chain up to j; the last entry's past any march). Both arrays hold
        /// 4 x getChainLength() floats. The injection's and the no-ray area visibility's one text (PHOTON-7 stage 7,
        /// 7-6: the screen job marches from cascade 0).
        void chainMarchParams( float *chainOrigin, float *chainRes ) const;
        /// The injection job's texture units before the cloud field's (OgreScene::bindCloudInjection binds that
        /// one at this unit): the albedo, emissive, metal and emissive factor per half (0..4), the halves' own faces
        /// (VOXEL-R13: 5..10, LightInjection_cs.glsl), the hidden halves' mark (11), then from kInjectChainUnit the chain's coverage and position per
        /// half and its half store's direct terms - five arrays of getChainLength().
        static constexpr uint32 kInjectChainUnit = 12u;   // (t11: the hidden halves' mark, GATHER-TRUTH-1 stage 1)
        uint8 injectionTexUnits() const { return static_cast<uint8>( kInjectChainUnit + 5u * getChainLength() ); }

        /** THE CASCADE CHAIN'S PARAMETERS, the one definition every reader of the chain
            takes them from (Jahshaka, PHOTON-READER-1): the pixel shader's pass buffer
            (fillConstBufferData) and the irradiance field's generation job both march the
            same chain with the same march, so they must hand it the same numbers - and
            the field has no other way to reach the extra cascades' placement.
        @param outInvResMaxLod
            4 * getNumCascades() floats: per cascade, xyz = 1 / the light volume's
            resolution per axis, w = the mip at which a cone hands over to the next
            cascade (the next cell over this one as a mip, capped at the mip count;
            256 for the last cascade).
        @param outFromPrev
            8 * ( getNumCascades() - 1 ) floats: per cascade i >= 1, two float4s -
            ( cascade i-1's normalised space to cascade i's: the scale xyz ), then ( the
            offset xyz ); both w are padding (0). (Every cascade stores radiance, k = 1:
            PHOTON-7 stage 1 deleted the hop's unit conversion that sat in the first w.)
            May be null when there is one cascade.
        */
        void getCascadeChainParams( float *RESTRICT_ALIAS outInvResMaxLod,
                                    float *RESTRICT_ALIAS outFromPrev ) const;

        size_t getConstBufferSize() const;

        void fillConstBufferData( const Matrix4 &viewMatrix, float *RESTRICT_ALIAS passBufferPtr ) const;

        bool shouldEnableSpecularSdfQuality() const;

        void setDebugVisualization( bool bShow, SceneManager *sceneManager );
        bool getDebugVisualizationMode() const;
        /// Jahshaka (PHOTON-VIEW-1): the visualizer setDebugVisualization created (null
        /// while it is off) - a host puts it on its own visibility channel or render queue
        /// without searching the scene graph for it.
        PhotonVoxelVisualizer *getDebugVisualizer() const { return mDebugVoxelVisualizer; }

        /** THE ENVIRONMENT A BOUNCE CONE ESCAPES TO (Jahshaka, PHOTON-ENV-1). Replaces
            upstream's setAmbient hemisphere pair, which the pixel shader used to add
            wherever a cone escaped: the pixel shader now reads the environment itself
            (the host binds the cube per pass), and this class keeps only what its own
            BOUNCE job needs - the sky enters the voxels as what the escaping cones of every
            feedback pass see, on the lamps' direct volume (PHOTON-7 stage 4), so the sky is
            counted once and bounced like a lamp.
        @param cube
            The disc-free, GGX-prefiltered environment cube, or null (no sky: the SH
            below is the whole environment). Not owned; the host keeps it alive and
            calls this again before it dies. It is the capture of the sky as drawn,
            the Sky Light's gain in it (Jahshaka, PHOTON-7 10-3 R5).
        @param sh
            27 floats: the environment's nine-band SH in WORLD axes and radiance units
            (the host's own ambient coefficients).
        */
        void setEnvironment( TextureGpu *cube, const float sh[27] );
        /// The environment setEnvironment was handed (Jahshaka, PHOTON-ENV-1): the
        /// irradiance field's generation job reads the same one for its escaping rays.
        TextureGpu  *getEnvironmentCube() const { return mEnvCube; }
        const float *getEnvironmentSh() const { return mEnvSh; }

        TextureGpu **getLightVoxelTextures() { return mLightVoxel; }
        /** THE SCROLL'S LIGHT (PHOTON-7 stage 2, AB S4): the level-0 textures a scroll's commit shifts in place with the
            geometry - the half store and its direct terms (VOXEL-R13: full resolution, the six halves packed along x:
            `blocks` 6) and the directional level 0's direct part per axis (half resolution, both signs packed along x:
            `cellsPerTexel` 2, `blocks` 2). The directional
            volumes are not among them: step 0 rebuilds their level 0 from exactly these; the bounce's target is scratch.
            Fills `out` and returns kScrollLightTextures, or 0 on a lighting that cannot bounce (no direct term to shift).
        */
        static constexpr size_t kScrollLightTextures = 5u;
        size_t scrollLightTextures( TextureGpu *out[kScrollLightTextures], uint32 cellsPerTexel[kScrollLightTextures],
                                    uint32 blocks[kScrollLightTextures] ) const;
        /// VOXEL-R13: the half store and its direct terms (null without a bounce) - a host's door measures the store by them
        TextureGpu  *getHalfLightTexture() const { return mHalfLight; }
        TextureGpu  *getHalfDirectTexture() const { return mHalfDirect; }
        /// THE DIRECT DIRECTIONAL LEVEL 0 of axis a (BISTRO-REST-1: a ray hit's bounce part is the total's level-0 read less
        /// this one's); null without a bounce
        TextureGpu  *getDirectDirTexture( uint8 a ) const { return a < 3u ? mLightDirectDir[a] : nullptr; }
        TextureGpu **getLightVoxelTextures( const size_t cascadeIdx );
        /// The light volumes a reader binds per cascade: the half store (level 0, VOXEL-R13) and the three directional
        /// axes, then the coverage per half-axis (+a, -a; PHOTON-VOXEL-3/-4), then the surface position per half
        /// (PHOTON-VOXEL-4). The half store's direct terms follow in the list (halfDirectIndex) but no cone reader binds
        /// them: the ray jobs' hit set and the door take them by index.
        uint32       getNumVoxelTextures() const { return kVolumesPerCascade; }
        /// Jahshaka (OWN-GI-1): the same count without an instance — what the PBS
        /// pass claims per cascade (PhotonPassBinding) and the pass budget is sized on.
        static constexpr uint32 kVolumesPerCascade = 8u;
        /// VOXEL-R13: where the half store's direct terms sit in getLightVoxelTextures() (the half store itself, no
        /// bounce) - past the readers' count.
        uint32       halfDirectIndex() const { return 8u; }
        /// Where the coverage of half `h` (0: the faces looking +a, 1: -a) sits in
        /// getLightVoxelTextures().
        uint32       coverageIndex( uint32 h ) const { return 4u + h; }
        /// Where the surface position of half `h` sits: the last two entries.
        uint32       positionIndex( uint32 h ) const { return 6u + h; }

        const HlmsSamplerblock *getBindTrilinearSamplerblock() { return mSamplerblockTrilinear; }

        const PhotonVoxelizerSourceBase *getVoxelizer() const { return mVoxelizer; }

        // TextureGpuListener overloads
        void notifyTextureChanged( TextureGpu *texture, TextureGpuListener::Reason reason,
                                   void *extraData ) override;
        bool shouldStayLoaded( TextureGpu *texture ) override { return false; }
    };
}  // namespace Ogre

#include "OgreHeaderSuffix.h"

#endif
