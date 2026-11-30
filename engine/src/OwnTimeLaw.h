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

#include <algorithm>
#include <vector>

namespace jahshaka::engine::detail {

/// One sample's interval in ms on the device's timestamp clock (only differences are meaningful).
struct OwnTimeSpan {
    double begin = 0.0;
    double end = 0.0;
};

/// The row's own time: (parent.end - parent.begin) - the length of the union of `children` - or, when a child lies
/// outside the parent by more than `eps`, minus the largest time a child lies outside (a breach). An own time within
/// `eps` below 0 is 0 (the rounding). `children` is taken by value: it is sorted here.
inline double ownTimeMs(OwnTimeSpan parent, std::vector<OwnTimeSpan> children, double eps)
{
    double outside = 0.0;
    for (const OwnTimeSpan &c : children)
        outside = std::max(outside, std::max(parent.begin - c.begin, c.end - parent.end));
    if (outside > eps) return -outside;
    std::sort(children.begin(), children.end(),
              [](const OwnTimeSpan &a, const OwnTimeSpan &b) { return a.begin < b.begin; });
    double covered = 0.0, runBegin = 0.0, runEnd = 0.0;
    bool open = false;
    for (const OwnTimeSpan &c : children) {
        const double b = std::max(c.begin, parent.begin), e = std::min(c.end, parent.end);
        if (e <= b) continue;
        if (open && b <= runEnd) { runEnd = std::max(runEnd, e); continue; }
        if (open) covered += runEnd - runBegin;
        runBegin = b;
        runEnd = e;
        open = true;
    }
    if (open) covered += runEnd - runBegin;
    const double own = (parent.end - parent.begin) - covered;
    return own < 0.0 && own > -eps ? 0.0 : own;
}

}   // namespace jahshaka::engine::detail
