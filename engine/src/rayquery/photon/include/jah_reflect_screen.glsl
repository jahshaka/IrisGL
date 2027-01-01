// JAH_ESTIMATE( hit.radiance, screen_source ) the light of a reflection ray's hit, as the eye's own last picture holds it
// jah_reflect_screen.glsl - THE SCREEN FIRST, THEN RAYS (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 3, R18). The ray has found the
// hit; where the same eye's last picture shows that very surface, the picture gives its light, and the ray's own shading the rest:
// vouch x screen + ( 1 - vouch ) x ray, never a coin toss (it would flicker).
// WHERE THE HIT WAS in that picture: its instance's two poses (jah_reproject.glsl), a posed mesh's two skins (jah_skin_prev.glsl), then the
// eye's last camera. AN EYE NEVER READS THE OTHER's LAYER.
// THE VOUCH is the product of what the picture is good for and what it shows. Good for: a pixel holds the hit's light toward the CAMERA, so
// only light that leaves alike toward every side may be taken, the diffuse share of the hit's reflectance, less what its own lobe has traced
// (photonScreenStays). Shows: each of the four pixels about the place counts by its distance off the hit's plane at the depth it was
// drawn at, and the picture's last pixels fade, so a hit that comes into view comes in smoothly. A side turned from the eye is in no picture of
// its own: about an edge the next side's pixels lie on its plane too, so it counts by its turn toward that eye.
// NAMED LIMITS: the picture is one frame old (a lamp's step reaches a mirror's image by one frame late, in the vouch's share), and a blended
// surface in front of the hit, which writes no depth, is in the picture.
// After jah_photon_media.glsl and jah_photon_interp.glsl; `gnEye` is the eye. No at-sign anywhere in this file.
#ifndef JAH_REFLECT_SCREEN_GLSL
#define JAH_REFLECT_SCREEN_GLSL
#include "jah_reproject.glsl"
#define JAH_SKIN_INSTANCE( slot, k ) JAH_HIT_INSTANCE( slot, k )
#include "jah_skin_prev.glsl"

layout( set = 0, binding = 52 ) uniform sampler2DArray lastPicture;	// the last linear stage before the camera's passes, before this frame draws over it
layout( set = 0, binding = 53 ) uniform sampler2DArray lastDepth;	// (-1 where an editor helper showed, or nothing was drawn yet)

/// The fade at the picture's border, a part of its side.
const float kReflectScreenEdge = 0.05;
/// The cosine toward the eye from which a side counts whole. CHOSEN, not derived, against two things: a step at 0 (the plain test, which would
/// switch a side's answer in one frame as the eye passes its plane) and no test (rtreflect.screen_source_moves's sheet, its unlit underside
/// answered by its lit face's pixels at their edge: 0.638 where the ray reads 0).
const float kReflectScreenTurn = 0.1;

/// What the picture shows of the hit, its light before the media, and the vouch (w), `stays` what it is good for there. The arm
/// reflect.screenEverywhere (glass.list.z 2) tests neither.
vec4 photonScreen( uint slot, uint geometry, uint primitive, vec2 bary, vec3 P, vec3 facing, bool far, float stays )
{
	const bool everywhere = glass.list.z > 1.5;
	const uint flags = jahHitFlags( slot );
	const bool posed = ( flags & kJahHitGpuSkinned ) != 0u;
	if( !( glass.list.z > 0.5 ) || !( pv.history.y > 0.5 ) || !( stays > 0.0 || everywhere ) || ( posed && far ) )
		return vec4( 0.0 );
	const uvec4 w0 = JAH_HIT_INSTANCE( slot, 0u ), w1 = JAH_HIT_INSTANCE( slot, 1u ), w2 = JAH_HIT_INSTANCE( slot, 2u ),
				q0 = JAH_HIT_INSTANCE( slot, 3u ), q1 = JAH_HIT_INSTANCE( slot, 4u ), q2 = JAH_HIT_INSTANCE( slot, 5u );
	vec3 was = P, N = facing;
	if( glass.list.w > 0.5 )	// (the arm reflect.motion at 0)
		was = P;
	else if( posed )
		jahSkinnedPrevPoint( slot, geometry, primitive, bary, P, was );
	else if( jahInstanceMoved( flags, w0, w1, w2, q0, q1, q2 ) )
	{
		was = jahInstancePrevPosition( w0, w1, w2, q0, q1, q2, P );
		N = jahInstancePrevNormal( w0, w1, w2, q0, q1, q2, facing );
	}
	const PhotonEye b = photonLastEye( gnEye );
	vec2 uv;
	if( !photonProject( b, was, uv ) || any( lessThan( uv, vec2( 0.0 ) ) ) || any( greaterThan( uv, vec2( 1.0 ) ) ) )
		return vec4( 0.0 );
	const vec2 border = min( uv, 1.0 - uv );
	const float dist = dot( was - b.pos.xyz, b.fwd.xyz );
	const float turned = smoothstep( 0.0, kReflectScreenTurn, dot( N, normalize( b.pos.xyz - was ) ) );
	if( !( turned > 0.0 || everywhere ) )
		return vec4( 0.0 );
	const ivec2 res = ivec2( pv.size.xy );
	const vec2 at = uv * pv.size.xy - 0.5;
	const ivec2 p0 = ivec2( floor( at ) );
	vec3 sum = vec3( 0.0 );
	float W = 0.0;
	for( int k = 0; k < 4; ++k )
	{
		const ivec2 corner = ivec2( k & 1, k >> 1 ), q = clamp( p0 + corner, ivec2( 0 ), res - 1 );
		const float raw = texelFetch( lastDepth, ivec3( q, gnEye ), 0 ).x;
		if( !( raw > 0.0 && raw < 1.0 ) )
			continue;
		const vec3 then = photonWorldAt( b, ( vec2( q ) + 0.5 ) / pv.size.xy, photonViewDistance( b, raw ) ), c = texelFetch( lastPicture, ivec3( q, gnEye ), 0 ).xyz;
		const float w = photonCellWeight( at.x - float( p0.x ), at.y - float( p0.y ), corner.x, corner.y ) *
						( everywhere ? 1.0 : photonPlaneWeight( dot( N, then - was ), dist ) );
		if( !( w > 0.0 ) || !finite3( c ) )
			continue;
		sum += max( c, vec3( 0.0 ) ) * w;
		W += w;
	}
	if( !( W > 1e-3 ) )
		return vec4( 0.0 );
	// (the media between that eye and the hit taken out of it: what they pass divides, so little of it is no answer)
	const vec3 way = was - b.pos.xyz;
	const float len = length( way );
	const vec3 air = jahFogAlong( vec3( 0.0 ), b.pos.y, way / max( len, 1e-6 ), len, 0.0 ),
			   through = jahFogAlong( vec3( 1.0 ), b.pos.y, way / max( len, 1e-6 ), len, 0.0 ) - air;
	const float least = min( through.x, min( through.y, through.z ) );
	return vec4( max( sum / W - air, vec3( 0.0 ) ) / max( through, vec3( 1e-3 ) ),
				 everywhere ? 1.0 : stays * turned * W * smoothstep( 0.0, kReflectScreenEdge, min( border.x, border.y ) ) * smoothstep( 0.05, 0.25, least ) );
}

#endif   // JAH_REFLECT_SCREEN_GLSL
