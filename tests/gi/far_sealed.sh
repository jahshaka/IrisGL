#!/bin/bash
# far_sealed.sh <jahlab> <work dir> leak|dark|first|whole|sky_first|sky_hold [red | measure] - A SEALED ROOM NEVER SHOWS THE SKY, the new Photon's (the arm photon.module; the lead repo's
# SPECS/PHOTON_REWRITE_SPEC.md section 4, P3, THE LAWS OWED). photon-sealed (photon-glass's fixture in the closed shell), its diffuse
# light alone (`photon diffuse`), in 8-bit codes, every pixel.
# THE LAW IS EXACT: every ray from an inside point ends on the shell, so no inside probe of the far cache holds sky; every outside
# probe met the shell's outer face on the way to an inside point, so its stored plane refuses that point. No term of an inside
# read depends on the sky: 0 codes, no band.
#   leak (gi.far_no_leak): under cards.refuse (every hit reads the far cache) two sessions, the sky's light and four times it (`sky brightness`, which
#        leaves the sun: a hit draws its lamp by every lamp's unshadowed light, so another sun is another draw), equal at frames 60 and 200. THE CONTROL: the picture is lit.
#   dark (gi.sealed_prebuild_dark.diffuse): the lamp off, the bright sky, a cold session: every pixel is 0 on every frame from the
#        first, the build's included, under cards.refuse as with the cards.
#   first (gi.sealed_two_skies, rtreflect.sky_invariant.first's law on the new Photon's diffuse light): the lamp on, its cards standing, two
#        skies: equal on each of the build's first eight frames. THE CONTROL: photon-glass, whose opening lets the sky in, differs at the eighth.
#   whole (gi.sealed_prebuild_dark.whole): dark's two sessions on the WHOLE picture, every term of it: the gather, the rough lobe, the traced
#        reflection and its last picture, the lamps' own light.
#   sky_first (rtreflect.sky_invariant.first_photon): first's law on the WHOLE picture, the traced reflection in it: the twin of
#        rtreflect.sky_invariant.first, which judges the old Photon within its voxel store's band.
#   sky_hold (rtreflect.sky_invariant.hold_photon): the same at the reflection's cap (every pixel's memory full), its one shot: .hold's twin.
#        BOTH WITH `fog off`: a reflection ray's air is lit as if the whole sky reached it, a sealed room's too (jah_fog_along.glsl, jahFogAlong: the
#        lead's ruling (iii)), so with fog the two skies part by a code. `measure` (rows .first_photon_fog, .hold_photon_fog): the same with
#        the fog on, PRINTED and not judged, so that term stays watched (the lead's ruling 41); its controls still judge.
#        `red`, both: cards.refuse with far.distanceOff (every hit reads the far cache and asks no plane), the sky leaks in: THE RED ONCE.
# leak, dark AND whole, THE CONTROL: with the arm far.distanceOff (a read asks no plane) the same two pictures differ / the dark room is lit.
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}; PART=${3:?leak, dark, first, whole, sky_first or sky_hold}; RED=; MEASURE=; case "${4:-}" in red) RED=1 ;; measure) MEASURE=measure ;; '') ;; *) echo "FAIL: red or measure, not '$4'"; exit 2 ;; esac
case "$PART" in leak|dark|first|whole|sky_first|sky_hold) ;; *) echo "FAIL: the part is leak, dark, first, whole, sky_first or sky_hold, not '$PART'"; exit 2 ;; esac
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
SKY2=$'sky brightness 4\nsky rayleigh 3'
session() {   # <name> <body> [<env>]
    printf 'row aaDesktop 0\n%s\nquit\n' "$2" > "$WD/$1.lab"
    "$LAB" --headless --no-stdin --size 480x270 --data-root "$WD/$1" --env "${3:-photon-sealed}" --script "$WD/$1.lab" > "$WD/$1.log" 2>&1
    local rc=$?
    grep -E '^LAB (ROUTES|FAILED|REFUSED)' "$WD/$1.log" | sed "s/^/  $1: /"
    [ $rc -eq 0 ] || { echo "FAIL: jahlab ($1) exited $rc"; tail -5 "$WD/$1.log"; exit 1; }
}
ON=$'arm photon.module 1\narm cards.refuse 1\nframes 2\ngi off\nframes 4\ngi on\ncamera -1.2,1.8,3.4,0,0.5,-3\nroutes gather reflection store photon\nphoton diffuse'
case "$PART" in whole|sky_*) ;; *) false ;; esac && ON=${ON%$'\nphoton diffuse'}
if [ "$PART" = leak ]; then
    BODY=$'frames 60\nshot a\nframes 140\nshot b\nstatus s.json\narm far.distanceOff 1\nframes 60\nshot off'
    session one $'sky brightness 1.001\nsky brightness 1.002\n'"$ON"$'\n'"$BODY"
    session two $'sky brightness 3.999\nsky brightness 4'$'\n'"$ON"$'\n'"$BODY"
elif [ "$PART" = first ] || [ "$PART" = sky_first ] || [ "$PART" = sky_hold ]; then
    K=''; for k in $(seq 1 8); do K="$K"$'frames 1\n'"shot k$k"$'\n'; done
    [ "$PART" != sky_hold ] || K=$'until gi.gather.photonReflectFramesAtCap >= 12 600\nshot k8\n'
    [ "$PART" = first ] || [ -n "$MEASURE" ] || ON=$'fog off\n'"$ON"
    [ -z "$RED" ] || K=$'arm cards.refuse 1\narm far.distanceOff 1\nframes 60\n'"$K"
    for s in one:1.001:1.002:photon-sealed two:3.999:4:photon-sealed open1:1.001:1.002:photon-glass open2:3.999:4:photon-glass; do
        IFS=: read -r name a b env <<< "$s"
        session "$name" "sky brightness $a"$'\n'"sky brightness $b"$'\n'"${ON/arm cards.refuse 1/arm cards.refuse 0}"$'\n'"$K"'status s.json' "$env"
    done
else
    K=''; for k in $(seq 1 24); do K="$K"$'frames 1\n'"shot k$k"$'\n'; done
    OFF=$'lamp lamp intensity 0\n'"$SKY2"
    session cards "$OFF"$'\n'"${ON/arm cards.refuse 1/arm cards.refuse 0}"$'\n'"$K"$'frames 100\nshot last'
    session refuse "$OFF"$'\n'"$ON"$'\n'"$K"$'frames 100\nshot last\nstatus s.json\narm far.distanceOff 1\nframes 60\nshot off'
fi
python3 -I - "$WD" "$PART" "$MEASURE" <<'PY'
import glob, json, os, sys
from PIL import Image, ImageChops
wd, part = sys.argv[1], sys.argv[2]
fails = 0
def check(ok, what):
    global fails
    print("  %s: %s" % ("ok" if ok else "FAIL", what))
    fails += not ok
def img(s, n): return Image.open(os.path.join(wd, s, "shots", n + ".png")).convert("RGB")
def top(im): return max(hi for lo, hi in im.getextrema())
def far(s): return json.loads(open(os.path.join(wd, s, "s.json")).readline())["gi"]["gather"]
if part == "leak":
    for k in ("a", "b"):
        check(top(ImageChops.difference(img("one", k), img("two", k))) == 0, "two skies, shot %s: at most %d codes apart (0 allowed)"
              % (k, top(ImageChops.difference(img("one", k), img("two", k)))))
    g = far("one")
    check(top(img("one", "b")) > 0 and g["farVisits"] > 0, "THE CONTROL: the room is lit (%d codes at most), %d visits of %d probes" % (top(img("one", "b")), g["farVisits"], g["farInUse"]))
    d = top(ImageChops.difference(img("one", "off"), img("two", "off")))
    check(d > 0, "THE CONTROL: with no plane asked the two skies are %d codes apart" % d)
elif part in ("first", "sky_first", "sky_hold"):
    for k in range(8 if part == "sky_hold" else 1, 9):
        d = top(ImageChops.difference(img("one", "k%d" % k), img("two", "k%d" % k)))
        if sys.argv[3]: print("  PRINTED two skies, the fog on, %s: at most %d codes apart" % ("at the cap" if part == "sky_hold" else "frame %d" % k, d))
        else: check(d == 0, "two skies, %s: at most %d codes apart (0 allowed)" % ("at the cap" if part == "sky_hold" else "frame %d" % k, d))
    check(top(img("one", "k8")) > 0, "THE CONTROL: the room is lit (%d codes at most)" % top(img("one", "k8")))
    d = top(ImageChops.difference(img("open1", "k8"), img("open2", "k8")))
    check(d > 0, "THE CONTROL: through an opening the two skies are %d codes apart" % d)
else:
    for s in ("cards", "refuse"):
        shots = sorted(glob.glob(os.path.join(wd, s, "shots", "*.png")))
        tops = {os.path.basename(p)[:-4]: top(Image.open(p).convert("RGB")) for p in shots if not p.endswith("off.png")}
        check(len(tops) == 25 and not any(tops.values()), "%s: %d frames, the brightest pixel of any %d codes (0 allowed) %s"
              % (s, len(tops), max(tops.values()), {k: v for k, v in tops.items() if v}))
    check(far("refuse")["farVisits"] > 0, "THE CONTROL: %d visits were made" % far("refuse")["farVisits"])
    d = top(img("refuse", "off"))
    check(d > 0, "THE CONTROL: with no plane asked the dark room shows %d codes" % d)
print("%s: %s" % ({"leak": "gi.far_no_leak", "dark": "gi.sealed_prebuild_dark.diffuse", "whole": "gi.sealed_prebuild_dark.whole",
                   "sky_first": "rtreflect.sky_invariant.first_photon", "sky_hold": "rtreflect.sky_invariant.hold_photon"}.get(part, "gi.sealed_two_skies") + ("_fog" if sys.argv[3] else ""), "FAILED" if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
rc=$?
rm -rf "${WD:?}/one" "${WD:?}/two" "${WD:?}/cards" "${WD:?}/refuse" "${WD:?}/open1" "${WD:?}/open2"
exit $rc
