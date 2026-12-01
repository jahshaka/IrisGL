// THE CARD READ'S FOUR BINDINGS (PHOTON-CARDS-2), declared once for the two
// jobs that read cards through jah_rq_card.glsl — the reflection trace
// (rq_reflect.comp) and gi.card_read_parity's harness (rq_card_parity.comp) —
// at consecutive bindings of set 0 from JAH_CARD_BINDING_BASE, which the caller
// defines first. The host binds SurfaceCache's two tables and its Depth and
// Radiance layers there (OgreRayQuery.cpp), or stand-ins with zero slots when
// the scene holds no cache.
//
// THE VIEW TERM'S SEVEN (PHOTON-CARDS-5, jah_card_view.glsl) at consecutive
// bindings from JAH_CARD_VIEW_BINDING_BASE, which the caller also defines (each
// job appends them after its own last binding): the Indirect (the cached
// diffuse half, or the lobe's share where kD = 0), Flat (the emissive and the specular lobe's re-emission, at the
// emissive's binding - ENGINE-POLISH-PHOTON-1 stage 3), ShadowRough, Albedo and
// Normal layers, the Specular layer (F0 and kS: the movers' gate cuts the
// lobe's indirect share with it, the lights' lobe reads them) and the SunVis layer (the
// sun's visibility the read's specular lobe of the sun takes, PHOTON-3), in
// SurfaceCache::viewLayers' order.
//
// THE INSTANCE TABLE CARRIES THE READERS' DEMAND (PHOTON-7 stage 5, 5-2: residency by what the readers read), after
// its JAH_CARD_SLOTS entries, in uvec4 entries (SurfaceCache::syncBuffers writes the head, the readers the rest):
//   [S]       ( the frame's stamp, the count flag, the reflection's rest index, the gather's ) - the host's, uploaded
//             every frame (an index: the reader's rest frames + 1, 1 while it does not rest, 0 stale or past 32);
//   [S + 1]   the hit counts while the flag is set: ( reflection carded, uncarded, gather carded, uncarded );
//   [S + 2 .. S + 2 + 8192)   per ATLAS CELL (16 texels a side, y x 128 + x) and PER READER (word 2 x cell + reader):
//                             the stamp of the last frame that reader read the card whose corner is that cell;
//   [S + 8194 .. S + 8194 + 4S)   per ITEM SLOT, per reader, per face bucket (the hit's facing axis and its sign:
//                             word 16 x slot + 8 x reader + bucket): the stamp of the last frame a hit there - the
//                             faces the readers want (the admission, the window's offers). Per reader because a reader
//                             at REST (the reflection held, the gather held) reads nothing: what it read stays wanted on
//                             its own clock;
//   [S + 8194 + 4S .. + 4S)   per ITEM SLOT, per reader, per face bucket (word 16 x slot + 8 x reader + bucket), the HITS on that face
//                             while the count flag is set - every read, its card's or none's (cumulative: the measuring
//                             arm cards.demandCount - a row's read rate per face, the settle law's lambda);
//   [S + 8194 + 8S .. + 6S)   per READER, per ITEM SLOT, per face bucket (entry 3 x ( reader x S + slot ) + bucket / 2,
//                             its pair (x, y) or (z, w)): THE REST INDEX MASK, the decision's rank (HISTORY-1 stage 3) -
//                             the epoch (the cache frame of the rest's index 1) and bit index - 1 of each index a hit
//                             marked the face at (the gather's from its rest span alone, JAH_CARD_FACE_GATE): jahCardRestIndex.
// AFTER THE DEMAND REGION, THE PICK's FACE INDEX (GT1-CARDINDEX; the host's, written with the table: SurfaceCache::syncBuffers,
// CardFaceIndex.h): one ORDER word a card position (4 an entry; the card table's ceiling) - the instance's cards bucket by
// bucket, as card indices - then a RECORD of 9 entries an indexed instance, at its slot entry's z: entries 0-2 the six
// buckets' ( first order WORD, count ) pairs, entries 3-8 their cones ( c.xyz, w ) as float bits (jahCardPick).
// A reader defines JAH_CARD_DEMAND (its index: 0 the reflection, 1 the gather) before including jah_rq_card.glsl;
// the parity harness does not, and writes nothing.
//
// Include this file, then define JAH_CARD_SLOTS / JAH_CARD_RECORDS, then
// include jah_rq_card.glsl.

#ifndef JAH_RQ_CARD_BINDINGS_GLSL
#define JAH_RQ_CARD_BINDINGS_GLSL

#ifndef JAH_CARD_BINDING_BASE
#error "define JAH_CARD_BINDING_BASE before including jah_rq_card_bindings.glsl"
#endif
#ifndef JAH_CARD_VIEW_BINDING_BASE
#error "define JAH_CARD_VIEW_BINDING_BASE before including jah_rq_card_bindings.glsl"
#endif

#include "jah_card_sunvis.glsl"

struct JahCardRecordGpu
{
	vec4 rowU;
	vec4 rowV;
	vec4 rowD;
	vec4 axis;
	uvec4 atlas;
	// THE CARD'S LAMP TABLE (PHOTON-7 stage 5, 5-3; 48 since 10-4 R9): world lamp ids, bit j of a texel's lamp mask
	// lamp j's visibility (jah_card_sunvis.glsl)
	uvec4 lamps[12];
};
layout( std430, set = 0, binding = JAH_CARD_BINDING_BASE ) readonly buffer JahCardTable
{
	JahCardRecordGpu jahCards[];
};
layout( std430, set = 0, binding = JAH_CARD_BINDING_BASE + 1 ) buffer JahCardInstances
{
	uvec4 jahCardInstances[];
};
layout( set = 0, binding = JAH_CARD_BINDING_BASE + 2 ) uniform sampler2D jahCardDepthLayer;
layout( set = 0, binding = JAH_CARD_BINDING_BASE + 3 ) uniform sampler2D jahCardRadianceLayer;

#define JAH_CARD_INSTANCE( slot ) jahCardInstances[slot]
#define JAH_CARD_INDEX( e ) jahCardInstances[e]
#define JAH_CARD_DEPTH( t ) texelFetch( jahCardDepthLayer, t, 0 ).x
#define JAH_CARD_RADIANCE( t ) texelFetch( jahCardRadianceLayer, t, 0 ).xyz

layout( set = 0, binding = JAH_CARD_VIEW_BINDING_BASE ) uniform sampler2D jahCardIndirectLayer;
layout( set = 0, binding = JAH_CARD_VIEW_BINDING_BASE + 1 ) uniform sampler2D jahCardEmissiveLayer;
layout( set = 0, binding = JAH_CARD_VIEW_BINDING_BASE + 2 ) uniform sampler2D jahCardShadowRoughLayer;
layout( set = 0, binding = JAH_CARD_VIEW_BINDING_BASE + 3 ) uniform sampler2D jahCardAlbedoLayer;
layout( set = 0, binding = JAH_CARD_VIEW_BINDING_BASE + 4 ) uniform sampler2D jahCardNormalLayer;
#define JAH_CARD_INDIRECT( t ) texelFetch( jahCardIndirectLayer, t, 0 ).xyz
#define JAH_CARD_FLAT( t ) texelFetch( jahCardEmissiveLayer, t, 0 )   // (the Flat layer: rgb the term, a its open fraction)
#define JAH_CARD_SHADOW_ROUGH( t ) texelFetch( jahCardShadowRoughLayer, t, 0 ).xy
#define JAH_CARD_ALBEDO( t ) texelFetch( jahCardAlbedoLayer, t, 0 )
#define JAH_CARD_NORMAL( t ) texelFetch( jahCardNormalLayer, t, 0 )
// THE SPECULAR LAYER (ENGINE-POLISH-PHOTON-1): F0 and kS in the store's encoding, the sixth.
layout( set = 0, binding = JAH_CARD_VIEW_BINDING_BASE + 5 ) uniform sampler2D jahCardSpecularLayer;
#define JAH_CARD_SPECULAR( t ) texelFetch( jahCardSpecularLayer, t, 0 )
// THE SUN'S VISIBILITY AT THE TEXEL (PHOTON-3 stage 2), the seventh: the still world's traced term times the
// movers' and the cloud sheet's, as the relight shaded the texel (R8) - the weight of the read's sun lobe.
layout( set = 0, binding = JAH_CARD_VIEW_BINDING_BASE + 6 ) uniform usampler2D jahCardSunVisLayer;
#define JAH_CARD_SUN_VIS( t ) jahSunVisSun( texelFetch( jahCardSunVisLayer, t, 0 ) )
// ...and THE LAMPS' (PHOTON-7 stage 5, 5-3; rq_card_movers.comp): the 48-bit mask, bit j the traced visibility of lamp j
// of the card's lamp table (JahCardRecordGpu::lamps), and the fractional lamps (the area lights and the lamps past the
// table, weighted by their shares of the texel's direct luminance) - the texel whole, jah_card_sunvis.glsl decodes it.
#define JAH_CARD_LAMP_BITS( t ) texelFetch( jahCardSunVisLayer, t, 0 )

#endif   // JAH_RQ_CARD_BINDINGS_GLSL
