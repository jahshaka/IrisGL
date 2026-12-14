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

#include "OgreStableHeaders.h"

#include "photon/voxel/PhotonVoxelLighting.h"
#include "photon/voxel/PhotonRegionGrid.h"
#include "photon/PhotonDispatch.h"
#include "photon/voxel/PhotonMipChain.h"
#include "photon/voxel/PhotonSpecularAlbedoBuffer.h"

#include "photon/voxel/PhotonVoxelizerSourceBase.h"
#include "photon/voxel/PhotonVoxelVisualizer.h"
#include "photon/voxel/PhotonVoxelScroll.h"

#include "SceneLightList.h"

#include "OgreHlmsCompute.h"
#include "OgreHlmsComputeJob.h"
#include "OgreHlmsManager.h"
#include "OgreLight.h"
#include "OgreLogManager.h"
#include "OgreLwString.h"
#include "OgrePixelFormatGpuUtils.h"
#include "OgreRenderSystem.h"
#include "OgreSceneManager.h"
#include "OgreShaderPrimitives.h"
#include "OgreStringConverter.h"
#include "OgreTextureGpuManager.h"
#include "Vao/OgreConstBufferPacked.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreUavBufferPacked.h"
#include "OgreDescriptorSetUav.h"

#include <cstring>
#include <map>
#include "jahshaka/engine/Ids.h"

namespace Ogre
{
    struct PhotonShaderVoxelLight
    {
        // Pre-mul by PI? -No because we lose a ton of precision
        // .w = the light's RANGE (point/spot; 0 for directional and area), the
        // window of the one falloff (IMAGE-1, JahBrdf's jahLightAttenuation)
        float diffuse[4] = {};
        // For directional lights, pos.xyz contains -dir.xyz and pos.w = 0;
        // For the rest of lights, pos.xyz contains pos.xyz and pos.w = 1;
        float pos[4] = {};
        // kind.x = 1 when the light CASTS SHADOWS (its shadow ray marched; 0: unshadowed, as the
        // raster pass draws it), kind.w = the light type (yz unused)
        float kind[4] = {};

        // Used by area lights
        // points[0].w contains double sided info
        // Point/spot: points[0].xyz the spot direction, points[1].xyz the spot
        // parameters, points[2].x the SOURCE RADIUS of the one falloff
        float points[4][4] = {};
    };

    static const IdString NumVctCascadesProp = "hlms_num_vct_cascades";
    /// The source radius's store floor (addLight): the lobes' ceiling 2 x the bounce's gain at r = 0.875.
    static const float kSourceStoreHeadroom = 16.0f;
    static float maxPeak( const ColourValue &c ) { return std::max( std::max( c.r, c.g ), c.b ); }

    namespace
    {
        /// ONE PART OF AN INJECTION, named to the host's listener for as long as it records (the
        /// split rows, PhotonVoxelLighting::PhaseListener).
        struct InjectionPhase
        {
            PhotonVoxelLighting::PhaseListener *listener;
            InjectionPhase( PhotonVoxelLighting::PhaseListener *l, PhotonVoxelLighting::Phase phase ) :
                listener( l )
            {
                if( listener )
                    listener->phaseBegin( phase );
            }
            ~InjectionPhase()
            {
                if( listener )
                    listener->phaseEnd();
            }
            InjectionPhase( const InjectionPhase & ) = delete;
            InjectionPhase &operator=( const InjectionPhase & ) = delete;
        };

        /// THE MIP-STEP JOBS ARE POOLED (BUGS-6 stage 3), the way PhotonMipChain pools its own: one
        /// clone of VCT/AnisotropicMipStep0 or 1 per (aniso volume size, format, step, level), its
        /// shader parameters - the level's resolutions, which depend on nothing else - set once at
        /// its clone, its textures bound per dispatch. Measured before: every lighting cloned its own
        /// (1 + its mips), destroyed with it - 26 pipelines a chain build at the default world, 381 at
        /// a cold boot's startup gate (spikes/bugs-6/REPORT.md).
        struct MipStepKey
        {
            uint32 width = 0u, height = 0u, depth = 0u;
            PixelFormatGpu format = PFG_UNKNOWN;
            uint8 step = 0u, level = 0u;
            bool operator<( const MipStepKey &o ) const
            {
                if( width != o.width ) return width < o.width;
                if( height != o.height ) return height < o.height;
                if( depth != o.depth ) return depth < o.depth;
                if( format != o.format ) return format < o.format;
                if( step != o.step ) return step < o.step;
                return level < o.level;
            }
        };
        HlmsManager *gMipStepPoolManager = nullptr;
        std::map<MipStepKey, HlmsComputeJob *> gMipStepPool;
        unsigned long long gMipStepJobs = 0ull;
        uint32 gMipStepCloneId = 0u;

        /// The pooled job of `key`, cloned from `baseName` on first use (`isNew` says so: the
        /// caller sets its parameters then).
        HlmsComputeJob *pooledMipStep( HlmsManager *hlmsManager, const char *baseName, const MipStepKey &key,
                                       bool &isNew )
        {
            if( gMipStepPoolManager && gMipStepPoolManager != hlmsManager )
                PhotonVoxelLighting::releaseMipStepPool();
            gMipStepPoolManager = hlmsManager;
            isNew = false;
            auto it = gMipStepPool.find( key );
            if( it != gMipStepPool.end() )
                return it->second;
            HlmsCompute *hlmsCompute = hlmsManager->getComputeHlms();
            HlmsComputeJob *baseJob = hlmsCompute->findComputeJob( baseName );
            char tmpBuffer[128];
            LwString name( LwString::FromEmptyPointer( tmpBuffer, sizeof( tmpBuffer ) ) );
            name.a( baseName, "/", ++gMipStepCloneId );
            HlmsComputeJob *job = baseJob->clone( name.c_str() );
            gMipStepPool[key] = job;
            ++gMipStepJobs;
            isNew = true;
            return job;
        }
    }  // namespace

    void PhotonVoxelLighting::releaseMipStepPool()
    {
        if( gMipStepPoolManager )
        {
            HlmsCompute *hlmsCompute = gMipStepPoolManager->getComputeHlms();
            for( auto &kv : gMipStepPool )
                hlmsCompute->destroyComputeJob( kv.second->getName() );
        }
        gMipStepPool.clear();
        gMipStepPoolManager = nullptr;
    }

    unsigned long long PhotonVoxelLighting::numMipStepJobs() { return gMipStepJobs; }

    namespace
    {
        /// THE SHARED JOBS' BLOCKS (the injection and the feedback are found by name: one job, one ShaderParams, for
        /// every lighting of the process).
        struct SharedParamBlocks
        {
            PhotonParamArray<uint32, 4u * PhotonCommitLight::kMaxInjectBoxes> injectBoxLo, injectBoxHi;
            PhotonParamArray<float, 4u * 8u> chainOrigin, chainRes;   // (c_maxCascades below)
            PhotonParamArray<uint32, 4u * PhotonFeedbackActivation::kMaxBoxes> fbBoxLo, fbBoxHi;
        };
        SharedParamBlocks *gSharedParamBlocks = nullptr;
        HlmsManager *gSharedParamBlocksManager = nullptr;
        SharedParamBlocks &sharedParamBlocks( HlmsManager *hlmsManager )
        {
            if( !gSharedParamBlocks )
                gSharedParamBlocks = new SharedParamBlocks();
            gSharedParamBlocksManager = hlmsManager;
            return *gSharedParamBlocks;
        }
    }  // namespace

    void PhotonVoxelLighting::releaseParamBlocks()
    {
        // NOTHING KEEPS A POINTER INTO A FREED BLOCK: the shared jobs' parameters that point at one are made inline (empty)
        // first - they live until Root dies, and a forced updateParameters would read them.
        if( gSharedParamBlocksManager && gSharedParamBlocksManager->getComputeHlms() )
        {
            HlmsCompute *hlmsCompute = gSharedParamBlocksManager->getComputeHlms();
            if( HlmsComputeJob *inject = hlmsCompute->findComputeJobNoThrow( "VCT/LightInjection" ) )
            {
                ShaderParams &params = inject->getShaderParams( "default" );
                for( const char *name : { "injectBoxLo", "injectBoxHi", "chainOrigin", "chainRes" } )
                    if( ShaderParams::Param *p = params.findParameter( name ) )
                        { const float none[1] = { 0.0f }; p->setManualValue( none, 0u ); }
            }
            if( HlmsComputeJob *feedback = hlmsCompute->findComputeJobNoThrow( "Photon/BrickFeedback" ) )
                feedback->getShaderParams( "default" ).mParams.clear();   // (rebuilt whole by every dispatch)
        }
        delete gSharedParamBlocks;
        gSharedParamBlocks = nullptr;
        gSharedParamBlocksManager = nullptr;
    }

    static const size_t c_maxCascades = 8u;

    // JAHSHAKA fork ae2ed529f+155a56bf8 (was 0080): THE FORMAT OF THE TOTAL VOLUME.
    //
    // The volume holds the fixed point of L = D + rho * G( L ). The DIRECT term D
    // is RADIANCE (PHOTON-7 stage 1: no per-box normalisation - a lamp is as bright as it
    // is authored), and the FIXED POINT is not bounded by D at all -- it is D * sum( (rho*f)^i ), i.e. up to
    // D / (1 - rho*f), which for a white enclosure has no useful bound (measured:
    // 2.05x the direct term at albedo 0.79, 2.76x and climbing at albedo 1.0, 3.5x
    // in a shipped sample). An 8-bit UNORM store clips it, per channel, which
    // desaturates as it darkens and reads downstream exactly like a scene with
    // less bounce in it; and every fixed headroom that clears one room costs the
    // dark end, where the GI signal lives. So the total is a float. The direct
    // volume (fork ae2ed529f+155a56bf8 (was 0076)) keeps its 8-bit sRGB store: D <= 1 by construction.
    static PixelFormatGpu jahLightVoxelFormat() { return PFG_RGBA16_FLOAT; }
    static PixelFormatGpu jahLightVoxelUavFormat() { return PFG_RGBA16_FLOAT; }
    //-------------------------------------------------------------------------
    PhotonVoxelLighting::PhotonVoxelLighting( IdType id, PhotonVoxelizerSourceBase *voxelizer,
                                              bool chainOfOne ) :
        IdObject( id ),
        mSamplerblockTrilinear( 0 ),
        mVoxelizer( voxelizer ),
        mVoxelizerTexturesChanged( false ),
        mVoxelizerListenersRemoved( false ),
        mLightInjectionJob( 0 ),
        mLightsConstBuffer( 0 ),
        mAnisoGeneratorStep0( 0 ),
        mLightVctBounceInject( 0 ),
        mLightBounce( 0 ),
        mInjectHigherMipHalfWidth( 0 ),
        mChainOfOne( chainOfOne ),
        mNumLights( 0 ),
        mVoxelCellSize( 0 ),
        mInvVoxelResolution( 0 ),
        mShaderParams( 0 ),
        mBounceVoxelCellSize( 0 ),
        mBounceInvVoxelResolution( 0 ),
        mBounceIterationDampening( 0 ),
        mBounceInvResMaxLod( 0 ),
        mBounceFromPreviousProbeToNext( 0 ),
        mBounceEnvMips( 0 ),
        mBounceEnvSh( 0 ),
        mBounceShaderParams( 0 ),
        mSpecularSdfQuality( 0.875f ),
        mDebugVoxelVisualizer( 0 )
    {
        memset( mLightVoxel, 0, sizeof( mLightVoxel ) );
        memset( mLightDirectDir, 0, sizeof( mLightDirectDir ) );
        mEnvCube = 0;
        memset( mEnvSh, 0, sizeof( mEnvSh ) );

        OGRE_ASSERT_LOW( mVoxelizer->getAlbedoVox() &&
                         "PhotonVoxelizer::build must've been called before creating PhotonVoxelLighting!" );

        mVoxelizer->getAlbedoVox()->addListener( this );
        mVoxelizerListenersRemoved = false;

        // PhotonVoxelizer should've already been initialized, thus no need
        // to check if JSON has been built or if the assets were added
        HlmsCompute *hlmsCompute = mVoxelizer->getHlmsManager()->getComputeHlms();
        // JAH_ESTIMATE( far.radiance, voxel_cascades ) covers Photon/Voxel/LightInjection_cs.glsl, Photon/Voxel/LightInjection_piece_cs.any
        mLightInjectionJob = hlmsCompute->findComputeJob( "VCT/LightInjection" );

        mShaderParams = &mLightInjectionJob->getShaderParams( "default" );
        mNumLights = mShaderParams->findParameter( "numLights" );
        mLightsPerVoxel = mShaderParams->findParameter( "lightsPerVoxel" );
        mAreaStrata = mShaderParams->findParameter( "areaStrata" );
        mVoxelCellSize = mShaderParams->findParameter( "voxelCellSize" );
        mInvVoxelResolution = mShaderParams->findParameter( "invVoxelResolution" );
        mInjectHigherMipHalfWidth = mShaderParams->findParameter( "higherMipHalfWidth" );
        mInjectChainSelf = mShaderParams->findParameter( "chainSelf" );
        mInjectChainOrigin = mShaderParams->findParameter( "chainOrigin" );
        mInjectChainRes = mShaderParams->findParameter( "chainRes" );
        mInjectKeepLo = mShaderParams->findParameter( "keepLo" );
        mInjectKeepHi = mShaderParams->findParameter( "keepHi" );
        mInjectOrigin = mShaderParams->findParameter( "injectOrigin" );
        mInjectPrior = mShaderParams->findParameter( "injectPrior" );
        mInjectBoxLo = mShaderParams->findParameter( "injectBoxLo" );
        mInjectBoxHi = mShaderParams->findParameter( "injectBoxHi" );
        mInjectBrickDims = mShaderParams->findParameter( "brickDims" );

        RenderSystem *renderSystem = mVoxelizer->getRenderSystem();
        VaoManager *vaoManager = renderSystem->getVaoManager();
        // THE LIGHT SLOTS (P1C-LIGHT-LIST): the const buffer and the shader's array
        // (LightInjection_piece_cs's vct_light_budget) hold kLightSlots lights in every
        // cascade (the job is shared, so the array is one size); a cascade's BUDGET is
        // how many of them it fills (lightBudgetFor).
        mLightsConstBuffer = vaoManager->createConstBuffer( sizeof( PhotonShaderVoxelLight ) * kLightSlots,
                                                            BT_DYNAMIC_PERSISTENT, 0, false );
        mLightInjectionJob->setProperty( "vct_light_budget", static_cast<int32>( kLightSlots ) );

        HlmsManager *hlmsManager = mVoxelizer->getHlmsManager();
        HlmsSamplerblock samplerblock;
        samplerblock.mMipFilter = FO_LINEAR;
        mSamplerblockTrilinear = hlmsManager->getSamplerblock( samplerblock );

        // JAH_ESTIMATE( far.radiance, voxel_cascades ) covers Photon/Voxel/LightVctBounceInject_cs.glsl, Photon/Voxel/LightVctBounceInject_piece_cs.any
        mLightVctBounceInject = hlmsCompute->findComputeJob( "VCT/LightVctBounceInject" );

        mBounceShaderParams = &mLightVctBounceInject->getShaderParams( "default" );

        // RESERVED FOR EVERY PARAM BELOW: the members are pointers INTO this vector - one more than reserved
        // reallocates it and leaves every earlier member dangling (measured while building PHOTON-7 10-3 R4 (a): two
        // more params, a bounce dispatch read freed memory and segfaulted in runFeedbackPass), so the count is one
        // constant and the last add is checked against it.
        const size_t kBounceParams = 10u;
        mLocalBounceShaderParams.reserve( kBounceParams );

        mBounceVoxelCellSize = addLocalBounceShaderParam( "voxelCellSize" );
        mBounceInvVoxelResolution = addLocalBounceShaderParam( "invVoxelResolution" );
        mBounceIterationDampening = addLocalBounceShaderParam( "iterationDampening" );
        mBounceInvResMaxLod = addLocalBounceShaderParam( "vctInvResMaxLod" );
        mBounceFromPreviousProbeToNext = addLocalBounceShaderParam( "fromPreviousProbeToNext" );
        mBounceEnvMips = addLocalBounceShaderParam( "envMips" );
        mBounceEnvSh = addLocalBounceShaderParam( "envSh" );
        mBounceBrickMark = addLocalBounceShaderParam( "brickMark" );
        mBounceOrbitSteps = addLocalBounceShaderParam( "orbitSteps" );
        if( mLocalBounceShaderParams.size() > kBounceParams )
        {
            OGRE_EXCEPT( Exception::ERR_INVALIDPARAMS,
                         "the bounce job's parameters outgrew their reservation: the members point into the vector",
                         "PhotonVoxelLighting" );
        }

        // THE FEEDBACK'S JOBS (PHOTON-7 stage 4; Voxelizer.material.json), shared by name like the bounce's.
        mFeedbackJob = hlmsCompute->findComputeJob( "Photon/BrickFeedback" );
        mFeedbackCopyJob = hlmsCompute->findComputeJob( "Photon/BrickCopy" );

        createTextures();
    }
    //-------------------------------------------------------------------------
    PhotonVoxelLighting::~PhotonVoxelLighting()
    {
        RenderSystem *renderSystem = mVoxelizer->getRenderSystem();
        VaoManager *vaoManager = renderSystem->getVaoManager();

        setDebugVisualization( false, 0 );

        if( mLightsConstBuffer )
        {
            if( mLightsConstBuffer->getMappingState() != MS_UNMAPPED )
                mLightsConstBuffer->unmap( UO_UNMAP_ALL );
            vaoManager->destroyConstBuffer( mLightsConstBuffer );
            mLightsConstBuffer = 0;
        }

        HlmsManager *hlmsManager = mVoxelizer->getHlmsManager();
        hlmsManager->destroySamplerblock( mSamplerblockTrilinear );
        mSamplerblockTrilinear = 0;

        mCommitTicket.reset();
        if( mCommitCountBuf )
        {
            mVoxelizer->getRenderSystem()->getVaoManager()->destroyUavBuffer( mCommitCountBuf );
            mCommitCountBuf = nullptr;
        }

        for( uint32 k = 0u; k < kBrickReadingSlots; ++k )
            mBrickReadings[k].ticket.reset();
        for( uint32 k = 0u; k < kFeedbackReadingSlots; ++k )
            mFeedbackReadings[k].ticket.reset();
        for( UavBufferPacked **b : { &mBrickBuffer, &mBrickState[0], &mBrickState[1], &mBrickList, &mBrickArgs, &mFbChain } )
        {
            if( *b )
            {
                vaoManager->destroyUavBuffer( *b );
                *b = nullptr;
            }
        }
        if( mSideGather )
        {
            vaoManager->destroyUavBuffer( mSideGather );
            mSideGather = nullptr;
            mSideGatherBricks = 0u;
        }

        if( !mVoxelizerListenersRemoved )
        {
            mVoxelizer->getAlbedoVox()->removeListener( this );
            mVoxelizerListenersRemoved = true;
        }

        destroyTextures();
    }
    //-------------------------------------------------------------------------
    ShaderParams::Param *PhotonVoxelLighting::addLocalBounceShaderParam( const char *name )
    {
        mLocalBounceShaderParams.push_back( ShaderParams::Param() );
        ShaderParams::Param *retVal = &mLocalBounceShaderParams.back();
        retVal->name = name;
        return retVal;
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::addLight( PhotonShaderVoxelLight *RESTRICT_ALIAS vctLight, Light *light,
                                        const Vector3 &voxelOrigin )
    {
        const ColourValue diffuseColour = light->getDiffuseColour() * light->getPowerScale();
        for( size_t i = 0; i < 3u; ++i )
            vctLight->diffuse[i] = static_cast<float>( diffuseColour[i] );

        // THE ONE FALLOFF (IMAGE-1): a point or spot light's voxel radiance is
        // windowed and inverse-square exactly as the pixel's is — the range here,
        // the source radius in points[2].x below (OgreScene packs them into the
        // light's attenuation as range and "linear"). Directional and area
        // lights carry 0: the shader applies the falloff to points and spots only.
        const Light::LightTypes srcType = light->getType();
        const bool punctual = srcType == Light::LT_POINT || srcType == Light::LT_SPOTLIGHT;
        // An AREA light carries its range too: the injection windows its LTC form
        // factor to it exactly as the pixel's LTC loop does (jahLightWindow, IMAGE-1).
        // Every area light is LTC (PHOTON-7 7-0: the approximation is deleted).
        const bool ranged = punctual || srcType == Light::LT_AREA_LTC;
        vctLight->diffuse[3] = ranged ? static_cast<float>( light->getAttenuationRange() ) : 0.0f;

        const Light::LightTypes lightType = srcType;

        Vector4 light4dVec = light->getAs4DVector();
        if( lightType != Light::LT_DIRECTIONAL )
            light4dVec -= Vector4( voxelOrigin, 0.0f );

        for( size_t i = 0; i < 4u; ++i )
            vctLight->pos[i] = static_cast<float>( light4dVec[i] );

        // THE LIGHT's OWN castShadows (GATHER-TRUTH-1 stage 7, the owner's word 2026-11-30): a light that casts no
        // shadow in the raster pass is unshadowed in the voxels' direct too - the injection takes no shadow ray for it.
        // An AREA light always casts: its castShadows is ignored (Lights.h LightDesc::castShadows), and Ogre's flag on
        // it is the raster backend's (OgreScene.cpp setLight: forced off, the backend cannot shadow an area light).
        const bool casts = lightType == Light::LT_AREA_LTC || light->getCastShadows();
        vctLight->kind[0] = casts ? 1.0f : 0.0f;
        vctLight->kind[1] = 0.0f;
        vctLight->kind[2] = 0.0f;
        vctLight->kind[3] = static_cast<float>( lightType );

        Vector3 rectPoints[4];

        const Quaternion qRot = light->getParentNode()->_getDerivedOrientation();
        const Vector3 lightDir = qRot.zAxis();

        if( lightType == Light::LT_AREA_LTC )
        {
            const Vector3 lightPos( light4dVec.xyz() );
            const Vector2 rectSize = light->getDerivedRectSize() * 0.5f;
            Vector3 xAxis = qRot.xAxis() * rectSize.x;
            Vector3 yAxis = qRot.yAxis() * rectSize.y;

            rectPoints[0] = lightPos - xAxis - yAxis;
            rectPoints[1] = lightPos + xAxis - yAxis;
            rectPoints[2] = lightPos + xAxis + yAxis;
            rectPoints[3] = lightPos - xAxis + yAxis;
        }
        else
        {
            memset( rectPoints, 0, sizeof( rectPoints ) );

            if( lightType == Light::LT_SPOTLIGHT )
            {
                // float3 spotDirection
                rectPoints[0].x = -lightDir.x;
                rectPoints[0].y = -lightDir.y;
                rectPoints[0].z = -lightDir.z;

                // float3 spotParams
                const Radian innerAngle = light->getSpotlightInnerAngle();
                const Radian outerAngle = light->getSpotlightOuterAngle();
                rectPoints[1].x = 1.0f / ( cosf( innerAngle.valueRadians() * 0.5f ) -
                                           cosf( outerAngle.valueRadians() * 0.5f ) );
                rectPoints[1].y = cosf( outerAngle.valueRadians() * 0.5f );
                rectPoints[1].z = light->getSpotlightFalloff();
            }
            // THE SOURCE RADIUS (PHOTON-7 stage 1): the store holds radiance (k = 1) in RGBA16F, and a point or spot
            // light's peak irradiance is I / rSrc^2 (JahBrdf's falloff) - a 1 mm source of 8 is 8e6, past the
            // format's 65504: +inf in the store, spread by every pass and mip. So the voxel list holds a source at no
            // less than its STORE FLOOR rMin = sqrt( 16 I / 65504 ), I the peak intensity (D / pi): the lobes' ceiling
            // (a surface re-emits at most its diffuse plus its specular albedo, 2) times the bounce's gain at r = 0.875
            // (8; the measured cascades reach 0.22 and the sealed room 0.50) - 0.0156 sqrt( I ) m, 4.4 cm for the
            // default lamp of 8 (whose default 0.1 m radius is above it; the document's 1 mm floor is not). Only the
            // voxel store's near field of such a lamp changes; the pixel's own light is the lamp's as authored.
            if( punctual )
            {
                const float peakI = static_cast<float>( maxPeak( diffuseColour ) ) / Math::PI;
                const float rMin = std::sqrt( kSourceStoreHeadroom * std::max( peakI, 0.0f ) / 65504.0f );
                rectPoints[2].x = std::max( static_cast<float>( light->getAttenuationLinear() ), rMin );
            }
        }

        const float isDoubleSided = light->getDoubleSided() ? 1.0f : 0.0f;
        for( size_t i = 0; i < 4u; ++i )
        {
            for( size_t j = 0; j < 3u; ++j )
                vctLight->points[i][j] = rectPoints[i][j];
            vctLight->points[i][3u] = isDoubleSided;
        }
        // (points[1..3].w held the area light's straight direction, which only the deleted march blend read.)
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::createTextures()
    {
        const bool allowsMultipleBounces = getAllowMultipleBounces();
        destroyTextures();

        TextureGpuManager *textureManager = mVoxelizer->getTextureGpuManager();

        // JAHSHAKA fork ae2ed529f+155a56bf8 (was 0080): NOT Reinterpretable. The flag existed for the 8-bit
        // store, whose UAV view (RGBA8_UNORM) reinterpreted the sRGB texture; a float
        // store's UAV view IS its format. And the flag is not free: a reinterpretable
        // texture is created as its format FAMILY -- R16G16B16A16_UINT for 16F --
        // and the mip chain's linear filter is then invalid on an integer image (the
        // format has no linear-filter feature), so the coarse mips the cone gather reads
        // would be undefined. The direct volumes are float too since CONTACT-OCCLUSION-1
        // and carry no Reinterpretable either (their UAV views are their formats).
        // Jahshaka (ENGINE-UPGRADE-ASYNC-3 stage 1): a UAV and nothing more - the chains are
        // written by compute (PhotonMipChain), never blitted. ManualTexture by CODING_RULES section 2 (a texture we create):
        // no code path moves - TextureGpu::isManualTexture already counts Uav (NONDET-1 READ-9 D).
        const uint32 texFlags = TextureFlags::ManualTexture | TextureFlags::Uav;

        const bool bSdfQuality = shouldEnableSpecularSdfQuality();

        const TextureGpu *albedoVox = mVoxelizer->getAlbedoVox();

        const uint32 width = albedoVox->getWidth();
        const uint32 height = albedoVox->getHeight();
        const uint32 depth = albedoVox->getDepth();
        // EVERY AXIS A MULTIPLE OF 8 (NONDET-1 D1; giCascadeResolution, GiParams.h): the passes run whole 8^3 bricks and
        // 4^3 groups with no bound check, and a cell past the edge lands in the next half's block of the half store.
        if( width % 8u || height % 8u || depth % 8u )
        {
            OGRE_EXCEPT( Exception::ERR_INVALIDPARAMS,
                         "a voxel volume of " + StringConverter::toString( width ) + "x" +
                             StringConverter::toString( height ) + "x" + StringConverter::toString( depth ) +
                             ": every axis must be a multiple of 8 (whole bricks)",
                         "PhotonVoxelLighting::createTextures" );
        }

        const uint32 widthAniso = std::max( 1u, width );
        const uint32 heightAniso = std::max( 1u, height >> 1u );
        const uint32 depthAniso = std::max( 1u, depth >> 1u );

        // Jahshaka (PHOTON-VOXEL-4): every chain stops where the SHORTEST axis reaches one
        // texel (the voxelizer's own rule, PhotonVoxelizer.cpp): a cell is a cube and every
        // texel of every level stays one. The directional volumes' real extent per axis is
        // half the voxels (both signs are packed along x): their last level is the one whose
        // shortest real axis is one texel - for a cube the pin's "2x1x1" level, unchanged;
        // for 32 x 16 x 32 cells the 4 x 1 x 2 one (step 1 would otherwise composite a
        // one-texel axis with the out-of-range texel beside it).
        const uint32 shortest = std::min( width, std::min( height, depth ) );
        // THE TOTAL IS LEVEL 0 ONLY (PHOTON-MARCH-1): every reader takes level 0 from it (the mean
        // of a voxel's two sides, with the back beside it) and every coarser level from the
        // directional volumes - the light per facing half-axis, the colour law at every tier. Its
        // mips exist only under the specular SDF quality: the empty-space skip
        // (jah_voxel_march.glsl, JAH_MARCH_SDF) reads its coarse opacity, nothing else does,
        // and it runs on a one-cascade chain only (shouldEnableSpecularSdfQuality) - a shipped
        // chain of 2-4 cascades allocated the chain and regenerated it after every injection
        // and every bounce for no reader.
        const uint8 numMipsAniso = PixelFormatGpuUtils::getMaxMipmapCount( std::max( 1u, shortest >> 1u ) );

        const size_t numTextures = 4u;

        const char *names[] = {
            "",        // (entry 0 is the half store, below: VOXEL-R13 deleted the total)
            "X_axis",  //
            "Y_axis",  //
            "Z_axis"   //
        };

        for( size_t i = 1u; i < numTextures; ++i )
        {
            char tmpBuffer[128];
            LwString texName( LwString::FromEmptyPointer( tmpBuffer, sizeof( tmpBuffer ) ) );
            texName.a( "VctLighting_", names[i], "/Id", getId() );
            TextureGpu *texture = textureManager->createTexture(
                texName.c_str(), GpuPageOutStrategy::Discard, texFlags, TextureTypes::Type3D );
            texture->setResolution( widthAniso, heightAniso, depthAniso );
            texture->setNumMipmaps( numMipsAniso );
            texture->setPixelFormat( jahLightVoxelFormat() );  // JAHSHAKA fork ae2ed529f+155a56bf8 (was 0080)
            texture->scheduleTransitionTo( GpuResidency::Resident );
            mLightVoxel[i] = texture;
        }
        // VOXEL-R13: THE HALF STORE (PhotonVoxelLighting.h) - level 0 only, six times the voxels wide.
        {
            char tmpBuffer[128];
            LwString texName( LwString::FromEmptyPointer( tmpBuffer, sizeof( tmpBuffer ) ) );
            texName.a( "VctLighting_Half/Id", getId() );
            mHalfLight = textureManager->createTexture( texName.c_str(), GpuPageOutStrategy::Discard, texFlags,
                                                        TextureTypes::Type3D );
            mHalfLight->setResolution( width * 6u, height, depth );
            mHalfLight->setNumMipmaps( 1u );
            mHalfLight->setPixelFormat( jahLightVoxelFormat() );
            mHalfLight->scheduleTransitionTo( GpuResidency::Resident );
            mLightVoxel[0] = mHalfLight;   // (the list's entry, not its owner: destroyTextures)
            mLightVoxel[halfDirectIndex()] = mHalfLight;   // (the direct terms' entry until the bounce makes them)
        }
        // Jahshaka (PHOTON-VOXEL-3/-4): the coverage and the surface position per
        // half-axis, the list's last four entries (the voxelizer's, not owned -
        // destroyTextures() leaves them alone).
        for( uint32 h = 0u; h < 2u; ++h )
        {
            mLightVoxel[coverageIndex( h )] = mVoxelizer->getCoverageVox( h );
            mLightVoxel[positionIndex( h )] = mVoxelizer->getPositionVox( h );
        }

        {
            // Setup the compute shaders for PhotonVoxelLighting::generateAnisotropicMips()
            ShaderParams *shaderParams = 0;
            ShaderParams::Param *lowerMipResolutionParam = 0;

            // Step 1: the directional mips from level 0 (which the light injection composites
            // itself - the fused step 0 - and step 0 completes with a bounce's part).
            const uint8 numMipsOnStep1 = mLightVoxel[1]->getNumMipmaps() - 1u;
            mAnisoGeneratorStep1.resize( numMipsOnStep1 );

            for( uint8 i = 0; i < numMipsOnStep1; ++i )
            {
                // POOLED (BUGS-6 stage 3): the job of this size and level, its textures bound per
                // dispatch (generateAnisotropicMips); its parameters below set at its clone only.
                MipStepKey key;
                key.width = mLightVoxel[1]->getWidth();
                key.height = mLightVoxel[1]->getHeight();
                key.depth = mLightVoxel[1]->getDepth();
                key.format = jahLightVoxelUavFormat();
                key.step = 1u;
                key.level = uint8( i + 1u );
                bool isNew = false;
                HlmsComputeJob *mipJob = pooledMipStep( mVoxelizer->getHlmsManager(), "VCT/AnisotropicMipStep1",
                                                        key, isNew );
                mAnisoGeneratorStep1[i] = mipJob;
                if( !isNew )
                    continue;

                shaderParams = &mipJob->getShaderParams( "default" );
                // higherMipHalfRes_lowerMipHalfWidth (by name: the region origin follows it, PHOTON-7 stage 2)
                lowerMipResolutionParam = shaderParams->findParameter( "higherMipHalfRes_lowerMipHalfWidth" );
                int32 resolutions[4] = { //
                                         static_cast<int32>( mLightVoxel[1]->getWidth() >> ( i + 2u ) ),
                                         static_cast<int32>( mLightVoxel[1]->getHeight() >> ( i + 1u ) ),
                                         static_cast<int32>( mLightVoxel[1]->getDepth() >> ( i + 1u ) ),
                                         static_cast<int32>( mLightVoxel[1]->getWidth() >> ( i + 1u ) )
                };
                for( size_t j = 0; j < 4u; ++j )
                    resolutions[j] = std::max( 1, resolutions[j] );
                lowerMipResolutionParam->setManualValue( resolutions, 4u );
                shaderParams->setDirty();
            }
        }

        setAllowMultipleBounces( allowsMultipleBounces );

        if( mDebugVoxelVisualizer )
        {
            mDebugVoxelVisualizer->setTrackingVoxel( mLightVoxel[1], mLightVoxel[1], true );
            mDebugVoxelVisualizer->setVisible( true );
        }
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::destroyTextures()
    {

        // Jahshaka (PHOTON-VOXEL-3/-4): the coverage and position entries are the voxelizer's,
        // and (PHOTON-VOXEL-5) so is the normal's.
        for( uint32 h = 0u; h < 2u; ++h )
        {
            mLightVoxel[coverageIndex( h )] = 0;
            mLightVoxel[positionIndex( h )] = 0;
        }
        // VOXEL-R13: entries 0 and the direct terms' are the half store's (destroyed below and with the bounce)
        mLightVoxel[0] = 0;
        mLightVoxel[halfDirectIndex()] = 0;

        TextureGpuManager *textureManager = mVoxelizer->getTextureGpuManager();
        if( mHalfLight )
            textureManager->destroyTexture( mHalfLight );
        mHalfLight = nullptr;
        for( size_t i = 0; i < sizeof( mLightVoxel ) / sizeof( mLightVoxel[0] ); ++i )
        {
            if( mLightVoxel[i] )
            {
                textureManager->destroyTexture( mLightVoxel[i] );
                mLightVoxel[i] = 0;
            }
        }

        // The mip-step jobs are the pool's (BUGS-6 stage 3): let go of, never destroyed.
        mAnisoGeneratorStep0 = 0;
        mAnisoGeneratorStep1.clear();
        setAllowMultipleBounces( false );

        if( mDebugVoxelVisualizer )
            mDebugVoxelVisualizer->setVisible( false );
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::checkTextures()
    {
        if( mVoxelizerTexturesChanged )
        {
            createTextures();
            // THE STORES ARE NEW, AND UNWRITTEN (NONDET-1 H3): this update injects WHOLE (a delta would read the old
            // direct term and the total from fresh memory) and every brick starts cleared, as a fresh chain's does.
            mCommit = CommitLightState();
            resetBrickState();
            LogManager::getSingleton().logMessage(
                "PhotonVoxelLighting " + StringConverter::toString( getId() ) +
                ": the light stores were re-created (the voxeliser's volumes changed): a whole injection follows" );
            // The textures have been re-created; the request has been served. Without
            // this the flag stays raised for the object's whole life (it is only ever
            // assigned false in the constructor), so a voxelizer that loses residency
            // ONCE makes every subsequent update() destroy and re-create the light voxel
            // textures, for ever.
            mVoxelizerTexturesChanged = false;
        }

        if( mVoxelizerListenersRemoved )
        {
            mVoxelizer->getAlbedoVox()->addListener( this );
            mVoxelizerListenersRemoved = false;
        }
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::setupBounceTextures( bool bSetSamplerRefs )
    {
        const size_t numExtraCascades = mExtraCascades.size();

        // THE BOUNCE JOB's TEXTURES (VOXEL-R13 stage 2): the albedo; per cascade the readers' eight - the half store, the
        // three directional volumes, the coverage and the position per half (LightVctBounceInject_cs.glsl's arrays, this
        // cascade's first); then this cascade's emissive (the roughness in its alpha) and metal (the half store's direct
        // terms are the UAV u1); and the environment cube last, while one is set.
        uint8 numNeededTexUnits = static_cast<uint8>( 1u + 8u * ( 1u + numExtraCascades ) + 2u );
        if( mEnvCube )
            ++numNeededTexUnits;

        HlmsManager *hlmsManager = mVoxelizer->getHlmsManager();
        const RenderSystemCapabilities *caps = hlmsManager->getRenderSystem()->getCapabilities();
        const bool bSetSampler = !caps->hasCapability( RSC_SEPARATE_SAMPLERS_FROM_TEXTURES );
        // The samplerblocks are bound ONCE and never move; the textures move on every
        // bounce. So a re-assert (runFeedbackPass) writes the textures and leaves the
        // sampler reference counting alone, which is the only reason this call is cheap
        // enough to repeat per dispatch.
        const bool bSetSamplerNow = bSetSampler && bSetSamplerRefs;

        if( mLightVctBounceInject->getNumTexUnits() != numNeededTexUnits )
        {
            mLightVctBounceInject->setNumTexUnits( numNeededTexUnits );
            if( !bSetSampler )
                mLightVctBounceInject->setNumSamplerUnits( 3u );
        }

        setupGlslTextureUnits();

        DescriptorSetTexture2::TextureSlot texSlot( DescriptorSetTexture2::TextureSlot::makeEmpty() );
        texSlot.texture = mVoxelizer->getAlbedoVox();
        mLightVctBounceInject->setTexture( 0, texSlot );
        // VOXEL-R13 stage 2: the gather reads every cascade's HALF STORE (the readers' list's entry 0)
        texSlot.texture = mHalfLight;
        mLightVctBounceInject->setTexture( 1, texSlot, mSamplerblockTrilinear );

        uint8 texSlotIdx = 2u;

        for( size_t cascadeIdx = 0u; cascadeIdx < numExtraCascades; ++cascadeIdx )
        {
            texSlot.texture = mExtraCascades[cascadeIdx]->mHalfLight;
            mLightVctBounceInject->setTexture( texSlotIdx++, texSlot, 0, false );
            if( bSetSamplerNow )
            {
                // Only OpenGL needs this sampler set
                hlmsManager->addReference( mSamplerblockTrilinear );
                mLightVctBounceInject->_setSamplerblock( texSlotIdx - 1u, mSamplerblockTrilinear );
            }
        }

        for( uint8 i = 0u; i < 3u; ++i )
        {
            texSlot.texture = mLightVoxel[i + 1u];
            mLightVctBounceInject->setTexture( texSlotIdx++, texSlot, 0, false );
            if( bSetSamplerNow )
            {
                // Only OpenGL needs this sampler set
                hlmsManager->addReference( mSamplerblockTrilinear );
                mLightVctBounceInject->_setSamplerblock( texSlotIdx - 1u, mSamplerblockTrilinear );
            }

            for( size_t cascadeIdx = 0u; cascadeIdx < numExtraCascades; ++cascadeIdx )
            {
                texSlot.texture = mExtraCascades[cascadeIdx]->mLightVoxel[i + 1u];
                mLightVctBounceInject->setTexture( texSlotIdx++, texSlot, 0, false );
                if( bSetSamplerNow )
                {
                    // Only OpenGL needs this sampler set
                    hlmsManager->addReference( mSamplerblockTrilinear );
                    mLightVctBounceInject->_setSamplerblock( texSlotIdx - 1u,
                                                             mSamplerblockTrilinear );
                }
            }
        }

        // Jahshaka (PHOTON-VOXEL-3/-4): every cascade's COVERAGE PER HALF-AXIS (the march
        // takes the opacity along the cone from it) and SURFACE POSITION PER HALF (its
        // origin plane) - the list's last four kinds, each over every cascade.
        for( uint32 k = 0u; k < 4u; ++k )
        {
            const uint32 h = k & 1u;
            const bool position = k >= 2u;
            texSlot.texture = position ? mVoxelizer->getPositionVox( h ) : mVoxelizer->getCoverageVox( h );
            mLightVctBounceInject->setTexture( texSlotIdx++, texSlot, 0, false );
            if( bSetSamplerNow )
            {
                hlmsManager->addReference( mSamplerblockTrilinear );
                mLightVctBounceInject->_setSamplerblock( texSlotIdx - 1u, mSamplerblockTrilinear );
            }
            for( size_t cascadeIdx = 0u; cascadeIdx < numExtraCascades; ++cascadeIdx )
            {
                PhotonVoxelLighting *extra = mExtraCascades[cascadeIdx];
                texSlot.texture = extra->mLightVoxel[position ? extra->positionIndex( h )
                                                              : extra->coverageIndex( h )];
                mLightVctBounceInject->setTexture( texSlotIdx++, texSlot, 0, false );
                if( bSetSamplerNow )
                {
                    hlmsManager->addReference( mSamplerblockTrilinear );
                    mLightVctBounceInject->_setSamplerblock( texSlotIdx - 1u,
                                                             mSamplerblockTrilinear );
                }
            }
        }

        // Jahshaka (PHOTON-WRITER-1): the voxeliser's emissive volume (roughness in .w); (METAL-BOUNCE-1) the metal - both
        // Load3Ds, no sampler. (The half store's direct terms are u5: the pass zeroes a hidden half's, GATHER-TRUTH-1.)
        texSlot.texture = mVoxelizer->getEmissiveVox();
        mLightVctBounceInject->setTexture( texSlotIdx++, texSlot, 0, false );
        texSlot.texture = mVoxelizer->getMetalVox();
        mLightVctBounceInject->setTexture( texSlotIdx++, texSlot, 0, false );
        // The engine's one table (PhotonSpecularAlbedoBuffer.h), never a copy of it.
        mLightVctBounceInject->setConstBuffer(
            0, PhotonSpecularAlbedo::constBuffer( mVoxelizer->getRenderSystem()->getVaoManager() ) );

        // Jahshaka (PHOTON-ENV-1): the environment cube, sampled with the probes'
        // trilinear sampler (a separate sampler object on Vulkan).
        // (written every time, SHADER-REDS (5): bindInjectionUavs' note)
        mLightVctBounceInject->setProperty( "jah_env", mEnvCube ? 1 : 0 );
        if( mEnvCube )
        {
            texSlot.texture = mEnvCube;
            mLightVctBounceInject->setTexture( texSlotIdx++, texSlot, 0, false );
        }

        // VOXEL-R13 stage 2: u0 the pass's target in the half store's layout, u1 the half store's direct terms (read, and
        // zeroed for a hidden half: GATHER-TRUTH-1 stage 1); the buffers follow them: u2 the mask, u3 the list, u4 the
        // state, u5 the TLAS gather's scratch and u6 the feedback's arguments at the ray tier.
        if( mLightVctBounceInject->getNumUavUnits() != 5u )
            mLightVctBounceInject->setNumUavUnits( 5u );

        DescriptorSetUav::TextureSlot uavSlot( DescriptorSetUav::TextureSlot::makeEmpty() );
        // (READ-WRITE: the pass reads back what it wrote - its move is the store's own, PHOTON-7 stage 4)
        uavSlot.access = ResourceAccess::ReadWrite;
        uavSlot.texture = mLightBounce;
        uavSlot.pixelFormat = jahLightVoxelUavFormat();  // JAHSHAKA fork ae2ed529f+155a56bf8 (was 0080)
        mLightVctBounceInject->_setUavTexture( 0, uavSlot );
        uavSlot.texture = mHalfDirect;
        mLightVctBounceInject->_setUavTexture( 1, uavSlot );
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::setupGlslTextureUnits()
    {
        const size_t numExtraCascades = mExtraCascades.size();
        // THE LIST'S LENGTH IS PARAMETERS, NOT UNITS (Jahshaka, PHOTON-VOXEL-5; the VOXEL-4 audit's F1): the two fixed
        // entries (the albedo, the target), then ONE array parameter per texture variable (the half store, the three
        // axes, the coverage and the position per half - each an array over every cascade), then the singles in
        // setupBounceTextures' order (VOXEL-R13 stage 2: the emissive, the metal; the half store's direct terms are a UAV).
        const size_t numTextureVariables = 8u;
        const char *singles[2] = { "voxelEmissiveTex", "voxelMetalTex" };
        const size_t numNeededParams = 2u + numTextureVariables + 2u;

        ShaderParams &glslShaderParams = mLightVctBounceInject->getShaderParams( "glsl" );
        if( glslShaderParams.mParams.size() != numNeededParams ||
            glslShaderParams.mParams[2].mp.dataSizeBytes != ( numExtraCascades + 1u ) * sizeof( uint32 ) )
        {
            glslShaderParams.mParams.resize( 2u );

            ShaderParams::Param param;
            int32 texSlotIdx = 1u;
            const char *names[8] = { "vctProbes",    "vctProbeX",    "vctProbeY",    "vctProbeZ",
                                     "vctProbeCovP", "vctProbeCovN", "vctProbePosP", "vctProbePosN" };
            for( size_t i = 0u; i < numTextureVariables; ++i )
            {
                param.name = names[i];
                int32 textureUnitsTmp[16];
                for( size_t cascadeIdx = 0u; cascadeIdx < numExtraCascades + 1u; ++cascadeIdx )
                    textureUnitsTmp[cascadeIdx] = texSlotIdx++;
                param.setManualValue( textureUnitsTmp, static_cast<uint32>( numExtraCascades + 1u ) );
                glslShaderParams.mParams.push_back( param );
            }
            for( size_t i = 0u; i < 2u; ++i )
            {
                param.name = singles[i];
                param.setManualValue( texSlotIdx++ );
                glslShaderParams.mParams.push_back( param );
            }
            glslShaderParams.setDirty();
        }
    }
    //-------------------------------------------------------------------------
    namespace
    {
        /// THE PASS'S GRID (PHOTON-7 stage 2): the texels [lo, hi) of a level whose texel covers `cellsPerTexel` volume
        /// cells - [regionLo, regionHi) of level 0 rounded OUT (every texel a changed cell reaches), or the whole level
        /// `levelRes` - its first texel as the job's regionOrigin and its 4^3 groups set by hand (the jobs are shared:
        /// the count is asserted per dispatch).
        /// FALSE when the box holds no texel of the level (empty, or past its end: NONDET-1 H2) - the caller dispatches
        /// NOTHING then (the arithmetic: PhotonRegionGrid.h, engine.region_grid_law).
        bool setRegionGrid( HlmsComputeJob *job, ShaderParams::Param *origin, const uint32 *regionLo,
                            const uint32 *regionHi, uint32 cellsPerTexel, const uint32 levelRes[3], uint32 w = 0u )
        {
            uint32 lo[4] = { 0u, 0u, 0u, w }, n[3];
            if( !jahshaka::engine::detail::regionGridOf( regionLo, regionHi, cellsPerTexel, levelRes, lo, n ) )
                return false;
            const uint32 *tpg = job->getThreadsPerGroup();
            job->setNumThreadGroupsBasedOn( HlmsComputeJob::ThreadGroupsBasedOnNothing, 0u, 1u, 1u, 1u );
            job->setNumThreadGroups( ( n[0] + tpg[0] - 1u ) / tpg[0], ( n[1] + tpg[1] - 1u ) / tpg[1],
                                     ( n[2] + tpg[2] - 1u ) / tpg[2] );
            origin->setManualValue( lo, 4u );
            return true;
        }
        ShaderParams::Param *regionOriginParam( HlmsComputeJob *job )
        {
            ShaderParams &params = job->getShaderParams( "default" );
            ShaderParams::Param *p = params.findParameter( "regionOrigin" );
            OGRE_ASSERT_LOW( p && "the job's regionOrigin parameter (Voxelizer.material.json)" );
            return p;
        }
        /// THE FEEDBACK'S BRICK LIST ON A DIRECTIONAL-LEVEL JOB (PHOTON-7 stage 4): `list` binds it after the job's
        /// `textureUavs` image UAVs and sizes the dispatch from `args` (one group a listed brick: the arguments' words
        /// 4..6); null puts the job back as every other caller dispatches it (the jobs are shared). Each piece is
        /// change-guarded: setNumUavUnits voids the PSO hash on every call for a job that informs its shader of
        /// texture data (these do: Voxelizer.material.json), setProperty only on a change of value.
        void setBrickListMode( HlmsComputeJob *job, UavBufferPacked *list, UavBufferPacked *args, uint8 textureUavs )
        {
            job->setProperty( "jah_brick_list", list ? 1 : 0 );   // (every time: bindInjectionUavs' note)
            const uint8 units = static_cast<uint8>( textureUavs + ( list ? 1u : 0u ) );
            if( job->getNumUavUnits() != units )
                job->setNumUavUnits( units );
            if( list )
            {
                DescriptorSetUav::BufferSlot bufSlot = DescriptorSetUav::BufferSlot::makeEmpty();
                bufSlot.buffer = list;
                bufSlot.offset = 0u;
                bufSlot.sizeBytes = list->getTotalSizeBytes();
                bufSlot.access = ResourceAccess::Read;
                job->_setUavBuffer( textureUavs, bufSlot );
                job->setIndirectDispatchBuffer( args, 4u * sizeof( uint32 ) );
            }
            else
            {
                job->setIndirectDispatchBuffer( 0 );
            }
        }
    }  // namespace

    void PhotonVoxelLighting::generateAnisotropicMips( const uint32 *regionLo, const uint32 *regionHi, bool brickList )
    {
        RenderSystem *renderSystem = mVoxelizer->getRenderSystem();
        renderSystem->debugAnnotationPush( "VctLighting Anisotropic Mips" );

        HlmsCompute *hlmsCompute = mVoxelizer->getHlmsManager()->getComputeHlms();
        // THE DIRECTIONAL VOLUMES' HALF RESOLUTION per level: x packs both signs (half the width each).
        const uint32 dirRes[3] = { mLightVoxel[1]->getWidth() >> 1u, mLightVoxel[1]->getHeight(),
                                   mLightVoxel[1]->getDepth() };

        // Jahshaka (PHOTON-VOXEL-5): step 0 exists with a bounce only - the directional level 0
        // is the injection's direct part (mLightDirectDir) plus the bounce's part per half-axis.
        // Its textures are bound here, per dispatch (the jobs are shared by name between the chain's cascades).
        if( mAnisoGeneratorStep0 )
        {
            // (VOXEL-R13 stage 1: the half store and its direct terms - each half's own bounce - in place of the two
            // sides and the normal whose sign gave a half its side's)
            TextureGpu *inputs[7] = { mHalfLight,
                                       mHalfDirect,
                                       mVoxelizer->getCoverageVox( 0u ),
                                       mVoxelizer->getCoverageVox( 1u ),
                                       mLightDirectDir[0],
                                       mLightDirectDir[1],
                                       mLightDirectDir[2] };
            DescriptorSetTexture2::TextureSlot texSlot(
                DescriptorSetTexture2::TextureSlot::makeEmpty() );
            if( mAnisoGeneratorStep0->getNumTexUnits() != 7u )
                mAnisoGeneratorStep0->setNumTexUnits( 7u );
            for( uint8 i = 0u; i < 7u; ++i )
            {
                texSlot.texture = inputs[i];
                mAnisoGeneratorStep0->setTexture( i, texSlot );
            }
            DescriptorSetUav::TextureSlot uavSlot( DescriptorSetUav::TextureSlot::makeEmpty() );
            uavSlot.access = ResourceAccess::Write;
            uavSlot.pixelFormat = jahLightVoxelUavFormat();
            for( uint8 i = 0u; i < 3u; ++i )
            {
                uavSlot.texture = mLightVoxel[i + 1u];
                mAnisoGeneratorStep0->_setUavTexture( i, uavSlot );
            }
            // (one thread per directional level-0 texel of a half: two cells)
            ShaderParams::Param *origin = regionOriginParam( mAnisoGeneratorStep0 );
            bool any = true;   // (false: the region holds no texel of the level - no dispatch, H2)
            setBrickListMode( mAnisoGeneratorStep0, brickList ? mBrickList : nullptr, brickList ? mBrickArgs : nullptr,
                              3u );
            if( brickList )
            {
                const uint32 lo[4] = { 0u, 0u, 0u, 1u };   // w: a texel covers 2^1 cells
                origin->setManualValue( lo, 4u );
            }
            else if( !setRegionGrid( mAnisoGeneratorStep0, origin, regionLo, regionHi, 2u, dirRes ) )
            {
                any = false;   // (an empty region: no texel to write)
            }
            if( any )
            {
                mAnisoGeneratorStep0->getShaderParams( "default" ).setDirty();
                jahshaka::engine::detail::photonDispatch( hlmsCompute, mAnisoGeneratorStep0, renderSystem );
            }
            setBrickListMode( mAnisoGeneratorStep0, nullptr, nullptr, 3u );
        }

        // STEP 1'S JOBS ARE THE POOL'S (BUGS-6 stage 3): this lighting's volumes bound per dispatch,
        // level i read through the texture slots and level i + 1 written through the UAVs.
        for( size_t i = 0u; i < mAnisoGeneratorStep1.size(); ++i )
        {
            HlmsComputeJob *mipJob = mAnisoGeneratorStep1[i];
            DescriptorSetTexture2::TextureSlot texSlot( DescriptorSetTexture2::TextureSlot::makeEmpty() );
            DescriptorSetUav::TextureSlot uavSlot( DescriptorSetUav::TextureSlot::makeEmpty() );
            for( uint8 axis = 0; axis < 3u; ++axis )
            {
                texSlot.texture = mLightVoxel[axis + 1u];
                texSlot.mipmapLevel = uint8( i );
                texSlot.numMipmaps = 1u;
                mipJob->setTexture( axis, texSlot );

                uavSlot.access = ResourceAccess::Write;
                uavSlot.texture = mLightVoxel[axis + 1u];
                uavSlot.mipmapLevel = uint8( i + 1u );
                uavSlot.pixelFormat = jahLightVoxelUavFormat();  // JAHSHAKA fork ae2ed529f+155a56bf8 (was 0080)
                mipJob->_setUavTexture( axis, uavSlot );
            }
            // (one thread per texel of a half of level i + 1: 2^(i + 2) cells)
            const uint32 levelRes[3] = { std::max( 1u, dirRes[0] >> ( i + 1u ) ), std::max( 1u, dirRes[1] >> ( i + 1u ) ),
                                         std::max( 1u, dirRes[2] >> ( i + 1u ) ) };
            ShaderParams::Param *origin = regionOriginParam( mipJob );
            bool any = true;   // (false: the region holds no texel of this level - no dispatch, H2)
            setBrickListMode( mipJob, brickList ? mBrickList : nullptr, brickList ? mBrickArgs : nullptr, 3u );
            if( brickList )
            {
                const uint32 lo[4] = { 0u, 0u, 0u, uint32( i ) + 2u };   // w: a texel covers 2^(i + 2) cells
                origin->setManualValue( lo, 4u );
            }
            else if( !setRegionGrid( mipJob, origin, regionLo, regionHi, 2u << ( i + 1u ), levelRes ) )
            {
                any = false;   // (an empty region at this level)
            }
            if( any )
            {
                mipJob->getShaderParams( "default" ).setDirty();
                jahshaka::engine::detail::photonDispatch( hlmsCompute, mipJob, renderSystem );
            }
            setBrickListMode( mipJob, nullptr, nullptr, 3u );
        }
        renderSystem->debugAnnotationPop();
    }
    //-------------------------------------------------------------------------
    // THE FEEDBACK (PHOTON-7 stage 4; PhotonBrickFeedback_cs.glsl). The bounce pass of one frame, over the bricks the PRE
    // mode listed: the bounce job reads the CURRENT total and writes its target, the target is copied back over the same
    // bricks and the directional levels regenerated over them - three indirect dispatches sized by the list's count, so
    // a frame with nothing active costs their launches and no texel.
    bool PhotonVoxelLighting::runFeedbackPass()
    {
        RenderSystem *renderSystem = mVoxelizer->getRenderSystem();
        renderSystem->debugAnnotationPush( "VctLighting Feedback" );

        mBounceVoxelCellSize->setManualValue( mVoxelizer->getVoxelCellSize() );
        mBounceInvVoxelResolution->setManualValue( 1.0f / mVoxelizer->getVoxelResolution() );
        // JAHSHAKA fork ae2ed529f+155a56bf8 (was 0076): ONE, AND IT IS THE PHYSICS.
        //
        // The bounce adds `albedo * G` where G is the four-cone weighted mean of the
        // voxel radiance -- weights that sum to 1 over a cosine-ish set, i.e. an
        // ESTIMATE OF E / PI already (that is exactly why HlmsPbs consumes the same
        // gather as `envColourD` with no division of its own,
        // 200.BRDFs_piece_ps.any: Rd = envColourD * albedo). The bounced outgoing
        // radiance of a Lambertian surface is rho * E / pi = rho * G: no further
        // factor exists to apply.
        //
        // Upstream divided by pi here (and its commented-out line divided by an extra
        // 1 + n/2 per pass). Both were fudges against the runaway this patch fixes at
        // the cause: the job re-gathered the TOTAL and added to it, so the series was
        // binomial in (1 + rho*G) and every extra pass amplified the first bounce
        // instead of adding a dimmer one. With the Jacobi form -- new = direct +
        // rho * G( total ) -- the series contracts by rho * f per pass on its own,
        // and a dampening of 1/pi would simply make every bounce pi times too dark
        // (which is what upstream's "more bounces for coarser cascades" stabilisation,
        // deleted by PHOTON-M1, was compensating for).
        mBounceIterationDampening->setManualValue( 1.0f );

        const size_t numCascades = mExtraCascades.size() + 1u;

        OGRE_ASSERT_LOW( numCascades < c_maxCascades && "VctLighting: Up to 16 cascades are supported" );

        // THE CHAIN'S PARAMETERS COME FROM THEIR ONE DEFINITION (Jahshaka,
        // PHOTON-READER-1): getCascadeChainParams, the same arrays the pixel pass
        // buffer and the irradiance field's generation job read, because all three run
        // the one cone march. This used to be a second formula set - a scalar
        // 1/smallestRes on all three axes, and a hop weight of the cascades'
        // mMultiplier ratio WITHOUT their baking multipliers - equal to the first only
        // while every volume is cubic and every cascade bakes at the same D_max.
        float4 vctInvResMaxLod[c_maxCascades];
        float4 fromPreviousProbeToNext[c_maxCascades][2];
        getCascadeChainParams( &vctInvResMaxLod[0].x, &fromPreviousProbeToNext[0][0].x );

        {
            const int32 numCascadesI32 = static_cast<int32>( numCascades );
            if( mLightVctBounceInject->getProperty( NumVctCascadesProp ) != numCascadesI32 )
                mLightVctBounceInject->setProperty( NumVctCascadesProp, numCascadesI32 );
        }

        mBounceInvResMaxLodBlock.set( mBounceInvResMaxLod, &vctInvResMaxLod[0].x,
                                      static_cast<uint32>( numCascades * 4u ) );   // (D2: > 4 cascades is > 16)
        if( !mExtraCascades.empty() )
        {
            // (NONDET-1 H5: the values in the lighting's own block - setManualValueEx keeps the pointer, and this
            // function's stack array died at its return while the parameter still named it)
            mBounceFromPreviousProbeToNextBlock.set( mBounceFromPreviousProbeToNext, &fromPreviousProbeToNext[0]->x,
                                                     static_cast<uint32>( ( numCascades - 1u ) * 2u * 4u ) );
        }
        else
        {
            mBounceFromPreviousProbeToNext->setManualValue( 0.0f );
            mBounceFromPreviousProbeToNext->isDirty = false;
        }
        // THE ENVIRONMENT, in radiance (Jahshaka, PHOTON-ENV-1): the voxels hold radiance (PHOTON-7 stage 1: no
        // per-box normalisation to divide the sky by), so an escaping bounce cone adds the sky as it is - IN EVERY PASS
        // (PHOTON-7 stage 4: the separate sky pass is deleted; the sky is a light the feedback converges like a lamp's).
        {
            const float mips = mEnvCube ? float( mEnvCube->getNumMipmaps() ) : 1.0f;
            const float envMips[4] = { 0.0f, 0.0f, 0.0f, mips };
            mBounceEnvMips->setManualValue( envMips, 4u );
            float sh[36];
            for( size_t i = 0u; i < 9u; ++i )
            {
                for( size_t c = 0u; c < 3u; ++c )
                    sh[i * 4u + c] = mEnvSh[i * 3u + c];
                sh[i * 4u + 3u] = 0.0f;
            }
            mBounceEnvShBlock.set( mBounceEnvSh, sh, 36u );   // (D2: nine float4, past setManualValue's 16)
        }
        {
            const uint32 mark[4] = { 1u, mBrickDims[0], mBrickDims[1], mJacobiDoor ? 1u : 0u };   // (w: the Jacobi door)
            mBounceBrickMark->setManualValue( mark, 4u );
        }
        mBounceOrbitSteps->setManualValue( mOrbitStepsDoor );   // (the test door gi.orbitSteps; 0 = the measured r)

        mBounceShaderParams->mParams.swap( mLocalBounceShaderParams );
        mBounceShaderParams->setDirty();

        // THE BINDINGS ARE RE-ASSERTED PER DISPATCH: "VCT/LightVctBounceInject" is found by name, so every
        // PhotonVoxelLighting in the process uses ONE HlmsComputeJob while the bindings belong to whichever
        // instance called setupBounceTextures() last - two live chains would inject one chain's voxels through
        // the other's textures. Re-asserting here makes the bindings belong to the instance DISPATCHING. (The
        // textures no longer move under the job: PHOTON-7 stage 2 replaced the ping-pong swap with a copy-back,
        // so the total, the bounce target and every cascade's volumes keep their identities.) The cost is the
        // slot writes themselves: the unit count is change-guarded, the GLSL unit list is rewritten (cheap, and
        // OpenGL-only), and `false` skips the OpenGL-only samplerblock reference counting.
        setupBounceTextures( false );
        {
            DescriptorSetUav::BufferSlot bufSlot = DescriptorSetUav::BufferSlot::makeEmpty();
            bufSlot.offset = 0u;
            bufSlot.access = ResourceAccess::ReadWrite;
            bufSlot.buffer = mBrickBuffer;
            bufSlot.sizeBytes = mBrickBuffer->getTotalSizeBytes();
            mLightVctBounceInject->_setUavBuffer( 2u, bufSlot );
            bufSlot.access = ResourceAccess::Read;
            bufSlot.buffer = mBrickList;
            bufSlot.sizeBytes = mBrickList->getTotalSizeBytes();
            mLightVctBounceInject->_setUavBuffer( 3u, bufSlot );
            bufSlot.access = ResourceAccess::ReadWrite;
            bufSlot.buffer = mBrickState[mBrickStateCur];
            bufSlot.sizeBytes = mBrickState[mBrickStateCur]->getTotalSizeBytes();
            mLightVctBounceInject->_setUavBuffer( 4u, bufSlot );
        }

        // THE SIDES' GATHER BY TLAS RAYS (PHOTON-7 stage 10, 10-2b): at the ray tier the listed bricks' sides are traced
        // through the TLAS first (rq_voxel_sides.comp, the same list and arguments), and the bounce reads them (U5) in
        // place of its voxel rays; the tracer declining (a wait) is no pass at all (below)
        {
            bool traced = false;
            UavBufferPacked *scratch = sideGather();
            if( mSideTracer && scratch )
            {
                PhotonVoxelSideTrace job;
                job.lighting = this;
                job.list = mBrickList;
                job.args = mBrickArgs;
                job.scratch = scratch;
                job.brickDims[0] = mBrickDims[0];
                job.brickDims[1] = mBrickDims[1];
                job.brickDims[2] = mBrickDims[2];
                job.rays = std::max( mCacheRays, 1u );
                job.reach = mCacheRayShell;
                job.lift = mCacheRayLevelBound;
                job.region = mRegionPasses;   // (the ring's last class: a region rebuild's in-frame pass)
                for( size_t a = 0u; a < 3u; ++a )
                {
                    job.halfSide[a] = mVoxelizer->getHalfSideVox( a );
                    job.halfNrm[a] = mVoxelizer->getHalfNrmVox( a );
                }
                job.halfMark = mVoxelizer->getHalfMarkVox();
                traced = mSideTracer( job ) == 1;
            }
            if( !traced )
            {
                // A WAITING SIDE KEEPS ITS LAST VALUE (NO-RAY-CUT-1 stage 3): the pass has no estimator - no voxel-ray
                // fallback - so it writes nothing (no inject, no copy-back, no mips, no scratch bound) and a later pass
                // traces (the tracer counted the wait: voxelSides.waits)
                mBounceShaderParams->mParams.swap( mLocalBounceShaderParams );
                renderSystem->debugAnnotationPop();
                return false;
            }
            mLightVctBounceInject->setNumUavUnits( 7u );
            {
                DescriptorSetUav::BufferSlot bufSlot = DescriptorSetUav::BufferSlot::makeEmpty();
                bufSlot.offset = 0u;
                bufSlot.access = ResourceAccess::Read;
                bufSlot.buffer = scratch;
                bufSlot.sizeBytes = scratch->getTotalSizeBytes();
                mLightVctBounceInject->_setUavBuffer( 5u, bufSlot );
                // (MATERIAL-SWAP-1 stage 4: the arguments' word [17], the band's a' - the dispatch reads words 0..2)
                bufSlot.access = ResourceAccess::ReadWrite;
                bufSlot.buffer = mBrickArgs;
                bufSlot.sizeBytes = mBrickArgs->getTotalSizeBytes();
                mLightVctBounceInject->_setUavBuffer( 6u, bufSlot );
            }
        }

        // THE ACTIVE BRICKS: the arguments' words 0..2 (8 x the bricks the PRE mode listed).
        HlmsCompute *hlmsCompute = mVoxelizer->getHlmsManager()->getComputeHlms();
        mLightVctBounceInject->setIndirectDispatchBuffer( mBrickArgs, 0u );
        jahshaka::engine::detail::photonDispatch( hlmsCompute, mLightVctBounceInject, renderSystem );
        mLightVctBounceInject->setIndirectDispatchBuffer( 0 );

        // THE COPY-BACK over the same bricks: the target becomes the half store there (VOXEL-R13 stage 2: the six halves of
        // each listed voxel; the identities never change).
        {
            DescriptorSetUav::TextureSlot uavSlot( DescriptorSetUav::TextureSlot::makeEmpty() );
            uavSlot.pixelFormat = jahLightVoxelUavFormat();
            uavSlot.access = ResourceAccess::Read;
            uavSlot.texture = mLightBounce;
            mFeedbackCopyJob->_setUavTexture( 0u, uavSlot );
            uavSlot.access = ResourceAccess::Write;
            uavSlot.texture = mHalfLight;
            mFeedbackCopyJob->_setUavTexture( 1u, uavSlot );
            DescriptorSetUav::BufferSlot bufSlot = DescriptorSetUav::BufferSlot::makeEmpty();
            bufSlot.buffer = mBrickList;
            bufSlot.offset = 0u;
            bufSlot.sizeBytes = mBrickList->getTotalSizeBytes();
            bufSlot.access = ResourceAccess::Read;
            mFeedbackCopyJob->_setUavBuffer( 2u, bufSlot );   // (after the two images)
            mFeedbackCopyJob->setIndirectDispatchBuffer( mBrickArgs, 0u );
            jahshaka::engine::detail::photonDispatch( hlmsCompute, mFeedbackCopyJob, renderSystem );
            mFeedbackCopyJob->setIndirectDispatchBuffer( 0 );
        }

        generateAnisotropicMips( nullptr, nullptr, true );


        mBounceShaderParams->mParams.swap( mLocalBounceShaderParams );

        renderSystem->debugAnnotationPop();
        return true;
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::dispatchFeedback( uint32 mode, const PhotonVoxelLighting *source,
                                                const PhotonFeedbackActivation *activation, const int32 *shift,
                                                const uint32 *select, UavBufferPacked *chain )
    {
        RenderSystem *renderSystem = mVoxelizer->getRenderSystem();
        HlmsCompute *hlmsCompute = mVoxelizer->getHlmsManager()->getComputeHlms();
        HlmsComputeJob *job = mFeedbackJob;
        // THE BINDINGS (the job is shared by name): this cascade's state, mask, list and arguments read-write; the
        // source's list, state and arguments (ACCUM from an OUTER cascade) and the state before a SHIFT read-only. A
        // slot a mode does not read is bound to this cascade's OTHER state buffer (a distinct buffer, read-only), never
        // to one already bound read-write.
        UavBufferPacked *other = mBrickState[mBrickStateCur ^ 1u];
        const bool outer = mode == 3u && source && source != this;
        UavBufferPacked *slots[8] = { mBrickState[mBrickStateCur],
                                      mBrickBuffer,
                                      mBrickList,
                                      mBrickArgs,
                                      outer ? source->mBrickList : other,
                                      outer ? source->mBrickState[source->mBrickStateCur] : other,
                                      outer ? source->mBrickArgs : other,
                                      other };
        for( uint8 k = 0u; k < 8u; ++k )
        {
            DescriptorSetUav::BufferSlot bufSlot = DescriptorSetUav::BufferSlot::makeEmpty();
            bufSlot.buffer = slots[k];
            bufSlot.offset = 0u;
            bufSlot.sizeBytes = slots[k]->getTotalSizeBytes();
            bufSlot.access = k < 4u ? ResourceAccess::ReadWrite : ResourceAccess::Read;
            job->_setUavBuffer( k, bufSlot );
        }
        // ...and the chain's words (HIST and SELECT: the innermost cascade's; any other mode: this volume's own).
        {
            UavBufferPacked *words = ( mode == 5u || mode == 7u ) && chain ? chain : mFbChain;
            DescriptorSetUav::BufferSlot bufSlot = DescriptorSetUav::BufferSlot::makeEmpty();
            bufSlot.buffer = words;
            bufSlot.offset = 0u;
            bufSlot.sizeBytes = words->getTotalSizeBytes();
            bufSlot.access = ResourceAccess::ReadWrite;
            job->_setUavBuffer( 8u, bufSlot );
        }
        // THE PARAMETERS, written whole per dispatch (PhotonVoxelScroll::copyBox's rule).
        const uint32 dims[4] = { mBrickDims[0], mBrickDims[1], mBrickDims[2], mode };
        uint32 flags[4] = { 0u, 0u, 0u, 0u };
        uint32 boxLo[4u * PhotonFeedbackActivation::kMaxBoxes] = {};
        uint32 boxHi[4u * PhotonFeedbackActivation::kMaxBoxes] = {};
        if( activation )
        {
            flags[0] = activation->all ? 1u : 0u;
            flags[1] = std::min( activation->numBoxes, PhotonFeedbackActivation::kMaxBoxes );
            for( uint32 b = 0u; b < flags[1]; ++b )
            {
                for( int a = 0; a < 3; ++a )
                {
                    boxLo[4u * b + a] = activation->lo[b][a];
                    boxHi[4u * b + a] = activation->hi[b][a];
                }
                boxLo[4u * b + 3u] = ( activation->freshBoxes >> b ) & 1u;   // (a material swap's box: fresh bricks)
            }
        }
        // (ACCUM counts every brick of every source: a side's TLAS hit reads its level by its distance to the camera
        // (10-2e) - a coarser cascade inside this box past this one's level radius, a finer one inside its own)
        flags[3] = mode == 3u && !outer ? 1u : 0u;
        if( mode == 6u && select )
        {
            flags[3] = select[0];   // REGION: list the bricks (else the fold alone)
            flags[2] = select[1];   // ...the frame's first region call (the stop reset)
        }
        if( ( mode == 5u || mode == 7u ) && select )
        {
            flags[0] = select[0];   // the frame's first call of the mode (HIST: the histogram's zero; SELECT: the pool's cut)
            flags[1] = select[1];   // the chain's POOL, brick-passes
            flags[3] = select[2];   // this cascade's FLOOR: the passes it selects whatever the pool holds (lightWorkFrames' law)
        }
        const PhotonVoxelLighting *src = source ? source : this;
        const Vector3 selfOrigin = mVoxelizer->getVoxelOrigin();
        const Vector3 srcOrigin = src->mVoxelizer->getVoxelOrigin();
        const float self4[4] = { float( selfOrigin.x ), float( selfOrigin.y ), float( selfOrigin.z ),
                                 8.0f * float( mVoxelizer->getVoxelCellSize().x ) };
        const float src4[4] = { float( srcOrigin.x ), float( srcOrigin.y ), float( srcOrigin.z ),
                                8.0f * float( src->mVoxelizer->getVoxelCellSize().x ) };
        const uint32 srcDims[4] = { src->mBrickDims[0], src->mBrickDims[1], src->mBrickDims[2],
                                    ( mode == 5u || mode == 7u || mode == 3u ) && mCarriedRouteDoor ? 1u : 0u };
        const int32 shift4[4] = { shift ? shift[0] : 0, shift ? shift[1] : 0, shift ? shift[2] : 0, 0 };
        ShaderParams::Param pDims, pFlags, pLo, pHi, pSelf, pSrc, pSrcDims, pShift;
        pDims.name = "fbDims";
        pFlags.name = "fbFlags";
        pLo.name = "fbBoxLo";
        pHi.name = "fbBoxHi";
        pSelf.name = "fbSelf";
        pSrc.name = "fbSrc";
        pSrcDims.name = "fbSrcDims";
        pShift.name = "fbShift";
        pDims.setManualValue( dims, 4u );
        pFlags.setManualValue( flags, 4u );
        {   // (D2: sixteen boxes, past setManualValue's 16 values; the job is shared - its blocks are the process's)
            SharedParamBlocks &blocks = sharedParamBlocks( mVoxelizer->getHlmsManager() );
            blocks.fbBoxLo.set( &pLo, boxLo, 4u * PhotonFeedbackActivation::kMaxBoxes );
            blocks.fbBoxHi.set( &pHi, boxHi, 4u * PhotonFeedbackActivation::kMaxBoxes );
        }
        pSelf.setManualValue( self4, 4u );
        pSrc.setManualValue( src4, 4u );
        pSrcDims.setManualValue( srcDims, 4u );
        pShift.setManualValue( shift4, 4u );
        ShaderParams &params = job->getShaderParams( "default" );
        params.mParams.clear();
        for( const ShaderParams::Param *p : { &pDims, &pFlags, &pLo, &pHi, &pSelf, &pSrc, &pSrcDims, &pShift } )
            params.mParams.push_back( *p );
        params.setDirty();
        // ONE THREAD A BRICK, 64 a group along x - but HIST, SELECT and REGION, ONE workgroup (their counts and scans walk
        // the bricks in order).
        const uint32 bricks = mBrickDims[0] * mBrickDims[1] * mBrickDims[2];
        job->setNumThreadGroupsBasedOn( HlmsComputeJob::ThreadGroupsBasedOnNothing, 0u, 1u, 1u, 1u );
        job->setNumThreadGroups( mode == 5u || mode == 6u || mode == 7u ? 1u : std::max( 1u, ( bricks + 63u ) / 64u ), 1u,
                                 1u );
        jahshaka::engine::detail::photonDispatch( hlmsCompute, job, renderSystem );
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::beginLightFrame()
    {
        ensureBrickMask();
        // ONCE AN ENGINE FRAME (PHOTON-7 stage 4's read R2): the host's frame (setLightFrame), never the VaoManager's -
        // a texture wait inside a frame (the voxeliser's waitForData) advances that count, and a second CLEAR between a
        // cascade's injection and its feedback pass erased the bricks whose direct term changed.
        if( mLightFrame == mBrickClearFrame )
            return;
        mBrickClearFrame = mLightFrame;
        ++mBrickUpdates;
        dispatchFeedback( 0u );   // CLEAR: this frame's mask and arguments
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::feedbackActivate( const PhotonFeedbackActivation &activation, PhotonVoxelLighting *chain,
                                                bool first, uint32 pool, uint32 floor )
    {
        beginLightFrame();
        dispatchFeedback( 1u, nullptr, &activation );   // PRE: the activations
        PhotonVoxelLighting *owner = chain ? chain : this;
        owner->ensureBrickMask();
        const uint32 hist[3] = { first ? 1u : 0u, pool, floor };
        dispatchFeedback( 7u, nullptr, nullptr, nullptr, hist, owner->mFbChain );   // HIST: the bins past its floor
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::feedbackSelect( PhotonVoxelLighting *chain, bool first, uint32 pool, uint32 floor )
    {
        PhotonVoxelLighting *owner = chain ? chain : this;
        mFeedbackChain = owner;   // PHOTON-7 stage 7: its sides' gather is the one this frame's pass writes
        const uint32 select[3] = { first ? 1u : 0u, pool, floor };
        dispatchFeedback( 5u, nullptr, nullptr, nullptr, select, owner->mFbChain );   // SELECT: the list, budgeted
    }
    //-------------------------------------------------------------------------
    bool PhotonVoxelLighting::feedbackRun()
    {
        return runFeedbackPass();
    }
    //-------------------------------------------------------------------------
    int PhotonVoxelLighting::judgeHalfMarks( const uint32 cellLo[3], const uint32 cellHi[3] )
    {
        TextureGpu *mark = mVoxelizer->getHalfMarkVox();
        if( !mSideTracer || !mark )
            return 0;
        PhotonVoxelSideTrace job;
        job.lighting = this;
        job.judge = true;
        const uint32 res[3] = { mark->getWidth(), mark->getHeight(), mark->getDepthOrSlices() };
        for( size_t a = 0u; a < 3u; ++a )
        {
            job.judgeLo[a] = std::min( cellLo[a], res[a] ) / 8u;
            job.judgeHi[a] = ( std::min( cellHi[a], res[a] ) + 7u ) / 8u;
            job.brickDims[a] = ( res[a] + 7u ) / 8u;
            if( job.judgeHi[a] <= job.judgeLo[a] )
                return 1;   // (no cell: nothing to judge)
        }
        job.reach = mCacheRayShell;
        job.lift = mCacheRayLevelBound;
        for( size_t a = 0u; a < 3u; ++a )
        {
            job.halfSide[a] = mVoxelizer->getHalfSideVox( a );
            job.halfNrm[a] = mVoxelizer->getHalfNrmVox( a );
        }
        job.halfMark = mark;
        return mSideTracer( job );
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::feedbackRegionPasses( const PhotonFeedbackActivation &boxes, uint32 passes,
                                                    PhotonVoxelLighting *chain )
    {
        if( !boxes.numBoxes || !passes )
            return;
        beginLightFrame();
        PhotonVoxelLighting *owner = chain ? chain : this;
        mFeedbackChain = owner;   // the sides' gather this frame's passes write
        owner->ensureBrickMask();
        const uint32 first[4] = { 1u, 1u, 0u, 0u }, list[4] = { 1u, 0u, 0u, 0u }, fold[4] = { 0u, 0u, 0u, 0u };
        bool traced = true;
        for( uint32 p = 0u; p < passes; ++p )
        {
            // REGION: the last pass folded, the bricks listed - none once the last pass moved the region by under a
            // code (its own convergence, on the device: the remaining passes are indirect over no brick). A pass that
            // WAITED wrote no move (it keeps the store's last value), so REGION is not called after it: its zero move
            // would read as converged and stop the region before a traced pass (NO-RAY-CUT-1 stage 3) - the next pass
            // runs over the same list.
            if( traced )
                dispatchFeedback( 6u, nullptr, &boxes, nullptr, p == 0u ? first : list );
            mRegionPasses = true;
            traced = runFeedbackPass();
            mRegionPasses = false;
        }
        if( traced )
            dispatchFeedback( 6u, nullptr, &boxes, nullptr, fold );   // REGION: the last pass folded
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::ensureSideGather( uint32 bricks )
    {
        // THE CHAIN'S SIDE-GATHER SCRATCH (PHOTON-7 stage 10, 10-2b): a row a listed brick, 6144 words
        // (512 voxels x 6 HALVES x two packHalf2x16 words - VOXEL-R13 stage 1: each half gathers from its own faces);
        // grown, never shrunk, before the selections
        bricks = std::max( bricks, 1u );
        if( mSideGather && mSideGatherBricks >= bricks )
            return;
        VaoManager *vaoManager = mVoxelizer->getRenderSystem()->getVaoManager();
        if( mSideGather )
            vaoManager->destroyUavBuffer( mSideGather );
        mSideGather = vaoManager->createUavBuffer( size_t( bricks ) * 6144u, sizeof( uint32 ), 0, nullptr, false );
        mSideGatherBricks = bricks;
    }
    //-------------------------------------------------------------------------
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::feedbackAccumulate( const PhotonVoxelLighting *source )
    {
        if( !source || !source->mBrickArgs || !mBrickBuffer )
            return;
        dispatchFeedback( 3u, source );
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::feedbackEnd( uint64 frame )
    {
        dispatchFeedback( 2u );   // POST: the stop and resume rules
        // THE COUNTS, read back without a wait (a ring; a frame whose reading finds every slot in flight is not read -
        // a later one answers for it: the counts after a frame are the state's, cumulative in the host's books).
        FeedbackTicket &r = mFeedbackReadings[mFeedbackNextIssue];
        if( !r.ticket.get() )
        {
            r.ticket = mBrickArgs->readRequest( 0u, kFbArgWords, /*accurateTracking=*/false );
            r.frame = frame;
            mFeedbackNextIssue = ( mFeedbackNextIssue + 1u ) % kFeedbackReadingSlots;
        }
        requestBrickReading();   // the frame's mask (stage 3's door)
    }
    //-------------------------------------------------------------------------
    bool PhotonVoxelLighting::takeFeedbackReading( PhotonFeedbackReading &out, uint64 frame )
    {
        // TAKEN AT A FIXED LAG, NEVER "WHEN IT LANDED" (gi.walk L1/L2, PHOTON-7 stage 4): the host DECIDES on a reading
        // (a cascade still owes passes; the chain's rest is counted and moves the lighting serial), and a
        // reading polled for landing arrives 1 to 4 frames after its frame depending on the GPU's pace - so the rest fell
        // on a different frame in another process. A reading is taken exactly when the HOST'S frame is past its own by the
        // dynamic buffer multiplier (PHOTON-7 stage 4's read R2: the engine's frame, never the VaoManager's count, which a
        // texture wait advances mid-frame - a lag fixed in time, not in frames). Every engine frame advances the
        // VaoManager at least once, so its fence is waited by then (the map's own fence, never a stall).
        FeedbackTicket &r = mFeedbackReadings[mFeedbackNextTake];
        if( !r.ticket.get() )
            return false;
        VaoManager *vao = mVoxelizer->getRenderSystem()->getVaoManager();
        if( frame < r.frame || frame - r.frame <= vao->getDynamicBufferMultiplier() )
            return false;
        const uint32 *w = static_cast<const uint32 *>( r.ticket->map() );
        out.frame = r.frame;
        out.ran = w[8];
        out.activeAfter = w[12];
        out.stops = w[13];
        out.resumes = w[14];
        out.saturated = w[15];
        out.onPrior = w[10];
        out.carried = w[9] > w[8] ? w[9] - w[8] : 0u;
        out.regionPasses = w[3];   // (PHOTON-7 8A: the region rebuilds' own passes this frame, their convergence's count)
        out.refused = w[16];
        {
            float a = 0.0f;
            std::memcpy( &a, &w[17], sizeof( a ) );
            out.bandPrior = a;
        }
        r.ticket->unmap();
        r.ticket.reset();
        mFeedbackNextTake = ( mFeedbackNextTake + 1u ) % kFeedbackReadingSlots;
        return true;
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::shiftBrickState( const int32 shift[3] )
    {
        ensureBrickMask();
        // SHIFT reads the current state (bound as the "other" slot after the swap) and writes the new one.
        mBrickStateCur ^= 1u;
        dispatchFeedback( 4u, nullptr, nullptr, shift );
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::resetBrickState()
    {
        ensureBrickMask();
        // (PHOTON-7 stage 5, 5-4: every brick CLEARED - a whole injection's old store words are not this world point's:
        // PhotonBrickFeedback_cs.glsl's bit 10)
        std::vector<uint32> zeros( size_t( kFbWords ) * getNumBricks(), 0u );
        for( size_t b = 0; b < zeros.size(); b += kFbWords )
            zeros[b] = 1024u;
        for( UavBufferPacked *b : mBrickState )
            b->upload( zeros.data(), 0u, zeros.size() );
        // (...and the band's a': a whole build starts its operator bound again - args [17])
        const uint32 noPrior = 0u;
        mBrickArgs->upload( &noPrior, 17u, 1u );
        mVoxelizer->getRenderSystem()->endCopyEncoder();
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::reserveExtraCascades( size_t numExtraCascades )
    {
        mExtraCascades.reserve( numExtraCascades );
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::addCascade( PhotonVoxelLighting *cascade )
    {
        mExtraCascades.push_back( cascade );

        // THE CHAIN DECIDES HOW MANY TEXTURES THE BOUNCE SHADER DECLARES, so the job has
        // to be told the moment the chain grows. runFeedbackPass() sets
        // hlms_num_vct_cascades from mExtraCascades.size() + 1 on every injection, and
        // the generated compute shader declares one light-voxel texture per cascade
        // (four with anisotropy) — but the job's TEXTURE UNIT COUNT and its bindings are
        // only ever derived in setupBounceTextures(), which setAllowMultipleBounces()
        // calls. Add a cascade
        // after enabling bounces and the shader asks for ogre_t6 while the root layout
        // still has six units: "'ogre_t6': unrecognized layout identifier", the compute
        // program fails to compile, and the whole PhotonVoxelLighting arm renders no GI at all
        // with nothing but that one log line to say so.
        //
        // Nothing documents an order for these two calls (PhotonVoxelLighting's header does not),
        // and upstream's own VctCascadedVoxelizer (not in this fork) chained BEFORE it enabled
        // bounces, which is why upstream never meets this. Now either order works.
        if( getAllowMultipleBounces() )
            setupBounceTextures();
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::setAllowMultipleBounces( bool bAllowMultipleBounces )
    {
        if( getAllowMultipleBounces() == bAllowMultipleBounces )
            return;

        TextureGpuManager *textureManager = mVoxelizer->getTextureGpuManager();
        if( bAllowMultipleBounces )
        {
            // JAHSHAKA fork ae2ed529f+155a56bf8 (was 0080): not Reinterpretable -- see createTextures (and ManualTexture).
            const uint32 texFlags = TextureFlags::ManualTexture | TextureFlags::Uav;

            char tmpBuffer[128];
            LwString texName( LwString::FromEmptyPointer( tmpBuffer, sizeof( tmpBuffer ) ) );
            texName.a( "VctLightingBounce/Id", getId() );
            TextureGpu *texture = textureManager->createTexture(
                texName.c_str(), GpuPageOutStrategy::Discard, texFlags, TextureTypes::Type3D );

            // VOXEL-R13 stage 2: THE PASS'S TARGET in the half store's layout (copied back over the listed bricks)
            texture->setResolution( mHalfLight->getWidth(), mHalfLight->getHeight(), mHalfLight->getDepth() );
            texture->setNumMipmaps( 1u );
            texture->setPixelFormat( jahLightVoxelFormat() );  // JAHSHAKA fork ae2ed529f+155a56bf8 (was 0080)
            texture->scheduleTransitionTo( GpuResidency::Resident );
            mLightBounce = texture;

            // Jahshaka (CONTACT-OCCLUSION-1): THE DIRECT STORES ARE FLOAT: D is radiance, above 1 wherever a lamp or an
            // emissive surface is brighter. Born and buried with the bounce: the directional level 0's direct part per
            // axis and (VOXEL-R13) the half store's direct terms - the bounce's fixed point per half, a delta's old term.
            for( uint8 i = 0u; i < 3u; ++i )
            {
                texName.clear();
                texName.a( "VctLightingDirectDir", i, "/Id", getId() );
                TextureGpu *t = textureManager->createTexture(
                    texName.c_str(), GpuPageOutStrategy::Discard,
                    TextureFlags::ManualTexture | TextureFlags::Uav, TextureTypes::Type3D );
                t->setResolution( mLightVoxel[1]->getWidth(), mLightVoxel[1]->getHeight(),
                                  mLightVoxel[1]->getDepth() );
                // (level 0 alone: a hit reads the store's bounce part as T - D at its own level-0 half - BISTRO-REST-1)
                t->setNumMipmaps( 1u );
                t->setPixelFormat( jahLightVoxelFormat() );
                t->scheduleTransitionTo( GpuResidency::Resident );
                mLightDirectDir[i] = t;
            }
            // VOXEL-R13: the half store's direct terms, born with the bounce
            texName.clear();
            texName.a( "VctLightingHalfDirect/Id", getId() );
            mHalfDirect = textureManager->createTexture( texName.c_str(), GpuPageOutStrategy::Discard,
                                                         TextureFlags::ManualTexture | TextureFlags::Uav,
                                                         TextureTypes::Type3D );
            mHalfDirect->setResolution( mHalfLight->getWidth(), mHalfLight->getHeight(), mHalfLight->getDepth() );
            mHalfDirect->setNumMipmaps( 1u );
            mHalfDirect->setPixelFormat( jahLightVoxelFormat() );
            mHalfDirect->scheduleTransitionTo( GpuResidency::Resident );
            mLightVoxel[halfDirectIndex()] = mHalfDirect;

            // POOLED (BUGS-6 stage 3): the step-0 job of this size, its textures bound per dispatch.
            MipStepKey key;
            key.width = mLightVoxel[1]->getWidth();
            key.height = mLightVoxel[1]->getHeight();
            key.depth = mLightVoxel[1]->getDepth();
            key.format = jahLightVoxelUavFormat();
            key.step = 0u;
            bool isNew = false;
            mAnisoGeneratorStep0 = pooledMipStep( mVoxelizer->getHlmsManager(), "VCT/AnisotropicMipStep0", key,
                                                  isNew );
            // THE COMMIT'S COUNTER (PHOTON-7 stage 2, the work law's door): four words, cumulative, created zeroed;
            // read back by a buffer read request (a routed copy: legal inside the GI's compute region).
            if( !mCommitCountBuf )
            {
                const uint32 zeros[4] = { 0u, 0u, 0u, 0u };
                mCommitCountBuf = mVoxelizer->getRenderSystem()->getVaoManager()->createUavBuffer(
                    4u, sizeof( uint32 ), 0, const_cast<uint32 *>( zeros ), false );
                mCommitTicket.reset();
                mCommitDownloadOwed = false;
                memset( mCommitSeen, 0, sizeof( mCommitSeen ) );
            }
            if( isNew )
            {
                ShaderParams *shaderParams = &mAnisoGeneratorStep0->getShaderParams( "default" );
                shaderParams->findParameter( "higherMipHalfWidth" )->setManualValue(
                    static_cast<int32>( mLightVoxel[1]->getWidth() >> 1u ) );
                shaderParams->setDirty();
            }
        }
        else
        {
            if( mLightBounce )   // (NONDET-1 H6: guarded only by getAllowMultipleBounces() before)
                textureManager->destroyTexture( mLightBounce );
            mLightBounce = 0;
            for( uint8 i = 0u; i < 3u; ++i )
            {
                if( mLightDirectDir[i] )
                {
                    textureManager->destroyTexture( mLightDirectDir[i] );
                    mLightDirectDir[i] = 0;
                }
            }
            if( mHalfDirect )
            {
                textureManager->destroyTexture( mHalfDirect );
                mHalfDirect = nullptr;
            }
            mLightVoxel[halfDirectIndex()] = mHalfLight;
            mAnisoGeneratorStep0 = 0;   // the pool's (BUGS-6 stage 3): let go of, never destroyed
            mCommitTicket.reset();
            mCommitDownloadOwed = false;
            if( mCommitCountBuf )
            {
                mVoxelizer->getRenderSystem()->getVaoManager()->destroyUavBuffer( mCommitCountBuf );
                mCommitCountBuf = nullptr;
            }
        }

        if( mLightVctBounceInject )
        {
            mLightVctBounceInject->setNumTexUnits( 8u );  // + the coverage and the position
        }

        if( bAllowMultipleBounces )
            setupBounceTextures();
        else
            setupGlslTextureUnits();
    }
    //-------------------------------------------------------------------------
    bool PhotonVoxelLighting::getAllowMultipleBounces() const { return mLightBounce != 0; }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::chainMarchParams( float *chainOrigin, float *chainRes ) const
    {
        const uint32 chainLength = getChainLength();
        const Vector3 selfOrigin = mVoxelizer->getVoxelOrigin();
        // THE SHELLS: D_j, the sum of 8 cells of every cascade of the WORLD's chain up to j, from the march's start -
        // the chain's own cells (setChainIndex), never this cascade's for the entries inside it (stage 1's read F1:
        // Epic c1 marched 2.5 / 6.25 m for 1.875 / 5.625, c2 11.25 for 5.625).
        OGRE_ASSERT_LOW( mChainCells.size() == chainLength );
        double shellEnd = 0.0;
        for( uint32 j = 0u; j < chainLength && j < c_maxCascades; ++j )
        {
            const PhotonVoxelLighting *cj = getChainCascade( j );
            const Vector3 cell = cj->mVoxelizer->getVoxelCellSize();
            const Vector3 res = cj->mVoxelizer->getVoxelResolution();
            // (an inner entry is this cascade's own: bound and described, never marched)
            const Vector3 rel = cj->mVoxelizer->getVoxelOrigin() - selfOrigin;
            chainOrigin[4u * j + 0u] = static_cast<float>( rel.x );
            chainOrigin[4u * j + 1u] = static_cast<float>( rel.y );
            chainOrigin[4u * j + 2u] = static_cast<float>( rel.z );
            chainOrigin[4u * j + 3u] = static_cast<float>( cell.x );
            chainRes[4u * j + 0u] = static_cast<float>( res.x );
            chainRes[4u * j + 1u] = static_cast<float>( res.y );
            chainRes[4u * j + 2u] = static_cast<float>( res.z );
            shellEnd += 8.0 * double( j < mChainCells.size() ? mChainCells[j] : cell.x );
            chainRes[4u * j + 3u] = j + 1u < chainLength ? static_cast<float>( shellEnd ) : 1e30f;
        }
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::update( SceneManager *sceneManager, uint32 _lightMask )
    {
        checkTextures();

        // THE BRICK MASK STARTS EMPTY ONCE A FRAME (PHOTON-7 stages 3 and 4): the frame's changes - this injection's,
        // any other of the frame's, and the feedback pass's after them.
        beginLightFrame();
        {
            const uint32 dims[4] = { mBrickDims[0], mBrickDims[1], mBrickDims[2], 0u };
            mInjectBrickDims->setManualValue( dims, 4u );
        }

        RenderSystem *renderSystem = mVoxelizer->getRenderSystem();

        renderSystem->debugAnnotationPush( "VctLighting Update" );

        mLightInjectionJob->setConstBuffer( 0, mLightsConstBuffer );
        // METAL-BOUNCE-1: the lobe's integrals, the engine's one table (PhotonSpecularAlbedoBuffer.h).
        mLightInjectionJob->setConstBuffer( 1, PhotonSpecularAlbedo::constBuffer( renderSystem->getVaoManager() ) );

        DescriptorSetTexture2::TextureSlot texSlot( DescriptorSetTexture2::TextureSlot::makeEmpty() );
        texSlot.texture = mVoxelizer->getAlbedoVox();
        mLightInjectionJob->setTexture( 0, texSlot );
        texSlot.texture = mVoxelizer->getEmissiveVox();
        mLightInjectionJob->setTexture( 1, texSlot );
        // (METAL-BOUNCE-1) The metal at unit 2; (JUNCTION-NORMAL-1) the emissive factor per half at 3 (+a) and 4 (-a).
        texSlot.texture = mVoxelizer->getMetalVox();
        mLightInjectionJob->setTexture( 2u, texSlot );
        for( uint8 h = 0u; h < 2u; ++h )
        {
            texSlot.texture = mVoxelizer->getEmitVox( h );
            mLightInjectionJob->setTexture( uint8( 3u + h ), texSlot );
        }
        // Jahshaka (PHOTON-7 stage 1, L1: LIGHT IS A WORLD FUNCTION): THE CHAIN'S GEOMETRY - every cascade's coverage per
        // half-axis (+a, -a) and surface position per half, four arrays of the chain's length from unit 6
        // (LightInjection_cs.glsl): the shadow march runs from this cascade's entry through every cascade outside it on
        // fixed shells. The entries inside this cascade are bound to its own volumes (never read: one permutation per
        // chain length, the job's unit count fixed for every cascade of a chain). The property and the unit count are
        // change-guarded - setNumTexUnits voids the PSO hash whatever it is told; the cloud field (OgreScene::
        // bindCloudInjection, run before this) holds the unit after the chain when it is on.
        const uint32 chainLength = getChainLength();
        {
            const int32 n = static_cast<int32>( chainLength );
            if( mLightInjectionJob->getProperty( NumVctCascadesProp ) != n )
                mLightInjectionJob->setProperty( NumVctCascadesProp, n );
            const uint8 units = static_cast<uint8>(
                injectionTexUnits() + ( mLightInjectionJob->getProperty( "jah_cloud_shadow" ) != 0 ? 1u : 0u ) );
            if( mLightInjectionJob->getNumTexUnits() != units )
                mLightInjectionJob->setNumTexUnits( units );
        }
        // (bound once the job holds the units: setNumTexUnits above)
        // VOXEL-R13: the halves' own faces - where they lie across their axis (5..7) and their normal (8..10)
        for( uint8 a = 0u; a < 3u; ++a )
        {
            texSlot.texture = mVoxelizer->getHalfSideVox( a );
            mLightInjectionJob->setTexture( uint8( 5u + a ), texSlot );
            texSlot.texture = mVoxelizer->getHalfNrmVox( a );
            mLightInjectionJob->setTexture( uint8( 8u + a ), texSlot );
        }
        // GATHER-TRUTH-1 stage 1: the hidden halves' mark (11) - a marked half's two stores stay zero through the relight
        texSlot.texture = mVoxelizer->getHalfMarkVox();
        mLightInjectionJob->setTexture( 11u, texSlot );
        float chainOrigin[4u * c_maxCascades] = {};
        float chainRes[4u * c_maxCascades] = {};
        {
            OGRE_ASSERT_LOW( chainLength <= c_maxCascades );
            chainMarchParams( chainOrigin, chainRes );
            mLastShellEnds.clear();
            for( uint32 j = 0u; j + 1u < chainLength && j < c_maxCascades; ++j )
                mLastShellEnds.push_back( chainRes[4u * j + 3u] );
            for( uint32 j = 0u; j < chainLength && j < c_maxCascades; ++j )
            {
                const PhotonVoxelLighting *cj = getChainCascade( j );
                for( uint32 k = 0u; k < 4u; ++k )
                {
                    const uint32 h = k & 1u;
                    texSlot.texture = k >= 2u ? cj->mVoxelizer->getPositionVox( h ) : cj->mVoxelizer->getCoverageVox( h );
                    mLightInjectionJob->setTexture( static_cast<uint8>( kInjectChainUnit + k * chainLength + j ), texSlot );
                }
                // (PHOTON-7 stage 5, 5-4) ...and THE HALF STORE's DIRECT TERMS (VOXEL-R13) - the cleared voxels' move
                // reference (LightInjection_piece_cs.any): an outer cascade's own (its half store where it keeps no direct
                // terms); this cascade's entry and the ones inside it are never read, and bound to the coverage.
                TextureGpu *ref = 0;
                if( j > mChainIndex )
                    ref = cj->mHalfDirect ? cj->mHalfDirect : cj->mHalfLight;
                texSlot.texture = ref ? ref : cj->mVoxelizer->getCoverageVox( 0u );
                mLightInjectionJob->setTexture( static_cast<uint8>( kInjectChainUnit + 4u * chainLength + j ), texSlot );
            }
        }
        mInjectChainSelf->setManualValue( mChainIndex );
        {   // (D2: a chain over 4 cascades is past setManualValue's 16 values; the job is shared)
            SharedParamBlocks &blocks = sharedParamBlocks( mVoxelizer->getHlmsManager() );
            blocks.chainOrigin.set( mInjectChainOrigin, chainOrigin, 4u * chainLength );
            blocks.chainRes.set( mInjectChainRes, chainRes, 4u * chainLength );
        }

        const bool delta = mCommit.on && mCommit.light.delta && mHalfDirect && mCommitCountBuf;
        bindInjectionUavs( delta );
        {
            int32 keepLo[4] = { 0, 0, 0, 0 }, keepHi[4] = { 0, 0, 0, 0 };
            if( delta )
            {
                for( int a = 0; a < 3; ++a )
                {
                    keepLo[a] = int32( mCommit.light.keepLo[a] );
                    keepHi[a] = int32( mCommit.light.keepHi[a] );
                }
            }
            mInjectKeepLo->setManualValue( keepLo, 4u );
            mInjectKeepHi->setManualValue( keepHi, 4u );
        }
        mInjectHigherMipHalfWidth->setManualValue( static_cast<int32>( mLightVoxel[1]->getWidth() >> 1u ) );

        const Vector3 voxelOrigin = mVoxelizer->getVoxelOrigin();
        const Vector3 invVoxelRes = 1.0f / mVoxelizer->getVoxelResolution();
        const Vector3 cascadeSize = mVoxelizer->getVoxelSize();

        PhotonShaderVoxelLight *RESTRICT_ALIAS vctLight = reinterpret_cast<PhotonShaderVoxelLight *>(
            mLightsConstBuffer->map( 0, mLightsConstBuffer->getNumElements() ) );
        // THE CASCADE'S LIGHTS (P1C-LIGHT-LIST; PHOTON-7 stage 1, L1): the scene's one light list (SceneLightList.h)
        // range-culled against this cascade's box - a point, spot or area light whose range sphere misses it lights
        // none of its voxels (the falloff is zero past the range), so it takes no slot and costs no march - IN THE
        // LIST'S ONE ORDER (peak intensity x range^2, directional first, then the id), up to the kLightSlots the buffer
        // holds; and each VOXEL is lit by the FIRST mLightBudget of them that reach IT (LightInjection's per-voxel
        // count: lightBudgetFor, 16 at 128^3, 128 at 64^3), so which lights a voxel holds is a function of the world
        // point, never of where the box stands (the per-box rank by the irradiance delivered to the box is deleted).
        // The lights over the slots are counted (getLastLightsOverBudget, GiStatus) and logged, never dropped silently.
        jahshaka::engine::SceneLightList::Consumer consumer;
        consumer.boxMin = voxelOrigin;
        consumer.boxMax = voxelOrigin + cascadeSize;
        const Vector3 res = mVoxelizer->getVoxelResolution();
        mLightBudget = lightBudgetFor( static_cast<uint32>( res.x * res.y * res.z ) );
        consumer.budget = kLightSlots;
        consumer.lightMask = _lightMask;
        jahshaka::engine::sceneLightListOf( sceneManager ).select( sceneManager, consumer, mSelection );

        uint32 numCollectedLights = 0;
        for( Light *light : mSelection.lights )
        {
            addLight( vctLight, light, voxelOrigin );
            ++vctLight;
            ++numCollectedLights;
        }
        mLastLightsInRange = mSelection.inRange;
        mLastLightsInjected = numCollectedLights;
        mLastLightsOverBudget = mSelection.overBudget;
        mLightsInRangeMax = std::max( mLightsInRangeMax, mSelection.inRange );
        if( mSelection.inRange > kLightSlots )
            ++mInjectionsOverSlots;   // THE BOX OVER ITS LIGHT SLOTS (the read's F4): counted, never silent
        if( mSelection.overBudget && !mOverBudgetLogged )
        {
            mOverBudgetLogged = true;
            LogManager::getSingleton().logMessage(
                "Jahshaka GI: " + StringConverter::toString( mSelection.overBudget ) + " of the " +
                StringConverter::toString( mSelection.inRange ) +
                " lights in range of a voxel cascade are over its " +
                StringConverter::toString( kLightSlots ) +
                " light slots (the last of the scene's light order; GiStatus::cascades[].lightsOverBudget)" );
        }

        mLightsConstBuffer->unmap( UO_KEEP_PERSISTENT );

        // THE STORE HOLDS RADIANCE (PHOTON-7 stage 1, L1): a voxel's value is the surface's outgoing radiance, the same
        // at every placement - upstream's per-box normalisation k = pi / D_max (the brightest light in range of the BOX)
        // made the bytes depend on which lights the box held (a lamp of 8 in range at one placement: every voxel 8x),
        // and is DELETED with every multiply and divide by it (the injection's, the pixel's decode, the hop's unit
        // conversion, the bounce's and the field's environment rescales, the cards', the ray tier's). The float store
        // holds it with headroom (Bistro Interior, cascade 0 at a lamp of 8: the direct term's peak 229.1, 286x under
        // the RGBA16F ceiling); a lamp too small for the ceiling is held at its floor radius (addLight).

        const Vector3 voxelCellSize( mVoxelizer->getVoxelCellSize() );

        mNumLights->setManualValue( numCollectedLights );
        mLightsPerVoxel->setManualValue( mLightBudget );
        if( mAreaStrata )
            mAreaStrata->setManualValue( mAreaStrataValue );
        mVoxelCellSize->setManualValue( voxelCellSize );
        mInvVoxelResolution->setManualValue( invVoxelRes );
        mShaderParams->setDirty();

        renderSystem->endCopyEncoder();

        HlmsCompute *hlmsCompute = mVoxelizer->getHlmsManager()->getComputeHlms();
        {
            const InjectionPhase phase( mPhaseListener, Phase::Direct );
            // THE CELLS LIT (PHOTON-7 stage 2): a commit's boxes (the faces its shift moved), else the whole volume.
            // The groups are set by hand for every dispatch (the job is shared by name).
            const uint32 res[3] = { mLightVoxel[1]->getWidth(), mLightVoxel[1]->getHeight() * 2u,
                                    mLightVoxel[1]->getDepth() * 2u };
            const uint32 boxes = delta ? std::min( mCommit.light.numInjectBoxes, PhotonCommitLight::kMaxInjectBoxes ) : 0u;
            // THE UNION (PHOTON-7 stage 4's read R4): every box of the injection, so a dispatch skips the 4^3 groups an
            // earlier one covered - overlapping boxes are marched, written and counted once.
            {
                uint32 lo[4u * PhotonCommitLight::kMaxInjectBoxes] = {}, hi[4u * PhotonCommitLight::kMaxInjectBoxes] = {};
                for( uint32 b = 0u; b < boxes; ++b )
                    for( int a = 0; a < 3; ++a )
                    {
                        lo[4u * b + uint32( a )] = mCommit.light.injectLo[b][a];
                        hi[4u * b + uint32( a )] = mCommit.light.injectHi[b][a];
                    }
                // (D2: sixteen boxes, past setManualValue's 16 values; the job is shared - its blocks are the process's)
                SharedParamBlocks &blocks = sharedParamBlocks( mVoxelizer->getHlmsManager() );
                blocks.injectBoxLo.set( mInjectBoxLo, lo, 4u * PhotonCommitLight::kMaxInjectBoxes );
                blocks.injectBoxHi.set( mInjectBoxHi, hi, 4u * PhotonCommitLight::kMaxInjectBoxes );
            }
            bool counted = false;   // (the delta's word 2 - the injections themselves - on its first DISPATCHED box)
            for( uint32 b = 0u; b < std::max( boxes, 1u ); ++b )
            {
                const uint32 prior[4] = { b, 0u, 0u, 0u };
                mInjectPrior->setManualValue( prior, 4u );
                if( !setRegionGrid( mLightInjectionJob, mInjectOrigin, boxes ? mCommit.light.injectLo[b] : nullptr,
                                    boxes ? mCommit.light.injectHi[b] : nullptr, 1u, res, delta && !counted ? 1u : 0u ) )
                    continue;   // (NONDET-1 H2: a box with no cell of the volume dispatches nothing)
                counted = true;
                mShaderParams->setDirty();
                jahshaka::engine::detail::photonDispatch( hlmsCompute, mLightInjectionJob, renderSystem );
            }
        }
        // THE WORK LAW'S DOOR: the delta injection's count, read back without a wait (takeCommitCount).
        if( delta )
        {
            if( !mCommitTicket.get() )
                mCommitTicket = mCommitCountBuf->readRequest( 0u, 4u, /*accurateTracking=*/false );
            else
                mCommitDownloadOwed = true;   // read again once the reading in flight lands (takeCommitCount)
        }

        {
            const InjectionPhase phase( mPhaseListener, Phase::Mips );
            // THE DIRECTIONAL LEVELS, WHOLE, AT EVERY INJECTION - A COMMIT'S INCLUDED (PHOTON-7 stage 2's read D1): the
            // directional volumes are not shifted with the light (scrollLightTextures), so after a commit every texel of
            // them is the old placement's; step 0 / step 1 regenerate them from the shifted level-0 light over the whole
            // volume. (Regenerating only over the delta's boxes left the kept interior - 53 % of Epic c0 - holding light
            // displaced by the step, growing a step a commit: gi.scroll_slab D. The shift-exact form - step 0 shifted in
            // place with the even s, the levels above regenerated - is the optimisation round's.)
            generateAnisotropicMips();

        }

        // NO BOUNCE RUNS HERE (PHOTON-7 stage 4): the total is never restarted from the direct term and re-solved - a
        // delta keeps what the feedback built, a whole injection (a new placement) starts it from D, and the bricks
        // whose direct term changed (the mask's word 0) resume the feedback's passes (feedbackActivate / feedbackRun), which converge the
        // bounces and the sky's light - the escape of every pass - together. (The sky pass, the per-update Jacobi passes,
        // their count and the energy measurement that chose it are deleted.)
        // (the brick mask read back without a wait, PHOTON-7 stage 3: by the frame's feedback, or here when none runs)
        if( !mFeedbackOn )
            requestBrickReading();
        mCommit = CommitLightState();   // the commit's light shapes ONE update

        if( mDebugVoxelVisualizer )
        {
            mDebugVoxelVisualizer->setTrackingVoxel( mLightVoxel[1], mLightVoxel[1], true );
            // Jahshaka (PHOTON-VIEW-1; an upstream defect): setTrackingVoxel writes the
            // voxel-space box into the WORLD slot too, and the visualizer is STATIC - nothing
            // re-derives it, so the picture was culled wherever the volume is not at the
            // world origin. Re-derived here.
            mDebugVoxelVisualizer->getWorldAabbUpdated();
        }

        renderSystem->debugAnnotationPop();
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::bindInjectionUavs( bool delta )
    {
        // PHOTON-7 stage 2: A SCROLL'S COMMIT re-injects the direct term AS A DELTA (setCommitLight): the total, the
        // back and both direct terms are READ as well as written (their old values are the shift's), so those four
        // slots are bound read-write - the barrier solver then makes the shift's writes visible to the reads (a
        // write-only slot gets no read visibility); the voxels lit are counted into the commit counter, the last UAV.
        // PHOTON-7 stage 3: READ-WRITE at every injection - the brick mask compares each voxel's direct term with the one
        // it replaces (the total where the cascade keeps no direct volume).
        const ResourceAccess::ResourceAccess deltaAccess = ResourceAccess::ReadWrite;
        ensureBrickMask();

        // VOXEL-R13 stage 2: THE HALF STORE (u0) and, with a bounce, its direct terms (u1) - read-write: the delta and the
        // brick mask read each half's old term back - then the directional volumes' level 0 (their direct part's own
        // volumes with a bounce: step 0 adds the bounce's), the delta's counter and the brick mask and state.
        // RE-ASSERTED PER INJECTION, both the property and the slots: "VCT/LightInjection" is ONE HlmsComputeJob shared
        // by name by every PhotonVoxelLighting in the process; the count is change-guarded because setNumUavUnits()
        // invalidates the PSO cache hash unconditionally.
        const bool keepDirect = mHalfDirect != nullptr;
        const uint8 numUavsNeeded = uint8( 1u + ( keepDirect ? 1u : 0u ) + 3u + ( delta ? 1u : 0u ) + 2u );
        if( mLightInjectionJob->getNumUavUnits() != numUavsNeeded )
            mLightInjectionJob->setNumUavUnits( numUavsNeeded );
        mLightInjectionJob->setProperty( "vct_keep_direct", keepDirect ? 1 : 0 );
        // WRITTEN EVERY TIME, never change-guarded (SHADER-REDS (5)): a guard on 0 left the property ABSENT until a
        // delta set it, then PRESENT 0 - one program under two keys, chosen by the injections' order (a warm launch
        // re-parsed the template 3 times, spikes/shader-reds/arm5/); the job's own setProperty is change-guarded.
        mLightInjectionJob->setProperty( "jah_inject_delta", delta ? 1 : 0 );
        DescriptorSetUav::TextureSlot uavSlot( DescriptorSetUav::TextureSlot::makeEmpty() );
        uavSlot.access = deltaAccess;
        uavSlot.pixelFormat = jahLightVoxelUavFormat();
        uint8 uavIdx = 0u;
        uavSlot.texture = mHalfLight;
        mLightInjectionJob->_setUavTexture( uavIdx++, uavSlot );
        if( keepDirect )
        {
            uavSlot.texture = mHalfDirect;
            mLightInjectionJob->_setUavTexture( uavIdx++, uavSlot );
        }
        uavSlot.access = ResourceAccess::Write;   // the directional level 0: written whole
        for( uint8 i = 0u; i < 3u; ++i )
        {
            uavSlot.texture = keepDirect ? mLightDirectDir[i] : mLightVoxel[i + 1u];
            mLightInjectionJob->_setUavTexture( uavIdx++, uavSlot );
        }
        if( delta )
        {
            // the counter: cumulative (the readings take differences), the last UAV
            DescriptorSetUav::BufferSlot bufSlot = DescriptorSetUav::BufferSlot::makeEmpty();
            bufSlot.buffer = mCommitCountBuf;
            bufSlot.offset = 0u;
            bufSlot.sizeBytes = 4u * sizeof( uint32 );
            bufSlot.access = ResourceAccess::ReadWrite;
            mLightInjectionJob->_setUavBuffer( uavIdx++, bufSlot );
        }
        // THE BRICK MASK (PHOTON-7 stage 3), the last UAV.
        {
            DescriptorSetUav::BufferSlot bufSlot = DescriptorSetUav::BufferSlot::makeEmpty();
            bufSlot.buffer = mBrickBuffer;
            bufSlot.offset = 0u;
            bufSlot.sizeBytes = mBrickZeros.size() * sizeof( uint32 );
            bufSlot.access = ResourceAccess::ReadWrite;
            mLightInjectionJob->_setUavBuffer( uavIdx++, bufSlot );
            // ...and the feedback's brick state (PHOTON-7 stage 5: word 7, the injection's absolute move), the current one
            bufSlot.buffer = mBrickState[mBrickStateCur];
            bufSlot.sizeBytes = mBrickState[mBrickStateCur]->getTotalSizeBytes();
            mLightInjectionJob->_setUavBuffer( uavIdx++, bufSlot );
        }
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::ensureBrickMask()
    {
        const uint32 dims[3] = { ( mLightVoxel[1]->getWidth() + 7u ) / 8u, ( mLightVoxel[1]->getHeight() * 2u + 7u ) / 8u,
                                 ( mLightVoxel[1]->getDepth() * 2u + 7u ) / 8u };
        if( mBrickBuffer && dims[0] == mBrickDims[0] && dims[1] == mBrickDims[1] && dims[2] == mBrickDims[2] )
            return;
        VaoManager *vaoManager = mVoxelizer->getRenderSystem()->getVaoManager();
        for( uint32 k = 0u; k < kBrickReadingSlots; ++k )
            mBrickReadings[k].ticket.reset();
        mBrickNextIssue = mBrickNextTake = 0u;
        for( uint32 k = 0u; k < kFeedbackReadingSlots; ++k )
            mFeedbackReadings[k].ticket.reset();
        mFeedbackNextIssue = mFeedbackNextTake = 0u;
        for( UavBufferPacked **b : { &mBrickBuffer, &mBrickState[0], &mBrickState[1], &mBrickList, &mBrickArgs, &mFbChain } )
        {
            if( *b )
                vaoManager->destroyUavBuffer( *b );
            *b = nullptr;
        }
        for( int a = 0; a < 3; ++a )
            mBrickDims[a] = dims[a];
        const size_t bricks = size_t( dims[0] ) * dims[1] * dims[2];
        mBrickZeros.assign( size_t( 2u ) * bricks, 0u );
        mBrickBuffer = vaoManager->createUavBuffer( mBrickZeros.size(), sizeof( uint32 ), 0, mBrickZeros.data(), false );
        // THE FEEDBACK'S BUFFERS (PHOTON-7 stage 4), created zeroed: every brick inactive with no sensitivity (a new
        // volume's first injection activates them all: the host's whole activation), an empty list, empty arguments.
        std::vector<uint32> zeros( size_t( kFbWords ) * bricks, 0u );
        for( uint32 k = 0u; k < 2u; ++k )
            mBrickState[k] = vaoManager->createUavBuffer( zeros.size(), sizeof( uint32 ), 0, zeros.data(), false );
        mBrickStateCur = 0u;
        mBrickList = vaoManager->createUavBuffer( std::max<size_t>( bricks, 1u ), sizeof( uint32 ), 0, zeros.data(), false );
        const uint32 args[kFbArgWords] = { 8u, 0u, 1u, 0u, 1u, 0u, 1u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
        mBrickArgs = vaoManager->createUavBuffer( kFbArgWords, sizeof( uint32 ), 0, const_cast<uint32 *>( args ), false );
        {
            uint32 chainZeros[kFbChainWords] = {};
            mFbChain = vaoManager->createUavBuffer( kFbChainWords, sizeof( uint32 ), 0, chainZeros, false );
        }
        mBrickClearFrame = ~0ull;
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::requestBrickReading()
    {
        BrickReading &r = mBrickReadings[mBrickNextIssue];
        if( r.ticket.get() || !mBrickBuffer )
        {
            ++mBrickReadingsSkipped;   // every slot still in flight: this update is not read
            return;
        }
        r.ticket = mBrickBuffer->readRequest( 0u, mBrickZeros.size(), /*accurateTracking=*/false );
        r.origin = mVoxelizer->getVoxelOrigin();
        r.frame = mLightFrame;
        mBrickNextIssue = ( mBrickNextIssue + 1u ) % kBrickReadingSlots;
    }
    //-------------------------------------------------------------------------
    bool PhotonVoxelLighting::takeBrickReading( std::vector<uint32> &words, Vector3 &origin, uint32 dims[3],
                                                uint64 *frame )
    {
        BrickReading &r = mBrickReadings[mBrickNextTake];
        if( !r.ticket.get() || !r.ticket->queryIsTransferDone() )
            return false;
        const uint32 *w = static_cast<const uint32 *>( r.ticket->map() );
        words.assign( w, w + mBrickZeros.size() );
        r.ticket->unmap();
        r.ticket.reset();
        origin = r.origin;
        if( frame )
            *frame = r.frame;
        for( int a = 0; a < 3; ++a )
            dims[a] = mBrickDims[a];
        mBrickNextTake = ( mBrickNextTake + 1u ) % kBrickReadingSlots;
        return true;
    }
    //-------------------------------------------------------------------------
    bool PhotonVoxelLighting::commitLightReady()
    {
        // THE COMMIT'S PERMUTATION NEVER COMPILES IN THE FRAME (ASYNC-SHADERS-1): the delta injection's permutation
        // (jah_inject_delta, the counter's slot) is asked for with the job bound as that injection binds it - and handed
        // to the background compiler when it is not built. Asked when a scroll is planned (its chunk frames are the
        // compile's time) and again at its commit, which waits a frame while it is still building. With no
        // background service the answer is "ready": the dispatch compiles as it always did. (The job's bindings are
        // the next injection's to re-assert: every update binds every slot.)
        if( !mHalfDirect || !mCommitCountBuf || !mLightInjectionJob )
            return true;
        bindInjectionUavs( true );
        HlmsCompute *hlmsCompute = mVoxelizer->getHlmsManager()->getComputeHlms();
        return hlmsCompute->requestAsync( mLightInjectionJob ) != HlmsCompute::AsyncPending;
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::setCommitLight( const PhotonCommitLight *commit )
    {
        mCommit = CommitLightState();
        if( !commit )
            return;
        mCommit.on = true;
        mCommit.light = *commit;
        mCommit.light.numInjectBoxes = std::min( commit->numInjectBoxes, PhotonCommitLight::kMaxInjectBoxes );
    }
    //-------------------------------------------------------------------------
    bool PhotonVoxelLighting::takeCommitCount( uint32 &litInSlab, uint32 &litOutside, uint32 &injections,
                                               uint32 &marched )
    {
        litInSlab = litOutside = injections = marched = 0u;
        if( !mCommitTicket.get() || !mCommitTicket->queryIsTransferDone() )
            return false;
        const uint32 *words = static_cast<const uint32 *>( mCommitTicket->map() );
        // (unsigned differences: a wrap of the device's words is harmless)
        litInSlab = words[0] - mCommitSeen[0];    // x 0: the voxels outside the kept box (the slab)
        litOutside = words[1] - mCommitSeen[1];   // x 1: inside it (the changed direct set)
        injections = words[2] - mCommitSeen[2];   // x 2: the delta injections
        marched = words[3] - mCommitSeen[3];      // x 3: the voxels the deltas marched (PHOTON-7 stage 4)
        for( int i = 0; i < 4; ++i )
            mCommitSeen[i] = words[i];
        mCommitTicket->unmap();
        mCommitTicket.reset();
        if( mCommitDownloadOwed && mCommitCountBuf )
        {
            mCommitTicket = mCommitCountBuf->readRequest( 0u, 4u, /*accurateTracking=*/false );
            mCommitDownloadOwed = false;
        }
        return true;
    }
    //-------------------------------------------------------------------------
    size_t PhotonVoxelLighting::getConstBufferSize() const
    {
        // Jahshaka (CONE-FRAME-2): + xformCube_row0..2, three float4s.
        size_t retVal = 11u * 4u * sizeof( float );
        retVal += ( 4u + 4u * 2u ) * sizeof( float ) * mExtraCascades.size();
        return retVal;
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::getCascadeChainParams( float *RESTRICT_ALIAS outInvResMaxLod,
                                             float *RESTRICT_ALIAS outFromPrev ) const
    {
        // Moved out of fillConstBufferData VERBATIM (Jahshaka, PHOTON-READER-1): the pass
        // buffer's chain block is exactly these two arrays, back to back, and the
        // irradiance field's generation job reads the same chain through the same march.

        const size_t numCascades = mExtraCascades.size() + 1u;

        // float4 vctInvResolution_cascadeMaxLod;
        for( size_t i = 0u; i < numCascades; ++i )
        {
            const PhotonVoxelLighting *cascade;
            if( i == 0u )
                cascade = this;
            else
                cascade = mExtraCascades[i - 1u];

            // (the voxel volume's own size: the directional volumes are half of it on y and z, both signs along x)
            const TextureGpu *cascadeLightVoxel = cascade->mLightVoxel[1];
            const uint32 widthCascade = cascadeLightVoxel->getWidth();
            const uint32 heightCascade = cascadeLightVoxel->getHeight() * 2u;
            const uint32 depthCascade = cascadeLightVoxel->getDepth() * 2u;

            // the directional volumes hold every level past 0 (the total is level 0 only)
            const uint8 cascadeNumMipmaps = cascade->mLightVoxel[1]->getNumMipmaps();

            *outInvResMaxLod++ = 1.0f / static_cast<float>( widthCascade );
            *outInvResMaxLod++ = 1.0f / static_cast<float>( heightCascade );
            *outInvResMaxLod++ = 1.0f / static_cast<float>( depthCascade );
            if( i == numCascades - 1u )
            {
                *outInvResMaxLod++ = 256.0f;  // cascadeMaxLod
            }
            else
            {
                const PhotonVoxelLighting *nextCascade = mExtraCascades[i];

                const Vector3 cascadeVoxelCellSize = cascade->mVoxelizer->getVoxelCellSize();
                const Vector3 nextCascadeVoxelCellSize = nextCascade->mVoxelizer->getVoxelCellSize();

                const Vector3 currToNextFactor = nextCascadeVoxelCellSize / cascadeVoxelCellSize;
                const float maxFactor =
                    std::max( currToNextFactor.x, std::max( currToNextFactor.y, currToNextFactor.z ) );

                *outInvResMaxLod++ =
                    std::min<float>( Math::Log2( maxFactor ), cascadeNumMipmaps );  // cascadeMaxLod
            }
        }

        // float4 fromPreviousProbeToNext[numCascades - 1u][2]
        for( size_t i = 1u; i < numCascades; ++i )
        {
            const PhotonVoxelLighting *cascade = mExtraCascades[i - 1u];
            const PhotonVoxelLighting *prevCascade;
            if( i == 1u )
                prevCascade = this;
            else
                prevCascade = mExtraCascades[i - 2u];

            const Vector3 cascadeVoxelSize = cascade->mVoxelizer->getVoxelSize();
            const Vector3 vScale = prevCascade->mVoxelizer->getVoxelSize() / cascadeVoxelSize;
            const Vector3 vPos =
                ( prevCascade->mVoxelizer->getVoxelOrigin() - cascade->mVoxelizer->getVoxelOrigin() ) /
                cascadeVoxelSize;

            *outFromPrev++ = static_cast<float>( vScale.x );
            *outFromPrev++ = static_cast<float>( vScale.y );
            *outFromPrev++ = static_cast<float>( vScale.z );
            // PADDING (PHOTON-7 stage 1): it held the hop's unit conversion, cascade i's decode multiplier over cascade
            // 0's - every cascade stores radiance now, so a hop adds the next cascade's colour as it is.
            *outFromPrev++ = 0.0f;

            *outFromPrev++ = static_cast<float>( vPos.x );
            *outFromPrev++ = static_cast<float>( vPos.y );
            *outFromPrev++ = static_cast<float>( vPos.z );
            // PADDING (PHOTON-PHYSICS-1, CONE-EMITTER-1): it held upstream's specular "brightness equalisation"
            // slope (1 / mips^3) - a near-mirror cone read every cascade past the first at half its radiance.
            *outFromPrev++ = 0.0f;
        }
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::fillConstBufferData( const Matrix4 &viewMatrix,
                                           float *RESTRICT_ALIAS passBufferPtr ) const
    {
        const uint32 width = mLightVoxel[1]->getWidth();
        const uint32 height = mLightVoxel[1]->getHeight() * 2u;
        const uint32 depth = mLightVoxel[1]->getDepth() * 2u;

        const float smallestRes = static_cast<float>( std::min( std::min( width, height ), depth ) );

        const float maxMipmapCount = static_cast<float>(
            PixelFormatGpuUtils::getMaxMipmapCount( static_cast<uint32>( smallestRes ) ) );

        const float mipDiff = ( maxMipmapCount - 8.0f ) * 0.5f;

        const size_t numCascades = mExtraCascades.size() + 1u;

        // float4 vctInvResolution_cascadeMaxLod[numCascades];
        // float4 fromPreviousProbeToNext[numCascades - 1u][2]
        // (Jahshaka, PHOTON-READER-1: one definition, shared with the irradiance field.)
        getCascadeChainParams( passBufferPtr, passBufferPtr + 4u * numCascades );
        passBufferPtr += 4u * numCascades + 8u * ( numCascades - 1u );

        // float specSdfMaxMip;
        // float specularSdfFactor;
        // float blendFade;
        // float rayLastShell; (PHOTON-7 stage 10, 10-1: the diffuse rays' last world shell in cascade 0's normalised
        // units - setCacheRays; the slot was the decode multiplier D_max / pi until stage 1)
        *passBufferPtr++ = 7.0f + mipDiff;
        // Where did 0.1875f & 0.3125f come from? Empirically obtained.
        // At 128x128x128, values in range [24; 40] gave good results.
        // Below 24, quality became unnacceptable.
        // Past 40, performance only went down without visible changes.
        // Thus 24 / 128 and 40 / 128 = 0.1875f and 0.3125f
        *passBufferPtr++ = Math::lerp( 0.1875f, 0.3125f, mSpecularSdfQuality ) * smallestRes;
        *passBufferPtr++ = 1.0f;
        {
            const Vector3 size = mVoxelizer->getVoxelSize();
            *passBufferPtr++ = size.x > 0.0f ? mCacheRayShell / size.x : 0.0f;
        }

        Matrix4 xform, invXForm;
        xform.makeTransform( -mVoxelizer->getVoxelOrigin() / mVoxelizer->getVoxelSize(),
                             1.0f / mVoxelizer->getVoxelSize(), Quaternion::IDENTITY );
        // xform = xform * viewMatrix.inverse();
        xform = xform.concatenateAffine( viewMatrix.inverseAffine() );
        invXForm = xform.inverseAffine();

        // float4 xform_row0;
        // float4 xform_row1;
        // float4 xform_row2;
        for( size_t i = 0; i < 12u; ++i )
            *passBufferPtr++ = static_cast<float>( xform[0][i] );

        // float4 invXform_row0;
        // float4 invXform_row1;
        // float4 invXform_row2;
        for( size_t i = 0; i < 12u; ++i )
            *passBufferPtr++ = static_cast<float>( invXForm[0][i] );

        // float4 xformCube_row0;
        // float4 xformCube_row1;
        // float4 xformCube_row2;
        // Jahshaka (CONE-FRAME-2): a DIRECTION in the camera-independent CUBEMAP
        // frame (world with z negated - the frame HlmsPbs's invViewMatCubemap
        // takes a view direction to, where the pixel builds its cone frame) to
        // the probe's normalised space: the voxel volume's per-axis scale after
        // un-flipping z. A pure diagonal, so an axis direction keeps exact zeros
        // in its other two components; the cone frame no longer round-trips
        // cubemap -> view -> probe through two float rotations. (The w column is
        // unused: a direction has no translation.)
        {
            const Vector3 invSize = 1.0f / mVoxelizer->getVoxelSize();
            const float rows[12] = { invSize.x, 0.0f, 0.0f, 0.0f,  //
                                     0.0f, invSize.y, 0.0f, 0.0f,  //
                                     0.0f, 0.0f, -invSize.z, 0.0f };
            for( size_t i = 0; i < 12u; ++i )
                *passBufferPtr++ = rows[i];
        }
    }
    //-------------------------------------------------------------------------
    bool PhotonVoxelLighting::shouldEnableSpecularSdfQuality() const
    {
        // THE SKIP'S OWN PREDICATE, ONE DEFINITION (PHOTON-MARCH-1): upstream's empty-space skip
        // reads a single volume (jah_voxel_march.glsl), so it is on for a one-cascade chain of
        // more than 32 cells per axis - what the pixel's pieces and the total's mip chain key on.
        return mChainOfOne && mVoxelizer->getAlbedoVox()->getWidth() > 32u &&
               mVoxelizer->getAlbedoVox()->getHeight() > 32u &&
               mVoxelizer->getAlbedoVox()->getDepth() > 32u;
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::setDebugVisualization( bool bShow, SceneManager *sceneManager )
    {
        if( bShow == getDebugVisualizationMode() )
            return;

        if( !bShow )
        {
            SceneNode *sceneNode = mDebugVoxelVisualizer->getParentSceneNode();
            sceneNode->getParentSceneNode()->removeAndDestroyChild( sceneNode );
            OGRE_DELETE mDebugVoxelVisualizer;
            mDebugVoxelVisualizer = 0;
        }
        else
        {
            SceneNode *rootNode = sceneManager->getRootSceneNode( SCENE_STATIC );
            SceneNode *visNode = rootNode->createChildSceneNode( SCENE_STATIC );

            mDebugVoxelVisualizer = OGRE_NEW PhotonVoxelVisualizer(
                Ogre::Id::generateNewId<Ogre::MovableObject>(),
                &sceneManager->_getEntityMemoryManager( SCENE_STATIC ), sceneManager, 0u );

            mDebugVoxelVisualizer->setTrackingVoxel( mLightVoxel[1], mLightVoxel[1], true );

            visNode->setPosition( mVoxelizer->getVoxelOrigin() );
            visNode->setScale( mVoxelizer->getVoxelCellSize() );
            visNode->attachObject( mDebugVoxelVisualizer );

            // Jahshaka (PHOTON-VIEW-1): the node and the box are STATIC - forced current
            // here, or the first frames cull the
            // picture against the voxel-space box.
            visNode->_getFullTransformUpdated();
            mDebugVoxelVisualizer->getWorldAabbUpdated();
        }
    }
    //-------------------------------------------------------------------------
    bool PhotonVoxelLighting::getDebugVisualizationMode() const { return mDebugVoxelVisualizer != 0; }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::setEnvironment( TextureGpu *cube, const float sh[27] )
    {
        mEnvCube = cube;
        if( sh )
            memcpy( mEnvSh, sh, sizeof( mEnvSh ) );
        else
            memset( mEnvSh, 0, sizeof( mEnvSh ) );
    }
    //-------------------------------------------------------------------------
    size_t PhotonVoxelLighting::scrollLightTextures( TextureGpu *out[kScrollLightTextures],
                                                     uint32 cellsPerTexel[kScrollLightTextures],
                                                     uint32 blocks[kScrollLightTextures] ) const
    {
        if( !mLightDirectDir[0] || !mLightDirectDir[1] || !mLightDirectDir[2] || !mHalfLight || !mHalfDirect )
            return 0u;
        TextureGpu *const list[kScrollLightTextures] = { mHalfLight, mHalfDirect, mLightDirectDir[0], mLightDirectDir[1],
                                                         mLightDirectDir[2] };
        for( size_t i = 0u; i < kScrollLightTextures; ++i )
        {
            out[i] = list[i];
            cellsPerTexel[i] = i >= 2u ? 2u : 1u;
            // (the half store packs the six halves along x, the directional direct parts both signs)
            blocks[i] = i >= 2u ? 2u : 6u;
        }
        return kScrollLightTextures;
    }
    //-------------------------------------------------------------------------
    TextureGpu **PhotonVoxelLighting::getLightVoxelTextures( const size_t cascadeIdx )
    {
        if( cascadeIdx == 0u )
            return mLightVoxel;
        else
            return mExtraCascades[cascadeIdx - 1u]->mLightVoxel;
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelLighting::notifyTextureChanged( TextureGpu *texture, TextureGpuListener::Reason reason,
                                            void *extraData )
    {
        if( reason == TextureGpuListener::LostResidency || reason == TextureGpuListener::Deleted )
            mVoxelizerTexturesChanged = true;

        if( reason == TextureGpuListener::Deleted )
        {
            texture->removeListener( this );
            mVoxelizerListenersRemoved = true;
        }
    }
}  // namespace Ogre

// THE ESTIMATOR CENSUS (scripts/census.py; the lead repo's SPECS/PHOTON_REBUILD_SPEC.md E1): the staged shaders this file runs, marked here because their own bytes are staged (a comment there would move the warm-up's key).
// JAH_ESTIMATE( far.radiance, voxel_cascades ) covers src/rayquery/include/jah_voxel_halves.glsl, src/rayquery/include/jah_ray_set.glsl, src/rayquery/include/jah_voxel_faces.glsl - the cascades' halves, levels, directional composite, feedback, occupancy ray and injection
// JAH_ESTIMATE( far.radiance, voxel_cascades ) covers src/rayquery/include/jah_voxel_ray.glsl, src/rayquery/include/jah_inject_visibility.glsl, src/rayquery/include/jah_voxel_cones.glsl - the cascades' halves, levels, directional composite, feedback, occupancy ray and injection
// JAH_ESTIMATE( far.radiance, voxel_cascades ) covers Photon/Voxel/AnisotropicMipVctStep0_cs.glsl, Photon/Voxel/AnisotropicMipVctStep0_piece_cs.any, Photon/Voxel/AnisotropicMipVctStep1_cs.glsl - the cascades' halves, levels, directional composite, feedback, occupancy ray and injection
// JAH_ESTIMATE( far.radiance, voxel_cascades ) covers Photon/Voxel/AnisotropicMipVctStep1_piece_cs.any, Photon/Voxel/JahDirectionalComposite_piece_cs.any, Photon/Voxel/PhotonBrickFeedback_cs.glsl - the cascades' halves, levels, directional composite, feedback, occupancy ray and injection
// JAH_ESTIMATE( far.radiance, voxel_cascades ) covers Photon/Voxel/PhotonMipDown_cs.glsl - the cascades' halves, levels, directional composite, feedback, occupancy ray and injection
// JAH_ESTIMATE( card.indirect, card_gather ) covers src/rayquery/include/jah_ray_set.glsl, src/rayquery/include/jah_voxel_faces.glsl, src/rayquery/include/jah_voxel_ray.glsl - the occupancy ray the cards gather by
// JAH_ESTIMATE( pixel.diffuse, vct_diffuse ) covers src/rayquery/include/jah_voxel_cones.glsl - the ray diffuse where no field answers
// JAH_ESTIMATE( hit.radiance, voxel_read ) covers src/rayquery/include/jah_voxel_sample.glsl - one voxel radiance read
