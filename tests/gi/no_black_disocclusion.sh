#!/bin/bash
# gi.no_black_disocclusion - NO NEWLY SEEN PIXEL IS BLACK (the arm photon.module; the lead repo's
# spikes/photon-rewrite/LEAD-RULINGS-P2-PREFLIGHT.md, 36). A surface pixel with no history and no probe on its own surface is
# lit by the far cache; one that has no answer there either is stored with no light (JahPhotonIntegrate_cs.glsl's count `unlit`, a view's last finished frame of it: gi.gather.photonUnlit).
# THE LAW: on EVERY frame of a mover's slide and of a camera's turn that count is 0 - a maximum, never a percentile: one black
# pixel on one frame is a flicker.
# THE SCENE: photon-glass, once its light has settled; its mover slid 1.5 m in 60 frames, then the camera turned 90 degrees in 60
# frames (1.5 degrees each: no camera cut) about where it stands. The status is read on each frame and on the four after (a
# count lands three frames late).
# THE CONTROL: at rest the count is 0, and rays hit on every frame read.
# With `measure` the law is printed and only a control is red.
# usage: no_black_disocclusion.sh <jahlab> <work dir> [measure]
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; MODE=${3:-}
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
python3 -I - > "$WD/f.lab" <<'PY'
import math
print("arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nenvcam 0")
print("routes gather reflection store photon\nphoton diffuse")   # (the route it measures, asserted on the next frame)
print("until gi.cards.bounceFramesAtCap >= 1 1500\nuntil gi.gather.photonFramesAtCap >= 1 600\nstatus rest.json")
for _ in range(60): print("slide mover -0.025,0,0 1\nstatus slide.json")
for _ in range(4): print("frames 1\nstatus slide.json")
eye = (0.0, 1.6, 0.0)
def look(a): print("camera %g,%g,%g,%.6f,%g,%.6f" % (*eye, eye[0] + math.sin(a), eye[1] - 0.2, eye[2] - math.cos(a)))
look(0.0)
print("frames 60\nstatus rest.json")
for k in range(1, 61):
    look(math.radians(1.5 * k))
    print("frames 1\nstatus turn.json")
for _ in range(4): print("frames 1\nstatus turn.json")
print("quit")
PY
"$LAB" --headless --no-stdin --size 960x540 --data-root "$WD/data" --env photon-glass --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
grep -E '^LAB UNTIL' "$WD/f.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; exit 1; }
python3 -I - "$WD/data" "$MODE" <<'PY'
import json, os, sys
d, measure = sys.argv[1], sys.argv[2] == "measure"
def read(name): return [json.loads(l)["gi"]["gather"] for l in open(os.path.join(d, name + ".json"))]
rest, runs = read("rest"), { "the slide": read("slide"), "the turn": read("turn") }
fails = 0
def check(ok, what, gates=True):
    global fails
    print("  %s: %s" % ("ok" if ok else "FAIL" if gates else "OVER (measure)", what))
    fails += gates and not ok
check(all(g["photonUnlit"] == 0 for g in rest), "control: at rest no pixel is black (%s)" % [g["photonUnlit"] for g in rest])
check(all(len(r) == 64 and all(g["photonHits"] for g in r) for r in runs.values()), "control: rays hit on each of the 64 frames of both")
for name, r in runs.items():
    n, far = [g["photonUnlit"] for g in r], [100.0 * g["photonFarPixels"] / (960 * 540) for g in r]
    print("  %s: %.3f %% of the pixels lit by the far cache at their own point at most, %.3f %% a frame" % (name, max(far), sum(far) / len(far)))
    check(max(n) == 0, "over %s at most %d pixels of a frame are black, on %d of its frames any (0 allowed)" % (name, max(n), sum(1 for x in n if x)), not measure)
print("gi.no_black_disocclusion: %s" % ("FAILED (%d)" % fails if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
rc=$?
rm -rf "${WD:?}/data"
exit $rc
