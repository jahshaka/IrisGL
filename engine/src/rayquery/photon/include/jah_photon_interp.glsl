// jah_photon_interp.glsl - THE NEW GATHER's INTERPOLATION WEIGHTS, one text for the integrate, the filter and the CPU row
// engine.probe_interp_law, which COMPILES this file (float as double): plain scalar GLSL a C++ compiler reads too.
//
// A pixel reads the four probes whose cells' centres surround it. The bilinear weight is taken at the CENTRES, not at the
// probes' own pixels: a probe's pixel visits its cell evenly over the frames, so its mean place is the centre and a field
// linear over a plane is reproduced in the mean. Two geometric weights cut it at an edge: the probe's distance off the
// pixel's plane, and the two surfaces' normals. The read is divided by the weights' sum.
// AT AN EDGE a probe that is not on the pixel's surface is replaced by the straight line through the two probes inward of it
// on its row (else its column), read at its place: dropping it instead would read the nearest probes' mean, a pixel's light
// taken up to half a cell further inside, too bright where light falls toward a corner.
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
/// 1 where the grid has the cell, 0 past the picture's border: no probe stands there, so the line below answers for it.
float photonCellInside( int x, int y, int gridW, int gridH )
{
	return x >= 0 && y >= 0 && x < gridW && y < gridH ? 1.0 : 0.0;
}
/// The straight line through the probes one and two cells inward, read one cell further out: 2 near - far.
const float kPhotonEdgeNear = 2.0;
const float kPhotonEdgeFar = -1.0;

#endif
