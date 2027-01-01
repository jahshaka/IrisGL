// JAH_NOT_ESTIMATE( the sun ray: a helper of sun_contact and hit_direct, tagged there )
// THE SUN RAY — ONE TEXT, TWO CALLERS (PHOTON-HIT-SHADE-1; RAYS-1's contact ray,
// factored out of the sun contact's job).
//
// Is the sun visible from `origin`? One inline query towards it against the
// scene's TLAS, geometry only — an alpha-tested caster's candidates tested
// against its mask (jah_rq_alpha.glsl, REFLECT-MOVERS-2), so a fence's shadow
// has its holes. Two queries keep the common case cheap: the hard part
// of the range asks for ANY hit (terminate on the first) and answers 0 on one;
// only a ray that crossed it clean asks the fade band [hardEnd, range] for its
// NEAREST hit, whose distance hands the answer over linearly from 0 at hardEnd to
// 1 at range (the contact job's finisher: where a long low-sun shadow outruns the
// range the ray's exact edge hands over to the shadow map instead of stopping in
// a step). A caller with no fade band passes hardEnd == range.
//
// The callers:
//   * photon/rq_photon_sun_contact.comp — one ray per screen texel from the prepass' surface,
//     on its own true line, out to the contact range with its fade;
//   * the ray jobs' HIT RECORD (jah_rq_hit_record.glsl) — one ray from a hit the
//     visibility-buffer decode will shade, whose answer REPLACES the shadow map's
//     for the sun at that hit (a hit may lie anywhere, on screen or not, and the
//     map covers the camera's frustum only).
//
// The caller enables GL_EXT_ray_query, GL_EXT_buffer_reference and
// GL_EXT_buffer_reference_uvec2, declares `tlas` and defines JAH_ALPHA_TABLE.
// No Hlms directive mark anywhere in this file.

#ifndef JAH_RQ_SUN_RAY_GLSL
#define JAH_RQ_SUN_RAY_GLSL

#include "jah_rq.glsl"
#include "jah_rq_alpha.glsl"

/// Where along the ray it begins, a caller's own (jah_ray_origin_line.glsl); the two ends are counted from `origin` too.
#ifndef JAH_SUN_RAY_FROM
#define JAH_SUN_RAY_FROM 0.0
#endif
float jahSunRay( vec3 origin, vec3 toSun, uint mask, float hardEnd, float range )
{
	JahRq rq;
	JAH_RQ_INIT( rq, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_FIRST_HIT ),
						   mask, origin, JAH_SUN_RAY_FROM, toSun, hardEnd );
	// THROUGH THE PANES (PHOTON-7 10-4 R8): a pane is crossed, its T multiplied (an opaque hit still answers 0; with none
	// the traversal ran whole, so every pane on the way was met - the product has no cap)
	float vis = 1.0;
	JAH_RQ_PROCEED_TRANSMIT( rq, vis )
	if( jahRqType( rq, true ) == JAH_RQ_HIT_TRIANGLE )
		return 0.0;
	if( range > hardEnd && vis > 0.0 )
	{
		JahRq rqFade;
		JAH_RQ_INIT( rqFade, tlas, jahAlphaRayFlags( JAH_RQ_FLAGS_NONE ), mask, origin, hardEnd,
							   toSun, range );
		JahPanes panesFade = jahPanesNone();
		bool cutFade;
		JAH_RQ_PROCEED_PANES( rqFade, panesFade, cutFade )
		if( cutFade )
			return 0.0;   // a cut light ray answers as blocked (jah_rq_alpha.glsl THE BOUND)
		float tEnd = range;
		if( jahRqType( rqFade, true ) ==
			JAH_RQ_HIT_TRIANGLE )
		{
			const float t = jahRqT( rqFade, true );
			vis *= clamp( ( t - hardEnd ) / ( range - hardEnd ), 0.0, 1.0 );
			tEnd = t;
		}
		vis *= jahPanesTransmit( panesFade, tEnd );
	}
	return vis;
}

#endif   // JAH_RQ_SUN_RAY_GLSL
