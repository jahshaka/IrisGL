// JAH_ESTIMATE( pixel.diffuse, screen_probes ) the pixel history's reader
// THE GATHER'S PIXEL HISTORY, AS ITS READER SEES IT (ENGINE-UPGRADE-U5 decision 21): the
// packed texel's geometry word and the same-surface read of the previous frame's history
// under a world point. One reader: the integrate (rq_probe_integrate.comp: the pixel's own
// running mean). (The filter read the AGE of the history under a probe until
// ENGINE-POLISH-PHOTON-2 deleted the age filter.)
//
// A CALLER includes this after jah_probe_params.glsl and jah_reproject.glsl and after its
// own binding of the previous frame's history as `historyPrev` (rg32ui, one layer per eye).

#ifndef JAH_PROBE_HISTORY_GLSL
#define JAH_PROBE_HISTORY_GLSL

#include "jah_oct_dir.glsl"

/// The history's count saturates here (4 bits); the blend reads it only up to
/// 1 / the floor (GatherTuning::historyFrames, 1..15; 10 shipped).
const uint kHistoryCountMax = 15u;

/// THE GEOMETRY WORD (PHOTON-2 stage 2d): the view distance in bits 0-20 (a float without its sign
/// and its ten low mantissa bits, rounded: 13 bits of mantissa, 0.006 % - under the depth test's
/// 0.5 % floor by two orders), the surface CLASS in bit 21 (1 = foliage: an alpha-tested - cut-out -
/// surface, the prepass's normals alpha, JahGBufClass_piece_ps.any; PHOTON-2 K5), the count in 22-25 and the
/// mean coverage (6 bits, rounded like the mean, with `u`) in 26-31. (It held an octahedral normal
/// in 12-21 for a 25-degree test, which Lumen's rule does not make: its 10 bits went to the
/// distance and the class.) Zero words are "no surface here", which the distance test rejects.
uint packGeom( float dist, bool foliage, uint count, float coverage, float u )
{
	const uint d = min( ( floatBitsToUint( max( dist, 0.0 ) ) + 512u ) >> 10u, 0x1FFFFFu );
	const uint cov = uint( min( floor( clamp( coverage, 0.0, 1.0 ) * 63.0 + u ), 63.0 ) );
	return d | ( foliage ? ( 1u << 21u ) : 0u ) | ( min( count, kHistoryCountMax ) << 22u ) | ( cov << 26u );
}
void unpackGeom( uint g, out float dist, out bool foliage, out uint count, out float coverage )
{
	dist = uintBitsToFloat( ( g & 0x1FFFFFu ) << 10u );
	foliage = ( g & ( 1u << 21u ) ) != 0u;
	count = ( g >> 22u ) & 15u;
	coverage = float( g >> 26u ) / 63.0;
}

/// THE ROUGH HISTORY's SURFACE WORD (ROUGH-LOBE-HISTORY-1 stage 3; RLH1-S4: the R32_UINT pair beside the rough history),
/// an exact integer: bits 0-7 the material's OWN roughness byte (the prepass's jahOwnRough, before the geometric specular
/// AA widens it - the widened alpha is per pixel and per view, so a normal map in motion changed it every frame: the
/// surface's identity), bits 8-23 THE NORMAL - the pixel's shading normal as a full-sphere octahedral code
/// (jah_oct_dir.glsl), 8 bits an axis - and bits 24-31 THE WIDENED BYTE, the alpha the history was blended at (the shadow /
/// roughness target's y at 8 bits): the normal and the roughness the lobe's history is TRANSPORTED from
/// (rq_probe_integrate.comp, roughLobeNow). ONE function makes the code; RoughLobeCarry.h roughFacingCode mirrors it
/// (source.rough_lobe_transport pins the two).
uint jahFacingCode( vec3 n )
{
	const uvec2 q = uvec2( clamp( jahOctEncode( n ) * 0.5 + 0.5, vec2( 0.0 ), vec2( 1.0 ) ) * 255.0 + 0.5 );
	return q.x | ( q.y << 8u );
}
vec3 jahFacingOf( uint code )
{
	return jahOctDecodeDir( vec2( float( code & 255u ), float( ( code >> 8u ) & 255u ) ) / 255.0 * 2.0 - 1.0 );
}
/// THE PICK's FACING TEST: within 20 degrees. The code's worst decode error (measured over the sphere by
/// engine.rough_lobe_transport (i), printed there: under a degree at 8 bits an axis) is far under the threshold: an exact
/// same normal always matches, a top against its side face (90 degrees) never does. THE NAMED LIMIT: two surfaces whose
/// normals differ by under about 20 degrees may be read as one - the pick may then carry the other side's history across
/// that crease (transported to this pixel's normal, rq_probe_integrate.comp). The test also decides a RESTART: where no
/// texel of the footprint passes it, the history starts again at the pixel (count 0).
const float kFacingCos = 0.9396926;
/// THIS PIXEL's OWN SURFACE: the same own roughness byte and the same facing (the code equal, or its decode within kFacingCos
/// of this pixel's normal) - RoughLobeCarry.h roughOwnSurface.
bool jahRoughOwnSurface( uint wordHist, uint wordNow, vec3 nNow )
{
	const uint codeHist = ( wordHist >> 8u ) & 0xFFFFu;
	return ( wordHist & 0xFFu ) == ( wordNow & 0xFFu ) &&
		   ( codeHist == ( ( wordNow >> 8u ) & 0xFFFFu ) || dot( jahFacingOf( codeHist ), nNow ) >= kFacingCos );
}

/// THE SAME-SURFACE TEST, LUMEN'S (PHOTON-2 stage 2d; LumenScreenProbeGatherTemporal.usf, the facts
/// file's item 4): the history's distance within `threshold` of this frame's, relative - 1 % of the
/// distance (3 % for FOLIAGE, whose cards and leaves shimmer at the 1 % test), jittered per pixel and
/// frame by lerp( 0.5, 1.5, noise ) and divided by lerp( 0.1, 1.0, NoV ) so a grazing surface, whose
/// reprojected depth moves most per pixel, may differ by up to ten times as much - and the SAME CLASS
/// (a foliage pixel never blends a non-foliage history, nor the reverse). NO NORMAL TEST (Lumen's
/// RejectBasedOnNormal is 0): the class and the depth decide; the 5 % / 25-degree rule it replaces
/// restarted a canopy's pixels on every leaf's facing. knobs2.x = 1 is the test door that takes the
/// CLASS out of the test (GatherTuning::classOff, PHOTON-2 K5's guard: every pixel the 1 % rule, no
/// class split; the class bit is still written, so a reader can tell the foliage pixels apart).
const float kGatherDepthThreshold = 0.01;
const float kGatherDepthThresholdFoliage = 0.03;
/// Set by the last jahGatherSameSurface that accepted: only the FOLIAGE class's looser bound let it through (its
/// depth delta between the 1 % and the 3 % bounds) - PHOTON-2 L8's count (rq_probe_integrate.comp).
bool gFoliageRuleOnly = false;
bool jahGatherSameSurface( float wasDist, bool wasFoliage, float dist, bool foliage, float NoV, float noise )
{
	const bool classTest = p.knobs2.x < 0.5;
	const float scale = mix( 0.5, 1.5, noise ) / mix( 0.1, 1.0, clamp( NoV, 0.0, 1.0 ) );
	const float t = ( classTest && foliage ? kGatherDepthThresholdFoliage : kGatherDepthThreshold ) * scale;
	const float delta = abs( wasDist - dist );
	const bool same = wasDist > 0.0 && ( !classTest || wasFoliage == foliage ) && delta < dist * t;
	gFoliageRuleOnly = same && classTest && foliage && !( delta < dist * kGatherDepthThreshold * scale );
	return same;
}

/// THE HISTORY UNDER A WORLD POINT: the previous frame's packed texel of eye `eye` where
/// `world` lay (through that eye's PREVIOUS camera, onto that eye's own layer - an eye's mean
/// is never read from the other eye's texels), accepted only on THE SAME SURFACE
/// (jahGatherSameSurface: the jittered relative depth over NoV and the class). knobs5.w = 1 is
/// the test door that turns the test off (GatherTuning::historyValidationOff; never shipped).
/// False = no usable history (a first frame, off the previous image, behind its camera, another
/// surface, an empty texel). `at`: the texel it read (one validation for both halves). `wasPx` and `wasZ`: where
/// the point lay in that eye's previous picture, in pixels, and its view distance there - the rough specular's
/// half picks its texel in the 2 x 2 footprint around wasPx (rq_probe_integrate.comp, ROUGH-LOBE-HISTORY-1 stage 3).
bool jahHistoryAt( vec3 world, bool foliage, float NoV, float noise, int eye, out uvec2 texel, out uint count,
				   out ivec2 at, out vec2 wasPx, out float wasZ )
{
	texel = uvec2( 0u );
	count = 0u;
	at = ivec2( 0 );
	wasPx = vec2( 0.0 );
	wasZ = 0.0;
	vec2 was;
	float z;
	const JahEye before = jahEyeBefore( eye );
	if( jahReproject( world, before.camPos, before.perspective, before.rayTL, before.rayRight,
					  before.rayDown, before.fwd, was, z ) != 0 )
		return false;
	const ivec2 size = ivec2( jahEyeWidth(), int( p.resolution.w ) );
	wasPx = was * vec2( size );
	wasZ = z;
	const ivec2 pc = clamp( ivec2( was * vec2( size ) ), ivec2( 0 ), size - 1 );
	const uvec2 t = imageLoad( historyPrev, ivec3( pc, eye ) ).xy;
	float wasDist;
	bool wasFoliage;
	uint wasCount;
	float wasCoverage;
	unpackGeom( t.y, wasDist, wasFoliage, wasCount, wasCoverage );
	const bool accept = p.knobs5.w > 0.5 || jahGatherSameSurface( wasDist, wasFoliage, z, foliage, NoV, noise );
	if( wasCount == 0u || !accept )
		return false;
	texel = t;
	count = wasCount;
	at = pc;
	return true;
}

#endif
