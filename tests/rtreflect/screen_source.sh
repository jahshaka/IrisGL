#!/bin/bash
# screen_source.sh <jahlab> <work dir> <env> [arm | measure] - rtreflect.screen_source_unbiased: THE SCREEN's ANSWER IS THE RAY's IN EXPECTATION (the arm
# photon.module; screen_source.py says the law). jahlab's <env>, both eyes, no fog and no anti-aliasing, the reflection alone: eight pictures as
# shipped and eight with the screen's answer off, 13 frames apart (past the reflection's memory of 12). `measure`: the laws are printed and do not
# judge (a picture that was not taken still fails).
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; ENV=${3:?environment}; ARM=${4:-}; MODE=; [ "$ARM" != measure ] || { ARM=; MODE=measure; }; HERE=$(cd "$(dirname "$0")" && pwd)
rm -rf "${WD:?}"; mkdir -p "$WD"
A=''; B=''; for k in 0 1 2 3 4 5 6 7; do A="$A"'frames 13\nshot a'$k'\n'; B="$B"'frames 13\nshot b'$k'\n'; done
printf 'row aaDesktop 0\nfog off\nhdr\narm photon.module 1\n'"${ARM:+arm $ARM 1\\n}"'frames 2\ngi off\nframes 4\ngi on\nphoton reflections\nroutes gather reflection store photon\nuntil gi.cards.bounceVisitsLeast >= 228 3000\nuntil gi.gather.photonReflectFramesAtCap >= 12 600\n'"$A"'arm reflect.screenOff 1\nframes 24\n'"$B"'quit\n' > "$WD/row.lab"
"$LAB" --headless --no-stdin --stereo --size 480x270 --data-root "$WD/data" --env "$ENV" --script "$WD/row.lab" > "$WD/row.log" 2>&1
rc=$?
[ $rc -eq 0 ] || { echo "FAIL: jahlab exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/row.log" | head -5; echo "rtreflect.screen_source_unbiased.$ENV: FAILED (1)"; exit 1; }
python3 -I "$HERE/screen_source.py" "$WD/data" "$ENV" $MODE
rc=$?
[ $rc -eq 0 ] && { rm -rf "${WD:?}"; echo "rtreflect.screen_source_unbiased.$ENV: PASSED"; } || echo "rtreflect.screen_source_unbiased.$ENV: FAILED (1)"   # (a red keeps its pictures)
exit $rc
