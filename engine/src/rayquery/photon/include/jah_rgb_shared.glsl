// jah_rgb_shared.glsl - A LIGHT IN ONE WORD: 9 bits a channel and a shared exponent, for a mean kept a pixel. ROUNDED UP BY CHANCE (`u` in
// [ 0, 1 ), one draw for the three channels), so that a mean that moves by less than a step is right in the mean and never sticks.
// No Hlms directive mark appears in any comment here.
#ifndef JAH_RGB_SHARED_GLSL
#define JAH_RGB_SHARED_GLSL

/// No light was ever worked out here (no light's own word: the exponent's top over an empty mantissa). It reads as black.
const uint kJahRgbNone = 0xF8000000u;

uint jahRgbShared( vec3 c, float u )
{
	c = clamp( c, vec3( 0.0 ), vec3( 65000.0 ) );
	const float most = max( c.r, max( c.g, c.b ) );
	if( !( most >= 1.0 / 16777216.0 ) )
		return 0u;
	int e;
	frexp( most, e );
	int shared5 = max( e + 15, 0 );
	float scale = exp2( float( 24 - shared5 ) );
	if( most * scale >= 511.0 )	// (the largest could round to 512)
	{
		++shared5;
		scale *= 0.5;
	}
	const uvec3 m = uvec3( min( floor( c * scale + u ), vec3( 511.0 ) ) );
	return m.r | ( m.g << 9u ) | ( m.b << 18u ) | ( uint( shared5 ) << 27u );
}
vec3 jahRgbSharedOf( uint w )
{
	return vec3( float( w & 511u ), float( ( w >> 9u ) & 511u ), float( ( w >> 18u ) & 511u ) ) * exp2( float( int( w >> 27u ) - 24 ) );
}

#endif   // JAH_RGB_SHARED_GLSL
