// JAH_NOT_ESTIMATE( not an estimator of light: the air and the fog between a surface and what its ray met, as the passes fog a pixel )
// jah_photon_media.glsl - THE MEDIA ALONG A RAY THE EYE SEES (the blended passes' and the reflection's): PhotonGather.h's GlassJob::Block, its fog
// terms and the air's table, and jahFogAlong over them (jah_fog_along.glsl). After jah_photon_ray.glsl.
// No at-sign anywhere in this file (the house rule for every shared include).
#ifndef JAH_PHOTON_MEDIA_GLSL
#define JAH_PHOTON_MEDIA_GLSL
layout( std140, set = 0, binding = 42 ) uniform Glass
{
	vec4 list;		// the capacity, the fixed point's scale, the eyes (the glass job's); (the reflection's: the pixels a ray stands for, across, the last frame traced too, the last picture is asked, 1, or asked with no vouch, 2, the arm reflect.motion at 0)
	vec4 size;		// one eye's width and height
	vec4 eye[2];	// each eye's place and the angle one of its rows spans
	vec4 fog[8];	// OgreScene::fogAlong
} glass;
layout( set = 0, binding = 43 ) uniform sampler3D fogAerial;
#define JAH_FOG_P( k ) glass.fog[k]
#define JAH_FOG_AERIAL( uvw ) textureLod( fogAerial, uvw, 0.0 )
#define JAH_FOG_HAS_AIR
#define JAH_FOG_HAS_HEIGHT_FOG
#include "jah_atmosphere.glsl"
#include "jah_height_fog.glsl"
#include "jah_fog_along.glsl"

#endif   // JAH_PHOTON_MEDIA_GLSL
