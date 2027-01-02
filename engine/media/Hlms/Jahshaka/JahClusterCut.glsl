// Jahshaka — ATOM stage 2: THE CLUSTER CUT, GLSL half (lane ATOM-CLUSTER-1;
// SPECS/atom/B2_CLUSTER_DAG_DESIGN.md section 2).
//
// THE C++ HALF is jahshaka/engine/Types.h: clusterGroupAllowed,
// clusterGroupAffordable and clusterDrawn. There are two copies because a compute
// shader cannot include a C++ header; there is ONE RULE because
// engine.lod_rule_parity's fourth copy runs this piece on the device over the
// shipped meshes' DAGs and fails when the drawn set differs from the C++ one.
//
// THE RULE is clusterlod.h's render test with the MEASURED group error in the
// quality currency's units: a cluster is drawn when its own group is NOT
// affordable and (it is level 0, or its refined group IS affordable). A group is
// affordable when its measured error is STRICTLY below what the consumer affords
// at the group's own distance, which is the chain's level walk's comparison.
//
// THE PRODUCT'S CUT INCLUDES IT (ATOM-CLUSTER-CUT): the cull's cut job
// (JahCullCut_cs.glsl) evaluates every (surviving instance, cluster) through it. It
// spends the ONE currency — jahSampleFootprint / jahAllowedWorldError
// in JahLevelRule_piece_cs.any (piece JahLevelRuleCurrency) — so an includer
// inserts that piece first, and the instance's scale is the caller's
// jahWorldMaxAxisScale (the longest COLUMN, the same piece's JahLevelRuleScale).
//
// THE TABLES' LAYOUT IS A CONTRACT with the C++ that uploads them (a std430
// struct of vec4s, no padding surprises):
//   JahClusterGroup  sphere = xyz the simplified bounds' centre, w its radius (mesh space)
//                    error  = x the MEASURED error (mesh units; 3.4e38 = terminal),
//                             y the header's estimate, z the depth, w the clusters it PRODUCED (0 = the
//                             last group of its chain: terminal, or the empty top)
//   JahCluster       range  = x first index, y index count, z the group it is IN,
//                             w the group that PRODUCED it (0xFFFFFFFF = level 0)
//                    sphere = xyz centre, w radius (culling only)
// and the instance is three ROWS of its 3x4 transform, as the GPU scene table
// carries it.
@piece( JahClusterCut )
struct JahClusterGroup
{
	vec4 sphere;
	vec4 error;
};

struct JahCluster
{
	uvec4 range;
	vec4  sphere;
};

// The distance the rule judges a group at: the least view depth of its sphere (the
// centre transformed by the instance, the radius at the instance's scale) times the
// least cosine of any of its points off the view's axis, 0 when the sphere reaches the
// eye's plane (Mesh.h clusterGroupDistance derives it; spelled operation for operation
// as that one spells it). `axis` = xyz the view's forward axis (unit), w the picture's
// height over the pass's. ORTHOGRAPHIC: no distance term (the level walk's own ortho
// case, JahCullTest_cs.glsl) - one metre makes the footprint the window over the target.
float jahClusterGroupDistance( vec4 sphere, vec4 row0, vec4 row1, vec4 row2, float scale, vec3 eye,
							   vec4 axis, bool orthographic )
{
	if( orthographic )
		return 1.0;
	// PRECISE: no fused multiply-add the compiler chooses per call site — one group
	// judged at two places must give one answer (the cut job judges each group once
	// anyway; this keeps the inline fallback, the parity job and the cut probe to the
	// same rule).
	precise float cx = row0.x * sphere.x + row0.y * sphere.y + row0.z * sphere.z + row0.w;
	precise float cy = row1.x * sphere.x + row1.y * sphere.y + row1.z * sphere.z + row1.w;
	precise float cz = row2.x * sphere.x + row2.y * sphere.y + row2.z * sphere.z + row2.w;
	precise float dx = cx - eye.x;
	precise float dy = cy - eye.y;
	precise float dz = cz - eye.z;
	precise float r = sphere.w * scale;
	precise float z = axis.x * dx + axis.y * dy + axis.z * dz;
	precise float zMin = z - r;
	if( !( zMin > 0.0 ) )
		return 0.0;
	precise float lx = dx - axis.x * z;
	precise float ly = dy - axis.y * z;
	precise float lz = dz - axis.z * z;
	precise float rho2 = lx * lx + ly * ly + lz * lz;
	precise float zz = zMin * ( z + r );
	precise float den = z * sqrt( zz + rho2 ) + sqrt( rho2 ) * r;
	precise float d = zMin * zz / den;
	return d;
}

// What the consumer can afford AT ONE GROUP, in the mesh's units: one OUTPUT pixel's
// footprint at the group's distance (Mesh.h clusterGroupFootprint, clusterGroupAllowed).
float jahClusterGroupAllowed( vec4 sphere, vec4 row0, vec4 row1, vec4 row2, float scale, vec3 eye, vec4 axis,
							  float tolerance, float projScaleY, float viewportHeight, bool orthographic )
{
	precise float d = jahClusterGroupDistance( sphere, row0, row1, row2, scale, eye, axis, orthographic );
	return jahAllowedWorldError( tolerance, jahSampleFootprint( d, projScaleY, viewportHeight * axis.w ), scale );
}

// THE COMPARISON, once: allowed of zero affords nothing (the cut is level 0).
bool jahClusterGroupAffordable( float error, float allowed )
{
	return allowed > 0.0 && error < allowed;
}

// ONE GROUP'S VERDICT IN ONE VIEW (Types.h clusterGroupVerdict): THE EXACT RULE, error < allowed —
// the cut job, the parity job and the probe judge a group by this.
bool jahClusterGroupVerdict( JahClusterGroup gr, vec4 row0, vec4 row1, vec4 row2, float scale, vec3 eye, vec4 axis,
							 float tolerance, float projScaleY, float viewportHeight, bool orthographic )
{
	return jahClusterGroupAffordable( gr.error.x,
									  jahClusterGroupAllowed( gr.sphere, row0, row1, row2, scale, eye, axis, tolerance,
															  projScaleY, viewportHeight, orthographic ) );
}

// THE RENDER TEST over the two answers a cluster needs.
bool jahClusterDrawn( bool ownGroupAffordable, bool isLevel0, bool refinedAffordable )
{
	if( ownGroupAffordable )
		return false;
	return isLevel0 || refinedAffordable;
}

// THE ROOT CUT over the two groups a cluster reads (ATOM-7; Types.h clusterRootDrawn): the cut at an infinite
// tolerance, every finite group affordable. A cluster is drawn when its own group is the LAST of its chain - terminal,
// or finite and producing nothing (the empty top: the prune emptied it, error.w = 0) - and it is a leaf or was
// produced by a finite group. The coarse reserve draws it (JahCullCut_cs.glsl), so a chain whose top is empty still
// has its last clusters there.
const float JAH_CLUSTER_TERMINAL = 3.0e38;
bool jahClusterRootDrawn( vec4 ownError, bool isLevel0, float producerError )
{
	bool last = ownError.x >= JAH_CLUSTER_TERMINAL || ownError.w == 0.0;
	if( !last )
		return false;
	return isLevel0 || producerError < JAH_CLUSTER_TERMINAL;
}
@end
