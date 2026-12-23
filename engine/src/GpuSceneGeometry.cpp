// GpuSceneGeometry.cpp - the geometry row's describer (GpuSceneGeometry.h).
#include "GpuSceneGeometry.h"

#include "OgreLogManager.h"
#include "OgreSubMesh2.h"
#include "Vao/OgreIndexBufferPacked.h"
#include "Vao/OgreVaoManager.h"
#include "Vao/OgreVertexArrayObject.h"
#include "Vao/OgreVertexBufferPacked.h"

#include <algorithm>
#include <cstring>

namespace Ogre
{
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
    /// The normal / uv formats a geometry row can name, mirrored in
    /// Voxelizer_piece_cs.any. A FORMAT IS DATA, NOT A SHADER PERMUTATION: the old
    /// `compressed_vertex_format` property existed only because this class chose the
    /// format itself when it repacked every mesh.
    namespace GeomFlag
    {
        enum GeomFlag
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
    bool describeGeometryRow( const MeshPtr &mesh, uint32 level, uint32 submesh,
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
                        ? GeomFlag::Index32bit
                        : 0u;

        // A SEMANTIC IN ANOTHER SOURCE BUFFER IS TREATED AS ABSENT, which is exactly
        // what the deleted download path did when its helper returned no data for one
        // (normal fell back to UNIT_Y, uv to zero). One row carries one vertex address;
        // a second source would need a second, and no mesh this engine bakes has one.
        size_t normSource = 0u, normOffset = 0u;
        const VertexElement2 *normElem = vao->findBySemantic( VES_NORMAL, normSource, normOffset );
        if( normElem && normSource == posSource )
        {
            uint32 fmt = GeomFlag::NormalNone;
            if( normElem->mType == VET_FLOAT3 || normElem->mType == VET_FLOAT4 )
                fmt = GeomFlag::NormalFloat3;
            else if( normElem->mType == VET_SHORT4_SNORM )
                fmt = GeomFlag::NormalShort4Snorm;
            else if( normElem->mType == VET_HALF4 )
                fmt = GeomFlag::NormalHalf4;
            if( fmt != GeomFlag::NormalNone )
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
            uint32 fmt = GeomFlag::UvNone;
            if( uvElem->mType == VET_FLOAT2 || uvElem->mType == VET_FLOAT3 ||
                uvElem->mType == VET_FLOAT4 )
                fmt = GeomFlag::UvFloat2;
            else if( uvElem->mType == VET_HALF2 || uvElem->mType == VET_HALF4 )
                fmt = GeomFlag::UvHalf2;
            if( fmt != GeomFlag::UvNone )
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
}  // namespace Ogre
