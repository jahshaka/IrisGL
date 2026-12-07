// THE SMOOTHED SMAA (AA-PROFILES-1 stage 3; OgreChain.cpp, the SMAA section).
//
// SMAA decides its blend WEIGHTS per frame from an edge test with a threshold, so a pixel near an edge whose input moves
// by a code or two can flip the decision and its output jumps 20-30 codes in one frame while the picture is otherwise
// still (rtreflect.still_after_stop.hold's mirror pixels). This quad runs between the weights pass and the neighbourhood
// blend: the blend reads h', which moves 1/16 of the way to this frame's weights c each frame while the gate is open,
// and IS c while it is shut.
//
//   h' = h + sign(c - h) * max(|c - h| / 16, one code), never past c        (open)
//   h' = c                                                                  (shut: plain SMAA, this frame's decision)
//
// IN INTEGER CODES OF THE RGBA16_UNORM HISTORY (UNORM16, NOT a half-float: every one of its 65536 codes is exact), so
// the step is ceil(|C - H| / 16): at least one code, never past C. Every RGBA8 weight k is the code k * 257 here
// (65535 = 255 * 257), so a held input converges to C BIT FOR BIT, within 16 ln(65535) + 16 = 194 frames (each frame
// leaves at most 15/16 of the distance), and the blend then draws plain SMAA's picture exactly (the blend reads k * 257
// as it reads k: spikes/aa-profiles-1/s3/unorm16-exact.txt). The store of H' / 65535 rounds to the nearest code.
//
// THE GATE, both halves the spec's (OPEN CALL 4):
//   - the EYE's: smaaSmoothGate.x / .y, one per eye, read at gl_ViewIndex in the multiview twin (the view's eye held
//     within one pixel's angle of turn and one travel quantum of the pose its gate last opened at; the first frame
//     after a workspace rebuild, and every frame of a capture's second workspace, shut - OgreView::smaaSmoothGates).
//     A moving eye takes this frame's decision whole: the weights are not a radiance history (a moved camera IS a new
//     picture of the edges);
//   - the PIXEL's: the input's luma moved by more than the dead-band smaaSmoothGate.z since last frame (SMAA's own edge
//     threshold / 2: a change under half the threshold cannot make or unmake an edge by its own contrast). A real
//     change takes plain SMAA in the same frame; the walk's one-code steps stay inside it;
//   - the SCENE's: a real scene change this frame (a moved or posed instance, an edit, a material edit, a lamp: the
//     changed-region list's real changes, REDS-C8's split) resets every pixel inside its screen rect, smaaResetRects
//     (up to 8 an eye: x0 y0 x1 y1 in pixels, dilated by SMAA's search reach; an empty rect, x1 <= x0, resets
//     nothing). WHY THE PIXEL's TEST IS NOT ENOUGH: a texel's weights are a function of the whole edge RUN through it,
//     searched up to SMAA_MAX_SEARCH_STEPS away (SMAABlendingWeightCalculationPS): a mover sliding along its own edge
//     moves the run's ends while the run's middle keeps its luma exactly - the pixel test stays open there and the
//     weights would trail the stop by ~16 ln(F_w) frames (37 codes, 20 frames measured: gi.fast_update, AA-PROFILES-1
//     stage 3's queue BACK). A change the rects cannot hold (more than 8, the near plane, an overflow, a structural
//     change, a missed list) shuts the eye's gate instead (OgreView::smaaSmoothGates).
// The luma is SMAA's own (SMAA.hlsl's luma edge detection weights), written for the next frame's test (MRT 1).

#version ogre_glsl_ver_330

#include "JahScreen.glsl"

vulkan_layout( ogre_t0 ) uniform JahScreenTexture weightsTexture;
vulkan_layout( ogre_t1 ) uniform JahScreenTexture historyTexture;
vulkan_layout( ogre_t2 ) uniform JahScreenTexture colourTexture;
vulkan_layout( ogre_t3 ) uniform JahScreenTexture lumaHistoryTexture;

vulkan( layout( ogre_s0 ) uniform sampler pointSampler );

vulkan( layout( ogre_P0 ) uniform Params { )
	// x, y: the eye's gate (1 open, 0 shut), eye 0 and eye 1; z: the dead-band in luma (0..1). Pushed per view, per
	// frame (chain::pushSmaaSmooth). The safe value is all zero: shut, plain SMAA.
	uniform vec4 smaaSmoothGate;
	// THE SCENE's RESET RECTS (the gate's third half, above): eye 0's 8 then eye 1's 8. All zero: none.
	uniform vec4 smaaResetRects[16];
vulkan( }; )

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
	const vec4 weights = texelFetch( jahScreenSampler( weightsTexture, pointSampler ), jahScreenTexel( at ), 0 );
	const vec4 history = texelFetch( jahScreenSampler( historyTexture, pointSampler ), jahScreenTexel( at ), 0 );
	const vec3 colour = texelFetch( jahScreenSampler( colourTexture, pointSampler ), jahScreenTexel( at ), 0 ).rgb;
	const float lumaBefore = texelFetch( jahScreenSampler( lumaHistoryTexture, pointSampler ), jahScreenTexel( at ), 0 ).x;

#ifdef JAH_MULTIVIEW
	const float eyeOpen = gl_ViewIndex == 0 ? smaaSmoothGate.x : smaaSmoothGate.y;
#else
	const float eyeOpen = smaaSmoothGate.x;
#endif
	const vec2 pixel = gl_FragCoord.xy;
	bool reset = false;
	for( int i = 0; i < 8; ++i )
	{
#ifdef JAH_MULTIVIEW
		const vec4 rect = gl_ViewIndex == 0 ? smaaResetRects[i] : smaaResetRects[i + 8];
#else
		const vec4 rect = smaaResetRects[i];
#endif
		reset = reset || ( pixel.x >= rect.x && pixel.y >= rect.y && pixel.x < rect.z && pixel.y < rect.w );
	}
	const float luma = dot( colour, vec3( 0.2126, 0.7152, 0.0722 ) );
	const bool open = eyeOpen > 0.5 && !reset && abs( luma - lumaBefore ) <= smaaSmoothGate.z;

	const ivec4 target = ivec4( round( weights * 255.0 ) ) * 257;
	ivec4 next = target;
	if( open )
	{
		const ivec4 held = ivec4( round( history * 65535.0 ) );
		const ivec4 delta = target - held;
		next = held + sign( delta ) * ( ( abs( delta ) + 15 ) / 16 );
	}
	historyOut = vec4( next ) / 65535.0;
	lumaOut = luma;
}
