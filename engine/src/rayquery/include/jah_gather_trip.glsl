// JAH_ESTIMATE( card.indirect, card_gather ) the world gathers' trip
// JAH_ESTIMATE( far.radiance, voxel_cascades ) the same trip
// THE WORLD CACHES' GATHER TRIP (GATHER-TRUTH-1 stage 4): the ONE loop body both gathers take - rq_voxel_sides.comp's
// jahSideGatherTlas and rq_card_gather.comp's texel loop: the n fixed cosine rays (jah_ray_set.glsl), then M fixed draws
// toward the emitter table's targets by their tight spheres (jahNeePick, kJahNeeKindGather), every trip weighted by the
// balance heuristic and the answers summed SELF-NORMALISED (jah_gather_nee.glsl THE ESTIMATOR: sum w L / sum w - the
// loop's own sum / taken). A small bright target the 16 cosine rays never meet (the small pair's 0.1 m inner: 1/900 of
// the outer's cosine measure) is the draws'; a large one (a room's emissive wall) gives the draws its share and both sets
// answer it. Includer: jah_ray_set.glsl and jah_rq_emitters.glsl first. No Hlms directive mark anywhere in this file.
#ifndef JAH_GATHER_TRIP_GLSL
#define JAH_GATHER_TRIP_GLSL

/// THE TEXEL's DRAWS: M where the table holds a target of the gather's kind reaching x above N (the walk's W > 0), else
/// 0 - THE EMPTY TABLE: the loop is the cosine set alone and every answer takes today's text (jahGatherTake), so a texel
/// no emissive target reaches gathers bit-equal to the plain set. `W` the walk's total (the cosine rays' density's).
int jahGatherDraws( vec3 x, vec3 N, out float W )
{
	jahNeeWalk( x, N, N, 1.0, N, false, kJahNeeKindGather, W );
	return W > 0.0 && W < 3.0e38 ? kJahGatherNeeDraws : 0;
}

/// TRIP i OF n + M from x about N (`basis` its frame, jahConeBasisWorld): its direction `dir`, its balance weight `w`,
/// and the cone it stands for - the cosine set's own `setTan` / `setSpread` (a bin of 2 pi / n), an NEE draw's a bin of
/// 1 / ( M p_l ) (omega / M for one target): its escape's sky cone `binTan` and its hit's footprint `spread`. False where
/// the trip draws nothing (a draw no target takes; a direction of weight 0).
bool jahGatherTrip( int i, int n, int M, float W, vec3 x, vec3 N, mat3 basis, float setTan, float setSpread, out vec3 dir,
					out float w, out float binTan, out float spread )
{
	w = 1.0;
	binTan = setTan;
	spread = setSpread;
	if( i < n )
	{
		dir = normalize( basis * jahRayCosineDir( i, n ) );
		if( M == 0 )
			return true;
		float Wc;
		const float pl = jahNeeWalk( x, N, N, 1.0, dir, true, kJahNeeKindGather, Wc ) / W;
		w = jahGatherNeeWeight( dot( dir, N ), pl, n, M );
		return w > 0.0;
	}
	const JahNeePick pk = jahNeePick( x, N, N, 1.0, N, false, jahGatherNeeU( i - n, M ), kJahNeeKindGather );
	dir = pk.L;
	if( !pk.ok )
	{
		w = 0.0;
		return false;
	}
	w = jahGatherNeeWeight( dot( dir, N ), pk.pdfL, n, M );
	const float omega = 1.0 / ( float( M ) * pk.pdfL );   // (at most 2 pi / M: binCos >= 1 - 1 / M)
	const float binCos = 1.0 - omega * 0.15915494;
	binTan = sqrt( max( 1.0 - binCos * binCos, 0.0 ) ) / binCos;
	spread = sqrt( omega * 0.31830989 );
	return w > 0.0;
}

/// THE TRIP's ANSWER L INTO THE GATHER's SUM: weighted where the texel draws (M > 0), TODAY's TEXT where it does not.
void jahGatherTake( inout vec3 sum, inout float taken, vec3 L, float w, int M )
{
	if( M > 0 )
	{
		sum += w * L;
		taken += w;
	}
	else
	{
		sum += L;
		taken += 1.0;
	}
}

#endif   // JAH_GATHER_TRIP_GLSL
