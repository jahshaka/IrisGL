// engine.probe_anchor_law - THE NEW GATHER's NINE HARMONICS READ THE COSINE (SPECS/PHOTON_REWRITE_SPEC.md section 4 P1). No device:
// THE SHADER's HEADER jah_photon_sh.glsl IS COMPILED HERE (float as double), its basis, its band factors and its anchor.
// LAW: rays of known radiance and direction, projected and anchored as JahPhotonFilter_cs.glsl does, read back at the probe's
// normal as JahPhotonIntegrate_cs.glsl does, give (1 / pi) SUM( L max(cos, 0) w ), whatever the light: a small source at each of ten
// cosines (nine harmonics alone read it 8 % low to 48 % high) and 64 uneven rays. The error is the arithmetic's: under 100
// sums and products of doubles, 100 eps of the largest partial sum.
// CONTROL: without the anchor the source at the cosine 0.5 reads K(m) / m = (3/32 + m/2 + 15/32 m^2) / m = 0.921875, within
// 1e-5 (the basis' constants have six digits).
// RED ONCE (the lead repo's spikes/photon-rewrite/red-once/probe_anchor_law-anchor-removed.log): photonAnchor answers 0.
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace law {
struct vec3 {
    double x = 0.0, y = 0.0, z = 0.0;
    vec3() {}
    vec3(double a, double b, double c) : x(a), y(b), z(c) {}
};
struct mat3 {
    vec3 c[3];
    mat3(vec3 a, vec3 b, vec3 d) : c{ a, b, d } {}
    const vec3 &operator[](int i) const { return c[i]; }
};
#define float double
#define vec4 double
#include "jah_photon_sh.glsl"
#undef vec4
#undef float

double at(const mat3 &y, int n)
{
    const double v[9] = { photonY0(y), photonY1(y), photonY2(y), photonY3(y), photonY4(y),
                          photonY5(y), photonY6(y), photonY7(y), photonY8(y) };
    return v[n];
}
}   // namespace law

static int gFailed = 0;
static void check(bool ok, const char *what, double got, double bound) {
    std::printf("LAW probe_anchor.%s %.3g <= %.3g%s\n", what, got, bound, ok ? "" : "  FAILED");
    if (!ok) ++gFailed;
}

struct Read { double exact, band, anchored, size; };
/// `n` rays (direction, radiance x solid angle) stored and read at the normal `N`.
static Read readAtNormal(const law::vec3 *dir, const double *light, int n, const law::vec3 &N) {
    double sh[9] = {}, exact = 0.0, size = 0.0;
    for (int i = 0; i < n; ++i) {
        const law::mat3 y = law::photonSh9(dir[i]);
        for (int k = 0; k < 9; ++k) sh[k] += light[i] * law::at(y, k);
        exact += light[i] * std::max(dir[i].x * N.x + dir[i].y * N.y + dir[i].z * N.z, 0.0) / 3.14159265358979323846;
        size += std::fabs(light[i]);
    }
    const law::mat3 y = law::photonSh9(N);
    const auto value = [&] {
        double v = 0.0;
        for (int k = 0; k < 9; ++k) v += sh[k] * law::at(y, k);
        return v;
    };
    for (int k = 0; k < 9; ++k) sh[k] *= law::photonCosineOverPi(k);
    const double band = value();
    sh[0] += law::photonAnchor(exact, band);
    return { exact, band, value(), size };
}

int main() {
    const double eps = 2.220446049250313e-16;
    const law::vec3 N(0.6, 0.64, 0.48), T(0.8, -0.48, -0.36);   // a unit and one across it
    double worst = 0.0, alone = 0.0;
    for (int k = 1; k <= 10; ++k) {
        const double m = 0.1 * k, s = std::sqrt(std::max(1.0 - m * m, 0.0));
        const law::vec3 d(N.x * m + T.x * s, N.y * m + T.y * s, N.z * m + T.z * s);
        const double light = 1.0;
        const Read r = readAtNormal(&d, &light, 1, N);
        worst = std::max(worst, std::fabs(r.anchored - r.exact) / r.size);
        if (k == 5) alone = std::fabs(r.band / r.exact - 0.921875);
    }
    check(worst <= 100.0 * eps, "small_source", worst, 100.0 * eps);
    check(alone <= 1e-5, "control_without_the_anchor", alone, 1e-5);

    law::vec3 dir[64];
    double light[64];
    for (int i = 0; i < 64; ++i) {   // a spiral over the sphere, its light uneven and partly under the surface
        const double z = 1.0 - (2.0 * i + 1.0) / 64.0, r = std::sqrt(1.0 - z * z), a = 2.399963229728653 * i;
        dir[i] = law::vec3(r * std::cos(a), r * std::sin(a), z);
        light[i] = (1.0 + 7.0 * (i % 5 == 0) + 3.0 * std::max(z, 0.0)) * 4.0 * 3.14159265358979323846 / 64.0;
    }
    const Read r = readAtNormal(dir, light, 64, N);
    check(std::fabs(r.anchored - r.exact) <= 100.0 * eps * r.size, "uneven_light", std::fabs(r.anchored - r.exact),
          100.0 * eps * r.size);
    std::printf("engine.probe_anchor_law: %s\n", gFailed ? "FAILED" : "PASSED");
    return gFailed ? 1 : 0;
}
