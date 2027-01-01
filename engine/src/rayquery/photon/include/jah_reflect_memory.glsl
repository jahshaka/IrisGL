// jah_reflect_memory.glsl - HOW LONG THE REFLECTION REMEMBERS, and what it keeps beside its light. One text for the trace, the filter and the
// CPU row engine.reflect_composed_memory, which COMPILES this file: plain scalar GLSL.
// A pixel's answer is a mean of N = 1 + 11 ( 1 - p ) frames, p the part of it that was worked out and not drawn: 1 for a mirror whose hit
// drew nothing (no noise, so no memory and no lag), 0 for a lobe's draw. p IS A FUNCTION OF THE SURFACES, never of the sample: a memory
// that read its own sample would weigh the two kinds of sample differently, a bias.
// No Hlms directive mark appears in any comment here.
#ifndef JAH_REFLECT_MEMORY_GLSL
#define JAH_REFLECT_MEMORY_GLSL

const float kReflectFrames = 12.0;

/// The part of a hit's answer that was worked out: of its reflectance, `ray` is followed by a drawn ray and `rest` is not; of the light the
/// lamps send it, `drawn` of `lamps` was asked by a draw.
float jahReflectHitExact( float ray, float rest, float drawn, float lamps )
{
	const float byRay = ray / max( ray + rest, 1e-6 );
	return ( 1.0 - byRay ) * ( 1.0 - drawn / max( lamps, 1e-9 ) );
}
/// N, at the pixel's own p (1 where its draw is the lobe's centre, else 0) and its hit's.
float jahReflectMemory( float pixelExact, float hitExact )
{
	return 1.0 + ( kReflectFrames - 1.0 ) * ( 1.0 - clamp( pixelExact, 0.0, 1.0 ) * clamp( hitExact, 0.0, 1.0 ) );
}

/// A PIXEL's STATE in a word: the frames its mean holds and its N (quarters, to 15.75), the filter's reach in pixels (eighths, to 7.875; `u`
/// rounds it by chance, so its mean never sticks), its samples' standard deviation over its mean (1/2048ths, to 8).
uint jahReflectPack( float n, float N, float reach, float spread, float u )
{
	return uint( min( n * 4.0 + 0.5, 63.0 ) ) | ( uint( min( N * 4.0 + 0.5, 63.0 ) ) << 6u ) | ( uint( min( reach * 8.0 + u, 63.0 ) ) << 12u ) |
		   ( uint( min( spread * 2048.0 + 0.5, 16383.0 ) ) << 18u );
}
float jahReflectHeld( uint w ) { return float( w & 63u ) * 0.25; }
float jahReflectCap( uint w ) { return float( ( w >> 6u ) & 63u ) * 0.25; }
float jahReflectReach( uint w ) { return float( ( w >> 12u ) & 63u ) * 0.125; }
float jahReflectSpread( uint w ) { return float( w >> 18u ) * ( 1.0 / 2048.0 ); }

#endif   // JAH_REFLECT_MEMORY_GLSL
