// THE CARDS' SUNVIS TEXEL (RGBA32_UINT; PHOTON-7 10-4 R9 (3), the lead's ruling: 48 lamps exact a texel; the fix round's
// F3: a lamp seen through glass keeps its fraction, never a bit). One texel carries what a card texel's direct light was
// traced through:
//   x = the SUN's visibility (bits 8-15: the still world's traced term times the movers' and the cloud sheet's), the
//       FRACTIONAL lamps' (bits 0-7: the area lights and the lamps past the card's table, each weighted by its share of
//       the texel's direct luminance) and the TRANSMITTED lamps' (bits 16-23: the table's lamps whose ray crossed panes
//       and reached them, 0 < v < 1 - each weighted by its share), 8 bits each;
//   y, z (bits 0-15) = the 48-bit LAMP MASK: bit j the table's lamp j unblocked (its ray reached it through no pane);
//   z (bits 16-31), w = the 48-bit TRANSMITTED MASK: bit j the table's lamp j reached through panes - it reads the
//       transmitted lamps' visibility (exact for one such lamp a texel; several share their share-weighted one - a named
//       limit, the one read's F3). A lamp in neither mask is blocked: 0.
// Shared by the ray jobs (jah_rq_card_bindings.glsl, rq_card_movers.comp) and the relight (JahCardLight_cs.glsl, through
// the generated piece JahCardSunVis). No Hlms directive mark anywhere in this file.

#ifndef JAH_CARD_SUNVIS_GLSL
#define JAH_CARD_SUNVIS_GLSL

/// The table's size: the card's lamps with an exact bit each.
const uint kJahCardLampTable = 48u;

/// The sun's visibility, in [0, 1].
float jahSunVisSun( uvec4 t ) { return float( ( t.x >> 8u ) & 0xFFu ) * ( 1.0 / 255.0 ); }
/// The fractional lamps' visibility, in [0, 1].
float jahSunVisRest( uvec4 t ) { return float( t.x & 0xFFu ) * ( 1.0 / 255.0 ); }
/// The transmitted lamps' visibility, in [0, 1].
float jahSunVisThrough( uvec4 t ) { return float( ( t.x >> 16u ) & 0xFFu ) * ( 1.0 / 255.0 ); }
/// The lamp mask: bits 0-31 (x) and 32-47 (y).
uvec2 jahSunVisMask( uvec4 t ) { return uvec2( t.y, t.z & 0xFFFFu ); }
/// The transmitted mask: bits 0-31 (x) and 32-47 (y).
uvec2 jahSunVisThroughMask( uvec4 t ) { return uvec2( ( t.z >> 16u ) | ( t.w << 16u ), t.w >> 16u ); }
/// Lamp j's bit of a mask (j < 48).
bool jahSunVisBit( uvec2 mask, uint j ) { return ( ( j < 32u ? mask.x >> j : mask.y >> ( j - 32u ) ) & 1u ) != 0u; }
/// THE TABLE'S LAMP j's visibility: 1 unblocked, the transmitted lamps' through panes, 0 blocked.
float jahSunVisLamp( uvec4 t, uint j )
{
	return jahSunVisBit( jahSunVisMask( t ), j ) ? 1.0 : jahSunVisBit( jahSunVisThroughMask( t ), j ) ? jahSunVisThrough( t ) : 0.0;
}
/// THE TABLE SLOT of a lamp's world id in a card's lamp table, or -1: the lamp is past the table (its visibility the
/// overflow's byte). The LOWEST slot holding the id wins. The table is read by literal indices only (DYN-INDEX-1: a local
/// array indexed by a non-constant is the driver's miscompile class), its twelve words scanned from the last to the first.
int jahCardLampSlot( uvec4 ids[12], uint id )
{
	int slot = -1;
	bvec4 e;
	e = equal( ids[11], uvec4( id ) );
	if( any( e ) )
		slot = 44 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	e = equal( ids[10], uvec4( id ) );
	if( any( e ) )
		slot = 40 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	e = equal( ids[9], uvec4( id ) );
	if( any( e ) )
		slot = 36 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	e = equal( ids[8], uvec4( id ) );
	if( any( e ) )
		slot = 32 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	e = equal( ids[7], uvec4( id ) );
	if( any( e ) )
		slot = 28 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	e = equal( ids[6], uvec4( id ) );
	if( any( e ) )
		slot = 24 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	e = equal( ids[5], uvec4( id ) );
	if( any( e ) )
		slot = 20 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	e = equal( ids[4], uvec4( id ) );
	if( any( e ) )
		slot = 16 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	e = equal( ids[3], uvec4( id ) );
	if( any( e ) )
		slot = 12 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	e = equal( ids[2], uvec4( id ) );
	if( any( e ) )
		slot = 8 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	e = equal( ids[1], uvec4( id ) );
	if( any( e ) )
		slot = 4 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	e = equal( ids[0], uvec4( id ) );
	if( any( e ) )
		slot = 0 + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	return slot;
}
uint jahSunVisByte( float v ) { return uint( clamp( v, 0.0, 1.0 ) * 255.0 + 0.5 ); }
/// The texel: `sun`, `rest` and `through` in [0, 1] (8-bit each), `mask` and `throughMask` 48 bits each.
uvec4 jahSunVisPack( float sun, float rest, float through, uvec2 mask, uvec2 throughMask )
{
	return uvec4( jahSunVisByte( rest ) | ( jahSunVisByte( sun ) << 8u ) | ( jahSunVisByte( through ) << 16u ), mask.x,
				  ( mask.y & 0xFFFFu ) | ( throughMask.x << 16u ),
				  ( throughMask.x >> 16u ) | ( ( throughMask.y & 0xFFFFu ) << 16u ) );
}
/// An untraced texel's lamps: every lamp visible.
const uvec2 kJahSunVisAllLamps = uvec2( 0xFFFFFFFFu, 0xFFFFu );

// THE CARD'S OWN LIGHT LIST (GT1-LAMPS, irisgl engine/src/CardLightList.h): the relight's light buffer holds, after its
// count, every relit card's list - kJahCardLights 16-bit light slots (two a word, the even slot in the low half), the
// first kJahCardLightEnd ends it - then the frame's light records. The relight and the lamps' trace of relight record z
// sum and trace the lights of list z alone, in its order: a function of the card, never of the cards relit beside it.
/// The most lights one card's list holds (CardLightList.h kCardLights).
const uint kJahCardLights = 256u;
/// One card's list, in words.
const uint kJahCardLightWords = kJahCardLights / 2u;
/// The lists of the relight's 1024 records, in words (OgreSurfaceCache.cpp kListWords).
const uint kJahCardLightListWords = 1024u * kJahCardLightWords;
/// The list's end mark.
const uint kJahCardLightEnd = 0xFFFFu;
/// Slot k of a list, from the list's word k / 2.
uint jahCardLightSlot( uint word, uint k ) { return ( word >> ( ( k & 1u ) * 16u ) ) & 0xFFFFu; }

#endif   // JAH_CARD_SUNVIS_GLSL
