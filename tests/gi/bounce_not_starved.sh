#!/bin/bash
# gi.bounce_not_starved - A LAMP-LIT MOVER DOES NOT STOP THE CARDS' BOUNCE (the arm photon.module; the lead repo's
# spikes/photon-rewrite/LEAD-RULINGS-P2-PREFLIGHT.md, 34 and 40). photon-glass at its settled light, its mover slid to and fro, the
# longest wait of a card a view reads taken on every frame:
# FAR   - 60 frames under the room's own lamp, 6 m up: its shadow is a patch of the floor.
# NEAR  - 360 frames, the lamp brought 0.1 m from its side: its shadow is most of the room, more direct work than a frame holds.
#   (1) THE FLOOR: under both lamps every wait is shorter than ONE ROUND AT THE FLOOR, CardSchedule.h's packedRound (card_follow):
#       the resident cards, each at most a page of 128 x 128 texels, over the whole visits an eighth of the budget holds. The
#       direct work cannot lengthen it: the floor is kept beside whatever it takes. CONTROL: NEAR lasts three such rounds or more.
#   (2) THE DIRTY SET: the cards FAR's shadow cannot reach owe no direct work, so FAR's visits a frame are over twice NEAR's.
# RED, each once (the lead repo's spikes/photon-rewrite/red-once/gi.bounce_not_starved.txt): the floor at 0 and the visits ordered
# by age / distance (1); a mover's lamp taken by its whole range (2).
# usage: bounce_not_starved.sh <jahlab> <card_follow> <work dir>
set -u
LAB=${1:?jahlab}; FOLLOW=${2:?card_follow}; WD=${3:?work dir}
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
swing() {   # <file> <there and back, times> <frames a way> <step>
  for _ in $(seq "$2"); do for way in '' -; do for _ in $(seq "$3"); do
    printf 'slide mover %s 1\nstatus %s\n' "$(printf "$4" "$way")" "$1"
  done; done; done
}
{
  printf 'arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nenvcam 0\n'
  echo "routes gather reflection store photon"   # the route it measures, asserted on the next frame (R16)
  printf 'photon diffuse\nuntil gi.cards.bounceFramesAtCap >= 1 1500\nslide mover -1.5,0,0 0\nstatus far.json\n'
  swing far.json 1 30 '%s0.025,0,0'
  printf 'slide mover 1.5,0,0 0\nlamp lamp position 3.4,0.32,-0.3\nuntil gi.cards.bounceFramesAtCap >= 1 1500\nstatus near.json\n'
  swing near.json 3 60 '0,0,%s0.005'
  echo quit
} > "$WD/f.lab"
"$LAB" --headless --no-stdin --size 480x270 --data-root "$WD/data" --env photon-glass --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
grep -E '^LAB UNTIL' "$WD/f.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; tail -5 "$WD/f.log"; exit 1; }
python3 -I - "$WD/data" "$FOLLOW" <<'PY'
import json, subprocess, sys
d, follow = sys.argv[1:]
far, near = [[json.loads(l)["gi"]["cards"] for l in open("%s/%s.json" % (d, n))] for n in ("far", "near")]
fails = 0
def check(ok, what):
    global fails
    print(("  ok: " if ok else "  FAIL: ") + what)
    fails += not ok
gained = lambda run, key: run[-1][key] - run[0][key]
frames = [len(r) - 1 for r in (far, near)]
cards, budget = max(c["cardsResident"] for c in far + near), near[-1]["traceBudget"]
bound = int(subprocess.run([follow, "round", str(cards), str(128 * 128), str(budget)], check=True, capture_output=True, text=True).stdout)
waits = [max(c["bounceWaitMost"] for c in r) for r in (far, near)]
pace = [gained(r, "bounceVisits") / n for r, n in zip((far, near), frames)]
print("  %d cards, %d calls a frame; far / near: %d / %d frames, %d / %d relights, %.2f / %.2f visits a frame, the longest wait %d / %d frames"
      % (cards, budget, *frames, gained(far, "relights"), gained(near, "relights"), *pace, *waits))
check(gained(far, "relights") > 0 and gained(far, "bounceRestarts") > 0, "control: the far slide relit cards and started their means again")
check(frames[1] >= 3 * bound, "control: the near slide lasts three rounds at the floor (%d frames each)" % bound)
print("LAW starved.wait far %d, near %d < %d" % (*waits, bound))
check(max(waits) < bound, "(1) no card a view reads waited a round at the floor")
print("LAW starved.pace %.2f > 2 x %.2f" % tuple(pace))
check(pace[0] > 2 * pace[1] > 0, "(2) the cards the far shadow cannot reach left the frame to the visits")
print("gi.bounce_not_starved: %s" % ("FAILED (%d)" % fails if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
