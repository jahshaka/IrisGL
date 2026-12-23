// jah_photon_sh.glsl - THE NEW GATHER's NINE HARMONICS, one text for the filter that writes them, the integrate that reads
// them and the CPU row engine.probe_anchor_law, which COMPILES this file (float as double).
#ifndef JAH_PHOTON_SH_GLSL
#define JAH_PHOTON_SH_GLSL

/// The nine real spherical harmonics of a direction (three a column), and the clamped cosine's share of a band over pi.
mat3 photonSh9( vec3 d )
{
	return mat3( vec3( 0.282095, 0.488603 * d.y, 0.488603 * d.z ),
				 vec3( 0.488603 * d.x, 1.092548 * d.x * d.y, 1.092548 * d.y * d.z ),
				 vec3( 0.315392 * ( 3.0 * d.z * d.z - 1.0 ), 1.092548 * d.x * d.z, 0.546274 * ( d.x * d.x - d.y * d.y ) ) );
}
#define photonY0( sh ) sh[0].x
#define photonY1( sh ) sh[0].y
#define photonY2( sh ) sh[0].z
#define photonY3( sh ) sh[1].x
#define photonY4( sh ) sh[1].y
#define photonY5( sh ) sh[1].z
#define photonY6( sh ) sh[2].x
#define photonY7( sh ) sh[2].y
#define photonY8( sh ) sh[2].z
float photonCosineOverPi( int k ) { return k == 0 ? 1.0 : ( k < 4 ? 2.0 / 3.0 : 0.25 ); }


/// THE ANCHOR. Nine harmonics hold the clamped cosine band-limited: at the normal a ray at the cosine m weighs
/// 3/32 + m/2 + 15/32 m^2, not m (8 % low at 0.45, 6 % high at 1), so uneven light reads wrong. What coefficient 0 takes so that
/// the nine read AT THE PROBE's NORMAL are the rays' own cosine sum: `exact` that sum over pi, `band` the nine's reading. The
/// harmonics then carry only the change with the normal.
vec4 photonAnchor( vec4 exact, vec4 band ) { return ( exact - band ) / 0.282095; }

#endif
