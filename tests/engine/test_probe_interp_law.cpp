// engine.probe_interp_law - THE NEW GATHER's INTERPOLATION (SPECS/PHOTON_REWRITE_SPEC.md section 4 P1, ROWS). No device: THE
// SHADER's HEADER jah_photon_interp.glsl IS COMPILED HERE (float as double), so the weights are the integrate's own.
// LAWS: (1) ON ONE PLANE a field linear over it is reproduced EXACTLY by the four probes' normalised read, a probe standing at
// its cell's centre (its place's mean): the four bilinear weights sum to 1 and their first moment is the pixel's place. The
// error is the arithmetic's: a sum of 8 products of doubles, each under the field's largest value F, 16 eps F.
// (2) NOTHING CROSSES AN EDGE: a probe off the pixel's plane by the tolerance or more, or whose normal is at its tolerance or
// past it, weighs exactly 0, so a pixel beside an edge of depth or of normal reads its own surface's value exactly (the
// same bound). (3) The weights are 1 on the plane at equal normals.
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace law {
using std::abs;
using std::max;
using std::min;
#define float double
#include "jah_photon_interp.glsl"
#undef float
}   // namespace law

static int gFailed = 0;
static void check(bool ok, const char *what, double got, double bound) {
    std::printf("LAW probe_interp.%s %.3g <= %.3g%s\n", what, got, bound, ok ? "" : "  FAILED");
    if (!ok) ++gFailed;
}

int main() {
    const double eps = 2.220446049250313e-16, stride = 16.0, dist = 3.0, pixel = 0.004;
    double linear = 0.0, depthEdge = 0.0, normalEdge = 0.0, F = 0.0;
    for (int py = 0; py < 64; ++py)
        for (int px = 0; px < 64; ++px) {
            const double ax = (px + 0.5) / stride - 0.5, ay = (py + 0.5) / stride - 0.5;
            const double fx = ax - std::floor(ax), fy = ay - std::floor(ay);
            const auto field = [&](double x, double y) { return 1.0 + 0.4 * x - 0.3 * y; };   // (over the plane, in metres)
            double sum = 0.0, W = 0.0, cut[2] = {}, cutW[2] = {};
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i) {
                    const double x = (std::floor(ax) + i + 0.5) * stride * pixel, y = (std::floor(ay) + j + 0.5) * stride * pixel;
                    const double v = field(x, y), cell = law::photonCellWeight(fx, fy, i, j);
                    const double w = cell * law::photonPlaneWeight(0.0, dist) * law::photonNormalWeight(1.0);
                    F = std::max(F, std::fabs(v));
                    sum += w * v;
                    W += w;
                    // the right-hand probes on another surface: 1 % of the distance behind, or turned to the tolerance
                    const double other = i ? 100.0 : 1.0;
                    const double d = cell * law::photonPlaneWeight(i ? 0.01 * dist * 1.0000001 : 0.0, dist);
                    const double n = cell * law::photonNormalWeight(i ? 0.9 : 1.0);
                    cut[0] += d * other; cutW[0] += d;
                    cut[1] += n * other; cutW[1] += n;
                }
            linear = std::max(linear, std::fabs(sum / W - field((px + 0.5) * pixel, (py + 0.5) * pixel)));
            depthEdge = std::max(depthEdge, std::fabs(cut[0] / cutW[0] - 1.0));
            normalEdge = std::max(normalEdge, std::fabs(cut[1] / cutW[1] - 1.0));
        }
    check(linear <= 16.0 * eps * F, "linear_on_a_plane", linear, 16.0 * eps * F);
    check(depthEdge <= 16.0 * eps, "depth_edge", depthEdge, 16.0 * eps);
    check(normalEdge <= 16.0 * eps, "normal_edge", normalEdge, 16.0 * eps);
    const double whole = std::fabs(law::photonPlaneWeight(0.0, dist) * law::photonNormalWeight(1.0) - 1.0);
    check(whole <= 16.0 * eps, "whole_on_the_plane", whole, 16.0 * eps);
    std::printf("engine.probe_interp_law: %s\n", gFailed ? "FAILED" : "PASSED");
    return gFailed ? 1 : 0;
}
