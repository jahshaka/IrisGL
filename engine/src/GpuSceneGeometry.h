// GpuSceneGeometry.h - THE GPU SCENE's GEOMETRY ROW: where one (mesh, level, submesh)'s vertices and indices live, and the
// one describer that writes it. The raster's cut, the ray tier, the skin pass and the referee read it (jah_geom_rows.glsl).
#pragma once

#include "OgreMesh2.h"

namespace Ogre
{
    class VaoManager;

    /** JAHSHAKA (ATOM P4) - ONE (mesh, LOD level, submesh)'s GEOMETRY, AS THE
        SHADER READS IT. std430, 48 bytes, three uvec4 lanes so C++ and GLSL agree
        with no padding rule to remember.

        THE WHOLE POINT OF THIS STRUCT is that it holds ADDRESSES, not data. The
        voxelizer used to download every mesh's vertices to the CPU, unpack them to
        8 floats each and upload the result into a private buffer, once per build();
        indices were copied GPU-side into two more private buffers. All of it is
        gone: a row names where the RASTER's vertices and indices already live
        (VaoManager::getBufferDeviceAddress) and how they are laid out, and the
        compute shader dereferences that through GL_EXT_buffer_reference.

        WHY THE ROW IS PER (mesh, LEVEL, submesh) AND NOT PER MESH. A LOD level is
        its own index buffer over the SAME vertex buffer, so the vertex address is
        the mesh's and the index address is the level's; and one mesh instanced at
        two distances is now voxelized at two levels in the same build (the finest
        request no longer wins for every instance of a mesh - AT-A10). A submesh is
        its own vertex buffer entirely.
    */
    struct GeometryRow
    {
        /// Device address of vertex 0 of this submesh's vertex buffer, and of index
        /// 0 of this (submesh, level)'s index range. Split into two uint32 because
        /// shaderInt64 is not enabled on this device; GLSL rebuilds the reference
        /// from a uvec2 (GL_EXT_buffer_reference_uvec2).
        uint32 posAddress[2] = {};
        uint32 idxAddress[2] = {};
        uint32 vertexStride = 0u;   ///< bytes between vertices
        uint32 posOffset = 0u;      ///< bytes from the vertex start to VES_POSITION
        uint32 normalOffset = 0u;   ///< ditto VES_NORMAL; 0xFFFFFFFF when absent
        uint32 uvOffset = 0u;       ///< ditto VES_TEXTURE_COORDINATES; 0xFFFFFFFF absent
        /// bit 0: indices are 32-bit. bit 1: positions are float3 (always, today -
        /// reserved so a packed position format becomes data, not a permutation).
        uint32 flags = 0u;
        /// Index ELEMENTS skipped by rounding `idxAddress` down to a 4-byte
        /// boundary. A 16-bit index buffer can start at an odd uint16, and a
        /// buffer_reference of uints must be 4-byte aligned, so the address is
        /// floored and the remainder rides here - the same bookkeeping upstream's
        /// adjustIndexOffsets16 did for its private copy, now costing no copy.
        uint32 idxBias = 0u;
        uint32 padding[2] = {};
    };

    /** JAHSHAKA (ATOM P4b): DESCRIBE ONE (mesh, level, submesh) WITHOUT A VOXELIZER.

        The row is a fact about a MESH, not about a voxelisation: the same two
        addresses and the same layout serve every cascade that voxelises it and
        (phase D) the raster that draws it. So the table belongs to whoever owns
        meshes - the host's GPU scene, which writes one row per (mesh, level,
        submesh) ONCE when the mesh is first attached - and this is the describer
        it calls. The voxelizer used to rebuild the whole table on EVERY build()
        of EVERY cascade, which is a CPU walk over the scene's geometry per
        rebuild for data that never changes.

        THE FORMAT STAYS OGRE'S because the shader that reads it is Ogre's.
    @param level
        Clamped to the levels the submesh has.
    @return
        False - with one log line naming the mesh and the reason - when this
        (level, submesh) cannot be read in place: no index buffer, no float3
        VES_POSITION, a stride or element offset that is not a multiple of 4, or
        a device with no buffer device addresses. `out` is then untouched.
    */
    bool describeGeometryRow( const MeshPtr &mesh, uint32 level, uint32 submesh,
                                     VaoManager *vaoManager, GeometryRow &out );
}  // namespace Ogre
