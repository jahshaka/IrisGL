#!/usr/bin/env python3
"""mirror_edge.py pair|true <shots dir> - WHERE A FLAT MIRROR's IMAGE STANDS (mirror_edge.sh says the rows and the pictures).

THE GEOMETRY, exact (lab/envs/flat_mirror.cpp): a pixel of the panel (z = MZ, normal +z) looks along its eye's ray; reflected it is
(dx, dy, -dz), and meets the checker floor (y = FLOORY, 0.5 m squares, albedo 0.8 and 0.2) in a square of known parity. Left out: what
leaves the floor, and what the torus reaches by its bounding sphere: seen directly, seen in the mirror, its shadow on the floor.

pair  |dx| AND |dy| <= 1 / 8 px IN EVERY BAND OF DISTANCE, BOTH EYES. The mirror's picture A against the mirrored view B: the shift
      (dx, dy) of B, bilinear, that aligns it best. A parallax fault falls with the distance, a pixel-centre one does not, so the floor is
      read in three bands of equal count. The mean |A - B| over a band is read on a grid of 1 / 16 px, and its minimum is the
      vertex of the parabola through the three values about the least, along each axis: not rounded to the grid.
true  NO PIXEL MORE THAN ONE PIXEL OFF EVERY EDGE SHOWS THE OTHER SQUARE. A pixel whose parity is one over a disc of one pixel's
      radius must lie on its square's side of the midpoint of its tile's two medians (24 x 24 px; the albedos are 4 to 1). The coarse
      control of the first: it reads a 2 px shift in x and 1 px in y. Its own red: the picture rolled by 2 px is judged too, and must fail.
CONTROL of both: at least 2,000 pixels an eye, the light squares at least twice the dark."""
import math
import sys

import numpy as np
from PIL import Image

MZ, PX0, PX1, PY0, PY1 = -1.0, -1.2, 1.2, 0.2, 2.0
EYE, TGT, HALF_IPD = np.array((-0.6, 1.3, 1.6)), np.array((0.0, 1.0, MZ)), 0.0315
CHECK, HALF, FLOORY = 0.5, 4.0, 0.001
TC, TRAD, LAMP = np.array((1.3, 0.7, 0.2)), 0.52, np.array((0.0, 6.0, 0.0))
TILE, MINCLASS = 24, 12


def near(a, b):
    d = b - a
    ln = np.maximum(np.linalg.norm(d, axis=-1), 1e-12)
    dn = d / ln[..., None]
    t = np.clip(np.sum((TC - a) * dn, axis=-1), 0.0, ln)
    return np.linalg.norm(a + dn * t[..., None] - TC, axis=-1) < TRAD


def classify(px, py, W, H, side):
    """1 light, 0 dark, -1 not judged; and the length of the eye's path to the floor."""
    f = (TGT - EYE) / np.linalg.norm(TGT - EYE)
    r = np.cross(f, [0.0, 1.0, 0.0])
    r /= np.linalg.norm(r)
    u, e, ty = np.cross(r, f), EYE + side * HALF_IPD * r, math.tan(math.radians(22.5))
    d = f + ((px / (0.5 * W) - 1.0) * ty * W / H)[..., None] * r + ((1.0 - py / (0.5 * H)) * ty)[..., None] * u
    with np.errstate(divide="ignore", invalid="ignore"):
        t = (MZ - e[2]) / d[..., 2]
        hit = e + d * t[..., None]
        rd = d * np.array((1.0, 1.0, -1.0))
        s = (FLOORY - hit[..., 1]) / rd[..., 1]
        fl = hit + rd * s[..., None]
        ok = (t > 0) & (hit[..., 0] > PX0) & (hit[..., 0] < PX1) & (hit[..., 1] > PY0) & (hit[..., 1] < PY1) & (rd[..., 1] < 0)
        ok &= (np.abs(fl[..., 0]) < HALF) & (np.abs(fl[..., 2]) < HALF)
        ok &= ~(near(np.broadcast_to(e, hit.shape), hit) | near(hit, fl) | near(fl, np.broadcast_to(LAMP, fl.shape)))
        odd = (np.floor(fl[..., 0] / CHECK) + np.floor(fl[..., 2] / CHECK)) % 2
    return np.where(ok, np.where(odd == 1, 0, 1), -1), (t + s) * np.linalg.norm(d, axis=-1)


def within(W, H, side, radius):
    """Each pixel's class, -1 unless it is one over the disc of this radius about its centre."""
    ys, xs = np.mgrid[0:H, 0:W] + 0.5
    c, dist = classify(xs, ys, W, H, side)
    same = c >= 0
    for oy in np.arange(-radius, radius + 1e-9, 0.25):
        for ox in np.arange(-radius, radius + 1e-9, 0.25):
            if ox * ox + oy * oy <= radius * radius + 1e-9:
                same &= classify(xs + ox, ys + oy, W, H, side)[0] == c
    return np.where(same, c, -1), dist


def shifted(img, dx, dy):
    H, W = img.shape
    ys, xs = np.mgrid[0:H, 0:W].astype(float)
    x, y = np.clip(xs + dx, 0, W - 1.001), np.clip(ys + dy, 0, H - 1.001)
    x0, y0 = np.floor(x).astype(int), np.floor(y).astype(int)
    fx, fy = x - x0, y - y0
    return (img[y0, x0] * (1 - fx) + img[y0, x0 + 1] * fx) * (1 - fy) + (img[y0 + 1, x0] * (1 - fx) + img[y0 + 1, x0 + 1] * fx) * fy


def misplaced(img, c):
    wrong = judged = 0
    for y in range(0, img.shape[0], TILE):
        for x in range(0, img.shape[1], TILE):
            s = (slice(y, y + TILE), slice(x, x + TILE))
            light, dark = img[s][c[s] == 1], img[s][c[s] == 0]
            if min(light.size, dark.size) < MINCLASS:
                continue
            mid = 0.5 * (np.median(light) + np.median(dark))
            judged += light.size + dark.size
            wrong += int((light <= mid).sum() + (dark > mid).sum())
    return wrong, judged


def main():
    part, shots = sys.argv[1], sys.argv[2]
    load = lambda n: np.asarray(Image.open("%s/%s.png" % (shots, n)).convert("RGB")).astype(float) @ np.array([0.2126, 0.7152, 0.0722])
    real = load("real")
    H, W = real.shape[0], real.shape[1] // 2
    fails = 0

    def law(name, v, bar, unit):
        nonlocal fails
        print("LAW rtreflect.mirror_edge_%s %.4f %s <= %g" % (name, v, unit, bar))
        fails += not v <= bar
    for i, eye in enumerate(("left", "right")):
        a = real[:, i * W:(i + 1) * W]
        c, dist = within(W, H, 2 * i - 1, 1.0)
        light, dark = a[c == 1], a[c == 0]
        ratio = np.median(light) / max(np.median(dark), 0.5) if light.size and dark.size else 0.0
        print("  the %s eye: %d pixels off every edge, the light squares %.2f x the dark" % (eye, light.size + dark.size, ratio))
        if light.size + dark.size < 2000 or ratio < 2.0:
            print("FAIL: THE CONTROL: the mirror shows no checker in the %s eye" % eye)
            fails += 1
            continue
        if part == "true":
            law("true.%s" % eye, misplaced(a, c)[0], 0, "px")
            rolled = misplaced(np.roll(a, 2, 1), c)
            if not rolled[0]:
                print("FAIL: THE INSTRUMENT: the picture rolled by 2 px reads no pixel misplaced")
                fails += 1
            print("  (rolled by 2 px: %d of %d misplaced)" % rolled)
            continue
        b = load("mir")[:, (1 - i) * W:(2 - i) * W][:, ::-1]
        floor = within(W, H, 2 * i - 1, 0.0)[0] >= 0
        cut = np.percentile(dist[floor], [0, 100 / 3, 200 / 3, 100])
        steps = np.arange(-16, 17) / 16.0
        bands = [floor & (dist >= cut[k]) & (dist <= cut[k + 1]) for k in range(3)]
        err = np.zeros((3, len(steps), len(steps)))
        for iy, dy in enumerate(steps):
            for ix, dx in enumerate(steps):
                diff = np.abs(a - shifted(b, dx, dy))
                for k in range(3):
                    err[k, iy, ix] = diff[bands[k]].mean()
        for k, name in enumerate(("near", "middle", "far")):
            iy, ix = np.unravel_index(np.argmin(err[k]), err[k].shape)
            if not (0 < iy < len(steps) - 1 and 0 < ix < len(steps) - 1):
                print("FAIL: no least shift inside 1 px (%s eye, %s)" % (eye, name))
                fails += 1
                continue

            def vertex(lo, at, hi):
                return 0.5 * (lo - hi) / max(lo - 2.0 * at + hi, 1e-12) / 16.0
            dx = steps[ix] + vertex(err[k, iy, ix - 1], err[k, iy, ix], err[k, iy, ix + 1])
            dy = steps[iy] + vertex(err[k, iy - 1, ix], err[k, iy, ix], err[k, iy + 1, ix])
            print("  %s, %s (%.2f to %.2f m, %d px): dx %+.4f dy %+.4f px, mean |A - B| %.2f codes, %.2f unshifted"
                  % (eye, name, cut[k], cut[k + 1], bands[k].sum(), dx, dy, err[k].min(), err[k][16, 16]))
            law("subpixel.%s.%s.dx" % (eye, name), abs(dx), 0.125, "px")
            law("subpixel.%s.%s.dy" % (eye, name), abs(dy), 0.125, "px")
    sys.exit(1 if fails else 0)


main()
