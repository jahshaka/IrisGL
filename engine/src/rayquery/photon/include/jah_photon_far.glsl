// jah_photon_far.glsl - THE FAR CACHE, what its jobs share (the lattice: photon/far/FarLattice.h; the pool: FarPool.h).
// THE ATLAS: a probe's three 8 x 8 tiles side by side, kFarAcross probes a row: (a) the mean radiance by direction (the equal-area
// map, photonDirOf) and its samples' deviation; (b) the irradiance over pi by normal, the same map at its 7 x 7 NODES i / 6 (the
// eighth row and column repeat the seventh), so that the six axes are texels and no read leaves the map, and the share of the sky; (c) by direction, THE PLANE of the nearest surface its rays met: the normal toward the probe as an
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
const int kFarFirstRays = 4;		///< ...kFirstRays
/// A plane's height where every ray missed (the direction answers every point) and where one met a surface's back (it answers none).
const float kFarOpen = 60000.0, kFarBuried = -60000.0;

/// One visit, or an entry to clear. The C++ mirror: PhotonGather.cpp FarVisit.
struct PhotonFarVisit
{
	vec4 at;	// the probe's place in the world, the visit's draw
	vec4 job;	// its place in the pool (-1: clear the entry), its entry in the index, 1 = its means start again (this record and the kFarFirstRays - 1 after it), 2 = and hold none (one record), 3 = one of those after it, its first visits with this one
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

/// photonOctOf's direction, and photonDirOf's place in its map.
vec3 photonOctDir( vec2 p )
{
	const float z = 1.0 - abs( p.x ) - abs( p.y );
	const vec2 q = z >= 0.0 ? p : ( 1.0 - abs( p.yx ) ) * vec2( p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0 );
	return normalize( vec3( q, z ) );
}
vec2 photonUvOf( vec3 d )
{
	const vec2 a = abs( d.xy );
	const float r = sqrt( max( 1.0 - abs( d.z ), 0.0 ) ), t = a.x + a.y > 0.0 ? atan( a.y, a.x ) * 0.636619772 : 0.0;
	const vec2 q = d.z < 0.0 ? vec2( 1.0 - t * r, 1.0 - ( 1.0 - t ) * r ) : vec2( ( 1.0 - t ) * r, t * r );
	return q * vec2( d.x < 0.0 ? -0.5 : 0.5, d.y < 0.0 ? -0.5 : 0.5 ) + 0.5;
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

#ifdef JAH_PHOTON_FAR_READ
/// THE ARMS (pv.reach.w's bits): every read is 0 (far.off); a read asks no probe's plane (far.distanceOff).
const uint kFarArmOff = 1u, kFarArmNoPlane = 2u;
/// The map's texel past its edge: the one the sphere has there.
ivec2 photonFarWrap( ivec2 q )
{
	q = q.x < 0 || q.x > 7 ? ivec2( clamp( q.x, 0, 7 ), 7 - q.y ) : q;
	return q.y < 0 || q.y > 7 ? ivec2( 7 - q.x, clamp( q.y, 0, 7 ) ) : q;
}
/// A STORED PLANE's ERROR at a point d metres from the probe, over d: the bound of its half floats. The normal's two octahedral
/// numbers are each off by at most e = 2^-12 (half a step in [ 1/2, 1 )), the third by 2e, over a length of at least 1 / sqrt( 3 ):
/// sqrt( 6 ) sqrt( 3 ) e = 0.00104; the height, at most d on that plane, by half of 2^-10: 0.00049. Together 0.00153, held at 0.002.
/// So a wall's own point is lifted by it before the test, and a point further before the plane than it is NOT ON THE SURFACE MET.
const float kFarPlaneError = 0.002;
const float kFarRefusedTaken = 4.0;
/// THE READ at P, on a surface of plane normal G and shading normal N: the mean radiance arriving about N (E / pi), the sky's share in w.
/// `from` is P lifted off its surface. A level gives its eight probes about P by the trilinear weight times the probe's fade-in;
/// ONE BEHIND P's OWN PLANE NEVER ANSWERS: its way to P ends at P's back, on a pane too, which its rays crossed and stored no plane of.
/// ONE ANSWERS ONLY IF `from` IS NOT BEHIND THE PLANE of the surface it met in that direction (a direction not yet sent, or one that
/// met a surface's back, answers no point). A POINT BEFORE THAT PLANE is not on what the direction met, whose rays may all have passed
/// beside what stands between: then the eight directions beside it are asked too, and one refusal is enough. What a level does not
/// take the next coarser one is asked for; WHERE EVERY PROBE IT HOLDS THERE REFUSES, a coarser one answers only if its direction met
/// the very plane the point stands on: it is further away and sees the walls between in less than one direction. The sum is divided
/// by the weight it took: a refusal darkens nothing. A level that answers in part takes THE REFUSED SHARE too, up to kFarRefusedTaken times
/// what answered (continuous to none as the last answer fades): by a wall the coarser probes stand further off it than this level's
/// own. The share a fading probe does not take yet is not refused and stays the coarser levels'. No probe answers: 0, `answered` false, never the sky. Past the outermost
/// level's reach the light gives way to none, by the point's distance from the head.
/// (No ray proves the way free, for a job with none reads the same: spikes/photon-rewrite/LEAD-RULINGS-RUN.md 15.)
/// photonFarReadOf with `radiance`: the mean radiance arriving FROM the direction N instead, over the direction's own 0.25 rad (w no share).
vec4 photonFarRadianceAt( ivec2 tile, vec3 d )
{
	const vec2 q = photonUvOf( d ) * 8.0 - 0.5, f = fract( q );
	const ivec2 c = ivec2( floor( q ) );
	return mix( mix( JAH_FAR_ATLAS( tile + photonFarWrap( c ) ), JAH_FAR_ATLAS( tile + photonFarWrap( c + ivec2( 1, 0 ) ) ), f.x ),
				mix( JAH_FAR_ATLAS( tile + photonFarWrap( c + ivec2( 0, 1 ) ) ), JAH_FAR_ATLAS( tile + photonFarWrap( c + ivec2( 1, 1 ) ) ), f.x ), f.y );
}
vec4 photonFarReadOf( vec3 P, vec3 from, vec3 G, vec3 N, const bool radiance, out bool answered )
{
	const uint arms = uint( pv.reach.w );
	const vec3 rel = abs( P - pv.farHead.xyz );
	const float away = max( rel.x, max( rel.y, rel.z ) );
	const vec2 inB = photonUvOf( N ) * 6.0 + 0.5;
	vec4 sum = vec4( 0.0 );
	float left = 1.0, past = 1.0, cell = 1.0;
	bool shut = false;
	const int levels = ( arms & kFarArmOff ) != 0u ? 0 : int( pv.farHead.w );
	for( int l = 0; l < levels && left > 1e-4; ++l, cell *= 2.0 )
	{
		const float share = clamp( ( kFarReach - away / cell ) / kFarBlend, 0.0, 1.0 );
		if( !( share > 0.0 ) )
			continue;
		past *= 1.0 - share;
		const vec3 at = P / cell - kFarOffset, low = floor( at ), f = at - low;
		vec4 got = vec4( 0.0 );
		float took = 0.0, refused = 0.0;
		for( int k = 0; k < 8; ++k )
		{
			const vec3 o = vec3( k & 1, ( k >> 1 ) & 1, k >> 2 ), c = low + o, t = mix( 1.0 - f, f, o );
			const ivec3 m = ivec3( c - float( kFarSide ) * floor( ( c + 0.5 ) / float( kFarSide ) ) );
			const uint e = JAH_FAR_INDEX( photonFarEntry( ( ( l * kFarSide + m.z ) * kFarSide + m.y ) * kFarSide + m.x ) );
			const float w = t.x * t.y * t.z * float( e >> 16u ) / kFarFade;
			if( !( w > 0.0 ) )
				continue;
			const int place = int( e & 0xffffu ) - 1;
			if( ( arms & kFarArmNoPlane ) == 0u )
			{
				const vec3 to = from - ( c + kFarOffset ) * cell;
				const float d = length( to );
				const ivec2 dirAt = clamp( ivec2( photonUvOf( to / max( d, 1e-6 ) ) * 8.0 ), ivec2( 0 ), ivec2( 7 ) );
				const vec4 plane = JAH_FAR_ATLAS( photonFarTile( place, 2 ) + dirAt );
				const vec3 x = to + G * ( kFarPlaneError * d );
				const float before = dot( photonOctDir( plane.xy ), x ) + plane.z;
				const bool stands = dot( photonOctDir( plane.xy ), to - ( from - P ) ) + plane.z > kFarPlaneError * d;
				bool sees = plane.w > 0.5 && !( before < 0.0 ) && !( dot( G, to - ( from - P ) ) > kFarPlaneError * d );
				sees = sees && !( shut && stands );
				for( int b = 0; b < 9 && sees && stands; ++b )
				{
					const vec4 beside = JAH_FAR_ATLAS( photonFarTile( place, 2 ) + photonFarWrap( dirAt + ivec2( b % 3, b / 3 ) - 1 ) );
					sees = !( beside.w > 0.5 ) || !( dot( photonOctDir( beside.xy ), x ) + beside.z < 0.0 );
				}
				if( !sees )
				{
					refused += w;
					continue;
				}
			}
			got += ( radiance ? photonFarRadianceAt( photonFarTile( place, 0 ), N ) : JAH_FAR_ATLAS_AT( vec2( photonFarTile( place, 1 ) ) + inB ) ) * w;
			took += w;
		}
		const float takes = min( took + refused, kFarRefusedTaken * took );
		sum += got * ( left * share * takes / max( took, 1e-6 ) );
		left *= 1.0 - share * takes;
		shut = shut || ( refused > 0.0 && !( took > 0.0 ) );
	}
	answered = left < 1.0;
	return answered ? sum * ( ( 1.0 - past ) / ( 1.0 - left ) ) : vec4( 0.0 );
}
vec4 photonFarRead( vec3 P, vec3 from, vec3 G, vec3 N, out bool answered ) { return photonFarReadOf( P, from, G, N, false, answered ); }
#endif

#endif   // JAH_PHOTON_FAR_GLSL
