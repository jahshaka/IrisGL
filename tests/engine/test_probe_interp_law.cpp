// engine.probe_interp_law - THE NEW GATHER's INTERPOLATION (SPECS/PHOTON_REWRITE_SPEC.md section 4 P1, ROWS). No device: THE
// SHADER's HEADER jah_photon_interp.glsl IS COMPILED HERE (float as double), so the weights are the integrate's own.
// LAWS: (1) ON ONE PLANE a field linear over it is reproduced EXACTLY by the four probes' normalised read, a probe standing at
// its cell's centre (its place's mean): the four bilinear weights sum to 1 and their first moment is the pixel's place. The
// error is the arithmetic's: a sum of 8 products of doubles, each under the largest term F, 16 eps F.
// (2) AN EDGE CHANGES NOTHING: a probe off the pixel's plane by the tolerance or more, or whose normal is at its tolerance or
// past it, weighs exactly 0, and a pixel beside that edge still reads its own surface's LINEAR field exactly (the same bound),
// at every place between the centres and whichever side the edge is on.
// (4) THE PICTURE's BORDER IS SUCH AN EDGE: no probe stands past it, and the outer half cell on each side and in each corner reads
// the same linear field exactly (the same bound).
// (3) The weights are 1 on the plane at equal normals.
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

/// THE INTEGRATE's LOOP (JahPhotonIntegrate_cs.glsl) at the place ( ax, ay ) between the cells' centres, `field` being a
/// probe's value by its cell and `surface` its two weights' product.
template <class Field, class Surface> static double readAt(double ax, double ay, Field field, Surface surface) {
    const int bx = int(std::floor(ax)), by = int(std::floor(ay));
    double sum = 0.0, W = 0.0;
    for (int k = 0; k < 4; ++k) {
        const int x = bx + (k & 1), y = by + (k >> 1);
        const double cell = law::photonCellWeight(ax - bx, ay - by, k & 1, k >> 1), w = cell * surface(x, y);
        sum += w * field(x, y);
        W += w;
        double line = w;
        for (int axis = 0; axis < 3 && line <= 0.0; ++axis) {   // not on the surface: the two probes inward: row, column, diagonal
            const int dx = axis == 1 ? 0 : 1 - 2 * (k & 1), dy = axis == 0 ? 0 : 1 - 2 * (k >> 1);
            line = cell * surface(x + dx, y + dy) * surface(x + 2 * dx, y + 2 * dy);
            sum += line * (law::kPhotonEdgeNear * field(x + dx, y + dy) + law::kPhotonEdgeFar * field(x + 2 * dx, y + 2 * dy));
            W += line;
        }
    }
    return sum / W;
}

int main() {
    const double eps = 2.220446049250313e-16, stride = 16.0, dist = 3.0, pixel = 0.004;
    double linear = 0.0, border = 0.0, edge[2] = {}, F = 0.0;
    for (int py = 0; py < 64; ++py)
        for (int px = 0; px < 64; ++px) {
            const double ax = (px + 0.5) / stride - 0.5, ay = (py + 0.5) / stride - 0.5;
            // (over the plane, in metres; F also bounds the largest term of a read through two probes)
            const auto field = [&](int x, int y) {
                const double v = 1.0 + 0.4 * (x + 0.5) * stride * pixel - 0.3 * (y + 0.5) * stride * pixel;
                F = std::max(F, 2.0 * std::fabs(v));
                return v;
            };
            const double here = 1.0 + 0.4 * (px + 0.5) * pixel - 0.3 * (py + 0.5) * pixel;
            const auto plane = [&](int, int) { return law::photonPlaneWeight(0.0, dist) * law::photonNormalWeight(1.0); };
            linear = std::max(linear, std::fabs(readAt(ax, ay, field, plane) - here));
            // the same plane in a picture of 4 x 4 cells: the shader's own bounds (a probe past them would hold 100)
            const auto inside = [&](int x, int y) { return law::photonCellInside(x, y, 4, 4) * plane(x, y); };
            const auto held = [&](int x, int y) { return x < 0 || y < 0 || x > 3 || y > 3 ? 100.0 : field(x, y); };
            border = std::max(border, std::fabs(readAt(ax, ay, held, inside) - here));
            // an edge past the pixel, on each of its four sides: the probes beyond it hold 100 and lie on another surface, 1 %
            // of the distance behind (0) or turned to the tolerance (1)
            for (int side = 0; side < 4; ++side)
                for (int kind = 0; kind < 2; ++kind) {
                    const auto beyond = [&](int x, int y) {
                        const int at = side < 2 ? x : y, base = int(std::floor(side < 2 ? ax : ay));
                        return side % 2 ? at < base + 1 : at > base;
                    };
                    const auto lit = [&](int x, int y) { return beyond(x, y) ? 100.0 : field(x, y); };
                    const auto surface = [&](int x, int y) {
                        const bool off = beyond(x, y);
                        return law::photonPlaneWeight(off && kind == 0 ? 0.01 * dist * 1.0000001 : 0.0, dist) *
                               law::photonNormalWeight(off && kind == 1 ? 0.9 : 1.0);
                    };
                    edge[kind] = std::max(edge[kind], std::fabs(readAt(ax, ay, lit, surface) - here));
                }
        }
    const double bound = 16.0 * eps * F;
    check(linear <= bound, "linear_on_a_plane", linear, bound);
    check(border <= bound, "linear_at_the_border", border, bound);
    check(edge[0] <= bound, "linear_at_a_depth_edge", edge[0], bound);
    check(edge[1] <= bound, "linear_at_a_normal_edge", edge[1], bound);
    const double whole = std::fabs(law::photonPlaneWeight(0.0, dist) * law::photonNormalWeight(1.0) - 1.0);
    check(whole <= 16.0 * eps, "whole_on_the_plane", whole, 16.0 * eps);
    std::printf("engine.probe_interp_law: %s\n", gFailed ? "FAILED" : "PASSED");
    return gFailed ? 1 : 0;
}
