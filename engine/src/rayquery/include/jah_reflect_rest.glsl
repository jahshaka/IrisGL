// JAH_ESTIMATE( pixel.specular, reflection_rest ) its rest per texel
// THE REFLECTION'S REST, PER TEXEL (the settle rebuild, SPECS/team/architect/DECISION-settle-rebuild.md section 1, sub-step
// A) - one text for the trace, the temporal pass, the write-back, the filter and the break's compose pass.
//
// ONE ACCUMULATOR A TEXEL. At rest the half the trace reads (`historyPrev`) is frozen and the other (`historyCur`) holds
// the accumulator: rgb = its mean (linear, the image's), w = the second moment of its samples' denoiser-space luma. The
// counts are the state texel's (jah_reflect_state.glsl): N_mov = the moving history's count, the frozen half's state; v
// = the rest samples folded since the texel's inputs last changed (a frame that gave the texel no sample adds none).
// THE SEED: before its first rest sample the accumulator IS the moving history H - its mean, its second moment (H's
// alpha is a CENTRED variance: plus its own luma squared) - and from that sample on the frozen half holds the stores'
// residual (below): H is consumed into the seed, never composed.
// THE WINDOW: sample v + 1 folds in with the blend 1 / W, W = max( N_mov, 1 + v / 2 ). At v = 0 that is the moving
// estimator's own blend 1 / N_mov (stopping cannot step: moving, stereo and the first still frame are one recurrence);
// once 1 + v / 2 passes N_mov the window grows, its weights linear in the sample's index (w_i = 2 i / ( v ( v + 1 ) )),
// so what was folded before sample v0 keeps the weight v0 ( v0 + 1 ) / ( v ( v + 1 ) ) ~ ( v0 / v )^2: an input that
// was still converging is FORGOTTEN quadratically (a cumulative mean kept it at v0 / v). The price: n_eff =
// 3 v ( v + 1 ) / ( 2 ( 2 v + 1 ) ) >= 3 v / 4. THE SHOWN ANSWER IS THE ACCUMULATOR, always (no hand-over, no second
// mean): v = 0 shows H, which is the seed.
// THE ACCUMULATOR IS A MEAN IN THE DENOISER SPACE (Lumen's D( c ) = c / ( 1 + E L / 10 ), the moving mean's space), stored
// as its linear image D^-1( M ) like the moving history. THE STORES ARE ERROR-FED (jahRestFold): what a 16-bit store
// loses of the running mean and of the moment is carried into the next fold, so neither drifts however many samples it
// takes (round to nearest drops an increment under half a unit in the last place, and drops it UNEVENLY: 0.71 codes dark
// at 512 samples, P1).
// THE STOP (the settle rebuild's law 5, sub-step C): the accumulator goes on PER TEXEL, and while the view's stop
// windows are open (knobs2.z: every lower stage settled - no reader's work owed, the gather held; closed, the
// accumulator goes on and the texel's window closes) the texel is SETTLED when its standard error (law 3, jahRestErrorD,
// SE^2 = var x 2 / ( 3 W ) x ( 1 + 1 / ( 2 v ) )) is within ITS BAR - THE SHOWN PIXEL's (the design's addendum 1):
// max( one display code at its own value, 1 % of its mean: jahRestBarD ) x sqrt( n_t ), n_t the trace texels the spatial
// filter averages at least (jah_reflect_draw.glsl jahReflectShownTexels, from the filter's own radius) - held over a
// window of kReflectStopSamples samples, with v at least TWICE the window's first sample (the samples before the window
// then weigh at most v0 ( v0 + 1 ) / ( v ( v + 1 ) ) <= 1 / 4 of the mean); OR it is CAPPED at kReflectRestCap samples
// since its stop window opened (counted every frame, RayQueryStatus::reflectRestCapped; at its stop its SE over its
// bar is published: reflectRestCappedSe / reflectRestStoppedSe). Then the texel STOPS tracing
// (R1) - it takes no sample, so it cannot move by a code - and the view holds when every texel has stopped.
// THE BOUND IN FRAMES: a converging texel takes at least one sample a frame (its batch: up to k, the first that needs a
// record ends it), so every texel has stopped kReflectRestCap frames after the windows opened, plus the active count's
// read-back (kFramesInFlight frames late): T <= T_open + 1,024 + 3 frames (OgreRayQuery.cpp's hold reads it).
#ifndef JAH_REFLECT_REST_GLSL
#define JAH_REFLECT_REST_GLSL

/// THE STOP's SAMPLES (PHOTON-7 8B, B2's (e) attribution - a LAW CONSTANT): a texel stops only when its standard error
/// has stayed within its bar across a window of at least kReflectStopSamples SAMPLES. A stop's confidence is the
/// samples', not the frames': counted in frames, the same lobe stopped at v = 68 at 4
/// samples a frame (32 in its window) and ran on to v = 1,296 at 64 a frame, where one bright sample in ~100 lifted its
/// mean 34 % - the held pictures 9 codes apart (rtreflect.lamp_step_held (e)). S = ln( 1 / delta ) / p, the samples that
/// see an event of probability p with confidence 1 - delta: delta 0.05, p 0.01 (the measured tail) -> S = 300.
/// THE RESIDUAL, named: a tail event of probability p is missed by a fraction delta of such texels - 5 % at p = 0.01,
/// more for rarer paths - which hold a biased mean until a region resumes them: a limit of any standard-error stop.
const float kReflectStopSamples = 300.0;
/// NO DRIFT TERM (B2, measured and ruled OUT): the stop's halves test (the window's first-half mean against its
/// second-half's, apart by K times the SE of their difference) cannot tell a stationary heavy tail from a drift at this
/// window: at one bright sample in ~100, each 150-sample half holds ~1.5 tail events, a Poisson count, and their
/// difference (Skellam) trips the test at K 2 and still at K 4 - the glass's ~660-860 texels restarted their windows and
/// never stopped (held from 828 with the test off). A light still rising must fool S = 300 samples in a row instead.
/// THE CAP (law 5, S_cap): the samples a texel takes after its stop window opened before it stops as it stands, CAPPED.
/// 1,024 meets the 1 % bar for sigma / mean <= 0.277 (n_eff = 3 v / 4 = 768: 0.277 / sqrt( 768 ) = 1 %); above it the
/// residual is read by the published SE. (The state's v field's own ceiling, kJahStateMaxV, caps too: the trace folds
/// nothing past it.)
const uint kReflectRestCap = 1024u;
/// THE REST'S SAMPLE SEQUENCE (commit 8): a rest sample's index is the rest sequence's base (knobs.z at rest) plus the
/// sample's own number v - per SAMPLE, never per frame, so the k samples of a frame's batch and a dropped record's retry
/// are each the sequence's next, and a held answer is a function of the scene and the eye.
/// THE WINDOW (law 1): the divisor sample vPrev + 1 folds in with - the moving count until the grown window passes it.
float jahRestWindow( float vPrev, float Nmov )
{
	return max( Nmov, 1.0 + 0.5 * vPrev );
}
/// THE STANDARD ERROR's FACTOR (law 3): SE^2 = var x this, over v >= 1 samples. In the grown window it is EXACT: the sum
/// of the squared weights 2 ( 2 v + 1 ) / ( 3 v ( v + 1 ) ) = 2 / ( 3 W ) x ( 1 + 1 / ( 2 v ) ), W the last fold's
/// window ( v + 1 ) / 2 (the design's 2 / ( 3 W ) alone is under it by 1 / ( 2 v )); while the window is the moving
/// count it is over the exponential mean's 1 / ( 2 N - 1 ) for N >= 2 (engine.settle_window_law proves both, the seed's
/// own error included, over the state's whole N field).
float jahRestSeFactor( float v, float Nmov )
{
	return 2.0 / ( 3.0 * jahRestWindow( v - 1.0, Nmov ) ) * ( 1.0 + 0.5 / max( v, 1.0 ) );
}

#ifdef JAH_REFLECT_DENOISE_GLSL
/// THE ACCUMULATOR'S RUNNING STATISTICS (the includer has jah_reflect_denoise.glsl and its exposure first, and
/// jah_rq_finite.glsl): the stored mean `M` (linear, the image's) and the moment `m2` (the denoiser-space luma's, the
/// image's), and `res` - what their stores lost (the denoiser-space mean's rgb, the moment's w), carried into the next fold.
struct JahRestStats { vec3 M; float m2; vec4 res; };
/// THE ACCUMULATOR AS ITS HALVES HOLD IT: `Mt` the rest half, `Hr` the frozen half (the moving history H while v = 0 -
/// `hasH`: the texel carried one - then the stores' residual), v the rest samples. At v = 0 it is THE SEED: H's mean and
/// its second moment (its centred variance plus its luma squared), no residual; a texel with no H starts empty (its first
/// fold's window is 1: it takes its first sample whole).
JahRestStats jahRestRead( vec4 Mt, vec4 Hr, bool hasH, float v )
{
	JahRestStats s;
	if( v >= 1.0 )
	{
		s.M = finite3( Mt.xyz ) ? clamp( Mt.xyz, vec3( 0.0 ), vec3( kMaxRadiance ) ) : vec3( 0.0 );
		s.m2 = finite1( Mt.w ) ? Mt.w : 0.0;
		s.res = finite3( Hr.xyz ) && finite1( Hr.w ) ? Hr : vec4( 0.0 );
		return s;
	}
	s.M = hasH ? clamp( Hr.xyz, vec3( 0.0 ), vec3( kMaxRadiance ) ) : vec3( 0.0 );
	const float LH = jahDenoiseLuma( jahToDenoise( s.M ) );
	s.m2 = hasH ? ( finite1( Hr.w ) ? max( Hr.w, 0.0 ) : 0.0 ) + LH * LH : 0.0;
	s.res = vec4( 0.0 );
	return s;
}
/// WHAT A 16-BIT STORE KEEPS OF x, built from the float's bits: the nearest fp16 value (ties to even), as an fp32 the
/// rgba16f store holds exactly - so the store rounds nothing whatever its own rounding, and the residual below carries
/// the whole error. MEASURED (PHOTON-7 stage 6, the reference diagnostic): unpackHalf2x16( packHalf2x16( x ) ) did not
/// reproduce what the store kept - the residual read back ~0 (max 2^-24) and the rest mean drifted DOWN against a
/// 32-bit mean of the same samples, -4.4 / -13.5 / -27.3 % at v 300 / 1,200 / 4,096. x finite, |x| under 65,520 (the
/// callers clamp to kMaxRadiance).
float jahHalf1( float x )
{
	const float a = abs( x );
	if( a < 6.103515625e-05 )   // under fp16's smallest normal (2^-14): its subnormal grid, 2^-24 apart
		return sign( x ) * roundEven( a * 16777216.0 ) * 5.9604644775390625e-08;
	const uint u = floatBitsToUint( a );
	return sign( x ) * uintBitsToFloat( ( u + 0x00000FFFu + ( ( u >> 13u ) & 1u ) ) & 0xFFFFE000u );
}
vec3 jahHalf3( vec3 x ) { return vec3( jahHalf1( x.x ), jahHalf1( x.y ), jahHalf1( x.z ) ); }
/// ONE SAMPLE INTO THE ACCUMULATOR: the running mean and moment, blend 1 / jahRestWindow( vPrev, Nmov ), in the denoiser
/// space - exactly from what the stores hold plus what they lost - and the stores' new values and residual.
void jahRestFold( inout JahRestStats s, vec3 sampleLin, float vPrev, float Nmov )
{
	const vec3 sD = jahToDenoise( clamp( sampleLin, vec3( 0.0 ), vec3( kMaxRadiance ) ) );
	const float sL = jahDenoiseLuma( sD );
	const float W = jahRestWindow( vPrev, Nmov );
	vec3 MD = jahToDenoise( s.M ) + s.res.xyz;
	float q = s.m2 + s.res.w;
	MD += ( sD - MD ) / W;
	q += ( sL * sL - q ) / W;
	MD = max( MD, vec3( 0.0 ) );
	s.M = jahHalf3( clamp( jahFromDenoise( MD ), vec3( 0.0 ), vec3( kMaxRadiance ) ) );
	s.m2 = jahHalf1( max( q, 0.0 ) );
	// (the residual is itself stored in fp16: rounded the same way, so its own store is exact too - its rounding is
	// unbiased, the next order, and not carried)
	s.res = vec4( jahHalf3( MD - jahToDenoise( s.M ) ), jahHalf1( q - s.m2 ) );
}
/// THE ACCUMULATOR'S PER-SAMPLE SPREAD: the variance of its samples' denoiser-space luma (the moment less the mean's
/// square, from the residual-carrying stores: the 16-bit store alone cancels below ~2 % relative noise).
float jahRestVarD( JahRestStats s )
{
	const float LD = jahDenoiseLuma( jahToDenoise( s.M ) + s.res.xyz );
	return max( s.m2 + s.res.w - LD * LD, 0.0 );
}
/// THE ACCUMULATOR'S STANDARD ERROR over v samples (law 3), in the DENOISER space's luma (the spatial filter's sigma at
/// rest); 0 for v < 1.
float jahRestErrorD( JahRestStats s, float v, float Nmov )
{
	if( !( v >= 1.0 ) )
		return 0.0;
	return sqrt( jahRestVarD( s ) * jahRestSeFactor( v, Nmov ) );
}
/// The denoiser space's slope at the mean (dL / dL_D = 1 / ( 1 - E L_D / 10 )^2): a denoiser-space SE to linear luma.
float jahDenoiseSlopeAt( float LD )
{
	const float k = 1.0 - LD * ( JAH_DENOISE_EXPOSURE / kDenoiserTonemapRange );
	return 1.0 / max( k * k, 1e-4 );
}
#ifdef JAH_DISPLAY_LUT
/// THE DISPLAY'S CODE (lever (i)): the host's table (ReflectParams::display, OgreRayQuery.cpp fillDisplaySlope) of
/// d(code) / d(ln x) over the pre-exposed luma x = E L, ln 1e-4 .. ln 100 in 63 steps; below its foot the slope's own
/// d(code) / dx there (the encode's linear segment). A linear luma L's standard error seL in DISPLAY CODES.
const float kDisplayLnMin = -9.210340372;
const float kDisplayLnStep = 0.2192938184;
float jahDisplayLogSlope( float lnx )
{
	const float t = clamp( ( lnx - kDisplayLnMin ) / kDisplayLnStep, 0.0, 63.0 );
	const int i = min( int( t ), 62 );
	return mix( JAH_DISPLAY_LUT( i ), JAH_DISPLAY_LUT( i + 1 ), t - float( i ) );
}
float jahDisplayCodes( float L, float seL )
{
	const float x = JAH_DENOISE_EXPOSURE * max( L, 0.0 );
	const float xMin = exp( kDisplayLnMin );
	// d code / dx = (d code / d ln x) / x, at the table's foot for a value under it
	const float perX = x > xMin ? jahDisplayLogSlope( log( x ) ) / x : JAH_DISPLAY_LUT( 0 ) / xMin;
	return perX * JAH_DENOISE_EXPOSURE * max( seL, 0.0 );
}
/// THE STOP's BAR (law 5), in the DENOISER space's luma (jahRestErrorD's): ONE DISPLAY CODE at the mean's own value, or
/// 1 % of the mean's linear luma, whichever is larger - both carried from linear luma by the denoiser space's slope at
/// the mean (dL / dL_D: an SE_D of 1 / ( codes per unit SE_D ) is one code; 0.01 L / slope is 1 % of L).
float jahRestBarD( vec3 meanLin )
{
	const vec3 m = clamp( meanLin, vec3( 0.0 ), vec3( kMaxRadiance ) );
	const float L = jahDenoiseLuma( m );
	const float slope = jahDenoiseSlopeAt( jahDenoiseLuma( jahToDenoise( m ) ) );
	return max( 1.0 / max( jahDisplayCodes( L, slope ), 1e-12 ), 0.01 * L / slope );
}
#endif   // JAH_DISPLAY_LUT
#endif   // JAH_REFLECT_DENOISE_GLSL

/// A SEGMENT THROUGH AN AXIS BOX (the slab test): origin o, unit direction d, length t.
bool jahSegmentHitsBox( vec3 o, vec3 d, float t, vec3 lo, vec3 hi )
{
	const vec3 inv = 1.0 / mix( d, vec3( 1e-12 ), lessThan( abs( d ), vec3( 1e-12 ) ) );
	const vec3 a = ( lo - o ) * inv, b = ( hi - o ) * inv;
	const vec3 tn = min( a, b ), tf = max( a, b );
	const float t0 = max( max( tn.x, tn.y ), max( tn.z, 0.0 ) );
	const float t1 = min( min( tf.x, tf.y ), min( tf.z, t ) );
	return t0 <= t1;
}

#endif
