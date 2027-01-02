// THE LAMP'S VISIBILITY AT A RASTERISED POINT (PHOTON-7 10-4 R9; L9: a lamp is blocked by geometry on every path).
// A Forward+ lamp - every point or spot light past the shadow-map budget, and every one that casts no shadow - had no
// visibility at all in the pixel: its light reached every pixel in its range through any wall. A point lamp is a
// point, so ONE ray from the surface to it is the exact answer (no strata, no history, no noise): 0 behind an opaque
// caster, the product of the panes' transmittance between (Ogre's blend: 1 - alpha a pane, jah_rq_alpha.glsl's
// JAH_RQ_PROCEED_TRANSMIT: every pane met, no cap), 1 in the open. The ray tier's TLAS, reached by its device address
// (the pass buffer carries it:
// FogHlmsListener, OgreFog.cpp - no descriptor; the fork's Forward+ hook custom_ps_fwdplus_lamp multiplies the lamp's
// attenuation by it). Only the shadow casters stop it (kRayMaskCaster), as every lamp's shadow ray (the cards' lamps).
// The origin is a VIEW RAY's (jahViewRayOrigin: the point drawn by the view, lifted along the geometric normal on the
// lamp's side by its float bound AND the drawn surface's bound - GATHER-HANG-1 stage 3: with the float bound alone a
// large triangle's own ray-triangle test hit it at t ~ 1e-6, black specks in the lamp's highlight) and the segment
// ends ON the lamp: a lamp inside an opaque fixture lights nothing outside it (a glass shade is a pane and passes its
// 1 - alpha).
// THE NEW MODULE's PICTURE (jah_ray_origin_line.glsl before it): the ray leaves the surface on its own true line, where it crosses the
// surface's own face, and no lift moves it: an occluder nearer than the drawn bound casts its shadow.
// Needs jah_rq_finite.glsl, jah_rq_alpha.glsl (with JAH_ALPHA_TABLE defined) and jah_ray_origin.glsl before it; as an
// Hlms piece (JahLampRayFn) it is inserted after them (JahLampRayLib), its includes stripped. No Hlms directive mark in this file.

#ifndef JAH_LAMP_RAY_GLSL
#define JAH_LAMP_RAY_GLSL

/// World space: what reaches `surface` of the lamp at `lamp`. `geomN` the surface's unit geometric normal (either side),
/// `carried` the distance the point was reconstructed along (the eye's), `drawn` the view's drawn-surface term for the
/// eye that drew it (a rasterised point: no error beyond its float bound), `tlasAddress` the TLAS's device address.
float jahLampRay( uvec2 tlasAddress, vec3 surface, vec3 geomN, float carried, JahViewDrawn drawn, vec3 lamp )
{
	if( ( tlasAddress.x | tlasAddress.y ) == 0u || !finite3( surface ) || !finite3( lamp ) || !finite3( geomN ) )
		return 1.0;
	vec3 from, dir;
	float begin = 0.0, end;
#ifdef JAH_RAY_ORIGIN_LINE_GLSL
	end = length( lamp - surface );
	if( !( end > 1e-4 ) )
		return 1.0;
	if( !( dot( geomN, lamp - surface ) > 0.0 ) )
		return 0.0;	// (behind the face the eye sees: the face itself is between)
	dir = ( lamp - surface ) / end;
	const float bound = jahViewDrawnBound( drawn.footprints, surface, drawn.eyePos, drawn.rayDown, drawn.height, drawn.perspective );
	const JahRayStart s = jahRayLineStart( surface, geomN, geomN, dir, carried, 0.0, bound, 0x0Fu );
	if( s.tMin > s.back || s.tMin < s.back )
	{
		from = s.origin;
		end += s.back;
		begin = min( s.tMin, end );
	}
	else
	{
		// (`geomN` is the vertex normals' mean: a lamp over it and under the triangle enters by the face it would have left. From the
		// drawn side the ray meets that face and is blocked, as it should be)
		from = jahHitOrigin( surface, geomN, carried, bound );
		end = length( lamp - from );
		dir = ( lamp - from ) / max( end, 1e-4 );
	}
#else
	const vec3 n = dot( geomN, lamp - surface ) < 0.0 ? -geomN : geomN;
	from = jahViewRayOrigin( surface, n, carried, 0.0, drawn );
	const vec3 d = lamp - from;
	end = length( d );
	if( !( end > 1e-4 ) )
		return 1.0;
	dir = d * ( 1.0 / end );
#endif
	JahRq rq;
	JAH_RQ_INIT( rq, JahTlas( tlasAddress ), jahAlphaRayFlags( JAH_RQ_FLAGS_FIRST_HIT ),
						   0x01u, from, begin, dir, end );
	float T = 1.0;
	JAH_RQ_PROCEED_TRANSMIT( rq, T )
	if( jahRqType( rq, true ) == JAH_RQ_HIT_TRIANGLE )
		return 0.0;
	return T;
}

/// THE SUN AT A POINT OF THE MEDIUM (the fog's march past its last shadow split, the one read's F9): one ray from the
/// world point `p` toward the sun (`toSun`, world) - a point of the medium has no surface, so no lift - against the
/// shadow casters (kRayMaskCaster), through the panes: 0 behind an opaque caster, the panes' transmittance, 1 open.
float jahSunMediumRay( uvec2 tlasAddress, vec3 p, vec3 toSun )
{
	if( ( tlasAddress.x | tlasAddress.y ) == 0u || !finite3( p ) || !finite3( toSun ) )
		return 1.0;
	JahRq rq;
	JAH_RQ_INIT( rq, JahTlas( tlasAddress ), jahAlphaRayFlags( JAH_RQ_FLAGS_FIRST_HIT ),
						   0x01u, p, 0.0, normalize( toSun ), 1e6 );
	float T = 1.0;
	JAH_RQ_PROCEED_TRANSMIT( rq, T )
	if( jahRqType( rq, true ) == JAH_RQ_HIT_TRIANGLE )
		return 0.0;
	return T;
}

#endif   // JAH_LAMP_RAY_GLSL
