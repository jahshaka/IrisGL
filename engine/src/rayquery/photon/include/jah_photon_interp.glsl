// jah_photon_interp.glsl - THE NEW GATHER's INTERPOLATION WEIGHTS, one text for the integrate, the filter and the CPU row
// engine.probe_interp_law, which COMPILES this file (float as double): plain scalar GLSL a C++ compiler reads too.
//
// A pixel reads the four probes whose cells' centres surround it. The bilinear weight is taken at the CENTRES, not at the
// probes' own pixels: a probe's pixel visits its cell evenly over the frames, so its mean place is the centre and a field
// linear over a plane is reproduced in the mean. Two geometric weights cut it at an edge: the probe's distance off the
// pixel's plane, and the two surfaces' normals. The read is divided by the weights' sum.
#ifndef JAH_PHOTON_INTERP_GLSL
#define JAH_PHOTON_INTERP_GLSL

/// The placement's two tolerances (the old gather's, OgreScreenProbeGather.cpp kPlaneTolerance and kNormalTolerance): a
/// distance off the plane as a fraction of the view distance, the normals' cosine.
const float kPhotonPlaneTolerance = 0.01;
const float kPhotonNormalTolerance = 0.9;

/// The bilinear weight of corner ( i, j ) at the fraction ( fx, fy ) between the four centres.
float photonCellWeight( float fx, float fy, int i, int j )
{
	return ( i == 1 ? fx : 1.0 - fx ) * ( j == 1 ? fy : 1.0 - fy );
}
/// 1 on the pixel's plane, 0 at the tolerance.
float photonPlaneWeight( float offPlane, float viewDistance )
{
	return max( 1.0 - abs( offPlane ) / ( kPhotonPlaneTolerance * max( viewDistance, 1e-3 ) ), 0.0 );
}
/// 1 at equal normals, 0 at the tolerance.
float photonNormalWeight( float cosNormals )
{
	return min( max( ( cosNormals - kPhotonNormalTolerance ) / ( 1.0 - kPhotonNormalTolerance ), 0.0 ), 1.0 );
}

#endif
