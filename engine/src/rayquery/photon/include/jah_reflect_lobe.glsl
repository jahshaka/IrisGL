// jah_reflect_lobe.glsl - ONE DRAW OF A LOBE WITH ITS WEIGHT (the integrate's four, the reflection's ray and its hit's). After
// jah_reflect_draw.glsl. No Hlms directive mark and no at-sign appears in any comment here.
#ifndef JAH_REFLECT_LOBE_GLSL
#define JAH_REFLECT_LOBE_GLSL

/// ONE DRAW OF THE WHOLE LOBE IN HlmsPbs's TWO PARTS: the direction,
/// and in `gain` what its light is multiplied by for F0 A's mean and for B's (L D G2 ( 1 - Fc ) / ( 4 N.V ) over A, ... Fc over B,
/// Fc = ( 1 - V.H )^5), `ab` the table's A and B at ( N.V, roughness ). 0 in both for a draw that left the shading normal's side. A draw
/// under the surface's plane G folds about it: the gain is the draw's own, before the fold (which changes no mass). At the packing's
/// floor it is the centre ray, whole.
vec3 jahReflectLobeDraw( vec3 N, vec3 G, vec3 V, float alpha, vec2 ab, vec2 u, out vec2 gain )
{
	vec3 L = reflect( -V, N );
	gain = vec2( 1.0 );
	if( alpha > kMirrorPackAlpha )
	{
		vec3 T, B;
		jahReflectFrame( N, T, B );
		const vec3 h = jahGgxVndf( vec3( dot( V, T ), dot( V, B ), dot( V, N ) ), alpha, u );
		const vec3 H = normalize( h.x * T + h.y * B + h.z * N );
		L = reflect( -V, H );
		const float c = 1.0 - clamp( dot( V, H ), 0.0, 1.0 ), c2 = c * c, F = c2 * c2 * c;
		gain = jahGgxG2OverG1( N, V, L, alpha ) * vec2( 1.0 - F, F ) / max( ab, vec2( 1e-6 ) );
	}
	return L - 2.0 * min( dot( L, G ), 0.0 ) * G;
}

#endif   // JAH_REFLECT_LOBE_GLSL
