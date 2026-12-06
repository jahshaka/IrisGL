// THE SMOOTHED SMAA's HISTORY COPY (AA-PROFILES-1 stage 3; OgreChain.cpp, the SMAA section).
//
// One quad, two targets (MRT): this frame's smoothed weights into the weights' history, this frame's luma into the
// luma's history - each read next frame by Jahshaka/SmaaSmooth. A plain texel copy in the histories' own formats
// (RGBA16_UNORM, R16_UNORM: a code in is the same code out). Not PASS_DEPTHCOPY (one texture a pass) and not
// Ogre/Copy/4xFP32 (no multiview arm).

#version ogre_glsl_ver_330

#include "JahScreen.glsl"

vulkan_layout( ogre_t0 ) uniform JahScreenTexture smoothTexture;
vulkan_layout( ogre_t1 ) uniform JahScreenTexture lumaTexture;

vulkan( layout( ogre_s0 ) uniform sampler pointSampler );

vulkan_layout( location = 0 )
in block
{
	vec2 uv0;
} inPs;

vulkan_layout( location = 0 )
out vec4 historyOut;
vulkan_layout( location = 1 )
out float lumaOut;

void main()
{
	const ivec2 at = ivec2( gl_FragCoord.xy );
	historyOut = texelFetch( jahScreenSampler( smoothTexture, pointSampler ), jahScreenTexel( at ), 0 );
	lumaOut = texelFetch( jahScreenSampler( lumaTexture, pointSampler ), jahScreenTexel( at ), 0 ).x;
}
