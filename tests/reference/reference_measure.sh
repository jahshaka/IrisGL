#!/bin/bash
# reference_measure.sh <jahlab> <work dir> <env> <term> <take> [region x0,y0,x1,y1] [measure] - ONE ROW OF THE REFEREE (tests/reference/CMakeLists.txt;
# the lead repo's SPECS/REFEREE_SPEC.md): the stored take's view (reference_views.sh), its world's
# height fog OFF (the referee traces no fog and refuses a fogged scene; the take is of the same fogless scene), the
# engine's own picture of the term shown FIRST (labreference.cpp showTerm), so the scene rests once, `rest` (bound 3000
# frames), then `reference compare` against <store>/<take>.jref. The row's name is the work dir's. THE VERDICT IS jahlab's EXIT: a refusal or a law outside
# its bar is red; with `measure` the laws are printed and only a refusal is.
# THE STORE is the box's, reached ONLY through the injected JAH_REFERENCE_STORE: unset, a missing take, a stale key,
# another environment or a noisy take is a red row that names it, never green by default and never a take inside a row
# (reference_takes.sh takes them again).
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; ENV=${3:?env}; TERM_=${4:?term}; TAKE=${5:?take}; MODE=${*:6}
ROW="reference.photon.${WD##*/}"
STORE=${JAH_REFERENCE_STORE:-}
. "$(dirname "$0")/reference_views.sh"
view_of "$TAKE"
[ -n "$STORE" ] || { echo "REFUSED: JAH_REFERENCE_STORE is not set (the box's reference store is injected)"; echo "$ROW: FAILED (1)"; exit 1; }
case "$TERM_" in whole) TERMVIEW=off ;; indirect_d) TERMVIEW=diffuse ;; indirect_s) TERMVIEW=reflections ;;
    *) echo "REFUSED: the engine has no picture of $TERM_ alone"; echo "$ROW: FAILED (1)"; exit 1 ;; esac
rm -rf "${WD:?}"; mkdir -p "$WD"
# THE ONE-BOUNCE TAKES AND photon-area's JUDGE THE NEW PHOTON (the arm photon.module, read when the scene's light is built again: gi off, on);
# a one-bounce take judges one bounce: the cards' own is off (the arm cards.bounceOff)
ARM=''
case "$TAKE" in *.bounce1*) ARM='arm cards.bounceOff 1\n' ;; esac
case "$TAKE" in *.bounce1*|photon-area) ARM="$ARM"'arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\n' ;; esac
# (`hdr` before the rest: the radiance readback rebuilds the view's chain, so turned on by the comparison it would start the
# gather's mean again two frames before the first take)
printf 'fog off\nhdr\n'"$ARM"'photon %s\nrest 3000\nreference compare %s/%s.jref %s %s %s\nquit\n' "$TERMVIEW" "$STORE" "$TAKE" "$TERM_" "$EYE" "$MODE" > "$WD/row.lab"
"$LAB" --headless --no-stdin "${VIEW[@]}" --data-root "$WD/data" --env "$ENV" --script "$WD/row.lab" > "$WD/row.log" 2>&1
rc=$?
grep -E '^(LAW |REFUSED |LAB (REST|REFERENCE|REFUSED|FAILED|SCRIPT))' "$WD/row.log"
rm -rf "${WD:?}/data"
[ $rc -eq 0 ] && { echo "$ROW: PASSED"; exit 0; }
echo "$ROW: FAILED (1)"
exit 1
