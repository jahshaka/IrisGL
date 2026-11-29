#pragma once
// THE SETS' COUNTS (SHADER-SYSTEM-1 stage 7.4a; the notice's ONE engine fact): while shaders, ray pipelines or textures
// build in the background the product SAYS SO - "n of m" a set - and every host reads the same numbers from the engine's
// publish (AsyncShaderStats::sets; Shaders.h names the five sets and the rules). ONE BuildBatches per set, fed once a
// publish with its class's running totals (requests, landings) and what is in flight now:
//   * a request while the newest batch's intake is open joins it (its total rises); the intake CLOSES after
//     kQuietFramesToClose publishes with no new request, and the total is then FIXED; a request after the close opens
//     the NEXT batch (the newest two published);
//   * a batch's landings are the set's landings past the requests that came before it, at most its total (the set's
//     landings fill its batches oldest first): neither `landed` nor `total` ever falls;
//   * `inFlight` is the set's own count of work not landed (queued + running + awaiting its publish), carried on every
//     batch, so a reader computes the remaining that never reads zero while work remains (Shaders.h).
// FRAMES, never time: the close counts publishes. The law is a CPU row: engine.build_sets (tests/engine/test_build_sets.cpp).
#include "jahshaka/engine/Shaders.h"

#include <algorithm>

namespace jahshaka { namespace engine {

class BuildBatches {
public:
    /// The publishes with no new request that close a batch's intake.
    static constexpr unsigned kQuietFramesToClose = 2u;

    /// One publish: the set's requests and landings so far (running totals that never fall) and its work in flight now.
    void feed(unsigned long long requests, unsigned long long landed, unsigned inFlight)
    {
        const unsigned long long fresh = requests > mRequests ? requests - mRequests : 0ull;
        if (fresh > 0ull) {
            if (!mBatch[0].intakeOpen) {   // the next batch opens after every request before it
                mBatch[1] = mBatch[0];
                mBatch[0] = Open{ mRequests, 0u, true };
            }
            mBatch[0].total += unsigned(fresh);
            mQuiet = 0u;
        } else if (mBatch[0].intakeOpen && ++mQuiet >= kQuietFramesToClose) {
            mBatch[0].intakeOpen = false;
        }
        mRequests = std::max(mRequests, requests);
        mLanded = std::max(mLanded, landed);
        mInFlight = inFlight;
    }

    /// The newest two batches, as published.
    void publish(AsyncShaderStats::BuildSet &out) const
    {
        for (unsigned i = 0; i < 2u; ++i) {
            const Open &b = mBatch[i];
            AsyncShaderStats::BuildSet::Batch &o = out.batches[i];
            o.total = b.total;
            o.landed = mLanded > b.start ? unsigned(std::min<unsigned long long>(mLanded - b.start, b.total)) : 0u;
            o.inFlight = b.total ? mInFlight : 0u;
            o.intakeOpen = b.intakeOpen;
        }
    }

private:
    struct Open {
        unsigned long long start = 0ull;   // the set's requests before this batch opened
        unsigned total = 0u;
        bool intakeOpen = false;
    };
    Open mBatch[2];   // [0] the newest
    unsigned long long mRequests = 0ull, mLanded = 0ull;
    unsigned mInFlight = 0u, mQuiet = 0u;
};

/// A SET FED FROM A LEVEL (the Textures set: materials awaiting a texture; "Lighting the world": the first lighting
/// arm's stages left): the level's rises are its requests and its falls its landings, as running totals.
struct LevelTotals {
    unsigned long long requests = 0ull, landed = 0ull;
    unsigned level = 0u;
    void feed(unsigned now)
    {
        if (now > level) requests += now - level;
        else landed += level - now;
        level = now;
    }
};

/// The "Ray tracing" set's feed (RayQueryTier::aheadPipelines, OgreRayQuery.cpp): the pipelines of the ahead builds
/// launched (each build's kAheadPipelines entry), those created (a failed build lands its rest at its join), those of
/// the builds not joined yet, the table's misfits, and the longest-running create's name.
struct RayPipelineCounts {
    unsigned long long requested = 0ull, landed = 0ull, misfits = 0ull;
    unsigned inFlight = 0u;
    std::string building;
};

}}  // namespace jahshaka::engine
