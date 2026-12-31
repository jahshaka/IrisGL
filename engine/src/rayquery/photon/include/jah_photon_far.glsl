// jah_photon_far.glsl - THE FAR CACHE, what its jobs share (the lattice: photon/far/FarLattice.h; the pool: FarPool.h).
// THE ATLAS: a probe's three 8 x 8 tiles side by side, kFarAcross probes a row: (a) the mean radiance by direction (the equal-area
// map, photonDirOf) and its samples' deviation; (b) the irradiance over pi by normal, the same map over 6 x 6 and a texel of border,
// and the share of the sky; (c) by direction, THE PLANE of the nearest surface its rays met: the normal toward the probe as an
// octahedron's two numbers, the probe's height over it, and the direction's visits.
// THE INDEX: an entry a cell, 0 none, else the probe's place + 1 and its first visits (to kFarFade) from bit 16.
// No Hlms directive mark appears in any comment here.
#ifndef JAH_PHOTON_FAR_GLSL
#define JAH_PHOTON_FAR_GLSL

const int kFarSide = 48;			///< FarLattice.h kSide
const float kFarOffset = 0.41421356;	///< ...kOffset
const float kFarReach = 23.0;		///< ...kReach
const float kFarBlend = 2.0;		///< ...kBlend
const int kFarAcross = 128;
const float kFarFade = 8.0;			///< FarPool.h kFadeVisits
/// A plane's height where every ray missed (the direction answers every point) and where one met a surface's back (it answers none).
const float kFarOpen = 60000.0, kFarBuried = -60000.0;

/// One visit, or an entry to clear. The C++ mirror: PhotonGather.cpp FarVisit.
struct PhotonFarVisit
{
	vec4 at;	// the probe's place in the world, the visit's draw
	vec4 job;	// its place in the pool (-1: clear the entry), its entry in the index, 1 = its means start again, 2 = and hold none, its first visits with this one
};

ivec2 photonFarTile( int place, int tile ) { return ivec2( ( place % kFarAcross ) * 24 + tile * 8, ( place / kFarAcross ) * 8 ); }
ivec2 photonFarEntry( int entry )
{
	const int level = entry / ( kFarSide * kFarSide * kFarSide ), i = entry % ( kFarSide * kFarSide * kFarSide );
	return ivec2( i % kFarSide + ( i / ( kFarSide * kFarSide ) ) * kFarSide, i / kFarSide % kFarSide + level * kFarSide );
}
vec2 photonOctOf( vec3 n )
{
	const vec2 p = n.xy / max( abs( n.x ) + abs( n.y ) + abs( n.z ), 1e-8 );
	return n.z >= 0.0 ? p : ( 1.0 - abs( p.yx ) ) * vec2( p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0 );
}

#ifdef JAH_PHOTON_FAR_MARKS
/// The frame's marks, a bit an entry (FarPool.h take).
layout( std430, set = 0, binding = 39 ) buffer FarMarks { uint farMarks[]; };
/// A point light is asked for at: every level that holds it.
void photonFarMark( vec3 P )
{
	const vec3 rel = abs( P - pv.farHead.xyz );
	const float away = max( rel.x, max( rel.y, rel.z ) );
	float cell = 1.0;
	for( int l = 0; l < int( pv.farHead.w ); ++l, cell *= 2.0 )
	{
		if( !( away < kFarReach * cell ) )
			continue;
		const ivec3 c = ivec3( floor( P / cell - kFarOffset ) );
		const ivec3 m = c - kFarSide * ivec3( floor( ( vec3( c ) + 0.5 ) / float( kFarSide ) ) );
		const uint i = uint( ( ( l * kFarSide + m.z ) * kFarSide + m.y ) * kFarSide + m.x ), b = 1u << ( i & 31u );
		if( ( farMarks[i >> 5u] & b ) == 0u )
			atomicOr( farMarks[i >> 5u], b );
	}
}
#endif

#endif   // JAH_PHOTON_FAR_GLSL
