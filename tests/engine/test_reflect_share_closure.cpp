// engine.reflect_share_closure - WHO ANSWERS A LOBE, THE HAND-OVER MAKES NO LIGHT AND LOSES NONE (the shaders' jah_reflect_share.glsl
// compiled as it is, float as double; the lobe's constant read from the fork's own text by CMake). Over 100,001 roughnesses:
//   closure  - the ray's weight and the probes' are w and 1 - w of ONE value: they sum to 1 exactly, each in [ 0, 1 ].
//   monotone - w never rises with the roughness, and no step is larger than the function's own largest slope times the sweep's step
//              (d w / d x = 6 t ( 1 - t ) / 3 <= 1 / 2 over the x directions covered, d x / d r = 64 r sin( r^2 / K ) / K).
//   ends     - a lobe of one probe direction or less is the ray's whole, one of four or more the probes' whole.
//   lobe     - the directions covered are the solid angle of a cone of half angle alpha / K over a direction's, 4 pi / 64, summed in rings.
// Red once: the two weights made not to sum to 1.
#include <cmath>
#include <cstdio>
#define float double
using std::cos;
static inline double clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }
static const double kJahSphereLobeK = JAH_SPHERE_LOBE_K;
#include "jah_reflect_share.glsl"
#undef float

static int gFailures = 0;
static void law(const char *name, double value, double bar)
{
    std::printf("%s LAW %s %.9g <= %.9g\n", value <= bar ? "  ok  " : "  FAIL", name, value, bar);
    if (!(value <= bar)) ++gFailures;
}

int main()
{
    const int n = 100000;
    double open = 0.0, rise = 0.0, steep = 0.0, outside = 0.0, whole = 0.0, none = 0.0, cone = 0.0;
    double last = jahReflectShare(0.0);
    for (int i = 0; i <= n; ++i) {
        const double r = double(i) / n, w = jahReflectShare(r), probes = 1.0 - w, x = jahReflectDirections(r);
        open = std::fmax(open, std::fabs(w + probes - 1.0));
        outside = std::fmax(outside, std::fmax(-w, w - 1.0));
        rise = std::fmax(rise, w - last);
        const double slope = 0.5 * 64.0 * r * std::sin(r * r / kJahSphereLobeK) / kJahSphereLobeK;
        steep = std::fmax(steep, (last - w) - slope / n);
        if (x <= 1.0) whole = std::fmax(whole, 1.0 - w);
        if (x >= 4.0) none = std::fmax(none, w);
        last = w;
        if (i % 5000) continue;
        double rings = 0.0;
        const int m = 20000;
        const double half = r * r / kJahSphereLobeK;
        for (int k = 0; k < m; ++k) rings += std::sin(half * (k + 0.5) / m) * half / m;
        cone = std::fmax(cone, std::fabs(rings * 32.0 - x));   // (2 pi over 4 pi / 64)
    }
    law("closure", open, 0.0);
    law("outside", outside, 0.0);
    law("monotone", rise, 0.0);
    law("steep", steep, 1e-12);
    law("ray_whole", whole, 0.0);
    law("probes_whole", none, 0.0);
    law("lobe", cone, 1e-6);
    std::printf("   w at 0.40 %.3f, 0.45 %.3f, 0.50 %.3f, 0.55 %.3f, 0.60 %.3f, 0.65 %.3f\n", jahReflectShare(0.40), jahReflectShare(0.45),
                jahReflectShare(0.50), jahReflectShare(0.55), jahReflectShare(0.60), jahReflectShare(0.65));
    std::printf(gFailures ? "engine.reflect_share_closure: FAILED (%d)\n" : "engine.reflect_share_closure: PASSED\n", gFailures);
    return gFailures ? 1 : 0;
}
