#!/bin/bash
# photon_twins.sh <jahlab> <work dir> <part> [measure | red] - THE NEW PHOTON's TWINS of the reflection's picture rows, whose waits stood on the
# old rest (the arm photon.module; the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P4, ROWS, KEPT). photon_twins.py says each law.
# The switch-over gives each the old row's name. Both eyes but where a part says one. NO PART ASKS FOR A PUBLISHED ERROR A PIXEL: each takes
# eight pictures of one light, past one another's memory (13 frames, the memory 12), and reads the error off them.
#   nee_pair        photon-firefly and photon-rough with the light sampling and without (reflect.nee): one mean
#   nee_firefly     photon-firefly so: the sampling's variance, and the published error against the pictures' own
#   steps           flat-mirror's panel made rough (0.3) and photon-firefly's plate, at rest: a frame's step against the pixel's own error
#   blend           photon-glass's mirror from 3 m up at three poses, the screen's answer on and off: no seam
#   walk_rays       photon-glass, eight walks of 60 frames, the screen's answer off: against the light converged at the walk's poses
#   walk_hybrid     the same as shipped
#   stop            photon-glass, eight walks that stop, and the frames after the stop: against the light converged there
#   walk_rough, walk_rough_nm   photon-rough and photon-rough-nm (normal-mapped), a strafe past the strips: the same laws on the rough lobe
#   mirror_held     flat-mirror, one eye: the real view and the mirrored camera's, eight pictures each (the setup of the next three)
#   mirror_image, mirror_edges, mirror_sparkles    flat_mirror.py's laws on those pictures (no jahlab)
#   mirror_moving   flat-mirror, one eye: ten walks past the panel
#   clean           mirror_held's pictures removed
# `measure`: the laws are printed and do not judge. `red`: the part's defect arm is set (its red once).
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; PART=${3:?part}; MODE=${4:-}; HERE=$(cd "$(dirname "$0")" && pwd); ROW=rtreflect.photon_twins.$PART
judge() { python3 -I "$HERE/photon_twins.py" "$WD" "$PART" $MODE; rc=$?; [ $rc -eq 0 ] && echo "$ROW: PASSED" || echo "$ROW: FAILED (1)"; }
case "$PART" in
    clean) rm -rf "${WD:?}"; echo "$ROW: PASSED"; exit 0 ;;
    mirror_image|mirror_edges|mirror_sparkles) judge; exit $rc ;;
esac
rm -rf "${WD:?}"; mkdir -p "$WD"
CAP='converged'
ON=$'row aaDesktop 0\nfog off\nhdr\narm photon.module 1\narm gather.historyFrames 10\nframes 2\ngi off\nframes 4\ngi on\nroutes gather reflection store photon\nconverged'
shots() { for k in 0 1 2 3 4 5 6 7; do printf 'frames 13\nshot %s%d\n' "$1" $k; done; }   # <name>
run() {   # <env> [jahlab arguments]: the script on the standard input
    local env=$1; shift
    { echo "$ON"; cat; echo quit; } > "$WD/$env.lab"
    "$LAB" --headless --no-stdin --size 480x270 --data-root "$WD/$env" --env "$env" --script "$WD/$env.lab" "$@" > "$WD/$env.log" 2>&1 && return
    echo "FAIL: jahlab ($env) did not finish"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/$env.log" | head -5; echo "$ROW: FAILED (1)"; exit 1
}
red() { [ "$MODE" != red ] || echo "arm $1"; }
walk() {   # <name> <from> <to> <target> <frames> <target's end> <stops...>: one walk, a picture at each stop
    python3 -I - "$@" <<'PY'
import sys
name, a, b, t, n = sys.argv[1:6]; n = int(n); a, b = ([float(x) for x in v.split(",")] for v in (a, b)); at = 0
t, u = ([float(x) for x in v.split(",")] for v in (t, sys.argv[6]))   # (the target walks too)
def at_(f): return ",".join("%.6f" % (x + (y - x) * f) for x, y in zip(a + t, b + u))
print("camera %s\nframes 40" % at_(0))
for s in map(int, sys.argv[7:]):
    print("move %s %d\nshot %s_%d\nstatus s_%s_%d.json" % (at_(s / n), s - at, name, s, name, s)); at = s
PY
}
case "$PART" in
nee_pair|nee_firefly)
    for env in photon-firefly photon-rough; do
        [ "$PART/$env" != nee_firefly/photon-rough ] || continue
        { red 'reflect.emitterTwice 1'; printf 'photon reflections\n%s\n' "$CAP"; shots on; echo 'status s_on.json'
          echo 'arm reflect.nee 0'; echo 'frames 26'; shots off; echo 'status s_off.json'; } | run $env --stereo
    done ;;
steps)
    for env in flat-mirror photon-firefly; do
        { red 'reflect.nee 0'; echo 'photon reflections'
          [ $env != flat-mirror ] || printf 'camera -0.2,0.5,0.6,0,1.3,-1\nmaterial mirror roughness 0.3\nframes 60\n'
          echo "$CAP"; shots e; for k in 0 1 2 3 4 5 6 7 8 9 10 11; do printf 'frames 1\nshot f%d\n' $k; done; echo 'status s_e.json'; } | run $env --stereo
    done ;;
blend)
    { red 'reflect.screenEverywhere 1'; echo 'photon reflections'
      for x in 1.2 1.5 1.8; do
          printf 'camera %s,3.0,1.0,0,0.8,-4\nframes 60\n%s\n' $x "$CAP"; shots b$x; printf 'arm reflect.screenOff 1\nframes 26\n'; shots r$x; echo 'arm reflect.screenOff 0'
      done; } | run photon-glass --stereo ;;
walk_rays|walk_hybrid|walk_rough|walk_rough_nm)
    S=-1.2,1.8,3.4; E=1.2,1.8,1.0; T=0,0.5,-3; U=$T; ENV=photon-glass
    case $PART in walk_rough*) S=-1,1.6,1.4; E=1,1.6,1.4; T=-1,0,-4; U=1,0,-4; ENV=photon-rough ;; esac; [ $PART != walk_rough_nm ] || ENV=photon-rough-nm
    { [ $PART != walk_rays ] || echo 'arm reflect.screenOff 1'
      case $PART in walk_rough*) red 'photon.refuseHits 0.5' ;; *) red 'reflect.surfaceHistory 1' ;; esac; echo 'photon reflections'
      for k in 0 1 2 3 4 5 6 7; do walk w$k $S $E $T 60 $U 14 28 59; done; red 'photon.refuseHits 0'
      for k in 14 15 28 29 59 60; do
          walk pose $S $E $T 60 $U $k | sed -n 's/^move \(.*\) [0-9]*$/camera \1/p'; echo 'frames 60'; shots c${k}_
      done; } | run $ENV --stereo ;;
stop)
    { red 'photon.refuseHits 0.5'; echo 'photon reflections'
      for k in 0 1 2 3 4 5 6 7; do
          walk w$k -1.2,1.8,3.4 1.2,1.8,1.0 0,0.5,-3 60 0,0.5,-3 60 | grep -v '^status'; was=0
          for f in 6 12 24 48; do printf 'frames %d\nshot s%d_%d\n' $((f - was)) $k $f; was=$f; done
      done; red 'photon.refuseHits 0'; echo 'frames 60'; shots c; } | run photon-glass --stereo ;;
mirror_held)
    { red 'rays.originNew 0'
      printf 'camera -0.6,1.3,1.6,0,1.0,-1\nframes 60\n%s\n' "$CAP"; shots real; printf 'camera -0.6,1.3,-3.6,0,1.0,-1\nframes 60\n'; shots mir; } | run flat-mirror ;;
mirror_moving)
    { for k in 0 1 2 3 4 5 6 7 8 9; do walk w$k -1.2,1.3,1.6 -0.3,1.3,1.6 0,1.0,-1 90 0,1.0,-1 30 60 90; done; } | run flat-mirror ;;
*) echo "FAIL: no part '$PART'"; exit 1 ;;
esac
if [ "$PART" = mirror_held ]; then rc=0; echo "$ROW: PASSED"; exit 0; fi
judge
[ $rc -ne 0 ] || rm -rf "${WD:?}"   # (a red keeps its pictures)
exit $rc
