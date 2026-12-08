// THE STOP's SHARE AT A PIXEL - ITS DISTINCT TEXELS (REFLECT-ESTIMATOR-1 stage 6 (a); jah_reflect_rest.glsl's stop): one
// text for the filter (rq_reflect_filter.comp) and the CPU rows (tests/support/glsl_as_cpp.h: engine.reflect_share_distinct).
//
// The displayed rest mean at a pixel is ( sum_i c_i M_t(i) ) / W over its taps i - the centre's (its bilinear taps, their
// weights normalised to one in all) and the disk's (their edge-stop weights), W = 1 + the disk's weights - each tap on a
// trace texel t(i). Several taps can name ONE texel: a clamped corner's four centre taps, disk taps inside one texel at
// half resolution, a disk tap on a centre texel. The mean's variance is the sum over the DISTINCT texels t of
// C_t^2 SE_t^2, C_t the sum of the coefficients of the taps on t - so Q, the squared-weight sum in the share W / sqrt( Q ),
// is taken over distinct texels:
//   Q = sum_t C_t^2 = sum_i c_i ( c_i + 2 sum_{j < i, t(j) = t(i)} c_j )
// (the per-tap sum it replaces, sum_i c_i^2, falls short wherever taps share a texel - a looser share: at a clamped
// corner the four 0.25 taps gave Q 0.25 against the texel's 1).
// THE PAIRS, NO ARRAY (CODING_RULES § 2): tap j is read again by its index. The centre's taps (indices 0 .. nCentre - 1)
// are matched against every tap; a disk tap only against the disk taps before it within `reach` of its radius - the disk
// is in order of radius, and two taps whose radii differ by more than `reach` (the most two pixels of one trace texel
// can be apart, their rounding included) never share a texel - so the scan ends there; a coefficient is read only on a
// match.
// THE INCLUDER defines JAH_SHARE_TEXEL( i ) (ivec2), JAH_SHARE_COEF( i ) (float: 0 = a tap with no variance or no
// weight, never counted) and JAH_SHARE_RADIUS( i ) (float: the disk tap's radius in pixels).
#ifndef JAH_REFLECT_SHARE_GLSL
#define JAH_REFLECT_SHARE_GLSL

float jahShareDistinctQ( int nCentre, int n, float reach )
{
	float q = 0.0;
	for( int i = 0; i < n; ++i )
	{
		const float ci = JAH_SHARE_COEF( i );
		if( !( ci > 0.0 ) )
			continue;
		const ivec2 ti = JAH_SHARE_TEXEL( i );
		float same = 0.0;
		if( i >= nCentre )
		{
			const float ri = JAH_SHARE_RADIUS( i );
			for( int j = i - 1; j >= nCentre && ri - JAH_SHARE_RADIUS( j ) <= reach; --j )
			{
				const ivec2 tj = JAH_SHARE_TEXEL( j );
				if( tj.x == ti.x && tj.y == ti.y )
					same += JAH_SHARE_COEF( j );
			}
		}
		for( int j = 0; j < i && j < nCentre; ++j )
		{
			const ivec2 tj = JAH_SHARE_TEXEL( j );
			if( tj.x == ti.x && tj.y == ti.y )
				same += JAH_SHARE_COEF( j );
		}
		q += ci * ( ci + 2.0 * same );
	}
	return q;
}

#endif
