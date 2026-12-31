#!/bin/bash
# gi.card_follow_bound - THE BOUNCE FOLLOWS A LAMP's STEP (the arm photon.module; the lead repo's SPECS/PHOTON_REWRITE_SPEC.md
# section 4, P2). photon-room, its one lamp doubled in one frame on a settled light; the diffuse view, every frame of the next 60.
# f(k), the share of the step shown k frames after it: the picture less the one before, projected on the settled one less the one
# before (linear light, every pixel).
#   (1) THE PACE: the first k with f(k) >= 0.9 is at most K + 2. K is CardSchedule.h's own recursion (card_follow) at the published
#       work of a round, the budget and one lamp, the reflectance photon-room's (photon_room.cpp: 0.2153), the gather's cap from its
#       source. The + 2: the frame the lamp's write is listed in, and the one its closed list is read in again.
#   (2) THE LAG: that k is at most 30 frames, half a second at 60 Hz: it holds no budget, so a slower one cannot pass by itself.
# "Settled": every card's mean has made the visits that leave under 1 / 255 of the bounce stale (the same header), then the
# gather's cap.
# RED, each once (the lead repo's spikes/photon-rewrite/red-once/): a quarter of the budget spent (law 1), the restart left out (2); the
# gather's blend at 1/20 (both).
# THE PRINTS (`measure`: both laws are said and neither judged, the controls are): medium, low - the same step at that tier; area -
# photon-area's area light doubled, at Epic: its direct work is 64 rays a texel, 8 times a bounce round's 8 calls (a visit's
# rays may each send a shadow ray to the light from both its hits), so it follows slowly.
# usage: card_follow_bound.sh <jahlab> <card_follow> <work dir> [medium | low | area]
set -u
LAB=${1:?jahlab}; FOLLOW=${2:?card_follow}; WD=${3:?work dir}
CASE=${4:-}
R=0.2153; ENV=photon-room; STEP='lamp lamp intensity 16'; TIER=''; ROUTE="routes gather reflection store photon"; FRAMES=60; DIRECT=0.25
case "$CASE" in
  '') ;;
  medium|low) TIER="tier $CASE\n"; ROUTE="routes gather field store photon" ;;
  area) R=0.222; ENV=photon-area; STEP='lamp area intensity 12'; FRAMES=240; DIRECT=8 ;;
  *) echo "FAIL: unknown case $CASE"; exit 64 ;;
esac
N=$(sed -n 's/^constexpr unsigned kCapFrames = \([0-9]*\)u;$/\1/p' "$(dirname "$0")/../../engine/src/photon/gather/PhotonGather.cpp")
[ -n "$N" ] || { echo "FAIL: no kCapFrames"; exit 1; }
VISITS=$("$FOLLOW" settled $R) || { echo "FAIL: card_follow"; exit 1; }
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
# THE WAIT's BOUND, reference_measure.sh's: the cards x the visits the row needs / the visits a frame, x 1.25 (photon-area: 139 cards, 9 a frame)
BOUND=3000; [ "$CASE" != area ] || BOUND=$(( 139 * VISITS * 5 / (9 * 4) + 1 ))
settled() { printf 'until gi.cards.bounceVisitsLeast >= %d %d\nuntil gi.gather.photonFramesAtCap >= %d 600\nshot %s\nstatus s.json\n' "$VISITS" "$BOUND" "$N" "$1"; }
{
  printf 'hdr\narm photon.module 1\nframes 2\ngi off\n'"$TIER"'frames 4\ngi on\nenvcam 0\n'
  echo "$ROUTE"   # the route it measures, asserted on the next frame (R16)
  printf 'photon diffuse\n'
  settled before
  echo "$STEP"
  for k in $(seq 1 "$FRAMES"); do printf 'frames 1\nshot s%d\n' "$k"; done
  settled held
  echo quit
} > "$WD/f.lab"
"$LAB" --headless --no-stdin --size 256x256 --data-root "$WD/data" --env "$ENV" --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
grep -E '^LAB UNTIL' "$WD/f.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; tail -5 "$WD/f.log"; exit 1; }
python3 -I - "$WD/data" "$FOLLOW" "$N" "$R" "$FRAMES" "$DIRECT" "$CASE" <<'PY'
import json, os, subprocess, sys
import numpy as np
d, follow, N, R, frames, direct, case = sys.argv[1:]
frames = int(frames)
def linear(name):
    with open(os.path.join(d, "shots", name + ".pfm"), "rb") as f:
        f.readline()
        w, h = map(int, f.readline().split())
        f.readline()
        return np.frombuffer(f.read(), "<f4").astype(float)
first, last = [json.loads(l)["gi"]["cards"] for l in open(os.path.join(d, "s.json"))]
work, budget = last["bounceWork"], last["traceBudget"]
shares = [float(v) for v in subprocess.run([follow, "shares", R, str(int(work * float(direct))), str(work), str(budget), N, "4096"],
                                           check=True, capture_output=True, text=True).stdout.split()]
K = next(k for k, v in enumerate(shares, 1) if v >= 0.9)
before = linear("before")
step = linear("held") - before
f = [(linear("s%d" % k) - before) @ step / (step @ step) for k in range(1, frames + 1)]
at = next((k for k, v in enumerate(f, 1) if v >= 0.9), 0)
fails = 0
def check(ok, what):
    global fails
    print(("  ok: " if ok else "  FAIL: ") + what)
    fails += not ok
print("  %d cards, %d calls a round of %d a frame; f on frames 1, 6, 11 ...: %s; the recursion's: %s" % (last["cardsResident"], work,
      budget, " ".join("%.3f" % v for v in f[::5]), " ".join("%.3f" % v for v in shares[:frames:5])))
check(first["bounceRestarts"] < last["bounceRestarts"] and 1.8 < 1.0 + step.sum() / before.sum() < 2.2,
      "control: the lamp's step started the means again and doubled the light (%.3f)" % (1.0 + step.sum() / before.sum()))
print("LAW follow.frames %d <= %d (K %d + 2); %.2f s at 60 Hz, %.2f s at 90 Hz" % (at, K + 2, K, at / 60.0, at / 90.0))
if not case: check(0 < at <= K + 2, "(1) nine tenths of the step within the recursion's frames")
print("LAW follow.lag %d <= 30" % at)
if not case: check(0 < at <= 30, "(2) and within half a second at 60 Hz")
print("gi.card_follow_bound%s: %s" % (case and "." + case, "FAILED (%d)" % fails if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
