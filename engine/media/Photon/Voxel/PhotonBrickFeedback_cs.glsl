@insertpiece( SetCrossPlatformSettings )

// PHOTON-7 stage 4: THE BOUNCES BY FEEDBACK - the per-brick state of the voxel light's one solver
// (PhotonVoxelLighting::feedback*). A cascade's total is never re-solved from its direct term: each frame ONE bounce
// pass (LightVctBounceInject, from the CURRENT total) runs over the ACTIVE 8^3 bricks only, through an indirect
// dispatch these modes size, and a brick STOPS once its last pass moved it by less than (1 - r) / r codes, r its own
// measured contraction (the ratio of its last two moves): the tail of its series is then under one code. A stopped
// brick RESUMES when its direct term changes, when a listed region meets it (the host's boxes), or when the changes
// its gather can see, ACCUMULATED since its stop, would move it by (1 - r) codes - its error with its own series'
// gain 1 / (1 - r) is then a code. A code is 1 % of a voxel's own radiance per channel over the float store's
// absolute floor (Types.h kGiBrickFloor), never the display's: this is a world cache (L1).
//
// THE BUDGET (PHOTON-7 stage 4's hitch fix; GiParams.h GiQualityFacts::lightWorkFrames; FeedbackBudgetLaw.h): the passes a
// frame are a COUNT per tier (the chain's bricks over lightWorkFrames) - every cascade that runs takes its FLOOR first (half
// its share, rounded up, stage 5's read A2): its OLDEST active bricks (fbAgeBin: the light frames each waited active since
// its listing), so the floor alone passes every active brick within ceil( active / floor ) light frames; the rest is a
// POOL spent over the whole chain, its oldest bricks no floor took wherever they are (MATERIAL-SWAP-1 stage 3: HIST's age
// histogram of every cascade, fbChain [1..64], before any selection; the age replaced a rotating cursor). A tie at a cut is
// taken in index order (and at the pool's cut, cascade by cascade, innermost first). An active brick the count does not
// reach is CARRIED (active, no pass, its series untouched; one its injection moved this frame is listed in SELECT's
// carried section for ACCUM). The list stays in index order (ACCUM's sum order) and the choice is a function of the state
// alone (integer bins counted by shared atomics - the same counts in any order - and scans in index order; no subgroup op).
// THE STATE, FB_W = 10 words a brick (x fastest over the cascade's bricks):
//   [0] bit 0 active; bits 1..8 the passes since it was (re)activated (saturating at 255); bit 9 PASSED THIS FRAME (the
//       selection's pick, cleared by POST: an active brick without it was carried); bit 10 CLEARED (PHOTON-7 stage 5,
//       5-4: the shift brought it in, or a whole injection wrote it - its old store words are not this world point's;
//       its first pass measures its move against what a reader read there before, the next cascade out's total: the
//       pass clears it); bit 11 r MEASURED (PHOTON-7 stage 5's read A2: [2] holds a ratio of two real moves, not the prior);
//       bits 13..20 its AGE (MATERIAL-SWAP-1 stage 2): the light frames it was ACTIVE since its last LISTING (saturating
//       at 255) - CLEAR counts it once a light frame for an active brick (stage 3: a stopped brick's age stands, so a
//       resume is not aged by its rest), a listing (SELECT, REGION) zeroes it, every other writer of word 0 carries it (a
//       SHIFT merge the oldest; a slab brick, fresh, 0); the floor's order reads it (fbAgeBin)
//   [1] its last pass's move (relative: the brick mask's word 1, float bits)
//   [2] r, its contraction (float bits; kept over a stop for the resume test): MEASURED, the ratio of its last two moves
//       both above zero (under the write hold a nonzero move is at least a store step), else the last measured value
//       stands; before any measurement, THE OPERATOR'S BOUND - the most the brick's voxels re-emit of what they gather,
//       any channel (the pass's atomicMax at each pass until bit 11): a bounce's gain never exceeds it (the gather returns
//       at most what reaches it), so the prior only resumes a brick earlier and stops it more strictly - passes, never
//       error. Never 0 for a brick that re-emits: 0 set the resume threshold 1 - r to a full code (the deaf brick)
//   [3] the would-move ACCUMULATED since its last listing of an active brick (its PENDING move, MATERIAL-SWAP-1 stage 2),
//       kept over its stop (stage 3: the stop frame's own sources' moves count toward the resume as
//       any later frame's; a PASSED brick's own move is never in it - ACCUM skips it - since the stop's tail bound covers
//       its own series) - in FIXED POINT: FB_ACC_ONE units a code (uint, saturating); [3] and [6] are zeroed by an active
//       brick's listing alone. It
//       decides the resume, so it is an integer sum across the frames' accumulations - exact, and each accumulation's
//       float sum runs over a list in the selection's brick-index order (SELECT), never an atomic's order (a float sum
//       over an atomic's order put a borderline brick's resume on another frame in another process: gi.walk L1/L2).
//   [4] this frame's pass: the most a voxel's total moved, absolute radiance (float bits; atomicMax by the pass)
//   [5] the brick's SENSITIVITY: the most of its voxels' re-emission over their own code, codes per unit of radiance
//       an input moves (float bits; atomicMax by the pass, kept over a stop)
//   [6] the FRACTION of a unit the last accumulation's rounding left (float bits, in units: carried into the next, so
//       the fixed point rounds once a brick and never biases - PHOTON-7 stage 4's read R6)
//   [7] THIS FRAME'S INJECTIONS' move: the most a voxel's total changed by a direct term's delta, absolute radiance (float
//       bits; atomicMax by LightInjection, cleared by CLEAR) - the change a pass's move [4] cannot see (a pass gathers
//       from the total the delta already wrote), read by the cards' accumulation (PHOTON-7 stage 5, JahCardIndirect)
//   [8] this frame's pass's MOVED FLUX and [9] its injections' (PHOTON-7 stage 5: the field slack's cause (b), the
//       largest move spread over the moved box): the sum over the brick's voxels of the move [4] / [7] takes the most of,
//       in FIXED POINT - 1/64 of radiance a voxel, each voxel rounded UP; times a voxel's face a^2 it is the flux the
//       cards' and the field's accumulation bound by (JahCardIndirect_cs.glsl). atomicAdd by the pass / LightInjection
//       (integers: the sum is the same in any order), cleared with [4] (SELECT) / [7] (CLEAR). It cannot overflow: a
//       voxel's move is at most the half store's largest finite value, 65504 = 4192256 units, and a brick's 512 voxels
//       are passed (injected) once a frame - under 2^31. Bit 31 marks a move past that - a non-finite one, OR a finite f32
//       move over 65504 (the move is taken in f32 before the half store: a voxel beside a strong lamp): no flux bound
//       for the brick, its largest move [4] / [7] alone (conservative).
// THE ARGUMENTS, 17 words: [0..2] the bounce's and the copy's groups (8 x the bricks: group y is the brick), [4..6]
// the directional levels' (1 x the bricks), [8] the bricks listed (passed) this frame, [9] the bricks active at the
// selection (passed or carried), [10] the bricks stopped on the operator's bound (r never measured: a door), [11] the
// CARRIED-AND-INJECTED section's length (SELECT: the active bricks the budget carried whose injection moved them this
// frame, listed from the list's END - fbList[numBricks - 1 - j] - for ACCUM alone: their move this frame is their
// injection's [7], which no later pass sees), [12] the
// bricks active after the frame, [13] stops, [14] resumes, [15] the bricks whose pass count saturated (a door, never a
// condition), [16] the stopped bricks an activation met and left stopped - they cannot move (PRE: MATERIAL-SWAP-1 stage 1;
// a door).
// THE CHAIN'S WORDS (U8, the innermost cascade's buffer, bound by every cascade's HIST and SELECT): [0] the pool's
// brick-passes left at its cut bin this frame, [1 + b] the chain's count of the bricks of age b (63: and older) no floor takes
// (HIST).
// THE MODES (fbDims.w): 0 CLEAR (the frame's mask and arguments), 1 PRE (activation), 7 HIST (a cascade's bins outside its
// floor into the chain's histogram: ONE workgroup, after its PRE, before any SELECT), 5 SELECT (the frame's list under the
// budget: ONE workgroup), 2 POST (the stop and resume rules), 3 ACCUM (one source cascade's moves into the
// bricks' would-move), 4 SHIFT (a scroll commit's state moved with the store), 6 REGION (a region rebuild's own passes:
// ONE workgroup - the last pass folded into the frame's injection words, the region's bricks listed). The copy job (jah_brick_copy) copies the
// pass's target back into the total over the listed bricks.

@property( jah_brick_copy )
	layout( vulkan( ogre_u0 ) vk_comma @insertpiece(uav0_pf_type) )
	uniform restrict readonly image3D fbFrom;
	layout( vulkan( ogre_u1 ) vk_comma @insertpiece(uav1_pf_type) )
	uniform restrict writeonly image3D fbTo;
	// (VOXEL-R13 stage 2: both in the half store's layout - the six halves side by side along x; the images take the slots
	// before the list: the job's root layout keeps each kind of UAV contiguous)
	layout( std430, ogre_U2 ) restrict readonly buffer fbListLayout { uint fbList[]; };
@else
	layout( std430, ogre_U0 ) restrict coherent buffer fbStateLayout { uint fbState[]; };
	layout( std430, ogre_U1 ) restrict coherent buffer fbMaskLayout { uint fbMask[]; };
	layout( std430, ogre_U2 ) restrict coherent buffer fbListLayout { uint fbList[]; };
	layout( std430, ogre_U3 ) restrict coherent buffer fbArgsLayout { uint fbArgs[]; };
	layout( std430, ogre_U4 ) restrict readonly buffer fbSrcListLayout { uint fbSrcList[]; };
	layout( std430, ogre_U5 ) restrict readonly buffer fbSrcStateLayout { uint fbSrcState[]; };
	layout( std430, ogre_U6 ) restrict readonly buffer fbSrcArgsLayout { uint fbSrcArgs[]; };
	layout( std430, ogre_U7 ) restrict readonly buffer fbOldStateLayout { uint fbOldState[]; };
	layout( std430, ogre_U8 ) restrict coherent buffer fbChainLayout { uint fbChain[]; };
@end

layout( local_size_x = @value( threads_per_group_x ),
		local_size_y = @value( threads_per_group_y ),
		local_size_z = @value( threads_per_group_z ) ) in;

@property( !jah_brick_copy )
vulkan( layout( ogre_P0 ) uniform Params { )
	// xyz: this cascade's bricks per axis; w: the mode
	uniform uint4 fbDims;
	// x: PRE activates every brick; y: the activation boxes in fbBoxLo / fbBoxHi; w: ACCUM's source is this cascade (its
	// list, state and arguments are the own buffers, not the source's).
	// HIST and SELECT: x the frame's first call of the mode (HIST: the chain's histogram starts at 0; SELECT: the pool's
	// cut is taken), y the chain's POOL (brick-passes), w this cascade's FLOOR
	uniform uint4 fbFlags;
	// PRE: the boxes of bricks [lo, hi) a listed region meets
	uniform uint4 fbBoxLo[16];
	uniform uint4 fbBoxHi[16];
	// ACCUM: this cascade's box corner (world, xyz) and brick (metres, w); the source's; the source's bricks per axis
	// (fbSrcDims.w, HIST, SELECT and ACCUM: the test door gi.feedbackCarriedRoute)
	uniform float4 fbSelf;
	uniform float4 fbSrc;
	uniform uint4 fbSrcDims;
	// SHIFT: the new brick's cells read the old store's cells + fbShift (cells; the commit's shift)
	uniform int4 fbShift;
vulkan( }; )
@end

#define FB_PI 3.14159265358979
// THE RESUME'S FIXED POINT: 2^16 units a code. A code (1 % of the voxel's own radiance over the store's floor) is the
// rule's own unit and the threshold (1 - r) codes is at least 0.001 of one (r <= 0.999), so a unit is 1/65 of the
// finest threshold; an accumulation is FLOORED once a brick with the fraction carried (word 6: unbiased - a term
// rounded up per source brick added a unit a frame per active brick, a resume by age after ~165 frames of activity
// anywhere, PHOTON-7 stage 4's read R6) and the 32-bit sum saturates at 65,536 codes, far past every threshold.
#define FB_ACC_ONE 65536.0

#define FB_RAN 512u
#define FB_CLEARED 1024u
// THE STATE'S WORDS A BRICK (the header's [0] .. [9]; every reader of the state strides by it)
#define FB_W 10u
#define FB_R_MEASURED 2048u
// THE AGE (word 0's bits 13..20) and its unit
#define FB_AGE 0x1FE000u
#define FB_AGE_ONE 8192u
@property( !jah_brick_copy )
// THE SELECTION'S SCRATCH (HIST, SELECT, REGION: one workgroup of 64): the scans' sums (fbScan's; SELECT's last packs two
// counts a word, the low and the high 16 bits - a chunk counts at most 64), the cascade's AGE histogram (fbSScan before the
// chunks) and HIST's POOL histogram (fbSScan2), the floor's and the pool's cuts; REGION's taken count, largest move
// (fbSBudget) and stop (fbSNext).
shared uint fbSScan[64];
shared uint fbSScan2[64];
shared uint fbSTaken;
shared uint fbSCutF;
shared uint fbSTakeF;
shared uint fbSCutP;
shared uint fbSPoolLeft;
shared uint fbSBudget;
shared uint fbSNext;
// (the measuring arm gi.feedbackCursor's: the base's cursor and carried count)
shared uint fbSStart;
shared uint fbSCarry;
@end

uint fbPack( uint3 b ) { return b.x | ( b.y << 10u ) | ( b.z << 20u ); }
uint3 fbUnpack( uint p ) { return uint3( p & 1023u, ( p >> 10u ) & 1023u, p >> 20u ); }
float fbF( uint u ) { return uintBitsToFloat( u ); }
uint fbU( float f ) { return floatBitsToUint( f ); }

@property( !jah_brick_copy )
// A BRICK THE SELECTION MAY LIST: active, and not one its injection moved under the test door gi.feedbackCarriedRoute
bool fbEligible( uint idx )
{
	return ( fbState[FB_W * idx] & 1u ) != 0u && !( fbSrcDims.w != 0u && fbState[FB_W * idx + 7u] != 0u );
}
// THE BRICK's BIN, the floor's and the pool's: its AGE (the light frames it waited active since its last listing), oldest
// highest - the floor takes its cascade's oldest bricks, so it alone passes every active brick within ceil( active /
// floor ) light frames (FeedbackBudgetLaw.h ageBound: at most 2 x lightWorkFrames, under the bins' 63), and the pool the
// chain's oldest among the rest (MATERIAL-SWAP-1 stage 3: by residual it rested later - room_geom's lamp step 16,893
// brick-passes and 39 frames against 14,814 and 35 by age: the pending move's bound re-passed the bricks beside a mover
// while the ones a pass from their stop waited)
uint fbAgeBin( uint idx )
{
	return min( ( fbState[FB_W * idx] & FB_AGE ) >> 13u, 63u );
}
// THE WORKGROUP's INCLUSIVE PREFIX SUM of v in thread order (fbSScan the scratch): (this thread's, the chunk's total).
// Called in uniform control flow by all 64 threads; it waits for every reader of the last scan before writing.
uint2 fbScan( uint v )
{
	const uint lid = gl_LocalInvocationIndex;
	memoryBarrierShared();
	barrier();
	fbSScan[lid] = v;
	memoryBarrierShared();
	barrier();
	for( uint off = 1u; off < 64u; off <<= 1u )
	{
		const uint w = lid >= off ? fbSScan[lid - off] : 0u;
		memoryBarrierShared();
		barrier();
		fbSScan[lid] += w;
		memoryBarrierShared();
		barrier();
	}
	return uint2( fbSScan[lid], fbSScan[63] );
}
// THE CUT of a histogram at `quota` bricks, from the top bin down: (the cut bin, the bricks taken AT it, in index order) -
// every brick above the cut and that many at it; under `quota` bricks in all, bin 0 whole. The cascade's (fbSScan) or the
// chain's (fbChain [1..64]).
uint2 fbCut( bool chain, uint quota )
{
	uint cum = 0u;
	for( uint k = 0u; k < 64u; ++k )
	{
		const uint b = 63u - k;
		const uint h = chain ? fbChain[1u + b] : fbSScan[b];
		if( cum + h >= quota )
			return uint2( b, quota - cum );
		cum += h;
	}
	return uint2( 0u, chain ? fbChain[1u] : fbSScan[0] );
}
@end

void main()
{
@property( jah_brick_copy )
	// THE COPY-BACK: what the pass wrote into its target becomes the half store over the listed bricks (8 groups of 4^3
	// a brick, the brick group y; the texture identities never change) - the six halves of each voxel (VOXEL-R13 stage 2)
	// THE LIST'S LAW (NONDET-1 D, R8-1): the group's row inside the list's buffer, its brick inside the volume's bricks
	// (the half store's size over 8, six halves along x) - a whole group returns, so no store leaves its resource
	if( gl_WorkGroupID.y >= uint( fbList.length() ) )
		return;
	const uint3 brick = fbUnpack( fbList[gl_WorkGroupID.y] );
	const int3 storeSize = imageSize( fbTo );
	const int halfW = storeSize.x / 6;
	if( any( greaterThanEqual( brick, uint3( uint( halfW ), uint( storeSize.y ), uint( storeSize.z ) ) / 8u ) ) )
		return;
	const uint sub = gl_WorkGroupID.x;
	const uint3 cell = brick * 8u + uint3( sub & 1u, ( sub >> 1u ) & 1u, sub >> 2u ) * 4u + gl_LocalInvocationID.xyz;
	for( int k = 0; k < 6; ++k )
	{
		const int3 t = int3( int( cell.x ) + k * halfW, int( cell.y ), int( cell.z ) );
		imageStore( fbTo, t, imageLoad( fbFrom, t ) );
	}
@else
	const uint mode = fbDims.w;
	const uint numBricks = fbDims.x * fbDims.y * fbDims.z;
	const uint i = gl_LocalInvocationIndex + gl_WorkGroupID.x * 64u;
	if( mode == 0u )
	{
		// CLEAR: the frame's brick mask (both words) and the arguments; every ACTIVE brick's AGE counts the light frame.
		if( i == 0u )
		{
			for( uint k = 0u; k < 17u; ++k )
				fbArgs[k] = k == 0u ? 8u : ( ( k == 2u || k == 4u || k == 6u ) ? 1u : 0u );
		}
		if( i < numBricks )
		{
			fbMask[2u * i] = 0u;
			fbMask[2u * i + 1u] = 0u;
			fbState[FB_W * i + 7u] = 0u;
			fbState[FB_W * i + 9u] = 0u;
			const uint w0 = fbState[FB_W * i];
			if( ( w0 & 1u ) != 0u && ( w0 & FB_AGE ) != FB_AGE )
				fbState[FB_W * i] = w0 + FB_AGE_ONE;
		}
		return;
	}
	if( mode == 5u && fbFlags.z != 0u )
	{
		// THE MEASURING ARM gi.feedbackCursor (MATERIAL-SWAP-1 stage 3's ABBA; reverted after it): the base's SELECT - the
		// active bricks in index order from the cursor (fbChain[64 + fbFlags.z]), the first floor + pool of them listed
		const uint lid = gl_LocalInvocationIndex;
		if( lid == 0u )
		{
			if( fbFlags.x != 0u )
				fbChain[0] = fbFlags.y;
			fbSBudget = fbChain[0] + fbFlags.w;
			fbSStart = numBricks > 0u ? fbChain[64u + fbFlags.z] % numBricks : 0u;
			fbSNext = fbSStart;
			fbSTaken = 0u;
			fbSCarry = 0u;
		}
		memoryBarrierShared();
		barrier();
		for( uint base = 0u; base < numBricks; base += 64u )
		{
			const uint taken0 = fbSTaken;
			const uint carry0 = fbSCarry;
			const uint k = base + lid;
			const uint idx = ( fbSStart + k ) % numBricks;
			const bool isActive = k < numBricks && ( fbState[FB_W * idx] & 1u ) != 0u;
			const bool injected = isActive && fbState[FB_W * idx + 7u] != 0u;
			const bool act = isActive && !( fbSrcDims.w != 0u && injected );
			fbSScan[lid] = act ? 1u : 0u;
			memoryBarrierShared();
			barrier();
			for( uint off = 1u; off < 64u; off <<= 1u )
			{
				const uint v = lid >= off ? fbSScan[lid - off] : 0u;
				memoryBarrierShared();
				barrier();
				fbSScan[lid] += v;
				memoryBarrierShared();
				barrier();
			}
			const uint pos = taken0 + fbSScan[lid] - 1u;
			const uint end = min( fbSBudget, taken0 + fbSScan[63] );
			const bool listed = act && pos < end;
			const bool carriedMoved = injected && !listed;
			fbSScan2[lid] = carriedMoved ? 1u : 0u;
			memoryBarrierShared();
			barrier();
			for( uint off = 1u; off < 64u; off <<= 1u )
			{
				const uint v = lid >= off ? fbSScan2[lid - off] : 0u;
				memoryBarrierShared();
				barrier();
				fbSScan2[lid] += v;
				memoryBarrierShared();
				barrier();
			}
			if( carriedMoved )
				fbList[numBricks - 1u - ( carry0 + fbSScan2[lid] - 1u )] =
					fbPack( uint3( idx % fbDims.x, ( idx / fbDims.x ) % fbDims.y, idx / ( fbDims.x * fbDims.y ) ) );
			if( listed )
			{
				fbList[pos] = fbPack( uint3( idx % fbDims.x, ( idx / fbDims.x ) % fbDims.y, idx / ( fbDims.x * fbDims.y ) ) );
				fbState[FB_W * idx] = ( fbState[FB_W * idx] & ~FB_AGE ) | FB_RAN;
				fbState[FB_W * idx + 3u] = 0u;
				fbState[FB_W * idx + 6u] = 0u;
				fbState[FB_W * idx + 4u] = 0u;
				fbState[FB_W * idx + 5u] = 0u;
				fbState[FB_W * idx + 8u] = 0u;
				if( pos + 1u == end )
					fbSNext = ( idx + 1u ) % numBricks;
			}
			memoryBarrierShared();
			barrier();
			if( lid == 0u )
			{
				fbSTaken = end;
				fbSCarry = carry0 + fbSScan2[63];
			}
			memoryBarrierShared();
			barrier();
		}
		if( lid == 0u )
		{
			const uint taken = fbSTaken;
			fbChain[0] = fbSBudget - max( taken, fbFlags.w );
			fbChain[64u + fbFlags.z] = fbSNext;
			fbArgs[1] = taken;
			fbArgs[5] = taken;
			fbArgs[8] = taken;
			fbArgs[11] = fbSCarry;
		}
		return;
	}
	if( mode == 7u || mode == 5u )
	{
		// HIST and SELECT (one workgroup each; THE BUDGET above). Both count this cascade's eligible bricks by AGE (shared
		// atomics: integer counts, the same in any order) and cut its FLOOR (fbFlags.w) from the oldest down, a tie at the
		// cut in index order. HIST then counts the bricks its floor leaves by age into the chain's histogram
		// (fbChain [1..64], a thread a bin, the cascades' HISTs one after another); SELECT, after every HIST of the frame,
		// cuts the chain's POOL (fbFlags.y) from that histogram and lists, in index order, its floor's bricks and the pool's
		// - the pool's cut bin shared over the chain in the selections' order (fbChain[0], set by the frame's first) - each
		// listed brick marked passed (its pass's words cleared for its atomicMax), the rest carried.
		const uint lid = gl_LocalInvocationIndex;
		fbSScan[lid] = 0u;
		fbSScan2[lid] = 0u;
		memoryBarrierShared();
		barrier();
		for( uint idx = lid; idx < numBricks; idx += 64u )
			if( fbEligible( idx ) )
				atomicAdd( fbSScan[fbAgeBin( idx )], 1u );
		memoryBarrierShared();
		barrier();
		if( lid == 0u )
		{
			const uint2 cutF = fbCut( false, fbFlags.w );
			fbSCutF = cutF.x;
			fbSTakeF = cutF.y;
			if( mode == 5u )
			{
				const uint2 cutP = fbCut( true, fbFlags.y );
				fbSCutP = cutP.x;
				if( fbFlags.x != 0u )
					fbChain[0] = cutP.y;
				fbSPoolLeft = fbChain[0];
			}
		}
		memoryBarrierShared();
		barrier();
		const uint binF = fbSCutF, takeF = fbSTakeF;
		const uint binP = mode == 5u ? fbSCutP : 0u, poolLeft = mode == 5u ? fbSPoolLeft : 0u;
		// (the running counts are every thread's own: each adds the same chunk totals)
		uint atF = 0u, atP = 0u, taken = 0u, carry = 0u;
		// EVERY brick is scanned: an active brick the budget carries whose injection moved it this frame ([7]) is listed in
		// the CARRIED section (args [11]) - the stopped bricks' accumulation must see its move this frame or never (stage
		// 4's fix, PHOTON-7 stage 5's read A2 (i)). fbSrcDims.w: the test door gi.feedbackCarriedRoute - such a brick is
		// never listed in the passed section (and ACCUM reads the carried section alone: the carried route the only one).
		for( uint base = 0u; base < numBricks; base += 64u )
		{
			const uint idx = base + lid;
			const bool isActive = idx < numBricks && ( fbState[FB_W * idx] & 1u ) != 0u;
			const bool injected = isActive && fbState[FB_W * idx + 7u] != 0u;
			const bool act = idx < numBricks && fbEligible( idx );
			const uint age = act ? fbAgeBin( idx ) : 0u;
			const bool eqF = act && age == binF;
			const uint2 sF = fbScan( eqF ? 1u : 0u );
			const bool inFloor = act && ( age > binF || ( eqF && atF + sF.x - 1u < takeF ) );
			atF += sF.y;
			if( mode == 7u )
			{
				if( act && !inFloor )
					atomicAdd( fbSScan2[age], 1u );
				continue;
			}
			const bool eqP = act && !inFloor && age == binP;
			const uint2 sP = fbScan( eqP ? 1u : 0u );
			const bool inPool = act && !inFloor && ( age > binP || ( eqP && atP + sP.x - 1u < poolLeft ) );
			atP += sP.y;
			const bool listed = inFloor || inPool;
			const bool carriedMoved = injected && !listed;
			const uint2 sL = fbScan( ( listed ? 1u : 0u ) | ( carriedMoved ? 65536u : 0u ) );
			if( carriedMoved )
				fbList[numBricks - 1u - ( carry + ( sL.x >> 16u ) - 1u )] =
					fbPack( uint3( idx % fbDims.x, ( idx / fbDims.x ) % fbDims.y, idx / ( fbDims.x * fbDims.y ) ) );
			if( listed )
			{
				const uint pos = taken + ( sL.x & 65535u ) - 1u;
				fbList[pos] = fbPack( uint3( idx % fbDims.x, ( idx / fbDims.x ) % fbDims.y, idx / ( fbDims.x * fbDims.y ) ) );
				// (listed: its age and its pending move start again - the pass sees every move made before it)
				fbState[FB_W * idx] = ( fbState[FB_W * idx] & ~FB_AGE ) | FB_RAN;
				fbState[FB_W * idx + 3u] = 0u;
				fbState[FB_W * idx + 6u] = 0u;
				fbState[FB_W * idx + 4u] = 0u;
				fbState[FB_W * idx + 5u] = 0u;
				fbState[FB_W * idx + 8u] = 0u;
			}
			taken += sL.y & 65535u;
			carry += sL.y >> 16u;
		}
		memoryBarrierShared();
		barrier();
		if( mode == 7u )
		{
			fbChain[1u + lid] = ( fbFlags.x != 0u ? 0u : fbChain[1u + lid] ) + fbSScan2[lid];
			return;
		}
		if( lid == 0u )
		{
			// (the pool's bricks taken at its cut bin leave the chain's word: the next selection takes the rest)
			fbChain[0] = poolLeft - min( poolLeft, atP );
			fbArgs[1] = taken;
			fbArgs[5] = taken;
			fbArgs[8] = taken;
			fbArgs[11] = carry;
		}
		return;
	}
	if( mode == 6u )
	{
		// REGION (one workgroup; PHOTON-7 stage 8A, A2): the passes a region rebuild runs over ITS OWN bricks in the frame
		// it re-voxelised them (PhotonVoxelLighting::feedbackRegionPasses) - every brick inside the boxes (fbBoxLo /
		// fbBoxHi, fbFlags.y of them), active or not, in index order. First each one's LAST region pass is FOLDED into the
		// frame's injection words - its move [4] into [7], its moved flux [8] into [9], the larger of each - so the
		// stopped bricks' and the cards' accumulations see the frame's whole change (they read [4] plus [7]: an injection
		// is what a pass outside the frame's own selection is to them). Then, with fbFlags.w, they are LISTED and marked
		// passed, their pass words cleared for the next pass's atomicMax, the arguments set as a selection sets them; the
		// chain's words are not touched (the region's passes are its own, never the frame's count).
		// THE LOOP STOPS AT ITS OWN CONVERGENCE (the lead's ruling (b)): before listing, the last pass's largest move over
		// the region's bricks (the mask's word 1: a voxel's move relative to its own radiance, the pass's atomicMax) is
		// taken; under one code (0.01) the region is converged - nothing is listed now or by any later call this frame
		// (args [7], cleared by CLEAR; fbFlags.z the frame's first call resets it), so the remaining indirect passes run
		// over no brick. Each call that lists counts a pass (args [3]: the passes the region took, read back).
		const uint lid = gl_LocalInvocationIndex;
		if( lid == 0u )
		{
			fbSTaken = 0u;
			fbSBudget = 0u;   // (the last pass's largest move, float bits: the scan's max)
			if( fbFlags.z != 0u )
				fbArgs[7] = 0u;
			fbSNext = fbArgs[7];   // (the stop, shared: a buffer word is not ordered by the shared barrier)
		}
		memoryBarrierShared();
		barrier();
		if( fbFlags.w != 0u && fbFlags.z == 0u )
		{
			for( uint base = 0u; base < numBricks; base += 64u )
			{
				const uint idx = base + lid;
				bool inBox = false;
				if( idx < numBricks )
				{
					const uint3 bb = uint3( idx % fbDims.x, ( idx / fbDims.x ) % fbDims.y, idx / ( fbDims.x * fbDims.y ) );
					// (the boxes' count at its law: the arrays hold 16, NONDET-1 D, R8-3)
					for( uint k = 0u; k < min( fbFlags.y, 16u ) && !inBox; ++k )
						inBox = all( greaterThanEqual( bb, fbBoxLo[k].xyz ) ) && all( lessThan( bb, fbBoxHi[k].xyz ) );
				}
				if( inBox )
					atomicMax( fbSBudget, fbMask[2u * idx + 1u] );   // (positive floats order as their bits)
			}
			memoryBarrierShared();
			barrier();
			if( lid == 0u && !( fbF( fbSBudget ) >= 0.01 ) )
			{
				fbArgs[7] = 1u;
				fbSNext = 1u;
			}
			memoryBarrierShared();
			barrier();
		}
		const bool converged = fbSNext != 0u;
		for( uint base = 0u; base < numBricks; base += 64u )
		{
			const uint taken0 = fbSTaken;
			const uint idx = base + lid;
			bool inBox = false;
			if( idx < numBricks )
			{
				const uint3 bb = uint3( idx % fbDims.x, ( idx / fbDims.x ) % fbDims.y, idx / ( fbDims.x * fbDims.y ) );
				// (the boxes' count at its law: the arrays hold 16, NONDET-1 D, R8-3)
				for( uint k = 0u; k < min( fbFlags.y, 16u ) && !inBox; ++k )
					inBox = all( greaterThanEqual( bb, fbBoxLo[k].xyz ) ) && all( lessThan( bb, fbBoxHi[k].xyz ) );
			}
			if( inBox )
			{
				const uint sw = FB_W * idx;
				fbState[sw + 7u] = fbU( max( fbF( fbState[sw + 7u] ), fbF( fbState[sw + 4u] ) ) );
				fbState[sw + 9u] = max( fbState[sw + 9u], fbState[sw + 8u] );
			}
			fbSScan[lid] = ( inBox && fbFlags.w != 0u && !converged ) ? 1u : 0u;
			memoryBarrierShared();
			barrier();
			for( uint off = 1u; off < 64u; off <<= 1u )
			{
				const uint v = lid >= off ? fbSScan[lid - off] : 0u;
				memoryBarrierShared();
				barrier();
				fbSScan[lid] += v;
				memoryBarrierShared();
				barrier();
			}
			if( inBox && fbFlags.w != 0u && !converged )
			{
				const uint pos = taken0 + fbSScan[lid] - 1u;
				const uint sw = FB_W * idx;
				fbMask[2u * idx + 1u] = 0u;   // (this pass's move, alone: the next call's convergence test reads it)
				fbList[pos] = fbPack( uint3( idx % fbDims.x, ( idx / fbDims.x ) % fbDims.y, idx / ( fbDims.x * fbDims.y ) ) );
				// (listed: its age starts again; an ACTIVE brick's pending move too, as SELECT's - a STOPPED brick keeps its
				// would-move since its stop, which its resume test reads: the stop alone zeroes that, as before)
				const uint w0 = fbState[sw];
				fbState[sw] = ( w0 & ~FB_AGE ) | FB_RAN;
				if( ( w0 & 1u ) != 0u )
				{
					fbState[sw + 3u] = 0u;
					fbState[sw + 6u] = 0u;
				}
				fbState[sw + 4u] = 0u;
				fbState[sw + 5u] = 0u;
				fbState[sw + 8u] = 0u;
			}
			memoryBarrierShared();
			barrier();
			if( lid == 0u )
				fbSTaken = taken0 + fbSScan[63];
			memoryBarrierShared();
			barrier();
		}
		if( lid == 0u && fbFlags.w != 0u )
		{
			const uint taken = fbSTaken;
			fbArgs[1] = taken;
			fbArgs[5] = taken;
			fbArgs[8] = taken;
			fbArgs[11] = 0u;
			if( taken > 0u )
				fbArgs[3] += 1u;
		}
		return;
	}
	if( i >= numBricks )
		return;
	const uint3 b = uint3( i % fbDims.x, ( i / fbDims.x ) % fbDims.y, i / ( fbDims.x * fbDims.y ) );
	const uint s = FB_W * i;
	uint flags = fbState[s];
	if( mode == 1u )
	{
		// PRE: a brick whose direct term changed this frame (the mask's word 0, the store's own bits compared), or that a
		// listed region meets, or every brick, (re)starts: its contraction is measured again from its next two passes.
		// The active bricks are counted; SELECT lists the ones the budget passes.
		// NEVER WAKE A BRICK THAT CANNOT MOVE (MATERIAL-SWAP-1 stage 1): a region or a whole activation starts a brick only
		// if it re-emits - a brick whose last pass found no voxel re-emitting (word 5, the sensitivity, 0) writes its direct
		// term alone, which its injection already wrote into the total (a change of it is the mask's word 0, which still
		// starts it): a pass would move it by nothing, and its share of the budget went to bricks that can move. Word 5 is
		// a PASS's only when no listing since cleared it unanswered (bit 9 clear: a listing whose pass WAITED wrote no word
		// 5), the store's words are this world point's (bit 10 clear: a fresh or whole-injected brick has had no pass) and
		// no real move was measured (bit 11 clear); else the brick starts as before. A stopped brick left so is counted
		// (args [16], a door).
		const bool direct = fbMask[2u * i] != 0u;
		bool met = fbFlags.x != 0u;
		// (the boxes' count at its law: the arrays hold 16, NONDET-1 D, R8-3)
		for( uint k = 0u; k < min( fbFlags.y, 16u ) && !met; ++k )
			met = all( greaterThanEqual( b, fbBoxLo[k].xyz ) ) && all( lessThan( b, fbBoxHi[k].xyz ) );
		const bool cannotMove =
			fbState[s + 5u] == 0u && ( flags & ( FB_RAN | FB_CLEARED | FB_R_MEASURED ) ) == 0u;
		const bool start = direct || ( met && !cannotMove );
		if( met && !start && ( flags & 1u ) == 0u )
			atomicAdd( fbArgs[16], 1u );
		// (a start keeps the age and the would-move: its listing zeroes them - MATERIAL-SWAP-1 stage 2)
		if( start )
			flags = 1u | ( flags & ( FB_CLEARED | FB_R_MEASURED | FB_AGE ) );
		if( ( flags & 1u ) != 0u )
			atomicAdd( fbArgs[9], 1u );
		fbState[s] = flags & ~FB_RAN;
		return;
	}
	if( mode == 2u )
	{
		// POST: an active brick takes its pass's move (the mask's word 1) and stops when the tail of its series is under
		// a code; a stopped one resumes when what it accumulated would leave it a code off. An active brick the budget
		// carried (no pass this frame) keeps its series as it stands.
		if( ( flags & 1u ) != 0u && ( flags & FB_RAN ) == 0u )
		{
		}
		else if( ( flags & 1u ) != 0u )
		{
			const float d = fbF( fbMask[2u * i + 1u] );
			const float prev = fbF( fbState[s + 1u] );
			uint n = ( flags >> 1u ) & 255u;
			if( n == 254u )
				atomicAdd( fbArgs[15], 1u );
			n = min( n + 1u, 255u );
			float r = fbF( fbState[s + 2u] );
			// THE CONTRACTION IS THE OPERATOR'S (PHOTON-7 stage 5's read A2, measured): measured only from two moves BOTH
			// above one store step - under the write hold a move is 0 or at least a step - else the last measured value
			// stands, and before any, the operator's bound the pass wrote ([2] above). At an exact fixed point the last
			// move is 0, and the ratio collapsed r to 0, which raised the resume threshold 1 - r from ~0.1 code to a full
			// code: gi.bounce_series (4)'s walls rested 2.3 codes off once a schedule passed the moving bricks slower (0
			// resumes) - a brick's resume hung on whether its last move happened to be zero.
			if( n >= 2u && d > 0.0 && prev > 0.0 )
			{
				r = clamp( d / prev, 0.0, 0.999 );
				flags |= FB_R_MEASURED;
			}
			fbState[s + 1u] = fbU( d );
			fbState[s + 2u] = fbU( r );
			// (a move is the store's own: the pass reads back what it wrote, so a voxel at the store's fixed point moves 0)
			const bool stop = !( d > 0.0 ) || ( n >= 2u && 100.0 * d * r < 1.0 - r );
			// THE STOP KEEPS THE WOULD-MOVE (MATERIAL-SWAP-1 stage 3's two questions): its resume test reads its sources'
			// moves since its listing - the stop frame's own included, which a stop that zeroed them dropped (its pass read
			// the totals before the moves of its own cascade's pass and of the inner cascades' later ones: the FO 1b defect).
			// The brick's OWN move is not in it (ACCUM skips a passed brick's own entry): the stop's tail bound covers its own
			// series, and with it the brick would stop just under its resume threshold 1 - r (stop / resume churn).
			if( stop )
			{
				flags = ( n << 1u ) | ( flags & ( FB_R_MEASURED | FB_AGE ) );
				atomicAdd( fbArgs[13], 1u );
			}
			else
			{
				flags = 1u | ( n << 1u ) | ( flags & ( FB_R_MEASURED | FB_AGE ) );
			}
		}
		else
		{
			const float accum = float( fbState[s + 3u] ) / FB_ACC_ONE;
			const float r = fbF( fbState[s + 2u] );
			// (a resume keeps the age and the would-move: its listing zeroes them)
			if( accum >= 1.0 - r )
			{
				flags = 1u | ( flags & ( FB_R_MEASURED | FB_AGE ) );
				atomicAdd( fbArgs[14], 1u );
			}
		}
		if( ( flags & 1u ) != 0u )
			atomicAdd( fbArgs[12], 1u );
		else if( ( flags & FB_R_MEASURED ) == 0u && fbF( fbState[s + 2u] ) > 0.0 )
			atomicAdd( fbArgs[10], 1u );   // a stopped brick on the operator's bound (a door)
		fbState[s] = flags;
		return;
	}
	if( mode == 3u )
	{
		// ACCUM: EVERY brick (MATERIAL-SWAP-1 stage 2: an active one too - its PENDING move since its listing; a stopped
		// one's decides its resume) adds what the source's listed bricks' moves this frame (pass and injection) could move it by - each move
		// weighted by a BOUND of the share of the brick's gather it can fill, times its sensitivity (codes per unit of
		// radiance). THE BOUND (PHOTON-7 stage 4's read R3): a source brick of side a moving by m changes the irradiance a
		// receiver point gathers by at most m x its projected solid angle / pi; the brick's silhouette from any direction is
		// at most sqrt(3) a^2 (a cube's largest) and every point of this brick is at least the two boxes' NEAREST distance d
		// away, so the share is at most min( 1, sqrt(3) a^2 / ( pi d^2 ) ) - 1 for bricks that touch (the distance between
		// CENTRES with one face's area gave a neighbour 1 / pi: it resumed ~3x late and rested ~2-3 codes off, measured by
		// gi.bounce_series' resume arm). Occlusion ignored: a bound.
		const float sens = fbF( fbState[s + 5u] );
		if( !( sens > 0.0 ) )
			return;
		const float3 centre = fbSelf.xyz + ( float3( b ) + 0.5 ) * fbSelf.w;
		const float area = 1.7320508 * fbSrc.w * fbSrc.w;   // sqrt(3) a^2: the source brick's largest silhouette
		const float halfSum = 0.5 * ( fbSelf.w + fbSrc.w );
		const bool own = fbFlags.w != 0u;
		const uint srcBricks = fbSrcDims.x * fbSrcDims.y * fbSrcDims.z;
		// THE LIST'S LAW (NONDET-1 D, R8-2): the two sections together inside the source's bricks (the list's length), so
		// the carried section's index srcBricks - 1 - j never wraps; and each brick read inside the source's dims (below)
		const uint count = min( own ? fbArgs[8] : fbSrcArgs[8], srcBricks );
		const uint carried = min( own ? fbArgs[11] : fbSrcArgs[11], srcBricks - count );
		float sum = 0.0;   // codes, over the list in its order: the passed section, then the carried one
		for( uint k = 0u; k < count + carried; ++k )
		{
			const bool passed = k < count;
			if( passed && fbSrcDims.w != 0u )
				continue;   // (the test door gi.feedbackCarriedRoute: the carried section alone)
			const uint e = passed ? k : srcBricks - 1u - ( k - count );
			const uint3 o = fbUnpack( own ? fbList[e] : fbSrcList[e] );
			if( any( greaterThanEqual( o, fbSrcDims.xyz ) ) )
				continue;
			const uint oi = o.x + fbSrcDims.x * ( o.y + fbSrcDims.y * o.z );
			// (a PASSED brick's own move is its series', which its stop's tail bound covers: never
			// its own would-move - MATERIAL-SWAP-1 stage 3; a carried one's own injection is a move its next pass owes)
			if( own && passed && oi == i )
				continue;
			// THE SOURCE'S WHOLE MOVE THIS FRAME: its pass's [4] plus its injection's [7] - the pass gathers from the total
			// the delta already wrote, so [4] alone never sees a direct term's change, and a voxel's total moved by at most
			// the sum (PHOTON-7 stage 5's read A2, measured: with [4] alone gi.bounce_series (4)'s stopped walls beside a
			// lamp accumulated 0.44 codes at most while they rested 2.3 off - no resume once the count reached cascade 0's
			// lit bricks sooner; with the sum 699 resumed and the worst voxel rests 0.07 codes off the Jacobi).
			// (a carried brick ran no pass this frame: its [4] is an older pass's, its move this frame its injection's alone)
			const float m = ( passed ? fbF( own ? fbState[FB_W * oi + 4u] : fbSrcState[FB_W * oi + 4u] ) : 0.0 ) +
							fbF( own ? fbState[FB_W * oi + 7u] : fbSrcState[FB_W * oi + 7u] );
			if( !( m > 0.0 ) )
				continue;
			const float3 oLo = fbSrc.xyz + float3( o ) * fbSrc.w;
			const float3 gap = max( abs( centre - ( oLo + 0.5 * fbSrc.w ) ) - halfSum, float3( 0.0, 0.0, 0.0 ) );
			const float d2 = dot( gap, gap );
			sum += sens * m * ( d2 > 0.0 ? min( 1.0, area / ( FB_PI * d2 ) ) : 1.0 );
		}
		// THE FIXED POINT, ROUNDED ONCE: the sum in units plus the fraction the last rounding left, floored; the new
		// fraction kept (word 6). Saturating (a sensitivity of 1e30 - a voxel with no radiance of its own - saturates).
		const float units = sum * FB_ACC_ONE + fbF( fbState[s + 6u] );
		if( !( units < 4294967040.0 ) )
		{
			fbState[s + 3u] = 0xFFFFFFFFu;
			fbState[s + 6u] = 0u;
			return;
		}
		const float whole = floor( units );
		fbState[s + 6u] = fbU( units - whole );
		const uint q = uint( whole );
		if( q > 0u )
		{
			const uint a = fbState[s + 3u];
			fbState[s + 3u] = q > 0xFFFFFFFFu - a ? 0xFFFFFFFFu : a + q;
		}
		return;
	}
	if( mode == 4u )
	{
		// SHIFT: the new brick's cells were the old store's cells + fbShift; the old bricks they span merge
		// conservatively (active if any is, the larger move, contraction, would-move and sensitivity, the fewer passes).
		// A brick the shift brought in (any of its cells outside the old store: the slab) starts fresh and active.
		const int3 lo = int3( b ) * 8 + fbShift.xyz;
		const int3 hi = lo + 7;
		const int3 bl = lo >> 3, bh = hi >> 3;
		if( any( lessThan( bl, int3( 0 ) ) ) || any( greaterThanEqual( bh, int3( fbDims.xyz ) ) ) )
		{
			fbState[s] = 1u | FB_CLEARED;
			for( uint k = 1u; k < FB_W; ++k )
				fbState[s + k] = 0u;
			return;
		}
		uint anyActive = 0u, anyMeasured = 0u, nMin = 255u, ageMax = 0u;
		uint acc = 0u;
		float mv = 0.0, rr = 0.0, sn = 0.0;
		for( int z = bl.z; z <= bh.z; ++z )
			for( int y = bl.y; y <= bh.y; ++y )
				for( int x = bl.x; x <= bh.x; ++x )
				{
					const uint oi = FB_W * ( uint( x ) + fbDims.x * ( uint( y ) + fbDims.y * uint( z ) ) );
					const uint f = fbOldState[oi];
					anyActive |= f & 1u;
					anyMeasured |= f & FB_R_MEASURED;
					nMin = min( nMin, ( f >> 1u ) & 255u );
					ageMax = max( ageMax, f & FB_AGE );   // (the oldest: its age bound passes it no later)
					mv = max( mv, fbF( fbOldState[oi + 1u] ) );
					rr = max( rr, fbF( fbOldState[oi + 2u] ) );
					acc = max( acc, fbOldState[oi + 3u] );
					sn = max( sn, fbF( fbOldState[oi + 5u] ) );
				}
		fbState[s] = anyActive | anyMeasured | ( nMin << 1u ) | ( ageMax & FB_AGE );
		fbState[s + 1u] = fbU( mv );
		fbState[s + 2u] = fbU( rr );
		fbState[s + 3u] = acc;
		fbState[s + 4u] = 0u;
		fbState[s + 5u] = fbU( sn );
		fbState[s + 6u] = 0u;
		fbState[s + 7u] = 0u;
		fbState[s + 8u] = 0u;
		fbState[s + 9u] = 0u;
		return;
	}
@end
}
