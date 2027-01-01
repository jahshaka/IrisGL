#!/bin/bash
# decode_emitter.sh <jahlab> <work dir> - rtreflect.decode_emitter: A PURE EMITTER SEEN IN A MIRROR OF F0 = 1 IS THE EMITTER (the arm
# photon.module; decode_emitter.py says the law). jahlab's decode-emitter, no anti-aliasing and no fog, both eyes, once the reflection's mean is
# full: the stop's view, and the view of that camera reflected about the panel's plane.
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; HERE=$(cd "$(dirname "$0")" && pwd)
rm -rf "${WD:?}"; mkdir -p "$WD"
printf 'row aaDesktop 0\nfog off\narm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nroutes gather reflection store photon\nuntil gi.cards.bounceVisitsLeast >= 2 600\nuntil gi.gather.photonReflectFramesAtCap >= 12 600\nshot real\nstatus s.json\ncamera -0.3,1.2,-2.6,0.15,1.2,-1\nframes 20\nshot mir\nquit\n' > "$WD/row.lab"
"$LAB" --headless --no-stdin --stereo --size 480x270 --camera -0.3,1.2,0.6,0.15,1.2,-1 --data-root "$WD/data" --env decode-emitter --script "$WD/row.lab" > "$WD/row.log" 2>&1
rc=$?
[ $rc -eq 0 ] || { echo "FAIL: jahlab exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/row.log" | head -5; echo "rtreflect.decode_emitter: FAILED (1)"; exit 1; }
python3 -I "$HERE/decode_emitter.py" "$WD/data"
rc=$?
[ $rc -eq 0 ] && { rm -rf "${WD:?}"; echo "rtreflect.decode_emitter: PASSED"; } || echo "rtreflect.decode_emitter: FAILED (1)"   # (a red keeps its pictures)
exit $rc
