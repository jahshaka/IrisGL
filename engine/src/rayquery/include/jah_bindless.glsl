// JAH_NOT_ESTIMATE( not an estimator of light: the bindless texture read, a fetch )
// THE ONE BINDLESS READ (PHOTON-S1 ruling 1, SPECS/PHOTON_S1_DESIGN.md): Vulkan's bindless door through ONE include. This is
// the ONLY file of the engine that names GL_EXT_nonuniform_qualifier and nonuniformEXT and declares the unsized array of
// sampled texture arrays; every bindless reader (engine.bindless_nonuniform's job, the scene texture table's readers of
// PHOTON-S1 b-d) calls its functions, so WebGPU's packer (no binding arrays there) later replaces this one include behind
// the same logical array ids (source.webgpu_census holds the counts at this file's).
// THE INCLUDER defines JAH_BINDLESS_SET and JAH_BINDLESS_BINDING (the binding: unsized in the shader, PARTIALLY BOUND and
// VARIABLE-COUNT in its layout, the highest binding of its set) before the include.
#extension GL_EXT_nonuniform_qualifier : require

layout( set = JAH_BINDLESS_SET, binding = JAH_BINDLESS_BINDING ) uniform texture2DArray jahBindlessArrays[];

/// The array named by `arrayId` FILTERED at `at` (u, v, slice), `width` the footprint in the array's whole width, log2: the
/// level is width + log2 of its texels a side. The image marked as the fetch's is, and for its reason.
vec4 jahBindlessSample( uint arrayId, vec3 at, float width, sampler s )
{
	const ivec2 side = textureSize( nonuniformEXT( sampler2DArray( jahBindlessArrays[nonuniformEXT( arrayId )], s ) ), 0 ).xy;
	return textureLod( nonuniformEXT( sampler2DArray( jahBindlessArrays[nonuniformEXT( arrayId )], s ) ), at,
					   width + 0.5 * log2( float( side.x ) * float( side.y ) ) );
}

/// The texel `at` (x, y, slice) at mip `lod` of the array named by `arrayId` - an index that may differ lane to lane.
/// The combined image the fetch reads is itself nonuniformEXT: glslang does not carry the index's NonUniform through the
/// sampler2DArray constructor, and the fetch's image operand must carry it (VUID-RuntimeSpirv-subgroupSize-10149;
/// source.bindless_nonuniform_spirv reads the decoration in the built SPIR-V).
vec4 jahBindlessFetch( uint arrayId, ivec3 at, int lod, sampler s )
{
	return texelFetch( nonuniformEXT( sampler2DArray( jahBindlessArrays[nonuniformEXT( arrayId )], s ) ), at, lod );
}
