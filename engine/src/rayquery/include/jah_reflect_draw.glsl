// JAH_ESTIMATE( pixel.specular, reflection ) its draw
// THE REFLECTION'S DRAW (PHOTON-7 stage 6, commit 6) - one text for the trace that draws a texel's direction, the
// resolve that re-derives a neighbour's (from its per-pixel seed: no direction is stored) and the passes that weigh a
// texel by its chance of the centre ray. Pure functions; nothing here reads a binding.
//
// THE MIRROR - THE DRAW FROM THE SURFACE (reflect-rest-root step 1, J1; the lead with the architect, 2026-12-10). The
// draw is the lobe's CENTRE RAY at the G-buffer's floor (alpha 0.001, the packing's: a roughness-0 mirror, whose lobe IS
// its centre) and the GGX visible-normal sample everywhere else: p = 1 or 0 by the surface's alpha alone, the same in
// both eyes and on every frame. HISTORY MAY CHOOSE HOW MUCH IS AVERAGED, NEVER WHAT: a chance read from the texel's own
// running throw was a selector fed by the draws it chose, and two sessions of one input held two estimators of unequal
// expectation at one texel (rtreflect.sky_invariant.hold). The temporal pass' memory follows the draw:
// MaxFrames = 1 + ( 12 - 1 ) ( 1 - p ) - a mirror takes its sample whole, a lobe Lumen's 12.
// THE COMPOSED LOBE (FLAT-MIRROR-1 stage 4): a centre ray is the integral only where its HIT is shaded without a draw -
// the hit's own traced lobe (C2) is a draw of its own, so the memory and the spatial filter take the COMPOSED chance
// p x ( 1 - q ), q the hit lobe's chance of a draw by a ramp on its footprint at its hit (jahReflectHitDraw: C2's own
// ray of this sample, no history): a mirror of a sharp metal keeps one frame, a mirror of a rough hit Lumen's 12,
// continuously between. The trace's draw keeps p (its coin is its own).
#ifndef JAH_REFLECT_DRAW_GLSL
#define JAH_REFLECT_DRAW_GLSL

/// THE G-BUFFER'S FLOOR (fork 16d8e29d4 packs alpha over [0.001, 1]): an alpha this low IS a roughness-0 mirror - the
/// renderer's sharpest surface - and its draw is the lobe's centre at every throw.
const float kMirrorPackAlpha = 0.0011;
/// The hit draw share's ramp, its two ends in footprints (jahReflectHitDraw).
const float kCentreFull = 0.8, kCentreNone = 1.25;

/// PCG's mixing step: the sequences' one hash.
uint jahReflectPcg( uint v )
{
	uint state = v * 747796405u + 2891336453u;
	uint word = ( ( state >> ( ( state >> 28u ) + 4u ) ) ^ state ) * 277803737u;
	return ( word >> 22u ) ^ word;
}
/// THE LOBE SAMPLE'S PAIR: the pixel and the frame (the rest's sequence index at rest) - the sequence's ONLY inputs, so
/// a still camera on a still scene averages a different ray every frame.
vec2 jahReflectSample2( ivec2 pix, uint frame )
{
	const uint h = jahReflectPcg( uint( pix.x ) * 1973u + uint( pix.y ) * 9277u + frame * 26699u );
	return vec2( float( h & 0xFFFFu ) / 65536.0, float( h >> 16u ) / 65536.0 );
}
/// THE CENTRE RAY'S COIN: a third draw of the same seed, its own stream.
float jahReflectCoin( ivec2 pix, uint frame )
{
	return float( jahReflectPcg( uint( pix.x ) * 6113u + uint( pix.y ) * 49157u + frame * 92821u + 0x6A09E667u ) &
				  0xFFFFFFu ) * ( 1.0 / 16777216.0 );
}

/// A TANGENT FRAME AROUND N (Duff et al., branchless).
void jahReflectFrame( vec3 N, out vec3 T, out vec3 B )
{
	const float sg = N.z >= 0.0 ? 1.0 : -1.0;
	const float a0 = -1.0 / ( sg + N.z );
	const float b0 = N.x * N.y * a0;
	T = vec3( 1.0 + sg * N.x * N.x * a0, sg * b0, -sg * N.x );
	B = vec3( b0, sg + N.y * N.y * a0, -N.y );
}

/// THE GGX VISIBLE-NORMAL SAMPLE (Heitz, "Sampling the GGX Distribution of Visible Normals", JCGT 2018): a half vector
/// in the surface's tangent frame given the view direction in that frame. Sampling the VNDF cancels D and the masking
/// term, leaving the estimator weight F G2 / G1: G2 / G1 is the trace's (jahReflectGain, with the F-free A + B that
/// normalises it), F the split DFG's that HlmsPbs multiplies the reflection by (F here would apply it twice). At alpha 0
/// it returns the normal exactly.
vec3 jahGgxVndf( vec3 Ve, float alpha, vec2 u )
{
	const vec3 Vh = normalize( vec3( alpha * Ve.x, alpha * Ve.y, Ve.z ) );
	const float lensq = Vh.x * Vh.x + Vh.y * Vh.y;
	const vec3 T1 = lensq > 0.0 ? vec3( -Vh.y, Vh.x, 0.0 ) * inversesqrt( lensq ) : vec3( 1.0, 0.0, 0.0 );
	const vec3 T2 = cross( Vh, T1 );
	const float r = sqrt( u.x );
	const float phi = 6.2831853 * u.y;
	const float t1 = r * cos( phi );
	float t2 = r * sin( phi );
	const float s = 0.5 * ( 1.0 + Vh.z );
	t2 = ( 1.0 - s ) * sqrt( 1.0 - t1 * t1 ) + s * t2;
	const vec3 Nh = t1 * T1 + t2 * T2 + sqrt( max( 0.0, 1.0 - t1 * t1 - t2 * t2 ) ) * Vh;
	return normalize( vec3( alpha * Nh.x, alpha * Nh.y, max( 0.0, Nh.z ) ) );
}

/// THE DENSITY OF A REFLECTED DIRECTION L UNDER THAT SAMPLE, in solid angle: D( H ) G1( V ) / ( 4 N.V ) (the VNDF's
/// D G1 max( V.H, 0 ) / N.V times the reflection's Jacobian 1 / ( 4 V.H )); 0 where L leaves the surface's hemisphere.
float jahGgxVndfPdf( vec3 N, vec3 V, vec3 L, float alpha )
{
	const float NdotV = dot( N, V ), NdotL = dot( N, L );
	if( !( NdotV > 0.0 ) || !( NdotL > 0.0 ) )
		return 0.0;
	const vec3 H = normalize( V + L );
	const float NdotH = max( dot( N, H ), 0.0 );
	const float a2 = alpha * alpha;
	const float d = NdotH * NdotH * ( a2 - 1.0 ) + 1.0;
	const float D = a2 / max( 3.14159265 * d * d, 1e-30 );
	const float G1 = 2.0 * NdotV / ( NdotV + sqrt( a2 + ( 1.0 - a2 ) * NdotV * NdotV ) );
	return D * G1 / ( 4.0 * NdotV );
}

/// THE FOLDED DRAW'S DENSITY q( L ) (the trace folds a draw below the geometric plane g about it, READ_A W4): pv( L ) +
/// pv( R_g L ) above g, 0 below - the density the resolve reweights by and the NEE's balance weight takes (one text).
float jahReflectFoldedPdf( vec3 N, vec3 g, vec3 V, vec3 L, float alpha )
{
	const float a = dot( L, g );
	if( !( a > 0.0 ) )
		return 0.0;
	const float al = max( alpha, 1e-4 );
	return jahGgxVndfPdf( N, V, L, al ) + jahGgxVndfPdf( N, V, L - 2.0 * a * g, al );
}

/// THE HEIGHT-CORRELATED SMITH G2 OVER THE VNDF's G1 (V): ( 1 + Lambda( V ) ) / ( 1 + Lambda( V ) + Lambda( L ) ) - what
/// a VNDF draw's weight is missing against HlmsPbs's lobe (BRDF_Default: GGX D, the height-correlated Smith visibility;
/// the split DFG it multiplies the reflection by integrates D G2 F / ( 4 N.V )). 1 at normal incidence and on a mirror,
/// falling at grazing; 0 where L leaves the shading hemisphere (G2 is 0 there).
float jahGgxG2OverG1( vec3 N, vec3 V, vec3 L, float alpha )
{
	const float NdotV = dot( N, V ), NdotL = dot( N, L );
	if( !( NdotV > 0.0 ) || !( NdotL > 0.0 ) )
		return 0.0;
	const float a2 = alpha * alpha;
	// Lambda( mu ) = ( sqrt( a2 + ( 1 - a2 ) mu^2 ) - mu ) / ( 2 mu ): the G1 form jahGgxVndfPdf takes, 1 / ( 1 + Lambda )
	const float lamV = ( sqrt( a2 + ( 1.0 - a2 ) * NdotV * NdotV ) - NdotV ) / ( 2.0 * NdotV );
	const float lamL = ( sqrt( a2 + ( 1.0 - a2 ) * NdotL * NdotL ) - NdotL ) / ( 2.0 * NdotL );
	return ( 1.0 + lamV ) / ( 1.0 + lamV + lamL );
}

/// THE FOLDED DRAW's TARGET t( L ): pv( L ) G2/G1( L ) + pv( R_g L ) G2/G1( R_g L ) above g, 0 below - the folded density
/// q( L ) with each branch's G2/G1, so integral( t ) = integral of D G2 / ( 4 N.V ) over the shading hemisphere = the
/// F-free split DFG A + B (the fold moves the lobe's mass, never changes it).
float jahReflectFoldedTarget( vec3 N, vec3 g, vec3 V, vec3 L, float alpha )
{
	const float a = dot( L, g );
	if( !( a > 0.0 ) )
		return 0.0;
	const float al = max( alpha, 1e-4 );
	const vec3 Lr = L - 2.0 * a * g;
	return jahGgxVndfPdf( N, V, L, al ) * jahGgxG2OverG1( N, V, L, al ) +
		   jahGgxVndfPdf( N, V, Lr, al ) * jahGgxG2OverG1( N, V, Lr, al );
}

/// THE ESTIMATOR's GAIN of a VNDF draw L (PHOTON-7 11-2 (1); the reference arm, ledger 3388): t( L ) / ( q( L ) ( A + B ) )
/// - a sample's radiance times it averages to integral( L D G2 / ( 4 N.V ) ) / ( A + B ), the lobe's normalised mean,
/// which HlmsPbs's F0 A + B then turns into the lobe's reflected radiance (F stays the DFG's: the gain is F-free).
/// `ab` = A + B at ( N.V, the perceptual roughness ) from the table HlmsPbs reads (jahSpecularAlbedo). The centre ray
/// takes the lobe whole (gain 1); a draw that left the surface has no G2 (gain 0, jahReflectDraw's `vndf` false).
float jahReflectGain( vec3 N, vec3 g, vec3 V, vec3 L, float alpha, float ab )
{
	const float q = jahReflectFoldedPdf( N, g, V, L, alpha );
	if( !( q > 0.0 ) || !( ab > 1e-4 ) )
		return 0.0;
	const float gain = jahReflectFoldedTarget( N, g, V, L, alpha ) / ( q * ab );
	return gain >= 0.0 && gain < 1e4 ? gain : 0.0;
}

/// A UNIFORM POINT OF THE UNIT DISK (Shirley-Chiu's concentric map): the resolve's and the spatial filter's taps.
vec2 jahConcentricDisk( vec2 u )
{
	const vec2 o = 2.0 * u - 1.0;
	if( o.x == 0.0 && o.y == 0.0 )
		return vec2( 0.0 );
	float r, th;
	if( abs( o.x ) > abs( o.y ) ) { r = o.x; th = 0.78539816 * ( o.y / o.x ); }
	else { r = o.y; th = 1.57079633 - 0.78539816 * ( o.x / o.y ); }
	return r * vec2( cos( th ), sin( th ) );
}

/// THE LOBE'S FOOTPRINT AT ITS HIT, IN TRACE TEXELS - the lobe's angular width at the hit, ~4 alpha, over the throw t,
/// against one trace texel's width at the reflected image (the camera's pixel angle over (eye distance + t),
/// perspective; the image plane's texel, orthographic). 0 = no throw known.
float jahReflectFootprint( float lobeAlpha, float throwT, float eyeDist, float texelAngle, bool perspective )
{
	if( !( throwT > 0.0 ) )
		return 0.0;
	const float texelAtImage = perspective ? texelAngle * ( eyeDist + throwT ) : texelAngle;
	return 4.0 * lobeAlpha * throwT / max( texelAtImage, 1e-9 );
}
/// THE CENTRE RAY'S CHANCE p for a texel of GGX alpha `lobeAlpha` - a function of the surface alone: 1 at the packing
/// floor (a true mirror), else 0 (the GGX sample, averaged by the temporal mean). No throw, no history.
float jahReflectCentreChance( float lobeAlpha )
{
	return lobeAlpha <= kMirrorPackAlpha ? 1.0 : 0.0;
}
/// THE MEMORY'S LENGTH at that chance (the COMPOSED one, below): 1 + ( maxFrames - 1 ) ( 1 - p ) - one frame for a
/// fixed sample, Lumen's MaxFrames for a stochastic one.
float jahReflectMaxFrames( float centreChance, float maxFrames )
{
	return 1.0 + ( maxFrames - 1.0 ) * ( 1.0 - clamp( centreChance, 0.0, 1.0 ) );
}
/// THE HIT's DRAW SHARE q: the chance that the hit's traced lobe (C2, jah_rq_hit_radiance.glsl jahHitSpecularLobeTraced)
/// is a draw, not its centre ray - a ramp on the lobe's footprint at the hit: C2's lobe of alpha `hitAlpha`, thrown
/// `hitThrow` from the hit (its BRDF ray's length; 0 = not traced: a draw that left the surface, a sample of no light),
/// against a trace texel at the image's distance `eyeToHit` (the eye's distance to the reflector plus the primary's
/// throw: a flat mirror's image). 0 at the packing floor (C2's centre ray: a sharp metal), 1 once the lobe outgrows a
/// texel, smoothstep( kCentreFull, kCentreNone, f ) between.
float jahReflectHitDraw( float hitAlpha, float hitThrow, float eyeToHit, float texelAngle, bool perspective )
{
	if( hitAlpha <= kMirrorPackAlpha )
		return 0.0;
	if( !( hitThrow > 0.0 ) )
		return 1.0;
	return smoothstep( kCentreFull, kCentreNone,
					   jahReflectFootprint( hitAlpha, hitThrow, eyeToHit, texelAngle, perspective ) );
}
/// THE COMPOSED LOBE's CHANCE: the sample is fixed only where both draws are - the primary's centre ray (p) and the
/// hit's (1 - q). The memory takes it, the filter's support while moving (at rest the primary's p); q = 0 (no hit draw:
/// the trace's cleared message) keeps p.
float jahReflectComposedChance( float centreChance, float hitDraw )
{
	return clamp( centreChance, 0.0, 1.0 ) * ( 1.0 - clamp( hitDraw, 0.0, 1.0 ) );
}
/// THE SPATIAL FILTER's SUPPORT (rq_reflect_filter.comp's kernel), ONE function for the filter and the temporal pass's stop
/// (law 5's bar is the SHOWN pixel's: SPECS/team/architect/DECISION-settle-rebuild.md addendum 1): Lumen's
/// kReflectFilterRadius saturate( 8 r ) FULL-RESOLUTION pixels, r = sqrt( alpha ) the perceptual roughness, times the
/// composed lobe's chance of a stochastic sample ( 1 - p ); kReflectFilterTaps taps on its disk; over one pixel only, it
/// averages.
const float kReflectFilterRadius = 8.0;
const int kReflectFilterTaps = 32;
float jahReflectFilterRadius( float lobeAlpha, float composedChance )
{
	return kReflectFilterRadius * clamp( sqrt( lobeAlpha ) * 8.0, 0.0, 1.0 ) * ( 1.0 - composedChance );
}
/// THE TRACE TEXELS A SHOWN PIXEL AVERAGES, AT LEAST (law 5's bar x sqrt of it, addendum 1): n_t = 1 + min( taps,
/// pi R_t^2 ) / 4, R_t the support `radiusPx` in TRACE texels (over the trace's scale) - a pixel at a convex corner keeps a
/// quarter of its disk, so its SE = bar sqrt( n_t / n ) <= the texel's bar; 1 where the filter does not average (a
/// support of one pixel or less: a mirror). At most 1 + 32 / 4 = 9.
float jahReflectShownTexels( float radiusPx, float traceScale )
{
	if( !( radiusPx > 1.0 ) )
		return 1.0;
	const float Rt = radiusPx / traceScale;
	return 1.0 + min( float( kReflectFilterTaps ), 3.14159265 * Rt * Rt ) / 4.0;
}

/// ONE TEXEL'S DRAW: the direction L for a surface of shading normal N seen along V (both unit), GGX alpha `alpha`,
/// at the seed's pixel and frame, with the centre ray's chance `centreChance`. `centre` = the draw was the lobe's centre
/// (the mirror direction); `vndf` = L is a VNDF draw whose density is jahGgxVndfPdf (false for the centre ray and for
/// the mirror fallback - a lobe sample that left the surface takes the mirror direction).
vec3 jahReflectDraw( vec3 N, vec3 V, float alpha, ivec2 seedPix, uint frame, float centreChance, out bool centre,
					 out bool vndf )
{
	centre = jahReflectCoin( seedPix, frame ) < centreChance;
	vndf = !centre;
	if( centre )
		return reflect( -V, N );
	vec3 T, B;
	jahReflectFrame( N, T, B );
	const vec3 Ve = vec3( dot( V, T ), dot( V, B ), dot( V, N ) );
	const vec3 Ht = jahGgxVndf( Ve, max( alpha, 1e-4 ), jahReflectSample2( seedPix, frame ) );
	const vec3 H = normalize( Ht.x * T + Ht.y * B + Ht.z * N );
	vec3 L = reflect( -V, H );
	if( dot( L, N ) <= 0.0 )
	{
		// the lobe left the surface: a sample of NO light (G2 is 0 there - the estimator's gain 0, PHOTON-7 11-2 (1)),
		// traced along the mirror so its distance stays the lobe's
		vndf = false;
		L = reflect( -V, N );
	}
	return L;
}

#endif
