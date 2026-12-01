@insertpiece( SetCrossPlatformSettings )
#extension GL_ARB_shader_group_vote: require

@insertpiece( DeclUavCrossPlatform )

@insertpiece( PreBindingsHeaderCS )

@pset( vctTexUnit, 1 )

/// Enable uses_array_bindings when there is more than one cascade
/// (hlms_num_vct_cascades can't be 0)
/// uses_array_bindings = hlms_num_vct_cascades - 1
@psub( uses_array_bindings, hlms_num_vct_cascades, 1 )

vulkan_layout( ogre_t0 ) uniform texture3D voxelAlbedoTex;
vulkan_layout( ogre_t@value(vctTexUnit) ) uniform texture3D vctProbes[@value( hlms_num_vct_cascades )];
@add( vctTexUnit, hlms_num_vct_cascades )

vulkan_layout( ogre_t@value(vctTexUnit) ) uniform texture3D vctProbeX[@value( hlms_num_vct_cascades )];
@add( vctTexUnit, hlms_num_vct_cascades )

vulkan_layout( ogre_t@value(vctTexUnit) ) uniform texture3D vctProbeY[@value( hlms_num_vct_cascades )];
@add( vctTexUnit, hlms_num_vct_cascades )

vulkan_layout( ogre_t@value(vctTexUnit) ) uniform texture3D vctProbeZ[@value( hlms_num_vct_cascades )];
@add( vctTexUnit, hlms_num_vct_cascades )

// Jahshaka (PHOTON-VOXEL-3): every cascade's PER-AXIS COVERAGE, after the probe
// arrays (VctLighting::setupBounceTextures' order): the march's mip-0 read takes the
// opacity along its cone from it.
vulkan_layout( ogre_t@value(vctTexUnit) ) uniform texture3D vctProbeCovP[@value( hlms_num_vct_cascades )];
@add( vctTexUnit, hlms_num_vct_cascades )
vulkan_layout( ogre_t@value(vctTexUnit) ) uniform texture3D vctProbeCovN[@value( hlms_num_vct_cascades )];
@add( vctTexUnit, hlms_num_vct_cascades )
// Jahshaka (PHOTON-VOXEL-4): every cascade's SURFACE POSITION, after the coverage - the
// march's gate.
vulkan_layout( ogre_t@value(vctTexUnit) ) uniform texture3D vctProbePosP[@value( hlms_num_vct_cascades )];
@add( vctTexUnit, hlms_num_vct_cascades )
vulkan_layout( ogre_t@value(vctTexUnit) ) uniform texture3D vctProbePosN[@value( hlms_num_vct_cascades )];
@add( vctTexUnit, hlms_num_vct_cascades )
// JAHSHAKA (PHOTON-WRITER-1): THE VOXELISER'S EMISSIVE VOLUME after the arrays (VctLighting::setupBounceTextures): its
// alpha is the voxel's merged roughness, which the bounce's re-emission reads. A plain Load3D, no sampler.
vulkan_layout( ogre_t@value(vctTexUnit) ) uniform texture3D voxelEmissiveTex;
@add( vctTexUnit, 1 )
// Jahshaka (METAL-BOUNCE-1): THE METAL: the F0 and Fresnel-90 weight of the specular lobe (every surface's, a
// dielectric's 0.04 too), re-emitted by the lobe's hemispherical integral. A plain Load3D, no sampler.
vulkan_layout( ogre_t@value(vctTexUnit) ) uniform texture3D voxelMetalTex;
@add( vctTexUnit, 1 )

// JAHSHAKA (PHOTON-ENV-1): THE ONE ENVIRONMENT, at the unit after the metal
// (VctLighting::setupBounceTextures binds it last, and only while the host set a
// cube - the job property jah_env). Sampled with vctProbeSampler.
@property( jah_env )
	vulkan_layout( ogre_t@value(vctTexUnit) ) uniform textureCube envCube;
	@add( vctTexUnit, 1 )
@end

vulkan( layout( ogre_s2 ) uniform sampler vctProbeSampler );

// PHOTON-7 stage 4: READ-WRITE - the pass reads back what it wrote (the store's own rounding), so a voxel at the
// float store's fixed point moves by exactly 0 and its brick can stop (PhotonBrickFeedback_cs.glsl). VOXEL-R13 stage 2:
// THE PASS'S TARGET is the half store's layout (six halves side by side), copied back over the listed bricks.
layout( vulkan( ogre_u0 ) vk_comma @insertpiece(uav0_pf_type) )
uniform restrict image3D lightVoxel;
// VOXEL-R13: THE HALF STORE's DIRECT TERMS: each half's fixed point L_q = D_q + rho G_q, read at the voxel written; and
// (GATHER-TRUTH-1 stage 1) WRITTEN where the side job marks a half hidden: its direct term zeroed with its light, so no
// reader's filtered direct twin keeps it (READ-WRITE, each invocation its own voxel's texels; the texture UAVs first).
layout( vulkan( ogre_u1 ) vk_comma @insertpiece(uav1_pf_type) )
uniform restrict image3D halfStoreDirect;
// PHOTON-7 stage 3, THE BRICK MASK (LightInjection_cs.glsl's buffer, word [1] of a brick): the most this frame's pass
// moved a voxel's total (relative), max-reduced per 8^3 brick - the feedback's per-brick change (stage 4).
layout( std430, ogre_U2 ) restrict coherent buffer jahBrickLayout { uint jahBrickMask[]; };
// PHOTON-7 stage 4, THE FEEDBACK (PhotonBrickFeedback_cs.glsl): the ACTIVE bricks this pass covers (8 groups of 4^3 a
// brick, an indirect dispatch), and their state - words 4 (the most a voxel's total moved, absolute) and 5 (the brick's
// sensitivity: its voxels' re-emission over their own code) written here.
layout( std430, ogre_U3 ) restrict readonly buffer jahFbListLayout { uint jahFbList[]; };
layout( std430, ogre_U4 ) restrict coherent buffer jahFbStateLayout { uint jahFbState[]; };
// PHOTON-7 stage 10, 10-2b: THE SIDES' GATHER BY TLAS RAYS (rayquery/rq_voxel_sides.comp, dispatched before this job over the
// same list): per listed brick slot, per voxel of it (x + 8 y + 64 z), per half, the gathered radiance at 21 bits a channel
// and the half's hidden mark, two words (rq_voxel_sides.comp's write).
layout( std430, ogre_U5 ) restrict readonly buffer jahSideGatherLayout { uint jahSideGather[]; };
// MATERIAL-SWAP-1 stage 4, THE BAND's OPERATOR BOUND: the feedback's arguments (PhotonBrickFeedback_cs.glsl's fbArgs; this
// pass's indirect dispatch reads its words 0..2) - word [17] the largest prior a' this cascade's passes met since its last
// whole build (CLEAR never clears it; PhotonVoxelLighting::resetBrickState does)
layout( std430, ogre_U6 ) restrict coherent buffer jahFbArgsLayout { uint jahFbArgs[]; };

layout( local_size_x = @value( threads_per_group_x ),
        local_size_y = @value( threads_per_group_y ),
        local_size_z = @value( threads_per_group_z ) ) in;

vulkan( layout( ogre_P0 ) uniform Params { )
	uniform float3 voxelCellSize;
	uniform float3 invVoxelResolution;
	uniform float iterationDampening;

	uniform float4 vctInvResMaxLod[@value( hlms_num_vct_cascades )];

	@property( hlms_num_vct_cascades > 1 )
		uniform float4 fromPreviousProbeToNext[@value( hlms_num_vct_cascades ) - 1][2];
	@else
		// Unused, but declare them to shut up warnings of setting non-existant params
		uniform float4 fromPreviousProbeToNext[1][2];
	@end

	// JAHSHAKA (PHOTON-ENV-1): the environment as radiance, the store's units
	// (PHOTON-7 stage 1): w = the cube's mip count (xyz the pad: the cube holds the
	// sky's gain itself, PHOTON-7 10-3 R5); and the nine-band SH in world axes.
	uniform float4 envMips;
	uniform float4 envSh[9];
	// PHOTON-7 stage 3: yz = the bricks along x and y (the mask's and the state's index); w = the Jacobi door (GATHER-TRUTH-1
	// stage 0: 1 lifts the write hold, the measuring door gi.bounceJacobi's cascades).
	uniform uint4 brickMark;
	// REDS-C2 (5): the test door gi.orbitSteps - N > 0 forces the rounding orbit to N store steps (0: the brick's measured r).
	uniform float orbitSteps;
vulkan( }; )

#define p_voxelCellSize voxelCellSize
#define p_invVoxelResolution invVoxelResolution
#define p_iterationDampening iterationDampening
#define p_vctInvResMaxLod vctInvResMaxLod
#define p_vctFromPreviousProbeToNext fromPreviousProbeToNext
#define p_envMips envMips
#define p_envSh envSh
#define p_brickMark brickMark
#define p_orbitSteps orbitSteps

@insertpiece( HeaderCS )

// THE BRICK MASK'S CHANGE (PHOTON-7 stage 3; LightInjection_cs.glsl's twin, the same text): how far a voxel's light moved,
// per channel, relative to the larger of its old and new value - one code is 1 % - over the float store's absolute floor.
float jahBrickChange( float3 a, float3 b )
{
	const float3 d = abs( b - a );
	const float3 m = max( max( abs( a ), abs( b ) ), float3( 5.9604645e-6, 5.9604645e-6, 5.9604645e-6 ) );
	float r = max( max( d.x / m.x, d.y / m.y ), d.z / m.z );
	if( ( floatBitsToUint( r ) & 0x7F800000u ) == 0x7F800000u )
		r = 1.0e30;
	return r;
}
shared uint jahBrickShared;
shared uint jahAbsShared;
shared uint jahSensShared;
shared uint jahPriorShared;
shared uint jahFluxShared;

//in uvec3 gl_NumWorkGroups;
//in uvec3 gl_WorkGroupID;
//in uvec3 gl_LocalInvocationID;
//in uvec3 gl_GlobalInvocationID;
//in uint  gl_LocalInvocationIndex;

void main()
{
    @insertpiece( BodyCS )
}
