// JAH_NOT_ESTIMATE( not an estimator of light: a direction toward an emitter and its density )
// jah_photon_emitters.glsl - A DIRECTION TOWARD THE SMALL BRIGHT THINGS, and its density: of the emissive surfaces of the hit's table
// (jah_rq_emitters.glsl: each in its sphere, by its brightest channel), one whose cone meets the pixel's lobe is drawn by the light it sends,
// then a direction uniform in its cone. ONE GATE, ONE WALK for the drawn direction's density and for the lobe's own draw's, so the
// balance weights of the two sum to 1 for every direction. The table's lamp images and sky openings are not drawn: a hit's lamps are
// shaded at the hit, and the sky is the lobe's ray's.
#ifndef JAH_PHOTON_EMITTERS_GLSL
#define JAH_PHOTON_EMITTERS_GLSL
#include "jah_rq_emitters.glsl"

/// The direction (way), its density (pdf; 0: no emitter meets the lobe) and the density of another one, `lobe` (beside).
struct PhotonEmitterPick { vec3 way; float pdf; float beside; };

/// Emitter `i` as seen from x above the plane g, about the lobe's mirror direction R: its weight, 0 where it is none of this draw's.
float photonEmitterWeight( uint i, vec3 x, vec3 g, vec3 R, float alpha, out JahEmitterCone cone, out float bright )
{
	const JahEmitter e = jahEmitterAt( i, false );
	cone = jahEmitterConeFrom( e, x );
	bright = e.lmax;
	return jahNeeKindTakes( kJahNeeKindEmitters, e.slot ) && e.lmax > 0.0 && jahEmitterGate( cone, g, R, alpha ) && jahLobeMeets( cone, R, alpha ) ?
		e.lmax * cone.omega : 0.0;
}
PhotonEmitterPick photonEmitterPick( vec3 x, vec3 g, vec3 R, float alpha, vec3 lobe, vec2 u, vec2 v )
{
	PhotonEmitterPick o = PhotonEmitterPick( g, 0.0, 0.0 );
	const uint n = jahEmitterCount();
	float W = 0.0, beside = 0.0, bright;
	JahEmitterCone cone, chosen;
	for( uint i = 0u; i < n; ++i )
	{
		const float w = photonEmitterWeight( i, x, g, R, alpha, cone, bright );
		if( !( w > 0.0 ) )
			continue;
		W += w;
		beside += jahEmitterConeHolds( cone, g, lobe ) ? bright : 0.0;
		// (one number for the whole walk: what is left of it after a choice is uniform again)
		const float t = w / W;
		if( u.x < t )
		{
			chosen = cone;
			u.x /= t;
		}
		else
			u.x = ( u.x - t ) / ( 1.0 - t );
	}
	if( !( W > 0.0 && W < 3.0e38 ) )
		return o;
	vec3 X, Y;
	const vec3 axis = chosen.inside ? g : chosen.axis;
	jahReflectFrame( axis, X, Y );
	o.way = jahConeDraw( axis, X, Y, chosen.inside ? 0.0 : chosen.cosMax, v.x, v.y );
	float sum = 0.0;
	for( uint i = 0u; i < n; ++i )
		if( photonEmitterWeight( i, x, g, R, alpha, cone, bright ) > 0.0 && jahEmitterConeHolds( cone, g, o.way ) )
			sum += bright;
	o.pdf = sum / W;
	o.beside = beside / W;
	return o;
}

#endif   // JAH_PHOTON_EMITTERS_GLSL
