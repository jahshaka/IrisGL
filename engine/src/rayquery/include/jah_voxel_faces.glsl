// THE FACES A RAY CROSSES IN ONE VOXEL — ONE MODEL for every march that passes through what a voxel holds (PHOTON-7 10-4
// R7; the lead's cell rule, 2026-10-27): the occupancy ray's PANE faces (jah_voxel_ray.glsl's jahVoxelPaneCross) - the
// gathers' rays and the light injection's shadow ray to a lamp alike (GATHER-TRUTH-1 stage 7). The model was born in
// the injection's own march (SUN-INJECTION-RES-1 / ENGINE-UPGRADE-U5 decision 22.2), which that ray replaced.
//
// A ray that crosses a solid meets it twice - where it enters (a FRONT face, looking back at the ray) and where it leaves
// (a BACK face, looking the ray's way) - and both faces carry the same coverage of the same rows of the cell. So the
// march carries T, the light left, and f, the fraction of the ray's cross-section INSIDE a solid, and takes every face it
// crosses IN THE ORDER IT CROSSES THEM:
//   a FRONT face of coverage c blocks (T x (1 - c)) and enters (f += c (1 - f));
//   a BACK face of coverage c first leaves what was entered (min( c, f ) leaves f and blocks nothing - the solid's front
//   already did), and its REMAINDER c - min( c, f ) is an open surface seen from behind, which blocks (T x (1 - rest)).
// One solid crossed end to end: once. Two solids: twice. A march starting inside a solid: stopped by its exit (nothing
// entered). Two open faces back to back: (1 - c)^2. A PANE's coverage is its projected area x its alpha (the
// voxeliser's), so a pane crossed whole passes 1 - alpha: Ogre's blend.
// The events: up to six (two a axis), each its crossing distance, its coverage (at most 1) and whether it is a front;
// at one distance the front first (a face the ray enters there).
//
// THE AT-SIGN RULE: this file becomes Hlms input (inside the piece JahVoxelRay), so no character of it may be
// the Hlms directive mark, comments included.

#ifndef JAH_VOXEL_FACES_GLSL
#define JAH_VOXEL_FACES_GLSL

// EVERY INDEX A CONSTANT (NONDET-1 stage 4: a local array indexed by data is what the driver miscompiles,
// DOCS/traps/engine/vulkan-and-gpu-resources.md): an event is appended through a switch on the count with literal cases,
// the order is the insertion sort written out as its adjacent swaps (the same comparisons of the same values in the same
// sequence, so the same order bit for bit, ties and non-finite distances included), and the faces are taken slot by slot.

/// Appends one event (its crossing distance, coverage and whether it is a front) at slot evN; at most six.
void jahVoxelFacesPush( inout float evT[6], inout float evC[6], inout bool evFront[6], inout int evN, float t, float c,
						bool front )
{
	switch( evN )
	{
	case 0: evT[0] = t; evC[0] = c; evFront[0] = front; break;
	case 1: evT[1] = t; evC[1] = c; evFront[1] = front; break;
	case 2: evT[2] = t; evC[2] = c; evFront[2] = front; break;
	case 3: evT[3] = t; evC[3] = c; evFront[3] = front; break;
	case 4: evT[4] = t; evC[4] = c; evFront[4] = front; break;
	case 5: evT[5] = t; evC[5] = c; evFront[5] = front; break;
	default: break;
	}
	++evN;
}

/// One step of the insertion: the event at B (the one being inserted) moves before the one at A while A is crossed
/// later, or at the same place A is a back and B a front; the first step that does not move ends the insertion.
void jahVoxelFacesStep( inout float tA, inout float cA, inout bool fA, inout float tB, inout float cB, inout bool fB,
						inout bool moving )
{
	if( moving && ( tA > tB || ( tA == tB && !fA && fB ) ) )
	{
		const float t = tA, c = cA;
		const bool f = fA;
		tA = tB;
		cA = cB;
		fA = fB;
		tB = t;
		cB = c;
		fB = f;
	}
	else
		moving = false;
}

/// One face crossed: a front blocks and enters, a back leaves what was entered and its rest blocks.
void jahVoxelFaceTake( float c, bool front, inout float T, inout float fIn )
{
	if( front )
	{
		T *= 1.0 - c;
		fIn += c * ( 1.0 - fIn );
	}
	else
	{
		const float leave = min( c, fIn );
		fIn -= leave;
		T *= 1.0 - ( c - leave );
	}
}

void jahVoxelFacesCross( float evT[6], float evC[6], bool evFront[6], int evN, inout float T, inout float fIn )
{
	// IN THE ORDER THE RAY CROSSES THEM (at one place: the front first - a face the ray enters there).
	bool moving;
	if( evN > 1 )
	{
		moving = true;
		jahVoxelFacesStep( evT[0], evC[0], evFront[0], evT[1], evC[1], evFront[1], moving );
	}
	if( evN > 2 )
	{
		moving = true;
		jahVoxelFacesStep( evT[1], evC[1], evFront[1], evT[2], evC[2], evFront[2], moving );
		jahVoxelFacesStep( evT[0], evC[0], evFront[0], evT[1], evC[1], evFront[1], moving );
	}
	if( evN > 3 )
	{
		moving = true;
		jahVoxelFacesStep( evT[2], evC[2], evFront[2], evT[3], evC[3], evFront[3], moving );
		jahVoxelFacesStep( evT[1], evC[1], evFront[1], evT[2], evC[2], evFront[2], moving );
		jahVoxelFacesStep( evT[0], evC[0], evFront[0], evT[1], evC[1], evFront[1], moving );
	}
	if( evN > 4 )
	{
		moving = true;
		jahVoxelFacesStep( evT[3], evC[3], evFront[3], evT[4], evC[4], evFront[4], moving );
		jahVoxelFacesStep( evT[2], evC[2], evFront[2], evT[3], evC[3], evFront[3], moving );
		jahVoxelFacesStep( evT[1], evC[1], evFront[1], evT[2], evC[2], evFront[2], moving );
		jahVoxelFacesStep( evT[0], evC[0], evFront[0], evT[1], evC[1], evFront[1], moving );
	}
	if( evN > 5 )
	{
		moving = true;
		jahVoxelFacesStep( evT[4], evC[4], evFront[4], evT[5], evC[5], evFront[5], moving );
		jahVoxelFacesStep( evT[3], evC[3], evFront[3], evT[4], evC[4], evFront[4], moving );
		jahVoxelFacesStep( evT[2], evC[2], evFront[2], evT[3], evC[3], evFront[3], moving );
		jahVoxelFacesStep( evT[1], evC[1], evFront[1], evT[2], evC[2], evFront[2], moving );
		jahVoxelFacesStep( evT[0], evC[0], evFront[0], evT[1], evC[1], evFront[1], moving );
	}
	if( evN > 0 )
		jahVoxelFaceTake( evC[0], evFront[0], T, fIn );
	if( evN > 1 )
		jahVoxelFaceTake( evC[1], evFront[1], T, fIn );
	if( evN > 2 )
		jahVoxelFaceTake( evC[2], evFront[2], T, fIn );
	if( evN > 3 )
		jahVoxelFaceTake( evC[3], evFront[3], T, fIn );
	if( evN > 4 )
		jahVoxelFaceTake( evC[4], evFront[4], T, fIn );
	if( evN > 5 )
		jahVoxelFaceTake( evC[5], evFront[5], T, fIn );
}

#endif   // JAH_VOXEL_FACES_GLSL
