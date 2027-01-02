#!/bin/bash
# gi.hold_after_stop, .court, .firefly, .rest - AFTER ONE CHANGE OF THE LIGHT THE NEW GATHER ARRIVES AND STAYS, AND ONCE IT HAS CONVERGED NO
# PIXEL STEPS (the arm photon.module; the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P2, the three laws of one lamp's step, and
# spikes/photon-rewrite/LEAD-RULINGS-RUN.md 88 and 91). The mean holds nothing: it goes on, and once the view reads `converged` it lengthens.
# THE SCENES, the camera still while it is judged, 480x270: `room`, photon-room, the diffuse light alone (the photon diffuse view), its lamp
# stepped 8 -> 12; `court`, photon-court, the same view, which has no lamp: the camera's 15 m crossing in 60 frames, then its stop; `firefly`,
# photon-firefly, the photon reflections view: its walls, the probes' rough lobe about a small bright emitter (its plate, the traced
# reflection's own, is rtreflect.steps_photon's); no change, laws (iii) and (iv) alone. `rest` has its own law (v).
# THE FRAMES: k = 1..40 after the change, each one; then one every 40 frames to k = 960, then the view's own word (`converged`, inside its published
# bound or the run fails); then 40 more, each one; then, the mean's longest count R later, 40 more, each one.
# THE LAWS (N the gather's cap in frames and R its longest, read from PhotonGather.cpp's kCapFrames and kRestFrames; SE its published relative
# error times the pixel's light; one code more for the 8-bit readback; over the picture's lit pixels the 99th percentile, three sigma leaving
# 0.27 % of a correct one outside):
#   (i) room: NO PIXEL REVERSES: the light rose, so on the 40 frames no pixel falls by more than a step's own error, 3 sqrt(2 / N) SE + 1 code
#       (fast_update.sh derives it). The largest fall is printed: its law is gi.lamp_step_no_reversal's.
#   (ii) THE SUMMED CHANGE FALLS ROUND BY ROUND: the picture's mean light m every 40 frames (a round of the cards and the far probes or more: checked),
#       each round's |m - the one before| no larger than the last's beyond T = 3 sqrt(6) SE m / sqrt(P), P the lit pixels' screen probes, one a
#       16 x 16 tile (two changes that share a reading differ by three readings weighted 1, 2, 1: a variance of 6).
#   (iii) ONCE CONVERGED EVERY STEP IS INSIDE THE ERROR OF ITS OWN FRAME: on each of the 40 frames, 3 r SE + 1 code, SE that frame's, n that
#       frame's count as published. A frame moves the mean by ( x - m ) / n, x's variance sigma^2 and m's V sigma^2, and SE^2 is
#       V' sigma^2 after it: r = ( 1 / n ) sqrt( ( 1 + V ) / V' ), V' = ( 1 - 1 / n )^2 V + 1 / n^2 from the cap's 1 / ( 2N - 1 )
#       (r = sqrt( 2 / N ) while n stays N). AND THE COUNT LENGTHENS: n rises by one a frame, to R.
#   (iv) AT THE MEAN's LONGEST NO PIXEL STEPS: n reads R, and over the 40 frames NO PIXEL of the picture steps by more than K r SE + 1 code, K the
#       normal's two-sided quantile at 0.01 over every comparison made (the lit pixels x 40): one family, so a correct mean fails once
#       in a hundred runs. r at the count R. (RED on the mean that forgets for ever: 6,210 pixels of the court, the largest 15 codes.)
#   (v) rest: A CHANGE AFTER A LONG REST IS FOLLOWED NO SLOWER. Two sessions of the room, R frames past `converged`, then the lamp's step: as shipped, and
#       with the mean kept at its first cap all along (the arm gather.historyFrames). On the step's own frame the count reads N again, and on each of
#       the 40 frames the shipped picture's mean light has come as far as the other's, less 3 sqrt(4) SE m / sqrt(P) (four readings of a mean).
# FIREFLY's ERROR IS NOT NORMAL: about a small bright emitter a single frame's lobe is dark but for rare bright tiles, so no count of sigmas holds a
#       share of its pixels, and the published error is one number for the picture. Its laws are measured on the float picture (hdr), against
#       S = 31 single frames (the arm gather.historyFrames 1, after everything else): (iii) is the same identity in the mean square - a
#       step's, times n^2 / ( 1 + V ), is one more draw of a single frame's about its mean: at most the S draws' mean plus Student's quantile
#       (one-sided, 0.01 over the 40 frames) times their deviation times sqrt( 1 + 1 / S ); (iv) THE STEPS OVER ONE CODE ARE NO MORE THAN THE SAMPLES' OWN
#       AT THE WEIGHT 1 / R: counted in 64 px blocks a frame (wider than the filter spreads one bright tile), the 40 frames' steps against the
#       S single frames' ( x - their mean ) sqrt( 1 + V ) / R: two counts of one rare event, so the first is binomial in their sum with the
#       chance 40 / ( 40 + S ): red where that is under 0.01.
# THE CONTROL: the change moved the light (the picture before it against the converged one).
# usage: hold_after_stop.sh <jahlab> <work dir> room|court|firefly|rest
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; PART=${3:?room, court, firefly or rest}; ROUNDS=24
SRC=$(dirname "$0")/../../engine/src/photon/gather/PhotonGather.cpp
N=$(sed -n 's/^constexpr unsigned kCapFrames = \([0-9]*\)u;$/\1/p' "$SRC")
R=$(sed -n 's/^constexpr unsigned kRestFrames = \([0-9]*\)u;$/\1/p' "$SRC")
[ -n "$N" ] && [ -n "$R" ] || { echo "FAIL: no kCapFrames or kRestFrames in $SRC"; exit 1; }
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
case "$PART" in
    room)  ENV=photon-room;  ROW=gi.hold_after_stop; POSE=1.5,2,3,1.5,1.5,-4 ;;
    court) ENV=photon-court; ROW=gi.hold_after_stop.court; POSE=0,3,18,0,3,-6 ;;
    firefly) ENV=photon-firefly; ROW=gi.hold_after_stop.firefly ;;
    rest)  ENV=photon-room;  ROW=gi.hold_after_stop.rest; POSE=1.5,2,3,1.5,1.5,-4 ;;
    *) echo "usage: hold_after_stop.sh <jahlab> <work dir> room|court|firefly|rest" >&2; exit 64 ;;
esac
rm -rf "${WD:?}"; mkdir -p "$WD"
on() { printf 'arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nroutes gather reflection store photon\nrow aaDesktop 0\n'; }   # (the route it measures, asserted on the next frame: R16)
each() { for k in $(seq 1 40); do printf 'frames 1\nstatus %s.json\nshot %s%d\n' "$1" "$1" "$k"; done; }   # <name>: 40 frames, each one
session() {   # <name>: the script on the standard input
  { on; cat; echo quit; } > "$WD/$1.lab"
  "$LAB" --headless --no-stdin --size 480x270 --data-root "$WD/$1" --env "$ENV" --script "$WD/$1.lab" > "$WD/$1.log" 2>&1
  local rc=$?
  grep -E '^LAB CONVERGED' "$WD/$1.log"
  [ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/$1.log" | head; tail -5 "$WD/$1.log"; exit 1; }
}
if [ "$PART" = rest ]; then
  for arm in data first; do
    { [ $arm = data ] || echo "arm gather.historyFrames $N"
      printf 'photon diffuse\ncamera %s\nconverged\nframes %d\nstatus s.json\nshot before\nlamp lamp intensity 12\n' "$POSE" "$R"; each k; } | session $arm
  done
else
  {
    if [ "$PART" = firefly ]; then printf 'fog off\nhdr\nphoton reflections\n'
    else printf 'photon diffuse\ncamera %s\nconverged\nshot before\nstatus s.json\n' "$POSE"; fi
    case "$PART" in
      room)  echo "lamp lamp intensity 12" ;;
      court) python3 -I -c 'for k in range(1, 61): print("camera 0,3,%.4f,0,3,%.4f\nframes 1" % (18 - 15 * k / 60, -6 - 15 * k / 60))' ;;
    esac
    if [ "$PART" != firefly ]; then
      printf 'shot s0\n'
      for k in $(seq 1 40); do printf 'frames 1\nshot s%d\n' "$k"; done
      for r in $(seq 2 "$ROUNDS"); do printf 'frames 40\nstatus s.json\nshot r%d\n' "$r"; done
    fi
    printf 'converged\nstatus s.json\nshot c0\n'; each c
    printf 'frames %d\nshot h0\n' "$R"; each h
    if [ "$PART" = firefly ]; then
      printf 'arm gather.historyFrames 1\nframes 4\n'; for k in $(seq 1 31); do printf 'frames 1\nshot x%d\n' "$k"; done
    fi
  } | session data
fi
python3 -I - "$WD/data" "$PART" "$N" "$ROUNDS" "$ROW" "$R" "$WD/first" <<'PY'
import json, math, os, statistics, sys
import numpy as np
from PIL import Image
d, part, N, R, row, LONG, first = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), sys.argv[5], int(sys.argv[6]), sys.argv[7]
K = 40
fails = []
def check(ok, what):
    print(("  ok: " if ok else "  FAIL: ") + what)
    if not ok: fails.append(what)
def done():
    print("%s: %s" % (row, "FAILED (%d)" % len(fails) if fails else "PASSED"))
    sys.exit(1 if fails else 0)
def picture(name, of=d):
    if part == "firefly":   # the float picture, in the same display codes, not rounded
        c = np.clip(linear(name), 0.0, 1.0)
        return 255.0 * np.where(c <= 0.0031308, 12.92 * c, 1.055 * c ** (1 / 2.4) - 0.055)
    return np.asarray(Image.open(os.path.join(of, "shots", name + ".png")).convert("RGB")).astype(float)
def linear(name):
    with open(os.path.join(d, "shots", name + ".pfm"), "rb") as f:
        f.readline(); w, h = map(int, f.readline().split()); s = float(f.readline())
        return np.frombuffer(f.read(), "<f4" if s < 0 else ">f4").reshape(h, w, 3)[::-1].astype(float)
def status(name, of=d):
    return [json.loads(l)["gi"] for l in open(os.path.join(of, name + ".json"))]
def light(code):   # sRGB's decode, the display code's light
    v = code / 255.0
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)
# (referee/displaycode.h's oneCodeAt: the width of the code a light falls in)
def se_codes(code, rel):
    c = np.minimum(np.floor(code), 254.0)
    return rel * light(code) / (light(c + 1.0) - light(c))
def student(p, v):   # Student's two-sided quantile at p, v even (its tail a finite sum in theta = atan( t / sqrt( v ) ))
    lo, hi = 0.0, 1e3
    for _ in range(100):
        t = 0.5 * (lo + hi); c2 = v / (v + t * t); term = total = 1.0
        for j in range(2, v, 2): term *= c2 * (j - 1) / j; total += term
        lo, hi = (t, hi) if 1.0 - math.sqrt(1.0 - c2) * total > p else (lo, t)
    return hi
def over(a, b, k, fall=False):   # the 99th percentile of (the step - 1 code) over its error (k: the error over a light), and the largest step
    m = 0.5 * (a + b)
    lit = judged & (m >= 1.0)
    step = (a - b if fall else np.abs(a - b))[lit]
    return np.percentile(np.maximum(step - 1.0, 0.0) / se_codes(m, k)[lit], 99), step.max()
def ratio(V, n):   # a step's deviation over the mean's after it, and that mean's variance (of a frame's)
    W = (1.0 - 1.0 / n) ** 2 * V + 1.0 / n ** 2
    return math.sqrt((1.0 + V) / W) / n, W
judged = np.ones(picture("before" if part != "firefly" else "c0").shape, bool)
if part == "firefly":   # all but the plate (3 x 3 m about 0, its top at y 0.02; 10 cm beyond it too), from the fixture's stop
    H, W = judged.shape[:2]
    e = np.array((0.0, 1.6, 2.4)); f = np.array((0.0, 0.0, -0.5)) - e; f /= np.linalg.norm(f); right = np.cross(f, (0, 1, 0)); right /= np.linalg.norm(right)
    up = np.cross(right, f); ty = math.tan(math.radians(22.5)); ys, xs = np.mgrid[0:H, 0:W] + 0.5
    ray = f + ((xs / (0.5 * W) - 1) * ty * W / H)[..., None] * right + ((1 - ys / (0.5 * H)) * ty)[..., None] * up
    at = e + ray * ((0.02 - e[1]) / np.minimum(ray[..., 1], -1e-6))[..., None]
    judged &= ~((ray[..., 1] < 0) & (abs(at[..., 0]) < 1.6) & (abs(at[..., 2]) < 1.6))[..., None]
if part == "rest":
    a, b = status("k"), status("k", first)
    se = b[0]["gather"]["photonSe"]
    light_of = lambda of: [light(picture(n, of)).mean() for n in ["before"] + ["k%d" % k for k in range(1, K + 1)]]
    A, B = light_of(d), light_of(first)
    was = status("s")[0]["gather"]["photonMeanFrames"]
    T = 3.0 * 2.0 * se * B[-1] / ((picture("before", first) >= 1.0).any(axis=2).sum() / 256.0) ** 0.5
    check(was == LONG and B[-1] - B[0] > 3 * T, "control: the mean had its longest count (%d frames) before the step, and the step moved the light by %.1f T" % (was, (B[-1] - B[0]) / T))
    print("LAW rest.count %d <= %d (the frames in the mean on the step's own frame)" % (a[0]["gather"]["photonMeanFrames"], N))
    check(a[0]["gather"]["photonMeanFrames"] == N, "(v) the step's own frame blends at 1 / %d" % N)
    behind = max(((B[k] - B[0]) - (A[k] - A[0]), k) for k in range(1, K + 1))
    print("  the light come, shipped / at the first cap, of the 40th frame's: %s" % " ".join("%d:%.3f/%.3f" % (k, (A[k] - A[0]) / (B[-1] - B[0]), (B[k] - B[0]) / (B[-1] - B[0])) for k in (1, 2, 5, 10, 20, 40)))
    print("LAW rest.behind %.3f <= 1 (of T, the furthest behind the mean that never rested: k %d)" % (behind[0] / T, behind[1]))
    check(behind[0] <= T, "(v) a change after a long rest is followed no slower")
    done()
if part != "firefly":
    S = status("s")
    se = S[-1]["gather"]["photonSe"]
    rounds = [max(s["cards"]["bounceRound"], s["cards"]["directRound"], s["gather"]["farRound"]) for s in S]
    before, held = picture("before"), picture("c0")
    lit = 0.5 * (before + held) >= 1.0
    moved = np.percentile(np.abs(before - held)[lit], 99)
    check(moved > 2.0, "control: the change moved the light (p99 %.1f codes)" % moved)
    check(se > 0.0 and max(rounds) <= K, "the mean publishes an error (%.4f) and a round is at most %d frames (%d)" % (se, K, max(rounds)))
if part == "room":
    q = max(over(picture("s%d" % (k - 1)), picture("s%d" % k), 3.0 * (2.0 / N) ** 0.5 * se, True) + (k,) for k in range(1, K + 1))
    print("LAW reversal.p99 %.3f <= 1 (of 3 sqrt(2 / N) SE beyond 1 code, the worst of %d frames: k %d; its largest fall %.0f codes)" % (q[0], K, q[2], q[1]))
    check(q[0] <= 1.0, "(i) no pixel reverses after the step")
if part != "firefly":
    m = [light(picture(n)).mean() for n in ["s0", "s%d" % K] + ["r%d" % r for r in range(2, R + 1)]]
    change = [abs(b - a) for a, b in zip(m, m[1:])]
    T = 3.0 * 6.0 ** 0.5 * se * m[-1] / (lit.any(axis=2).sum() / 256.0) ** 0.5
    rise = max((b - a, r + 2) for r, (a, b) in enumerate(zip(change, change[1:])))
    print("  the changes a round, over T %.6f of a light of %.4f: %s" % (T, m[-1], " ".join("%.2f" % (c / T) for c in change)))
    print("LAW round.rise %.3f <= 1 (of T; the round %d over the one before)" % (rise[0] / T, rise[1]))
    check(rise[0] <= T, "(ii) the summed change falls round by round")
C = [s["gather"] for s in status("c")]
V, q, seen = 1.0 / (2.0 * N - 1.0), (0.0, 0.0, 0), []
for i in range(N + 1, C[0]["photonMeanFrames"]): V = ratio(V, i)[1]
if part == "firefly":
    S = 31
    alone = np.stack([linear("x%d" % k) for k in range(1, S + 1)])
    draws = [((a - alone.mean(axis=0))[judged] ** 2).mean() * S / (S - 1.0) for a in alone]
    square, spread = np.mean(draws), np.std(draws, ddof=1)
    allowed = square + student(0.02 / K, S - 1) * spread * math.sqrt(1.0 + 1.0 / S)
for k, g in enumerate(C, 1):
    count, was = g["photonMeanFrames"], V
    r, V = ratio(V, count)
    a, b = picture("c%d" % (k - 1)), picture("c%d" % k)
    step = np.abs(a - b) * judged
    if part == "firefly": q = max(q, ((((linear("c%d" % k) - linear("c%d" % (k - 1)))[judged] ** 2).mean() * count ** 2 / (1.0 + was)) / allowed, step.max(), k))
    else: q = max(q, over(a, b, 3.0 * r * g["photonSe"]) + (k,))
    seen.append(int((step > 1.0).any(axis=2).sum()))
print("  the pixels over 1 code a frame after `converged`: %s" % " ".join("%d:%d" % (k, seen[k - 1]) for k in (1, 2, 5, 10, 20, 40)))
if part == "firefly": print("LAW step.square %.3f <= 1 (of a single frame's mean square allowed, %.3f of its mean; the worst of the %d frames after `converged`: k %d; its largest %.0f codes)" % (q[0], allowed / square, K, q[2], q[1]))
else: print("LAW step.p99 %.3f <= 1 (of 3 r SE beyond 1 code, the worst of the %d frames after `converged`: k %d; its largest %.0f codes)" % (q[0], K, q[2], q[1]))
check(q[0] <= 1.0, "(iii) once converged every step is inside its own frame's error")
n = [g["photonMeanFrames"] for g in C]
check(all(b == min(a + 1, LONG) for a, b in zip(n[2:], n[3:])), "(iii) the mean lengthens by a frame a frame once the view has converged (%d .. %d)" % (n[0], n[-1]))
G = [s["gather"] for s in status("h")]
for i in range(LONG): V = ratio(V, min(C[-1]["photonMeanFrames"] + 1 + i, LONG))[1]
r = ratio(V, LONG)[0]
pictures = [picture("h%d" % k) for k in range(K + 1)]
steps = [np.abs(b - a) * judged for a, b in zip(pictures, pictures[1:])]
largest = max(s.max() for s in steps)
check(G[0]["photonMeanFrames"] == LONG and G[-1]["photonMeanFrames"] == LONG, "(iv) the mean has its longest count (%d, %d)" % (G[0]["photonMeanFrames"], G[-1]["photonMeanFrames"]))
if part == "firefly":
    middle = alone.mean(axis=0); dim = judged & (picture("h0") < 254.0)
    wide = se_codes(picture("h0"), 1.0) / np.maximum(light(picture("h0")), 1e-9)
    def blocks(s):
        at = np.nonzero(((s > 1.0) & dim).any(axis=2)); return len(set(zip(at[0] // 64, at[1] // 64)))
    made = sum(blocks(s) for s in steps)
    drawn = sum(blocks(np.abs(a - middle) * math.sqrt(1.0 + V) / LONG * wide) for a in alone)
    chance = sum(math.comb(made + drawn, i) * (K / (K + S)) ** i * (S / (K + S)) ** (made + drawn - i) for i in range(made, made + drawn + 1))
    print("LAW rest.chance %.4f >= 0.01 (%d blocks of %d frames held a step over 1 code at the count %d, %d of the %d single frames' at that weight; the largest step %.2f codes)" % (chance, made, K, LONG, drawn, S, largest))
    check(chance >= 0.01, "(iv) at the mean's longest the steps over one code are the samples' own rare ones")
else:
    z = statistics.NormalDist().inv_cdf(1.0 - 0.5 * 0.01 / (K * int((judged & (pictures[0] >= 1.0)).sum())))
    past = np.zeros(judged.shape[:2], bool)
    for g, a, b, s in zip(G, pictures, pictures[1:], steps): past |= (s > z * r * se_codes(0.5 * (a + b), g["photonSe"]) + 1.0).any(axis=2)
    print("LAW rest.pixels %d <= 0 (of %d pixels, over %.2f r SE + 1 code on a frame of %d at the count %d; the largest step %.0f codes)" % (past.sum(), judged.any(axis=2).sum(), z, K, LONG, largest))
    check(past.sum() == 0, "(iv) at the mean's longest no pixel steps")
done()
PY
