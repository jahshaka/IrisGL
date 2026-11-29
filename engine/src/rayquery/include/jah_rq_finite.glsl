// IS THIS A NUMBER, AND THE ONE CEILING — the one copy of each (GATHER-1a; PHOTON-7 stage 6, D12).
//
// `x == x` IS NOT A NaN TEST IN THIS TREE (CLAUDE.md, lane HDR-1, measured on
// NVIDIA 595.84): the compiler folds a self-equality to true, so fork feab041c6 (was 0034)'s
// guard never fired and its "fix" worked by accident. The BITS are the test —
// an exponent of all ones is Inf or NaN, whatever the sign.
//
// Its own header, with its own guard, because two files that both need it are
// included together (the probe parameters and the hit-radiance functions) and a
// second definition of one function is a compile error, not a duplicate.
#ifndef JAH_RQ_FINITE_GLSL
#define JAH_RQ_FINITE_GLSL

bool finite1( float x ) { return ( floatBitsToUint( x ) & 0x7FFFFFFFu ) < 0x7F800000u; }
bool finite3( vec3 v ) { return finite1( v.x ) && finite1( v.y ) && finite1( v.z ); }

// THE RADIANCE CEILING the reflection's and the probes' jobs hold a radiance to before it enters a history, an atlas or
// a mean: a finite value brighter than this is held AT it (clamp, never min, so a channel below its negative comes back
// too). One number, here; the Hlms pieces carry this file whole (JahVoxelSample, JahLampRayLib and the reader parity
// shader, staged by engine/CMakeLists.txt), so no shader carries a literal of its own. A firefly bound of those readers.
const float kMaxRadiance = 1024.0;

// THE STORE's CEILING (GATHER-TRUTH-1 stage 2): the bound of a hit read whose value becomes a cache texel - the voxel
// read and its bounce part (jah_rq_hit.glsl), the hit's sum and the C2 lobe's (jah_rq_hit_radiance.glsl), the sides'
// mean (rq_voxel_sides.comp) and the card's (rq_card_gather.comp). The largest finite value the half-float store holds:
// a REPRESENTABILITY bound, not a firefly bound - the store's own write clamps there (jah_half_round.glsl's literal,
// read by the Hlms media that do not include this file), so a room brighter than the ceiling above keeps its light
// through its own bounce (gi.emitter_energy's law 2).
const float kMaxStoreRadiance = 65504.0;

// THE FLOAT ERROR OF A POINT (PHOTON-7 stage 6, AB E15: the ray origin's first term): a point reconstructed from a
// depth buffer, or a hit a ray query returned, lies within a few units in the last place of its largest coordinate (and
// of the distance it was carried along) of the surface it names - the depth's own quantum, the reconstruction's three
// multiply-adds, the traced triangle's transform. kRayFloatUlps of them: the bound a ray's start is lifted by so it never
// begins on the wrong side of the surface it leaves.
const float kRayFloatUlps = 4.0;
float jahRayFloatBound( vec3 p, float carried )
{
	return kRayFloatUlps * 1.1920929e-7 * ( max( max( abs( p.x ), abs( p.y ) ), abs( p.z ) ) + abs( carried ) );
}

#endif   // JAH_RQ_FINITE_GLSL
