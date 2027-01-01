// JAH_NOT_ESTIMATE( not an estimator of light: a share of the lobe )
// jah_reflect_share.glsl - WHO ANSWERS A LOBE: w of it is a traced ray's, 1 - w the screen probes'. One text for the reflection's trace,
// the probes' integrate and the CPU row engine.reflect_share_closure, which COMPILES this file: plain scalar GLSL.
// A GGX lobe of width alpha holds ( 1 - cos( alpha / K ) ) / 2 of the sphere, K the engine's one lobe constant (the fork's
// JahSpecularAlbedo kJahSphereLobeK, in scope before this file). It is a ray's whole while it fits in ONE of a probe's 64
// directions, and the probes' whole once it covers FOUR; between, a smooth function of its solid angle. Both answers are the lobe's mean
// light, so w moves noise and cost, never the picture; the two weights are w and 1 - w of one value and sum to 1 exactly.
// No Hlms directive mark appears in any comment here.
#ifndef JAH_REFLECT_SHARE_GLSL
#define JAH_REFLECT_SHARE_GLSL

/// The probe directions a lobe of perceptual roughness r covers.
float jahReflectDirections( float r )
{
	return 32.0 * ( 1.0 - cos( r * r / kJahSphereLobeK ) );
}
float jahReflectShare( float r )
{
	const float t = clamp( ( jahReflectDirections( r ) - 1.0 ) / 3.0, 0.0, 1.0 );
	return 1.0 - t * t * ( 3.0 - 2.0 * t );
}

#endif   // JAH_REFLECT_SHARE_GLSL
