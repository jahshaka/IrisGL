// jah_reflect_lobe.glsl - ONE DRAW OF A LOBE WITH ITS WEIGHT (the integrate's four, the reflection's ray and its hit's). After
// jah_reflect_draw.glsl. No Hlms directive mark and no at-sign appears in any comment here.
#ifndef JAH_REFLECT_LOBE_GLSL
#define JAH_REFLECT_LOBE_GLSL

/// What a draw L of the lobe's normal H weighs in the two parts.
vec2 jahReflectGains( vec3 N, vec3 V, vec3 L, vec3 H, float alpha, vec2 ab )
{
	const float c = 1.0 - clamp( dot( V, H ), 0.0, 1.0 ), c2 = c * c, F = c2 * c2 * c;
	return jahGgxG2OverG1( N, V, L, alpha ) * vec2( 1.0 - F, F ) / max( ab, vec2( 1e-6 ) );
}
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
		gain = jahReflectGains( N, V, L, H, alpha, ab );
	}
	return L - 2.0 * min( dot( L, G ), 0.0 ) * G;
}

/// THE SAME LOBE TOWARD A GIVEN L above G, its two branches (the draw's own and the one folded about G) together: the density the draw above
/// has there (`pdf`), and the two parts' lobe there, so that a light from L drawn with any density p weighs it / p.
vec2 jahReflectLobeAt( vec3 N, vec3 G, vec3 V, vec3 L, float alpha, vec2 ab, out float pdf )
{
	const vec3 M = L - 2.0 * dot( L, G ) * G;
	const float a = jahGgxVndfPdf( N, V, L, alpha ), b = jahGgxVndfPdf( N, V, M, alpha );
	pdf = a + b;
	return a * jahReflectGains( N, V, L, normalize( V + L ), alpha, ab ) + b * jahReflectGains( N, V, M, normalize( V + M ), alpha, ab );
}

#endif   // JAH_REFLECT_LOBE_GLSL
