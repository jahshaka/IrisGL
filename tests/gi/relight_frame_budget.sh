#!/bin/bash
# gi.relight_frame_budget.count - THE CARDS' WORK IS BOUNDED ON EVERY FRAME (the arm photon.module; the lead repo's
# SPECS/PHOTON_REWRITE_SPEC.md section 4, P2). photon-glass from a cold open (every card captured), then its lamp doubled, its mover
# slid under the room's lamp and with the lamp beside it, and a pillar moved (a still caster: the open fraction judged again).
#   (1) A FRAME: on no frame did the GPU start more trace calls than T, the budget, + 16 for each texel whose open fraction was judged
#       on it (charged at 8, its cost in free space; 24 at most: CardSchedule.h). Every frame is judged, the captures' too: all but
#       the newest few, whose counts have not landed.
#   (2) THE BUDGET HOLDS: no frame's charge passed the budget (no card of this room costs more than the direct work's share).
#   (3) EIGHT FRAMES: any 8 frames' calls are at most 8 T + the worst of their excesses in (1) x the lag, the frames until a count reaches
#       the schedule, which takes what was spent past the charge from the direct work that follows (card_follow lag: the header's).
#       gi.card_scene.follows (buried) holds it where every texel is dear. Judged on the frames read one by one: the first 150, and every motion.
#   CONTROLS: every resident card was captured and its open fraction judged; the lamps' calls were counted; the pillar's move judged
#   open fractions again. PRINTED: the open fraction's mean calls a texel, against the 8 charged.
# RED, each once (the lead repo's spikes/photon-rewrite/red-once/gi.relight_frame_budget.count.txt): the open fraction's calls left
# out of the charge (1); the direct work's cap removed (2).
# usage: relight_frame_budget.sh <jahlab> <card_follow> <work dir>
set -u
LAB=${1:?jahlab}; FOLLOW=${2:?card_follow}; WD=${3:?work dir}
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
each() { for _ in $(seq "$1"); do printf "$2\nstatus f.json\n"; done; }
{
  printf 'arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nenvcam 0\n'
  echo "routes gather reflection store photon"   # the route it measures, asserted on the next frame (R16)
  printf 'photon diffuse\n'; each 150 'frames 1'
  printf 'until gi.cards.bounceFramesAtCap >= 1 1500\nstatus s.json\n'
  printf 'lamp lamp intensity 16\n'; each 30 'frames 1'; each 30 'slide mover -0.05,0,0 1'
  printf 'lamp lamp position 1.9,0.32,-0.3\n'; each 30 'frames 1'; each 30 'slide mover 0,0,0.01 1'; each 30 'frames 1'
  printf 'status s.json\n'; each 10 'slide pillar-1 0,0,0.06 1'; each 30 'frames 1'; printf 'status s.json\nquit\n'
} > "$WD/f.lab"
"$LAB" --headless --no-stdin --size 480x270 --data-root "$WD/data" --env photon-glass --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
grep -E '^LAB UNTIL' "$WD/f.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; tail -5 "$WD/f.log"; exit 1; }
python3 -I - "$WD/data/s.json" "$WD/data/f.json" $("$FOLLOW" lag) <<'PY'
import json, sys
cold, lamps, still = c = [json.loads(l)["gi"]["cards"] for l in open(sys.argv[1])]
fails = 0
def check(ok, what):
    global fails
    print(("  ok: " if ok else "  FAIL: ") + what)
    fails += not ok
budget = still["traceBudget"]
print("  %d cards; the most calls the GPU started in a frame %d, the largest charge %d, the budget %d; the open fraction %.2f calls a texel of 8"
      % (still["cardsResident"], still["callsMost"], still["traceChargeMax"], budget, still["openCalls"] / max(still["openTexels"], 1)))
check(cold["captures"] >= cold["cardsResident"] > 0 and cold["openTexels"] > 0, "control: every card was captured, its open fraction judged")
check(lamps["lampCalls"] > cold["lampCalls"] > 0 and still["openTexels"] > lamps["openTexels"] == cold["openTexels"],
      "control: the lamps' calls counted; the pillar alone had open fractions judged again")
judged = [b["callFrames"] - a["callFrames"] == b["cacheFrame"] - a["cacheFrame"] for a, b in zip(c, c[1:])]
check(all(judged) and still["callFrames"] > 0, "control: every frame between the readings was judged")
print("LAW count.over %d <= 0 (of %d frames)" % (still["callFramesOver"], still["callFrames"]))
check(still["callFramesOver"] == 0, "(1) no frame started more calls than the budget and its dearest texels allow")
print("LAW count.charge %d <= %d" % (still["traceChargeMax"], budget))
check(0 < still["traceChargeMax"] <= budget, "(2) no frame's charge passed the budget")
lag, excess = int(sys.argv[3]), int(sys.argv[4])
F = {c["callFrames"]: (c["callsLast"], excess * c["openTexelsLast"]) for c in (json.loads(l)["gi"]["cards"] for l in open(sys.argv[2]))}
runs = [[F[k + j] for j in range(8)] for k in F if k and all(k + j in F for j in range(8))]
check(len(runs) > 200, "control: %d runs of 8 frames were read one by one" % len(runs))
worst = max(runs, key=lambda r: sum(c for c, _ in r) - lag * max(e for _, e in r))
print("LAW count.eight %d <= %d" % (sum(c for c, _ in worst), 8 * budget + lag * max(e for _, e in worst)))
check(sum(c for c, _ in worst) <= 8 * budget + lag * max(e for _, e in worst), "(3) no 8 frames' calls pass 8 T and the lag's excess")
print("gi.relight_frame_budget.count: %s" % ("FAILED (%d)" % fails if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
