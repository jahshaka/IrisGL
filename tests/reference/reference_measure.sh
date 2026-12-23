#!/bin/bash
# reference_measure.sh <jahlab> <work dir> <env> <term> [measure] - ONE ROW OF THE REFEREE (tests/reference/CMakeLists.txt;
# the lead repo's SPECS/REFEREE_SPEC.md): the environment at its stop, 256 x 256 (the stored take's view), its world's
# height fog OFF (the referee traces no fog and refuses a fogged scene; the take is of the same fogless scene), the
# engine's own picture of the term shown FIRST (labreference.cpp showTerm), so the scene rests once, `rest` (bound 3000
# frames), then `reference compare` against <store>/<env>.jref. THE VERDICT IS jahlab's EXIT: a refusal or a law outside
# its bar is red; with `measure` the laws are printed and only a refusal is.
# THE STORE is the box's, reached ONLY through the injected JAH_REFERENCE_STORE: unset, a missing take, a stale key,
# another environment or a noisy take is a red row that names it, never green by default and never a take inside a row.
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; ENV=${3:?env}; TERM_=${4:?term}; MODE=${5:-}
ROW="reference.photon.$ENV.$TERM_"
STORE=${JAH_REFERENCE_STORE:-}
[ -n "$STORE" ] || { echo "REFUSED: JAH_REFERENCE_STORE is not set (the box's reference store is injected)"; echo "$ROW: FAILED (1)"; exit 1; }
case "$TERM_" in whole) VIEW=off ;; indirect_d) VIEW=diffuse ;; indirect_s) VIEW=reflections ;;
    *) echo "REFUSED: the engine has no picture of $TERM_ alone"; echo "$ROW: FAILED (1)"; exit 1 ;; esac
rm -rf "${WD:?}"; mkdir -p "$WD"
printf 'fog off\nphoton %s\nrest 3000\nreference compare %s/%s.jref %s %s\nquit\n' "$VIEW" "$STORE" "$ENV" "$TERM_" "$MODE" > "$WD/row.lab"
"$LAB" --headless --no-stdin --size 256x256 --data-root "$WD/data" --env "$ENV" --script "$WD/row.lab" > "$WD/row.log" 2>&1
rc=$?
grep -E '^(LAW |REFUSED |LAB (REST|REFERENCE|REFUSED|FAILED|SCRIPT))' "$WD/row.log"
rm -rf "${WD:?}/data"
[ $rc -eq 0 ] && { echo "$ROW: PASSED"; exit 0; }
echo "take it again: buildserver/job.sh submit <tree> card -- bash irisgl/tests/reference/reference_takes.sh build-linux/bin/jahlab <the box's reference store> $ENV"
echo "$ROW: FAILED (1)"
exit 1
