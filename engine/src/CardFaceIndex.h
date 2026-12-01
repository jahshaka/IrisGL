// THE CARD PICK's FACE INDEX (GT1-CARDINDEX, the lead's ruling 2026-12-01: spikes/gt1-s8/REPORT-L2.md § 2). Pure float
// geometry - no Ogre - so a CPU test reads the law (tests/gi/test_gi_card_face_index.cpp, gi.card_face_index).
//
// jahCardPick (rayquery/include/jah_rq_card.glsl) scanned EVERY card of the hit's instance on every store read: 75 % of the
// relight frame at photon-room (13.7 ms of 18.3). A card can win only when its outward axis faces the hit's normal by more
// than 0.05, so the instance's cards are listed by FACE BUCKET (CardRec::bucket: the axis of the outward axis's largest
// component and its sign - any partition serves the law below) and each bucket carries a CONE that bounds its axes: its
// unit centre c and the VISIT THRESHOLD w. The pick reads a bucket only when dot( c, n ) > w; w is chosen so that a skipped
// bucket holds no card whose float facing could pass 0.05:
//   theta = the largest angle between c and a bucket axis; L = the largest axis length; the margin m = 1e-4;
//   skip (dot( c, n ) <= w, w = cos( theta + acos( 0.05 / L - m ) ) - m)  =>  angle( c, n ) > theta + acos( 0.05 / L - m )
//   =>  every axis a of the bucket: angle( a, n ) > acos( 0.05 / L - m)  =>  dot( a, n ) < 0.05 - m L  <  0.05,
// the two margins m far above the float error of the shader's dot products (~1e-6 at unit vectors); a cone that cannot be
// bounded below pi visits always (w = -2), a bucket with no card or no axis that can face never (w = 2).
// THE ANSWER IS THE FULL SCAN's, BIT FOR BIT: the full scan kept the FIRST card in index order with the largest facing of
// those passing every test (strict >); the bucketed scan visits out of index order and takes a card when its facing is
// larger OR EQUAL WITH A LOWER INDEX - the same argmax, the same tie-break, every compared value the same expression of
// the same record (the law's row). PRECONDITION: a finite normal (the callers' are: jah_rq_geom.glsl's guarded cross, or
// the reversed unit ray) and finite axes (a rotation of a unit axis: SurfaceCache::layoutCards).
#ifndef JAHSHAKA_ENGINE_CARDFACEINDEX_H
#define JAHSHAKA_ENGINE_CARDFACEINDEX_H

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace jahshaka {
namespace engine {
namespace detail {

constexpr unsigned kCardFaceBuckets = 6u;

/// ONE INSTANCE's INDEX, relative to its first card: bucket b's cards are order[first[b] .. first[b] + count[b]) (offsets
/// into the instance's card block, ascending within a bucket), its cone ( c.xyz, w ). The GPU record is its 144 bytes:
/// 6 (first, count) then 6 cones (SurfaceCache::syncBuffers, jah_rq_card_bindings.glsl).
struct CardFaceIndex {
    std::array<unsigned, kCardFaceBuckets> first{}, count{};
    std::array<std::array<float, 4>, kCardFaceBuckets> cone{};
    std::vector<unsigned> order;
};

/// Builds `out` over `n` cards: `axes` 3 floats a card (the outward axes as the card records carry them), `buckets` one
/// a card (< kCardFaceBuckets). O(n): a counting sort and one cone a bucket.
inline void buildCardFaceIndex(const float *axes, const unsigned char *buckets, unsigned n, CardFaceIndex &out) {
    constexpr double kMargin = 1e-4;
    constexpr double kFacing = 0.05;   // jahCardPick's facing floor
    const double kPi = std::acos(-1.0);
    out.first.fill(0u);
    out.count.fill(0u);
    for (unsigned k = 0; k < n; ++k) ++out.count[std::min<unsigned>(buckets[k], kCardFaceBuckets - 1u)];
    for (unsigned b = 1; b < kCardFaceBuckets; ++b) out.first[b] = out.first[b - 1u] + out.count[b - 1u];
    std::array<unsigned, kCardFaceBuckets> at = out.first;
    out.order.assign(n, 0u);
    for (unsigned k = 0; k < n; ++k) out.order[at[std::min<unsigned>(buckets[k], kCardFaceBuckets - 1u)]++] = k;
    for (unsigned b = 0; b < kCardFaceBuckets; ++b) {
        std::array<float, 4> &cone = out.cone[b];
        cone = { 0.0f, 0.0f, 0.0f, 2.0f };   // no card that can face: never visited
        double s[3] = { 0.0, 0.0, 0.0 }, lenMax = 0.0;
        for (unsigned j = 0; j < out.count[b]; ++j) {
            const float *a = &axes[3u * out.order[out.first[b] + j]];
            const double len = std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2]);
            if (!(len > 0.0)) continue;   // a zero axis faces nothing
            for (unsigned i = 0; i < 3u; ++i) s[i] += a[i] / len;
            lenMax = std::max(lenMax, len);
        }
        if (!(lenMax > 0.0)) continue;
        const double sLen = std::sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
        if (!(sLen > 0.0)) {
            cone[3] = -2.0f;   // axes that cancel: no centre bounds them
            continue;
        }
        const double c[3] = { s[0] / sLen, s[1] / sLen, s[2] / sLen };
        double theta = 0.0;
        for (unsigned j = 0; j < out.count[b]; ++j) {
            const float *a = &axes[3u * out.order[out.first[b] + j]];
            const double len = std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2]);
            if (!(len > 0.0)) continue;
            const double d = (c[0] * a[0] + c[1] * a[1] + c[2] * a[2]) / len;
            theta = std::max(theta, std::acos(std::max(-1.0, std::min(1.0, d))));
        }
        const double reach = theta + std::acos(std::max(-1.0, std::min(1.0, kFacing / lenMax - kMargin)));
        cone[0] = float(c[0]);
        cone[1] = float(c[1]);
        cone[2] = float(c[2]);
        cone[3] = reach >= kPi ? -2.0f : float(std::cos(reach) - kMargin);
    }
}

}  // namespace detail
}  // namespace engine
}  // namespace jahshaka

#endif
