// JAH_NOT_ESTIMATE( not an estimator of light: geometry )
// THE HIT's SHADING NORMAL, ITS ARITHMETIC (FLAT-MIRROR-1 stage 3: the facets). A ray's hit carried its triangle's
// GEOMETRIC normal into the hit's own specular (C2) and the near-mirror continuation, so a smooth mesh seen in a
// reflection showed its triangles - each a flat mirror of its own. The surface the mesh describes is the one its VERTEX
// NORMALS interpolate (the raster shades by them): this is that normal, from the three corners' object-space normals,
// the hit's barycentrics and the instance's linear part.
// Pure: no binding, no buffer (jah_rq_geom.glsl's jahHitShadingNormal reads the corners and calls it), so a CPU row
// compiles THIS text (engine.hit_shading_normal, tests/support/glsl_as_cpp.h). No Hlms directive mark in this file.
#ifndef JAH_SHADING_NORMAL_GLSL
#define JAH_SHADING_NORMAL_GLSL

/// THE VIEW's FLOOR: the shading normal is lifted until the hit's viewer sees its side by at least this cosine. An
/// interpolated normal can turn away from a viewer the triangle itself faces (a smooth mesh's silhouette: the true surface
/// is grazing there); the lift bends it toward V continuously (never a switch to the geometric normal), so the lobe there
/// is the grazing one the true surface has.
const float kShadingViewFloor = 0.01;

/// `n0`, `n1`, `n2` the corners' object-space vertex normals; `bary` the hit's barycentrics (corner 1's and corner 2's
/// weights: the ray query's); `c0`, `c1`, `c2` the object-to-world transform's three linear columns; `g` the hit's
/// GEOMETRIC normal turned to face the ray's origin (jahHitGeometricNormal); `V` toward that origin (unit). `n` = the
/// interpolated normal through the inverse transpose of the linear part (a non-uniform scale bends a normal as it bends
/// the surface), unit, turned to g's side (a back face's, or a mesh whose normals point in, is shaded from the side the
/// ray sees) and over the view's floor. False (n = g) where the interpolation vanishes or is not finite.
bool jahShadingNormal( vec3 n0, vec3 n1, vec3 n2, vec2 bary, vec3 c0, vec3 c1, vec3 c2, vec3 g, vec3 V, out vec3 n )
{
	n = g;
	const vec3 o = n0 * ( 1.0 - bary.x - bary.y ) + n1 * bary.x + n2 * bary.y;
	// the inverse transpose times the determinant - the cofactor columns; the determinant's sign is the facing's below
	const vec3 w = cross( c1, c2 ) * o.x + cross( c2, c0 ) * o.y + cross( c0, c1 ) * o.z;
	const float len = sqrt( dot( w, w ) );
	if( !( len > 1e-12 ) || !( len < 3.0e38 ) )
		return false;
	vec3 s = w / len;
	if( dot( s, g ) < 0.0 )
		s = -s;
	const float lift = kShadingViewFloor - dot( s, V );
	if( lift > 0.0 )
		s = normalize( s + V * lift );
	n = s;
	return true;
}

#endif   // JAH_SHADING_NORMAL_GLSL
