#!/bin/bash
# gi.bounce_not_starved - A LAMP-LIT MOVER DOES NOT STOP THE CARDS' BOUNCE (the arm photon.module; the lead repo's
# spikes/photon-rewrite/LEAD-RULINGS-P2-PREFLIGHT.md, 34). photon-glass at its settled light, its mover slid for 60 frames, twice:
# FAR   - under the room's own lamp, 6 m up: its shadow is a patch of the floor.
# NEAR  - the lamp brought 0.1 m from its side: its shadow is most of the room, more direct work than a frame holds.
#   (1) THE DIRTY SET (FAR): on the slide's last frame no card a view reads has waited the slide's 60 frames for a visit: each was
#       visited during it. The cards the shadow cannot reach owe no direct work, so the visits have the frame.
#   (2) THE FLOOR (NEAR): the visits had an eighth of every frame: at least 60 x the whole pages' visits that share holds (a page is
#       128 x 128 texels of 4 calls; no card is larger). CONTROL: the direct work took the rest (under half of FAR's visits).
#       PRINTED, not judged: the longest wait there. An eighth of a frame is a round of 8 x work / budget frames, over 60 here.
# RED, each once (the lead repo's spikes/photon-rewrite/red-once/gi.bounce_not_starved.txt): a mover's lamp taken by its whole
# range (1); the floor at 0 (2).
# usage: bounce_not_starved.sh <jahlab> <work dir>
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
{
  printf 'arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nenvcam 0\n'
  echo "routes gather reflection store"   # the route it measures, asserted on the next frame (R16)
  printf 'photon diffuse\nuntil gi.cards.bounceFramesAtCap >= 1 1500\nstatus s.json\n'
  printf 'slide mover -1.5,0,0 60\nstatus s.json\nslide mover 1.5,0,0 60\n'
  printf 'lamp lamp position 3.4,0.32,-0.3\nuntil gi.cards.bounceFramesAtCap >= 1 1500\nstatus s.json\n'
  printf 'slide mover 0,0,0.3 60\nstatus s.json\nquit\n'
} > "$WD/f.lab"
"$LAB" --headless --no-stdin --size 480x270 --data-root "$WD/data" --env photon-glass --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
grep -E '^LAB UNTIL' "$WD/f.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; tail -5 "$WD/f.log"; exit 1; }
python3 -I - "$WD/data/s.json" <<'PY'
import json, sys
c = [json.loads(l)["gi"]["cards"] for l in open(sys.argv[1])]
fails = 0
def check(ok, what):
    global fails
    print(("  ok: " if ok else "  FAIL: ") + what)
    fails += not ok
visits, relit = [[b[k] - a[k] for a, b in (c[:2], c[2:])] for k in ("bounceVisits", "relights")]
work, budget, waits = c[1]["bounceWork"], c[1]["traceBudget"], [c[1]["bounceWaitMost"], c[3]["bounceWaitMost"]]
print("  %d cards, %d calls a round of %d a frame; in the 60 frames, far / near: %d / %d relights, %d / %d visits, the longest wait %d / %d frames"
      " (a round on the floor alone: %.0f)" % (c[1]["cardsResident"], work, budget, *relit, *visits, *waits, 8.0 * work / budget))
check(relit[0] > 0 and c[1]["bounceRestarts"] > c[0]["bounceRestarts"], "control: the far slide relit cards and started their means again")
print("LAW starved.wait %d < 60" % waits[0])
check(waits[0] < 60, "(1) every card a view reads was visited while the mover moved")
least = 60 * (budget // 8 // (128 * 128 * 4))
print("LAW starved.visits %d >= %d" % (visits[1], least))
check(visits[1] >= least > 0, "(2) the visits kept their eighth of the frame")
check(2 * visits[1] < visits[0], "control: the near lamp's direct work took the rest")
print("gi.bounce_not_starved: %s" % ("FAILED (%d)" % fails if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
