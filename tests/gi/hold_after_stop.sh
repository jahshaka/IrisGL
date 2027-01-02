#!/bin/bash
# gi.hold_after_stop, .court - AFTER ONE CHANGE OF THE LIGHT THE NEW GATHER ARRIVES AND STAYS (the arm photon.module; the lead
# repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P2, the three laws of one lamp's step, in place of the old module's hold:
# the new one has none, its means go on at their caps).
# THE SCENES, the diffuse light alone (the photon diffuse view, 480x270), the camera still while it is judged: `room`, photon-room, its lamp
# stepped 8 -> 12; `court`, photon-court, which has no lamp: the camera's 15 m crossing in 60 frames, then its stop.
# THE FRAMES: k = 1..40 after the change, each one; then one every 40 frames to k = 960, then the view's own word (`converged`, inside its published
# bound or the run fails); then 40 more, each one.
# THE LAWS (N the gather's cap in frames, read from PhotonGather.cpp's kCapFrames; SE its published relative error times the pixel's light;
# one code more for the 8-bit readback; over the picture's lit pixels the 99th percentile, three sigma leaving 0.27 % of a correct one outside):
#   (i) room: NO PIXEL REVERSES: the light rose, so on the 40 frames no pixel falls by more than a step's own error, 3 sqrt(2 / N) SE + 1 code
#       (fast_update.sh derives it). The largest fall is printed: its law is gi.lamp_step_no_reversal's.
#   (ii) THE SUMMED CHANGE FALLS ROUND BY ROUND: the picture's mean light m every 40 frames (a round of the cards and the far probes or more: checked),
#       each round's |m - the one before| no larger than the last's beyond T = 3 sqrt(6) SE m / sqrt(P), P the lit pixels' screen probes, one a
#       16 x 16 tile (two changes that share a reading differ by three readings weighted 1, 2, 1: a variance of 6).
#   (iii) ONCE CONVERGED EVERY STEP IS INSIDE THE PUBLISHED ERROR: on each of the 40 last frames, 3 sqrt(2 / N) SE + 1 code.
# THE CONTROL: the change moved the light (the picture before it against the converged one).
# usage: hold_after_stop.sh <jahlab> <work dir> room|court
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; PART=${3:?room or court}; ROUNDS=24
SRC=$(dirname "$0")/../../engine/src/photon/gather/PhotonGather.cpp
N=$(sed -n 's/^constexpr unsigned kCapFrames = \([0-9]*\)u;$/\1/p' "$SRC")
[ -n "$N" ] || { echo "FAIL: no kCapFrames in $SRC"; exit 1; }
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
case "$PART" in
    room)  ENV=photon-room;  ROW=gi.hold_after_stop; POSE=1.5,2,3,1.5,1.5,-4 ;;
    court) ENV=photon-court; ROW=gi.hold_after_stop.court; POSE=0,3,18,0,3,-6 ;;
    *) echo "usage: hold_after_stop.sh <jahlab> <work dir> room|court" >&2; exit 64 ;;
esac
rm -rf "${WD:?}"; mkdir -p "$WD"
{
  printf 'arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\n'
  echo "routes gather reflection store photon"   # the route it measures, asserted on the next frame (R16)
  printf 'row aaDesktop 0\nphoton diffuse\ncamera %s\nconverged\nshot before\nstatus s.json\n' "$POSE"
  if [ "$PART" = room ]; then echo "lamp lamp intensity 12"
  else python3 -I -c 'for k in range(1, 61): print("camera 0,3,%.4f,0,3,%.4f\nframes 1" % (18 - 15 * k / 60, -6 - 15 * k / 60))'; fi
  printf 'shot s0\n'
  for k in $(seq 1 40); do printf 'frames 1\nshot s%d\n' "$k"; done
  for r in $(seq 2 "$ROUNDS"); do printf 'frames 40\nstatus s.json\nshot r%d\n' "$r"; done
  printf 'converged\nstatus s.json\nshot c0\n'
  for k in $(seq 1 40); do printf 'frames 1\nshot c%d\n' "$k"; done
  echo quit
} > "$WD/h.lab"
"$LAB" --headless --no-stdin --size 480x270 --data-root "$WD/data" --env "$ENV" --script "$WD/h.lab" > "$WD/h.log" 2>&1
rc=$?
grep -E '^LAB CONVERGED' "$WD/h.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/h.log" | head; tail -5 "$WD/h.log"; exit 1; }
python3 -I - "$WD/data" "$PART" "$N" "$ROUNDS" "$ROW" <<'PY'
import json, os, sys
import numpy as np
from PIL import Image
d, part, N, R, row = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
K = 40
fails = []
def check(ok, what):
    print(("  ok: " if ok else "  FAIL: ") + what)
    if not ok: fails.append(what)
def picture(name):
    return np.asarray(Image.open(os.path.join(d, "shots", name + ".png")).convert("RGB")).astype(float)
def light(code):   # sRGB's decode, the display code's light
    v = code / 255.0
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)
# (referee/displaycode.h's oneCodeAt: the width of the code a light falls in)
def se_codes(code, rel):
    c = np.minimum(np.floor(code), 254.0)
    return rel * light(code) / (light(c + 1.0) - light(c))
def worst(names, se, fall):   # the worst frame's 99th percentile of (the step - 1 code) over its error, that step's largest, its frame
    out = (0.0, 0.0, 0)
    for k in range(1, len(names)):
        a, b = picture(names[k - 1]), picture(names[k])
        m = 0.5 * (a + b)
        lit = m >= 1.0
        step = (a - b if fall else np.abs(a - b))[lit]
        q = np.percentile(np.maximum(step - 1.0, 0.0) / (3.0 * (2.0 / N) ** 0.5 * se_codes(m, se)[lit]), 99)
        out = (max(out[0], q), max(out[1], step.max()), k if q > out[0] else out[2])
    return out
S = [json.loads(l) for l in open(os.path.join(d, "s.json"))]
se = S[-1]["gi"]["gather"]["photonSe"]
rounds = [max(s["gi"]["cards"]["bounceRound"], s["gi"]["cards"]["directRound"], s["gi"]["gather"]["farRound"]) for s in S]
before, held = picture("before"), picture("c0")
lit = 0.5 * (before + held) >= 1.0
moved = np.percentile(np.abs(before - held)[lit], 99)
check(moved > 2.0, "control: the change moved the light (p99 %.1f codes)" % moved)
check(se > 0.0 and max(rounds) <= K, "the mean publishes an error (%.4f) and a round is at most %d frames (%d)" % (se, K, max(rounds)))
if part == "room":
    q = worst(["s%d" % k for k in range(K + 1)], se, True)
    print("LAW reversal.p99 %.3f <= 1 (of 3 sqrt(2 / N) SE beyond 1 code, the worst of %d frames: k %d; the largest fall %.0f codes)" % (q[0], K, q[2], q[1]))
    check(q[0] <= 1.0, "(i) no pixel reverses after the step")
m = [light(picture(n)).mean() for n in ["s0", "s%d" % K] + ["r%d" % r for r in range(2, R + 1)]]
change = [abs(b - a) for a, b in zip(m, m[1:])]
T = 3.0 * 6.0 ** 0.5 * se * m[-1] / (lit.any(axis=2).sum() / 256.0) ** 0.5
rise = max((b - a, r + 2) for r, (a, b) in enumerate(zip(change, change[1:])))
print("  the changes a round, over T %.6f of a light of %.4f: %s" % (T, m[-1], " ".join("%.2f" % (c / T) for c in change)))
print("LAW round.rise %.3f <= 1 (of T; the round %d over the one before)" % (rise[0] / T, rise[1]))
check(rise[0] <= T, "(ii) the summed change falls round by round")
q = worst(["c%d" % k for k in range(K + 1)], se, False)
print("LAW step.p99 %.3f <= 1 (of 3 sqrt(2 / N) SE beyond 1 code, the worst of the %d frames after `converged`: k %d; the largest %.0f codes)" % (q[0], K, q[2], q[1]))
check(q[0] <= 1.0, "(iii) once converged every step is inside the published error")
print("%s: %s" % (row, "FAILED (%d)" % len(fails) if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
