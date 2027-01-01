// JAH_NOT_ESTIMATE( not an estimator of light: the area visibility's two jobs' parameters and images )
// jah_photon_area.glsl - what rq_photon_area_bits.comp writes and rq_photon_area_resolve.comp reads beside the direct light's own block
// (jah_photon_direct.glsl). The C++ mirror is PhotonDirect.cpp's. A light's bits are layer eye x lights + light.
#ifndef JAH_PHOTON_AREA_GLSL
#define JAH_PHOTON_AREA_GLSL

const int kAreaLights = 4, kAreaBoxes = 32;
struct AreaLight { vec4 corner; vec4 eu; vec4 ev; vec4 emit; };	// w: two-sided; its range
layout( set = 0, binding = 8 ) uniform AreaParams
{
	AreaLight light[kAreaLights];
	vec4 info;		// the lights, the strata a side, 1 = last frame's images hold something, 1 = every texel is reached
	vec4 boxes;		// the boxes that changed
	vec4 box[2 * kAreaBoxes];
} pa;
layout( set = 0, binding = 9 ) uniform sampler2DArray gBufShadowRoughness;
layout( rg32ui, set = 0, binding = 10 ) uniform readonly uimage2DArray bitsLast;
layout( rg32ui, set = 0, binding = 11 ) uniform readonly uimage2DArray surfaceLast;
layout( rg32ui, set = 0, binding = 12 ) uniform writeonly uimage2DArray bitsNow;

/// The pixel a trace texel's rays leave: its block's first.
ivec2 areaPixelOf( ivec2 t ) { return min( t * int( pd.size.w ), ivec2( pd.size.xy ) - 1 ); }
/// ...and the point an eye kept there.
vec3 areaPointOf( PhotonEye e, ivec2 t, float dist ) { return photonWorldAt( e, ( vec2( areaPixelOf( t ) ) + 0.5 ) / pd.size.xy, dist ); }

#endif   // JAH_PHOTON_AREA_GLSL
