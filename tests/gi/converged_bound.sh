#!/bin/bash
# gi.converged_bound - A VIEW SAYS `converged` WHEN ITS PICTURE HOLDS WHAT THE SCENE IS, AND SAYS IT IN TIME (ViewFrames::converged,
# engine/src/photon/Converged.h; the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P5). The arm photon.module, the diffuse view.
#   control: a lamp toggled every 8 frames: from the first toggle `converged` is false on every frame, for 160. Exact. THE CONTROL: it was
#            true on the frame before it.
#   bound:   one lamp's step on a converged scene: `converged` is true again within B frames, the view's published bound (the cards' direct round,
#            n* rounds of the slower store, the gather's cap, the reflection's, 3). And false on the next frame.
#   arrived: THE STALE TERM: m(t) the diffuse view's mean, t0 the frame `converged` first holds after the step, t1 = t0 + n* rounds:
#            |m(t0) - m(t1)| <= m(t1) / 255 + 3 SE of that difference (k = 3, one value; n* leaves at most 1 / 255 of the bounce, a part of m). m is the
#            mean of eight shots 12 frames apart (the gather's cap is 10: near enough to independent), its SE their spread / sqrt( 8 - 1 ).
#            THE CONTROL: the step moved m by over a tenth. Judged in photon-room and, `light`, in the same room of reflectance 0.5.
# RED, each once (the lead repo's spikes/photon-rewrite/red-once/): the input-change guard removed (control); a resident card withheld from the
# schedule (bound); n* forced to the cap, 32, in the light room (arrived: the last argument `red`, the arm converged.visits).
# usage: converged_bound.sh <jahlab> <work dir> control | bound | arrived | arrived_light [red]
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; PART=${3:?the part}; RED=${4:-}
ENV=photon-room; R=0.2153; [ "$PART" != arrived_light ] || { ENV=photon-room-light; R=0.4987; }
# n* (cards::settledVisits at the room's reflectance), and the visits `converged` asks here
NSTAR=$(python3 -I -c "import math; print(math.ceil(math.log(1 / 255) / math.log(1 - (1 - $R) / 32)))")
FIRST=$NSTAR; [ -z "$RED" ] || FIRST=32
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
shots() { for k in 1 2 3 4 5 6 7 8; do printf 'shot %s%d\nframes 12\n' "$1" "$k"; done; }
lab() {   # <name> <script>
    "$LAB" --headless --no-stdin --size 256x256 --data-root "$WD/data" --env "$ENV" --script "$2" > "$WD/$1.log" 2>&1
    local rc=$?
    grep -E '^LAB (CONVERGED|ROUTES)' "$WD/$1.log"
    [ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/$1.log" | head; exit 1; }
}
{
  printf 'hdr\nrow aaDesktop 0\narm photon.module 1\nframes 2\ngi off\ntier epic\nframes 4\ngi on\nenvcam 0\nroutes gather reflection store photon\nphoton diffuse\n'
  echo converged
  case "$PART" in
    control)
      echo 'status s.json'
      for t in $(seq 1 20); do
          printf 'lamp lamp intensity %d\n' $(( t % 2 ? 16 : 8 ))
          for k in 1 2 3 4 5 6 7 8; do printf 'frames 1\nstatus s.json\n'; done
      done ;;
    bound) printf 'status s.json\nlamp lamp intensity 16\nframes 1\nstatus s.json\nconverged 9000\nstatus s.json\n' ;;
    *)
      shots before
      [ -z "$RED" ] || echo 'arm converged.visits 32'
      printf 'lamp lamp intensity 16\nframes 1\nconverged 9000\nstatus s.json\n'; shots a
      # (n* rounds on: the room has one round a few frames, and the visits are counted, not guessed)
      printf 'until gi.cards.bounceSinceLeast >= %d 9000\n' $(( FIRST + NSTAR ))
      shots b; echo 'status s.json' ;;
  esac
  echo quit
} > "$WD/f.lab"
lab f "$WD/f.lab"
python3 -I - "$WD" "$PART" <<'PY'
import json, math, os, re, sys
d, part = sys.argv[1:]
rows = [json.loads(l) for l in open(os.path.join(d, "data", "s.json"))]
fails = 0
def check(ok, what):
    global fails
    print(("  ok: " if ok else "  FAIL: ") + what)
    fails += not ok
if part == "control":
    said = [r["lab"]["converged"]["converged"] for r in rows]
    check(said[0] is True, "control: converged before the first toggle")
    print("LAW converged.control %d <= 0 (frames that said converged, of %d)" % (sum(said[1:]), len(said) - 1))
    check(len(said) == 161 and not any(said[1:]), "a lamp toggled every 8 frames never converges")
elif part == "bound":
    c = [r["lab"]["converged"] for r in rows]
    took = rows[2]["lab"]["frame"] - rows[0]["lab"]["frame"]
    check(c[0]["converged"] and not c[1]["converged"], "control: the step ends it on the next frame")
    k = rows[0]["gi"]["cards"]
    print("LAW converged.bound %d <= %d (the direct round %d, a visits' round %d; n* %d, the reflectance %.4f)" % (took, c[0]["bound"],
          k["directRound"], k["bounceRound"], c[0]["visitsAsked"], c[0]["reflectance"]))
    check(c[2]["converged"] and took <= c[0]["bound"], "converged within B frames of the step")
else:
    import numpy as np
    def m(name):
        v = []
        for k in range(1, 9):
            with open(os.path.join(d, "data", "shots", "%s%d.pfm" % (name, k)), "rb") as f:
                f.readline(); f.readline(); f.readline()
                v.append(np.frombuffer(f.read(), "<f4").astype(float).mean())
        return np.mean(v), np.std(v) / math.sqrt(len(v) - 1)
    (b, _), (a, sa), (z, sz) = m("before"), m("a"), m("b")
    se = math.hypot(sa, sz)
    check(abs(z - b) > 0.1 * b, "control: the step moved the mean from %.5f to %.5f" % (b, z))
    print("LAW converged.%s %.6f <= %.6f (m(t0) %.6f, m(t1) %.6f, SE %.6f; the old light %.5f at %d visits)" % (part, abs(a - z), z / 255.0 + 3.0 * se, a, z, se,
          rows[0]["lab"]["converged"]["staleShare"], rows[0]["lab"]["converged"]["visitsLeast"]))
    check(abs(a - z) <= z / 255.0 + 3.0 * se, "what was still to arrive is under 1 / 255 of the picture")
sys.exit(1 if fails else 0)
PY
