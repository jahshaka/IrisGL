#!/bin/bash
# gi.fast_update - THE NEW GATHER's DIFFUSE LIGHT AFTER A MOTION (the arm photon.module; the lead repo's
# SPECS/PHOTON_REWRITE_SPEC.md section 4, P1, RE-STATED): its mean follows the moved world and settles inside its own cap,
# and from there no pixel steps by more than the error it publishes.
# THE SCENE: photon-glass, the diffuse light alone (the photon diffuse view, 480x270), its mover slid 1.5 m in 60 frames,
# then still.
# THE LAWS (N the mean's cap in frames, read from PhotonGather.cpp's kCapFrames; SE its published relative error times the
# pixel's light: the capped mean's, sigma / sqrt(2N - 1)):
#   (1) THE PUBLISHED STATE SEES THE MOTION: the frames at the cap read 0 on the slide's last frame, and after it the row
#       waits until they read N: 2N frames in which nothing the rays read changed (the mover, then the cards it lit), so a
#       change of D codes is left at D (1 - 1/N)^(2N) = 0.12 D (N = 10). The count then rises by one a frame: a still
#       scene is told as one.
#   (2) THE SETTLE: that picture is the picture 100 frames on, within the two pictures' errors: |a - b| <= 3 sqrt(2) SE + 1
#       code. RED while a change is left in the mean.
#   (3) THE STEP (R13): on each of the 40 frames that follow a pixel's step is at most 3 SE + 1 code. (A step's own spread
#       is SE sqrt(2 / N): the published error bounds it with room for the pixels noisier than their probes' mean.)
#   Both in the family form: the 99th percentile over the picture's lit pixels (three sigma over n pixels leaves 0.27 % of a
#   correct estimator outside); + 1 code is the 8-bit readback's rounding.
# THE CONTROL: the slide moved the light (the picture before it against the one after, over the same bar).
# RED with the mean's blend held at 1 (law 3), and with the world's changes left out of the published state (law 1):
# spikes/photon-rewrite/red-once/gi.fast_update.log (the lead repo's).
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
  echo "routes gather reflection store"   # the route it measures, asserted on the next frame (R16)
  [ "$MODE" = smoothed ] || echo "row aaDesktop 0"
  printf 'photon diffuse\nuntil gi.gather.photonFramesAtCap >= %d 600\nshot before\n' "$N"
  printf 'slide mover -1.5,0,0 60\nstatus s.json\nuntil gi.gather.photonFramesAtCap >= %d 600\nstatus s.json\nshot s0\n' "$N"
  for k in $(seq 1 40); do printf 'frames 1\nshot s%d\n' "$k"; done
  printf 'status s.json\nframes 60\nshot held\nquit\n'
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
def p99(a, b, k):   # the 99th percentile of (|a - b| - 1 code) over k published errors, and of the difference itself
    m = 0.5 * (a + b)
    lit = m >= 1.0
    diff = np.abs(a - b)[lit]
    return np.percentile(np.maximum(diff - 1.0, 0.0) / (k * se_codes(m, se)[lit]), 99), np.percentile(diff, 99), diff.max(), diff.size
S = [json.loads(l)["gi"]["gather"] for l in open(os.path.join(d, "s.json"))]
at = [g["photonFramesAtCap"] for g in S]
se = S[1]["photonSe"]
print("  the cap %d frames, the published error %.4f of the light; at the cap: %d on the slide's last frame, %d where the "
      "row waited to, %d after 40 more" % (N, se, at[0], at[1], at[2]))
check(at[0] == 0 and at[1] == N and at[2] == N + 40, "(1) the published state sees the motion, and the still scene after it")
check(se > 0.0, "the mean publishes an error")
s0, held, before = picture("s0"), picture("held"), picture("before")
moved = p99(before, held, 3.0 * 2.0 ** 0.5)
check(moved[0] > 1.0, "the control: the slide moved the light (p99 %.1f codes, %.2f of the bar)" % (moved[1], moved[0]))
r = p99(s0, held, 3.0 * 2.0 ** 0.5)
print("LAW settle.p99 %.3f <= 1 (of 3 sqrt(2) SE beyond 1 code; p99 %.1f codes, the largest %.0f, n %d)" % r)
check(r[0] <= 1.0, "(2) settled inside the cap: the picture is the held one within their errors")
steps = []
for k in range(1, 41):
    steps.append(p99(picture("s%d" % (k - 1)), picture("s%d" % k), 3.0))
w = max(range(40), key=lambda i: steps[i][0])
print("LAW step.p99 %.3f <= 1 (of 3 SE beyond 1 code, the worst of 40 frames: frame %d; p99 %.1f codes, the largest %.0f, n %d)"
      % ((steps[w][0], w + 1) + steps[w][1:]))
check(steps[w][0] <= 1.0, "(3) no step past the published error on 40 frames")
name = "gi.fast_update" + (".smoothed" if mode == "smoothed" else "")
print("%s: %s" % (name, "FAILED (%d)" % len(fails) if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
