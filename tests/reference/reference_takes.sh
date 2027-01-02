#!/bin/bash
# reference_takes.sh <jahlab> <store> [take] - THE STORED TAKES of the referee's rows (tests/reference/CMakeLists.txt), in
# ONE `card` job; a row never takes:
#   buildserver/job.sh submit <tree> card -- bash irisgl/tests/reference/reference_takes.sh build-linux/bin/jahlab <the box's reference store>
# Each is traced once at the rows' own view (reference_views.sh, its world's height fog off) and stored as
# <store>/<take>.jref with its KEY and its ENVIRONMENT (labreference.h THE FILE).
# HOW LONG: until THE JUDGE's PRECONDITION holds with room for the engine's own noise (labreference.cpp judge), never until
# a pixel converges: the reference's part of STRUCTURE's bar at most HALF its 1 % floor on every term that gates. Measured on
# earlier takes (the bar's noise falls as 1 / sqrt(batches)):
#   photon-room   32 batches of 3072: 0.05 %
#   flat-mirror   both eyes, on its rows' region: 0.025 % at 1024 batches (23 minutes), so 128 leave 0.07 %; the glint its row prints, a
#                 few pixels of the torus outside the region, is then known to about 2 %. Its indirect_d is a caustic (lamp ->
#                 mirror -> floor, found by BRDF draws alone): it never gates.
# The twelve frames drawn first: the sky's tables are built for the camera's own height once it has stood eight
# (OgreSky.cpp kRestFrames), and the key holds them.
# After a take each gating term is compared with the take itself: the judge refuses a noisy take HERE, by jahlab's exit
# (`uncarded`: the picture twelve frames in, whose hits wait for their cards, is not what is judged).
# Exit: 0 every take stored and quiet; 1 one was not; 64 usage.
set -u
LAB=${1:-}; STORE=${2:-}; ONLY=${3:-}
[ -n "$LAB" ] && [ -n "$STORE" ] || { echo "usage: reference_takes.sh <jahlab> <store> [a take's name: the list below]"; exit 64; }
[ -x "$LAB" ] || { echo "reference_takes: no jahlab at $LAB"; exit 64; }
mkdir -p "$STORE" || exit 1
WD=$(mktemp -d) || exit 1
trap 'rm -rf "${WD:?}"' EXIT
. "$(dirname "$0")/reference_views.sh"
rc=0
take() {   # <take> <env> <batches> <gating terms> [the rows' region]
    local name=$1 env=$2 region=${5:+region $5} t0 t1 term
    view_of "$name"
    [ -z "$ONLY" ] || [ "$ONLY" = "$name" ] || return 0
    printf 'fog off\nframes 12\nreference take %s/%s.jref batches %s paths 3072 %s\n' "$STORE" "$name" "$3" "$EYE" > "$WD/$name.lab"
    for term in $4; do printf 'reference compare %s/%s.jref %s %s %s self uncarded\n' "$STORE" "$name" "$term" "$region" "$EYE" >> "$WD/$name.lab"; done
    echo quit >> "$WD/$name.lab"
    t0=$(date +%s%N)
    "$LAB" --headless --no-stdin "${VIEW[@]}" --data-root "$WD/data" --env "$env" --script "$WD/$name.lab" > "$WD/$name.log" 2>&1
    local x=$?
    t1=$(date +%s%N)
    grep -E '^LAB (REFERENCE|REFUSED|FAILED|SCRIPT)|^LAW .*\.structure ' "$WD/$name.log" | sed "s/^/  /"
    [ $x -eq 0 ] || rc=1
    echo "TAKE $name: $([ $x -eq 0 ] && echo stored and quiet || echo "REFUSED (jahlab exit $x)"), $(( (t1 - t0) / 1000000 )) ms wall"
}
take photon-room photon-room 32 "whole indirect_s"
take photon-room.eyes photon-room 32 "indirect_d"
take photon-room.edges.eyes photon-room 32 "indirect_d"
take photon-room.corner.eyes photon-room 32 "indirect_d"
take photon-room.floor.eyes photon-room 32 "indirect_d"
take photon-room.floor.near photon-room 32 "indirect_d"
take photon-room.close photon-room 32 "indirect_d"
take photon-court photon-court 32 "indirect_d indirect_s"
take photon-seam photon-seam 32 "indirect_d"
take photon-rough photon-rough 32 "indirect_s"
take mirror-hold mirror-hold 32 ""
take photon-area photon-area 32 "indirect_d"
take photon-area.under photon-area 32 "indirect_d"
take photon-pane photon-pane 32 "indirect_d"
take flat-mirror.eyes flat-mirror 128 "indirect_s" 4,20,156,208
echo "reference_takes: $([ $rc -eq 0 ] && echo PASSED || echo 'FAILED (1)')"
exit $rc
