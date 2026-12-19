// JAH_NOT_ESTIMATE( a helper: the reflection history's count, its variance's fold and its published error )
// THE REFLECTION's CAPPED RUNNING MEAN (Lumen's temporal history: rq_reflect_temporal.comp's blend) and ITS OWN ERROR
// (PHOTON-S2 (a), SPECS/PHOTON_S2_DESIGN.md: the reflection publishes its error). One text for the pass and for the CPU
// row engine.ema_se_law, which reads these functions BY EXPRESSION and runs their recurrence in double precision.
//
// THE RECURRENCE: a texel's count N = min( N_hist c + 1, MaxFrames ) (c the confidence), the blend b = 1 / N, the mean
// m' = m + b ( x - m ) (rq_reflect_temporal.comp, a mix) and the variance of the samples' luma, centred about the kept
// mean: v' = ( 1 - b ) ( v + b ( x - m )^2 ) - the exponential mean's exact identity.
// ITS ERROR AT THE CAP (a constant b = 1 / N, a stationary stream of variance sigma^2): the mean's variance is
// b sigma^2 / ( 2 - b ) = sigma^2 / ( 2N - 1 ); the stored v is NOT sigma^2 - its expectation solves
// E[v] = ( 1 - b ) ( E[v] + b E[ ( x - m )^2 ] ), E[ ( x - m )^2 ] = sigma^2 + Var( m ) = 2 sigma^2 / ( 2 - b ) (x is
// independent of the mean it folds into): E[v] = 2 ( 1 - b ) / ( 2 - b ) sigma^2 = 2 ( N - 1 ) / ( 2N - 1 ) sigma^2. So v / ( 2 ( N - 1 ) ) is
// the UNBIASED estimate of the mean's variance sigma^2 / ( 2N - 1 ); v / ( 2N - 1 ) is low by 2 ( N - 1 ) / ( 2N - 1 )
// (0.957 at N 12, 0.667 at N 2). At N = 1 the fold takes the sample whole and v is 0: the cap of a lobe whose draw is
// deterministic (a sharp mirror's centre ray, jahReflectMaxFrames), whose error is 0.
#ifndef JAH_REFLECT_EMA_GLSL
#define JAH_REFLECT_EMA_GLSL

/// THE COUNT after this frame's sample: the history's count weighed by its confidence, plus the sample, to the cap.
float jahReflectFrames( float histN, float confidence, float maxFrames )
{
	return min( histN * confidence + 1.0, maxFrames );
}
/// THE VARIANCE's FOLD at the blend b: x the sample's luma, kept the history's (the clamped history's) luma.
float jahReflectVarFold( float histVar, float x, float kept, float blend )
{
	return ( 1.0 - blend ) * ( histVar + blend * ( x - kept ) * ( x - kept ) );
}
/// THE MEAN's STANDARD ERROR, SQUARED, of a history AT ITS CAP N (its variance v): v / ( 2 ( N - 1 ) ), unbiased; 0 at N <= 1.
float jahReflectSe2( float var, float N )
{
	return N > 1.0 ? var / ( 2.0 * ( N - 1.0 ) ) : 0.0;
}

#endif
