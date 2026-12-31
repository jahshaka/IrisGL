#!/bin/bash
# gi.relight_frame_budget.count - THE CARDS' WORK IS BOUNDED ON EVERY FRAME (the arm photon.module; the lead repo's
# SPECS/PHOTON_REWRITE_SPEC.md section 4, P2). photon-glass from a cold open (every card captured), then its lamp doubled, its mover
# slid under the room's lamp and with the lamp beside it, and a pillar moved (a still caster: the open fraction judged again).
#   (1) THE CHARGE HOLDS: on no frame did the GPU start more trace calls than the frame's charge (CardSchedule.h: a ray a texel a
#       lamp, 24 a texel where its open fraction is judged, 4 a visit's texel). Every frame is judged, the captures' too: all but the
#       newest few, whose counts have not landed.
#   (2) THE BUDGET HOLDS: no frame's charge passed the budget (no card of this room costs more than the direct work's share).
#   CONTROLS: every resident card was captured and its open fraction judged; the lamps' calls were counted; the pillar's move judged
#   open fractions again. PRINTED: the open fraction's mean calls a texel, against the 24 charged.
# RED, each once (the lead repo's spikes/photon-rewrite/red-once/gi.relight_frame_budget.count.txt): the open fraction's calls left
# out of the charge (1); the direct work's cap removed (2).
# usage: relight_frame_budget.sh <jahlab> <work dir>
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
{
  printf 'arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nenvcam 0\n'
  echo "routes gather reflection store"   # the route it measures, asserted on the next frame (R16)
  printf 'photon diffuse\nuntil gi.cards.bounceFramesAtCap >= 1 1500\nstatus s.json\n'
  printf 'lamp lamp intensity 16\nframes 30\nslide mover -1.5,0,0 30\nlamp lamp position 1.9,0.32,-0.3\nframes 30\n'
  printf 'slide mover 0,0,0.3 30\nframes 30\nstatus s.json\nslide pillar-1 0,0,0.6 10\nframes 30\nstatus s.json\nquit\n'
} > "$WD/f.lab"
"$LAB" --headless --no-stdin --size 480x270 --data-root "$WD/data" --env photon-glass --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
grep -E '^LAB UNTIL' "$WD/f.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; tail -5 "$WD/f.log"; exit 1; }
python3 -I - "$WD/data/s.json" <<'PY'
import json, sys
cold, lamps, still = c = [json.loads(l)["gi"]["cards"] for l in open(sys.argv[1])]
fails = 0
def check(ok, what):
    global fails
    print(("  ok: " if ok else "  FAIL: ") + what)
    fails += not ok
budget = still["traceBudget"]
print("  %d cards; the most calls the GPU started in a frame %d, the largest charge %d, the budget %d; the open fraction %.2f calls a texel of 24"
      % (still["cardsResident"], still["callsMost"], still["traceChargeMax"], budget, still["openCalls"] / max(still["openTexels"], 1)))
check(cold["captures"] >= cold["cardsResident"] > 0 and cold["openTexels"] > 0, "control: every card was captured, its open fraction judged")
check(lamps["lampCalls"] > cold["lampCalls"] > 0 and still["openTexels"] > lamps["openTexels"] == cold["openTexels"],
      "control: the lamps' calls counted; the pillar alone had open fractions judged again")
judged = [b["callFrames"] - a["callFrames"] == b["cacheFrame"] - a["cacheFrame"] for a, b in zip(c, c[1:])]
check(all(judged) and still["callFrames"] > 0, "control: every frame between the readings was judged")
print("LAW count.over %d <= 0 (of %d frames)" % (still["callFramesOver"], still["callFrames"]))
check(still["callFramesOver"] == 0, "(1) no frame started more calls than its charge")
print("LAW count.charge %d <= %d" % (still["traceChargeMax"], budget))
check(0 < still["traceChargeMax"] <= budget, "(2) no frame's charge passed the budget")
print("gi.relight_frame_budget.count: %s" % ("FAILED (%d)" % fails if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
