#!/bin/bash
# gi.fast_update - THE NEW GATHER's DIFFUSE LIGHT AFTER A MOTION (the arm photon.module; the lead repo's
# SPECS/PHOTON_REWRITE_SPEC.md section 4, P1, and spikes/photon-rewrite/LEAD-RULINGS-P2-PREFLIGHT.md 37): the published state tells
# a motion from a still scene, is settled a stated number of frames after it, and no pixel steps by more than its mean's own error
# allows. HOW FAST the light follows is gi.card_follow_bound's.
# THE SCENE: photon-glass, the diffuse light alone (the photon diffuse view, 480x270), its mover slid 1.5 m in 60 frames,
# then still, once every card's mean stands at its cap. THE FRAMES JUDGED: the 60 after the stop, one by one (k = 1 is the first still frame), and one 60 later (held).
# THE LAWS (N the mean's cap in frames, read from PhotonGather.cpp's kCapFrames; SE its published relative error times the
# pixel's light: the capped mean's, sigma / sqrt(2N - 1)):
#   (1) THE PUBLISHED STATE SEES THE MOTION: the frames at the cap read 0 on the slide's last frame; from the settled frame
#       on they rise by one a frame: a still scene is told as one.
#   (2) THE SETTLE's LENGTH: the frames at the cap read N at frame L + 2N at the latest, L the last frame after the stop on
#       which the cards' own work moved (their relights, captures and resident set, read from the status; printed: the
#       cards' lag, not the mean's). 2N frames of unmoved input leave (1 - 1/N)^(2N) = 0.12 of a change (N = 10).
#   (3) THE STEP (R13): on each of the 60 frames a pixel's step is at most 3 sqrt(2 / N) SE + 1 code. THE DERIVATION: a frame moves the
#       mean by (x - m) / N, x the frame's own sample (of variance sigma^2 = (2N - 1) SE^2) and m the mean before it (SE^2), drawn
#       apart: (2N SE^2) / N^2, a spread of sqrt(2 / N) SE, 0.447 SE at N = 10; three of them, 1.34 SE. The 99th percentile over the
#       picture's lit pixels (three sigma over n pixels leaves 0.27 % of a correct estimator outside); 1 code the 8-bit readback's.
# THE CONTROL: the slide moved the light (the picture before it against the held one, over 3 sqrt(2) SE + 1 code).
# RED, each once (the lead repo's spikes/photon-rewrite/red-once/): the world's changes left out of the published state (law 1); the
# cap's count begun 10 frames late (law 2); the blend held at 1 (law 3: gi.fast_update-law3-blend-held-at-1.txt).
# gi.fast_update runs on the gather's own picture (`row aaDesktop 0`: no anti-aliasing); gi.fast_update.smoothed (MODE
# `smoothed`) on THE PRODUCT's picture, the smoothed SMAA drawn, under the same laws: the AA must not show the motion late.
# usage: fast_update.sh <jahlab> <work dir> [smoothed]
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; MODE=${3:-gi}
SRC=$(dirname "$0")/../../engine/src/photon/gather/PhotonGather.cpp
N=$(sed -n 's/^constexpr unsigned kCapFrames = \([0-9]*\)u;$/\1/p' "$SRC")
[ -n "$N" ] || { echo "FAIL: no kCapFrames in $SRC"; exit 1; }
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
{
  printf 'arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nenvcam 0\n'
  echo "routes gather reflection store photon"   # the route it measures, asserted on the next frame (R16)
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
python3 -I - "$WD/data" "$MODE" "$N" <<'PY'
import json, os, sys
import numpy as np
from PIL import Image
d, mode, N = sys.argv[1], sys.argv[2], int(sys.argv[3])
K = 60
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
def p99(a, b, k, se):   # the 99th percentile of (|a - b| - 1 code) over k errors, and of the difference itself
    m = 0.5 * (a + b)
    lit = m >= 1.0
    diff = np.abs(a - b)[lit]
    return np.percentile(np.maximum(diff - 1.0, 0.0) / (k * se_codes(m, se)[lit]), 99), np.percentile(diff, 99), diff.max(), diff.size
S = [json.loads(l)["gi"] for l in open(os.path.join(d, "s.json"))]
at = [s["gather"]["photonFramesAtCap"] for s in S[:K + 1]]
cards = [[s["cards"][c] for c in ("relights", "captures", "residentHash")] for s in S]
L = max([k for k in range(1, K + 1) if cards[k] != cards[k - 1]] or [0])
T = next((k for k in range(1, K + 1) if at[k] >= N), 0)
settled = T or K
se = S[settled]["gather"]["photonSe"]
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
steps = [p99(picture("s%d" % (k - 1)), picture("s%d" % k), 3.0 * (2.0 / N) ** 0.5, se) for k in range(1, K + 1)]
w = max(range(K), key=lambda i: steps[i][0])
print("LAW step.p99 %.3f <= 1 (of 3 sqrt(2 / N) SE beyond 1 code, the worst of %d frames: k %d; p99 %.1f codes, the largest %.0f, n %d)"
      % ((steps[w][0], K, w + 1) + steps[w][1:]))
check(steps[w][0] <= 1.0, "(3) no step past the mean's own error on the %d frames after the stop" % K)
name = "gi.fast_update" + (".smoothed" if mode == "smoothed" else "")
print("%s: %s" % (name, "FAILED (%d)" % len(fails) if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
