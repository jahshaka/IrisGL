// THE LIGHT INJECTION's SHADOW RAY TO A LAMP (PHOTON-7 10-4 R9; GATHER-TRUTH-1 stage 7, the lead's ruling on launch 32):
// the voxels' direct term asks whether a lamp's light reaches a half's face by THE OCCUPANCY RAY ITSELF
// (jah_voxel_ray.glsl, the piece JahVoxelRay: ONE ray function for the gathers and the shadows, CODING_RULES 2) - a
// pane crossed passes its transmittance as the gathers read it, a coarse hit asks the finer cascades (F2), a face that
// casts no shadow stops nothing (JAH_VOX_RAY_CASTERS, bound by the consumer). The build wraps this file as the piece
// JahInjectVisibility.
//
// THE CONSUMER'S NAMES (macros or declarations before it): p_chainSelf (the injected cascade: the ray's chain starts
// there), p_chainOrigin[j] (entry j's box corner relative to cascade 0's, metres; w its cell), p_chainRes[j] (its
// resolution, xyz; w the world distance its shell ends at), JAH_INJ_CHAIN (how many entries) and the four per-cascade
// arrays chainCovP, chainCovN, chainPosP, chainPosN (texelFetch'd at level 0); the voxel ray's macros bound over the
// chain from p_chainSelf, and the pieces JahVoxelSample and JahVoxelRay before it.
//
// THE AT-SIGN RULE: this file becomes Hlms input (the piece JahInjectVisibility), so no character of it may be the Hlms
// directive mark, comments included.

#ifndef JAH_INJECT_VISIBILITY_GLSL
#define JAH_INJECT_VISIBILITY_GLSL
/// THE CHAIN'S VOLUMES BY A CONSTANT INDEX (NONDET-1 F1). An array of sampled images indexed by a non-constant needs the
/// SPIR-V capability SampledImageArrayDynamicIndexing, which no module of ours declares (glslang never emits it), and
/// current Vulkan requires constant indices without it (VUID-StandaloneSpirv-SampledImageArrayDynamicIndexing-10128) - so
/// the shell loop's counter picks its cascade by a ladder of constant indices, at most eight (the chain's longest).
#if JAH_INJ_CHAIN > 8
#error "the chain's volumes: at most eight cascades (the ladders below)"
#endif
vec4 jahInjCovP( uint j, ivec3 iv )
{
#if JAH_INJ_CHAIN > 7
	if( j == 7u )
		return texelFetch( chainCovP[7], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 6
	if( j == 6u )
		return texelFetch( chainCovP[6], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 5
	if( j == 5u )
		return texelFetch( chainCovP[5], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 4
	if( j == 4u )
		return texelFetch( chainCovP[4], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 3
	if( j == 3u )
		return texelFetch( chainCovP[3], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 2
	if( j == 2u )
		return texelFetch( chainCovP[2], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 1
	if( j == 1u )
		return texelFetch( chainCovP[1], iv, 0 );
#endif
	return texelFetch( chainCovP[0], iv, 0 );
}
vec4 jahInjCovN( uint j, ivec3 iv )
{
#if JAH_INJ_CHAIN > 7
	if( j == 7u )
		return texelFetch( chainCovN[7], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 6
	if( j == 6u )
		return texelFetch( chainCovN[6], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 5
	if( j == 5u )
		return texelFetch( chainCovN[5], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 4
	if( j == 4u )
		return texelFetch( chainCovN[4], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 3
	if( j == 3u )
		return texelFetch( chainCovN[3], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 2
	if( j == 2u )
		return texelFetch( chainCovN[2], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 1
	if( j == 1u )
		return texelFetch( chainCovN[1], iv, 0 );
#endif
	return texelFetch( chainCovN[0], iv, 0 );
}
vec4 jahInjPosP( uint j, ivec3 iv )
{
#if JAH_INJ_CHAIN > 7
	if( j == 7u )
		return texelFetch( chainPosP[7], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 6
	if( j == 6u )
		return texelFetch( chainPosP[6], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 5
	if( j == 5u )
		return texelFetch( chainPosP[5], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 4
	if( j == 4u )
		return texelFetch( chainPosP[4], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 3
	if( j == 3u )
		return texelFetch( chainPosP[3], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 2
	if( j == 2u )
		return texelFetch( chainPosP[2], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 1
	if( j == 1u )
		return texelFetch( chainPosP[1], iv, 0 );
#endif
	return texelFetch( chainPosP[0], iv, 0 );
}
vec4 jahInjPosN( uint j, ivec3 iv )
{
#if JAH_INJ_CHAIN > 7
	if( j == 7u )
		return texelFetch( chainPosN[7], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 6
	if( j == 6u )
		return texelFetch( chainPosN[6], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 5
	if( j == 5u )
		return texelFetch( chainPosN[5], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 4
	if( j == 4u )
		return texelFetch( chainPosN[4], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 3
	if( j == 3u )
		return texelFetch( chainPosN[3], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 2
	if( j == 2u )
		return texelFetch( chainPosN[2], iv, 0 );
#endif
#if JAH_INJ_CHAIN > 1
	if( j == 1u )
		return texelFetch( chainPosN[1], iv, 0 );
#endif
	return texelFetch( chainPosN[0], iv, 0 );
}

/// THE TRANSMITTANCE from the half's face `sW` (metres from THIS cascade's box corner, in voxel `ivSelf` of it; `nW` the
/// half's unit normal, the lamp on its side) along the unit direction `w` to the lamp at `tEnd` metres (a directional
/// light: past every box, 1e30) - THE OCCUPANCY RAY through the chain from this cascade on, on the world's fixed shells
/// (its first, this cascade's D: jahVoxelRay's firstShellC0). Its start is the gathers' (jahVoxelStartLift: one cell of
/// this cascade off the face, never through a face looking back); the voxel's own cell is the ray's own (a face in front
/// it crosses there blocks it). A HIT stops the light; an ESCAPE (past the last cascade: the sun unoccluded) or a lamp
/// REACHED passes what the panes it crossed passed; a ray no cascade held passes it whole (the chain knows nothing past
/// it: the march's old answer); an EXHAUSTED ray is no sample, so no light (an unknown is never open).
float jahInjectVisibility( vec3 sW, vec3 nW, vec3 w, float tEnd, ivec3 ivSelf )
{
	const float boxM = p_chainOrigin[p_chainSelf].w * p_chainRes[p_chainSelf].x;   // (the chain's cascades are cubes)
	const vec3 surfLS = sW * ( 1.0f / boxM );
	const float epsC0 = jahVoxelStartLift( surfLS, nW, JAH_VOX_INVRES( 0 ).x );
	const JahVoxelRayResult r = jahVoxelRay( surfLS + nW * epsC0, w, surfLS, nW, epsC0, ivec4( ivSelf, 1 ),
											 p_chainRes[p_chainSelf].w / boxM, 0.0f, tEnd < 1e30f ? tEnd / boxM : 0.0f,
											 p_chainSelf == 0u );
	if( r.exitReason == kJahRayHit || r.exitReason == kJahRayExhausted )
		return 0.0f;
	return clamp( r.throughput, 0.0f, 1.0f );
}

#endif   // JAH_INJECT_VISIBILITY_GLSL
