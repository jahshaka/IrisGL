#!/bin/bash
# THE REFEREE JOB (WORKSPACE-CLEANUP 4B.5) - each named harness environment's picture judged against a converged reference
# of itself (jahlab `reference take`, then `reference compare`: irisgl/lab/labreference.h; the law: referee/referencelaw.h).
#   usage: referee-job.sh <env>[:<term>][,<env>[:<term>]...]      e.g. photon_room,flat_mirror (`_` or `-`)
#   as one card job: card -- irisgl/scripts/referee-job.sh photon_room
# <term> is the reference's (jahlab --help); default whole, the one term the view's own radiance is.
# IT PRINTS one line a law: `PASS|FAIL <law> <value> <unit> <op> <bar>`; a number the law sets no bar on (the noise: null,
# se_ref; pure, hits) is a `finding` line, never a FAIL. A picture the lab REFUSES to take or to compare is `REFUSED <env>.<term>:
# <the lab's reason>`: not judged, no law's failure. An environment that ends with neither is one FAIL.
# THE LAST LINE AND THE EXIT: `referee: PASSED` 0 | `referee: FAILED (<n>)` 1, n laws failed (whatever else was refused) |
# `referee: REFUSED (<n>)` 3, no law failed and n environments were not judged | 2 = the job did not start (usage, no jahlab).
# THE PICTURE: 256x256, the size the law's tiles were measured at (referencelaw.h TILES); compared once the scene is at rest.
# The binary: $JAHLAB, else build-linux/bin/jahlab beside irisgl. The takes and logs live in one mktemp folder, removed at the end.
set -u
irisgl=$(cd "$(dirname "$0")/.." && pwd)
lab=${JAHLAB:-$irisgl/../build-linux/bin/jahlab}
[ "$#" -eq 1 ] && [ -n "$1" ] || { sed -n '4,6p' "$0" >&2; exit 2; }
[ -x "$lab" ] || { echo "referee-job: no jahlab at $lab (build the tree, or set JAHLAB)" >&2; exit 2; }
work=$(mktemp -d) || exit 2
trap 'rm -rf "${work:?}"' EXIT
fails=0 refusals=0
IFS=, read -ra asked <<< "$1"
for a in "${asked[@]}"; do
    env=${a%%:*}; env=${env//_/-}
    term=whole; [ "$a" = "${a#*:}" ] || term=${a#*:}
    printf 'reference take %s\nrest\nreference compare %s %s\nquit\n' "$env" "$env" "$term" > "$work/$env.lab"
    echo "== $env $term"
    "$lab" --headless --no-stdin --size 256x256 --data-root "$work/data" --env "$env" --script "$work/$env.lab" > "$work/$env.log" 2>&1
    rc=$?
    awk '$1 == "LAW" && NF == 4 { print "finding " $2, $3, $4 }
         $1 == "LAW" && NF == 6 { ok = $5 == "<=" ? $3 + 0 <= $6 + 0 : $3 + 0 == $6 + 0
                                  if ($3 ~ /nan/) ok = 0
                                  print (ok ? "PASS " : "FAIL ") $2, $3, $4, $5, $6 }
         $1 == "REFUSED" || /^LAB (REFERENCE TAKE|REST)/ { print "  " $0 }' "$work/$env.log" > "$work/$env.out"
    cat "$work/$env.out"
    n=$(grep -c '^FAIL ' "$work/$env.out")
    judged=$(grep -c '^\(PASS\|FAIL\) .*\.bias ' "$work/$env.out")      # (a channel judged prints its BIAS)
    why=$(sed -n 's/^LAB REFUSED reference: //p' "$work/$env.log" | head -1)
    if [ "$n" -eq 0 ] && [ -n "$why" ]; then
        echo "REFUSED $env.$term: $why"; refusals=$((refusals + 1))
    elif [ "$n" -eq 0 ] && { [ "$judged" -ne 3 ] || [ "$rc" -ne 0 ]; }; then
        echo "FAIL $env.$term: jahlab exit $rc, $judged of 3 channels judged"; tail -5 "$work/$env.log"; n=1
    fi
    fails=$((fails + n))
done
if [ "$fails" -gt 0 ]; then echo "referee: FAILED ($fails)"; exit 1; fi
if [ "$refusals" -gt 0 ]; then echo "referee: REFUSED ($refusals)"; exit 3; fi
echo "referee: PASSED"
