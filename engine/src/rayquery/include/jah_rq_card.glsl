// A RAY'S HIT READ FROM THE SURFACE CACHE — the one copy (PHOTON-CARDS-2 part
// B, SC-1d). `SurfaceCache::readAt` (OgreSurfaceCache.cpp) is the same
// algorithm on the CPU and stays as the TEST reference: gi.card_read_parity
// asserts the two pick the same card and the same texel.
//
// WHAT A CARD IS (SurfaceCache.h, CardRec): an axis-aligned rectangle in WORLD
// space around one instance, captured orthographically along its outward axis
// into the atlas — depth from the card's near plane, and (the CardLight job)
// the lit RADIANCE: direct + the environment half + emissive, stored HEAD-ON
// (V = N) — and the read restores the diffuse lobe's VIEW term for the ray
// that reads it (jah_card_view.glsl, PHOTON-CARDS-5: at a grazing eye the pixel
// is up to 1.6-1.8x its head-on value, and so is the card read now).
// Reading one at a world point is three dot products and a texel fetch; no
// per-instance matrix exists anywhere in the read.
//
// THE PICK (Lumen's card selection), over the cards of the HIT INSTANCE only —
// the instance table is indexed by the TLAS instance's `instanceCustomIndex`,
// which the ray tier writes as the object's item slot:
//   * the card must have been captured, and must FACE the given direction by
//     more than 0.05 (a card edge-on to the surface says nothing);
//   * the point projected with three dot products must land inside it;
//   * THE THROUGH-THE-WALL RULE: the depth the capture stored at that texel
//     must agree with the point's own distance from the card's near plane
//     within two card texels (plus a millimetre) — the capture saw the FIRST
//     surface along its axis, so a point further than that is hidden behind
//     something and this card does not describe it;
//   * of the cards that pass, the one facing most squarely wins (a tie: the lower card index).
// It reads only the CANDIDATES (GT1-CARDINDEX, the lead's ruling (b); CardGrid.h states the record and the proof): every
// card is a cell of its face's splitU x splitV grid, so per grid the instance holds, the hit's position on the face names
// its cell - and the neighbour across an edge within 1/64 cell - at most 4 cards, the full scan's card bit for bit.
// The texel is the one the CPU reference picks: the card parameter times the
// card's size, floored and clamped, v mirrored (image row 0 is the card's +v
// side). THE ATLAS HAS NO MIPS (SurfaceCache::makeAtlas creates every layer
// with one level), so the read is TEXEL-EXACT whatever the footprint: the
// page's own mip chain is SC-2's.
//
// WHICH DIRECTION "FACES": the hit surface's GEOMETRIC normal, as the CPU
// reference takes the surface normal. The reflection rebuilds it from the hit
// triangle (jah_rq_geom.glsl — the GPU scene's geometry rows); the reversed ray
// it used before let a NEIGHBOUR face's card win within two texels of an edge at
// more than 45 degrees of incidence, and rejected the true card past 87.
//
// NO FOOTPRINT GATE (PHOTON-7 stage 6, law L5): every caller reads a carded surface's card at every footprint - the
// reflection's gate, which read the voxels for the same surface wherever its lobe passed four card texels, is deleted
// (one estimator of one radiance; at the gated hits the card was the nearer to the screen's answer).
//
// TWO LIMITS OF THE CARD'S RADIANCE, stated (the CARDS-1 audit's F7 and F8):
//   * a card whose indirect half has not been marched yet (freshly captured —
//     the capture budget exceeds the indirect budget at every tier) holds a
//     BLACK indirect: the pick reports it (`lit` false) and the caller reads the
//     voxels for that hit instead, never a black bounce;
//   * the stored radiance carries no diffuse fresnel (fresnelD: a
//     SeparateDiffuseFresnel BRDF's card is brighter by 1 - F), and its cone
//     frame is built on the stored SHADING normal (the pixel builds it on the
//     geometric one; they differ under a normal map).
//
// HOW A CALLER BINDS IT (the caller's own bindings, through macros defined
// FIRST, as jah_rq_hit.glsl does):
//
//     JAH_CARD_SLOTS              uint   instance-table entries bound (0 = no
//                                        cache: every pick fails)
//     JAH_CARD_RECORDS            uint   card records bound
//     JAH_CARD_INSTANCE(slot)     uvec4  (the first grid's entry, the grid count, 0, 0);
//                                        JAH_CARD_INSTANCE(entry) a grid record's entries (CardGrid.h)
//     JAH_CARD_DEPTH(texel)       float  the Depth layer at an atlas texel
//     JAH_CARD_RADIANCE(texel)    vec3   the Radiance layer at an atlas texel
//     JAH_CARD_INDIRECT / _FLAT / _SHADOW_ROUGH / _ALBEDO / _NORMAL (texel)
//                                        the view term's five layers
// and the card table as `jahCards[]` — jah_rq_card_bindings.glsl declares all
// of it at the caller's JAH_CARD_BINDING_BASE and JAH_CARD_VIEW_BINDING_BASE.
//
// No Hlms directive mark anywhere in this file (it may be wrapped into a piece).

#ifndef JAH_RQ_CARD_GLSL
#define JAH_RQ_CARD_GLSL

// The fork's diffuse lobe (JahBrdf — unwrapped from its Pbs media by the build)
// and the view term built on it.
#include "jah_fork_brdf.glsl"
#include "jah_half_round.glsl"
#include "jah_card_view.glsl"

// ONE CARD, as SurfaceCache::syncBuffers writes it (std430, 80 bytes;
// JahCardRecordGpu in the bindings file):
//   rowU / rowV   dot( world, xyz ) + w = the card's u / v in [0, 1]
//   rowD          ...the distance from the card's near plane
//   axis          xyz = the outward world axis, w = one card texel, metres
//   atlas         x, y = the rect's corner in the atlas, z = its size, w = flags
const uint kJahCardCaptured = 1u;	///< the card has been captured at least once
const uint kJahCardLit = 2u;		///< its radiance carries a marched indirect half

/// What the pick found: the card (an index into the card table), the atlas
/// texel, and whether the card's radiance is whole (kJahCardLit).
struct JahCardPick
{
	bool ok;
	bool lit;
	uint card;
	ivec2 texel;
};

/// THE CANDIDATE CELLS ALONG ONE AXIS of a grid of `split` cells at the hit's f (CardGrid.h cardGridSpan, its text):
/// [lo, hi], one cell or two across an edge within 1/64 cell; false when the hit lies in none. An unsplit axis: its one
/// cell (its card's own test decides).
const float kJahCardGridEdge = 1.0 / 64.0;
bool jahCardGridSpan( float f, uint split, out uint lo, out uint hi )
{
	lo = 0u;
	hi = 0u;
	if( split <= 1u )
		return true;
	const float a = floor( f - kJahCardGridEdge );
	const float b = floor( f + kJahCardGridEdge );
	if( !( b >= 0.0 && a < float( split ) ) )
		return false;
	lo = a > 0.0 ? uint( a ) : 0u;
	hi = b < float( split - 1u ) ? uint( b ) : split - 1u;
	return true;
}

JahCardPick jahCardPick( uint slot, vec3 hitPos, vec3 facingDir )
{
	JahCardPick best;
	best.ok = false;
	best.lit = false;
	best.card = 0xFFFFFFFFu;
	best.texel = ivec2( 0 );
	if( slot >= JAH_CARD_SLOTS )
		return best;
	const uvec4 inst = JAH_CARD_INSTANCE( slot );
	const vec3 n = normalize( facingDir );
	float bestFacing = 0.05;
	// (at most one grid a card: the count bounded by the table's)
	const uint grids = min( inst.y, JAH_CARD_RECORDS );
	for( uint g = 0u; g < grids; ++g )
	{
		const uint e = inst.x + 5u * g;
		const uvec4 head = JAH_CARD_INSTANCE( e + 2u );
		// THE GRID's ONE AXIS (every cell's, bit for bit): a facing under the best, or equal with none yet, wins nowhere
		const float gridFacing = dot( uintBitsToFloat( head.xyz ), n );
		if( gridFacing < bestFacing || ( gridFacing == bestFacing && !best.ok ) )
			continue;
		const vec4 ru = uintBitsToFloat( JAH_CARD_INSTANCE( e ) );
		const vec4 rv = uintBitsToFloat( JAH_CARD_INSTANCE( e + 1u ) );
		const uint splitU = min( head.w & 0xFFu, 4u );
		const uint splitV = min( head.w >> 8u, 4u );
		uint u0, u1, v0, v1;
		if( !jahCardGridSpan( dot( ru.xyz, hitPos ) + ru.w, splitU, u0, u1 ) ||
			!jahCardGridSpan( dot( rv.xyz, hitPos ) + rv.w, splitV, v0, v1 ) )
			continue;
		for( uint q = 0u; q < 4u; ++q )
		{
			const uint cu = u0 + ( q & 1u );
			const uint cv = v0 + ( q >> 1u );
			if( cu > u1 || cv > v1 )
				continue;
			// the cell's card, in place (16 bits a cell, the low half first): a hole is 0xFFFF, past every table
			const uint cell = cu + splitU * cv;
			const uint i = ( JAH_CARD_INSTANCE( e + 3u + ( cell >> 3u ) )[( cell >> 1u ) & 3u] >> ( 16u * ( cell & 1u ) ) ) &
						   0xFFFFu;
			if( i >= JAH_CARD_RECORDS )
				continue;
			// (the whole-record copy: a field-by-field read of the record in this loop lost the device, GT1-S8)
			const JahCardRecordGpu c = jahCards[i];
			if( ( c.atlas.w & kJahCardCaptured ) == 0u || c.atlas.z == 0u )
				continue;
			const float facing = dot( c.axis.xyz, n );
			if( !( facing > bestFacing || ( facing == bestFacing && best.ok && i < best.card ) ) )
				continue;
			const float u = dot( c.rowU.xyz, hitPos ) + c.rowU.w;
			const float v = dot( c.rowV.xyz, hitPos ) + c.rowV.w;
			if( u < 0.0 || u > 1.0 || v < 0.0 || v > 1.0 )
				continue;
			const uint size = c.atlas.z;
			const ivec2 texel = ivec2( int( c.atlas.x + min( size - 1u, uint( u * float( size ) ) ) ),
									   int( c.atlas.y + min( size - 1u, uint( ( 1.0 - v ) * float( size ) ) ) ) );
			const float stored = JAH_CARD_DEPTH( texel );
			if( !( stored > 0.0 ) )
				continue;					// the clear: nothing captured here
			const float planeToPoint = dot( c.rowD.xyz, hitPos ) + c.rowD.w;
			if( abs( planeToPoint - stored ) > 2.0 * c.axis.w + 1e-3 )
				continue;					// the through-the-wall rule
			best.ok = true;
			best.lit = ( c.atlas.w & kJahCardLit ) != 0u;
			best.card = i;
			best.texel = texel;
			bestFacing = facing;
		}
	}
	return best;
}

#ifdef JAH_CARD_DEMAND
/// THE READERS' DEMAND (PHOTON-7 stage 5, 5-2; jah_rq_card_bindings.glsl's layout): the hit's read stamps the card it
/// read, and - EVERY hit, answered or not (PHOTON-7 stage 10-3, F3) - the instance's face bucket the hit faces, with the frame's stamp
/// (a plain store of one value: every writer writes the same, so the race is benign, and the read first keeps a hot
/// card to one store a frame). The host reads them back and makes resident what the readers read.
uint jahCardBucket( vec3 n )
{
	const vec3 a = abs( n );
	const uint axis = ( a.x >= a.y && a.x >= a.z ) ? 0u : ( a.y >= a.z ? 1u : 2u );
	return 2u * axis + ( n[axis] < 0.0 ? 1u : 0u );
}
void jahCardDemandStamp( uint e, uint k, uint stamp )
{
	if( jahCardInstances[e][k] != stamp )
		jahCardInstances[e][k] = stamp;
}
/// THE REST INDEX (HISTORY-1 stage 3, the lead's rulings 2026-11-29; jah_rq_card_bindings.glsl's layout): entry e's
/// pair - (x, y), or (z, w) when `hi` - holds the EPOCH (the cache frame of the rest's index 1: stamp - index + 1) and
/// the MASK (bit index - 1 for each index a hit marked the face at). A read first keeps a hot face to plain loads once
/// its bit is in; a NEWER epoch REPLACES the mask (every writer of one frame sets the same bit, so an OR racing the
/// replace leaves the same word), an equal one ORs into it. Index 0 (a stale reader, or past the 32nd): none.
void jahCardRestIndex( uint e, bool hi, uint index, uint stamp )
{
	if( index == 0u || index > 32u )
		return;
	const uint epoch = stamp - ( index - 1u );
	const uint bit = 1u << ( index - 1u );
	const uvec4 cur = jahCardInstances[e];
	const uvec2 pair = hi ? cur.zw : cur.xy;
	if( pair.x == epoch && ( pair.y & bit ) != 0u )
		return;
	const uint was = hi ? atomicMax( jahCardInstances[e].z, epoch ) : atomicMax( jahCardInstances[e].x, epoch );
	if( was > epoch )
		return;   // (a newer rest's pair: never within one frame's single index)
	if( hi )
	{
		if( was < epoch )
			atomicExchange( jahCardInstances[e].w, bit );
		else
			atomicOr( jahCardInstances[e].w, bit );
	}
	else
	{
		if( was < epoch )
			atomicExchange( jahCardInstances[e].y, bit );
		else
			atomicOr( jahCardInstances[e].y, bit );
	}
}
void jahCardDemand( uint slot, JahCardPick pick, vec3 facing )
{
	const uint S = JAH_CARD_SLOTS;
	if( S == 0u || slot >= S )
		return;
	const uvec4 head = jahCardInstances[S];
	const uint reader = uint( JAH_CARD_DEMAND );
	// THE DEMAND SPAN (PHOTON-7 stage 10, the per-reader snapshot): a reader past its rest indices [1, N + the due]
	// stamps nothing - its demand is that span in every run (the face hits below are counted all the same)
	// (...and a reader whose rest clock lives on the device gates them on it there: JAH_CARD_STAMP_GATE, the gather's)
#ifdef JAH_CARD_STAMP_GATE
	const bool stamps = JAH_HIT_PARAMS.cards.z > 0.5 && JAH_CARD_STAMP_GATE;
#else
	const bool stamps = JAH_HIT_PARAMS.cards.z > 0.5;
#endif
	if( stamps && pick.ok )
	{
		const uvec4 at = jahCards[pick.card].atlas;
		const uint w = 2u * ( ( at.y >> 4u ) * 128u + ( at.x >> 4u ) ) + reader;
		jahCardDemandStamp( S + 2u + ( w >> 2u ), w & 3u, head.x );
	}
	// THE FACE BUCKET ON EVERY HIT, ANSWERED OR NOT (PHOTON-7 stage 10-3, F3): the rest's demand is the faces the rays
	// HIT. A mark written only when no card answered made it follow the cache's state - a resident card not yet
	// (re)captured answers nothing, so whether a face was marked followed the capture queue's history.
	// (...and a reader whose rest is per cell marks the FACES only from its rest span - or moving: the cards' one rest
	// decision ranks the faces the RESTED picture reads, a set the pose fixes and no settle's timing does (PHOTON-7 8B,
	// the lead's ruling); its settling cells' card stamps above still keep what they read resident: JAH_CARD_FACE_GATE)
	// THE TWO JOBS OF THE MARK (PHOTON-7 8B, the lead's ruling): every hit marks its reader's block - the ADMISSION path,
	// the window's offers (a face the rays read is in the cache while they read it: a still view's settling cells
	// admitted nothing through the gate alone - gi.card_closed_form's sixth face, a rest declared on a missing card) -
	// and the REST INDEX it was made at, the one the decision ranks (a gated reader's from its rest span alone:
	// JAH_CARD_FACE_GATE) - jahCardRestIndex
	if( stamps )
	{
		const uint b = jahCardBucket( facing );
		const uint w = 8u * reader + b;
		jahCardDemandStamp( S + 8194u + 4u * slot + ( w >> 2u ), w & 3u, head.x );
#ifdef JAH_CARD_FACE_GATE
		if( JAH_CARD_FACE_GATE )
#endif
			jahCardRestIndex( S + 8194u + 8u * S + 3u * ( reader * S + slot ) + ( b >> 1u ), ( b & 1u ) != 0u,
							  reader == 0u ? head.z : head.w, head.x );
	}
	if( head.y != 0u )
	{
		// THE FACE'S HITS (the measuring arm): EVERY read of the face, its card's or none's - the settle law's lambda
		const uint w = 8u * reader + jahCardBucket( facing );
		const uint e = S + 8194u + 4u * S + 4u * slot + ( w >> 2u );
		const uint k = w & 3u;
		if( k == 0u )
			atomicAdd( jahCardInstances[e].x, 1u );
		else if( k == 1u )
			atomicAdd( jahCardInstances[e].y, 1u );
		else if( k == 2u )
			atomicAdd( jahCardInstances[e].z, 1u );
		else
			atomicAdd( jahCardInstances[e].w, 1u );
	}
	if( head.y != 0u )
	{
		const uint w = 2u * uint( JAH_CARD_DEMAND ) + ( pick.ok ? 0u : 1u );
		if( w == 0u )
			atomicAdd( jahCardInstances[S + 1u].x, 1u );
		else if( w == 1u )
			atomicAdd( jahCardInstances[S + 1u].y, 1u );
		else if( w == 2u )
			atomicAdd( jahCardInstances[S + 1u].z, 1u );
		else
			atomicAdd( jahCardInstances[S + 1u].w, 1u );
	}
}
#endif

/// THE RADIANCE LEAVING A HIT TOWARDS `viewDir` (unit, from the hit to the
/// viewer: the reversed ray), FROM ITS CARD. `ok` is false when no card of
/// the instance describes the point, or when the one that does has not had its
/// indirect half marched yet — the caller then reads the voxels. The atlas is read texel-exact (no mips until SC-2).
#ifndef JAH_HIT_GATE_DECLARED
#define JAH_HIT_GATE_DECLARED
/// C2, THE HIT's OWN SPECULAR TRACED (PHOTON-7 11-2 (3)): set by a reader that traces the hit's lobe itself
/// (jahHitSpecularLobeTraced, jah_rq_hit_radiance.glsl) around the store's read - the store then leaves out the INDIRECT
/// specular it holds only as the lobe's integral (the card's lobe share, the voxels' bounce share); the lights' direct
/// lobe stays (a light is not geometry: no ray meets it). False everywhere else.
bool jahHitTracedLobe = false;
#endif

/// THE LOBE'S INTEGRALS at roughness r - the store's table: ( A( v ), B( v ), A-bar, B-bar ), v the read's N.V (the
/// coupled lobe's view factor and the cut). The INCLUDER defines it after this file (the ray jobs: jahSpecularAlbedo /
/// jahSpecularAlbedoHemi through the hit table; zero where none is bound: the factor is then 1).
vec4 jahCardLobe( float v, float r );
/// THE LIGHTS' SPECULAR LOBE AT A CARD TEXEL TOWARD V (PHOTON-3 stage 2): E mu vis f_s( L, V ) summed over
/// the lights the relight shades, the sun weighted by the texel's stored visibility `sunVis`, each lamp by its own bit
/// of the texel's lamp mask (`lampBits`: the SunVis texel; `lampIds` the card's lamp table - PHOTON-7 stage 5, 5-3).
#ifndef JAH_LAMP_ONLY_DECLARED
#define JAH_LAMP_ONLY_DECLARED
int jahLampOnly = -1;   // (jah_rq_card_lights.glsl states it: one lamp's lobe alone, PHOTON-7 11-2 (8))
#endif
/// The INCLUDER defines it (jah_rq_card_lights.glsl, from the ray tier's light table).
vec3 jahCardLightsLobe( vec3 P, vec3 N, vec3 V, float r, vec3 F0, float w, float sunVis, uvec4 lampBits, uint card );
/// THE TABLE SLOT of lamp `id` in card `card`'s lamp table (jah_card_sunvis.glsl jahCardLampSlot's law: the LOWEST slot
/// holding the id, -1 past the table), its words read from the card table in place: a read never copies the card's
/// 48-word table into a local array (GT1-S8: the copy on every card read).
int jahCardLampSlotAt( uint card, uint id )
{
	for( uint k = 0u; k < 12u; ++k )
	{
		const bvec4 e = equal( jahCards[card].lamps[k], uvec4( id ) );
		if( any( e ) )
			return int( 4u * k ) + ( e.x ? 0 : e.y ? 1 : e.z ? 2 : 3 );
	}
	return -1;
}

/// THE CARD THE LAST READ ANSWERED FROM (its record in the card table; 0xFFFFFFFF none): the cards' TLAS gather records
/// which cards each texel's rays read (rq_card_gather.comp: the card-to-card re-listing, PHOTON-7 stage 10).
uint jahCardPicked = 0xFFFFFFFFu;
vec3 jahCardPickCut = vec3( 0.0 );   // THE PICK (the reds' instrument): the last read's cutLobe (C2's share left out)
/// ...and the last read's EMITTED part as the card holds it - its flat term less its lobe part, E (the
/// read's own flatLeft, jah_card_view.glsl), exact where the reader traced the lobe (cutLobe IS the lobe part there): the
/// reflection's pair swaps it for the material's own emission (REFLECT-ESTIMATOR-1 ruling 11': one emission, both strategies)
vec3 jahCardPickFlat = vec3( 0.0 );
/// ...and the last read's TEXEL in metres (0 where no card answered): the read is texel-exact, so this is the store's
/// resolution at the hit - the card's coarser axis, its extent over the atlas size (a card's u and v run 0..1 over it:
/// |rowU.xyz| is 1 / its extent). The hit shaded at the hit weighs by it (jah_decode_share.glsl jahHitDecodeShare).
float jahCardPickTexel = 0.0;
/// ...and THE READ's BOUNCE toward the viewer with THE TEXEL's kD (MIRROR-M2; DECISION-flat-mirror-decode.md, the
/// 2026-12-10 derivation and ADDENDUM 3 point 2): a hit shaded at the hit (jah_rq_hit_radiance.glsl jahHitStoreRead) takes
/// its direct light from its own shadow rays and of the card only the INDIRECT layer - the diffuse half (the layer where the
/// channel has a diffuse albedo, jahCardStoreTerms) times the coupled lobe's view factor, LINEAR IN kD (so re-modulated by
/// the hit's albedo over `jahCardPickAlbedo`, the albedo the relight used), and the lobe's share toward V where the reader
/// does not trace it (jahCardReadView's lobeToward: the texel's F0 and roughness - the design's named limit).
/// `jahCardPickAlbedo` IS THE DIFFUSE REFLECTANCE rho, jahHitMaterial's unit: the Albedo layer holds Ogre's kD = rho / pi
/// (the capture's pixelData.diffuse; OgreHlmsPbsDatablock.cpp setDiffuse), so the hand-out is it x pi - the ratio of two
/// albedos is then unit-free (the layer as kD read the bounce pi x too bright: spikes/mirror-m2/unit/).
vec3 jahCardPickAlbedo = vec3( 0.0 );
vec3 jahCardPickBounceD = vec3( 0.0 );
vec3 jahCardPickBounceS = vec3( 0.0 );

/// THE NEAR-MIRROR BOUND (PHOTON-7 11-2 (7)): the G-buffer's floor, jah_reflect_draw.glsl's kMirrorPackAlpha - at or
/// under it the relight stores no specular (JahCardLight_cs.glsl takes the same 0.0011).
const float kJahCardNearMirrorAlpha = 0.0011;
vec3 jahCardRadiance( uint slot, vec3 hitPos, vec3 facingDir, vec3 viewDir, out bool ok )
{
	const JahCardPick pick = jahCardPick( slot, hitPos, facingDir );
#ifdef JAH_CARD_DEMAND
	jahCardDemand( slot, pick, facingDir );
#endif
	ok = pick.ok && pick.lit;
	jahCardPicked = ok ? pick.card : 0xFFFFFFFFu;
	jahCardPickCut = vec3( 0.0 );
	jahCardPickFlat = vec3( 0.0 );
	jahCardPickTexel = 0.0;
	if( !ok )
		return vec3( 0.0 );
	jahCardPickTexel = 1.0 / ( max( min( length( jahCards[pick.card].rowU.xyz ), length( jahCards[pick.card].rowV.xyz ) ), 1e-6 ) *
							   float( max( jahCards[pick.card].atlas.z, 1u ) ) );
	// THE VIEW TERM (jah_card_view.glsl): the stored normal in the card's own
	// frame (u, v, the outward axis — the relight's decode), the roughness
	// through fork 16d8e29d4 (was 0043)'s range (the relight's).
	// (the card's frame read member by member: never the whole record, whose lamp table is 48 words)
	const vec3 axis = jahCards[pick.card].axis.xyz;
	const vec4 albedo = JAH_CARD_ALBEDO( pick.texel );
	const vec4 normal = JAH_CARD_NORMAL( pick.texel );
	const vec3 nV = normal.xyz * 2.0 - 1.0;
	const vec3 Nstored = normalize( normalize( jahCards[pick.card].rowU.xyz ) * nV.x +
									normalize( jahCards[pick.card].rowV.xyz ) * nV.y + axis * nV.z );
	// THE CARD'S PLANE, as the relight takes it (JahCardLight_cs.glsl): a stored
	// normal within the 8-bit format's quantum of the card's axis (0 decodes to
	// -0.0039, 0.32 degrees off) IS the plane — at a grazing N.V that tilt alone
	// moved the view term 0.9 % (measured, PHOTON-CARDS-5).
	const vec3 N = dot( Nstored, axis ) > 0.99985 ? axis : Nstored;
	const float alpha = JAH_CARD_SHADOW_ROUGH( pick.texel ).y / 1.001001 + 0.001;
	const float r = sqrt( max( alpha, 0.0 ) );
	// THE INDIRECT LAYER (ENGINE-POLISH-PHOTON-1 stage 3) holds the diffuse half where the channel has a
	// diffuse albedo and the specular lobe's share where it has none (JahCardLight_cs.glsl's cache): the
	// diffuse half is the layer where kD > 0, else 0. The EMISSIVE binding is the relight's FLAT layer
	// (the emissive and the specular lobe's re-emission), added outside the diffuse view restore.
	const vec3 stored = JAH_CARD_INDIRECT( pick.texel );
	const vec4 spec = JAH_CARD_SPECULAR( pick.texel );
	// THE LOBE'S INDIRECT SHARE, LEFT OUT WHERE THE READER TRACES THE LOBE ITSELF (C2: the traced lobe replaces the
	// integral): where kD = 0 the cached texel IS that share; where kD > 0 it is the cached diffuse half times the lobes'
	// ratio ( F0 A-bar + w B-bar ) / ( kD pi ( 1 - Es-bar ) ), the relight's own recovery. Cut from the radiance and the flat term
	// alike, so the direct half is untouched. (The movers' gate's half of this cut is deleted: PHOTON-7 8A A3.)
	// (A NEAR-MIRROR's texel holds no lobe share - JahCardLight_cs.glsl, PHOTON-7 11-2 (7): nothing to cut. The lights'
	// lobe below is not a cache: it is evaluated toward this ray, a near-mirror's glint included.)
	// (jah_card_view.glsl jahCardReadView - gi.card_law drives the same text)
	const bool cut = jahHitTracedLobe && alpha > kJahCardNearMirrorAlpha && spec.w > 0.0;
	// THE LIGHTS' SPECULAR LOBE TOWARD THIS RAY (PHOTON-3 stage 2): where the relight re-emitted the lobe's
	// integral the same way to every direction, the read evaluates BRDF_Default's own lobe toward viewDir for
	// every light it knows, E mu vis f_s( L, V ) with the texel's F0 and w (jahCardLightsLobe) - exact per light,
	// the sun's visibility the texel's own (the SunVis layer). Its V-integral is what the store re-emits: the
	// energy is unchanged, the direction is the surface's.
	const vec3 V = normalize( viewDir );
	// THE TABLE ON EVERY READ (MATERIAL-ENERGY-1 stage 4): the coupled lobe's view factor at this ray's N.V
	const vec4 lobeAB = jahCardLobe( clamp( dot( N, V ), 0.0, 1.0 ), r );
	vec3 lobe = vec3( 0.0 );
	if( spec.w > 0.0 )
		lobe = jahCardLightsLobe( hitPos, N, V, r, spec.www * 0.04 + spec.xyz * 0.96, spec.w, JAH_CARD_SUN_VIS( pick.texel ),
								  JAH_CARD_LAMP_BITS( pick.texel ), pick.card );
	vec3 cutLobe;
	const vec3 viewed = jahCardReadView( JAH_CARD_RADIANCE( pick.texel ), stored, JAH_CARD_FLAT( pick.texel ),
										 albedo.xyz, spec, alpha, lobeAB, cut, kJahCardNearMirrorAlpha, cutLobe );
	jahCardPickCut = cutLobe;
	jahCardPickFlat = max( JAH_CARD_FLAT( pick.texel ) - cutLobe, vec3( 0.0 ) );
	// THE BOUNCE's HAND-OUT (above jahCardRadiance): jahCardReadView's own terms - the table's Es at N.V and its mean, the
	// lobe's share by the same function and the same condition - read again here, its value unchanged
	{
		const vec3 specF0 = spec.www * 0.04 + spec.xyz * 0.96;
		const vec3 esBar = jahCardEs( lobeAB.zw, specF0, spec.w ), esV = jahCardEs( lobeAB.xy, specF0, spec.w );
		const bvec3 hasDiffuse = greaterThan( albedo.xyz, vec3( 0.0 ) );
		jahCardPickAlbedo = albedo.xyz * 3.141592654;
		jahCardPickBounceD = mix( vec3( 0.0 ), stored, hasDiffuse ) *
							 jahCoupledDiffuse( vec3( 1.0 ), vec3( 1.0 ) - esV, vec3( 1.0 ) - esBar );
		jahCardPickBounceS = !cut && alpha > kJahCardNearMirrorAlpha && spec.w > 0.0
								 ? jahCardLobeShare( stored, albedo.xyz * 3.141592654 * ( vec3( 1.0 ) - esBar ), esBar, hasDiffuse ) *
									   esV / max( esBar, vec3( 1e-12 ) )
								 : vec3( 0.0 );
	}
	return viewed + lobe;
}

/// ONE LAMP's LOBE AT A CARD HIT (PHOTON-7 11-2 (8)): the part of jahCardRadiance's lights' lobe that lamp `lamp` (its
/// index in the light table) sends toward viewDir - the image draw's component, read by the same function on both of
/// its strategies. 0 where no lit card answers the hit (the store's other routes are not this component).
vec3 jahCardLampLobe( uint slot, vec3 hitPos, vec3 facingDir, vec3 viewDir, uint lamp )
{
	const JahCardPick pick = jahCardPick( slot, hitPos, facingDir );
	if( !( pick.ok && pick.lit ) )
		return vec3( 0.0 );
	const vec4 spec = JAH_CARD_SPECULAR( pick.texel );
	if( !( spec.w > 0.0 ) )
		return vec3( 0.0 );
	const vec3 axis = jahCards[pick.card].axis.xyz;
	const vec4 normal = JAH_CARD_NORMAL( pick.texel );
	const vec3 nV = normal.xyz * 2.0 - 1.0;
	const vec3 Nstored = normalize( normalize( jahCards[pick.card].rowU.xyz ) * nV.x +
									normalize( jahCards[pick.card].rowV.xyz ) * nV.y + axis * nV.z );
	const vec3 N = dot( Nstored, axis ) > 0.99985 ? axis : Nstored;
	const float alpha = JAH_CARD_SHADOW_ROUGH( pick.texel ).y / 1.001001 + 0.001;
	const float r = sqrt( max( alpha, 0.0 ) );
	const int was = jahLampOnly;
	jahLampOnly = int( lamp );
	const vec3 lobe = jahCardLightsLobe( hitPos, N, normalize( viewDir ), r, spec.www * 0.04 + spec.xyz * 0.96, spec.w,
										 JAH_CARD_SUN_VIS( pick.texel ), JAH_CARD_LAMP_BITS( pick.texel ), pick.card );
	jahLampOnly = was;
	return lobe;
}

#endif   // JAH_RQ_CARD_GLSL

