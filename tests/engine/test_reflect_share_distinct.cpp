// engine.reflect_share_distinct - THE FILTER COUNTS NO TEXEL TWICE: the shaders' jah_reflect_texels.glsl COMPILED as C++. The filtered light
// is a sum of C_t x the texel t, so its variance is the sum over DISTINCT texels of C_t^2 times each one's; the filter's shader adds w^2 a tap,
// which is that sum only where no two taps are one texel. For every place of a 23 x 17 and a 24 x 18 picture traced at every pixel and at
// every other, and reaches from 1 to 8.875 (the widest lobe's, past the texel's own):
//   (1) the taps' sum of w^2 and the distinct texels' sum of ( sum of w )^2 are one number, to rounding;
//   (2) every tap is in the picture, and the pixel's own texel is read wherever it is traced;
//   (3) at a reach of 1 the weights are the line's between the texels about it, and sum to 1 inside the picture;
//   (4) the last traced column and row are read whole by the one texel there (the share is 1, where a tap moved in from past the border would
//       count that texel four times: 0.39).
// RED ONCE: jahReflectInside's place taken by a clamp onto the border (in this row's own copy of the loop, its arm below, run every time).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

using std::abs;
using std::max;
using std::min;
#define float double
#include "jah_reflect_texels.glsl"
#undef float

static int gFail = 0;
static void check(bool ok, const char *what) { std::printf("  %s: %s\n", ok ? "ok  " : "FAIL", what); gFail += !ok; }

struct Sums { double taps = 0, distinct = 0, weight = 0; bool inside = true, own = false; };

/// The filter's loop (JahPhotonReflect_cs.glsl) on an empty, flat picture; `moved`: a tap past the border is moved onto it.
static Sums sums(int px, int py, int w, int h, int side, double wide, bool moved)
{
    const int atX = px / side, atY = py / side, nX = (w + side - 1) / side, nY = (h + side - 1) / side;
    const double offX = double(px - atX * side) / side, offY = double(py - atY * side) / side;
    const int stride = jahReflectStride(wide);
    std::map<std::pair<int, int>, double> read;
    Sums s;
    for (int j = kReflectTapFirst; j <= kReflectTapLast; ++j)
        for (int i = kReflectTapFirst; i <= kReflectTapLast; ++i) {
            int x = jahReflectTap(atX, i, stride), y = jahReflectTap(atY, j, stride);
            const double c = jahReflectTent(i * stride - offX, wide) * jahReflectTent(j * stride - offY, wide);
            if (!(c > 0.0)) continue;
            if (!jahReflectInside(x, nX) || !jahReflectInside(y, nY)) {
                if (!moved) continue;
                x = std::min(std::max(x, 0), nX - 1), y = std::min(std::max(y, 0), nY - 1);
            }
            s.inside = s.inside && x >= 0 && y >= 0 && x < nX && y < nY;
            s.taps += c * c;
            s.weight += c;
            read[{ x, y }] += c;
        }
    for (const auto &t : read) s.distinct += t.second * t.second;
    s.own = read.count({ atX, atY }) != 0;
    return s;
}

int main()
{
    bool once = true, inside = true, own = true, line = true;
    double worstMoved = 0.0;
    for (int size = 0; size < 2; ++size)
        for (int side = 1; side <= 2; ++side)
            for (int k = 0; k <= 63; ++k) {
                const double reach = 1.0 + k * 0.125 / side;
                const int w = 23 + size, h = 17 + size;
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x) {
                        const Sums s = sums(x, y, w, h, side, reach, false), m = sums(x, y, w, h, side, reach, true);
                        once = once && std::fabs(s.taps - s.distinct) <= 1e-12 * s.taps;
                        inside = inside && s.inside;
                        own = own && s.own;
                        if (k == 0 && x / side + 1 < (w + side - 1) / side && y / side + 1 < (h + side - 1) / side) line = line && std::fabs(s.weight - 1.0) < 1e-12;
                        worstMoved = std::max(worstMoved, m.distinct / m.taps - 1.0);
                    }
            }
    check(once, "(1) the taps' squared weights are the distinct texels'");
    check(worstMoved > 1.0, "(1) the arm: taps moved onto the border are counted twice there, and read so");
    check(inside, "(2) every tap is a texel of the picture");
    check(own, "(2) the pixel's own texel is among them");
    check(line, "(3) a reach of 1 is the line between the texels");
    const Sums last = sums(23, 17, 24, 18, 2, 1.0, false);
    check(std::fabs(last.distinct / (last.weight * last.weight) - 1.0) < 1e-12, "(4) the last traced column and row: one texel, a share of 1");
    std::printf("engine.reflect_share_distinct: %s\n", gFail ? "FAILED" : "PASSED");
    return gFail ? 1 : 0;
}
