// JAH_ESTIMATE( pixel.area_visibility, area_bits ) the area lights' visible share, a bit a stratum
// jah_area_bits.glsl - WHAT A TEXEL KEEPS OF AN AREA LIGHT: ONE BIT A STRATUM (did the stratum's ray reach the light), never a mean. Pure:
// the words, the order the strata are traced in, which bits are valid, the weighted share of them.
// A RAY's PLACE IN ITS STRATUM IS FIXED by the light, the stratum and the receiver's world point, so a still scene's every trace writes
// the bit it finds: the picture does not move, and nothing has to rest. THE LIMIT, by construction: the places' own fixed grain in a
// wide penumbra, smoothed by the resolve alone.
// THE ORDER: stratum (i x stride + the texel's start) mod n^2, the stride coprime to n^2 and spreading any eight in a row over the
// rectangle; the start is drawn at a texel's birth and kept, so neighbours hold different strata while they fill.
// A TEXEL FILLS 8 STRATA A FRAME, its share taken over the strata traced so far alone; full, it traces one a frame for ever. Where a
// changed box crosses its light rays, or a light moved, a full texel keeps its bits and traces 8 a frame until each was asked anew; one
// still filling is marked, and does so once it is full.
// THE STORE, an eye's trace texel (a quarter of the pixels): two words a light, the surface's two, each twice (the previous frame's), and
// the two shares of this frame. With the product's 8 bytes a pixel: 30 B a pixel an eye at four lights, 18 at one: two eyes at
// 2160 x 2376, 308 MB and 185 MB.
#ifndef JAH_AREA_BITS_GLSL
#define JAH_AREA_BITS_GLSL

/// The strata a texel traces a frame while it fills or follows a change.
const uint kAreaBitsAFrame = 8u;

/// THE SURFACE's SECOND WORD: bits 0-15 the normal (octahedral, two snorm8), 16-21 the next place in the order, 22-25 the frames of
/// eight still owed, 26-28 the start, 29 full, 30 marked.
struct AreaTexel { uint at; uint owed; uint start; bool full; bool marked; };

AreaTexel areaTexelOf( uint w )
{
	return AreaTexel( ( w >> 16u ) & 63u, ( w >> 22u ) & 15u, ( w >> 26u ) & 7u, ( w & 0x20000000u ) != 0u, ( w & 0x40000000u ) != 0u );
}
uint areaTexelWord( uint normal, AreaTexel t )
{
	return ( normal & 0xFFFFu ) | ( t.at << 16u ) | ( t.owed << 22u ) | ( t.start << 26u ) | ( t.full ? 0x20000000u : 0u ) |
		   ( t.marked ? 0x40000000u : 0u );
}
AreaTexel areaTexelNew( uint hash ) { return AreaTexel( 0u, 0u, hash & 7u, false, false ); }

/// The frames of eight that ask every stratum once.
uint areaFramesOfAll( uint strata ) { return ( strata + kAreaBitsAFrame - 1u ) / kAreaBitsAFrame; }
/// A change met this texel's light rays.
void areaTexelReached( inout AreaTexel t, uint strata )
{
	if( t.full )
		t.owed = areaFramesOfAll( strata );
	else
		t.marked = t.at > 0u;
}
/// The strata it traces this frame, from t.at on.
uint areaTexelCount( AreaTexel t, uint strata )
{
	if( !t.full )
		return min( kAreaBitsAFrame, strata - t.at );
	return t.owed > 0u ? min( kAreaBitsAFrame, strata ) : 1u;
}
/// ...and after them.
void areaTexelAdvance( inout AreaTexel t, uint count, uint strata )
{
	const uint next = t.at + count;
	if( t.full )
		t.owed -= min( t.owed, 1u );
	else if( next >= strata )
	{
		t.full = true;
		t.owed = t.marked ? areaFramesOfAll( strata ) : 0u;
		t.marked = false;
	}
	t.at = next % strata;
}

/// The stratum at place i of the order (n a side: 4, 6 or 8).
uint areaStratumOf( uint i, uint start, uint n )
{
	const uint stride = n == 8u ? 39u : n == 6u ? 23u : 9u;
	return ( i * stride + start * 11u ) % ( n * n );
}
uvec2 areaBitOf( uint k ) { return k < 32u ? uvec2( 1u << k, 0u ) : uvec2( 0u, 1u << ( k - 32u ) ); }
bool areaBitSet( uvec2 bits, uint k ) { return any( notEqual( bits & areaBitOf( k ), uvec2( 0u ) ) ); }
uvec2 areaBitPut( uvec2 bits, uint k, bool on ) { return on ? bits | areaBitOf( k ) : bits & ~areaBitOf( k ); }
/// The strata whose bits say anything.
uvec2 areaValid( AreaTexel t, uint n )
{
	if( t.full )
		return uvec2( 0xFFFFFFFFu );
	uvec2 v = uvec2( 0u );
	for( uint i = 0u; i < 64u; ++i )
	{
		if( i >= t.at )
			break;
		v |= areaBitOf( areaStratumOf( i, t.start, n ) );
	}
	return v;
}

/// The surface's normal in sixteen bits, and back.
uint areaNormalBits( vec3 n )
{
	vec2 o = n.xy / max( abs( n.x ) + abs( n.y ) + abs( n.z ), 1e-6 );
	if( n.z < 0.0 )
		o = ( 1.0 - abs( o.yx ) ) * vec2( o.x >= 0.0 ? 1.0 : -1.0, o.y >= 0.0 ? 1.0 : -1.0 );
	return packSnorm4x8( vec4( o, 0.0, 0.0 ) ) & 0xFFFFu;
}
vec3 areaNormalOf( uint w )
{
	const vec2 o = unpackSnorm4x8( w & 0xFFFFu ).xy;
	vec3 n = vec3( o, 1.0 - abs( o.x ) - abs( o.y ) );
	if( n.z < 0.0 )
		n.xy = ( 1.0 - abs( n.yx ) ) * vec2( n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0 );
	return normalize( n );
}
/// How well x (normal nx, at view distance dist) lies on the plane of q (normal nq): 1 on it, 0 past 1 % of the distance off it or a
/// dot of 0.9 apart.
float areaSameSurface( vec3 q, vec3 nq, vec3 x, vec3 nx, float dist )
{
	return clamp( 1.0 - abs( dot( nq, x - q ) ) / ( 0.01 * max( dist, 1e-3 ) ), 0.0, 1.0 ) * clamp( ( dot( nq, nx ) - 0.9 ) / 0.1, 0.0, 1.0 );
}

#endif   // JAH_AREA_BITS_GLSL
