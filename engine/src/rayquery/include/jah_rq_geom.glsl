// JAH_NOT_ESTIMATE( not an estimator of light: geometry )
// A RAY'S HIT, AS A SURFACE — its GEOMETRIC normal, rebuilt from the triangle
// the ray committed to (PHOTON-CARDS-2 fix round, audit F3).
//
// WHY: the card read picks the card that FACES the hit surface
// (jah_rq_card.glsl). A committed hit carries no normal (VK_KHR_ray_tracing_
// position_fetch would; the fork does not enable it), and the reversed ray is
// not the normal: within two card texels of a box's edge, at more than 45
// degrees of incidence, the NEIGHBOUR face's card faces the ray more squarely
// and wins — a stripe with the other face's lighting — and past 87 degrees the
// true card fails the facing test outright.
//
// HOW: the GPU scene's GEOMETRY ROWS (GpuScene::geomBuffer — one row per
// mesh, level and submesh, the device addresses of the vertex and index
// buffers THE RASTER DRAWS FROM plus the vertex layout: Ogre's
// VctVoxelizer::GeometryRow, 48 bytes, three uvec4 lanes) and a per-slot table
// the ray tier keeps with the TLAS (the row of the level the slot's
// NEAR copy was built from, the instance job rq_tlas_write.comp). The hit's
// geometry index is the submesh (rows of one level are contiguous), its
// primitive index the triangle; three indices, three positions, the object-to-
// world transform the ray query hands back, one cross product. A row the scene
// never staged reads zero addresses and the function says so.
//
// THE DECODE IS THE VOXELISER'S, THE ONE TEXT: jah_geom_rows.glsl (GeometryRow,
// geomIndex, geomPosition), which the voxeliser's jobs insert as the piece
// JahGeomRows and this file includes. What is here is the normal.
//
// HOW A CALLER BINDS IT: JAH_GEOM_SLOTS (uint, entries in the per-slot table),
// JAH_GEOM_ROW_OF(slot) (uint, 0xFFFFFFFF = no row), JAH_GEOM_LANE(row, k)
// (uvec4, lane k = 0..2 of a row). The caller enables GL_EXT_buffer_reference
// and GL_EXT_buffer_reference_uvec2.
//
// No Hlms directive mark anywhere in this file.

#ifndef JAH_RQ_GEOM_GLSL
#define JAH_RQ_GEOM_GLSL

#include "jah_geom_rows.glsl"
#include "jah_shading_normal.glsl"

/// A device address plus a byte offset (the carry by hand: shaderInt64 is off).
uvec2 jahGeomAddressPlus( uvec2 a, uint bytes )
{
	const uint lo = a.x + bytes;
	return uvec2( lo, a.y + ( lo < a.x ? 1u : 0u ) );
}

/// The hit's GEOMETRY ROW (the slot's near row plus the BLAS geometry - the submesh); false where the slot has none or
/// the scene never staged it (zero addresses).
bool jahHitGeomRow( uint slot, uint geometryIndex, out GeometryRow g )
{
	g.addresses = uvec4( 0u );
	g.layout0 = uvec4( 0u );
	g.layout1 = uvec4( 0u );
	if( slot >= JAH_GEOM_SLOTS )
		return false;
	uint row = JAH_GEOM_ROW_OF( slot );
	if( row == 0xFFFFFFFFu )
		return false;
	row += geometryIndex;
	g.addresses = JAH_GEOM_LANE( row, 0u );
	g.layout0 = JAH_GEOM_LANE( row, 1u );
	g.layout1 = JAH_GEOM_LANE( row, 2u );
	return ( g.addresses.x | g.addresses.y ) != 0u && ( g.addresses.z | g.addresses.w ) != 0u;
}

/// The hit triangle's WOUND normal in WORLD space - cross( w1 - w0, w2 - w0 ) of its transformed corners, the side the
/// rasteriser draws as the front (Ogre's counter-clockwise front faces, after the instance's transform: a mirrored
/// instance's world winding is the one its pixels are culled by) - unturned. False when the slot has no geometry row.
bool jahHitWoundNormal( uint slot, uint geometryIndex, uint primitive, mat4x3 objectToWorld, out vec3 n )
{
	n = vec3( 0.0, 0.0, 1.0 );
	GeometryRow g;
	if( !jahHitGeomRow( slot, geometryIndex, g ) )
		return false;
	// the three corners by name (DYN-INDEX-1: no local array indexed by a loop counter)
	const vec3 w0 = objectToWorld * vec4( geomPosition( g, geomIndex( g, primitive * 3u + 0u ) ), 1.0 );
	const vec3 w1 = objectToWorld * vec4( geomPosition( g, geomIndex( g, primitive * 3u + 1u ) ), 1.0 );
	const vec3 w2 = objectToWorld * vec4( geomPosition( g, geomIndex( g, primitive * 3u + 2u ) ), 1.0 );
	const vec3 c = cross( w1 - w0, w2 - w0 );
	const float len = length( c );
	if( !( len > 1e-12 ) )
		return false;
	n = c / len;
	return true;
}

/// The hit triangle's geometric normal in WORLD space, turned to face the ray's
/// origin (against `dir`). False when the slot has no geometry row.
bool jahHitGeometricNormal( uint slot, uint geometryIndex, uint primitive, mat4x3 objectToWorld,
							vec3 dir, out vec3 n )
{
	if( !jahHitWoundNormal( slot, geometryIndex, primitive, objectToWorld, n ) )
	{
		n = -dir;
		return false;
	}
	if( dot( n, dir ) > 0.0 )
		n = -n;
	return true;
}

/// THE HIT's SHADING NORMAL in WORLD space (FLAT-MIRROR-1 stage 3; jah_shading_normal.glsl the arithmetic): the
/// mesh's vertex normals at the hit's barycentrics, turned to the side of `g` - the triangle's geometric normal facing the
/// ray's origin - and over the view's floor toward `V`. False (n = g) when the slot has no geometry row, or THE MESH HAS
/// NO NORMALS: the triangle's own normal then, tested by the row's FLAG (geomNormal's (0, 1, 0) for such a mesh is a
/// silent fallback, never a normal).
bool jahHitShadingNormal( uint slot, uint geometryIndex, uint primitive, vec2 bary, mat4x3 objectToWorld, vec3 g,
						  vec3 V, out vec3 n )
{
	n = g;
	GeometryRow r;
	if( !jahHitGeomRow( slot, geometryIndex, r ) || ( r.layout1.x & GeomNormalMask ) == GeomNormalNone )
		return false;
	// the three corners by name (DYN-INDEX-1)
	const vec3 n0 = geomNormal( r, geomIndex( r, primitive * 3u + 0u ) );
	const vec3 n1 = geomNormal( r, geomIndex( r, primitive * 3u + 1u ) );
	const vec3 n2 = geomNormal( r, geomIndex( r, primitive * 3u + 2u ) );
	return jahShadingNormal( n0, n1, n2, bary, objectToWorld[0], objectToWorld[1], objectToWorld[2], g, V, n );
}

#endif   // JAH_RQ_GEOM_GLSL
