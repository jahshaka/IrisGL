#!/bin/bash
# gi.pass_building_writes_nothing - A PASS WHOSE PIPELINE IS STILL BUILDING WRITES NOTHING AND KEEPS ITS LAST VALUE (the lead
# repo's SPECS/PHOTON_REWRITE_SPEC.md section 2), for every job of the new Photon (the arm photon.module): the gather's trace and
# its three Ogre jobs, the cards' rays and their fold. A frame one of them still builds on makes no light, counts nothing, moves
# no history, and is PUBLISHED INCOMPLETE, so a wait on the general state never ends before the light it waits for.
# THE SCENE: photon-room (closed about the view: every pixel is a surface), the diffuse light alone, 480x270, in the lab's
# WINDOW, drawing idle frames: asynchronous (a headless lab builds in the frame and cannot see the law).
# THE HOLD: the two ray jobs' builds count as in flight from the open, where every ray build is launched (rays.buildHold, by
# its ids 64 and 128); the old gather runs; the arm comes on, and the surfaces' own shaders, which it changes (a surface's lamp ray starts
# on its true line), are built: a capture waits for them, and they are not what is held. Then every background build is held 1000 ms
# before it starts (the door shaders.serviceSlow). FOUR STAGES: A both
# ray jobs held, 3N frames; B the trace let go, so the gather's Ogre jobs are asked for the first time and build late, 6N
# frames; C the gather's light there and the cards' rays still held, N frames; D the cards' rays let go, so their fold is
# asked for and builds late, N frames.
# THE LAWS, exact (N the mean's cap in frames, read from PhotonGather.cpp):
#   (1) A HELD FRAME WRITES AND COUNTS NOTHING: on each frame of A and B no ray is counted (the trace's count), no
#       error is published (the filter's) and no frame stands at the mean's cap. (6N is long enough to tell: counted, frames
#       would stand at the cap N + 1 frames after the cards' last work on the re-made light, about 24 frames in.) On each
#       frame of A to D no card has made a visit.
#   (2) THE MEAN's AGE BEGINS WITH THE FIRST FRAME MADE: on the first frame whose rays are read (3 frames after they were
#       cast, under N) its light's error is there too and no frame stands at the cap.
#   (6) THE PUBLISHED ERROR IS THE MEAN's AT ITS OWN AGE: C's light stands still, so a frame's own error is one number, and
#       the n-th frame's published error over sqrt( V(n) ) is that number, V(1) = 1 and V(n+1) = (1 - b)^2 V(n) + b^2 at
#       the blend b = 1 / min(n+1, N). Within 5 %: what an age wrong by one frame moves it at n = N (sqrt(11/10)); the
#       draw's own spread over 2040 probes of 64 rays is far under it.
#   (3) SO DOES THE HISTORY: once settled, each pixel has found no history exactly once: the restarts are the picture's
#       pixels.
#   (4) THE PICTURE KEEPS ITS LAST LIGHT WHERE A CHANGE MAKES THE VIEW's CHAIN AND ITS PROBES AGAIN (a live tier or anti-aliasing change): on
#       the settled picture the chain is rebuilt and the probes take another density; on the next frame the mean holds N frames (1 = a new
#       view's, its images black until they are written), and no pixel is darker than half the settled picture's.
#   (5) A HELD FRAME IS PUBLISHED INCOMPLETE, by the reason it is held for: a ray job's build (bit 2) on every frame of A and C,
#       a compute job's (bit 6) on every frame of B and D. A frame's reason is published by the next, and a stage's
#       first frame is the one that asks: each stage is judged from its third frame; A from the first frame that says so,
#       which is inside its first N (the light is being made again before it).
# THE CONTROL: the light came and settled at the cap, the cards made their visits, and the frame is complete.
# (The settled picture: the frame complete first (a capture of an asynchronous scene waits out a material still building), then the
# mean at its cap again (the cards' first light starts it over).)
# RED with (4)'s chain taking the view with it, with the ask removed (every frame goes on to its dispatches), (5) with the frames put off not told, (6) with the cap
# published as every frame's age: the lead repo's spikes/photon-rewrite/red-once/.
# usage: pass_building.sh <jahlab> <work dir>
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}
SRC=$(dirname "$0")/../../engine/src/photon/gather/PhotonGather.cpp
N=$(sed -n 's/^constexpr unsigned kCapFrames = \([0-9]*\)u;$/\1/p' "$SRC")
[ -n "$N" ] || { echo "FAIL: no kCapFrames in $SRC"; exit 1; }
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
stage() { for _ in $(seq 1 "$1"); do printf 'frames 1\nstatus s.json\n'; done; }
{
  printf 'photon diffuse\nuntil gi.gather.probes >= 1 20000\nframes 30\n'
  printf 'arm photon.module 1\ngi off\nframes 2\ngi on\nframes 3\nuntil lab.incomplete == 4 6000\narm shaders.serviceSlow 1000\n'
  stage $((3 * N))
  printf 'arm rays.buildHoldIds 384\n'
  stage $((6 * N))
  printf 'status s.json\n'
  printf 'until gi.gather.photonHits >= 1 20000\nstatus s.json\n'
  echo "routes gather reflection store photon"   # the route it measures, asserted on the next frame (R16)
  stage "$N"
  printf 'arm rays.buildHold 0\n'
  stage "$N"
  printf 'until gi.cards.bounceVisits >= 1 20000\narm shaders.serviceSlow 0\n'
  printf 'until lab.incomplete == 0 6000\nuntil gi.gather.photonFramesAtCap >= %d 600\nstatus s.json\nshot settled\n' "$N"
  printf 'row aaDesktop 0\narm gather.stride 24\nframes 1\nstatus s.json\nshot again\nquit\n'
} > "$WD/p.lab"
"$LAB" --no-stdin --size 480x270 --arm rays.buildHold=100000 --arm rays.buildHoldIds=448 --data-root "$WD/data" --env photon-room --script "$WD/p.lab" > "$WD/p.log" 2>&1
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
A, B = slice(0, 3 * N), slice(3 * N, 9 * N)   # (one status more after B)
at = 9 * N + 1                                # the first light's status
C, D = slice(at + 1, at + 1 + N), slice(at + 1 + N, at + 1 + 2 * N)
again = S.pop()["gi"]["gather"]   # (the frame after the chain and the probes were made again)
G.pop()
hold, first, last = G[:at], G[at], G[-1]
said = lambda g: "%d rays hit, error %.4f, %d frames at the cap" % (g["photonHits"], g["photonSe"], g["photonFramesAtCap"])
moved = [k for k, g in enumerate(hold) if g["photonHits"] or g["photonSe"] >= 0.0 or g["photonFramesAtCap"]]
check(not moved, "(1) %d held frames wrote and counted nothing (%s)"
      % (len(hold), "moved on %d of them, at last: %s" % (len(moved), said(hold[moved[-1]])) if moved else said(hold[-1])))
visits = [s["gi"]["cards"]["bounceVisits"] for s in S]
check(not any(visits[:D.stop]), "(1) no card made a visit on the %d frames read before the cards' jobs were built (at last %d)"
      % (D.stop, visits[D.stop - 1]))
far = [g["farVisits"] for g in G]
check(not any(far[:D.stop]), "(1) no probe of the far cache was visited before its jobs were built (at last %d)" % far[D.stop - 1])
check(first["photonSe"] >= 0.0 and first["photonFramesAtCap"] == 0, "(2) the first rays read, on frame %d of the hold: %s"
      % (frame[at] - frame[0] + 1, said(first)))
check(last["ownSurfaceRestarts"] == pixels, "(3) every pixel began its history once: %d restarts, %d pixels"
      % (last["ownSurfaceRestarts"], pixels))
terms = [s["lab"]["incomplete"] for s in S]
opens = next((k for k in range(A.stop) if terms[k] & 4), A.stop)
check(opens < N, "(5) A: the ray jobs' hold is published from its frame %d on" % (opens + 1))
for name, of, bit in (("A", range(opens, A.stop), 4), ("B", range(B.start + 2, B.stop), 64),
                      ("C", range(C.start + 2, C.stop), 4), ("D", range(D.start + 2, D.stop), 64)):
    silent = [k for k in of if not terms[k] & bit]
    check(len(of) > 0 and not silent, "(5) %s: %d of %d held frames were published complete of their build (terms %s)"
          % (name, len(silent), len(of), sorted({terms[k] for k in of})))
V, own, n = 1.0, [first["photonSe"]], 1
for g in G[C]:
    n += 1
    b = 1.0 / min(n, N)
    V = (1.0 - b) ** 2 * V + b * b
    own.append(g["photonSe"] / V ** 0.5)
mid = float(np.median(own))
check(mid > 0.0 and max(abs(o / mid - 1.0) for o in own) <= 0.05, "(6) a frame's own error, read from the mean's at ages 1 to %d: %s"
      % (n, " ".join("%.4f" % o for o in own)))
def light(name):   # sRGB's decode of the 8-bit picture
    v = np.asarray(Image.open(os.path.join(sys.argv[1], "shots", name + ".png")).convert("RGB")).astype(float) / 255.0
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4).mean(2)
ratio = light("again") / np.maximum(light("settled"), 1e-6)
check(again["photonMeanFrames"] == N and ratio.min() >= 0.5, "(4) the chain and the probes made again: %d frames in the mean, the light over the settled one's %.3f at the least, %.3f the median"
      % (again["photonMeanFrames"], ratio.min(), np.median(ratio)))
check(visits[-1] > 0 and far[-1] > 0 and terms[-1] == 0, "control: the cards made %d visits, the far cache %d, the last frame's terms %d"
      % (visits[-1], far[-1], terms[-1]))
check(last["photonFramesAtCap"] >= N and last["photonSe"] > 0.0, "control: the light came and settled: %s" % said(last))
print("gi.pass_building_writes_nothing: %s" % ("FAILED (%d)" % len(fails) if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
