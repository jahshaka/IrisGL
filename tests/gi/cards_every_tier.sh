#!/bin/bash
# gi.cards_every_tier - THE NEW PHOTON HAS ITS CARDS AT EVERY TIER (the arm photon.module; the lead repo's
# spikes/photon-rewrite/LEAD-RULINGS-P2-PREFLIGHT.md 45). The World Mode table writes the surface cache Off at Low and Medium for
# the old Photon; the new one has one path, and a hit with no card brings it no light. photon-room at Low, then at Medium:
#   (1) the arm on: cards are resident and lit, and the gather's hits find them: at most 1 in 100 meets none.
#   CONTROL: the arm off at the same tier: no card (the table's row stands for the old Photon).
# RED ONCE (the lead repo's spikes/photon-rewrite/red-once/gi.cards_every_tier.txt): the row obeyed under the arm.
# usage: cards_every_tier.sh <jahlab> <work dir>
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
{
  for t in low medium; do
    printf 'arm photon.module 0\nframes 2\ngi off\ntier %s\nframes 4\ngi on\nframes 30\nstatus s.json\n' "$t"
    printf 'arm photon.module 1\nframes 2\ngi off\nframes 4\ngi on\nenvcam 0\nphoton diffuse\n'   # (back from the old one above)
    [ $t = low ] && reflects= || reflects=reflection   # (the traced reflection is on from Medium up: worldmodes.cpp, the row ssr)
    echo "routes gather $reflects field store photon"   # the tier's route, asserted on the next frame (R16)
    printf 'frames 300\nstatus s.json\nframes 30\nstatus s.json\n'
  done
  echo quit
} > "$WD/f.lab"
"$LAB" --headless --no-stdin --size 480x270 --data-root "$WD/data" --env photon-room --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; tail -5 "$WD/f.log"; exit 1; }
python3 -I - "$WD/data/s.json" <<'PY'
import json, sys
S = [json.loads(l)["gi"] for l in open(sys.argv[1])]
fails = 0
def check(ok, what):
    global fails
    print(("  ok: " if ok else "  FAIL: ") + what)
    fails += not ok
for i, tier in enumerate(("Low", "Medium")):
    old, new = S[3 * i]["cards"], S[3 * i + 2]
    c, g = new["cards"], new["gather"]
    print("  %s: %d cards on the old Photon, %d on the new, %d visits; of the gather's %d hits %d met no card"
          % (tier, old["cardsResident"], c["cardsResident"], c["bounceVisits"], g["photonHits"], g["photonHitsNoCard"]))
    check(old["cardsResident"] == 0, "control: %s has no card on the old Photon" % tier)
    check(c["cardsResident"] > 0 and c["bounceVisits"] > 0 and g["photonHits"] > 0, "%s has its cards, lit" % tier)
    print("LAW nocard.%s %d <= %d" % (tier.lower(), g["photonHitsNoCard"], g["photonHits"] // 100))
    check(g["photonHitsNoCard"] <= g["photonHits"] // 100, "(1) %s: the gather's hits find a card" % tier)
print("gi.cards_every_tier: %s" % ("FAILED (%d)" % fails if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
