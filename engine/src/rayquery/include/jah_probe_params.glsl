// THE SCREEN-PROBE GATHER'S PARAMETERS — one uniform block, four jobs
// (GATHER-1a, 2026-09-21; the filter PHOTON-GATHER-1b).
//
// The placement job, the trace, the filter and the integrate all read the SAME buffer, so
// the block lives in one file and the C++ mirror (`GatherParams` in
// OgreScreenProbeGather.cpp) is written against one declaration. std140 over
// vec4s only, so the C++ layout is the GLSL layout by construction.
//
// A CALLER DEFINES `JAH_PROBE_PARAMS_BINDING` before including this.

#ifndef JAH_PROBE_PARAMS_GLSL
#define JAH_PROBE_PARAMS_GLSL

#include "jah_rq_finite.glsl"

const int kMaxCascades = 4;
/// One probe's threadgroup is 8x8; the octahedral map is at most that, so a
/// probe traces at most 64 rays, one per thread. The C++ constant
/// `kGatherOctResMax` and this must agree.
const int kOctResMax = 8;
#include "jah_atlas_sample.glsl"   // kAtlasNoSample

#define JAH_HIT_PARAMS p.hit
#include "jah_rq_hit_params.glsl"
layout( set = 0, binding = JAH_PROBE_PARAMS_BINDING ) uniform ProbeParams
{
	/// xyz = the camera in world space, w = 1 perspective / 0 orthographic.
	vec4 camPos;
	/// The world-space ray basis of the 0..1 image (rq_reflect.comp's).
	vec4 rayTL;
	vec4 rayRight;
	vec4 rayDown;
	vec4 fwd;
	/// x = A, y = B of Camera::getProjectionParamsAB() (reverse-Z safe),
	/// z = the far clip, w = the ray origin's point term: the rasteriser's sub-pixel snap in pixels
	/// (jah_ray_origin.glsl jahDepthPointError; 0 = the term off, rays.originPoint 0).
	vec4 projParams;
	/// xy = the PROBE GRID in probes, zw = the full-resolution target size.
	vec4 resolution;
	/// x = the probe stride in pixels, y = the ray's maximum length in world
	/// units, z = the frame index (the sample sequence's only input),
	/// w = how many cascades are bound.
	vec4 knobs;
	/// x = 1 takes the surface class out of the history test (GatherTuning::classOff, a test door;
	/// 0 shipped: jah_probe_history.glsl), y = THE DRAWN SURFACE'S BOUND in
	/// full-resolution sample footprints (Types.h rayOriginDrawnFootprints: the
	/// ray origin's law, jah_ray_origin.glsl), z = 1
	/// when a sky cubemap is bound,
	/// w = the octahedral map's resolution (rays per probe = w*w).
	vec4 knobs2;
	/// x = how many UNIFORM probes there are (the grid), y = how many ADAPTIVE
	/// probes a frame may add, z = how many probes a row of the atlas holds,
	/// w = THE FAR QUERY's end (the far plane, world units; ATOM-FARBLAS-1) --
	/// 0, or anything not beyond knobs.y, is the far query off.
	vec4 knobs3;
	/// THE ADAPTIVE TEST and the two arms. x = how far a cell's pixel may lie
	/// off its probe's plane before the cell wants a second probe, as a
	/// FRACTION OF THE PIXEL'S VIEW DISTANCE (an angular tolerance: a wall
	/// fifty metres away is allowed to be fifty times further off the plane
	/// than one at a metre, which is what makes one number work at every
	/// depth); y = the smallest normal agreement (a dot product) that still
	/// counts as the same surface; z = THE FAR QUERY'S tMin (the near length
	/// less the widest coarse-vs-fine gap, ATOM-FARBLAS-1 audit F2); w = 1 puts the probe at its
	/// cell's centre; 0 = the grid's one jitter offset a frame (every cell's probe at it).
	vec4 plane;
	/// The colour an escaping ray reads when no sky cubemap is bound.
	/// The VIEW space's three axes in world space.
	vec4 viewAxisX;
	vec4 viewAxisY;
	vec4 viewAxisZ;
	/// Per cascade: xyz = the voxel box's world origin, w padding (the voxels hold radiance).
	/// Per cascade: xyz = 1 / the box's world size, w = one cell in world units.
	/// PHOTON-GATHER-1b. x = the SH bands the integrate evaluates (9 = L0..L2,
	/// 4 = L0..L1: the measurement arm, GatherTuning::shBands), y = the weight
	/// floor under which a pixel is left to the fallback (w = 0), z = the filter in probe
	/// space's reach (1 = the 3 x 3 neighbourhood, 2 = plus the ring at two cells;
	/// 0 = off, the filtered map is the raw one: the A/B that prices the
	/// filter), w = 1 writes THE PHOTON VIEW's ScreenProbes overlay
	/// (the integrate's binding 8, PHOTON-VIEW-1).
	vec4 knobs4;
	/// THE PREVIOUS FRAME'S CAMERA (PHOTON-GATHER-1c), in the same five numbers
	/// as this frame's (camPos .. fwd above) — what the integrate's pixel
	/// history inverts (jah_reproject.glsl). On a view's first frame the C++
	/// side writes this frame's own basis here, and nothing reads it
	/// (knobs5.x = 0).
	vec4 prevCamPos;
	vec4 prevRayTL;
	vec4 prevRayRight;
	vec4 prevRayDown;
	vec4 prevFwd;
	/// THE PIXEL HISTORY (PHOTON-GATHER-1c). x = THE VIEW'S AGE: how many
	/// consecutive frames this view's history has been written (0 = none yet —
	/// a first frame, a resize, a scene bind, a tuning change, the history
	/// switched back on — and then the previous images hold nothing and are
	/// never read); y = the history's blend FLOOR (the smallest weight a new
	/// frame takes: 1 / the frames it remembers); z = 1 runs the history (0 =
	/// the arm "gather.temporal", the measurement lever); w = 1 accepts every
	/// reprojected texel (the distance and normal tests off — the test door
	/// GatherTuning::historyValidationOff; 0 shipped).
	vec4 knobs5;
	/// THE SURFACE CACHE THE HITS READ FIRST (PHOTON-GATHER-1d, GA-1e — the
	/// reflection's `p.cards`, word for word): x = the instance-table entries
	/// bound (0 = the scene holds no cache: every hit reads the voxels), y = the
	/// card records bound, z: unused (the card read's footprint gate is deleted,
	/// PHOTON-7 stage 6), w = the per-slot geometry-row entries
	/// bound (the hit's geometric normal; 0 = none — the reversed ray faces).
	/// Read by the trace alone.
	/// THE REST MEAN (PHOTON-GATHER-1d, rq_probe_integrate.comp): x = the rest
	/// frame k (0 = the camera, the lighting or the scene moved this frame — not
	/// at rest; k >= 1 = the k-th consecutive frame at rest), y = K, the rest
	/// frames after which the answer IS the rest mean and the host holds;
	/// z = the view's ADVANCING frame counter (PHOTON-GA-VR: the packed history's
	/// rounding, which a frozen sample index must not freeze), w = 1: every ray
	/// leaves through its texel's CENTRE (GatherTuning::rayJitterOff, a test door).
	vec4 knobs6;
	/// THE HIT RECORD (PHOTON-HIT-SHADE-1; the trace's, jah_rq_hit_record.glsl):
	/// hitList: x = the list's capacity, y = its grid width, z = the GPU scene
	/// instance entries bound, w = 1 when the list is bound. hitSun: xyz = towards
	/// the sun, w = 1 when the pass has one. hitSun2: x = the sun ray's TLAS mask,
	/// y unused (a near hit is ON level 0: its sun leg's surface term is 0, the one origin law), z = its length,
	/// w = a FAR copy's hit's surface term (farOverlap: the drift law's coarse-vs-fine gap).
	/// THE SECOND EYE (PHOTON-GA-VR, LAYERED-STEREO-1). x = 1 when the target
	/// carries TWO EYES, one per LAYER of every full-resolution image here (the
	/// dispatch's z, or a probe cell's eye); then the camera's five vectors above
	/// are the LEFT eye's and the ten below the right eye's (now and the previous
	/// frame's), each over its own layer as a 0..1 image (an eye's image is the
	/// whole layer, resolution.zw). y = THE PROBE COLUMNS PER EYE: the probe LIST
	/// is two grids side by side, the right eye's cells numbered after the left
	/// eye's, so a probe's cell names its eye. With x = 0 the block is unread, y
	/// is the whole grid, and every helper below reduces to the one-camera
	/// arithmetic exactly. z = THE HISTORY-AGE VIEW (GatherTuning::ageView, an
	/// instrument: N > 0 paints the pixels whose history held fewer than N
	/// frames; 0 off). w = 1: THE GI FREEZE (M1's measuring arm "gi.freeze": a pixel with a history keeps it).
	vec4 stereo;
	vec4 camPos2;
	vec4 rayTL2;
	vec4 rayRight2;
	vec4 rayDown2;
	vec4 fwd2;
	vec4 prevCamPos2;
	vec4 prevRayTL2;
	vec4 prevRayRight2;
	vec4 prevRayDown2;
	vec4 prevFwd2;
	/// THE ALPHA TABLE (REFLECT-MOVERS-2, jah_rq_alpha.glsl): xy = its device
	/// address, float bits (0 = none: the rays stay opaque); z = 1 decodes EVERY
	/// hit (the arm "gather.decodeHits", SPECKLE-FIX-1); w = 1 runs the hit's
	/// mover gate (MOVER-OCCLUSION-1).
	vec4 alpha;
	/// THE YOUNG HISTORY'S REACH (GATHER-NOISE-1, rq_probe_integrate.comp; the
	/// host converts the shipped 24 px to cells of the stride): x =
	/// the history length in frames below which a pixel reads a WIDER probe
	/// neighbourhood (0 = never), y = that reach in probe cells at a history of
	/// 0 (it narrows linearly to the bilinear 1 at x frames). Never at rest.
	/// z = THE CROSS-PROBE STRATA N (rq_probe_gather.comp; 1 = off).
	vec4 young;
	/// THE GATHER-HITS INSTRUMENT (FAR-SUN-1, rq_probe_gather.comp): x = 1 writes every
	/// uniform probe's per-ray record (the arm "gather.hitsReadback"; binding 31), y = 1
	/// paints the GatherHits photon view (binding 32), z = the probe stride in pixels.
	vec4 hits;
	/// THE HIT'S OWN SURFACE (FAR-SUN-2, jah_rq_hit_direct.glsl): xy = the hit table's device
	/// address (float bits; 0 = none), z = 1 the texture pool is bound, w = 1 the cloud layer
	/// shades the sun; then the cloud shadow's map and sun (jah_cloud_shadow.glsl).
	/// THE IRRADIANCE FIELD, THE FALLBACK OF THE PIXELS NO PROBE ANSWERS (PHOTON-7 stage 7, 7-2;
	/// rq_probe_integrate.comp, jah_field_read.glsl): its render block as PhotonIrradianceField::
	/// fillConstBufferData writes it for an IDENTITY view - three rows WORLD to grid, then ( Nx, Nx * Ny, -, - ), the
	/// depth atlas ( the bordered tile, the width, 1 / width, 1 / height ) and the irradiance atlas the same - and
	/// fieldWin: x the window's first slot packed x + 128 y + 16384 z, y / z the probe counts on Y and Z, w = 1 the
	/// field is bound and composed (0: none bound).
	vec4 fieldRow0;
	vec4 fieldRow1;
	vec4 fieldRow2;
	vec4 fieldProbes;
	vec4 fieldDepthAtlas;
	vec4 fieldIrradAtlas;
	vec4 fieldWin;
	/// ...and the FIELD'S OWN FALLBACK where its confidence fades: the environment's diffuse - the scene's ambient SH
	/// (world axes, jah_environment.glsl's C0 .. C8 in xyz, the pass buffer's signs applied by the host).
	vec4 envSh[9];
	/// THE ROUGH SPECULAR (PHOTON-7 stage 7, 7-3; rq_probe_integrate.comp's second output, the split sum on the probes),
	/// in perceptual roughness: x = THE GATE's top - the view's traced reflection's cutoff less its feather, where the
	/// probes' lobe is the environment term whole (< 0: no traced reflection, the lobe everywhere) - and y the gate's
	/// ramp below it; z / w = where the lobe starts handing over to the diffuse E/pi and where the diffuse owns it.
	vec4 rough;
	/// THE PREFILTERED MAPS' LEVELS (rq_probe_filter.comp writes them, the integrate reads them): x = the first level's
	/// perceptual roughness, y = the step between levels, z = how many levels, w = THE QUADRATURE DOOR (a test door,
	/// gather.roughQuadrature): >= 1 the filtered map itself is stored in the layer after the levels, 2 the integrate
	/// reads the lobe by brute force over it (the split sum's own error, gi.rough_lobe_quadrature); 0 shipped.
	vec4 roughLevels;
	/// THE FAST UPDATE (PHOTON-7 stage 8B, B5; Lumen's FastUpdateMode, LumenScreenProbeGatherTemporal.usf:486-497): x the
	/// share of a probe's rays MOVING that saturates it (FractionOfLightingMovingForFastUpdateMode, 0.1), y its most
	/// (MaxFastUpdateModeAmount, 0.9), z 1 = a skinned item was posed this frame, w 1 = on (the masks and the instance table bound)
	vec4 fast;
	/// ...the brick masks a hit's change is read from (rq_probe_gather.comp): per cascade, in the hit set's order, xyz the
	/// grid's corner and w a brick in metres; then xyz its bricks and w 1 = this frame's light work wrote it
	vec4 fastBrickOrigin[4];
	vec4 fastBrickDims[4];
	// THE HIT SET'S UNIFORMS (PHOTON-7 stage 10, 10-2: the one text, jah_rq_hit_params.glsl)
	JahHitParams hit;
} p;

/// ONE EYE'S IMAGE — rq_reflect.comp's `EyeImage`: where the eye is and the
/// world-space ray (or image-plane offset) of its own 0..1 image.
struct JahEye
{
	vec3  camPos;
	float perspective;		// 1 = a ray per pixel, 0 = an offset (orthographic)
	vec3  rayTL;
	vec3  rayRight;
	vec3  rayDown;
	vec3  fwd;
};

JahEye jahEyeNow( int eye )
{
	JahEye e;
	if( eye == 1 )
	{
		e.camPos = p.camPos2.xyz; e.perspective = p.camPos2.w;
		e.rayTL = p.rayTL2.xyz; e.rayRight = p.rayRight2.xyz;
		e.rayDown = p.rayDown2.xyz; e.fwd = p.fwd2.xyz;
	}
	else
	{
		e.camPos = p.camPos.xyz; e.perspective = p.camPos.w;
		e.rayTL = p.rayTL.xyz; e.rayRight = p.rayRight.xyz;
		e.rayDown = p.rayDown.xyz; e.fwd = p.fwd.xyz;
	}
	return e;
}

/// ...and the same eye in the PREVIOUS frame (the pixel history's reprojection).
JahEye jahEyeBefore( int eye )
{
	JahEye e;
	if( eye == 1 )
	{
		e.camPos = p.prevCamPos2.xyz; e.perspective = p.prevCamPos2.w;
		e.rayTL = p.prevRayTL2.xyz; e.rayRight = p.prevRayRight2.xyz;
		e.rayDown = p.prevRayDown2.xyz; e.fwd = p.prevFwd2.xyz;
	}
	else
	{
		e.camPos = p.prevCamPos.xyz; e.perspective = p.prevCamPos.w;
		e.rayTL = p.prevRayTL.xyz; e.rayRight = p.prevRayRight.xyz;
		e.rayDown = p.prevRayDown.xyz; e.fwd = p.prevFwd.xyz;
	}
	return e;
}

bool jahStereo() { return p.stereo.x > 0.5; }
/// One eye's width in pixels: its layer's (LAYERED-STEREO-1).
int jahEyeWidth() { return int( p.resolution.z ); }
/// One eye's probe columns (the whole grid's with one eye).
int jahEyeGridW() { return jahStereo() ? int( p.stereo.y ) : int( p.resolution.x ); }
/// WHICH EYE OWNS A PROBE CELL column (a pixel's eye is its layer).
int jahEyeOfCell( int cx ) { return ( jahStereo() && cx >= jahEyeGridW() ) ? 1 : 0; }
/// A cell's coordinate in ITS EYE'S OWN grid — what every stochastic input is
/// keyed on, so the two eyes draw the same sample pattern cell for cell (the
/// eyes agree where they see the same thing — no binocular shimmer from
/// uncorrelated noise — and two eyes at one pose give byte-identical halves,
/// vr.gather_stereo's exact control). With one eye it is the cell.
ivec2 jahLocalCell( ivec2 cell ) { return cell - ivec2( jahEyeOfCell( cell.x ) * jahEyeGridW(), 0 ); }

/// ONE PROBE'S RECORD — where it sits, what it faces, what it integrated.
/// std430: ten vec4s, 160 bytes, and the C++ mirror is `kRecordBytes`
/// (OgreScreenProbeGather.cpp).
struct JahProbeRecord
{
	/// xyz = the probe's world position (already lifted off the surface by
	/// nothing — the bias is applied per ray), w = 1 when it sits on a surface.
	vec4 posW;
	/// xyz = its world normal, w = the index of this cell's ADAPTIVE probe plus
	/// one (0 = the cell has none); on an ADAPTIVE probe, its own cell's index
	/// plus one.
	vec4 normalW;
	/// rgb = the irradiance at the probe's OWN normal as E/pi (the SH below,
	/// evaluated there — a reading for status and suites), w = 1 when the probe
	/// answered at all.
	vec4 irradiance;
	/// THE SH9 RECORD (PHOTON-GATHER-1b item 3): the filtered radiance map
	/// projected onto the nine real spherical harmonics L0..L2 over WORLD axes,
	/// already CONVOLVED with the clamped cosine and divided by pi, its DC
	/// coefficient ANCHORED so that the SH at the probe's own normal is the exact
	/// quadrature there (rq_probe_filter.comp says why) — so the record's SH
	/// evaluated at the normal n (rq_probe_integrate.comp's shEvalAt) IS E(n)/pi,
	/// the unit `envColourD` takes. Coefficient k, channel c lives at flat float 3k + c of the
	/// seven vec4s (27 floats; the 28th is unused).
	vec4 sh[7];
	/// xyz = THE DRAWN SURFACE'S GEOMETRIC NORMAL at the probe (jah_geometric_normal.glsl at its placement; the shading
	/// normal where the depth has no plane through the pixel): the direction its rays' origin is lifted along
	/// (jah_ray_origin.glsl, READ_B F3) - the hemisphere stays the shaded one, normalW. w = the point's own error
	/// beyond its float bound (jahDepthPointError at the placement: the depth's quantum and the sub-pixel snap).
	vec4 geomW;
};

/// THE NINE REAL SPHERICAL HARMONICS L0..L2 at a unit direction, in the
/// standard order (Y00; Y1-1, Y10, Y11; Y2-2, Y2-1, Y20, Y21, Y22).
void jahShBasis9( vec3 d, out float y[9] )
{
	y[0] = 0.282095;
	y[1] = 0.488603 * d.y;
	y[2] = 0.488603 * d.z;
	y[3] = 0.488603 * d.x;
	y[4] = 1.092548 * d.x * d.y;
	y[5] = 1.092548 * d.y * d.z;
	y[6] = 0.315392 * ( 3.0 * d.z * d.z - 1.0 );
	y[7] = 1.092548 * d.x * d.z;
	y[8] = 0.546274 * ( d.x * d.x - d.y * d.y );
}

/// The clamped-cosine convolution per band, divided by pi (Ramamoorthi and
/// Hanrahan's A_l / pi: 1, 2/3, 1/4). A coefficient multiplied by this turns a
/// RADIANCE projection into an E/pi one.
float jahShCosineOverPi( int k )
{
	return k == 0 ? 1.0 : ( k < 4 ? 2.0 / 3.0 : 0.25 );
}

/// E(n)/pi from a record's SH at the unit normal n over the nine coefficients, WITHOUT the clamp — the anchor needs the
/// raw value the DC coefficient corrects. Coefficient k is read at the record's flat floats 3k..3k+2 by literal swizzles
/// (DYN-INDEX-1: no local array indexed by a non-constant), summed in k's order. The sum is `precise` (no contraction):
/// a sum written out of a loop is the loop's sum only unfused (the trap: a rewrite exact in the source can round
/// differently on the card).
vec3 jahProbeShEval9Raw( JahProbeRecord r, vec3 n )
{
	float y[9];
	jahShBasis9( n, y );
	precise vec3 e = vec3( 0.0 );
	e += vec3( r.sh[0].x, r.sh[0].y, r.sh[0].z ) * y[0];
	e += vec3( r.sh[0].w, r.sh[1].x, r.sh[1].y ) * y[1];
	e += vec3( r.sh[1].z, r.sh[1].w, r.sh[2].x ) * y[2];
	e += vec3( r.sh[2].y, r.sh[2].z, r.sh[2].w ) * y[3];
	e += vec3( r.sh[3].x, r.sh[3].y, r.sh[3].z ) * y[4];
	e += vec3( r.sh[3].w, r.sh[4].x, r.sh[4].y ) * y[5];
	e += vec3( r.sh[4].z, r.sh[4].w, r.sh[5].x ) * y[6];
	e += vec3( r.sh[5].y, r.sh[5].z, r.sh[5].w ) * y[7];
	e += vec3( r.sh[6].x, r.sh[6].y, r.sh[6].z ) * y[8];
	return e;
}

/// THE PLANE TEST, as a WEIGHT (PHOTON-GATHER-1b): how well a surface at
/// `x` with normal `nx`, at view distance `dist`, belongs to the plane of a
/// probe at `probePos` with normal `probeN`. The same two tolerances the
/// placement job's adaptive test uses — the distance off the plane as a
/// fraction of the view distance (an angular tolerance), and the normals' dot —
/// each turned from a cut into a linear ramp, so a pixel on the probe's own
/// plane weighs 1 and one at either tolerance weighs 0.
float jahPlaneWeight( vec3 probePos, vec3 probeN, vec3 x, vec3 nx, float dist )
{
	const float planeTol = max( p.plane.x, 1e-4 ) * max( dist, 1e-3 );
	const float normalTol = p.plane.y;
	const float offPlane = abs( dot( probeN, x - probePos ) );
	const float wp = clamp( 1.0 - offPlane / planeTol, 0.0, 1.0 );
	const float wn = clamp( ( dot( probeN, nx ) - normalTol ) / max( 1.0 - normalTol, 1e-3 ), 0.0,
							1.0 );
	return wp * wn;
}

/// THE OCTAHEDRAL MAP, hemisphere form: the unit square onto the upper half of
/// the sphere in the probe's tangent frame. Returns the UNNORMALISED
/// octahedron point, whose length is what the solid-angle weight needs (see
/// jahOctSolidAngle).
///
/// The mapping is a 45-degree rotation of the square onto the diamond
/// |x| + |y| <= 1 and the octahedron face z = 1 - |x| - |y| over it.
vec3 jahOctPoint( vec2 uv )
{
	const vec2 f = uv * 2.0 - 1.0;
	const vec2 d = vec2( ( f.x + f.y ) * 0.5, ( f.x - f.y ) * 0.5 );
	return vec3( d.x, d.y, 1.0 - abs( d.x ) - abs( d.y ) );
}

/// ...and its INVERSE: the unit square coordinate of a direction in the
/// probe's tangent frame (z >= 0 — the caller rejects the lower hemisphere).
/// The octahedron point is the direction divided by its L1 norm; the 45-degree
/// rotation is its own inverse up to the factor the forward map halved.
vec2 jahOctUv( vec3 dLocal )
{
	const vec3 o = dLocal / max( abs( dLocal.x ) + abs( dLocal.y ) + dLocal.z, 1e-6 );
	const vec2 f = vec2( o.x + o.y, o.x - o.y );
	return clamp( f * 0.5 + 0.5, vec2( 0.0 ), vec2( 1.0 ) );
}

/// THE SOLID ANGLE one texel of that map subtends, EXACTLY, and the whole
/// reason the gather's magnitude can be argued rather than tuned.
///
/// The octahedron's face lies on the plane |x| + |y| + z = 1, whose unit normal
/// makes a constant angle with every point of it, so the projected area element
/// has a closed form: dOmega = dA_xy / r^3, where dA_xy is the area element in
/// the (x,y) plane and r the length of the octahedron point. The square-to-
/// diamond map has |det| = 1/2 and the square spans [-1,1]^2, so
/// dA_xy = 2 du dv — and one texel of an NxN map is du dv = 1/N^2. Hence
///
///     dOmega( texel ) = 2 / ( r^3 * N^2 )
///
/// Summed over a jittered NxN set this integrates to 2*pi and, weighted by the
/// cosine, to pi — verified numerically to four figures at N = 512 and to
/// within the stratified estimator's own variance at N = 8 (the gather's grid).
float jahOctSolidAngle( vec3 octPoint, float octRes )
{
	const float r = max( length( octPoint ), 1e-6 );
	return 2.0 / ( r * r * r * octRes * octRes );
}

/// The PCG integer hash every stochastic input of the gather is a pure function
/// of. No clock, no subgroup identity, no atomic whose order is the scheduler's
/// — the idiom rq_reflect.comp already uses, and the reason a still frame is
/// byte-deterministic.
uint jahPcg( uint v )
{
	uint state = v * 747796405u + 2891336453u;
	uint word = ( ( state >> ( ( state >> 28u ) + 4u ) ) ^ state ) * 277803737u;
	return ( word >> 22u ) ^ word;
}
/// Two numbers on [0,1) from (cell, index, frame). The three enter one hash
/// with distinct odd multipliers.
vec2 jahSample2( ivec2 cell, uint index, uint frame )
{
	const uint h = jahPcg( uint( cell.x ) * 1973u + uint( cell.y ) * 9277u + index * 20749u +
						   frame * 26699u );
	return vec2( float( h & 0xFFFFu ) / 65536.0, float( h >> 16u ) / 65536.0 );
}

/// The view distance a depth texel stands for (reverse-Z safe, both
/// projections) and the world point a 0..1 image coordinate at that distance
/// names. rq_reflect.comp's reconstruction, in the same two lines.
float jahViewDistance( float rawDepth )
{
	if( p.camPos.w < 0.5 )
		return abs( ( rawDepth - p.projParams.x ) / p.projParams.y );
	return p.projParams.y / ( rawDepth - p.projParams.x );
}

/// The view distance of a WORLD point (the same linear depth jahViewDistance
/// decodes) from the eye that sees it, for a probe whose record carries only its
/// position.
float jahViewDistanceOf( JahEye e, vec3 world )
{
	return max( dot( world - e.camPos, e.fwd ), 1e-3 );
}

/// The world point at view distance `dist` on the EYE'S OWN 0..1 image
/// coordinate `uv` (under stereo each half reconstructs through the eye that
/// rendered it — rq_reflect.comp's worldAt).
vec3 jahWorldAt( JahEye e, vec2 uv, float dist )
{
	const vec3 plane = e.rayTL + e.rayRight * uv.x + e.rayDown * uv.y;
	if( e.perspective < 0.5 )
		return e.camPos + plane + e.fwd * dist;
	return e.camPos + plane * dist;
}

/// THE PROBE'S TANGENT FRAME around its normal (Duff et al., branchless) — the
/// same one rq_reflect.comp builds, and the frame the octahedral map is
/// expressed in. Both jobs must build it IDENTICALLY or the trace and the
/// integrate would disagree about which direction a texel holds.
void jahTangentFrame( vec3 n, out vec3 t, out vec3 b )
{
	const float sg = n.z >= 0.0 ? 1.0 : -1.0;
	const float a0 = -1.0 / ( sg + n.z );
	const float b0 = n.x * n.y * a0;
	t = vec3( 1.0 + sg * n.x * n.x * a0, sg * b0, -sg * n.x );
	b = vec3( b0, sg + n.y * n.y * a0, -n.y );
}

#endif   // JAH_PROBE_PARAMS_GLSL
