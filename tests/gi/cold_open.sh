#!/bin/bash
# gi.lamp_step_no_reversal.coldopen - THE LIGHT OF A SCENE THAT OPENS COMES AND DOES NOT GO BACK (the arm photon.module; the lead repo's
# SPECS/PHOTON_REWRITE_SPEC.md section 4, P5 (15) (e)). photon-court from its first frame, both eyes of a stereo view, the diffuse light alone.
# While its cards arrive, a hit shaded from its material becomes a hit answered by its card: two estimates of one light exchanged on one frame.
# THE FRAMES: 1 to 160, each one; then `converged`, and 40 more, each one.
# THE LAW: NO PIXEL REVERSES: over every pixel, channel, eye and frame pair of the 160 the largest FALL is at most k x its step's error + 1 code
#   (light still arriving rises; the code is the readback's). k = the normal's one-sided point at 0.27 % for that whole family: computed. A step's
#   error: (1 / n) sqrt((1 + V) / V') of the published one over the light, n the frames in the mean (hold_after_stop.sh (iii)); the frame n = 1 is new light
#   against the old mean. A frame before the first reading takes the first reading's, by the mean's own length.
# ITS LIMIT, why it is a PRINT (`measure`): the published error is the picture's mean one, and the largest of 10^8 values is its noisiest pixel's (the far
#   leaves of the canopies): it passes the law at rest too (printed: .rest, the same figure over the 40 frames). Printed with it: the largest fall in codes
#   on each part of the open, and its 99th percentile, which is under the law.
# THE CONTROL: the light did arrive (the picture's mean rose), and the mean's error is published.
# RED ONCE: a card's first visit written at twice its value (the lead repo's spikes/photon-rewrite/red-once/).
# usage: cold_open.sh <jahlab> <work dir> [measure]
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; MEASURE=${3:-}
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
{
  printf 'row aaDesktop 0\nphoton diffuse\narm gather.historyFrames 10\nroutes gather reflection store photon\n'
  for k in $(seq 1 160); do printf 'frames 1\nstatus s.json\nshot f%d\n' "$k"; done
  echo 'converged'
  for k in $(seq 161 201); do printf 'frames 1\nstatus s.json\nshot f%d\n' "$k"; done
  echo quit
} > "$WD/f.lab"
"$LAB" --headless --no-stdin --stereo --size 480x270 --data-root "$WD/data" --env photon-court --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
grep -E '^LAB CONVERGED' "$WD/f.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; exit 1; }
python3 -I - "$WD/data" "$MEASURE" <<'PY'
import json, math, os, statistics, sys
import numpy as np
from PIL import Image
d, measure, fails = sys.argv[1], sys.argv[2] == "measure", 0
OPEN, LAST = 160, 201
def check(ok, what):
    global fails
    print(("  ok: " if ok else "  FAIL: ") + what)
    fails += not ok
def light(code):
    v = code / 255.0
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)
def per_code(code):   # a relative error of 1 at that code, in codes (referee/displaycode.h's oneCodeAt)
    c = np.clip(np.floor(code), 1.0, 254.0)
    return light(c) / (light(c + 1.0) - light(c))
G = [json.loads(l)["gi"]["gather"] for l in open(os.path.join(d, "s.json"))]
def picture(k): return np.asarray(Image.open(os.path.join(d, "shots", "f%d.png" % k)).convert("RGB")).astype(float)
# the variance of each frame's mean, over one frame's; a frame's own error where a reading has come
V, steps = [], []
for g in G:
    n = max(g["photonMeanFrames"], 1); was = V[-1] if V else 1.0
    V.append((1.0 - 1.0 / n) ** 2 * was + 1.0 / n ** 2); steps.append(math.sqrt(1.0 + was) / n)
one = [g["photonSe"] / math.sqrt(v) if g["photonSe"] > 0.0 else 0.0 for g, v in zip(G, V)]
for i in range(len(one) - 2, -1, -1):
    if one[i] == 0.0: one[i] = one[i + 1]
a = picture(1); first = a.mean()
k_n = -statistics.NormalDist().inv_cdf(0.0027 / (a.size * (OPEN - 1)))
parts = { "frames 2 to 10": (2, 10), "11 to 60": (11, 60), "61 to 160": (61, 160), ".rest": (162, LAST) }
worst = { p: (0.0, 0, 0.0) for p in parts }; fall = dict.fromkeys(parts, 0.0)
for k in range(2, LAST + 1):
    b = picture(k)
    down = a - b
    z = np.maximum(down - 1.0, 0.0) / (k_n * steps[k - 1] * one[k - 1] * per_code(0.5 * (a + b)))
    for p, (i, j) in parts.items():
        if i <= k <= j: worst[p] = max(worst[p], (z.max(), k, np.percentile(z, 99))); fall[p] = max(fall[p], down.max())
    a = b
check(a.mean() > first > 1.0 and min(one) > 0.0, "control: the light arrived (the mean code %.2f at the first frame, %.2f converged), the error is published" % (first, a.mean()))
top = max(worst[p] for p in list(parts)[:3])
print("LAW lamp_step_no_reversal.coldopen %.3f <= 1 (of %.2f x the step's error beyond one code; frame %d; the worst frame's 99th percentile %.3f)" % (top[0], k_n, top[1], max(worst[p][2] for p in list(parts)[:3])))
for p in parts: print("  PRINTED: %s: %.3f of the law at frame %d; the largest fall %.0f codes" % (p, worst[p][0], worst[p][1], fall[p]))
if measure and top[0] > 1.0: print("  OVER: no pixel reverses while the scene opens")
else: check(top[0] <= 1.0, "no pixel reverses while the scene opens")
print("gi.lamp_step_no_reversal.coldopen: %s" % ("FAILED (%d)" % fails if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
rc=$?
rm -rf "${WD:?}/data"
exit $rc
