#!/bin/bash
# gi.relight_frame_budget.spread - A LAMP's STEP COSTS NO FRAME MORE THAN THE CARDS' MILLISECONDS (the arm photon.module; the lead
# repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P2). photon-area at its settled light: its area lamp takes 64 rays a texel, so a
# step owes far more direct work than one frame's budget holds. Three still runs of 60 frames and three steps of the lamp's
# intensity, 60 frames each, on the GPU monitor. A frame's card work is the sum of its rows cards.light (the lamps' rays and the
# relight), photon.cards.trace and photon.cards.fold.
#   (1) the largest frame of any step less the largest still one is at most S + e: S = 1.0 ms, the cards' milliseconds a frame at
#       this tier (ruled), e the range of the still runs' largest frames. e over S / 2 is too noisy to judge: the row fails and
#       says so, never a pass.
#   CONTROLS: each step owed at least three budgets of lamps' calls (the GPU's count); the monitor named the lamps' work in a step.
# RED ONCE (the lead repo's spikes/photon-rewrite/red-once/gi.relight_frame_budget.spread.txt): the direct work's cap removed.
# THE PRINTS (`measure`: the controls judged, law (1) not). gi.relight_frame_budget.budget: the same steps, one after another, on the
# desktop's view, 1920 x 1080: the largest frame of a step, the GPU's whole frame, against 1000 / 60 ms + e, e its still runs' range
# (it gates when the old Photon has left the frame). gi.relight_frame_budget.stereo: THE HEADSET's FRAME, both eyes of 2160 x 2376: the
# largest frame of a step against 1000 / 90 ms + e, and what the cards cost it, at rest and in a step (their work is one for the
# scene, not one an eye). 20 frames a run, begun when every card has been visited once: the first light's lamps are then traced, and
# what a frame costs does not depend on how far a mean has come.
# usage: card_frame_spread.sh <jahlab> <work dir> [budget | stereo]
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; CASE=${3:-spread}
case "$CASE" in spread) VIEW=(--size 480x270) ;; budget) VIEW=(--size 1920x1080) ;; stereo) VIEW=(--size 2160x2376 --stereo) ;;
    *) echo "FAIL: unknown case $CASE"; exit 64 ;; esac
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
# (every card visited since its light last changed: the step's direct work is done; what a frame costs does not depend on how far a mean has come)
FRAMES=60; REST='until gi.cards.bounceVisitsLeast >= 1 600\n'; AGAIN=$REST; [ "$CASE" = spread ] || AGAIN=''
[ "$CASE" = stereo ] && FRAMES=20
{
  printf 'arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nenvcam 0\n'
  echo "routes gather reflection store photon"   # the route it measures, asserted on the next frame (R16)
  printf 'photon diffuse\n'"$REST"
  for k in 1 2 3; do printf 'monitor %d still%d.txt\n' "$FRAMES" "$k"; done
  for k in 1 2 3; do
    printf 'status s.json\nlamp area intensity %d\nmonitor %d step%d.txt\nstatus s.json\n'"$AGAIN" $((6 + 6 * (k % 2))) "$FRAMES" "$k"
  done
  echo quit
} > "$WD/f.lab"
"$LAB" --headless --no-stdin "${VIEW[@]}" --data-root "$WD/data" --env photon-area --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
grep -E '^LAB (UNTIL|CONVERGED)' "$WD/f.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; tail -5 "$WD/f.log"; exit 1; }
python3 -I - "$WD/data" "$CASE" "$FRAMES" <<'PY'
import json, re, sys
d, case, count, S = sys.argv[1], sys.argv[2], int(sys.argv[3]), 1.0
fails = 0
def check(ok, what):
    global fails
    print(("  ok: " if ok else "  FAIL: ") + what)
    fails += not ok
def frames(name):   # each frame's (card work, lamps' and relight's part), ms
    out = []
    for line in open("%s/%s.txt" % (d, name)):
        if not line.startswith("F "): continue
        # (the row's own time; staging: and submitted: say of the same name, by a 1, that a flush fell inside it, and are no milliseconds)
        ms = lambda row: sum(float(v) for v in re.findall(r" nested-row:%s=([\d.]+)" % re.escape(row), line))
        out.append((ms("cards.light") + ms("photon.cards.trace") + ms("photon.cards.fold"), ms("cards.light")))
    return out
c = [json.loads(l)["gi"]["cards"] for l in open(d + "/s.json")]
owed = [b["lampCalls"] - a["lampCalls"] for a, b in zip(c[::2], c[1::2])]
still, step = [[frames("%s%d" % (n, k)) for k in (1, 2, 3)] for n in ("still", "step")]
largest = [[max(f[0] for f in run) for run in runs] for runs in (still, step)]
e, spread = max(largest[0]) - min(largest[0]), max(largest[1]) - max(largest[0])
print("  the largest frame of card work, ms: still %s, step %s; the lamps' part of a step's %.3f; a step's calls %s of %d a frame"
      % (*[" ".join("%.3f" % v for v in l) for l in largest], max(f[1] for r in step for f in r), " ".join(map(str, owed)), c[0]["traceBudget"]))
check(all(len(r) == count for r in still + step) and min(largest[0]) > 0.0 and all(max(f[1] for f in r) > 0.0 for r in step),
      "control: every frame was timed, the bounce at rest and the lamps' work in each step")
check(min(owed) >= 3 * c[0]["traceBudget"] > 0, "control: a step owes three frames' budgets or more")
if case != "spread":
    whole = [[max(float(re.search(r" busy ([\d.]+)", l)[1]) for l in open("%s/%s%d.txt" % (d, n, k)) if l.startswith("F ")) for k in (1, 2, 3)]
             for n in ("still", "step")]
    mean = [sum(f[0] for run in runs for f in run) / (3.0 * count) for runs in (still, step)]
    print("LAW %s.ms %.3f <= %.3f (printed)" % (case, max(whole[1]), 1000.0 / (90 if case == "stereo" else 60) + max(whole[0]) - min(whole[0])))
    print("  the cards' work a frame, mean: %.3f ms at rest, %.3f in a step" % tuple(mean))
    print("gi.relight_frame_budget.%s: %s" % (case, "FAILED (%d)" % fails if fails else "PASSED"))
    sys.exit(1 if fails else 0)
check(e <= S / 2, "the still runs agree within S / 2 (%.3f ms): else too noisy to judge" % e)
print("LAW spread.ms %.3f <= %.3f" % (spread, S + e))
check(spread <= S + e, "(1) no frame of a step costs more than the cards' milliseconds over a still one")
print("gi.relight_frame_budget.spread: %s" % ("FAILED (%d)" % fails if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
