#!/bin/bash
# vr.eye_agreement - BOTH EYES SEE ONE LIGHT (the arm photon.module; the lead repo's SPECS/PHOTON_REWRITE_SPEC.md section 4, P5). photon-room in a
# stereo view (the eyes 63 mm apart), THE DIFFUSE TERM (a reflection differs between the eyes by right), the foot of its corner from
# 1.2 m, where the light falls fastest; the mean held at its cap N, so a shot every 12 frames is a new estimate: eight of them.
# A WORLD POINT BOTH EYES SEE: the room is a box seen from inside, so the point a left pixel's ray meets, its face and the right eye's
# picture of it are closed forms (nothing stands between a point and either eye); a point is judged where the four texels the right eye is read
# between lie on its own face.
#   .p99   the left eye's value L at its pixel and the right eye's R read bilinearly at the same point: the 99th percentile of (|L - R| - the spread of
#          those four texels) over sqrt(SE_L^2 + SE_R^2) is at most 3. Both estimate one radiance at one point; a bilinear read errs by the
#          spread at most. (The float picture is read, in display codes: no code is allowed for a readback's rounding.)
#   .mean  the mean of L - R over the picture is 0 within 3 of its own standard errors: the larger of the independent pixels' (sqrt(sum of the
#          variances) / n) and the spread of the eight shots' own means (pixels share probes and filter taps).
# THE CONTROL: the picture is lit, and the same pixel of the two eyes, no point sought, fails .p99 by the same arithmetic.
# ITS LIMIT: two eyes wrong in the same way pass (the judge's rows, in both eyes, hold that).
# RED ONCE: one eye's camera record used for both (the lead repo's spikes/photon-rewrite/red-once/).
# usage: eye_agreement.sh <jahlab> <work dir>
set -u
LAB=${1:?jahlab}; WD=${2:?work dir}
N=$(sed -n 's/^constexpr unsigned kCapFrames = \([0-9]*\)u;$/\1/p' "$(dirname "$0")/../../engine/src/photon/gather/PhotonGather.cpp")
[ -n "$N" ] || { echo "FAIL: no kCapFrames in PhotonGather.cpp"; exit 1; }
[ -n "${DISPLAY:-}" ] || { echo "FAIL: no DISPLAY (the rig's)"; exit 1; }
rm -rf "${WD:?}"; mkdir -p "$WD"
{
  printf 'hdr\nrow aaDesktop 0\nfog off\narm gather.historyFrames %d\nphoton diffuse\nframes 2\nroutes gather reflection store photon\nconverged\n' "$N"
  for k in 1 2 3 4 5 6 7 8; do printf 'frames 12\nstatus s.json\nshot f%d\n' "$k"; done
  echo quit
} > "$WD/f.lab"
"$LAB" --headless --no-stdin --stereo --size 480x270 --camera "${POSE:=-3.4,0.6,-3.2,-4,0,-4}" --data-root "$WD/data" --env photon-room --script "$WD/f.lab" > "$WD/f.log" 2>&1
rc=$?
grep -E '^LAB (CONVERGED|ROUTES)' "$WD/f.log"
[ $rc -eq 0 ] || { echo "FAIL: the run exited $rc"; grep -E 'LAB (REFUSED|FAILED)|ERROR' "$WD/f.log" | head; exit 1; }
python3 -I - "$WD/data" "$POSE" <<'PY'
import json, math, os, sys
import numpy as np
d, fails = sys.argv[1], 0
def check(ok, what):
    global fails
    print(("  ok: " if ok else "  FAIL: ") + what)
    fails += not ok
def linear(name):
    with open(os.path.join(d, "shots", name + ".pfm"), "rb") as f:
        f.readline(); w, h = map(int, f.readline().split()); f.readline()
        return np.frombuffer(f.read(), "<f4").reshape(h, w, 3)[::-1].astype(float)
def codes(c):
    c = np.clip(c, 0.0, 1.0)
    return 255.0 * np.where(c <= 0.0031308, 12.92 * c, 1.055 * c ** (1 / 2.4) - 0.055)
def slope(c):   # a code's change per unit of light
    return 255.0 * np.where(c <= 0.0031308, 12.92, 1.055 / 2.4 * np.maximum(c, 0.0031308) ** (1 / 2.4 - 1.0))
SE = [json.loads(l)["gi"]["gather"]["photonSe"] for l in open(os.path.join(d, "s.json"))]
P = [linear("f%d" % k) for k in range(1, 9)]
h, W = P[0].shape[:2]
w = W // 2
# the head, its axes, the eyes (labsession.cpp eyePairOf: 31.5 mm either side, the vertical lens 45 degrees)
pose = np.array([float(v) for v in sys.argv[2].split(",")]); head, aim = pose[:3], pose[3:]
f = (aim - head) / np.linalg.norm(aim - head); right = np.cross(f, (0, 1, 0)); right /= np.linalg.norm(right); up = np.cross(right, f)
eye = [head - 0.0315 * right, head + 0.0315 * right]
ty = math.tan(math.radians(22.5)); tx = ty * w / h
def meet(e, px, py):   # the box's wall a ray through picture point (px, py) of eye e meets: the point and the face
    ray = f + ((px / (0.5 * w) - 1.0) * tx)[..., None] * right + ((1.0 - py / (0.5 * h)) * ty)[..., None] * up
    lo, hi = np.array((-4.0, 0.0, -4.0)), np.array((4.0, 8.0, 4.0))
    with np.errstate(divide="ignore"): t = np.where(ray > 0, (hi - eye[e]) / ray, (lo - eye[e]) / ray)
    a = t.argmin(axis=-1)
    return eye[e] + ray * t.min(axis=-1)[..., None], a * 2 + (np.take_along_axis(ray, a[..., None], -1)[..., 0] > 0)
ys, xs = np.mgrid[0:h, 0:w]
at, face = meet(0, xs + 0.5, ys + 0.5)
q = at - eye[1]
z = q @ f
rx, ry = ((q @ right) / z / tx + 1.0) * 0.5 * w - 0.5, (1.0 - (q @ up) / z / ty) * 0.5 * h - 0.5
x0, y0 = np.floor(rx).astype(int), np.floor(ry).astype(int)
seen = (x0 >= 0) & (y0 >= 0) & (x0 + 1 < w) & (y0 + 1 < h)
for j in (0, 1):
    for i in (0, 1): seen &= meet(1, x0 + i + 0.5, y0 + j + 0.5)[1] == face
yy, xx = ys[seen], xs[seen]
fx, fy = (rx - x0)[seen][:, None], (ry - y0)[seen][:, None]
x0, y0 = x0[seen], y0[seen]
worst, D, apart, own = (0.0, 0.0), [], [], 0.0
for p, se in zip(P, SE):
    L, R = codes(p[:, :w]), codes(p[:, w:])
    four = np.stack([R[y0, x0], R[y0, x0 + 1], R[y0 + 1, x0], R[y0 + 1, x0 + 1]])
    r = (four[0] * (1 - fx) + four[1] * fx) * (1 - fy) + (four[2] * (1 - fx) + four[3] * fx) * fy
    l = L[yy, xx]
    light = p[:, :w][yy, xx]
    s = math.sqrt(2.0) * se * light * slope(light)
    q = (np.abs(l - r) - (four.max(axis=0) - four.min(axis=0))) / s
    worst = max(worst, (np.percentile(q, 99), q.max()))
    D.append((l - r).mean()); apart.append(np.percentile((np.abs(l - R[yy, xx]) - (four.max(axis=0) - four.min(axis=0))) / s, 99))
    own = max(own, math.sqrt((s ** 2).sum()) / s.size)
bar = 3.0 * max(own, np.std(D, ddof=1))
far = max(abs(v) for v in D)
check(min(SE) > 0.0 and codes(P[0]).mean() > 8.0 and seen.mean() > 0.5, "control: the picture is lit (code %.1f), its error is published (%.4f to %.4f), both eyes see %.1f %% of the left one's pixels" % (codes(P[0]).mean(), min(SE), max(SE), 100.0 * seen.mean()))
check(min(apart) > 3.0, "control: the same pixel of the two eyes reads %.2f by the law of .p99, over its 3" % min(apart))
print("LAW eye_agreement.p99 %.3f <= 3 (of the two errors, beyond the four texels' spread; the largest %.2f; %d values a shot)" % (worst[0], worst[1], 3 * len(yy)))
check(worst[0] <= 3.0, "a point reads the same in both eyes")
print("LAW eye_agreement.mean %.5f <= %.5f (codes, the worst of eight shots; their mean %.5f; the independent pixels' error %.5f, the shots' spread %.5f)" % (far, bar, np.mean(D), own, np.std(D, ddof=1)))
check(far <= bar, "the eyes' mean difference is nothing")
print("vr.eye_agreement: %s" % ("FAILED (%d)" % fails if fails else "PASSED"))
sys.exit(1 if fails else 0)
PY
rc=$?
rm -rf "${WD:?}/data"
exit $rc
