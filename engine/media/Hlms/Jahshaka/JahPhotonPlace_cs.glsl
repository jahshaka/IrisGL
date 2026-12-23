// Jahshaka - THE NEW GATHER's PROBES, PLACED PER EYE (photon/gather/PhotonGather.cpp): one a cell of `stride` pixels, on the
// surface one pixel of the cell shows this frame (a walk that visits the cell evenly), each eye through its own camera and
// its own layer. One thread a probe, an eye a slice. No Hlms directive mark appears in any comment here.
@insertpiece( SetCrossPlatformSettings )
#define JAH_PHOTON_JOB 1
@insertpiece( JahPhotonGather )

layout( std430, ogre_U1 ) writeonly restrict buffer Probes { PhotonProbe probes[]; };
@insertpiece( JahPhotonScreen )
layout( local_size_x = @value( threads_per_group_x ),
		local_size_y = @value( threads_per_group_y ),
		local_size_z = @value( threads_per_group_z ) ) in;

void main()
{
	const ivec2 cell = ivec2( gl_GlobalInvocationID.xy );
	const int eye = int( gl_GlobalInvocationID.z );
	if( cell.x >= int( pv.grid.x ) || cell.y >= int( pv.grid.y ) )
		return;
	const uint index = photonProbeIndex( cell, eye );
	PhotonProbe o;
	o.posW = o.normalW = o.geomW = vec4( 0.0 );
	const ivec2 res = ivec2( pv.size.xy );
	const vec2 u = photonSample( index, uint( pv.grid.z ) );
	const ivec2 q = min( cell * int( pv.size.w ) + ivec2( u * pv.size.w ), res - 1 );
	gnEye = eye;
	const PhotonEye e = photonEye( eye );
	const float raw = JAH_GN_RAW( q );
	const vec3 N = photonWorldNormal( jahPhotonNormals( q, eye ) );
	if( raw > 0.0 && raw < 1.0 && dot( N, N ) > 0.5 )
	{
		const float dist = photonViewDistance( e, raw );
		const vec3 P = JAH_GN_WORLD( q, raw );
		const bool perspective = e.pos.w > 0.5;
		const vec3 V = perspective ? normalize( e.pos.xyz - P ) : -e.fwd.xyz;
		const vec3 G = jahGeometricNormal( q, res, raw, P, N, V );
		const float pixel = length( e.rayDown.xyz ) / pv.size.y * ( perspective ? dist : 1.0 );
		const float err = jahDepthPointError( raw, dist, pv.proj.y, perspective,
											  perspective ? ( P - e.pos.xyz ) / dist : e.fwd.xyz, e.fwd.xyz, G, pixel, pv.proj.z );
		const bool ok = finite3( P ) && finite3( G ) && finite1( err );
		o.posW = vec4( P, ok ? 1.0 : 0.0 );
		o.normalW = vec4( N, 0.0 );
		o.geomW = vec4( G, err );
	}
	probes[index] = o;
}
