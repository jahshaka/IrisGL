// JAH_NOT_ESTIMATE( not an estimator of light: a card texel's open fraction: geometry )
// THE CARD TEXEL'S OPEN FRACTION (PHOTON-7 11-2 (5), the lead's ruling): a card texel is a radiance cache sampled by
// AREA, so a texel whose coverage varies across it - a contact edge, half of it under a block resting on its surface -
// takes its AREA MEAN. The still mode of the card trace (rq_card_movers.comp) tests four sub-points of each captured
// texel (the quarter-centres on the texel's plane) by the one origin law's buried test (jahRayOriginBuried: the lift
// crossing a front face - the point covered by a surface in contact) and writes, once per capture, the layer's texel
// ( 1 - f, the open sub-points' centroid offset in texels u + 0.5, v + 0.5, 1 = written ). A texel whose four
// quarter-points are all covered tests its four EDGE CANDIDATES, each 1/16 texel inside an edge (jahCardOpenEdge;
// GATHER-TRUTH-1 9f item 2's law 2, the card-edge decision's addendum 2): an open one whose OPPOSITE is not open is its
// sample point (u before v), f 1/8 - its open share is then somewhere in 0 .. 1/4 (a quarter-point would read open
// past it), and the mean of that unresolved interval is 1/8; none: f 0. Every positional reader (the
// sun and lamp traces, the cards' gather, the relight) takes the texel at that point, and the relight stores the open
// part's light whole, L per open area (jah_card_view.glsl jahCardStoreTerms): f is the open word's, for a reader that
// sums flux over texels. An unwritten texel (a 0) reads open. No Hlms directive mark here.
#ifndef JAH_CARD_OPEN_GLSL
#define JAH_CARD_OPEN_GLSL
/// ( f, the centroid's offset in texels ) from the layer's texel
vec3 jahCardOpenRead( vec4 o )
{
	if( !( o.a > 0.5 ) )
		return vec3( 1.0, 0.0, 0.0 );
	return vec3( 1.0 - o.r, o.g - 0.5, o.b - 0.5 );
}
vec4 jahCardOpenPack( float f, vec2 offset )
{
	return vec4( 1.0 - clamp( f, 0.0, 1.0 ), clamp( offset + 0.5, 0.0, 1.0 ), 1.0 );
}
/// THE SUB-POINTS: the texel's four quarter-centres, in texels from its centre
vec2 jahCardOpenSub( int k )
{
	return vec2( ( k & 1 ) != 0 ? 0.25 : -0.25, ( k & 2 ) != 0 ? 0.25 : -0.25 );
}
/// THE EDGE CANDIDATES, in texels from its centre, in a fixed order: +u, -u, +v, -v (constant selects, no array) -
/// each STRICTLY INSIDE the texel, 7/16 from its centre: the open sliver beside a wholly covered texel's edge is
/// unresolved in 0 .. 1/4 of the texel, its mean 1/8 (that IS f); the mean sliver's centroid lies half of that, 1/16,
/// inside the edge. A point ON the edge is, at a face's outermost texel, the mesh face's own edge - a contact plane (a
/// slab joined overlapped, its outer face flush with that edge) where the buried and inside tests are undefined (the
/// sealed rooms' sky leak, landing 115); 1/16 inside, a point of the face but by measure zero. A sliver under 1/16
/// texel reads covered: the stated quantum. The pack holds it (0.9375 -> 239 / 255, 0.4373 back: still inside).
vec2 jahCardOpenEdge( int k )
{
	return k < 2 ? vec2( k == 0 ? 0.4375 : -0.4375, 0.0 ) : vec2( 0.0, k == 2 ? 0.4375 : -0.4375 );
}
#endif   // JAH_CARD_OPEN_GLSL
