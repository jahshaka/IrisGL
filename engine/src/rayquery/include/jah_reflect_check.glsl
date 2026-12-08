// THE REST'S CHECKPOINT CLOCK (REFLECT-ESTIMATOR-1 stage 6: the stop on the texel's own stream, the lead's ruling P1 with
// L1's GLOBAL CHECKPOINT) - one text for the trace, the temporal pass and the filter.
//
// A texel's rest is judged only at FIXED SAMPLE CHECKPOINTS, the multiples of kReflectCheckSamples, and every texel of
// the view at the same one: T, the checkpoint every texel still converging folds up to and never past (the trace's
// batch and the frame's own sample end at it; a texel standing at T is PAUSED: it traces nothing). The temporal pass
// counts, after its fold, the texels still converging (LIVE) and those of them short of T (LAG). On a frame that leaves
// LAG 0 and LIVE > 0 the filter measures the stop's share with every value its kernel reads at T (a stopped texel's
// mean is final), the next frame's trace takes every converging texel's decision at T on it (rq_reflect.comp, THE
// STOP), and T moves on by kReflectCheckSamples. So the samples a texel holds when it stops, and its held mean, are a
// function of the sample streams and of the share's sequence, never of the frame a sample or an event came on.
// DEADLOCK-FREE BY CONSTRUCTION (L1): a texel short of T traces toward it every frame it gets a sample, a stopped texel
// is never waited for, and a RESUMED texel restarts at v 0 and catches up to T before T moves (its first decision is
// at T). A rest's restart (its first frame) and THE RELEASE (knobs2.z) start the clock again at the first checkpoint.
// THE RECORD (the compact list's header, binding 52; the includer declares compactWords): words kCheckClockWord + 3h
// + { 0, 1, 2 } = T, LAG, LIVE, written in the frame of half h (the list's halves alternate every traced frame,
// p.compact.x) and read in the next - T by the temporal pass's first invocation, LAG and LIVE by its atomics (the host
// zeroes this half's two before the trace).
#ifndef JAH_REFLECT_CHECK_GLSL
#define JAH_REFLECT_CHECK_GLSL

/// THE CHECKPOINTS' SPACING in samples: OgreRayQuery.cpp kReflectRestRaysCap, the most a texel folds in a frame - so a
/// frame crosses at most one checkpoint.
const uint kReflectCheckSamples = 64u;
const uint kCheckClockWord = 12u;

uint jahCheckWord( uint listHalf, uint i ) { return kCheckClockWord + 3u * listHalf + i; }
/// The clock starts again: a rest's first frame (and every frame off rest) and the release.
bool jahCheckRestart() { return p.knobs2.x < 1.5 || p.knobs2.z > 0.5; }
/// The clock runs (THE REFERENCE arm, rest.y, traces its 4,096 samples with no checkpoint and no stop).
bool jahCheckOn() { return p.rest.y < 0.5; }
/// THIS FRAME TAKES THE DECISIONS at last frame's T: every texel still converging stood at it, and one did.
bool jahCheckDecides()
{
	const uint g = ( uint( p.compact.x ) & 1u ) ^ 1u;
	return jahCheckOn() && !jahCheckRestart() && compactWords[jahCheckWord( g, 1u )] == 0u &&
		   compactWords[jahCheckWord( g, 2u )] > 0u;
}
/// LAST FRAME'S T (the first checkpoint on a restart).
uint jahCheckLast()
{
	const uint g = ( uint( p.compact.x ) & 1u ) ^ 1u;
	return jahCheckRestart() ? kReflectCheckSamples : max( compactWords[jahCheckWord( g, 0u )], kReflectCheckSamples );
}
/// THIS FRAME'S T: last frame's, moved on by one checkpoint where this frame decides at it.
uint jahCheckTarget()
{
	if( !jahCheckOn() )
		return 0xFFFFFFFFu;
	const uint last = jahCheckLast();
	return jahCheckDecides() ? last + kReflectCheckSamples : last;
}

#endif
