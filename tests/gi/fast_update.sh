#!/bin/bash
# gi.fast_update - THE NEW GATHER's DIFFUSE LIGHT AFTER A MOTION (the arm photon.module; the lead repo's
# SPECS/PHOTON_REWRITE_SPEC.md section 4, P1, and spikes/photon-rewrite/LEAD-RULINGS-P1-GATE.md ruling 2): from the frame the
# motion stops, its mean goes to the settled light at the running mean's own rate, is settled a stated number of frames
# later, and no pixel steps by more than the error it publishes. The cards' bounce starts its mean again at every change the
# motion makes, so after the stop the light also follows it: the bounds below hold the cards' own recursion and error.
# THE SCENE: photon-glass, the diffuse light alone (the photon diffuse view, 480x270), its mover slid 1.5 m in 60 frames,
# then still, once every card's mean stands at its cap. THE FRAMES JUDGED: the 60 after the stop, one by one (k = 1 is the first still frame), and one 60 later (held).
# THE LAWS (N the mean's cap in frames, read from PhotonGather.cpp's kCapFrames; SE its published relative error times the
# pixel's light: the capped mean's, sigma / sqrt(2N - 1); f(k) the share of a step the picture shows k frames after the cards'
# last restart, card_follow from CardSchedule.h: the direct light's frames, the cards' rounds and means, the gather's cap, at
# the published work and budget; SE_k the two errors together: SE, and a card texel's own, held through a round and so not
# lowered by the gather's mean - its published relative error at the cap x sqrt(32 / v), v the fewest visits yet, on the bounce's
# share R of a hit's light, over the 64 rays of a probe):
#   (1) THE PUBLISHED STATE SEES THE MOTION: the frames at the cap read 0 on the slide's last frame; from the settled frame
#       on they rise by one a frame: a still scene is told as one.
#   (2) THE SETTLE's LENGTH: the frames at the cap read N at frame L + 2N at the latest, L the last frame after the stop on
#       which the cards' own work moved (their relights, captures and resident set, read from the status; printed: the
#       cards' lag, not the mean's). 2N frames of unmoved input leave (1 - 1/N)^(2N) = 0.12 of a change (N = 10).
#   (3) THE SETTLED PICTURE is the held one within the two pictures' errors and what the cards still owe:
#       |a - b| <= 3 sqrt(2) SE_k + (1 - f) |stop - held| + 1 code.
#   (4) THE APPROACH: 1 - f(k) of a change is left after k frames. Over the pixels the stop left open (d,
#       their light less the held one's, past twice the two errors; linear light, the hdr shot) the share still open, <s_k -
#       held, d> / <d, d>, is at most that at every k of 1..60, beyond the errors carried through the same projection:
#       3 sqrt(2) SE_k, the pixels of one tile of 32 px (the 4 x 4 probes a pixel's filtered read reaches) and its channels
#       taken as one draw, the tiles as independent.
#   (5) THE STEP (R13): on each of the 60 frames a pixel's step is at most 3 SE + 1 code. (A step's own spread is SE sqrt(2 /
#       N): the published error bounds it with room for the pixels noisier than their probes' mean.)
#   (3) and (5) in the family form: the 99th percentile over the picture's lit pixels (three sigma over n pixels leaves
#   0.27 % of a correct estimator outside); + 1 code is the 8-bit readback's rounding.
# THE CONTROLS: the slide moved the light (the picture before it against the held one, over the same bar); the stop left
# pixels open (law 4 has something to follow).
# R, THE ROOM's MEAN REFLECTANCE, by area: 384 m2 of matte 0.2159 (its opening: 0.2153), 31.3 m2 of it under metal of 0.787 and 3.2
# under metal of 0.890: 0.2153 + (31.3 x 0.571 + 3.2 x 0.674) / 384 = 0.267.
# RED, each once (the lead repo's spikes/photon-rewrite/red-once/): the cap's count begun 10 frames late (law 2); the wait for the
# cards' cap left out (law 4); the blend held at 1 (law 5); the world's changes left out of the published state (law 1). NOT SHOWN
# RED since the cards settle first: law 3. A blend at 1/20 no longer reds law 4 (0.079 of 0.152: on a settled light the slide opens
# the mover's surroundings alone, 11 tiles); gi.card_follow_bound's law 1 reds on it.
# gi.fast_update runs on the gather's own picture (`row aaDesktop 0`: no anti-aliasing); gi.fast_update.smoothed (MODE
# `smoothed`) on THE PRODUCT's picture, the smoothed SMAA drawn, under the same laws: the AA must not show the motion late.
# usage: fast_update.sh <jahlab> <card_follow> <work dir> [smoothed]
set -u
LAB=${1:?jahlab}; FOLLOW=${2:?card_follow}; WD=${3:?work dir}; MODE=${4:-gi}
SRC=$(dirname "$0")/../../engine/src/photon/gather/PhotonGather.cpp
N=$(sed -n 's/^constexpr unsigned kCapFrames = \([0-9]*\)u;$/\1/p' "$SRC")
[ -n "$N" ] || { echo "FAIL: no kCapFrames in $SRC"; exit 1; }
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
{
  printf 'hdr\narm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nenvcam 0\n'
  echo "routes gather reflection store"   # the route it measures, asserted on the next frame (R16)
  [ "$MODE" = smoothed ] || echo "row aaDesktop 0"
  printf 'photon diffuse\nuntil gi.cards.bounceFramesAtCap >= 1 1500\nuntil gi.gather.photonFramesAtCap >= %d 600\nshot before\n' "$N"
  printf 'slide mover -1.5,0,0 60\nstatus s.json\nshot s0\n'
  for k in $(seq 1 60); do printf 'frames 1\nstatus s.json\nshot s%d\n' "$k"; done
  printf 'frames 60\nstatus s.json\nshot held\nquit\n'
} > "$WD/f.lab"
"$LAB" --headless --no-stdin --size 480x270 --data-root "$WD/data" --env photon-glass --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
grep -E '^LAB UNTIL' "$WD/f.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; tail -5 "$WD/f.log"; exit 1; }
python3 -I - "$WD/data" "$MODE" "$N" "$FOLLOW" <<'PY'
import json, os, subprocess, sys
import numpy as np
from PIL import Image
d, mode, N = sys.argv[1], sys.argv[2], int(sys.argv[3])
K, TILE, R = 60, 32, 0.267
fails = []
def check(ok, what):
    print(("  ok: " if ok else "  FAIL: ") + what)
    if not ok: fails.append(what)
def picture(name):
    return np.asarray(Image.open(os.path.join(d, "shots", name + ".png")).convert("RGB")).astype(float)
def linear(name):   # the frame's radiance before the grade (the hdr shot)
    with open(os.path.join(d, "shots", name + ".pfm"), "rb") as f:
        f.readline()
        w, h = map(int, f.readline().split())
        f.readline()
        return np.frombuffer(f.read(), "<f4").reshape(h, w, 3).astype(float)
def light(code):   # sRGB's decode, the display code's light
    v = code / 255.0
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)
# (referee/displaycode.h's oneCodeAt: the width of the code a light falls in)
def se_codes(code, rel):
    c = np.minimum(np.floor(code), 254.0)
    return rel * light(code) / (light(c + 1.0) - light(c))
def p99(a, b, k, se, owed=0.0):   # the 99th percentile of (|a - b| - 1 code - owed) over k errors, and of the difference itself
    m = 0.5 * (a + b)
    lit = m >= 1.0
    diff = np.abs(a - b)[lit]
    return np.percentile(np.maximum(diff - 1.0 - (owed[lit] if np.ndim(owed) else owed), 0.0) / (k * se_codes(m, se)[lit]), 99), np.percentile(diff, 99), diff.max(), diff.size
S = [json.loads(l)["gi"] for l in open(os.path.join(d, "s.json"))]
at = [s["gather"]["photonFramesAtCap"] for s in S[:K + 1]]
cards = [[s["cards"][c] for c in ("relights", "captures", "residentHash")] for s in S]
L = max([k for k in range(1, K + 1) if cards[k] != cards[k - 1]] or [0])
T = next((k for k in range(1, K + 1) if at[k] >= N), 0)
settled = T or K
se = S[settled]["gather"]["photonSe"]
C = [s["cards"] for s in S]
back = max([k for k in range(1, K + 1) if C[k]["bounceRestarts"] != C[k - 1]["bounceRestarts"]] or [0])   # the last restart's frame
work = C[K]["bounceWork"]   # (4 calls a texel; the lamp's direct light one)
f = [float(v) for v in subprocess.run([sys.argv[4], "shares", str(R), str(work // 4), str(work), str(C[K]["traceBudget"]), str(N), str(K)],
                                      check=True, capture_output=True, text=True).stdout.split()]
left = [1.0] * (back + 1) + [1.0 - v for v in f]   # (by the frame after the stop)
capped = S[-1]["cards"]["bounceSe"]
seat = [(se ** 2 + (R * capped * (32.0 / min(max(c["bounceVisitsLeast"], 1), 32)) ** 0.5 / 8.0) ** 2) ** 0.5 for c in C]
print("  the cards: %d calls a round of %d a frame, their mean's error %.4f of the bounce, the last restart on frame %d; the share still "
      "open %.3f / %.3f / %.3f on frames 10 / 20 / 30" % (work, C[K]["traceBudget"], capped, back, left[10], left[20], left[30]))
check(work > 0 and capped > 0.0, "the cards publish their round and their error")
print("  the cap %d frames, the published error %.4f of the light; after the stop the cards' work moved last on frame %d, "
      "the mean settled on frame %d" % (N, se, L, T))
check(at[0] == 0 and T > 0 and at[T:] == list(range(N, N + K - T + 1)),
      "(1) the published state sees the motion, and the still scene after it")
check(se > 0.0, "the mean publishes an error")
print("LAW settle.frames %d <= %d (the cards' lag %d + 2N)" % (T, L + 2 * N, L))
check(0 < T <= L + 2 * N, "(2) settled inside twice the cap after the last input moved")
held, before = picture("held"), picture("before")
moved = p99(before, held, 3.0 * 2.0 ** 0.5, se)
check(moved[0] > 1.0, "control: the slide moved the light (p99 %.1f codes, %.2f of the bar)" % (moved[1], moved[0]))
r = p99(picture("s%d" % settled), held, 3.0 * 2.0 ** 0.5, seat[settled], left[settled] * np.abs(picture("s0") - held))
print("LAW settle.p99 %.3f <= 1 (of 3 sqrt(2) SE beyond 1 code and the cards' share; p99 %.1f codes, the largest %.0f, n %d)" % r)
check(r[0] <= 1.0, "(3) the settled picture is the held one within their errors")
end = linear("held")
bar = 3.0 * 2.0 ** 0.5 * se * end
off = linear("s0") - end
open_ = np.abs(off) > 2.0 * bar
check(open_.any(), "control: the stop left %d of %d values open" % (open_.sum(), open_.size))
if open_.any():
    energy = (off[open_] ** 2).sum()
    one = np.where(open_, 3.0 * 2.0 ** 0.5 * end * np.abs(off), 0.0).sum(2)   # (of an error of 1)
    one = np.pad(one, [(0, -n % TILE) for n in one.shape])
    tiles = one.reshape(one.shape[0] // TILE, TILE, one.shape[1] // TILE, TILE).sum((1, 3))
    err = [np.sqrt((tiles ** 2).sum()) / energy * seat[k] for k in range(1, K + 1)]
    over = [((linear("s%d" % k) - end)[open_] * off[open_]).sum() / energy - left[k] for k in range(1, K + 1)]
    w = max(range(K), key=lambda i: over[i] - err[i])
    print("  the open share on frames 1, 6, 11 ...: " + " ".join("%.3f" % (over[k - 1] + left[k]) for k in range(1, K + 1, 5)))
    print("LAW approach.over %.3f <= %.3f (the open share beyond 1 - f(k), the worst of %d frames: k %d, open %.3f; %d tiles)"
          % (over[w], err[w], K, w + 1, over[w] + left[w + 1], (tiles > 0).sum()))
    check(over[w] <= err[w], "(4) the light goes to the settled one at the two means' rate")
steps = [p99(picture("s%d" % (k - 1)), picture("s%d" % k), 3.0, se) for k in range(1, K + 1)]
w = max(range(K), key=lambda i: steps[i][0])
print("LAW step.p99 %.3f <= 1 (of 3 SE beyond 1 code, the worst of %d frames: k %d; p99 %.1f codes, the largest %.0f, n %d)"
      % ((steps[w][0], K, w + 1) + steps[w][1:]))
check(steps[w][0] <= 1.0, "(5) no step past the published error on the %d frames after the stop" % K)
name = "gi.fast_update" + (".smoothed" if mode == "smoothed" else "")
print("%s: %s" % (name, "FAILED (%d)" % len(fails) if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
