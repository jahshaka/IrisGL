// jah_photon_gather.glsl - THE NEW GATHER's ONE PARAMETER BLOCK and what its jobs share: the eyes, the probe's record, the
// atlas's directions. The C++ mirror is PhotonGather.cpp's ViewParams (vec4s). The ray job reads it through its uniform
// block, behind the hit set's; a job with no rays (an Ogre compute job, JAH_PHOTON_JOB) through a buffer of its own.
#ifndef JAH_PHOTON_GATHER_GLSL
#define JAH_PHOTON_GATHER_GLSL

#include "jah_rq_finite.glsl"

/// A probe's map: 8 x 8 directions of equal solid angle over the whole sphere, one ray each.
const int kProbeSide = 8;
const float kFourPi = 12.566370614;

struct PhotonEye
{
	vec4 pos;	// the camera (xyz), 1 perspective / 0 orthographic (w)
	vec4 rayTL;
	vec4 rayRight;
	vec4 rayDown;
	vec4 fwd;
};
struct PhotonView
{
	PhotonEye eye[2];
	vec4 viewAxisX;
	vec4 viewAxisY;
	vec4 viewAxisZ;
	vec4 proj;		// A, B of the depth's projection, the rasteriser's snap in pixels, the drawn surface's footprints
	vec4 size;		// one eye's width and height, the eyes, the probe stride (pixels)
	vec4 grid;		// one eye's probes in x and y, the frame's sample index, 0
	vec4 reach;		// the near query's end, the far query's start and its end (0: none), 0
	PhotonEye last[2];	// last frame's eyes
	vec4 history;	// the mean's cap in frames, last frame's mean stands, the interpolation unweighted (an arm), the filter on
};
#ifdef JAH_PHOTON_JOB
layout( std430, ogre_U0 ) readonly restrict buffer PhotonViewBuffer { PhotonView pv; };
#else
#define JAH_HIT_PARAMS jahPhotonBlock.hit
#include "jah_rq_hit_params.glsl"
layout( set = 0, binding = 1 ) uniform PhotonParams { JahHitParams hit; PhotonView view; } jahPhotonBlock;
#define pv jahPhotonBlock.view
#endif

/// ONE PROBE: its surface point (w = 1 valid), its shading normal, its geometric normal (w = the point's own error).
struct PhotonProbe { vec4 posW; vec4 normalW; vec4 geomW; };

/// The eye by constant selects (never a uniform array indexed by a loop's value).
PhotonEye photonEye( int e ) { return e == 1 ? pv.eye[1] : pv.eye[0]; }
PhotonEye photonLastEye( int e ) { return e == 1 ? pv.last[1] : pv.last[0]; }

uint photonProbeIndex( ivec2 cell, int eye )
{
	const ivec2 g = ivec2( pv.grid.xy );
	return uint( ( eye * g.y + cell.y ) * g.x + cell.x );
}
/// The atlas's corner of a probe's map: the grid, the second eye's below the first's.
ivec2 photonAtlasCorner( ivec2 cell, int eye ) { return ivec2( cell.x, cell.y + eye * int( pv.grid.y ) ) * kProbeSide; }

float photonViewDistance( PhotonEye e, float raw )
{
	return e.pos.w < 0.5 ? abs( ( raw - pv.proj.x ) / pv.proj.y ) : pv.proj.y / ( raw - pv.proj.x );
}
vec3 photonWorldAt( PhotonEye e, vec2 uv, float dist )
{
	const vec3 plane = e.rayTL.xyz + e.rayRight.xyz * uv.x + e.rayDown.xyz * uv.y;
	return e.pos.w < 0.5 ? e.pos.xyz + plane + e.fwd.xyz * dist : e.pos.xyz + plane * dist;
}
/// ...and back: where the eye sees a point (false: behind it).
bool photonProject( PhotonEye e, vec3 world, out vec2 uv )
{
	const vec3 rel = world - e.pos.xyz;
	const float ahead = dot( rel, e.fwd.xyz );
	const vec3 plane = ( e.pos.w < 0.5 ? rel - e.fwd.xyz * ahead : rel / max( ahead, 1e-6 ) ) - e.rayTL.xyz;
	uv = vec2( dot( plane, e.rayRight.xyz ) / dot( e.rayRight.xyz, e.rayRight.xyz ),
			   dot( plane, e.rayDown.xyz ) / dot( e.rayDown.xyz, e.rayDown.xyz ) );
	return ahead > 0.0;
}
vec3 photonWorldNormal( vec3 stored )
{
	const vec3 n = stored * 2.0 - 1.0;
	return dot( n, n ) > 1e-6 ? normalize( pv.viewAxisX.xyz * n.x + pv.viewAxisY.xyz * n.y + pv.viewAxisZ.xyz * n.z )
							  : vec3( 0.0 );
}

/// THE EQUAL-AREA OCTAHEDRAL MAP (Clarberg 2008): the unit square onto the sphere, every area kept, so a texel of the
/// k x k map holds 4 pi / k^2 whatever its place and a uniform draw in it is a uniform draw of its solid angle.
vec3 photonDirOf( vec2 uv )
{
	const vec2 q = uv * 2.0 - 1.0;
	const vec2 a = abs( q );
	const float d = 1.0 - ( a.x + a.y );
	const float r = 1.0 - abs( d );
	const float phi = r > 0.0 ? ( ( a.y - a.x ) / r + 1.0 ) * 0.785398163 : 0.0;
	const float f = r * sqrt( max( 2.0 - r * r, 0.0 ) );
	return vec3( ( q.x < 0.0 ? -1.0 : 1.0 ) * f * cos( phi ), ( q.y < 0.0 ? -1.0 : 1.0 ) * f * sin( phi ),
				 ( d < 0.0 ? -1.0 : 1.0 ) * ( 1.0 - r * r ) );
}

/// A probe's own sample of the frame: two hashed offsets advanced by the plastic sequence (each cell's walk is uniform in
/// the unit square over the frames, and neighbours are unrelated).
uint photonHash( uint x )
{
	x ^= x >> 16u; x *= 0x7feb352du; x ^= x >> 15u; x *= 0x846ca68bu; x ^= x >> 16u;
	return x;
}
vec2 photonSample( uint key, uint frame )
{
	const uint a = photonHash( key ), b = photonHash( a ^ 0x9e3779b9u );
	return min( vec2( a + frame * 3242174889u, b + frame * 2447445414u ) / 4294967296.0, vec2( 0.99999994 ) );
}

/// THE RAY a probe casts through a texel of its map this frame, and the distance the atlas holds for one the sky answered.
vec3 photonRayDir( uint probe, ivec2 texel )
{
	const uint lane = uint( texel.y * kProbeSide + texel.x );
	return photonDirOf( ( vec2( texel ) + photonSample( probe * 64u + lane + 0x51ed270bu, uint( pv.grid.z ) ) ) /
						float( kProbeSide ) );
}
float photonSkyDistance() { return 65504.0; }

/// The nine real spherical harmonics of a direction (three a column), and the clamped cosine's share of a band over pi.
mat3 photonSh9( vec3 d )
{
	return mat3( vec3( 0.282095, 0.488603 * d.y, 0.488603 * d.z ),
				 vec3( 0.488603 * d.x, 1.092548 * d.x * d.y, 1.092548 * d.y * d.z ),
				 vec3( 0.315392 * ( 3.0 * d.z * d.z - 1.0 ), 1.092548 * d.x * d.z, 0.546274 * ( d.x * d.x - d.y * d.y ) ) );
}
#define photonY0( y ) y[0].x
#define photonY1( y ) y[0].y
#define photonY2( y ) y[0].z
#define photonY3( y ) y[1].x
#define photonY4( y ) y[1].y
#define photonY5( y ) y[1].z
#define photonY6( y ) y[2].x
#define photonY7( y ) y[2].y
#define photonY8( y ) y[2].z
float photonCosineOverPi( int k ) { return k == 0 ? 1.0 : ( k < 4 ? 2.0 / 3.0 : 0.25 ); }

#endif   // JAH_PHOTON_GATHER_GLSL
