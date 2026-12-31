#!/bin/bash
# gi.pass_building_writes_nothing - A PASS WHOSE PIPELINE IS STILL BUILDING WRITES NOTHING AND KEEPS ITS LAST VALUE (the lead
# repo's SPECS/PHOTON_REWRITE_SPEC.md section 2), for the new gather's three Ogre jobs (the arm photon.module): a frame one of
# them still builds on makes no light, counts nothing and moves no history.
# THE SCENE: photon-room (closed about the view: every pixel is a surface), the diffuse light alone, 480x270, in the lab's
# WINDOW, drawing idle frames: asynchronous (a headless lab builds in the frame and cannot see the law).
# THE HOLD: the old gather runs; then every background build is held 1000 ms before it starts (the door shaders.serviceSlow)
# and the arm comes on: the three jobs are asked for the first time and build late.
# THE LAWS, exact (N the mean's cap in frames, read from PhotonGather.cpp):
#   (1) A HELD FRAME WRITES AND COUNTS NOTHING: on each of the first 6N frames no ray is counted (the trace's count), no
#       error is published (the filter's) and no frame stands at the mean's cap. (6N is long enough to tell: counted, frames
#       would stand at the cap N + 1 frames after the cards' last work on the re-made light, about 24 frames in.)
#   (2) THE MEAN's AGE BEGINS WITH THE FIRST FRAME MADE: on the first frame whose rays are read (3 frames after they were
#       cast, under N) its light's error is there too and no frame stands at the cap.
#   (3) SO DOES THE HISTORY: once settled, each pixel has found no history exactly once: the restarts are the picture's
#       pixels.
#   (4) THE PICTURE KEEPS ITS LAST LIGHT, the old gather's: on the last held frame no pixel is darker than half the settled
#       picture's (the two gathers' light of one room; a texture no pass wrote holds none).
# THE CONTROL: the light came and settled at the cap.
# RED with the ask removed (every frame goes on to its dispatches): the lead repo's spikes/photon-rewrite/red-once/.
# usage: pass_building.sh <jahlab> <work dir>
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}
SRC=$(dirname "$0")/../../engine/src/photon/gather/PhotonGather.cpp
N=$(sed -n 's/^constexpr unsigned kCapFrames = \([0-9]*\)u;$/\1/p' "$SRC")
[ -n "$N" ] || { echo "FAIL: no kCapFrames in $SRC"; exit 1; }
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
{
  printf 'photon diffuse\nuntil gi.gather.probes >= 1 20000\nframes 30\n'
  printf 'arm shaders.serviceSlow 1000\narm photon.module 1\ngi off\nframes 2\ngi on\n'
  for _ in $(seq 1 $((6 * N))); do printf 'frames 1\nstatus s.json\n'; done
  printf 'shot held\nstatus s.json\n'
  printf 'until gi.gather.photonHits >= 1 20000\nstatus s.json\n'
  echo "routes gather reflection store"   # the route it measures, asserted on the next frame (R16)
  printf 'until gi.gather.photonFramesAtCap >= %d 600\nstatus s.json\nshot settled\nquit\n' "$N"
} > "$WD/p.lab"
"$LAB" --no-stdin --size 480x270 --data-root "$WD/data" --env photon-room --script "$WD/p.lab" > "$WD/p.log" 2>&1
rc=$?
grep -E '^LAB (ASYNCHRONOUS|UNTIL|END)' "$WD/p.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/p.log" | head; tail -5 "$WD/p.log"; exit 1; }
grep -q '^LAB ASYNCHRONOUS:' "$WD/p.log" || { echo "FAIL: the window is not asynchronous"; exit 1; }
python3 -I - "$WD/data" "$N" $((480 * 270)) <<'PY'
import json, os, sys
import numpy as np
from PIL import Image
N, pixels = int(sys.argv[2]), int(sys.argv[3])
fails = []
def check(ok, what):
    print(("  ok: " if ok else "  FAIL: ") + what)
    if not ok: fails.append(what)
S = [json.loads(l) for l in open(os.path.join(sys.argv[1], "s.json"))]
frame = [s["lab"]["frame"] for s in S]
G = [s["gi"]["gather"] for s in S]
hold, first, last = G[:-2], G[-2], G[-1]
said = lambda g: "%d rays hit, error %.4f, %d frames at the cap" % (g["photonHits"], g["photonSe"], g["photonFramesAtCap"])
moved = [k for k, g in enumerate(hold) if g["photonHits"] or g["photonSe"] >= 0.0 or g["photonFramesAtCap"]]
check(not moved, "(1) %d held frames wrote and counted nothing (%s)"
      % (len(hold), "moved on %d of them, at last: %s" % (len(moved), said(hold[moved[-1]])) if moved else said(hold[-1])))
check(first["photonSe"] >= 0.0 and first["photonFramesAtCap"] == 0, "(2) the first rays read, on frame %d of the hold: %s"
      % (frame[-2] - frame[0] + 1, said(first)))
check(last["ownSurfaceRestarts"] == pixels, "(3) every pixel began its history once: %d restarts, %d pixels"
      % (last["ownSurfaceRestarts"], pixels))
def light(name):   # sRGB's decode of the 8-bit picture
    v = np.asarray(Image.open(os.path.join(sys.argv[1], "shots", name + ".png")).convert("RGB")).astype(float) / 255.0
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4).mean(2)
ratio = light("held") / np.maximum(light("settled"), 1e-6)
check(ratio.min() >= 0.5, "(4) the held picture's light over the settled one's: %.3f at the least, %.3f the median"
      % (ratio.min(), np.median(ratio)))
check(last["photonFramesAtCap"] >= N and last["photonSe"] > 0.0, "control: the light came and settled: %s" % said(last))
print("gi.pass_building_writes_nothing: %s" % ("FAILED (%d)" % len(fails) if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
