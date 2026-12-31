// card_follow.cpp - THE CARDS' RECURSIONS FOR A SHELL ROW: engine/src/photon/cards/CardSchedule.h, compiled as it is, asked on the
// command line (gi.card_follow_bound, gi.bounce_not_starved, gi.fast_update, the reference rows). No row holds a figure of its own.
//   card_follow settled <reflectance>                                    the visits that leave at most 1 / 255 of the bounce stale
//   card_follow round <cards> <largest card's texels> <budget>           the frames of a round of visits at the floor
//   card_follow lag                                                      a count's lag in frames, the dearest texel's calls past the charge
//   card_follow shares <reflectance> <direct work> <bounce work> <budget> <screen cap> <frames>   a step's share shown, a line a frame
#include "photon/cards/CardSchedule.h"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace jahshaka::engine::cards;

int main(int argc, char **argv) {
    const std::string verb = argc > 1 ? argv[1] : "";
    if (verb == "settled" && argc == 3) {
        const unsigned n = settledVisits(std::atof(argv[2]));
        std::printf("%u\n", n);
        return n ? 0 : 1;
    }
    if (verb == "round" && argc == 5) {
        const unsigned n = packedRound(std::strtoull(argv[2], nullptr, 10), std::strtoull(argv[3], nullptr, 10), std::strtoull(argv[4], nullptr, 10), 0u);
        std::printf("%u\n", n);
        return n ? 0 : 1;
    }
    if (verb == "lag" && argc == 2) {
        std::printf("%u %u\n", kCountLag, kOpenExcess);
        return 0;
    }
    if (verb == "shares" && argc == 8) {
        const auto whole = [&](int k) { return std::strtoull(argv[k], nullptr, 10); };
        const std::vector<double> s = followShares(std::atof(argv[2]), whole(3), whole(4), whole(5), unsigned(whole(6)), unsigned(whole(7)));
        for (double v : s) std::printf("%.9f\n", v);
        return s.empty() ? 1 : 0;
    }
    std::fprintf(stderr, "card_follow settled <reflectance> | round <cards> <texels> <budget> | shares <reflectance> <direct> <bounce> <budget> <screen cap> <frames>\n");
    return 2;
}
