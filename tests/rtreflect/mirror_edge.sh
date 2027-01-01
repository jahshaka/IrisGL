#!/bin/bash
# mirror_edge.sh <jahlab> <work dir> <pair|true> - A MIRROR's IMAGE IS PLACED EXACTLY, IN BOTH EYES (the arm
# photon.module; mirror_edge.py says each law). On jahlab's flat-mirror, no anti-aliasing (`row aaDesktop 0`: a pixel is its centre's ray):
#   pair   rtreflect.mirror_edge_subpixel: the stop's view, and the view of that camera reflected about the panel's plane, which sees
#          through the culled panel what the panel shows (the left eye's mirror is the right eye's picture, flipped in x)
#   true   rtreflect.mirror_edge_true: the stop's view alone, against the checker's own geometry
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; PART=${3:?pair or true}
HERE=$(cd "$(dirname "$0")" && pwd)
case "$PART" in pair) ROW=rtreflect.mirror_edge_subpixel; MORE='camera -0.6,1.3,-3.6,0,1.0,-1\nframes 60\nshot mir\n' ;;
    true) ROW=rtreflect.mirror_edge_true; MORE='' ;; *) echo "FAIL: no part $PART"; exit 1 ;; esac
rm -rf "${WD:?}"; mkdir -p "$WD"
# (the cards at rest as reference_measure.sh waits for them: their bounce is still moving, a texel of it by a third, before)
printf 'row aaDesktop 0\narm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nroutes gather reflection store photon\nuntil gi.cards.bounceVisitsLeast >= 228 3000\nframes 60\nshot real\n'"$MORE"'quit\n' > "$WD/row.lab"
"$LAB" --headless --no-stdin --stereo --size 480x270 --camera -0.6,1.3,1.6,0,1.0,-1 --data-root "$WD/data" --env flat-mirror --script "$WD/row.lab" > "$WD/row.log" 2>&1
rc=$?
[ $rc -eq 0 ] || { echo "FAIL: jahlab exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/row.log" | head -5; echo "$ROW: FAILED (1)"; exit 1; }
python3 -I "$HERE/mirror_edge.py" "$PART" "$WD/data/shots"
rc=$?
[ $rc -eq 0 ] && { rm -rf "${WD:?}"; echo "$ROW: PASSED"; } || echo "$ROW: FAILED (1)"   # (a red keeps its pictures)
exit $rc
