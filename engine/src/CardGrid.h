// THE CARD PICK's FACE GRIDS (GT1-CARDINDEX, the lead's ruling (b) 2026-12-01: spikes/gt1-cardindex/REPORT.md). Pure float
// geometry - no Ogre - so a CPU test reads the law (tests/gi/test_gi_card_face_index.cpp, gi.card_face_index).
//
// jahCardPick (rayquery/include/jah_rq_card.glsl) read EVERY card of the hit's instance on every store read: 75 % of the
// relight frame at photon-room (13.7 ms of 18.3), a wall's 16 cards whole-record copies of which 15 reject the hit's (u, v).
// EVERY CARD COMES FROM A GRID: SurfaceCache::layoutCards cuts each MeshCardDesc into splitU x splitV cards (1..4 each) of ONE
// rectangle - the same frame (u, v, d), the same half sizes, centres on a regular lattice, layout indices consecutive (v
// outer, u inner) - and an instance holds any subset of them (the demand residency evicts single cards: HOLES). So the hit's
// position on the face names its cell. Per instance, ONE RECORD A GRID it holds a card of (5 uvec4, the GPU's layout):
//   [0] rowU  dot( rowU.xyz, p ) + rowU.w = the hit's u across the face IN CELLS (cell a's card's u is that minus a): the
//             cell card's own row - the same xyz floats syncBuffers writes in the card's record - and w = its w plus its
//             column, taken in double from the same floats
//   [1] rowV  the same in v
//   [2] ( the outward axis d's float bits, splitU | splitV << 8 )
//   [3..4] THE CELL TABLE, 16 half-words (cell su + splitU sv; the low half first): the cell's card (its index in the card
//          table), kCardGridHole where the instance holds no card
// THE PICK, a grid: the axis's facing first (a grid whose facing cannot win holds no card that can: one axis, bit for bit);
// then the hit's cell along each axis, floor( f ), and the NEIGHBOUR cell too when f lies within kCardGridEdge (1/64 cell) of
// the edge between them (cardGridSpan): at most 4 cards, each with the full scan's exact tests on its whole record, a tie of
// facings to the LOWER card index. THE ANSWER IS THE FULL SCAN's, BIT FOR BIT: the full scan kept the first card in index
// order with the largest facing of those passing every test; any card passing its own u test has a float u in [0, 1], and
// f - a differs from that u by the rounding of two affine sums (each within 2 ulp of |f| + |w|), so f lies in
// [a - e, a + 1 + e] with e far below 1/64 and the span holds a. The bound: a SPLIT axis's cell is at least 1 m (layoutCards
// splits a side over 128 texels at 64 texels a metre: 2.008 m, halved at least), so |f| < 1e4 for every hit and card within
// 10 km of the world origin, 4 ulp < 0.008 cell; an UNSPLIT axis (one cell, any size) takes its one cell without the span
// test - its card's own test decides, exact at any scale. PRECONDITION: a finite hit position (the callers' are a ray's).
#ifndef JAHSHAKA_ENGINE_CARDGRID_H
#define JAHSHAKA_ENGINE_CARDGRID_H

#include <cmath>
#include <cstddef>
#include <cstring>

namespace jahshaka {
namespace engine {
namespace detail {

constexpr unsigned kCardGridEntries = 5u;             ///< uvec4 entries a grid's record
constexpr unsigned kCardGridCells = 16u;              ///< kCardMaxSplit squared
constexpr unsigned kCardGridHole = 0xFFFFu;           ///< a cell whose card the instance does not hold
constexpr float kCardGridEdge = 1.0f / 64.0f;         ///< a neighbour cell is a candidate within this of its edge

/// ONE ROW OF A GRID: `axis` the card frame's u (or v), `centre` a held cell's card centre, `half` its half size along the
/// axis, `cell` its column (or row). xyz as syncBuffers writes the card record's row (the same float arithmetic); w that
/// row's w plus `cell`, in double from the same floats.
inline void cardGridRow(const float axis[3], const float centre[3], float half, unsigned cell, float out[4]) {
    const float inv = 1.0f / (2.0f * half);
    out[0] = axis[0] * inv;
    out[1] = axis[1] * inv;
    out[2] = axis[2] * inv;
    const double c = double(centre[0]) * axis[0] + double(centre[1]) * axis[1] + double(centre[2]) * axis[2];
    out[3] = float(0.5 - c * double(inv) + double(cell));
}

/// A GRID's RECORD (20 words) begun: its rows, its axis and splits, every cell a hole.
inline void cardGridBegin(const float rowU[4], const float rowV[4], const float d[3], unsigned splitU, unsigned splitV,
                          unsigned *rec) {
    std::memcpy(&rec[0], rowU, 4u * sizeof(float));
    std::memcpy(&rec[4], rowV, 4u * sizeof(float));
    std::memcpy(&rec[8], d, 3u * sizeof(float));
    rec[11] = splitU | (splitV << 8u);
    for (unsigned k = 12u; k < 4u * kCardGridEntries; ++k) rec[k] = kCardGridHole | (kCardGridHole << 16u);
}

/// Cell `cell`'s card: `card` (< kCardGridHole).
inline void cardGridSetCell(unsigned *rec, unsigned cell, unsigned card) {
    unsigned &w = rec[12u + (cell >> 1u)];
    const unsigned shift = 16u * (cell & 1u);
    w = (w & ~(0xFFFFu << shift)) | (card << shift);
}

/// Cell `cell`'s card, kCardGridHole none (the shader's read).
inline unsigned cardGridCell(const unsigned *rec, unsigned cell) {
    return (rec[12u + (cell >> 1u)] >> (16u * (cell & 1u))) & 0xFFFFu;
}

/// WHAT THE BUILDER READS OF A HELD CARD (CardRec's own floats and its grid).
struct CardGridCard {
    float centre[3] = {}, u[3] = {}, v[3] = {}, d[3] = {};
    float halfU = 0.0f, halfV = 0.0f;
    unsigned index = 0u, gridFirst = 0u, splitU = 1u, splitV = 1u;   ///< its layout index, its grid's first, the grid's split
};

/// THE GRIDS OF ONE INSTANCE: `cards` the `n` cards it holds in the card table, in layout order (SurfaceCache's block:
/// a grid's cards are consecutive), card k at table index firstCard + k. Writes one record a grid at `out` (4 x
/// kCardGridEntries words each, the first held card's frame - every cell's floats are the same but its centre) and
/// returns how many. A cell is index - gridFirst: a card the instance does not hold leaves its cell a hole.
inline unsigned buildCardGrids(const CardGridCard *cards, unsigned n, unsigned firstCard, unsigned *out) {
    unsigned grids = 0u;
    unsigned *rec = nullptr;
    for (unsigned k = 0; k < n; ++k) {
        const CardGridCard &c = cards[k];
        const unsigned cell = c.index - c.gridFirst;
        if (!rec || c.gridFirst != cards[k - 1u].gridFirst) {
            rec = out + size_t(grids++) * 4u * kCardGridEntries;
            float rowU[4], rowV[4];
            cardGridRow(c.u, c.centre, c.halfU, cell % c.splitU, rowU);
            cardGridRow(c.v, c.centre, c.halfV, cell / c.splitU, rowV);
            cardGridBegin(rowU, rowV, c.d, c.splitU, c.splitV, rec);
        }
        cardGridSetCell(rec, cell, firstCard + k);
    }
    return grids;
}

/// THE CANDIDATE CELLS ALONG ONE AXIS of `split` cells at the hit's f (the row's value): [lo, hi], one or two cells;
/// false when the hit lies in none. An unsplit axis: its one cell (its card's own test decides). jahCardGridSpan's text.
inline bool cardGridSpan(float f, unsigned split, unsigned &lo, unsigned &hi) {
    lo = hi = 0u;
    if (split <= 1u) return true;
    const float a = std::floor(f - kCardGridEdge), b = std::floor(f + kCardGridEdge);
    if (!(b >= 0.0f && a < float(split))) return false;
    lo = a > 0.0f ? unsigned(a) : 0u;
    hi = b < float(split - 1u) ? unsigned(b) : split - 1u;
    return true;
}

}   // namespace detail
}   // namespace engine
}   // namespace jahshaka

#endif
