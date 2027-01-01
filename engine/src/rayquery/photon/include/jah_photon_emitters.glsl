// JAH_NOT_ESTIMATE( not an estimator of light: a direction toward an emitter and its density )
// jah_photon_emitters.glsl - A DIRECTION TOWARD THE SMALL BRIGHT THINGS, and its density: of the emissive surfaces of the hit's table
// (jah_rq_emitters.glsl: each in its sphere, by its brightest channel), one is drawn by what the pixel's lobe would return of it, then a
// direction uniform in its cone. NO EMITTER ABOVE THE SURFACE IS LEFT TO THE LOBE's RAY ALONE, however far down the lobe's tail it stands: there
// that ray meets it seldom and at its whole light, a flash in the mean. A sample of the pair is at most the drawn light's mean. ONE WALK for the drawn direction's density and for the lobe's own draw's, so the
// balance weights of the two sum to 1 for every direction. The table's lamp images and sky openings are not drawn: a hit's lamps are
// shaded at the hit, and the sky is the lobe's ray's.
#ifndef JAH_PHOTON_EMITTERS_GLSL
#define JAH_PHOTON_EMITTERS_GLSL
#include "jah_rq_emitters.glsl"

/// The direction (way), its density (pdf; 0: no emitter stands above the surface) and the density of another one, `lobe` (beside).
struct PhotonEmitterPick { vec3 way; float pdf; float beside; };

/// Emitter `i` as seen from x above the plane g, in the lobe of the normal N and the view V: its weight, 0 where it is none of this draw's: its
/// light times the part of the lobe its cone holds, by the lobe's density (jahGgxVndfPdf's) at the cone's nearest direction to the mirror's,
/// at most the lobe whole. `bright`: the weight a unit of its cone's solid angle.
float photonEmitterWeight( uint i, vec3 x, vec3 N, vec3 g, vec3 V, float alpha, out JahEmitterCone cone, out float bright )
{
	const JahEmitter e = jahEmitterAt( i, false );
	cone = jahEmitterConeFrom( e, x );
	bright = 0.0;
	const vec3 R = reflect( -V, N );
	if( !( jahNeeKindTakes( kJahNeeKindEmitters, e.slot ) && e.lmax > 0.0 && jahEmitterGate( cone, g, R, alpha ) ) )
		return 0.0;
	vec3 near = R;
	if( !jahEmitterConeHolds( cone, g, R ) && !cone.inside )
	{
		const vec3 side = R - dot( R, cone.axis ) * cone.axis;
		near = cone.cosMax * cone.axis + sqrt( max( 1.0 - cone.cosMax * cone.cosMax, 0.0 ) ) * inversesqrt( max( dot( side, side ), 1e-12 ) ) * side;
	}
	const float NdotV = max( dot( N, V ), 1e-4 ), NdotH = dot( N, normalize( V + near ) ), a2 = alpha * alpha, d = NdotH * NdotH * ( a2 - 1.0 ) + 1.0,
				lobe = a2 / ( 3.14159265 * d * d ) * 0.5 / ( NdotV + sqrt( a2 + ( 1.0 - a2 ) * NdotV * NdotV ) );
	bright = e.lmax * min( lobe, 1.0 / cone.omega );
	return bright * cone.omega;
}
PhotonEmitterPick photonEmitterPick( vec3 x, vec3 N, vec3 g, vec3 V, float alpha, vec3 lobe, vec2 u, vec2 v )
{
	PhotonEmitterPick o = PhotonEmitterPick( g, 0.0, 0.0 );
	const uint n = jahEmitterCount();
	float W = 0.0, beside = 0.0, bright;
	JahEmitterCone cone, chosen;
	for( uint i = 0u; i < n; ++i )
	{
		const float w = photonEmitterWeight( i, x, N, g, V, alpha, cone, bright );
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
		if( photonEmitterWeight( i, x, N, g, V, alpha, cone, bright ) > 0.0 && jahEmitterConeHolds( cone, g, o.way ) )
			sum += bright;
	o.pdf = sum / W;
	o.beside = beside / W;
	return o;
}

#endif   // JAH_PHOTON_EMITTERS_GLSL
