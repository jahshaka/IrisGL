// JAH_ESTIMATE( card.indirect, card_gather ) the world gathers' NEE
// JAH_ESTIMATE( far.radiance, voxel_cascades ) the same NEE
// THE GATHER's NEE: ITS FIXED DRAWS AND ITS WEIGHT (GATHER-TRUTH-1 stage 4; CODING_RULES section 2, the owner and the lead
// 2026-11-30: with fixed draw sets the NEE + BRDF combination is SELF-NORMALISED). One plain-GLSL text for the two world
// cache gathers (jah_gather_trip.glsl includes it: rq_voxel_sides.comp, rq_card_gather.comp), for the reflection's cone
// draw (jah_rq_emitters.glsl jahNeePick) and for its CPU row engine.gather_nee_uniform (tests/support/glsl_as_cpp.h compiles
// this text): no Hlms directive mark anywhere in this file.
//
// THE ESTIMATOR. A texel's gather takes its n fixed cosine rays (jah_ray_set.glsl) and M fixed draws toward the emitter
// table's targets (jahNeePick, by the gather's tight spheres). Every sample carries the BALANCE weight of its direction,
//     w = n p_c / ( n p_c + M p_l ),     p_c = cos / pi (the cosine set's density), p_l the table's light density there,
// and the store is the SELF-NORMALISED sum, sum w L / sum w. Both strategies estimate the same quantity (the cosine-weighted
// mean of the first hit's radiance: the balance terms w L / p_c / n and w L / p_l / M are both L / ( n p_c + M p_l )), and
// sum w over both sets estimates the cosine measure's 1: dividing by it makes a uniform field exact for ANY fixed set
// (the balance-weighted sum of two FIXED sets is a quadrature, not exact there: step 0, spikes/gt1/GT1-LAUNCH24.md:47-51,
// box.fixed +1.3 % at M 8). A sample no target's set holds weighs exactly 1 (p_l 0).
#ifndef JAH_GATHER_NEE_GLSL
#define JAH_GATHER_NEE_GLSL

/// THE DRAWS A TEXEL ADDS (step 0, spikes/m1d/gt1-s4/step0_norm.py; the arm GT1-LAUNCH24.md:76-82): M 8 - the small pair's
/// inner -0.33 % of its share, the base pair's +3.4 %, the uniform field exact; a trip at most 8 more per texel's 16.
const int kJahGatherNeeDraws = 8;

/// DRAW j OF M: a FIXED set (a fixed draw is a function of the surface, never of the frame: a held texel never moves at
/// rest) - the pick and the cone's cos theta at the midpoints ( j + 1/2 ) / M, the azimuth the golden angle's turn
/// (jahRayCosineDir's spiral).
vec3 jahGatherNeeU( int j, int M )
{
	const float u = ( float( j ) + 0.5 ) / float( M );
	return vec3( u, u, fract( float( j ) * 0.38196601 ) );
}

/// THE BALANCE WEIGHT of a sample whose direction lies at cos theta to the gathering normal, the table's light density
/// there `pl`, n cosine rays and M draws: n p_c / ( n p_c + M p_l ); 0 below the surface (no cosine density there).
float jahGatherNeeWeight( float cosTheta, float pl, int n, int M )
{
	const float pc = max( cosTheta, 0.0 ) * 0.31830989;
	return pc > 0.0 ? float( n ) * pc / ( float( n ) * pc + float( M ) * pl ) : 0.0;
}

/// A DIRECTION UNIFORM IN A CONE (the reflection's and the gather's draw, jahNeePick): about `axis` (its frame T, B),
/// cos theta uniform on [ cosMax, 1 ] by uy, the azimuth 2 pi uz.
vec3 jahConeDraw( vec3 axis, vec3 T, vec3 B, float cosMax, float uy, float uz )
{
	const float ct = 1.0 - uy * ( 1.0 - cosMax );
	const float st = sqrt( max( 1.0 - ct * ct, 0.0 ) );
	const float phi = 6.2831853 * uz;
	return normalize( ( cos( phi ) * st ) * T + ( sin( phi ) * st ) * B + ct * axis );
}

#endif   // JAH_GATHER_NEE_GLSL
