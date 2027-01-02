// JAH_NOT_ESTIMATE( not an estimator of light: what the sun contact's and the area visibility's jobs share: the eyes and a pixel's surface )
// jah_photon_direct.glsl - THE DIRECT LIGHT's TWO SCREEN JOBS (rq_photon_sun_contact.comp, rq_photon_area_bits.comp): their one block, the
// tables their rays read and the surface a ray leaves. The C++ mirror is PhotonDirect.cpp's. An eye is a layer of every screen image, a
// slice of the dispatch. A job's answer is 7, its own 8 and on.
#ifndef JAH_PHOTON_DIRECT_GLSL
#define JAH_PHOTON_DIRECT_GLSL
#include "jah_rq_finite.glsl"
#include "photon/include/jah_photon_eye.glsl"

layout( set = 0, binding = 0 ) uniform JahTlas tlas;
layout( set = 0, binding = 1 ) uniform DirectParams
{
	PhotonEye eye[2];
	PhotonEye last[2];	// last frame's (the area visibility's)
	vec4 viewAxisX;
	vec4 viewAxisY;
	vec4 viewAxisZ;
	vec4 proj;		// A, B of the depth's projection, the rasteriser's snap in pixels, the drawn surface's footprints
	vec4 size;		// one eye's width and height, the eyes, the pixels across a ray
	vec4 tables;	// the geometry rows' slots, the instances, the alpha table's device address (z, w: a uvec2's bits)
	vec4 sun;		// toward the sun, the contact's range
	vec4 knobs;		// the share of the range the sun contact hands over to the map in, the shadow casters' mask
} pd;
layout( set = 0, binding = 2 ) uniform sampler2DArray gBufNormals;
layout( set = 0, binding = 3 ) uniform sampler2DArray sceneDepth;
layout( std430, set = 0, binding = 4 ) readonly buffer JahGeomRowOfSlot { uint jahGeomRowOfSlot[]; };
layout( std430, set = 0, binding = 5 ) readonly buffer JahGeomRows { uvec4 jahGeomRows[]; };
layout( std430, set = 0, binding = 6 ) readonly buffer JahHitInstances { uvec4 jahHitInstances[]; };
#define JAH_GEOM_SLOTS uint( pd.tables.x )
#define JAH_GEOM_ROW_OF( slot ) jahGeomRowOfSlot[slot]
#define JAH_GEOM_LANE( row, k ) jahGeomRows[( row ) * 3u + ( k )]
#define JAH_HIT_INSTANCE( s, k ) jahHitInstances[( s ) * 10u + ( k )]
#define JAH_HIT_INSTANCES uint( pd.tables.y )
#define JAH_ALPHA_TABLE floatBitsToUint( pd.tables.zw )
#include "jah_rq_geom.glsl"
#include "jah_rq_alpha.glsl"
#include "jah_rq_hit_flags.glsl"
#include "jah_ray_origin.glsl"	// (a drawn point's two errors: the bounds alone)
#include "photon/include/jah_ray_origin_line.glsl"

/// The eye by constant selects (never a uniform array indexed by a loop's value).
PhotonEye directEye( int e ) { return e == 1 ? pd.eye[1] : pd.eye[0]; }
PhotonEye directLastEye( int e ) { return e == 1 ? pd.last[1] : pd.last[0]; }

int gnEye = 0;
#define JAH_GN_RAW( q ) texelFetch( sceneDepth, ivec3( ( q ), gnEye ), 0 ).x
#define JAH_GN_WORLD( q, raw ) photonWorldAt( directEye( gnEye ), ( vec2( q ) + 0.5 ) / pd.size.xy, photonEyeDistance( directEye( gnEye ), raw, pd.proj.xy ) )
#include "jah_geometric_normal.glsl"

/// What the eye `gnEye` drew at a pixel: its point, its shading and geometric normals and the side it is seen from, unit; its view
/// distance, the point's own error, how far the drawn surface may lie from level 0. False: nothing was drawn there.
struct DirectSurface { vec3 P; vec3 N; vec3 G; vec3 V; float dist; float err; float drawn; };
bool directSurface( ivec2 px, out DirectSurface s )
{
	const float raw = JAH_GN_RAW( px );
	const vec3 n = texelFetch( gBufNormals, ivec3( px, gnEye ), 0 ).xyz * 2.0 - 1.0;
	s = DirectSurface( vec3( 0.0 ), vec3( 0.0 ), vec3( 0.0 ), vec3( 0.0 ), 0.0, 0.0, 0.0 );
	if( !( raw > 0.0 && raw < 1.0 && dot( n, n ) > 1e-6 ) )
		return false;
	const PhotonEye e = directEye( gnEye );
	const bool perspective = e.pos.w > 0.5;
	s.N = normalize( pd.viewAxisX.xyz * n.x + pd.viewAxisY.xyz * n.y + pd.viewAxisZ.xyz * n.z );
	s.dist = photonEyeDistance( e, raw, pd.proj.xy );
	s.P = photonWorldAt( e, ( vec2( px ) + 0.5 ) / pd.size.xy, s.dist );
	s.V = perspective ? normalize( e.pos.xyz - s.P ) : -e.fwd.xyz;
	s.G = jahGeometricNormal( px, ivec2( pd.size.xy ), raw, s.P, s.N, s.V );
	s.err = jahDepthPointError( raw, s.dist, pd.proj.y, perspective, perspective ? ( s.P - e.pos.xyz ) / s.dist : e.fwd.xyz, e.fwd.xyz, s.G,
								length( e.rayDown.xyz ) / pd.size.y * ( perspective ? s.dist : 1.0 ), pd.proj.z );
	s.drawn = jahViewDrawnBound( pd.proj.w, s.P, e.pos.xyz, e.rayDown.xyz, pd.size.y, perspective );
	return true;
}
/// Where a ray along `dir` leaves it: its own surface found in every near copy, a caster or not.
JahRayStart directStart( DirectSurface s, vec3 dir ) { return jahRayLineStart( s.P, s.G, s.N, dir, s.dist, s.err, s.drawn, 0x0Fu ); }

#endif   // JAH_PHOTON_DIRECT_GLSL
