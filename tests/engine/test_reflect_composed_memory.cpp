// engine.reflect_composed_memory - THE REFLECTION REMEMBERS WHAT IT DREW: the shaders' jah_reflect_memory.glsl COMPILED as C++ (float as
// double; its text is plain scalar). The laws, with N = 1 + 11 ( 1 - p ), p the pixel's exact part times its hit's:
//   (1) a mirror whose hit drew nothing keeps ONE frame: no noise, so no memory and no lag;
//   (2) p < 1, so N > 1, wherever a part of the answer was drawn: the hit's own ray, a fifth lamp, an area light; and a rough pixel (its
//       own draw) keeps 12 whatever its hit;
//   (3) N follows each drawn part, never falls as one grows, and no step of a sweep moves it by more than the sweep's own step x 11;
//   (4) a pixel's state comes back from its word within a step of each field, the two that are rounded by chance right in the mean.
//   (5) the thing's place: `past` is thrown / ( thrown + dist ), 1 for the sky, and gives the length back.
// RED ONCE: jahReflectMemory reading the pixel's part alone (a mirror of a rough hit then keeps one frame).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

using std::max;
using std::min;
using uint = uint32_t;
using std::exp2;
using std::log2;
static double clamp(double x, double lo, double hi) { return std::min(std::max(x, lo), hi); }
#define float double
#include "jah_reflect_memory.glsl"
#undef float

static int gFail = 0;
static void check(bool ok, const char *what) { std::printf("  %s: %s\n", ok ? "ok  " : "FAIL", what); gFail += !ok; }

int main()
{
    check(jahReflectMemory(1.0, jahReflectHitExact(0.0, 0.5, 0.0, 3.0)) == 1.0, "(1) a mirror of a hit with nothing drawn keeps one frame");
    check(jahReflectMemory(1.0, jahReflectHitExact(0.0, 0.5, 0.0, 0.0)) == 1.0, "(1) and where no lamp reaches the hit");
    check(jahReflectMemory(1.0, jahReflectHitExact(0.04, 0.5, 0.0, 3.0)) > 1.0, "(2) the hit's own ray");
    check(jahReflectMemory(1.0, jahReflectHitExact(0.0, 0.5, 0.01, 3.0)) > 1.0, "(2) a fifth lamp");
    check(jahReflectMemory(1.0, jahReflectHitExact(0.9, 0.0, 0.0, 1.0)) == 12.0, "(2) a mirror of a metal whose ray is drawn keeps 12");
    check(jahReflectMemory(0.0, 1.0) == 12.0 && jahReflectMemory(0.0, 0.3) == 12.0, "(2) a rough pixel keeps 12 whatever its hit");
    bool rises = true, smooth = true;
    const int steps = 10000;
    for (int part = 0; part < 2; ++part) {
        double was = 1.0;
        for (int i = 0; i <= steps; ++i) {
            const double x = double(i) / steps, n = jahReflectMemory(1.0, part ? jahReflectHitExact(x, 1.0 - x, 0.3, 1.0) : jahReflectHitExact(0.2, 0.8, x, 1.0));
            if (i) rises = rises && n >= was - 1e-9, smooth = smooth && n - was <= 11.0 / steps + 1e-9;
            was = n;
        }
    }
    check(rises, "(3) N never falls as a drawn part grows");
    check(smooth, "(3) and moves by no more than 11 x the part's step");
    bool back = true;
    for (int i = 0; i < 4000; ++i) {
        const double n = 1.0 + 11.0 * (i % 97) / 96.0, N = 1.0 + 11.0 * (i % 89) / 88.0, r = (i % 83) / 82.0, s = 7.9 * (i % 79) / 78.0;
        const uint w = jahReflectPack(n, N, r, s, 0.5, 0.5);
        back = back && std::fabs(jahReflectHeld(w) - n) <= 0.1251 && std::fabs(jahReflectCap(w) - N) <= 0.1251 && std::fabs(jahReflectPastOf(w) - r) <= 0.00049 &&
               std::fabs(jahReflectSpread(w) - s) <= 0.0045 * s + 1e-9;
    }
    check(back, "(4) the state's fields come back within half a step");
    double mean = 0.0, wide = 0.0;
    for (int i = 0; i < 1000; ++i) {
        const double u = (i + 0.5) / 1000.0;
        mean += jahReflectPastOf(jahReflectPack(1.0, 1.0, 0.3303, 0.0, u, 0.0)) / 1000.0;
        wide += jahReflectSpread(jahReflectPack(1.0, 1.0, 0.0, 0.1234, 0.0, u)) / 1000.0;
    }
    check(std::fabs(mean - 0.3303) < 2e-6 && std::fabs(wide / 0.1234 - 1.0) < 2e-5, "(4) the place and the spread are right in the mean");
    check(jahReflectPast(0.0, 2.0) == 0.0 && jahReflectPast(1e6, 2.0) > 0.99999 && std::fabs(jahReflectThrow(jahReflectPast(7.0, 2.0), 2.0) - 7.0) < 1e-9, "(5) the thing's place");
    std::printf("engine.reflect_composed_memory: %s\n", gFail ? "FAILED" : "PASSED");
    return gFail ? 1 : 0;
}
