// THE GATHER's ERROR PER PROBE, FROM THE FILTER's OWN RAYS (PHOTON-S2 (b), SPECS/PHOTON_S2_DESIGN.md ruling 4 and the
// lead's ruling for (b)). One text for rq_probe_filter.comp and the CPU row engine.ema_se_law, which COMPILES this file
// (float as double): plain scalar GLSL a C++ compiler reads too.
//
// A TEXEL's VARIANCE: the filter's texel is the weighted mean mu = sum a_j s_j / A of its taps - this probe's own ray
// (a = 1) and the neighbours' rays in the same world direction (a = the plane x parallax weight) - with A = sum a,
// A2 = sum a^2. Were the taps independent draws of one variance sigma^2, Var(mu) = sigma^2 A2 / A^2, and the spread
// S = sum a ( s - mu )^2 has E[S] = sigma^2 ( A - A2 / A ) (reliability weights), so S A2 / ( A ( A^2 - A2 ) ) is the
// mean's variance, unbiased; a texel with one tap (A^2 = A2) has no spread to read.
// THE PROBE's: its anchor E = sum w_t mu_t / W (w = cos dOmega, the ratio estimator the filter writes) has the per-frame
// variance sum w^2 Var(mu_t) / W^2 - the texels with no spread carried by the measured ones' share of sum w^2 - and the
// pixel history's capped mean of h frames (rq_probe_integrate.comp, an EMA at 1 / h) the variance of one frame over
// ( 2h - 1 ) (jah_reflect_ema.glsl's law of the mean at the cap). Published RELATIVE: SE / E, albedo-free.
// AN UPPER ESTIMATE: the taps of one direction are the trace's cross-probe strata (stratified, not independent: their
// mean varies less than iid draws) and they leave from neighbouring points (a little spatial variation in the spread):
// both raise the estimate, neither lowers it.
#ifndef JAH_PROBE_ERROR_GLSL
#define JAH_PROBE_ERROR_GLSL

/// THE TAPS' SPREAD S = sum a ( s - mu )^2 from the running sums A = sum a, As = sum a s, As2 = sum a s^2 (never below 0).
float jahTapSpread( float A, float As, float As2 )
{
	return A > 0.0 ? max( As2 - As * As / A, 0.0 ) : 0.0;
}
/// THE TEXEL's VARIANCE (the weighted mean's, reliability weights): S A2 / ( A ( A^2 - A2 ) ); -1 = no spread to read.
float jahTapMeanVar( float A, float A2, float S )
{
	const float d = A * A - A2;
	return ( A > 0.0 && d > 0.0 ) ? S * A2 / ( A * d ) : -1.0;
}
/// THE PROBE's RELATIVE ERROR of its capped history: sqrt( sum w^2 Var / W^2 x ( sum w^2 of all / sum w^2 measured )
/// / ( 2h - 1 ) ) / E. -1 = not published (no texel measured, no weight, or no light: E <= 0).
float jahProbeRelSe( float w2Var, float w2Measured, float w2All, float W, float E, float h )
{
	if( !( W > 0.0 ) || !( w2Measured > 0.0 ) || !( E > 0.0 ) )
		return -1.0;
	const float frameVar = w2Var * ( w2All / w2Measured ) / ( W * W );
	return sqrt( max( frameVar, 0.0 ) / ( 2.0 * max( h, 1.0 ) - 1.0 ) ) / E;
}
/// A SQUARED ERROR AS ITS SUM's WORD: 1/1024ths, at most 16, rounded to one of its two nearest by the pixel's draw in [0, 1). Its
/// mean is the error at any size; rounded to the nearest, an error under 2.2 % (squared, half a step) is a 0 at every pixel.
float jahErrorWord( float se2, float draw )
{
	return floor( min( se2, 16.0 ) * 1024.0 + draw );
}

#endif
