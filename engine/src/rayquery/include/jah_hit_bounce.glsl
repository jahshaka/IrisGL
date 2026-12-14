// JAH_ESTIMATE( hit.radiance, hit_direct ) the store's bounce part at the hit
// THE STORE'S BOUNCE PART TOWARD THE HIT'S VIEWER (PHOTON-4 stage 2; MATERIAL-ENERGY-1 stage 4; GATHER-TRUTH-1 stage 3).
// One plain-GLSL text for the ray jobs (jah_rq_hit_direct.glsl includes it; its one call site jah_rq_hit_radiance.glsl
// jahHitStoreRead) and for its CPU row engine.bounce_toward (tests/support/glsl_as_cpp.h compiles this text): no Hlms
// directive mark anywhere in this file. Needs jahSpecularAlbedoHemi and jahSpecularAlbedo defined first (the
// includer's: jah_spec_albedo.glsl for the ray jobs, the fork's JahSpecularAlbedo piece for the CPU row).
//
// THE LAW (physics): a surface whose incident field is isotropic returns toward a viewer at cosine mu = N.V its WHOLE
// lobe's directional albedo times the field,
//     A( mu ) = rho ( 1 - Es( mu ) ) + Es( mu )      (Helmholtz reciprocity: the furnace form engine.lobe_energy states)
// - the coupled diffuse lobe's 1 - Es( mu ) and the specular lobe's own Es( mu ) = F0 A( mu, r ) + w B( mu, r ), per
// channel. The store holds ONE value a half, what the surface re-emitted of what it gathered by the lobes' HEMISPHERICAL
// albedos (LightVctBounceInject_piece_cs.any): a' = rho ( 1 - Es-bar ) + Es-bar. A store of one value can only assume
// the field isotropic, so its bounce part goes toward V by A( mu ) / a':
//     bounce x ( rho ( 1 - Es( N.V ) ) + Es( N.V ) ) / ( rho ( 1 - Es-bar ) + Es-bar ),
// and A( mu ) - a' = ( 1 - rho )( Es( mu ) - Es-bar ): energy-neutral over a cosine-weighted view (2 int A mu dmu = a'),
// exact for every view of an isotropic field. Es-bar is exact for no single view. THE SAME QUANTITY AS THE TRACED LOBE:
// a reader that traces the hit's lobe itself (C2, jahHitSpecularLobeTraced) estimates the specular part toward V by the
// split DFG weight Es( N.V ) times its drawn radiance - over an isotropic field, Es( N.V ) times the field, the same
// quantity this text returns where nothing traces it.
#ifndef JAH_HIT_BOUNCE_GLSL
#define JAH_HIT_BOUNCE_GLSL

#ifndef JAH_HIT_GATE_DECLARED
#define JAH_HIT_GATE_DECLARED
bool jahHitTracedLobe = false;   // (jah_rq_card.glsl states it)
#endif
vec3 jahHitBounceToward( vec3 bounce, vec3 albedo, float roughness, vec4 metal, float NdotV )
{
	float sa = 0.0, sb = 0.0, va = 0.0, vb = 0.0;
	if( metal.w > 0.0 )
	{
		jahSpecularAlbedoHemi( roughness, sa, sb );
		jahSpecularAlbedo( NdotV, roughness, va, vb );
	}
	const vec3 specLobe = metal.xyz * sa + metal.w * sb;
	const vec3 whole = albedo * ( vec3( 1.0 ) - specLobe ) + specLobe;
	// (C2: where the reader traces the lobe itself the bounce's specular share is left out - the traced lobe replaces it;
	// and a NEAR-MIRROR sends none of it - a view-independent store holds no near-delta lobe, PHOTON-7 11-2 (7): its
	// reflection is traced by the reader, C2's continuation)
	const bool nearMirror = roughness * roughness <= 0.0011;
	const vec3 toward = albedo * ( vec3( 1.0 ) - ( metal.xyz * va + metal.w * vb ) ) +
						( jahHitTracedLobe || nearMirror ? vec3( 0.0 ) : metal.xyz * va + metal.w * vb );
	return mix( bounce, bounce * toward / max( whole, vec3( 1e-12 ) ), greaterThan( whole, vec3( 0.0 ) ) );
}

#endif   // JAH_HIT_BOUNCE_GLSL
