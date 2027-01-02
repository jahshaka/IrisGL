// JAH_ESTIMATE( hit.material, photon_table ) the table's row and its maps at the ray's footprint
// jah_photon_material.glsl - THE TABLE AT A HIT: the material table's row (MaterialTable.h, 352 bytes, one a material) decoded
// as the host decodes it (decodeMaterialRow, field for field: gi.hit_reads_table), its five base maps read through the
// bindless set at the ray's own footprint, and the hit's shading normal with the normal map in the raster's frame.
//
// AN ID NOT WRITTEN IS NO SAMPLE: a map named by the row whose array the bound set does not hold (made after the frame's
// sync, or not resident) refuses the hit. Never a black, never the constant in the map's place: the caller drops the ray.
// A hit whose material has no row (an overlay's) is refused the same way.
//
// THE FOOTPRINT: a ray stands for a cone; its width where it lands, over the surface's slope, in the map's texels is the
// level the map is read at (one isotropic read, linear between texels and levels).
//
// WHAT IT DOES NOT READ: the detail maps. A map is read at the mesh's uv set 0, the only one a mesh has, in its slot's own address mode.
//
// Included after jah_rq_geom.glsl. The caller defines JAH_MATERIAL_SET (the texture table's set, RayQueryTier
// texTableBindings), JAH_MATERIAL_ROWS (a uvec2, the published rows' device address, 0 none), JAH_MATERIAL_SLOTS (a pool's
// slots) and JAH_HIT_INSTANCE( slot, lane ), the GPU scene's instances.
#ifndef JAH_PHOTON_MATERIAL_GLSL
#define JAH_PHOTON_MATERIAL_GLSL
layout( std430, set = JAH_MATERIAL_SET, binding = 0 ) readonly buffer JahWrittenArrays { uint jahWrittenArrays[]; };
layout( set = JAH_MATERIAL_SET, binding = 1 ) uniform sampler jahMapWrap;
layout( set = JAH_MATERIAL_SET, binding = 2 ) uniform sampler jahMapClamp;
layout( set = JAH_MATERIAL_SET, binding = 3 ) uniform sampler jahMapMirror;
layout( set = JAH_MATERIAL_SET, binding = 4 ) uniform sampler jahMapBorder;
#define JAH_BINDLESS_SET JAH_MATERIAL_SET
#define JAH_BINDLESS_BINDING 5
#include "jah_bindless.glsl"

layout( buffer_reference, std430, buffer_reference_align = 4 ) readonly buffer JahMaterialRowsRef { uint u[]; };

const uint kPhotonRowWords = 88u, kPhotonNoWord = 0xFFFFFFFFu;

/// The map of array `id` at `at`, `lod` its footprint, in the address mode `mode`. (A branch a mode: WebGPU has no array of samplers.)
vec4 photonMapAt( uint id, vec3 at, float lod, uint mode )
{
	if( mode == 0u )
		return jahBindlessSample( id, at, lod, jahMapWrap );
	if( mode == 1u )
		return jahBindlessSample( id, at, lod, jahMapClamp );
	if( mode == 2u )
		return jahBindlessSample( id, at, lod, jahMapMirror );
	return jahBindlessSample( id, at, lod, jahMapBorder );
}

/// A row decoded: MaterialRowFields' members, and the permutation word.
struct PhotonMaterial
{
	vec3 albedo; float metalness;
	vec3 f0; float roughness;
	vec3 specular; float normalWeight;
	vec3 emissive; float alphaCutoff;
	vec4 uvScaleBias;
	vec2 uvTurn;	///< cos, sin
	uint perm;
	uint maps;		///< bit k: base map k bound (albedo, emissive, roughness, metalness, normal)
	uint inSet;		///< bit k: ...and its array is written in the bound set
};

/// The five base maps' places among the raster's fifteen (kMaterialBaseMaps).
uint photonBaseMap( uint k ) { return k == 0u ? 0u : k == 1u ? 13u : k == 2u ? 3u : k == 3u ? 2u : 1u; }

bool photonArrayWritten( uint id )
{
	return ( id >> 5u ) < uint( jahWrittenArrays.length() ) && ( jahWrittenArrays[id >> 5u] & ( 1u << ( id & 31u ) ) ) != 0u;
}

/// The first word of a material word's row (MaterialTable.h materialRowOf).
uint photonRowBase( uint word )
{
	return ( ( ( word & 0x7FFFFFFFu ) >> 16u ) * 2u + ( word >> 31u ) ) * JAH_MATERIAL_SLOTS * kPhotonRowWords +
		   ( word & 0xFFFFu ) * kPhotonRowWords;
}

PhotonMaterial photonDecodeRow( JahMaterialRowsRef R, uint b )
{
#define JAH_ROW_F( w ) uintBitsToFloat( R.u[b + ( w )] )
	PhotonMaterial m;
	m.perm = R.u[b + 84u];
	const uint mode = ( m.perm >> 7u ) & 3u;
	const bool premultiplied = mode == 1u || mode == 3u;
	const float alpha = JAH_ROW_F( 15u ), alpha2 = alpha * alpha;
	vec3 kd = vec3( JAH_ROW_F( 4u ), JAH_ROW_F( 5u ), JAH_ROW_F( 6u ) );
	if( premultiplied )
		kd = alpha2 > 0.0 ? kd / alpha2 : vec3( 0.0 );
	m.albedo = kd * 3.14159265358979;
	m.specular = vec3( JAH_ROW_F( 8u ), JAH_ROW_F( 9u ), JAH_ROW_F( 10u ) );
	m.emissive = vec3( JAH_ROW_F( 40u ), JAH_ROW_F( 41u ), JAH_ROW_F( 42u ) );
	const vec3 f0 = vec3( JAH_ROW_F( 12u ), JAH_ROW_F( 13u ), JAH_ROW_F( 14u ) );
	m.metalness = 0.0;
	if( ( m.perm & 3u ) == 2u )
	{
		m.metalness = f0.x;
		m.f0 = vec3( 0.04 );
	}
	else
	{
		m.f0 = ( m.perm & 4u ) != 0u ? f0 : f0.xxx;
		if( premultiplied )
			m.f0 = alpha > 0.0 ? m.f0 / alpha : vec3( 0.0 );
	}
	m.roughness = JAH_ROW_F( 11u );
	m.normalWeight = JAH_ROW_F( 43u );
	m.alphaCutoff = JAH_ROW_F( 7u );
	m.uvScaleBias = vec4( JAH_ROW_F( 48u ), JAH_ROW_F( 49u ), JAH_ROW_F( 50u ), JAH_ROW_F( 51u ) );
	m.uvTurn = vec2( JAH_ROW_F( 52u ), JAH_ROW_F( 54u ) );
	m.maps = 0u;
	m.inSet = 0u;
	for( uint k = 0u; k < 5u; ++k )
	{
		const uint id = R.u[b + 68u + photonBaseMap( k )];
		if( id == kPhotonNoWord )
			continue;
		m.maps |= 1u << k;
		m.inSet |= photonArrayWritten( id ) ? 1u << k : 0u;
	}
#undef JAH_ROW_F
	return m;
}

/// What the lobe needs of a hit: the material with its maps read, and N the shading normal on the side the ray sees.
struct PhotonSurface
{
	PhotonMaterial m;
	vec3 N;
	vec2 uv;
	float lod;	///< the footprint in the map's whole width, log2 (a map of n texels is read at level lod + log2 n)
};

/// The eye behind the ray, where a pixel sees its light with no mean: the angle a pixel spans and the way from the eye to the ray's start.
vec2 photonPixel = vec2( 0.0 );

/// The surface at a hit: `t` its distance along `dir`, `cone` the ray's half angle, `facing` the triangle's normal on the
/// ray's side. False: NO SAMPLE.
bool photonSurface( uint slot, uint geometryIndex, uint primitive, vec2 bary, mat4x3 o2w, vec3 dir, float t, float cone,
					vec3 facing, out PhotonSurface s )
{
	const uvec2 at = JAH_MATERIAL_ROWS;
	const uvec4 raster = JAH_HIT_INSTANCE( slot, 9u );
	GeometryRow g;
	if( ( at.x | at.y ) == 0u || raster.x == kPhotonNoWord || !jahHitGeomRow( slot, geometryIndex, g ) )
		return false;
	JahMaterialRowsRef R = JahMaterialRowsRef( at );
	const uint b = photonRowBase( raster.x );
	s.m = photonDecodeRow( R, b );
	s.N = facing;
	s.uv = vec2( 0.0 );
	s.lod = 0.0;
	if( s.m.inSet != s.m.maps )
		return false;
	jahHitShadingNormal( slot, geometryIndex, primitive, bary, o2w, facing, -dir, s.N );
	if( s.m.maps == 0u )
		return true;
	const uint i0 = geomIndex( g, primitive * 3u ), i1 = geomIndex( g, primitive * 3u + 1u ), i2 = geomIndex( g, primitive * 3u + 2u );
	const vec3 w = vec3( 1.0 - bary.x - bary.y, bary );
	const vec2 a = geomUv( g, i0 ), e1 = geomUv( g, i1 ) - a, e2 = geomUv( g, i2 ) - a;
	const vec2 raw = a + e1 * w.y + e2 * w.z, scaled = raw * s.m.uvScaleBias.xy;
	s.uv = vec2( dot( vec2( s.m.uvTurn.x, -s.m.uvTurn.y ), scaled ), dot( s.m.uvTurn.yx, scaled ) ) + s.m.uvScaleBias.zw;
	// THE FOOTPRINT: the cone's width across the ray, never under the eye's pixel there, over the slope, times the uv a metre of the triangle spans
	const vec3 p0 = o2w * vec4( geomPosition( g, i0 ), 1.0 );
	const float world = length( cross( o2w * vec4( geomPosition( g, i1 ), 1.0 ) - p0, o2w * vec4( geomPosition( g, i2 ), 1.0 ) - p0 ) );
	const float mapped = abs( ( e1.x * e2.y - e1.y * e2.x ) * s.m.uvScaleBias.x * s.m.uvScaleBias.y );
	const float wide = max( 2.0 * t * tan( cone ), ( photonPixel.y + t ) * photonPixel.x ) / max( abs( dot( facing, dir ) ), 1e-4 );
	s.lod = log2( max( wide * sqrt( mapped / max( world, 1e-20 ) ), 1e-20 ) );
	vec4 normalTexel = vec4( 0.0 );
	for( uint k = 0u; k < 5u; ++k )
	{
		if( ( s.m.maps & ( 1u << k ) ) == 0u )
			continue;
		const uint map = photonBaseMap( k );
		const uint slice = ( R.u[b + 60u + map / 2u] >> ( 16u * ( map & 1u ) ) ) & 0xFFFFu;
		// (a lightmap is read at the mesh's own uv: MaterialTable.h kPermEmissiveAsLightmap)
		const vec2 uv = k == 1u && ( s.m.perm & ( 1u << 11u ) ) != 0u ? raw : s.uv;
		const vec4 c = photonMapAt( R.u[b + 68u + map], vec3( uv, float( slice ) ), s.lod, ( R.u[b + 87u] >> ( 2u * map ) ) & 3u );
		if( k == 0u )
			s.m.albedo *= ( s.m.perm & ( 1u << 10u ) ) != 0u ? c.rrr : c.rgb;
		else if( k == 1u )
			// (the raster's rule: under a black constant the map stands alone)
			s.m.emissive = ( ( s.m.perm & ( 1u << 14u ) ) != 0u ? c.rrr : c.rgb ) *
						   ( any( notEqual( s.m.emissive, vec3( 0.0 ) ) ) ? s.m.emissive : vec3( 1.0 ) );
		else if( k == 2u )
			s.m.roughness *= c.x;
		else if( k == 4u )
			normalTexel = c;
		else if( ( s.m.perm & 3u ) == 2u )
			s.m.metalness *= c.x;
		else if( ( s.m.perm & 3u ) == 1u )
			s.m.f0 *= ( s.m.perm & 4u ) != 0u ? c.rgb : c.rrr;
		else
			s.m.specular *= c.rgb;
	}
	// THE NORMAL MAP, in the frame of the vertex tangent the instance names (raster.y; none: the vertex normal stands)
	if( ( s.m.maps & 16u ) != 0u && raster.y != kPhotonNoWord )
	{
		GeomFloatRef V = GeomFloatRef( g.addresses.xy );
		const uint l0 = GEOM_LANE( g, i0, raster.y ), l1 = GEOM_LANE( g, i1, raster.y ), l2 = GEOM_LANE( g, i2, raster.y );
		const vec4 tangent = vec4( V.v[l0], V.v[l0 + 1u], V.v[l0 + 2u], V.v[l0 + 3u] ) * w.x +
							 vec4( V.v[l1], V.v[l1 + 1u], V.v[l1 + 2u], V.v[l1 + 3u] ) * w.y +
							 vec4( V.v[l2], V.v[l2 + 1u], V.v[l2 + 2u], V.v[l2 + 3u] ) * w.z;
		const vec3 T = o2w * vec4( tangent.xyz, 0.0 );
		const vec2 xy = ( s.m.perm & ( 1u << 12u ) ) != 0u	 ? normalTexel.xy
						: ( s.m.perm & ( 1u << 13u ) ) != 0u ? normalTexel.yw * 2.0 - 1.0
															 : normalTexel.xy * 2.0 - 1.0;
		const vec3 n = mix( vec3( 0.0, 0.0, 1.0 ), vec3( xy, sqrt( max( 0.0, 1.0 - dot( xy, xy ) ) ) ), s.m.normalWeight );
		const vec3 B = cross( s.N, normalize( T ) ) * tangent.w;
		const vec3 Nm = normalize( normalize( T ) * n.x + normalize( B ) * n.y + s.N * n.z );
		// (turned from the viewer it shades as the triangle does, the referee's rule)
		if( finite3( Nm ) )
			s.N = dot( Nm, -dir ) > 0.0 ? Nm : facing;
	}
	return true;
}

#endif   // JAH_PHOTON_MATERIAL_GLSL
