// JAH_NOT_ESTIMATE( the reference's own random numbers, never reached by a product path: not counted among the product's answers )
// THE REFERENCE's RANDOM NUMBERS (PHOTON-REBUILD S0 a4 (1); its readers: rq_reference.comp, and the CPU row
// engine.reference_stream_keys, which compiles THIS SAME TEXT as C++ - so it is written in the subset of GLSL that is also
// C++: scalar 32-bit words, no vector constructor, no swizzle).
//
// EVERY RANDOM NUMBER A PATH DRAWS IS A HASH OF ITS WHOLE KEY: (pixel, path index, dimension, seed), four 32-bit words -
// the pixel camera-major (camera, row, column), the path index batch x samples + sample (the host refuses a take whose
// batches x samples passes 2^32, so it never wraps), the dimension the path's own counter, the question's seed.
// THE HASH IS pcg4d (Jarzynski and Olano 2020, "Hash Functions for GPU Rendering", JCGT 9(3), the four-word member of
// their pcg3d family; written here from the paper's description): an LCG step on each word, then x += y w, y += z x,
// z += x y, w += y z; a xorshift of each word by 16; the same four multiply-adds again. EVERY STEP IS INVERTIBLE (an LCG
// with an odd multiplier mod 2^32; a word plus a product of the OTHER words, which that step leaves alone; a right
// xorshift), so the hash is a BIJECTION OF THE 128-BIT KEY: two different keys never give the same four words. The
// number is the FIRST WORD alone (the kernel keeps its top 24 bits: a float in [0, 1)), so what holds BY CONSTRUCTION is
// that every number a take draws has a KEY of its own, whatever the take's size; that two keys' first words differ is
// the hash's QUALITY (a 2^-32 chance a word), which engine.reference_stream_keys measures: no two paths of a 1080p
// stereo take share a 64-bit stream fingerprint.
// WHAT IT REPLACES (a3's state, a finding of its final read): pcg( pcg( pcg( pixel ) ^ path ) ^ seed' ) - a 32-bit digest
// with the path index XOR-ed in AFTER a bijection of the pixel, so pixels A and B whose pcg( pixel ) differ by c below the
// path range use the same set of streams (B's path j = A's j ^ c): 1,025,063 pixel pairs at 1080p, and a 5.2e9-path take
// outran its 2^32 states.
#ifndef JAH_REF_RANDOM_GLSL
#define JAH_REF_RANDOM_GLSL

uint jahRefHash( uint pixel, uint path, uint dim, uint seed )
{
	uint x = pixel * 1664525u + 1013904223u;
	uint y = path * 1664525u + 1013904223u;
	uint z = dim * 1664525u + 1013904223u;
	uint w = seed * 1664525u + 1013904223u;
	x += y * w;
	y += z * x;
	z += x * y;
	w += y * z;
	x ^= x >> 16u;
	y ^= y >> 16u;
	z ^= z >> 16u;
	w ^= w >> 16u;
	return x + y * w;   // the second round's first word (its other three words are not read)
}

#endif   // JAH_REF_RANDOM_GLSL
