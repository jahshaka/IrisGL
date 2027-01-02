// engine.reflect_mis_expectation_photon / engine.reflect_white_furnace_photon - THE NEW PHOTON's REFLECTION RAY AND ITS LIGHT SAMPLING ARE
// ONE ESTIMATOR, AND ITS DRAW's GAIN IS THE LOBE (the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P4). The twins of test_reflect_mis.cpp,
// whose laws they keep: the switch-over gives them the names. CPU only: the SHIPPED jah_reflect_lobe.glsl and jah_photon_emitters.glsl
// (with the texts they stand on) compiled as C++; the two weights of rq_photon_reflect.comp's main (`photonEmitShare`, `toward`) are modelled
// in sample() line for line, and source.reflect_one_emission holds the shader to them.
//   mis: the lobe's draw and the draw toward an emitter, each weighed by the balance heuristic, have the lobe's own mean, in BOTH of the lobe's parts:
//     over the same draws, the mean of (the pair - the lobe's draw alone) is 0 within 4 of its own standard errors, at alpha 0.01 to 0.6 x
//     N.V 0.05 to 1, the surface's plane on the normal and tilted 15 degrees. The table holds two emitters whose cones overlap, and an opening
//     and a lamp's image, which this draw never takes. CONTROL: with the emission whole in both (the arm reflect.emitterTwice) it reads high.
//     NO FLASH: of an emitter far down the lobe's tail no sample of the pair is over twice the emitter's solid angle times the lobe's most toward it
//     (each of the two weights is at most the lobe there over the draw's density, 1 / the solid angle); the lobe's draw alone is over 20 times that.
//   furnace: under a white field each part's gain has the mean 1: what it is divided by is the part's own reflectance, here by a quadrature
//     independent of the draw. Within 4 standard errors and the quadrature's own error (its change when its grid is halved).
// usage: test_photon_reflect_mis mis|furnace
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

#include "glsl_as_cpp.h"
#include "SpecularAlbedo.h"
#define JAH_SPEC_ALBEDO(k) (::Ogre::SpecularAlbedo::kTable[(k)])
namespace jahglsl {
inline vec2 max(vec2 a, vec2 b) { return vec2(max(a.x, b.x), max(a.y, b.y)); }
inline vec2 operator/(vec2 a, vec2 b) { return vec2(a.x / b.x, a.y / b.y); }
const uint kJahHitLightWords = 32u;
uint gTable[96];
struct JahHitTableRef {
    const uint *u;
    explicit JahHitTableRef(uvec2) : u(gTable) {}
};
#define JAH_HIT_TABLE uvec2(1u, 1u)
#include "jah_photon_reflect_mis_texts.h"
}   // namespace jahglsl

namespace {
using namespace jahglsl;
int gFail = 0;
void check(bool ok, const char *what) { std::printf("%s: %s\n", ok ? "ok" : "FAIL", what); gFail += !ok; }
const double kPi = 3.14159265358979323846;
const float kAlpha[] = { 0.01f, 0.1f, 0.3f, 0.6f }, kMu[] = { 0.05f, 0.3f, 0.7f, 1.0f }, kTilt[] = { 0.0f, 15.0f };
const float kLight[2] = { 1.0f, 0.4f };

// the two parts' reflectance, by the GGX normals' own uniforms (the last of them, where the grazing normals are, in steps that close on 1): int G2 / ( 4 mu ) D dw, the part's Schlick term in it
void reflectance(double alpha, double mu, int n, double out[2])
{
    const double a2 = alpha * alpha, vx = std::sqrt(1.0 - mu * mu);
    const auto lambda = [a2](double c) { return (std::sqrt(a2 + (1.0 - a2) * c * c) - c) / (2.0 * c); };
    out[0] = out[1] = 0.0;
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            const double left = 1.0 - (i + 0.5) / n, xi = 1.0 - left * left * left * left, phi = 2.0 * kPi * (j + 0.5) / n, t2 = a2 * xi / (left * left * left * left), ch = 1.0 / std::sqrt(1.0 + t2);
            const double vh = vx * std::sqrt(1.0 - ch * ch) * std::cos(phi) + mu * ch, lz = 2.0 * vh * ch - mu;
            if (!(vh > 0.0) || !(lz > 0.0)) continue;
            const double f = vh / (mu * ch) / (1.0 + lambda(mu) + lambda(lz)) / (double(n) * n) * 4.0 * left * left * left, F = std::pow(1.0 - vh, 5.0);
            out[0] += f * (1.0 - F);
            out[1] += f * F;
        }
}
struct Mean {
    double s = 0.0, s2 = 0.0; long n = 0;
    void add(double x) { s += x; s2 += x * x; ++n; }
    double mean() const { return s / n; }
    double se() const { return std::sqrt(std::fmax(s2 / n - mean() * mean(), 0.0) / (n - 1)); }
};
struct View { vec3 N, G, V; };
View viewAt(float mu, float tilt)
{
    const float t = float(tilt * kPi / 180.0);
    return { vec3(0.0f, 0.0f, 1.0f), vec3(std::sin(t), 0.0f, std::cos(t)), vec3(std::sqrt(std::fmax(0.0f, 1.0f - mu * mu)), 0.0f, mu) };
}

// the table: two emitters about the mirror's direction R (cones of 10 and 12 degrees, 3 and 8 off it), an opening and a lamp's image on R
JahEmitterCone gCone[2];
void setTable(vec3 R)
{
    std::memset(gTable, 0, sizeof gTable);
    gTable[2] = 90u; gTable[5] = 8u; gTable[6] = 4u;
    vec3 X, Y;
    jahReflectFrame(R, X, Y);
    const double off[4] = { 3.0, -8.0, 0.0, 0.0 }, half[4] = { 10.0, 12.0, 20.0, 20.0 };
    const float light[4] = { kLight[0], kLight[1], 50.0f, 50.0f };
    const uint slot[4] = { 7u, 8u, kJahPortalSlot, kJahImageSlot };
    for (int k = 0; k < 4; ++k) {
        const vec3 c = (R * float(std::cos(off[k] * kPi / 180.0)) + Y * float(std::sin(off[k] * kPi / 180.0))) * 3.0f;
        const float r = 3.0f * float(std::sin(half[k] * kPi / 180.0)), w[12] = { c.x, c.y, c.z, r, light[k], light[k], light[k], 0.0f, c.x, c.y, c.z, r };
        for (int i = 0; i < 12; ++i) gTable[8 + 12 * k + i] = floatBitsToUint(w[i]);
        gTable[8 + 12 * k + 7] = slot[k];
        if (k < 2) gCone[k] = jahEmitterConeFrom(jahEmitterAt(uint(k), false), vec3(0.0f, 0.0f, 0.0f));
    }
}
// what a ray along L meets: the first emitter stands before the second
double emission(const View &s, vec3 L)
{
    if (!(dot(L, s.G) > 0.0f)) return 0.0;
    return jahEmitterConeHolds(gCone[0], s.G, L) ? kLight[0] : jahEmitterConeHolds(gCone[1], s.G, L) ? kLight[1] : 0.0;
}
// ONE PIXEL's SAMPLE (rq_photon_reflect.comp main): the pair's two parts and the lobe's draw alone
void sample(const View &s, float alpha, vec2 ab, vec2 u, vec2 a, vec2 b, bool twice, double pair[2], double alone[2])
{
    const vec3 x(0.0f, 0.0f, 0.0f);
    vec2 gain(0.0f, 0.0f), toward(0.0f, 0.0f);
    const vec3 L = jahReflectLobeDraw(s.N, s.G, s.V, alpha, ab, u, gain);
    float share = 1.0f;
    const PhotonEmitterPick pick = photonEmitterPick(x, s.N, s.G, s.V, alpha, L, a, b);
    if (pick.pdf > 0.0f) {
        const float q = jahReflectFoldedPdf(s.N, s.G, s.V, L, alpha);
        share = twice ? 1.0f : q / max(q + pick.beside, 1e-9f);
        float there = 0.0f;
        if (dot(pick.way, s.G) > 0.0f) toward = jahReflectLobeAt(s.N, s.G, s.V, pick.way, alpha, ab, there);
        const float w = max(toward.x, toward.y) > 0.0f ? 1.0f / ((twice ? 0.0f : there) + pick.pdf) : 0.0f;
        toward = toward * w;
    }
    const double E = emission(s, L), Ew = pick.pdf > 0.0f ? emission(s, pick.way) : 0.0;
    alone[0] = gain.x * E; alone[1] = gain.y * E;
    pair[0] = gain.x * share * E + toward.x * Ew; pair[1] = gain.y * share * E + toward.y * Ew;
}

// the far emitter: a cone of 10 degrees, 95 degrees off the mirror direction of a lobe of roughness 0.3, toward the eye's side
void flash()
{
    const View s = viewAt(0.7f, 0.0f);
    const float alpha = 0.09f;
    double r[2];
    reflectance(alpha, 0.7, 1024, r);
    const vec2 ab = vec2(float(r[0]), float(r[1]));
    setTable(s.N);
    const double t = 50.0 * kPi / 180.0, half = 10.0 * kPi / 180.0;
    const float c[4] = { 3.0f * float(std::sin(t)), 0.0f, 3.0f * float(std::cos(t)), 3.0f * float(std::sin(half)) };
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i < 4; ++i) gTable[8 + 12 * k + i] = gTable[16 + 12 * k + i] = floatBitsToUint(c[i]);
    gTable[6] = 1u;
    gCone[0] = gCone[1] = jahEmitterConeFrom(jahEmitterAt(0u, false), vec3(0.0f, 0.0f, 0.0f));
    std::mt19937 rng(7u);
    std::uniform_real_distribution<float> U(0.0f, 0.9999999f);
    double lobe = 0.0, most = 0.0, alone = 0.0;
    vec3 X, Y;
    jahReflectFrame(gCone[0].axis, X, Y);
    for (int i = 0; i < 20000; ++i) {
        float q = 0.0f;
        const vec2 f = jahReflectLobeAt(s.N, s.G, s.V, jahConeDraw(gCone[0].axis, X, Y, gCone[0].cosMax, U(rng), U(rng)), alpha, ab, q);
        lobe = std::fmax(lobe, f.x);
    }
    for (long i = 0; i < 1L << 20; ++i) {
        double pair[2], one[2];
        const vec2 u(U(rng), U(rng)), a(U(rng), U(rng)), b(U(rng), U(rng));
        sample(s, alpha, ab, u, a, b, false, pair, one);
        most = std::fmax(most, pair[0]); alone = std::fmax(alone, one[0]);
    }
    const double bar = 2.0 * gCone[0].omega * lobe * kLight[0];
    std::printf("  the far emitter: the pair's largest sample %.3e within %.3e, the lobe's draw alone %.3e\n", most, bar, alone);
    check(most > 0.0 && most <= bar * 1.02, "no sample of the pair is a flash (2 %: the lobe's most is itself drawn)");
    check(alone > 20.0 * bar, "CONTROL: the lobe's draw alone is one");
}

int run(bool furnace)
{
    std::mt19937 rng(20270101u);
    std::uniform_real_distribution<float> U(0.0f, 0.9999999f);
    const long n = furnace ? 1L << 19 : 1L << 17;
    double control = 0.0, spread = 0.0, most = 0.0;
    for (float tilt : kTilt)
        for (float alpha : kAlpha)
            for (float mu : kMu) {
                const View s = viewAt(mu, tilt);
                double fine[2], coarse[2];
                reflectance(alpha, mu, 1024, fine);
                reflectance(alpha, mu, 512, coarse);
                const vec2 ab = vec2(float(fine[0]), float(fine[1]));
                setTable(reflect(-s.V, s.N));
                Mean d[2], g[2], two, plain;
                for (long i = 0; i < n; ++i) {
                    vec2 u(U(rng), U(rng));
                    if (furnace) {   // (the radius drawn as the table's steps are, toward the grazing normals: F0 B's part at a narrow lobe lies in 1e-4 of the draws)
                        const double left = 1.0 - u.x, weight = 4.0 * left * left * left;
                        u.x = std::fmin(float(1.0 - left * left * left * left), 0.9999999f);
                        vec2 gain(0.0f, 0.0f);
                        const vec3 L = jahReflectLobeDraw(s.N, s.G, s.V, alpha, ab, u, gain);
                        g[0].add(gain.x * weight); g[1].add(gain.y * weight);
                        plain.add(gain.x > 0.0f ? (1.0 - std::pow(1.0 - double(dot(s.V, normalize(s.V + L))), 5.0)) * weight / fine[0] : 0.0);
                        continue;
                    }
                    const vec2 a(U(rng), U(rng)), b(U(rng), U(rng));
                    double pair[2], alone[2];
                    sample(s, alpha, ab, u, a, b, false, pair, alone);
                    for (int k = 0; k < 2; ++k) d[k].add(pair[k] - alone[k]);
                    most = std::fmax(most, std::fabs(pair[0] - alone[0]));
                    sample(s, alpha, ab, u, a, b, true, pair, alone);
                    two.add(pair[0] - alone[0]);
                }
                for (int k = 0; k < 2; ++k) {
                    const double off = furnace ? g[k].mean() - fine[k] / std::fmax(fine[k], 1e-6) : d[k].mean();   // (a part under the gain's guard, 1e-6, is divided by the guard)
                    const double bar = furnace ? 4.0 * g[k].se() + std::fabs(fine[k] - coarse[k]) / fine[k] + 1e-5 : 4.0 * d[k].se() + 1e-6;
                    char what[200];
                    std::snprintf(what, sizeof what, "%s alpha %.2f N.V %.2f tilt %2.0f part %c: %+.2e within %.2e", furnace ? "the gain's mean less 1," : "the pair less the lobe,",
                                  alpha, mu, tilt, 'A' + k, off, bar);
                    check(std::fabs(off) <= bar, what);
                }
                if (furnace && tilt == 0.0f) control = std::fmax(control, (plain.mean() - 1.0) / (plain.se() + 1e-12));
                if (furnace) spread = std::fmax(spread, g[0].se() * std::sqrt(double(n)));
                else control = std::fmax(control, two.mean() / (two.se() + 1e-12));
            }
    if (furnace) {
        check(spread > 0.01, "CONTROL: the gain is no constant");
        check(control > 20.0, "CONTROL: a gain without the masking of the way out reads high, past 20 standard errors");
    } else {
        check(most > 0.1, "CONTROL: the two estimators are not one sample");
        check(control > 20.0, "CONTROL: an emission whole in both reads high, past 20 standard errors");
        vec2 gain(0.0f, 0.0f);
        const View s = viewAt(0.5f, 0.0f);
        const vec3 L = jahReflectLobeDraw(s.N, s.G, s.V, kMirrorPackAlpha, vec2(0.5f, 0.5f), vec2(0.3f, 0.9f), gain), R = reflect(-s.V, s.N);
        check(gain.x == 1.0f && gain.y == 1.0f && dot(L - R, L - R) == 0.0f, "a mirror's draw is its mirror direction, whole");
        flash();
    }
    std::printf("engine.%s: %s\n", furnace ? "reflect_white_furnace_photon" : "reflect_mis_expectation_photon", gFail ? "FAILED" : "PASSED");
    return gFail ? 1 : 0;
}
}   // namespace

int main(int argc, char **argv) { return run(argc > 1 && !std::strcmp(argv[1], "furnace")); }
