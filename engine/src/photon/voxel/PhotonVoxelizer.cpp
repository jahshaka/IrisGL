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

#include "photon/voxel/PhotonVoxelizer.h"
#include "photon/PhotonDispatch.h"
#include "photon/voxel/PhotonMipChain.h"

#include "photon/voxel/PhotonVoxelMaterial.h"
#include "photon/voxel/PhotonVoxelVisualizer.h"

#include "Compute/OgreComputeTools.h"
#include "OgreHlmsCompute.h"
#include "OgreHlmsComputeJob.h"
#include "OgreItem.h"
#include "OgreLogManager.h"
#include "OgreLwString.h"
#include "OgreMaterial.h"
#include "OgreMaterialManager.h"
#include "OgreMesh2.h"
#include "OgrePixelFormatGpuUtils.h"
#include "OgreProfiler.h"
#include "OgreRenderSystem.h"
#include "OgreRoot.h"
#include "OgreSceneManager.h"
#include "OgreStringConverter.h"
#include "OgreSubMesh2.h"
#include "OgreTextureGpuManager.h"
#include "Vao/OgreIndexBufferPacked.h"
#include "Vao/OgreReadOnlyBufferPacked.h"
#include "Vao/OgreVertexBufferPacked.h"
#include "Vao/OgreStagingBuffer.h"
#include "Vao/OgreTexBufferPacked.h"
#include "Vao/OgreUavBufferPacked.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"
#include "jahshaka/engine/Ids.h"

#define TODO_deal_no_index_buffer

namespace Ogre
{
    namespace
    {
        /// THE MERGE ACCUMULATOR'S TEXELS PER VOXEL (VoxelMerge_piece_cs.any, voxelMergeUvw's
        /// multiplier): the eighteen sums of the merge, the casters' coverage per half (FAR-SUN-1) and
        /// the metal's F0 (METAL-BOUNCE-1; its Fresnel-90 weight took the albedo alpha's dead texel).
        // (27 since PHOTON-7 stage 10-3, R2: channel 26 holds the voxel's brightest emissive contribution - the
        // emissive sum's shared exponent; 28 since the merge of PHOTON-7 10-4 R7: channel 27 the kinds of faces; 34 since
        // VOXEL-R13: the halves' own faces, two a half, and the voxel's two normal sums deleted; 40 since VOXEL-R13 stage 3:
        // the halves' depth bins, one a half - VoxelMerge_piece_cs.any has the layout)
        constexpr uint32 kMergeAccumTexels = 40u;
        /// THE MERGE ACCUMULATOR IS SHARED BY SIZE (SPEED-VR-MEM, perf audit M-13). Every
        /// voxeliser used to hold its own for life (W x H x 18D R32_UINT: 18.9 MB at 64^3,
        /// 151 MB at 128^3), yet it is scratch that lives only INSIDE one build(): cleared at
        /// the build's start, summed into by its voxelise dispatches and resolved by them, all
        /// recorded in that one call. Builds are recorded one after another and Ogre's barrier
        /// solver orders the next build's clear after the last one's reads, because it is the
        /// same texture. So every voxeliser of one volume size shares ONE accumulator, still
        /// resident for its whole life (the Xid-109 cure below is untouched: nothing is
        /// created or destroyed per build). Keyed by SIZE, not merely the largest: a 64^3
        /// cascade binding a 128^3 accumulator would clear eight times the texels every
        /// build. High and Epic (two 128^3 + two 64^3 cascades) hold 170 MB less, Medium (four
        /// 64^3) 57 MB, Low 19 MB; the clears and the picture are what they were.
        struct SharedMergeAccum
        {
            TextureGpuManager *manager = nullptr;
            uint32 width = 0u, height = 0u, depth = 0u;
            TextureGpu *texture = nullptr;
            uint32 users = 0u;
        };
        /// TEARDOWN ORDER: every entry is released by its voxelisers' destroyVoxelTextures
        /// while their TextureGpuManager lives (the scenes' GI dies before Root), so the
        /// pool is EMPTY before any manager it names dies; the process static outlives
        /// them holding nothing, and a second engine's manager is a different key.
        std::vector<SharedMergeAccum> &sharedMergeAccums()
        {
            static std::vector<SharedMergeAccum> pool;
            return pool;
        }

        TextureGpu *acquireMergeAccum( TextureGpuManager *manager, uint32 width, uint32 height,
                                       uint32 depth )
        {
            std::vector<SharedMergeAccum> &pool = sharedMergeAccums();
            for( SharedMergeAccum &e : pool )
            {
                if( e.manager == manager && e.width == width && e.height == height &&
                    e.depth == depth )
                {
                    ++e.users;
                    return e.texture;
                }
            }
            SharedMergeAccum e;
            e.manager = manager;
            e.width = width;
            e.height = height;
            e.depth = depth;
            e.users = 1u;
            e.texture = manager->createTexture(
                "PhotonMergeAccum/" + StringConverter::toString( width ) + "x" +
                    StringConverter::toString( height ) + "x" + StringConverter::toString( depth ),
                GpuPageOutStrategy::Discard, TextureFlags::NotTexture | TextureFlags::Uav,
                TextureTypes::Type3D );
            // R32_UINT, twenty texels per voxel interleaved in Z (VoxelMerge_piece_cs.any,
            // voxelMergeUvw; the last two the casters' coverage per half, FAR-SUN-1): see the history
            // at the voxeliser's own sizing note.
            e.texture->setPixelFormat( PFG_R32_UINT );
            e.texture->setResolution( width, height, depth * kMergeAccumTexels );
            e.texture->setNumMipmaps( 1u );
            e.texture->scheduleTransitionTo( GpuResidency::Resident );
            pool.push_back( e );
            return e.texture;
        }

        void releaseMergeAccum( TextureGpuManager *manager, TextureGpu *texture )
        {
            std::vector<SharedMergeAccum> &pool = sharedMergeAccums();
            for( size_t i = 0u; i < pool.size(); ++i )
            {
                if( pool[i].manager != manager || pool[i].texture != texture )
                    continue;
                if( --pool[i].users == 0u )
                {
                    manager->destroyTexture( texture );
                    pool.erase( pool.begin() + std::ptrdiff_t( i ) );
                }
                return;
            }
        }
    }  // namespace

    static const uint32 c_numVctProperties = 3u;

    struct PhotonVoxelizerProp
    {
        static const IdString HasDiffuseTex;
        static const IdString HasEmissiveTex;
        static const IdString EmissiveMax;

        static const IdString *AllProps[c_numVctProperties];
    };

    const IdString PhotonVoxelizerProp::HasDiffuseTex = IdString( "has_diffuse_tex" );
    const IdString PhotonVoxelizerProp::HasEmissiveTex = IdString( "has_emissive_tex" );
    const IdString PhotonVoxelizerProp::EmissiveMax = IdString( "voxel_emissive_max" );

    const IdString *PhotonVoxelizerProp::AllProps[c_numVctProperties] = {
        &PhotonVoxelizerProp::HasDiffuseTex,
        &PhotonVoxelizerProp::HasEmissiveTex,
        &PhotonVoxelizerProp::EmissiveMax,
    };
    //-------------------------------------------------------------------------
    PhotonVoxelizer::PhotonVoxelizer( IdType id, RenderSystem *renderSystem, HlmsManager *hlmsManager,
                                bool correctAreaLightShadows, PhotonVoxelMaterial *materialStore ) :
        PhotonVoxelizerSourceBase( id, renderSystem, hlmsManager ),
        mMergeAccumTex( 0 ),
        mGeometryBuffer( 0 ),
        mRecords( 0 ),
        mRecordsAsTex( 0 ),
        mRanges( 0 ),
        mLastDispatchCount( 0u ),
        mNeedsAlbedoMipmaps( correctAreaLightShadows ),
        mNeedsAllMipmaps( false ),
        mComputeTools( new ComputeTools( hlmsManager->getComputeHlms() ) ),
        mVctMaterial( materialStore ),
        mNumOctantsX( 0u ),
        mNumOctantsY( 0u ),
        mNumOctantsZ( 0u )
    {
        memset( mComputeJobs, 0, sizeof( mComputeJobs ) );
        createComputeJobs();

        // A device with no buffer device addresses cannot voxelize at all any more:
        // the shader dereferences the raster's vertex and index pools. Say so ONCE,
        // loudly, instead of producing empty volumes - the cure is a driver with
        // VK_KHR_buffer_device_address, which every target this engine ships on has.
        if( !mVaoManager->supportsBufferDeviceAddress() )
        {
            LogManager::getSingleton().logMessage(
                "WARNING: PhotonVoxelizer needs buffer device addresses (the compute shader "
                "reads the raster's own vertex and index buffers) and this device has none. "
                "Voxel-cone GI will be empty.",
                LML_CRITICAL );
        }
    }
    //-------------------------------------------------------------------------
    PhotonVoxelizer::~PhotonVoxelizer()
    {
        setDebugVisualization( DebugVisualizationNone, 0 );
        destroyVoxelTextures();
        clearComputeJobResources();

        // NOTHING HERE IS OURS BUT THE VOLUMES: the store, the geometry rows, the
        // records and the ranges all belong to the owner and outlive us.
        mVctMaterial = 0;
        mGeometryBuffer = 0;
        mRecords = 0;
        mRecordsAsTex = 0;
        mRanges = 0;

        delete mComputeTools;
        mComputeTools = 0;
    }
    //-------------------------------------------------------------------------
    /// THE VAO OF ONE LOD LEVEL, and the ONE place this file resolves which one a
    /// (SubMesh, level) request means. The level arrives PER ITEM (ATOM P4 / AT-A10).
    ///
    /// `mVao[VpNormal]` is the mesh's LOD chain, finest first, and it always has
    /// at least one entry: a mesh with no chain has exactly one and every level
    /// clamps back onto it, which is why this is a drop-in for the
    /// `.front()` this class used everywhere.
    static VertexArrayObject *getLodVao( const SubMesh *subMesh, uint32 lodLevel )
    {
        const VertexArrayObjectArray &vaos = subMesh->mVao[VpNormal];
        if( vaos.empty() )
            return 0;
        const size_t idx = std::min<size_t>( lodLevel, vaos.size() - 1u );
        return vaos[idx];
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::createComputeJobs()
    {
        HlmsCompute *hlmsCompute = mHlmsManager->getComputeHlms();

        HlmsComputeJob *voxelizerJob = hlmsCompute->findComputeJobNoThrow( "VCT/Voxelizer" );

#if OGRE_NO_JSON
        OGRE_EXCEPT( Exception::ERR_INVALIDPARAMS,
                     "To use PhotonVoxelizer, Ogre must be build with JSON support "
                     "and you must include the resources bundled at "
                     "media/Photon/Voxel",
                     "PhotonVoxelizer::createComputeJobs" );
#endif
        if( !voxelizerJob )
        {
            OGRE_EXCEPT( Exception::ERR_INVALIDPARAMS,
                         "To use PhotonVoxelizer, you must include the resources bundled at "
                         "media/Photon/Voxel\n"
                         "Could not find VCT/Voxelizer",
                         "PhotonVoxelizer::createComputeJobs" );
        }

        uint32 numVariants = 1u << c_numVctProperties;

        char tmpBuffer[128];
        LwString jobName( LwString::FromEmptyPointer( tmpBuffer, sizeof( tmpBuffer ) ) );

        for( uint32 variant = 0u; variant < numVariants; ++variant )
        {
            jobName.clear();
            jobName.a( "VCT/Voxelizer/", variant );

            mComputeJobs[variant] = hlmsCompute->findComputeJobNoThrow( jobName.c_str() );

            if( !mComputeJobs[variant] )
            {
                mComputeJobs[variant] = voxelizerJob->clone( jobName.c_str() );

                ShaderParams &glslShaderParams = mComputeJobs[variant]->getShaderParams( "glsl" );

                uint8 numTexUnits = 1u;
                if( variant &
                    ( PhotonVoxelizerJobSetting::HasDiffuseTex | PhotonVoxelizerJobSetting::HasEmissiveTex ) )
                {
                    ShaderParams::Param param;
                    param.name = "texturePool";
                    param.setManualValue( static_cast<int32>(
                        numTexUnits + mComputeJobs[variant]->_getRawGlTexSlotStart() ) );
                    glslShaderParams.mParams.push_back( param );
                    glslShaderParams.setDirty();
                    ++numTexUnits;
                }
                mComputeJobs[variant]->setNumTexUnits( numTexUnits );

                for( uint32 property = 0; property < c_numVctProperties; ++property )
                {
                    const int32 propValue = variant & ( 1u << property ) ? 1 : 0;
                    mComputeJobs[variant]->setProperty( *PhotonVoxelizerProp::AllProps[property],
                                                        propValue );
                }
            }
        }

    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::clearComputeJobResources()
    {
        // Do not leave dangling pointers in the shared jobs: they live in HlmsCompute,
        // every voxelizer dispatches them, and every buffer bound here is the HOST'S -
        // it may be grown (destroyed and re-created) before the next build.
        for( size_t i = 0; i < sizeof( mComputeJobs ) / sizeof( mComputeJobs[0] ); ++i )
        {
            if( !mComputeJobs[i] )
                continue;
            mComputeJobs[i]->clearUavBuffers();
            mComputeJobs[i]->clearTexBuffers();
        }
    }
    //-------------------------------------------------------------------------
    /// The normal / uv formats a geometry row can name, mirrored in
    /// Voxelizer_piece_cs.any. A FORMAT IS DATA, NOT A SHADER PERMUTATION: the old
    /// `compressed_vertex_format` property existed only because this class chose the
    /// format itself when it repacked every mesh.
    namespace PhotonVoxelizerGeomFlag
    {
        enum PhotonVoxelizerGeomFlag
        {
            Index32bit = 1u << 0u,

            NormalShift = 4u,
            NormalNone = 0u << 4u,
            NormalFloat3 = 1u << 4u,
            NormalShort4Snorm = 2u << 4u,
            NormalHalf4 = 3u << 4u,

            UvShift = 8u,
            UvNone = 0u << 8u,
            UvFloat2 = 1u << 8u,
            UvHalf2 = 2u << 8u,
        };
    }
    //-------------------------------------------------------------------------
    /// THE ONE PLACE A (mesh, level, submesh)'s GEOMETRY IS DESCRIBED - and it is a
    /// STATIC, because a row is a fact about a MESH and not about a voxelisation.
    /// See the declaration for why the host owns the table.
    bool PhotonVoxelizer::describeGeometryRow( const MeshPtr &mesh, uint32 level, uint32 submesh,
                                           VaoManager *vaoManager, GeometryRow &out )
    {
        if( !mesh || !vaoManager || submesh >= mesh->getNumSubMeshes() )
            return false;

        SubMesh *subMesh = mesh->getSubMesh( (uint16)submesh );
        VertexArrayObject *vao = getLodVao( subMesh, level );
        if( !vao )
            return false;
        IndexBufferPacked *indexBuffer = vao->getIndexBuffer();
        if( !indexBuffer )
        {
            TODO_deal_no_index_buffer;
            return false;
        }

        size_t posSource = 0u, posOffset = 0u;
        const VertexElement2 *posElem = vao->findBySemantic( VES_POSITION, posSource, posOffset );
        if( !posElem || posElem->mType != VET_FLOAT3 ||
            posSource >= vao->getVertexBuffers().size() )
        {
            LogManager::getSingleton().logMessage(
                "WARNING: Mesh '" + mesh->getName() +
                    "' has no float3 VES_POSITION the voxelizer can read in place. It "
                    "will not contribute to GI.",
                LML_CRITICAL );
            return false;
        }

        VertexBufferPacked *vertexBuffer = vao->getVertexBuffers()[posSource];
        const uint64 posAddress = vaoManager->getBufferDeviceAddress( vertexBuffer );
        const uint64 rawIdxAddress = vaoManager->getBufferDeviceAddress( indexBuffer );
        if( !posAddress || !rawIdxAddress )
            return false;  // no addresses on this device

        GeometryRow row;
        memset( &row, 0, sizeof( row ) );
        row.vertexStride = vertexBuffer->getBytesPerElement();
        row.posOffset = uint32( posOffset );
        row.normalOffset = 0xFFFFFFFFu;
        row.uvOffset = 0xFFFFFFFFu;
        row.flags = indexBuffer->getIndexType() == IndexBufferPacked::IT_32BIT
                        ? PhotonVoxelizerGeomFlag::Index32bit
                        : 0u;

        // A SEMANTIC IN ANOTHER SOURCE BUFFER IS TREATED AS ABSENT, which is exactly
        // what the deleted download path did when its helper returned no data for one
        // (normal fell back to UNIT_Y, uv to zero). One row carries one vertex address;
        // a second source would need a second, and no mesh this engine bakes has one.
        size_t normSource = 0u, normOffset = 0u;
        const VertexElement2 *normElem = vao->findBySemantic( VES_NORMAL, normSource, normOffset );
        if( normElem && normSource == posSource )
        {
            uint32 fmt = PhotonVoxelizerGeomFlag::NormalNone;
            if( normElem->mType == VET_FLOAT3 || normElem->mType == VET_FLOAT4 )
                fmt = PhotonVoxelizerGeomFlag::NormalFloat3;
            else if( normElem->mType == VET_SHORT4_SNORM )
                fmt = PhotonVoxelizerGeomFlag::NormalShort4Snorm;
            else if( normElem->mType == VET_HALF4 )
                fmt = PhotonVoxelizerGeomFlag::NormalHalf4;
            if( fmt != PhotonVoxelizerGeomFlag::NormalNone )
            {
                row.flags |= fmt;
                row.normalOffset = uint32( normOffset );
            }
        }

        size_t uvSource = 0u, uvOffset = 0u;
        const VertexElement2 *uvElem =
            vao->findBySemantic( VES_TEXTURE_COORDINATES, uvSource, uvOffset );
        if( uvElem && uvSource == posSource )
        {
            uint32 fmt = PhotonVoxelizerGeomFlag::UvNone;
            if( uvElem->mType == VET_FLOAT2 || uvElem->mType == VET_FLOAT3 ||
                uvElem->mType == VET_FLOAT4 )
                fmt = PhotonVoxelizerGeomFlag::UvFloat2;
            else if( uvElem->mType == VET_HALF2 || uvElem->mType == VET_HALF4 )
                fmt = PhotonVoxelizerGeomFlag::UvHalf2;
            if( fmt != PhotonVoxelizerGeomFlag::UvNone )
            {
                row.flags |= fmt;
                row.uvOffset = uint32( uvOffset );
            }
        }

        // A buffer_reference of uints must sit on a 4-byte boundary and a 16-bit index
        // buffer can start on an odd uint16. Floor the address and carry the remainder
        // as an ELEMENT bias, so the shader's index arithmetic stays whole-element and
        // nothing is copied to make it align.
        const uint32 idxBytes = indexBuffer->getBytesPerElement();
        const uint64 flooredIdx = rawIdxAddress & ~uint64( 3u );
        row.idxBias = uint32( ( rawIdxAddress - flooredIdx ) / idxBytes );
        row.posAddress[0] = uint32( posAddress & 0xFFFFFFFFu );
        row.posAddress[1] = uint32( posAddress >> 32u );
        row.idxAddress[0] = uint32( flooredIdx & 0xFFFFFFFFu );
        row.idxAddress[1] = uint32( flooredIdx >> 32u );

        // THE SHADER'S ADDRESS ARITHMETIC IS IN 4-BYTE LANES (`GEOM_LANE` does a
        // `>> 2`), so an odd stride or element offset would not fail - it would read
        // the WRONG BYTES, silently, for that one mesh.
        const bool bAligned = ( row.vertexStride & 3u ) == 0u && ( row.posOffset & 3u ) == 0u &&
                              ( row.normalOffset == 0xFFFFFFFFu ||
                                ( row.normalOffset & 3u ) == 0u ) &&
                              ( row.uvOffset == 0xFFFFFFFFu || ( row.uvOffset & 3u ) == 0u );
        if( !bAligned )
        {
            LogManager::getSingleton().logMessage(
                "WARNING: Mesh '" + mesh->getName() +
                    "' has a vertex stride or element offset that is not a multiple of 4 "
                    "bytes; the voxelizer reads vertices in 4-byte lanes and will not "
                    "read this mesh. It will not contribute to GI.",
                LML_CRITICAL );
            return false;
        }

        out = row;
        return true;
    }
    //-------------------------------------------------------------------------
    /// Jahshaka fork ad452604a+155a56bf8+0338ca7f2+c4c80b5f7 (was 0065): the merge accumulator dies with the voxel textures.
    void PhotonVoxelizer::destroyVoxelTextures()
    {
        if( mMergeAccumTex )
        {
            releaseMergeAccum( mTextureGpuManager, mMergeAccumTex );
            mMergeAccumTex = 0;
        }
        PhotonVoxelizerSourceBase::destroyVoxelTextures();
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::createVoxelTextures()
    {
        if( mAlbedoVox && mAlbedoVox->getWidth() == mWidth && mAlbedoVox->getHeight() == mHeight &&
            mAlbedoVox->getDepth() == mDepth )
        {
            // Jahshaka fork ad452604a+0338ca7f2+c4c80b5f7 (was 0071): the merge accumulator is NOT transient. It is
            // created once with the voxel textures and stays Resident until they
            // are destroyed -- see the note at the end of build(). (ENGINE-UPGRADE-ASYNC-3) Nor is
            // the count volume.
            return;
        }

        const bool hasTypedUavs = mRenderSystem->getCapabilities()->hasCapability( RSC_TYPED_UAV_LOADS );

        if( !mAlbedoVox )
        {
            // Jahshaka (ENGINE-UPGRADE-ASYNC-3 stage 1): every volume is a UAV and nothing more -
            // the mip chains are written by compute (generateMips), never blitted, so no volume
            // is RenderToTexture | AllowAutomipmaps any longer.
            uint32 texFlags = TextureFlags::Uav;
            if( !hasTypedUavs )
                texFlags |= TextureFlags::Reinterpretable;

            mAlbedoVox = mTextureGpuManager->createTexture(
                "VctVoxelizer" + StringConverter::toString( getId() ) + "/Albedo",
                GpuPageOutStrategy::Discard, texFlags, TextureTypes::Type3D );

            mEmissiveVox = mTextureGpuManager->createTexture(
                "VctVoxelizer" + StringConverter::toString( getId() ) + "/Emissive",
                GpuPageOutStrategy::Discard, texFlags, TextureTypes::Type3D );
            // Jahshaka (METAL-BOUNCE-1): THE METAL - the F0 and Fresnel-90 weight of the metal's
            // specular lobe, which the injection and the bounce re-emit by its integral. Level 0 only
            // (no reader samples a coarser one): 4 B a voxel, 8 MB at 128^3.
            mMetalVox = mTextureGpuManager->createTexture(
                "VctVoxelizer" + StringConverter::toString( getId() ) + "/Metal",
                GpuPageOutStrategy::Discard, texFlags, TextureTypes::Type3D );

            mAccumValVox = mTextureGpuManager->createTexture(
                "VctVoxelizer" + StringConverter::toString( getId() ) + "/AccumVal",
                GpuPageOutStrategy::Discard, TextureFlags::NotTexture | texFlags, TextureTypes::Type3D );

            // Jahshaka (PHOTON-VOXEL-3): the per-axis coverage. A full mip chain,
            // generated after each build like the albedo's: the cone march's kernel
            // reads it at the footprint's lod (and the directional plane's origin and
            // first-plane gates one level below the plane's), and the injection's shadow
            // march reads it at the lod an area light widens to.
            // (PHOTON-VOXEL-4) One per half-axis: the faces looking +a, then -a.
            // Jahshaka (PHOTON-VOXEL-4): the surface position per half, a full mip chain
            // beside the coverage's (generateMips: O-premultiplied, the box filter is
            // the coverage-weighted mean exactly).
            const char *halfName[2] = { "P", "N" };
            for( size_t h = 0u; h < 2u; ++h )
            {
                mCoverageVox[h] = mTextureGpuManager->createTexture(
                    "VctVoxelizer" + StringConverter::toString( getId() ) + "/Coverage" + halfName[h],
                    GpuPageOutStrategy::Discard,
                    TextureFlags::Uav, TextureTypes::Type3D );
                mPositionVox[h] = mTextureGpuManager->createTexture(
                    "VctVoxelizer" + StringConverter::toString( getId() ) + "/Position" + halfName[h],
                    GpuPageOutStrategy::Discard,
                    TextureFlags::Uav, TextureTypes::Type3D );
                // Jahshaka (JUNCTION-NORMAL-1): the emissive factor per half - level 0 only (the injection
                // is its one reader, at the voxel it writes).
                mEmitVox[h] = mTextureGpuManager->createTexture(
                    "VctVoxelizer" + StringConverter::toString( getId() ) + "/Emit" + halfName[h],
                    GpuPageOutStrategy::Discard,
                    TextureFlags::Uav, TextureTypes::Type3D );
            }
            // VOXEL-R13 stage 1: THE HALVES' OWN FACES (PhotonVoxelizerSourceBase.h) - level 0 only, one volume an axis.
            const char *axisName[3] = { "X", "Y", "Z" };
            for( size_t a = 0u; a < 3u; ++a )
            {
                mHalfSideVox[a] = mTextureGpuManager->createTexture(
                    "VctVoxelizer" + StringConverter::toString( getId() ) + "/HalfSide" + axisName[a],
                    GpuPageOutStrategy::Discard, TextureFlags::Uav, TextureTypes::Type3D );
                mHalfNrmVox[a] = mTextureGpuManager->createTexture(
                    "VctVoxelizer" + StringConverter::toString( getId() ) + "/HalfNrm" + axisName[a],
                    GpuPageOutStrategy::Discard, TextureFlags::Uav, TextureTypes::Type3D );
            }
            // GATHER-TRUTH-1 stage 1: the hidden halves' mark (PhotonVoxelizerSourceBase.h) - level 0 only
            mHalfMarkVox = mTextureGpuManager->createTexture(
                "VctVoxelizer" + StringConverter::toString( getId() ) + "/HalfMark", GpuPageOutStrategy::Discard,
                TextureFlags::ManualTexture | TextureFlags::Uav, TextureTypes::Type3D );

        }

        TextureGpu *textures[4] = { mAlbedoVox, mEmissiveVox, mAccumValVox, mMetalVox };
        for( size_t i = 0; i < sizeof( textures ) / sizeof( textures[0] ); ++i )
            textures[i]->scheduleTransitionTo( GpuResidency::OnStorage );

        // THE ALBEDO AND THE METAL ARE 16-BIT RATIOS (REDS-1, the lead's ruling): a ratio lives in [0, 1],
        // but an 8-bit UNORM is NOT exact at the store's own quantum - albedo 0.5 is 127.5 / 255 and was
        // stored 0.498039, -0.39 % of every bounce's diffuse share, -0.22 % of a sealed room's series
        // limit (3.5 store steps: gi.bounce_series (2)); a coloured F0 in the metal volume is the same
        // class. RGBA16_UNORM holds a ratio within 7.6e-6 (0.0015 % at 0.5). Nothing else moves: the
        // voxeliser's image declarations, the scroll's copies and its scratch, the mip chain
        // (PhotonMipChain) and the door's readback all follow the bound texture's format. The cost:
        // 8 bytes a voxel where it was 4, each volume (+9.1 MiB a 128^3 cascade with the albedo's mips).
        mAlbedoVox->setPixelFormat( PFG_RGBA16_UNORM );
        // JAHSHAKA fork ad452604a+155a56bf8 (was 0087): THE EMISSIVE VOXEL IS A FLOAT.
        //
        // Albedo is a RATIO and lives in [0, 1] by definition, so a UNORM store
        // suits it (at 16 bits, above). EMISSIVE is a RADIANCE -- W/(m^2 sr), no upper bound
        // worth naming -- and this store was the one place it was clipped: the
        // material store carries it as four honest floats (PhotonVoxelMaterial:
        // shaderMaterial.emissive[i] = emissiveCol[i]) and the merge accumulates
        // it on a fixed-point grid clamped at 16.0 per contribution (fork ad452604a+155a56bf8+0338ca7f2+c4c80b5f7 (was 0065)),
        // but the final imageWrite went into a UNORM8 texel, so an emitter
        // authored at 3.0 was stored as exactly 1.0 and the light injection seeded
        // the radiance volume from that (LightInjection_piece_cs.any:
        // blockColour = emissiveVal.xyz) -- a third of the energy, entering the
        // bounces, the irradiance field, the cones and the ray hits, with nothing
        // in any log and a picture that merely looks dimmer.
        //
        // RGBA16_FLOAT and not 32: half carries 65504 with 11 bits of mantissa,
        // which is finer than the merge's own 1/4096 grid everywhere in [0, 16] --
        // the grid's clamp, not the format, is now the documented ceiling.
        //
        // NOTHING ELSE MOVES. The GLSL image declaration carries no hard-coded
        // format: HlmsComputeJob generates the layout qualifier from the bound
        // texture (uav4_pf_type, OgreHlmsComputeJob.cpp), the typed-UAV write is a
        // float4 either way, ComputeTools::clearUavFloat clears any non-integer
        // format, and every reader loads through a sampled texture3D. The one
        // backend that cannot follow is D3D11 WITHOUT typed UAV loads, whose
        // branch packs the texel into a single uint -- see the note beside it in
        // Voxelizer_piece_cs.any.
        mEmissiveVox->setPixelFormat( PFG_RGBA16_FLOAT );
        // the metal's F0 and weight are ratios in [0, 1], like the albedo: 16 bits (above)
        mMetalVox->setPixelFormat( PFG_RGBA16_UNORM );
        if( hasTypedUavs )
            mAccumValVox->setPixelFormat( PFG_R16_UINT );
        else
            mAccumValVox->setPixelFormat( PFG_R32_UINT );

        // Jahshaka fork ad452604a+155a56bf8+0338ca7f2+c4c80b5f7 (was 0065): the sums are texels
        // interleaved in Z - the shader derives their coordinates from the voxel's own, so a
        // dispatch that covers one OCTANT needs to know nothing about the volume's depth.
        // Jahshaka (SPEED-VR-MEM, M-13): THE MERGE ACCUMULATOR is the one every voxeliser of
        // this size shares (acquireMergeAccum, above), at this volume's size: twenty-six sums
        // per voxel - fork ad452604a+155a56bf8+0338ca7f2+c4c80b5f7 (was 0065)'s thirteen,
        // (PHOTON-WRITER-1) the material roughness, (PHOTON-VOXEL-3) the three per-axis
        // coverage sums packed into one, (PHOTON-VOXEL-4) the coverage split by the side a
        // face looks to (two packed sums) and the two position-weighted sums, (FAR-SUN-1) the
        // casters' two, (METAL-BOUNCE-1) the metal's F0, (JUNCTION-NORMAL-1) the emitters' coverage
        // per half and their weight. R32_UINT
        // rather than RGBA32_UINT because ComputeTools' clear of a 128-bit 3D uav lost the
        // device on this driver (VoxelMerge_piece_cs).
        if( mMergeAccumTex )
            releaseMergeAccum( mTextureGpuManager, mMergeAccumTex );
        mMergeAccumTex = acquireMergeAccum( mTextureGpuManager, mWidth, mHeight, mDepth );

        // Jahshaka (PHOTON-VOXEL-4): THE CHAIN STOPS WHERE THE SHORTEST AXIS REACHES ONE TEXEL.
        // A cell is a cube and every level halves every axis, so every texel stays a cube -
        // one level is one footprint in every direction (the reader's kernels). A volume of
        // 32 x 16 x 32 cells has five levels, not six: a sixth would be 1 x 1 x 1 over a
        // 2 x 1 x 2 block of the fifth, a texel twice as wide as tall. A cube's chain is the
        // same as before.
        const uint8 numMipmaps =
            PixelFormatGpuUtils::getMaxMipmapCount( std::min( mWidth, std::min( mHeight, mDepth ) ) );

        // Jahshaka (PHOTON-VOXEL-3/-4): the coverage per half-axis, 10 bits a component
        // (the merge resolves it on a 1/512 grid) - 2 x 4 bytes a voxel; the surface
        // position per half, 16 bits a component - level 0 RELATIVE TO ITS OWN CELL (PHOTON-7
        // stage 1: 1/65535 of a cell, the same bits at every placement), every coarser level
        // absolute in the volume's normalised box (generateMips) - 2 x 8 bytes. With the
        // mips (+1/7): 27.4 B a voxel, 57 MB at 128^3, 7.2 MB at 64^3, 0.9 MB at 32^3 per
        // cascade.
        for( size_t h = 0u; h < 2u; ++h )
        {
            mCoverageVox[h]->scheduleTransitionTo( GpuResidency::OnStorage );
            mCoverageVox[h]->setPixelFormat( PFG_R10G10B10A2_UNORM );
            mCoverageVox[h]->setResolution( mWidth, mHeight, mDepth );
            mCoverageVox[h]->setNumMipmaps( numMipmaps );
            mCoverageVox[h]->scheduleTransitionTo( GpuResidency::Resident );
            mPositionVox[h]->scheduleTransitionTo( GpuResidency::OnStorage );
            mPositionVox[h]->setPixelFormat( PFG_RGBA16_UNORM );
            mPositionVox[h]->setResolution( mWidth, mHeight, mDepth );
            mPositionVox[h]->setNumMipmaps( numMipmaps );
            mPositionVox[h]->scheduleTransitionTo( GpuResidency::Resident );
            // JUNCTION-NORMAL-1: 4 B a voxel a half, level 0: 2 x 8.4 MB at 128^3.
            mEmitVox[h]->scheduleTransitionTo( GpuResidency::OnStorage );
            mEmitVox[h]->setPixelFormat( PFG_R10G10B10A2_UNORM );
            mEmitVox[h]->setResolution( mWidth, mHeight, mDepth );
            mEmitVox[h]->setNumMipmaps( 1u );
            mEmitVox[h]->scheduleTransitionTo( GpuResidency::Resident );
        }
        // VOXEL-R13 stage 1: the halves' faces, level 0 - 8 B (the two centroids of both halves, 16 bits) + 4 B (both
        // halves' normals, 8 bits a coordinate) a voxel an axis: 36 B a voxel, 72 MiB at 128^3, 9 MiB at 64^3.
        for( size_t a = 0u; a < 3u; ++a )
        {
            mHalfSideVox[a]->scheduleTransitionTo( GpuResidency::OnStorage );
            mHalfSideVox[a]->setPixelFormat( PFG_RGBA16_UNORM );
            mHalfSideVox[a]->setResolution( mWidth, mHeight, mDepth );
            mHalfSideVox[a]->setNumMipmaps( 1u );
            mHalfSideVox[a]->scheduleTransitionTo( GpuResidency::Resident );
            mHalfNrmVox[a]->scheduleTransitionTo( GpuResidency::OnStorage );
            mHalfNrmVox[a]->setPixelFormat( PFG_RGBA8_UNORM );
            mHalfNrmVox[a]->setResolution( mWidth, mHeight, mDepth );
            mHalfNrmVox[a]->setNumMipmaps( 1u );
            mHalfNrmVox[a]->scheduleTransitionTo( GpuResidency::Resident );
        }
        // (the mark: 1 B a voxel - 2 MiB at 128^3)
        mHalfMarkVox->scheduleTransitionTo( GpuResidency::OnStorage );
        mHalfMarkVox->setPixelFormat( PFG_R8_UINT );
        mHalfMarkVox->setResolution( mWidth, mHeight, mDepth );
        mHalfMarkVox->setNumMipmaps( 1u );
        mHalfMarkVox->scheduleTransitionTo( GpuResidency::Resident );

        for( size_t i = 0; i < sizeof( textures ) / sizeof( textures[0] ); ++i )
        {
            if( textures[i] != mAccumValVox || hasTypedUavs )
                textures[i]->setResolution( mWidth, mHeight, mDepth );
            else
                textures[i]->setResolution( mWidth >> 1u, mHeight, mDepth );
            if( ( ( mNeedsAlbedoMipmaps && i == 0u ) || mNeedsAllMipmaps ) && i < 2u )
                textures[i]->setNumMipmaps( numMipmaps );
            else
                textures[i]->setNumMipmaps( 1u );
            textures[i]->scheduleTransitionTo( GpuResidency::Resident );
        }

        if( mDebugVoxelVisualizer )
        {
            setTextureToDebugVisualizer();
            mDebugVoxelVisualizer->setVisible( true );
        }
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::setRegionToVoxelize( const Aabb &regionToVoxelize )
    {
        mRegionToVoxelize = regionToVoxelize;

        // THE OCTANTS DESCRIBE THE REGION, so a region that moves takes them with it.
        // dividideOctants() COPIES mRegionToVoxelize into every octant's own Aabb, and
        // the octant's box is then used twice: the host's gather culls records against
        // it (getOctantRegion), and build() passes its minimum as `voxelOrigin` - the
        // world point the voxelisation shader writes from. Leave them behind and the
        // next build() voxelises the geometry of the OLD box, at the OLD origin, into a
        // texture that PhotonVoxelLighting maps onto the NEW one (fillConstBufferData reads
        // getVoxelOrigin() live): a wrong bounce, permanently, with no log line, no
        // validation error and no cost difference. Re-deriving (rather than clearing)
        // keeps every caller working: a clear would leave build() with an empty octant
        // list, which is an assert in debug and a silently BLACK volume in release.
        if( mNumOctantsX )
            dividideOctants( mNumOctantsX, mNumOctantsY, mNumOctantsZ );
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::dividideOctants( uint32 numOctantsX, uint32 numOctantsY, uint32 numOctantsZ )
    {
        // Remembered so that setRegionToVoxelize can re-derive them when the region
        // moves (see the note there).
        mNumOctantsX = numOctantsX;
        mNumOctantsY = numOctantsY;
        mNumOctantsZ = numOctantsZ;

        mOctants.clear();
        mOctants.reserve( numOctantsX * numOctantsY * numOctantsZ );

        OGRE_ASSERT_LOW( mWidth % numOctantsX == 0 );
        OGRE_ASSERT_LOW( mHeight % numOctantsY == 0 );
        OGRE_ASSERT_LOW( mDepth % numOctantsZ == 0 );

        Octant octant;
        octant.width = mWidth / numOctantsX;
        octant.height = mHeight / numOctantsY;
        octant.depth = mDepth / numOctantsZ;

        const Vector3 voxelOrigin = mRegionToVoxelize.getMinimum();
        const Vector3 voxelCellSize = mRegionToVoxelize.getSize() /
                                      Vector3( (Real)numOctantsX, (Real)numOctantsY, (Real)numOctantsZ );

        for( uint32 x = 0u; x < numOctantsX; ++x )
        {
            octant.x = x * octant.width;
            for( uint32 y = 0u; y < numOctantsY; ++y )
            {
                octant.y = y * octant.height;
                for( uint32 z = 0u; z < numOctantsZ; ++z )
                {
                    octant.z = z * octant.depth;

                    Vector3 octantOrigin = Vector3( (Real)x, (Real)y, (Real)z ) * voxelCellSize;
                    octantOrigin += voxelOrigin;
                    octant.region.setExtents( octantOrigin, octantOrigin + voxelCellSize );
                    mOctants.push_back( octant );
                }
            }
        }
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::clearVoxels()
    {
        OgreProfileGpuBegin( "VCT Voxelization Clear" );
        float fClearValue[4];
        uint32 uClearValue[4];
        memset( fClearValue, 0, sizeof( fClearValue ) );
        memset( uClearValue, 0, sizeof( uClearValue ) );

        mResourceTransitions.clear();
        mComputeTools->prepareForUavClear( mResourceTransitions, mAlbedoVox );
        mComputeTools->prepareForUavClear( mResourceTransitions, mEmissiveVox );
        mComputeTools->prepareForUavClear( mResourceTransitions, mMetalVox );
        mComputeTools->prepareForUavClear( mResourceTransitions, mAccumValVox );
        // Jahshaka fork ad452604a+155a56bf8+0338ca7f2+c4c80b5f7 (was 0065): the sums start at zero, every build.
        mComputeTools->prepareForUavClear( mResourceTransitions, mMergeAccumTex );
        for( size_t h = 0u; h < 2u; ++h )
        {
            mComputeTools->prepareForUavClear( mResourceTransitions, mCoverageVox[h] );
            mComputeTools->prepareForUavClear( mResourceTransitions, mPositionVox[h] );
            mComputeTools->prepareForUavClear( mResourceTransitions, mEmitVox[h] );
        }
        for( size_t a = 0u; a < 3u; ++a )
        {
            mComputeTools->prepareForUavClear( mResourceTransitions, mHalfSideVox[a] );
            mComputeTools->prepareForUavClear( mResourceTransitions, mHalfNrmVox[a] );
        }
        mComputeTools->prepareForUavClear( mResourceTransitions, mHalfMarkVox );
        mRenderSystem->executeResourceTransition( mResourceTransitions );

        jahshaka::engine::detail::photonClearUavFloat( mComputeTools, mAlbedoVox, fClearValue );
        jahshaka::engine::detail::photonClearUavFloat( mComputeTools, mEmissiveVox, fClearValue );
        jahshaka::engine::detail::photonClearUavFloat( mComputeTools, mMetalVox, fClearValue );
        jahshaka::engine::detail::photonClearUavUint( mComputeTools, mAccumValVox, uClearValue );
        jahshaka::engine::detail::photonClearUavUint( mComputeTools, mMergeAccumTex, uClearValue );
        for( size_t h = 0u; h < 2u; ++h )
        {
            jahshaka::engine::detail::photonClearUavFloat( mComputeTools, mCoverageVox[h], fClearValue );
            jahshaka::engine::detail::photonClearUavFloat( mComputeTools, mPositionVox[h], fClearValue );
            jahshaka::engine::detail::photonClearUavFloat( mComputeTools, mEmitVox[h], fClearValue );
        }
        // VOXEL-R13: no face - the centroid at 0 (never read: a half without coverage), the normal the axis (0.5 0.5)
        const float fClearHalfNrm[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
        for( size_t a = 0u; a < 3u; ++a )
        {
            jahshaka::engine::detail::photonClearUavFloat( mComputeTools, mHalfSideVox[a], fClearValue );
            jahshaka::engine::detail::photonClearUavFloat( mComputeTools, mHalfNrmVox[a], fClearHalfNrm );
        }
        // (every voxel UNJUDGED: its geometry is new - the judge marks it before the injection lights it)
        const uint32 uUnjudged[4] = { kHalfMarkUnjudged, 0u, 0u, 0u };
        jahshaka::engine::detail::photonClearUavUint( mComputeTools, mHalfMarkVox, uUnjudged );
        OgreProfileGpuEnd( "VCT Voxelization Clear" );
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::setResolution( uint32 width, uint32 height, uint32 depth )
    {
        destroyVoxelTextures();
        mWidth = width;
        mHeight = height;
        mDepth = depth;
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::setInstanceSource( UavBufferPacked *records, UavBufferPacked *ranges )
    {
        mRecords = records;
        mRanges = ranges;
        // The read-only VIEW is the records buffer's own (cached on it, destroyed with
        // it), so it is re-taken on every bind rather than kept across a host's grow.
        mRecordsAsTex = records ? records->getAsReadOnlyBufferView() : 0;
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::computePartitionAabbs( HlmsManager *hlmsManager, RenderSystem *renderSystem,
                                              UavBufferPacked *geometryRows,
                                              TexBufferPacked *partitions,
                                              UavBufferPacked *outAabbs, uint32 numPartitions )
    {
        if( !numPartitions || !geometryRows || !partitions || !outAabbs || !hlmsManager ||
            !renderSystem )
        {
            return;
        }
        OgreProfile( "PhotonVoxelizer::computePartitionAabbs" );

        HlmsCompute *hlmsCompute = hlmsManager->getComputeHlms();
        HlmsComputeJob *job = hlmsCompute->findComputeJob( "VCT/AabbCalculator" );

        // ONE WORKGROUP WALKS EVERY PARTITION (the job's own shape: its body loops
        // meshStart..meshEnd and reduces each partition across the whole group), sized
        // to the device's widest group axis exactly as upstream sized it.
        const RenderSystemCapabilities *caps = renderSystem->getCapabilities();
        job->setThreadsPerGroup( caps->getMaxThreadsPerThreadgroupAxis()[0], 1u, 1u );

        renderSystem->endRenderPassDescriptor();

        DescriptorSetUav::BufferSlot bufferSlot( DescriptorSetUav::BufferSlot::makeEmpty() );
        bufferSlot.buffer = geometryRows;
        bufferSlot.access = ResourceAccess::Read;
        job->_setUavBuffer( 0, bufferSlot );
        bufferSlot.buffer = outAabbs;
        bufferSlot.access = ResourceAccess::Write;
        job->_setUavBuffer( 1, bufferSlot );

        DescriptorSetTexture2::BufferSlot texBufSlot( DescriptorSetTexture2::BufferSlot::makeEmpty() );
        texBufSlot.buffer = partitions;
        job->setTexBuffer( 0, texBufSlot );

        const uint32 meshRange[2] = { 0u, numPartitions };
        ShaderParams::Param paramMeshRange;
        paramMeshRange.name = "meshStart_meshEnd";
        paramMeshRange.setManualValue( meshRange, 2u );
        ShaderParams &shaderParams = job->getShaderParams( "default" );
        shaderParams.mParams.clear();
        shaderParams.mParams.push_back( paramMeshRange );
        shaderParams.setDirty();

        OgreProfileGpuBegin( "VCT partition AABBs" );
        // RECORDED (photon/PhotonDispatch.h): its barriers and its dispatch in photon_update.
        jahshaka::engine::detail::photonDispatch( hlmsCompute, job, renderSystem );
        OgreProfileGpuEnd( "VCT partition AABBs" );

        // The buffers are the caller's and the job is shared: leave nothing bound.
        job->clearUavBuffers();
        job->clearTexBuffers();
    }
    //-------------------------------------------------------------------------
    PhotonVoxelizer::VolumeSet PhotonVoxelizer::liveVolumes() const
    {
        VolumeSet v;
        v.albedo = mAlbedoVox;
        v.emissive = mEmissiveVox;
        v.metal = mMetalVox;
        v.accumVal = mAccumValVox;
        for( size_t h = 0u; h < 2u; ++h )
        {
            v.coverage[h] = mCoverageVox[h];
            v.position[h] = mPositionVox[h];
            v.emit[h] = mEmitVox[h];
        }
        for( size_t a = 0u; a < 3u; ++a )
        {
            v.halfSide[a] = mHalfSideVox[a];
            v.halfNrm[a] = mHalfNrmVox[a];
        }
        v.halfMark = mHalfMarkVox;
        return v;
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::bindVolumes( const VolumeSet &v, bool hasTypedUavs )
    {
        for( size_t i = 0; i < sizeof( mComputeJobs ) / sizeof( mComputeJobs[0] ); ++i )
        {
            // THE GEOMETRY TABLE, the same for every variant (the format is a field of
            // a row, not a permutation).
            DescriptorSetUav::BufferSlot bufferSlot( DescriptorSetUav::BufferSlot::makeEmpty() );
            bufferSlot.buffer = mGeometryBuffer;
            bufferSlot.access = ResourceAccess::Read;
            mComputeJobs[i]->_setUavBuffer( 0, bufferSlot );

            // THE RANGES (U1): each dispatch's (start, count) into the records, written
            // by the host's gather on the device. Beside the geometry table and NOT
            // after the images: Ogre's compute root layout packs a job's UAV buffers
            // and UAV textures as two contiguous ranges (HlmsComputeJob::
            // setupRootLayout), so a buffer after the images would leave the images'
            // bindings undeclared. The shader's instance LOOP BOUND comes
            // from here - which is all the count needs to be, because the dispatch's
            // thread count is the octant's and never the instance count's.
            bufferSlot.buffer = mRanges;
            bufferSlot.access = ResourceAccess::Read;
            mComputeJobs[i]->_setUavBuffer( 1, bufferSlot );

            DescriptorSetUav::TextureSlot uavSlot( DescriptorSetUav::TextureSlot::makeEmpty() );
            uavSlot.access = ResourceAccess::ReadWrite;

            uavSlot.texture = v.albedo;
            if( hasTypedUavs )
                uavSlot.pixelFormat = v.albedo->getPixelFormat();
            else
                uavSlot.pixelFormat = PFG_R32_UINT;
            uavSlot.access = ResourceAccess::ReadWrite;
            mComputeJobs[i]->_setUavTexture( 2, uavSlot );

            uavSlot.texture = v.emissive;
            if( hasTypedUavs )
                uavSlot.pixelFormat = v.emissive->getPixelFormat();
            else
                uavSlot.pixelFormat = PFG_R32_UINT;
            uavSlot.access = ResourceAccess::ReadWrite;
            mComputeJobs[i]->_setUavTexture( 3, uavSlot );

            // Jahshaka fork ad452604a+155a56bf8+0338ca7f2+c4c80b5f7 (was 0065): THIS SLOT WAS THE TRIANGLE COUNTER and is now the
            // per-voxel INTEGER ACCUMULATOR the merge sums into (the count rides in
            // it). Same slot, same uimage3D, so this job's binding shape — and the
            // Vulkan root layout Ogre derives from it — is exactly the pin's. That
            // is not cosmetic: a separate VCT/VoxelResolve compute job was tried
            // first and corrupted the descriptor set of the job dispatched after it
            // (VUID-VkWriteDescriptorSet-descriptorType-00319 on LightInjection's
            // `lightVoxel`, then VK_ERROR_DEVICE_LOST on the Showroom samples).
            uavSlot.texture = v.accumVal;
            uavSlot.pixelFormat = v.accumVal->getPixelFormat();
            uavSlot.access = ResourceAccess::ReadWrite;
            mComputeJobs[i]->_setUavTexture( 4, uavSlot );

            // Jahshaka fork ad452604a+155a56bf8+0338ca7f2+c4c80b5f7 (was 0065): the per-voxel INTEGER ACCUMULATOR the merge
            // sums into (R32_UINT, twenty-six texels per voxel — see
            // VoxelMerge_piece_cs.any for why it is not RGBA32_UINT).
            uavSlot.texture = mMergeAccumTex;
            uavSlot.pixelFormat = mMergeAccumTex->getPixelFormat();
            uavSlot.access = ResourceAccess::ReadWrite;
            mComputeJobs[i]->_setUavTexture( 5, uavSlot );

            // Jahshaka (PHOTON-VOXEL-3/-4): the coverage per half-axis (7, 8) and the
            // surface position per half (9, 10) the resolve writes.
            for( size_t h = 0u; h < 2u; ++h )
            {
                uavSlot.texture = v.coverage[h];
                uavSlot.pixelFormat = v.coverage[h]->getPixelFormat();
                uavSlot.access = ResourceAccess::Write;
                mComputeJobs[i]->_setUavTexture( uint8( 6u + h ), uavSlot );
                uavSlot.texture = v.position[h];
                uavSlot.pixelFormat = v.position[h]->getPixelFormat();
                uavSlot.access = ResourceAccess::Write;
                mComputeJobs[i]->_setUavTexture( uint8( 8u + h ), uavSlot );
            }

            // Jahshaka (METAL-BOUNCE-1): the metal (11), written by the resolve beside the albedo.
            uavSlot.texture = v.metal;
            if( hasTypedUavs )
                uavSlot.pixelFormat = v.metal->getPixelFormat();
            else
                uavSlot.pixelFormat = PFG_R32_UINT;
            uavSlot.access = ResourceAccess::Write;
            mComputeJobs[i]->_setUavTexture( 10u, uavSlot );

            // Jahshaka (JUNCTION-NORMAL-1): the emissive factor per half-axis (12, 13), written by the resolve.
            for( size_t h = 0u; h < 2u; ++h )
            {
                uavSlot.texture = v.emit[h];
                uavSlot.pixelFormat = v.emit[h]->getPixelFormat();
                uavSlot.access = ResourceAccess::Write;
                mComputeJobs[i]->_setUavTexture( uint8( 11u + h ), uavSlot );
            }
            // VOXEL-R13 stage 1: the halves' own faces (14..16 the centroids, 17..19 the normals), written by the resolve.
            for( size_t a = 0u; a < 3u; ++a )
            {
                uavSlot.texture = v.halfSide[a];
                uavSlot.pixelFormat = v.halfSide[a]->getPixelFormat();
                uavSlot.access = ResourceAccess::Write;
                mComputeJobs[i]->_setUavTexture( uint8( 13u + a ), uavSlot );
                uavSlot.texture = v.halfNrm[a];
                uavSlot.pixelFormat = v.halfNrm[a]->getPixelFormat();
                uavSlot.access = ResourceAccess::Write;
                mComputeJobs[i]->_setUavTexture( uint8( 16u + a ), uavSlot );
            }

            DescriptorSetTexture2::BufferSlot texBufSlot(
                DescriptorSetTexture2::BufferSlot::makeEmpty() );
            texBufSlot.buffer = mRecordsAsTex;
            mComputeJobs[i]->setTexBuffer( 0, texBufSlot );
        }

    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::dispatchOctants()
    {
        const uint32 numBuckets = static_cast<uint32>( mVctMaterial->getNumBuckets() );
        HlmsCompute *hlmsCompute = mHlmsManager->getComputeHlms();
        mLastDispatchCount = 0u;

        const uint32 *threadsPerGroup = mComputeJobs[0]->getThreadsPerGroup();

        ShaderParams::Param paramRange;
        ShaderParams::Param paramVoxelOrigin;
        ShaderParams::Param paramVoxelCellSize;
        ShaderParams::Param paramVoxelPixelOrigin;
        ShaderParams::Param paramPixelsToWrite;
        ShaderParams::Param paramStoreBase;

        paramRange.name = "rangeIdx_pad";
        paramStoreBase.name = "voxelStoreBase";
        paramVoxelOrigin.name = "voxelOrigin";
        paramVoxelCellSize.name = "voxelCellSize";
        paramVoxelPixelOrigin.name = "voxelPixelOrigin";
        paramPixelsToWrite.name = "voxelPixelsToWrite";

        paramVoxelCellSize.setManualValue( getVoxelCellSize() );

        OgreProfileGpuBegin( "VCT Voxelization Jobs" );

        // THE EMISSIVE'S MAX PRE-PASS FIRST (PHOTON-7 stage 10-3, R2: energy is conserved): every (octant, bucket)
        // whose rows emit, the job's EmissiveMax variant - each voxel's brightest emissive contribution into the merge
        // accumulator's channel 26 (an atomicMax: order-free), which the sum pass below quantises the emissive
        // relative to. The clamp at 16 it replaces cut every emitter over 16 (gi.emitter_energy). Its cost: one more
        // dispatch per emitting bucket and octant (most scenes: a few), none for a scene without emitters.
        for( uint32 pass = 0u; pass < 2u; ++pass )
        {
        const bool maxPass = pass == 0u;
        // ONE DISPATCH PER (octant, bucket), where a bucket is one of the STORE's
        // material pools. The order is the store's bucket order, which is a stable
        // order; fork ad452604a+155a56bf8+0338ca7f2+c4c80b5f7 (was 0065)'s order-independent merge means it decides nothing about
        // the voxels anyway.
        const uint32 numOctants = static_cast<uint32>( mOctants.size() );
        for( uint32 octantIdx = 0u; octantIdx < numOctants; ++octantIdx )
        {
            const Octant &octant = mOctants[octantIdx];
            for( uint32 bucketIdx = 0u; bucketIdx < numBuckets; ++bucketIdx )
            {
                if( maxPass && !mVctMaterial->getBucketAnyEmission( bucketIdx ) )
                    continue;
                const bool hasDiffuse = mVctMaterial->getBucketHasDiffuse( bucketIdx );
                const bool hasEmissive = mVctMaterial->getBucketHasEmissive( bucketIdx );
                uint32 variant = maxPass ? uint32( PhotonVoxelizerJobSetting::EmissiveMax ) : 0u;
                if( hasDiffuse )
                    variant |= PhotonVoxelizerJobSetting::HasDiffuseTex;
                if( hasEmissive )
                    variant |= PhotonVoxelizerJobSetting::HasEmissiveTex;
                HlmsComputeJob *job = mComputeJobs[variant];

                // ROUNDED UP, with the bounds guard writing exactly the octant (ENGINE-UPGRADE-U5
                // stage 1): a scroll's slab is the step in cells, which is no multiple of four.
                job->setNumThreadGroups(
                    std::max( 1u, ( octant.width + threadsPerGroup[0] - 1u ) / threadsPerGroup[0] ),
                    std::max( 1u, ( octant.height + threadsPerGroup[1] - 1u ) / threadsPerGroup[1] ),
                    std::max( 1u, ( octant.depth + threadsPerGroup[2] - 1u ) / threadsPerGroup[2] ) );

                job->setConstBuffer( 0, mVctMaterial->getBucketBuffer( bucketIdx ) );

                if( variant & ( PhotonVoxelizerJobSetting::HasDiffuseTex | PhotonVoxelizerJobSetting::HasEmissiveTex ) )
                {
                    DescriptorSetTexture2::TextureSlot texSlot(
                        DescriptorSetTexture2::TextureSlot::makeEmpty() );
                    texSlot.texture = mVctMaterial->getTexturePool();
                    HlmsSamplerblock samplerblock;
                    samplerblock.setAddressingMode( TAM_WRAP );
                    job->setTexture( 1u, texSlot, &samplerblock );
                }

                const uint32 range[2] = { rangeIndex( octantIdx, bucketIdx, numBuckets ), 0u };
                const uint32 voxelPixelOrigin[3] = { octant.x, octant.y, octant.z };

                paramRange.setManualValue( range, 2u );
                paramVoxelOrigin.setManualValue( octant.region.getMinimum() );
                paramVoxelPixelOrigin.setManualValue( voxelPixelOrigin, 3u );
                const uint32 pixelsToWrite[3] = { octant.width, octant.height, octant.depth };
                paramPixelsToWrite.setManualValue( pixelsToWrite, 3u );
                const int32 storeBase[4] = { octant.storeBase[0], octant.storeBase[1], octant.storeBase[2],
                                             int32( octant.storeAxis ) };
                paramStoreBase.setManualValue( storeBase, 4u );

                ShaderParams &shaderParams = job->getShaderParams( "default" );
                shaderParams.mParams.clear();
                shaderParams.mParams.push_back( paramRange );
                shaderParams.mParams.push_back( paramVoxelOrigin );
                shaderParams.mParams.push_back( paramVoxelCellSize );
                shaderParams.mParams.push_back( paramVoxelPixelOrigin );
                shaderParams.mParams.push_back( paramPixelsToWrite );
                shaderParams.mParams.push_back( paramStoreBase );
                shaderParams.setDirty();

                jahshaka::engine::detail::photonDispatch( hlmsCompute, job, mRenderSystem );
                if( !maxPass )
                    ++mLastDispatchCount;   // (the voxelisation's own dispatches; the pre-pass's are its overhead)
            }
        }
        }

        OgreProfileGpuEnd( "VCT Voxelization Jobs" );

        // The dispatches are recorded; the host's buffers may be grown before the next
        // build, so nothing of theirs stays bound in the shared jobs.
        clearComputeJobResources();
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::setChunkOctants( const CellBox *chunks, size_t count,
                                           const Vector3 &targetOrigin )
    {
        OGRE_ASSERT_LOW( count > 0u && count <= 8u );
        // THE SAME ARITHMETIC AS A WHOLE BUILD'S, so a chunk's voxels are the whole build's bits:
        // a voxel's corner is origin + cell x id in the shader, and with the chunk's origin at
        // targetOrigin + cell x lo every term is an exact multiple of a dyadic cell (the shipped
        // tables' cells all are) - the same float as targetOrigin + cell x ( lo + id ).
        const Vector3 cell = getVoxelCellSize();
        mOctants.clear();
        mOctants.reserve( count );
        for( size_t i = 0u; i < count; ++i )
        {
            const CellBox &c = chunks[i];
            Octant octant;
            octant.x = c.x;
            octant.y = c.y;
            octant.z = c.z;
            octant.width = c.w;
            octant.height = c.h;
            octant.depth = c.d;
            octant.storeAxis = c.storeAxis;
            for( int a = 0; a < 3; ++a )
                octant.storeBase[a] = c.storeBase[a];
            const Vector3 lo = targetOrigin + cell * Vector3( Real( c.x ), Real( c.y ), Real( c.z ) );
            const Vector3 hi = targetOrigin + cell * Vector3( Real( c.x + c.w ), Real( c.y + c.h ),
                                                              Real( c.z + c.d ) );
            octant.region.setExtents( lo, hi );
            mOctants.push_back( octant );
        }
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::restoreOctants()
    {
        if( mNumOctantsX )
            dividideOctants( mNumOctantsX, mNumOctantsY, mNumOctantsZ );
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::buildChunks( const VolumeSet &target )
    {
        OgreProfile( "PhotonVoxelizer::buildChunks" );
        OgreProfileGpuBegin( "VCT scroll chunks" );
        OGRE_ASSERT_LOW( !mOctants.empty() );
        mRenderSystem->endRenderPassDescriptor();
        createVoxelTextures();   // a no-op on a built voxeliser: the scroll follows a whole build
        const uint32 numBuckets =
            mVctMaterial ? static_cast<uint32>( mVctMaterial->getNumBuckets() ) : 0u;
        // NOTHING TO VOXELISE: the chunks' cells stay as the scroll's begin cleared them - the
        // honest empty picture, as build() leaves it.
        if( !mGeometryBuffer || !mRecords || !mRecordsAsTex || !mRanges || !numBuckets )
        {
            mLastDispatchCount = 0u;
            OgreProfileGpuEnd( "VCT scroll chunks" );
            return;
        }
        const bool hasTypedUavs = mRenderSystem->getCapabilities()->hasCapability( RSC_TYPED_UAV_LOADS );
        bindVolumes( target, hasTypedUavs );
        // THE MERGE'S SUMS START AT ZERO for this build, as clearVoxels() starts them for a whole
        // one: the accumulator is scratch of ONE build, shared by every voxeliser of this size.
        uint32 uClearValue[4] = { 0u, 0u, 0u, 0u };
        mResourceTransitions.clear();
        mComputeTools->prepareForUavClear( mResourceTransitions, mMergeAccumTex );
        mRenderSystem->executeResourceTransition( mResourceTransitions );
        jahshaka::engine::detail::photonClearUavUint( mComputeTools, mMergeAccumTex, uClearValue );
        dispatchOctants();
        OgreProfileGpuEnd( "VCT scroll chunks" );
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::finishScroll( const Aabb &newRegion )
    {
        setRegionToVoxelize( newRegion );
        generateMips();
    }
    //-------------------------------------------------------------------------
    void PhotonVoxelizer::build( SceneManager *sceneManager )
    {
        // The scene manager is no longer needed here: build() converts no material (the
        // owner does, in its own bracket, before it gathers), so it touches no temp
        // resource and walks no item. Kept in the signature because it is upstream's.
        (void)sceneManager;
        OgreProfile( "PhotonVoxelizer::build" );
        OgreProfileGpuBegin( "VCT build" );

        OGRE_ASSERT_LOW( !mOctants.empty() );

        mRenderSystem->endRenderPassDescriptor();

        createVoxelTextures();

        // NOTHING TO VOXELISE: no geometry rows, no instance source, or a store that
        // has converted no material. The volumes are cleared and that is the honest
        // empty picture. (A source with zero records is NOT this case - its dispatches
        // run, each looping over none; the host cannot know the counts without a
        // readback, and the thread count is the octant's, so there is nothing to size.)
        const uint32 numBuckets =
            mVctMaterial ? static_cast<uint32>( mVctMaterial->getNumBuckets() ) : 0u;
        if( !mGeometryBuffer || !mRecords || !mRecordsAsTex || !mRanges || !numBuckets )
        {
            mLastDispatchCount = 0u;
            clearVoxels();
            // The coverage's mips are read by the cone march's kernel: an empty store is
            // empty at every mip.
            generateMips();
            OgreProfileGpuEnd( "VCT build" );
            return;
        }

        const bool hasTypedUavs = mRenderSystem->getCapabilities()->hasCapability( RSC_TYPED_UAV_LOADS );
        bindVolumes( liveVolumes(), hasTypedUavs );

        clearVoxels();
        dispatchOctants();

        // Jahshaka (ENGINE-UPGRADE-ASYNC-3 stage 1): THE COUNT VOLUME STAYS RESIDENT, like the merge
        // accumulator beside it. Upstream returned it to storage after every build and made it
        // resident again at the next: a texture creation (its first layout transition, a
        // graphics-queue command) inside the GI region on every build, for 2 bytes a voxel
        // (0.5 MB at 64^3).

        // THE MERGE ACCUMULATOR STAYS RESIDENT (Jahshaka fork ad452604a+0338ca7f2+c4c80b5f7 (was 0071)). fork ad452604a+155a56bf8+0338ca7f2+c4c80b5f7 (was 0065)
        // gave it upstream's transient treatment: OnStorage at the end of every
        // build(), Resident at the start of the next one. On NVIDIA 595.84 that
        // per-build create/destroy of a large 3D storage image, while the
        // dispatches that wrote the previous one may still be executing, HANGS
        // THE CHANNEL: NVRM Xid 109 CTX SWITCH TIMEOUT -> VK_ERROR_DEVICE_LOST.
        // Measured (lane XID-2, the owner's own sequence scripted -- hide and
        // show a plane in an Epic scene, 100 cycles a run): 4/4 and 6/6 runs
        // lost the device with the round trip, 0/6 and 0/6 without it, every
        // failure carrying a kernel Xid line from that pid and no passing run
        // ever carrying one. It is NOT the delayed-block reuse window (fork b028638c1
        // (was 0067)'s subject: a 16-frame window still hangs 4/6), NOT the 512 MB
        // force-flush (disabled: 6/6), NOT the cached image views (purged on
        // residency loss: 6/6) and NOT the ray-query tier (the tier closed: 6/6).
        // Keeping the image alive is the only arm that cures it, and it is also
        // the right design: under a cascade chain a build happens every frame or
        // two, so the residency round trip never actually saves anything -- it
        // only returns memory the next build immediately asks for again.
        // THE COST is one accumulator per volume SIZE, held while any voxeliser of that
        // size lives: width * height * depth * 28 * 4 bytes (29.4 MB at 64^3, 235 MB at
        // 128^3), shared by every cascade of that size (SPEED-VR-MEM, acquireMergeAccum).

        generateMips();

        OgreProfileGpuEnd( "VCT build" );
    }
    //-------------------------------------------------------------------------
    /// Jahshaka (ENGINE-UPGRADE-ASYNC-3 stage 1): THE MIP CHAINS ON COMPUTE (PhotonMipChain.h), in
    /// the order the blits ran. A volume whose level count is one (the albedo without area-light
    /// shadows, the emissive without mNeedsAllMipmaps) writes nothing.
    void PhotonVoxelizer::generateMips()
    {
        PhotonMipChain::generate( mHlmsManager, mRenderSystem, mAlbedoVox );
        for( size_t h = 0u; h < 2u; ++h )
        {
            PhotonMipChain::generate( mHlmsManager, mRenderSystem, mCoverageVox[h] );
            // (level 0 is cell-relative: level 1 restores each child's cell index from its coverage)
            PhotonMipChain::generate( mHlmsManager, mRenderSystem, mPositionVox[h], mCoverageVox[h] );
        }
        PhotonMipChain::generate( mHlmsManager, mRenderSystem, mEmissiveVox );
    }
}  // namespace Ogre

// THE ESTIMATOR CENSUS (scripts/census.py; the lead repo's SPECS/PHOTON_REBUILD_SPEC.md E1): the staged shaders this file runs, marked here because their own bytes are staged (a comment there would move the warm-up's key).
// JAH_NOT_ESTIMATE( not an estimator of light: the voxeliser: the scene's albedo and emission into the volumes, voxel_cascades' input ) covers Photon/Voxel/Voxelizer_cs.glsl, Photon/Voxel/Voxelizer_piece_cs.any, Photon/Voxel/VoxelMerge_piece_cs.any
// JAH_NOT_ESTIMATE( not an estimator of light: the voxeliser: the scene's albedo and emission into the volumes, voxel_cascades' input ) covers Photon/Voxel/AabbCalcultor_cs.glsl, Photon/Voxel/AabbCalcultor_piece_cs.any, Hlms/Jahshaka/JahVoxelGather_cs.glsl
// JAH_NOT_ESTIMATE( not an estimator of light: the voxeliser: the scene's albedo and emission into the volumes, voxel_cascades' input ) covers Hlms/Jahshaka/JahVoxelGatherScan_cs.glsl
