#!/bin/bash
# reference_measure.sh <jahlab> <card_follow> <work dir> <env> <term> <take> [region x0,y0,x1,y1] [refuse] [measure] [uncarded] - ONE ROW OF THE REFEREE (tests/reference/CMakeLists.txt;
# the lead repo's SPECS/REFEREE_SPEC.md): the stored take's view (reference_views.sh), its world's
# height fog OFF (the referee traces no fog and refuses a fogged scene; the take is of the same fogless scene), the
# engine's own picture of the term shown FIRST (labreference.cpp showTerm), so the scene rests once, `rest` (bound 3000
# frames; the new Photon's takes: below), then `reference compare` against <store>/<take>.jref. The row's name is the work dir's. THE VERDICT IS jahlab's EXIT: a refusal or a law outside
# its bar is red; with `measure` the laws are printed and only a refusal is.
# THE STORE is the box's, reached ONLY through the injected JAH_REFERENCE_STORE: unset, a missing take, a stale key,
# another environment or a noisy take is a red row that names it, never green by default and never a take inside a row
# (reference_takes.sh takes them again).
set -u
LAB=${1:?jahlab}; FOLLOW=${2:?card_follow}; WD=${3:?work dir}; ENV=${4:?env}; TERM_=${5:?term}; TAKE=${6:?take}; MODE=${*:7}
ROW="reference.photon.${WD##*/}"
# (`refuse`: no card answers a hit, the arm cards.refuse; the far cache's probes are then waited for as the cards are)
REFUSE=''; case " $MODE " in *" refuse "*) REFUSE=1; MODE=${MODE/refuse/} ;; esac
STORE=${JAH_REFERENCE_STORE:-}
. "$(dirname "$0")/reference_views.sh"
view_of "$TAKE"
[ -n "$STORE" ] || { echo "REFUSED: JAH_REFERENCE_STORE is not set (the box's reference store is injected)"; echo "$ROW: FAILED (1)"; exit 1; }
case "$TERM_" in whole) TERMVIEW=off ;; indirect_d) TERMVIEW=diffuse ;; indirect_s) TERMVIEW=reflections ;;
    *) echo "REFUSED: the engine has no picture of $TERM_ alone"; echo "$ROW: FAILED (1)"; exit 1 ;; esac
rm -rf "${WD:?}"; mkdir -p "$WD"
# THE NEW PHOTON's TAKES (the arm photon.module, read when the scene's light is built again: gi off, on): photon-room in both eyes,
# photon-court, photon-pane, photon-area.
# THE WAIT: it waits on the cards' visits since the last change - under 1 / 255 of the bounce is then stale (CardSchedule.h's
# recursion by card_follow; 0.23: over photon-room's area-weighted reflectance 0.2153 and photon-area's 0.222; photon-court, a
# `measure`, is open to the sky) - and on the gather's mean at its cap, never on `rest` (the old voxels').
ARM=''; WAIT='rest 3000\n'
case "$TAKE" in photon-room.*|photon-court|photon-pane|photon-area|photon-area.*)
    N=$(sed -n 's/^constexpr unsigned kCapFrames = \([0-9]*\)u;$/\1/p' "$(dirname "$0")/../../engine/src/photon/gather/PhotonGather.cpp")
    VISITS=$("$FOLLOW" settled 0.23) && [ -n "$N" ] || { echo "REFUSED: no wait for the cards and the gather"; echo "$ROW: FAILED (1)"; exit 1; }
    ARM='arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nroutes gather reflection store photon\n'
    # ITS BOUND, derived: the env's cards x the visits the row needs / the visits a frame, x 1.25 for the captures before the first and the
    # frames a debt takes. Cards and visits a frame, both counted from the status (gi.cards.cardsResident, .bounceVisits): photon-area
    # 139 and 9 (a 128 x 128 card is charged 131,072 calls beside one area light, the frame's budget is 1,240,831); photon-room 116
    # and 19. Where neither is counted (photon-court) the bound is 3000.
    BOUND=3000
    case "$TAKE" in photon-area*) CARDS=139; AFRAME=9 ;; photon-room.*) CARDS=116; AFRAME=19 ;; *) CARDS=0; AFRAME=1 ;; esac
    [ $CARDS -eq 0 ] || BOUND=$(( CARDS * VISITS * 5 / (AFRAME * 4) + 1 ))
    WAIT="until gi.cards.bounceVisitsLeast >= $VISITS $BOUND\nuntil gi.gather.photonFramesAtCap >= $N 600\n"
    # (a blended pane's light is the far cache's own: its probes are waited for as the cards are)
    [ "$TAKE" != photon-pane ] || WAIT="until gi.gather.farVisitsLeast >= $VISITS 9000\n$WAIT" ;;
esac
[ -z "$REFUSE" ] || { ARM="arm cards.refuse 1\n$ARM"; WAIT="until gi.gather.farVisitsLeast >= $VISITS 9000\n$WAIT"; }
# (`hdr` before the rest: the radiance readback rebuilds the view's chain, so turned on by the comparison it would start the
# gather's mean again two frames before the first take)
printf 'fog off\nhdr\n'"$ARM"'photon %s\n'"$WAIT"'reference compare %s/%s.jref %s %s %s\nquit\n' "$TERMVIEW" "$STORE" "$TAKE" "$TERM_" "$EYE" "$MODE" > "$WD/row.lab"
"$LAB" --headless --no-stdin "${VIEW[@]}" --data-root "$WD/data" --env "$ENV" --script "$WD/row.lab" > "$WD/row.log" 2>&1
rc=$?
grep -E '^(LAW |REFUSED |LAB (REST|UNTIL|REFERENCE|REFUSED|FAILED|SCRIPT))' "$WD/row.log"
rm -rf "${WD:?}/data"
[ $rc -eq 0 ] && { echo "$ROW: PASSED"; exit 0; }
echo "$ROW: FAILED (1)"
exit 1
