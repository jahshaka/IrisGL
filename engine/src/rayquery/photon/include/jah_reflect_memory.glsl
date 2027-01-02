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

/// WHERE THE REFLECTED THING STANDS: the part `past` of the way from the eye to it that lies past the surface, for a ray `thrown` from a surface
/// `dist` from the eye: what the picture moves by is linear in it, so its mean is the mean motion, and the sky's is 1.
float jahReflectPast( float thrown, float dist ) { return thrown / max( thrown + dist, 1e-9 ); }
float jahReflectThrow( float past, float dist ) { return dist * past / max( 1.0 - past, 1.0 / 1024.0 ); }

/// A PIXEL's STATE in a word: the frames its mean holds and its N (quarters, to 15.75), its rays' mean `past` (1/1023rds), its samples' standard
/// deviation over its mean (to 8, in steps of 0.9 %; 0 under 1/1024). `u` and `v` round the last two by chance, so neither mean sticks.
uint jahReflectPack( float n, float N, float past, float spread, float u, float v )
{
	const float s = spread < 1.0 / 1024.0 ? 0.0 : 1.0 + ( log2( spread ) + 10.0 ) * 78.6 + v;
	return uint( min( n * 4.0 + 0.5, 63.0 ) ) | ( uint( min( N * 4.0 + 0.5, 63.0 ) ) << 6u ) | ( uint( min( past * 1023.0 + u, 1023.0 ) ) << 12u ) |
		   ( uint( min( s, 1023.0 ) ) << 22u );
}
float jahReflectHeld( uint w ) { return float( w & 63u ) * 0.25; }
float jahReflectCap( uint w ) { return float( ( w >> 6u ) & 63u ) * 0.25; }
float jahReflectPastOf( uint w ) { return float( ( w >> 12u ) & 1023u ) * ( 1.0 / 1023.0 ); }
float jahReflectSpread( uint w ) { return ( w >> 22u ) == 0u ? 0.0 : exp2( ( float( w >> 22u ) - 1.0 ) / 78.6 - 10.0 ); }

#endif   // JAH_REFLECT_MEMORY_GLSL
