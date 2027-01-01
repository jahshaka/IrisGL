// jah_reflect_texels.glsl - THE TEXELS THE REFLECTION's FILTER READS. One text for the filter and the CPU row engine.reflect_share_distinct,
// which COMPILES this file: plain scalar GLSL.
// A tent over a lattice of the traced texels, `reach` of them wide to each side of the pixel's own place: at a reach of 1 the line between the
// texels about it (one texel where every pixel is traced), at most 6 x 6 of them, `stride` apart, where it is wider. EVERY TAP IS A TEXEL OF ITS
// OWN AND LIES IN THE PICTURE: one past its border is left out, never moved onto the last row. So the variance of the filtered light is
// the sum of each tap's squared weight times its texel's, and no texel's error is counted as two.
// No Hlms directive mark appears in any comment here.
#ifndef JAH_REFLECT_TEXELS_GLSL
#define JAH_REFLECT_TEXELS_GLSL

const int kReflectTapFirst = -2;
const int kReflectTapLast = 3;
/// The widest a lobe is filtered, in pixels: what the eye sees of a lobe is far wider where it is rough.
const float kReflectReach = 7.875;

/// The filter's reach in pixels past its own, for a lobe of perceptual roughness r that covers `footprint` pixels of what it reflects: a tent of
/// half-width h spreads by h / sqrt( 6 ), held under half the lobe's own spread, a quarter of its footprint. None where the mean needs none.
float jahReflectReachOf( float r, float footprint, float drawn )
{
	return min( kReflectReach * min( 8.0 * r, 1.0 ), 0.3 * footprint ) * drawn;
}
int jahReflectStride( float reach ) { return int( ceil( reach / 3.0 ) ); }
/// The i-th tap on an axis, from the texel at or before the pixel's place.
int jahReflectTap( int at, int i, int stride ) { return at + i * stride; }
bool jahReflectInside( int tap, int count ) { return tap >= 0 && tap < count; }
float jahReflectTent( float away, float reach ) { return max( 1.0 - abs( away ) / reach, 0.0 ); }

#endif   // JAH_REFLECT_TEXELS_GLSL
