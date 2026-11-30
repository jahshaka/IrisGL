#pragma once
// A MONITORED ROW's OWN GPU TIME — ITS SPAN LESS THE UNION OF ITS CHILDREN's INTERVALS, NEVER LESS THEIR SUM (lab.monitor
// law (5); spikes/te-tools/lab-monitor/FINDING.md).
//
// A sample opens with a TOP_OF_PIPE timestamp and closes with a BOTTOM_OF_PIPE one (the fork's OgreVulkanRenderSystem).
// TOP_OF_PIPE is written when the earlier commands have reached the top of the pipe, never when they finish, so child k+1
// may begin while child k still runs: SIBLINGS OVERLAP and the sum of their durations can pass their parent's span. What
// the instrument guarantees is CONTAINMENT (a child's begin is not before its parent's, both TOP; its end is not after its
// parent's, whose BOTTOM waits for every earlier command), so the union of the children never passes the span. THE LAW:
// own = span - |union of the children|; a child outside its parent's interval beyond the timestamps' rounding (a
// misparented sample, a double count, another queue's sample) is a BREACH, returned as the NEGATIVE of the time outside
// (the monitor's "overrun", reported as it stands). No Ogre here: a pure function, unit-tested (tests/engine
// test_own_time_law.cpp).
//
// AN AGGREGATE ROW's LEADING STRETCH IS NOT ITS OWN (REDS-C, the lead's ruling 2026-11-30). An aggregate
// (CacheScope::markAggregate: a phase that encloses rows and records no command of its own) begins with a TOP_OF_PIPE
// write, which lands once the EARLIER commands reach the top of the pipe; when a barrier before its first child holds
// the front end, the GPU spends begin..first child draining work recorded BEFORE the row. That stretch is no command
// the row recorded, so the law counts it as covered: own = span - |[0, first child's begin] U union|. Measured: a full
// barrier before cards.light's begin moved its own time 0.29 -> 0.012-0.030 ms on 24 of 24 frames (spikes/reds-c
// REPORT.md § 10). A row that is not an aggregate may record before its first child: it keeps the plain law, its
// leading gap its own.

#include <algorithm>
#include <vector>

namespace jahshaka::engine::detail {

/// One sample's BEGIN in ms on the device's timestamp clock (only differences are meaningful) and its DURATION. The
/// duration is never re-derived as end - begin: at a large begin (an epoch-scale clock) that difference loses the
/// duration's low bits, and a childless row would no longer own its whole span (REDS-C's final read).
struct OwnTimeSpan {
    double begin = 0.0;
    double ms = 0.0;
};

/// The row's own time: parent.ms - the length of the union of `children` (each placed at its begin less the parent's)
/// - or, when a child lies outside the parent by more than `eps`, minus the largest time a child lies outside (a
/// breach). An own time within `eps` below 0 is 0 (the rounding). `children` is taken by value: it is sorted here.
/// `aggregate`: the stretch before the first child is covered too (above); a childless aggregate owns its span.
inline double ownTimeMs(OwnTimeSpan parent, std::vector<OwnTimeSpan> children, double eps, bool aggregate = false)
{
    double outside = 0.0;
    for (const OwnTimeSpan &c : children) {
        const double lo = c.begin - parent.begin;
        outside = std::max(outside, std::max(-lo, lo + c.ms - parent.ms));
    }
    if (outside > eps) return -outside;
    std::sort(children.begin(), children.end(),
              [](const OwnTimeSpan &a, const OwnTimeSpan &b) { return a.begin < b.begin; });
    double covered = 0.0, runBegin = 0.0, runEnd = 0.0;
    bool open = false;
    for (const OwnTimeSpan &c : children) {
        const double lo = c.begin - parent.begin;
        const double b = std::max(lo, 0.0), e = std::min(lo + c.ms, parent.ms);
        if (e <= b) continue;
        if (open && b <= runEnd) { runEnd = std::max(runEnd, e); continue; }
        if (open) covered += runEnd - runBegin;
        runBegin = aggregate && !open ? 0.0 : b;   // an aggregate's first run reaches back to its begin
        runEnd = e;
        open = true;
    }
    if (open) covered += runEnd - runBegin;
    const double own = parent.ms - covered;
    return own < 0.0 && own > -eps ? 0.0 : own;
}

}   // namespace jahshaka::engine::detail
