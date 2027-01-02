#!/bin/bash
# gi.noise_ceiling.<scene>.<tier> - A STILL PICTURE DOES NOT MOVE, ONCE `converged` (the arm photon.module; the lead repo's SPECS/PHOTON_REWRITE_SPEC.md
# section 4, P5, THE NOISE GATE). The displayed picture itself, whole, in BOTH EYES of a stereo view, as the tier ships it: scene and camera
# still, the 40 frames after the view first reads `converged` (the shortest means a converged picture ever has: from there they lengthen).
#   .p99     over the displayed values of each frame pair (every pixel, three channels) the 99th percentile of the step is at most ONE CODE.
#   .blocks  NO 8 x 8 BLOCK's MEAN STEPS BY MORE THAN ITS OWN ERROR: |m(t+1) - m(t)| <= k e + 1 / 8 code. e = the mean of its pixels' s, for the
#            spread of a mean is at most the mean of the spreads (a block's pixels share probes and filter taps: taken as wholly correlated, an
#            upper bound). s^2 = the sum over the picture's two parts, each drawn alone after the 40 frames (the diffuse and the reflections views), of
#            (a step's share x the part's published relative error x the pixel's light of that part)^2, in codes; the reflections' part takes the larger of
#            the rough lobe's and the traced reflection's (a pixel reads one, the other or a share of each: at most the larger). A STEP's SHARE: a mean of n frames moves by (x - m) / n, which over its
#            own error is (1 / n) sqrt((1 + V) / V') (hold_after_stop.sh (iii)); sqrt(2 / N) where n stays at its cap N.
#            k = the normal's two-sided point at 0.27 % for the whole family, every block, channel, eye and frame pair judged: computed.
#            1 / 8 CODE, THE ROUNDING: eight of the 64 pixels turning their code together. (64 independent roundings before and after have a spread of
#            sqrt(2 / 12 / 64) = 0.05 codes, and a converged picture's are the same but for the few pixels at a code's edge.)
# PRINTED: .count, the values that step by more than a code; .largest, the largest step; .ceiling, each part's largest published error at display code 180
# against sqrt(N / 2) / 2.58 codes, N its cap (2.58 SE sqrt(2 / N) <= 1 code: .p99 for a normal error); for `area`, the step law on the lit
# plate's underside in the left eye: the 99th percentile of (step - 1) / (3 x its error).
# THE CONTROL: the picture is lit, and both eyes differ.
# RED ONCE: the arm gather.historyFrames, the diffuse mean's count held at the last argument (the lead repo's spikes/photon-rewrite/red-once/).
# `measure` instead: the laws are printed, over or not (a scene whose figures are the lead's list, tests/gi/CMakeLists.txt).
# usage: noise_ceiling.sh <jahlab> <work dir> room|mirror|area low|medium|high|epic [measure | the mean's count held]
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; PART=${3:?the scene}; TIER=${4:?the tier}; HELD=${5:-}; MEASURE=0; [ "$HELD" != measure ] || { HELD=''; MEASURE=1; }
case "$PART" in room) ENV=photon-room ;; mirror) ENV=mirror-hold ;; area) ENV=photon-area ;; *) echo "usage: noise_ceiling.sh <jahlab> <work dir> room|mirror|area <tier>" >&2; exit 64 ;; esac
SRC=$(dirname "$0")/../../engine/src/photon
N=$(sed -n 's/^constexpr unsigned kCapFrames = \([0-9]*\)u;$/\1/p' "$SRC/gather/PhotonGather.cpp")
[ -n "$N" ] || { echo "FAIL: no kCapFrames in PhotonGather.cpp"; exit 1; }
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
{
  [ -z "$HELD" ] || echo "arm gather.historyFrames $HELD"
  # (the route it measures, asserted on the next frame: Low sends no reflection ray, its rough lobe answers)
  printf 'tier %s\n' "$TIER"
  if [ "$TIER" = low ]; then echo 'routes gather store photon'; else echo 'routes gather reflection store photon'; fi
  printf 'converged\nshot f0\n'
  for k in $(seq 1 40); do printf 'frames 1\nstatus s.json\nshot f%d\n' "$k"; done
  printf 'photon diffuse\nframes 40\nshot diffuse\nphoton reflections\nframes 40\nshot specular\nquit\n'
} > "$WD/f.lab"
"$LAB" --headless --no-stdin --stereo --size 480x270 --data-root "$WD/data" --env "$ENV" --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
grep -E '^LAB (CONVERGED|ROUTES)' "$WD/f.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; exit 1; }
python3 -I - "$WD/data" "$PART" "$TIER" "$N" "${HELD:-0}" "$MEASURE" <<'PY'
import json, math, os, statistics, sys
import numpy as np
from PIL import Image
d, part, tier, N, held, measure = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5]), sys.argv[6] == "1"
K, row, fails = 40, "noise_ceiling.%s.%s" % (part, tier), 0
def check(ok, what):
    global fails
    print(("  ok: " if ok else "  FAIL: ") + what)
    fails += not ok
def law(ok, what):   # (a `measure` row prints its laws)
    if measure and not ok: print("  OVER: " + what)
    else: check(ok, what)
def light(code):
    v = code / 255.0
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)
def per_code(code):   # a light of 1 about that code, in codes (referee/displaycode.h's oneCodeAt)
    c = np.minimum(np.floor(code), 254.0)
    return 1.0 / (light(c + 1.0) - light(c))
def share(V, n):   # a step's deviation over the mean's after it, and that mean's variance (of a frame's)
    W = (1.0 - 1.0 / n) ** 2 * V + 1.0 / n ** 2
    return math.sqrt((1.0 + V) / W) / n, W
G = [json.loads(l)["gi"]["gather"] for l in open(os.path.join(d, "s.json"))]
def picture(name): return np.asarray(Image.open(os.path.join(d, "shots", name + ".png")).convert("RGB")).astype(float)
P = [picture("f%d" % k) for k in range(K + 1)]
diffuse, specular = light(picture("diffuse") + 0.5), light(picture("specular") + 0.5)   # (the code's upper edge: never under the light)
h, w = P[0].shape[:2]
half = w // 2
check(P[0].mean() > 8.0 and np.abs(P[0][:, :half] - P[0][:, half:]).mean() > 0.1, "control: the picture is lit (mean code %.1f), the eyes differ by %.1f codes" % (P[0].mean(), np.abs(P[0][:, :half] - P[0][:, half:]).mean()))
def blocks(a):   # each eye's own 8 x 8 blocks, whole ones
    return np.concatenate([e[:h // 8 * 8, :half // 8 * 8].reshape(h // 8, 8, half // 8, 8, 3).mean(axis=(1, 3)) for e in (a[:, :half], a[:, half:])])
made = K * (h // 8) * (half // 8) * 2 * 3
k_n = statistics.NormalDist().inv_cdf(1.0 - 0.5 * 0.0027 / made)
V = 1.0 / (2.0 * N - 1.0)
for i in range(N + 1, G[0]["photonMeanFrames"]): V = share(V, i)[1]
p99, worst, count, largest, strip, errors = (0.0, 0), (0.0, 0, 0.0, 0.0, (0, 0, 0)), 0, 0.0, 0.0, [0.0, 0.0, 0.0]
for k, g in enumerate(G, 1):
    r, V = share(V, held or g["photonMeanFrames"])
    fixed = math.sqrt(2.0 / 12.0)   # (the reflection's cap)
    now = [g["photonSe"], g["photonRoughSe"], g["photonReflectSe"]]
    errors = [max(a, b) for a, b in zip(errors, now)]
    d_err, s_err = r * max(now[0], 0.0), max(r * max(now[1], 0.0), fixed * max(now[2], 0.0))
    a, b = P[k - 1], P[k]
    step = np.abs(b - a)
    p99 = max(p99, (np.percentile(step, 99), k)); count += int((step > 1.0).sum()); largest = max(largest, step.max())
    s = np.hypot(d_err * diffuse, s_err * specular) * per_code(0.5 * (a + b))
    m, e = np.abs(blocks(b) - blocks(a)), blocks(s)
    over = m / (k_n * e + 0.125); at = np.unravel_index(over.argmax(), over.shape)
    worst = max(worst, (over[at], k, m[at], e[at], tuple(int(v) for v in at)))
    if part == "area":   # the plate's underside: the stop's picture rows 0 to 12 of 256, left of x 172 of 256
        y, x = 12 * h // 256, half // 2 + 44 * h // 256
        strip = max(strip, np.percentile((np.maximum(step - 1.0, 0.0) / (3.0 * np.maximum(s, 1e-9)))[:y, :x], 99))
print("LAW %s.p99 %.3f <= 1 (codes, the worst of %d frame pairs: k %d)" % (row, p99[0], K, p99[1]))
law(p99[0] <= 1.0, "the 99th percentile of a still picture's step is at most one code")
print("LAW %s.blocks %.3f <= 1 (of %.2f e + 1 / 8 code over %d block values, the worst: k %d, a step of %.3f codes where e is %.4f, the %s eye's pixels %d, %d)" % (row, worst[0], k_n, made, worst[1], worst[2], worst[3],
      "right" if worst[4][0] >= h // 8 else "left", worst[4][1] * 8, worst[4][0] % (h // 8) * 8))
law(worst[0] <= 1.0, "no 8 x 8 block's mean steps by more than its own error")
print("  PRINTED: %s.count %d of %d values over one code; .largest %.0f codes" % (row, count, K * P[0].size, largest))
at180 = float(light(np.array(180.0)) * per_code(np.array(180.0)))
print("  PRINTED: %s.ceiling the diffuse mean %.2f, the rough lobe %.2f codes of %.2f; the reflection %.2f of %.2f; the mean held %d to %d frames" % (row, errors[0] * at180, errors[1] * at180, math.sqrt(N / 2.0) / 2.58,
      errors[2] * at180, math.sqrt(12 / 2.0) / 2.58, G[0]["photonMeanFrames"], G[-1]["photonMeanFrames"]))
if part == "area": print("  PRINTED: %s.strip %.3f (the underside's step law, of 3 x its error beyond one code)" % (row, strip))
print("gi.%s: %s" % (row, "FAILED (%d)" % fails if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
rc=$?
rm -rf "${WD:?}/data"
exit $rc
