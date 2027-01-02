// THE REFLECTION's CAPPED RUNNING MEAN (Lumen's temporal history: rq_reflect_temporal.comp's blend) and ITS OWN ERROR
// (PHOTON-S2 (a), SPECS/PHOTON_S2_DESIGN.md: the reflection publishes its error). One text for the pass and for the CPU
// row engine.ema_se_law, which COMPILES this file (float as double) and runs its recurrence: so the text stays plain
// scalar GLSL a C++ compiler reads too (min, the arithmetic, no vector type).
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
/// THE MEAN's STANDARD ERROR, SQUARED, of a history of count n under its cap N (its variance v) - ONE law for the view's
/// published error and the per-texel instrument (PHOTON-S2 (b), the lead's ruling): AT THE CAP (n >= N, the constant
/// blend 1 / N) v / ( 2 ( N - 1 ) ), unbiased (the derivation above); UNDER IT (1 < n < N, the blend 1 / n: the plain
/// mean of the last n samples, v their population variance, E[v] = ( n - 1 ) / n sigma^2, the mean's variance
/// sigma^2 / n) v / ( n - 1 ), unbiased; 0 at n <= 1 (one sample, or the deterministic lobe).
/// APPROXIMATE between the two regimes (exact expectations, spikes/photon-s2b/REPORT.md): a count SHORTENED by its
/// confidence (n = N_hist c + 1 < N) keeps an exponential history whose weights are not a plain mean's - it falls in
/// the under-cap regime and its SE^2 reads high, up to 3.5x (c = 1/4 from a capped history; 2.0-3.5x for c in
/// [0.1, 0.9]), easing as it ramps; and a texel that has JUST REACHED its cap still holds a plain mean's weights - the
/// cap's form reads low, 0.5x on its first capped frame, within 10 % from 2N frames, within 1 % from ~3N.
float jahReflectSe2( float var, float n, float N )
{
	if( n <= 1.0 )
		return 0.0;
	return n >= N ? var / ( 2.0 * ( n - 1.0 ) ) : var / ( n - 1.0 );
}
/// IS THAT ERROR KNOWN: one sample of a lobe that draws says nothing of its own error (the 0 above is not one); a mirror, its cap
/// 1, draws nothing and its 0 is true.
bool jahReflectSeKnown( float n, float N )
{
	return n > 1.0 || N <= 1.0;
}

#endif
