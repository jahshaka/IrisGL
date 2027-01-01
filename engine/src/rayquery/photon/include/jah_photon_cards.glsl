// jah_photon_cards.glsl - ONE CARD's VISIT of the cards' bounce, shared by its ray job (rq_photon_cards.comp) and its fold
// (JahPhotonCardFold_cs.glsl). The C++ mirror: SurfaceCache's bounceCards (six vec4s).
#ifndef JAH_PHOTON_CARDS_GLSL
#define JAH_PHOTON_CARDS_GLSL

const uint kPhotonCardRays = 2u;	///< CardSchedule.h kBounceRays
const uint kPhotonCardCap = 32u;	///< CardSchedule.h kCapVisits: the visits a texel's mean holds
const float kPhotonCardCount = 2048.0;	// a texel's stored count stops here: a half float's last exact whole number

/// CardSchedule.h heldVisits: the samples a mean of `visits` visits is worth.
float photonCardHeld( float visits )
{
	const float cap = float( kPhotonCardCap ), rest = 1.0 / ( 2.0 * cap - 1.0 );
	return visits <= cap ? visits : 1.0 / ( rest + ( 1.0 / cap - rest ) * pow( 1.0 - 1.0 / cap, 2.0 * ( visits - cap ) ) );
}

struct PhotonCardVisit
{
	vec4 rect;		// the card's corner in the atlas, its side in texels, the captured surface's lift in metres
	vec4 camPos;	// the capture's camera, 1 = the open layer holds this capture's
	vec4 axisU;		// the capture's frame, the window's width and height in w
	vec4 axisV;
	vec4 axisD;		// w: a texel's share of the area the frame visits
	vec4 visit;		// the card's first sample in the samples, the visit's draw (CardSchedule.h nextDraw), 1 = its mean starts again, 2 = and it holds none,
					// 1 = its rays are not turned (the arm cards.fixedDirections)
};

#ifndef JAH_PHOTON_JOB
/// The card's own frame as one word: where it looks from, along what, over which window.
uint photonCardKey( PhotonCardVisit v )
{
	uint k = photonHash( uint( v.rect.z ) );
	k = photonHash( k ^ floatBitsToUint( v.camPos.x ) );
	k = photonHash( k ^ floatBitsToUint( v.camPos.y ) );
	k = photonHash( k ^ floatBitsToUint( v.camPos.z ) );
	k = photonHash( k ^ floatBitsToUint( v.axisD.x ) );
	k = photonHash( k ^ floatBitsToUint( v.axisD.y ) );
	k = photonHash( k ^ floatBitsToUint( v.axisD.z ) );
	k = photonHash( k ^ floatBitsToUint( v.axisU.w ) );
	return photonHash( k ^ floatBitsToUint( v.axisV.w ) );
}
#endif

#endif   // JAH_PHOTON_CARDS_GLSL
