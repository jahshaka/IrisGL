// THE NOTICE's ROWS (SHADER-SYSTEM-1 stage 7.4b-1): the one rule over the published sets (jahshaka/engine/Shaders.h).
#include "jahshaka/engine/Shaders.h"

#include <algorithm>

namespace jahshaka { namespace engine {

std::vector<BuildProgressRow> buildProgressRows(const AsyncShaderStats &now, const std::vector<BuildProgressRow> &prev)
{
    std::vector<BuildProgressRow> rows;
    for (const AsyncShaderStats::BuildSet &set : now.sets) {
        BuildProgressRow r[2];
        bool open = false;
        for (unsigned i = 0; i < 2; ++i) {
            const AsyncShaderStats::BuildSet::Batch &b = set.batches[i];
            r[i].name = set.name;
            r[i].batch = i;
            r[i].landed = b.landed;
            r[i].total = b.total;
            // THE NEVER-ZERO RULE: inFlight is the set's work not landed yet (>= 1 while any is queued or running)
            r[i].remaining = std::max(b.total > b.landed ? b.total - b.landed : 0u, b.inFlight);
            r[i].intakeOpen = b.intakeOpen;
            r[i].building = set.building;
            open = open || !r[i].done();
        }
        if (open) {
            rows.push_back(r[0]);
            if (!r[1].done()) rows.push_back(r[1]);
            continue;
        }
        // NOTHING OPEN: shown done ONE more answer, when the caller's previous answer still showed the set working
        if (std::any_of(prev.begin(), prev.end(), [&](const BuildProgressRow &p) { return p.name == set.name && !p.done(); }))
            rows.push_back(r[0]);
    }
    return rows;
}

}} // namespace jahshaka::engine
