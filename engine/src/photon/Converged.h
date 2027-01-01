// Converged.h - WHEN A VIEW OF THE NEW PHOTON HAS CONVERGED (ConvergedStatus, PhotonStatus.h says what it says): the one rule, pure.
// n*, THE VISITS ASKED (cards::settledVisits): a card a change does not meet keeps its mean and only reads light that changed, so it
// holds old light the longest; n* leaves 1 / 255 of it. Counted from the last change, over the cards and the far probes alike.
// THE BOUND: the change's own direct round (the visits are counted from the last card it relit), n* rounds of the slower of the two
// stores (or the smoothed SMAA's count), then the gather's cap, the reflection's, the frame the change is listed in and the two a
// reading is late.
#pragma once

#include "jahshaka/engine/PhotonStatus.h"
#include "photon/cards/CardSchedule.h"

#include <algorithm>
#include <cmath>

namespace jahshaka { namespace engine { namespace detail {

/// THE SMOOTHED SMAA's OWN BOUND, DERIVED FROM ITS LAW (JahSmaaSmooth_ps.glsl): a weight's UNORM16 history H moves
/// toward this frame's target C by ceil(|C - H| / 16) codes a frame, never past it. The distance d -> d - ceil(d /
/// 16) does not grow with d, so the worst start is the whole range, d = 65,535 codes; the frames that walk it to 0
/// are this count (139; the shader's comment bounds it loosely by 16 ln 65535 + 16 = 194). From the first frame
/// whose input stays unchanged, the weights equal C - and the blend draws plain SMAA's picture exactly - after at
/// most this many frames, and never move again. A frame with the gate shut takes C at once (sooner, never later).
constexpr unsigned smaaConvergeFrames() {
    unsigned d = 65535u, n = 0u;
    while (d) { d -= (d + 15u) / 16u; ++n; }
    return n;
}

struct ConvergedInputs {
    bool complete = false;
    unsigned still = 0u;                         ///< the view's frames since the last change
    unsigned gatherCap = 0u, reflectCap = 0u;    ///< the frames a pixel's mean takes to its cap (0: the view has no such part)
    unsigned smoothFrames = 0u;                  ///< a smoothed SMAA's (0: none)
    unsigned cards = 0u, cardVisits = 0u, cardRound = 0u, directRound = 0u;
    unsigned probes = 0u, probeVisits = 0u, probeRound = 0u;   ///< the far probes the rays read
    float reflectance = -1.0f;
    unsigned visitsAsked = 0u;                   ///< 0: n* (a test's own count: the arm converged.visits)
};

inline ConvergedStatus convergedOf(const ConvergedInputs &in) {
    ConvergedStatus s;
    const bool stores = in.cards || in.probes, known = in.reflectance >= 0.0f;
    s.still = in.still;
    s.reflectance = in.reflectance;
    s.visitsAsked = in.visitsAsked ? in.visitsAsked : known ? cards::settledVisits(in.reflectance) : 0u;
    s.visitsLeast = std::min(in.cards ? in.cardVisits : ~0u, in.probes ? in.probeVisits : ~0u);
    if (!stores) s.visitsLeast = 0u;
    s.staleShare = !stores ? 0.0f : known ? float(std::pow(1.0 - (1.0 - double(in.reflectance)) / double(cards::kCapVisits), double(s.visitsLeast))) : 1.0f;
    const bool countable = !stores || s.visitsAsked > 0u;
    s.owed = (in.complete ? 0u : 1u) | (in.still >= in.gatherCap ? 0u : 2u) | (in.still >= in.reflectCap ? 0u : 4u) |
             (!in.cards || (countable && in.cardVisits >= s.visitsAsked) ? 0u : 8u) |
             (!in.probes || (countable && in.probeVisits >= s.visitsAsked) ? 0u : 16u) | (in.still >= in.smoothFrames ? 0u : 32u);
    s.converged = s.owed == 0u;
    if (countable)
        s.bound = std::max({ stores ? s.visitsAsked * std::max(in.cards ? in.cardRound : 0u, in.probes ? in.probeRound : 0u) : 0u, in.smoothFrames }) +
                  (in.cards ? in.directRound : 0u) + in.gatherCap + in.reflectCap + 3u;
    return s;
}

}}}   // namespace jahshaka::engine::detail
