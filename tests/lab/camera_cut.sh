#!/bin/bash
# lab.camera_cut (PHOTON-2 round 2, N3) - A CAMERA CUT RESTARTS THE HISTORIES, on the new Photon (the arm photon.module). Lumen's rule
# as is (IsLargeCameraMovement): a frame on which a view axis turns more than 75 degrees or the eye moves more than 100 m is a cut
# (PhotonHost.h isCameraCut). One test serves the gather's mean and the traced reflection's memory (PhotonGather::record: both read the
# view's history word), so one count tells both: GatherStatus::cameraCuts. On photon-glass, three moves from the stop pose after 20
# frames there, each ONE camera step: 150 m sideways (a cut), 50 m sideways (none: a walk the reprojection follows), a 90 degree snap
# turn in place (a cut).
# THE LAW: over the step's three frames the count moves by exactly 1, 0 and 1.
# usage: camera_cut.sh <jahlab> <work dir>
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
{
  printf 'arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\n'
  echo "routes gather reflection store photon"   # the route it measures, asserted on the next frame (R16)
  for to in 150,1.8,3.4,150,0.5,-3 50,1.8,3.4,50,0.5,-3 0,1.8,3.4,4,1.8,3.4; do
    printf 'camera 0,1.8,3.4,0,0.5,-3\nframes 20\nstatus s.json\ncamera %s\nframes 3\nstatus s.json\n' "$to"
  done
  echo quit
} > "$WD/cut.lab"
"$LAB" --headless --no-stdin --size 960x540 --data-root "$WD/data" --env photon-glass --script "$WD/cut.lab" > "$WD/cut.log" 2>&1
rc=$?
[ $rc -eq 0 ] || { echo "FAIL: jahlab exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/cut.log" | head; tail -5 "$WD/cut.log"; exit 1; }
python3 -I - "$WD" <<'PY'
import json, os, sys
S = [json.loads(l)["gi"]["gather"] for l in open(os.path.join(sys.argv[1], "data", "s.json"))]
fails = [] if len(S) == 6 and all(s["photonRays"] > 0 for s in S) else ["the new gather's rays on each of the 6 readings"]
for k, (name, want) in enumerate((("150 m sideways", 1), ("50 m sideways", 0), ("a 90 degree turn", 1))):
    a, b = (S[2 * k + i]["cameraCuts"] for i in (0, 1))
    print("%s: the cuts %d -> %d (a step of %d, %d expected)" % (name, a, b, b - a, want))
    if b - a != want: fails.append("%s: the cuts stepped %d, %d expected" % (name, b - a, want))
for f in fails: print("FAIL:", f)
print("lab.camera_cut: %s" % ("FAIL" if fails else "PASS"))
sys.exit(1 if fails else 0)
PY
