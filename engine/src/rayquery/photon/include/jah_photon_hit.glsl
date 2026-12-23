// JAH_ESTIMATE( hit.radiance, photon_card ) the card alone, the lights' lobe toward the ray
// jah_photon_hit.glsl - ONE HIT SHADING (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 2): what a ray of the new
// module returns at a hit. A GATHER RAY at a carded hit returns the CARD's RADIANCE ALONE: what the card emits and
// reflects of its direct light, each light's lobe evaluated toward the ray. Nothing is added beside the card.
//
// THE LOBE's FLOOR: a ray stands for a cone of half angle `cone`, and a lobe narrower than the cone is found by a rare ray
// that then carries it all (a lamp's glint in a polished pane, thousands of times the mean pixel). Its GGX alpha is at least
// the width the lamp's own size would give it at that angle, kJahSphereLobeK x cone; more rays make a smaller cone and a
// lower floor, so the picture still converges to the true lobe. The view of the card's diffuse light keeps the true one.
//
// ITS OWN VALIDITY: a card answers when it was captured and its direct light relit under the module (kPhotonCardDirect),
// never by the old bit, which asks for a marched bounce the new cards do not hold.
//
// Included after jah_rq_card.glsl, whose pick and lights' lobe it reads through the caller's bindings.
#ifndef JAH_PHOTON_HIT_GLSL
#define JAH_PHOTON_HIT_GLSL

const uint kPhotonCardDirect = 4u;	///< SurfaceCache's kGpuCardDirect: the radiance is the direct half alone

vec3 photonCardRadiance( uint slot, vec3 hitPos, vec3 facing, vec3 toViewer, float cone, out bool ok )
{
	const JahCardPick pick = jahCardPick( slot, hitPos, facing );
	jahCardDemand( slot, pick, facing );
	ok = pick.ok && ( jahCards[pick.card].atlas.w & kPhotonCardDirect ) != 0u;
	if( !ok )
		return vec3( 0.0 );
	const vec3 axis = jahCards[pick.card].axis.xyz;
	const vec4 albedo = JAH_CARD_ALBEDO( pick.texel );
	const vec3 n = JAH_CARD_NORMAL( pick.texel ).xyz * 2.0 - 1.0;
	const vec3 stored = normalize( normalize( jahCards[pick.card].rowU.xyz ) * n.x +
								   normalize( jahCards[pick.card].rowV.xyz ) * n.y + axis * n.z );
	// within the 8-bit format's quantum of the card's axis the normal IS the plane (the relight's rule)
	const vec3 N = dot( stored, axis ) > 0.99985 ? axis : stored;
	const float alpha = JAH_CARD_SHADOW_ROUGH( pick.texel ).y / 1.001001 + 0.001;
	const float r = sqrt( max( alpha, 0.0 ) );
	const vec4 spec = JAH_CARD_SPECULAR( pick.texel );
	const vec3 V = normalize( toViewer );
	vec3 lobe = vec3( 0.0 );
	if( spec.w > 0.0 )
		lobe = jahCardLightsLobe( hitPos, N, V, max( r, sqrt( kJahSphereLobeK * cone ) ), spec.www * 0.04 + spec.xyz * 0.96, spec.w,
								  JAH_CARD_SUN_VIS( pick.texel ), JAH_CARD_LAMP_BITS( pick.texel ), pick.card );
	vec3 cut;
	const vec3 viewed = jahCardReadView( JAH_CARD_RADIANCE( pick.texel ), JAH_CARD_INDIRECT( pick.texel ),
										 JAH_CARD_FLAT( pick.texel ), albedo.xyz, spec, alpha,
										 jahCardLobe( clamp( dot( N, V ), 0.0, 1.0 ), r ), false,
										 kJahCardNearMirrorAlpha, cut );
	return viewed + lobe;
}

#endif   // JAH_PHOTON_HIT_GLSL
