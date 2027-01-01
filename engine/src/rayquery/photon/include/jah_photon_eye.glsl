// jah_photon_eye.glsl - ONE EYE OF A VIEW as the new module's screen jobs read it, and the two ways through it. `proj`: A and B of
// the depth's projection. Plain GLSL: an Hlms piece too.
#ifndef JAH_PHOTON_EYE_GLSL
#define JAH_PHOTON_EYE_GLSL

struct PhotonEye
{
	vec4 pos;	// the camera (xyz), 1 perspective / 0 orthographic (w)
	vec4 rayTL;
	vec4 rayRight;
	vec4 rayDown;
	vec4 fwd;
};

float photonEyeDistance( PhotonEye e, float raw, vec2 proj )
{
	return e.pos.w < 0.5 ? abs( ( raw - proj.x ) / proj.y ) : proj.y / ( raw - proj.x );
}
vec3 photonWorldAt( PhotonEye e, vec2 uv, float dist )
{
	const vec3 plane = e.rayTL.xyz + e.rayRight.xyz * uv.x + e.rayDown.xyz * uv.y;
	return e.pos.w < 0.5 ? e.pos.xyz + plane + e.fwd.xyz * dist : e.pos.xyz + plane * dist;
}
/// ...and back: where the eye sees a point (false: behind it).
bool photonProject( PhotonEye e, vec3 world, out vec2 uv )
{
	const vec3 rel = world - e.pos.xyz;
	const float ahead = dot( rel, e.fwd.xyz );
	const vec3 plane = ( e.pos.w < 0.5 ? rel - e.fwd.xyz * ahead : rel / max( ahead, 1e-6 ) ) - e.rayTL.xyz;
	uv = vec2( dot( plane, e.rayRight.xyz ) / dot( e.rayRight.xyz, e.rayRight.xyz ),
			   dot( plane, e.rayDown.xyz ) / dot( e.rayDown.xyz, e.rayDown.xyz ) );
	return ahead > 0.0;
}

#endif   // JAH_PHOTON_EYE_GLSL
