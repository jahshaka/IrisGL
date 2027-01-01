#!/usr/bin/env python3
"""decode_emitter.py <data dir> - AN EMITTER'S LIGHT IN A MIRROR IS COUNTED ONCE (decode_emitter.sh says the fixture).

Both halves of the mirror are F0 1, so each shows the emitter's own light: the lower one by its one ray, the upper one (roughness 0.1) by two
estimators that share it, the lobe's draw and the draw toward the emitter; counted by both it reads about twice, by neither 0. THE LAW, for each
half and eye, over the emitter's image THREE HALF-ANGLES OF THE LOBE or more inside its border: the mirror's mean against the mirrored view's (the
emitter seen directly, one value), |A - B| <= 1 code + 3 x the published error over the root of the pixels / 36 (the filter's taps: pixels nearer
than its reach are one sample) + the lobe's tail. THE TAIL: of a GGX lobe's normals, a^2 / ( a^2 + tan^2 h ) lie past the half-vector angle h;
past the emitter's border the mirror sees the room, whose light is no less than 0 and no more than the emitter's.
CONTROL: 400 pixels a half an eye, and an emitter between 20 and 120 codes: twice its light would show."""
import json
import math
import sys

import numpy as np
from PIL import Image

MZ, EX, EY, EHX, EHY, EZ = -1.0, 0.6, 1.2, 0.2, 0.15, -0.5
EYE, TGT, HALF_IPD = np.array((-0.3, 1.2, 0.6)), np.array((0.15, 1.2, MZ)), 0.0315
ALPHA = (0.0, 0.01)   # (the two halves': roughness 0 and 0.1, squared)


def hits(W, H, side):
    """Where each pixel's mirrored ray meets the emitter's plane, how far that is from the mirror, and the height it left the mirror at."""
    f = (TGT - EYE) / np.linalg.norm(TGT - EYE)
    r = np.cross(f, [0.0, 1.0, 0.0])
    r /= np.linalg.norm(r)
    u, e, ty = np.cross(r, f), EYE + side * HALF_IPD * r, math.tan(math.radians(22.5))
    y, x = np.mgrid[0:H, 0:W] + 0.5
    d = f + ((x / (0.5 * W) - 1.0) * ty * W / H)[..., None] * r + ((1.0 - y / (0.5 * H)) * ty)[..., None] * u
    P = e + d * ((MZ - e[2]) / d[..., 2])[..., None]
    q = P + d * np.array((1.0, 1.0, -1.0)) * ((EZ - P[..., 2]) / -d[..., 2])[..., None]
    return q, np.linalg.norm(q - P, axis=-1), P[..., 1]


def main():
    data, fails = sys.argv[1], 0
    load = lambda n: np.asarray(Image.open("%s/shots/%s.png" % (data, n)).convert("RGB")).astype(float) @ np.array([0.2126, 0.7152, 0.0722])
    real, mir = load("real"), load("mir")
    with open(data + "/s.json") as f:
        se = json.loads(f.readlines()[-1])["gi"]["gather"]["photonReflectSe"]
    H, W = real.shape[0], real.shape[1] // 2
    for i, eye in enumerate(("left", "right")):
        a, b = real[:, i * W:(i + 1) * W], mir[:, (1 - i) * W:(2 - i) * W][:, ::-1]
        q, far, height = hits(W, H, 2 * i - 1)
        edge = np.minimum(EHX - abs(q[..., 0] - EX), EHY - abs(q[..., 1] - EY))   # metres inside the border, on the emitter
        for half, alpha in enumerate(ALPHA):
            # (an offset s on the emitter is at least s cos / far of angle, half that of the normal's)
            inside = max(0.01, 6.0 * alpha * far.min() / 0.7)
            m = (edge > inside) & ((height > EY + 0.01) if half else (height < EY - 0.01))
            n, name = int(m.sum()), "rough" if half else "sharp"
            if n < 400 or not 20.0 < b[m].mean() < 120.0:
                print("FAIL: THE CONTROL: %s, %s: %d pixels of the emitter, %.1f codes" % (eye, name, n, b[m].mean() if n else 0.0))
                fails += 1
                continue
            h = 0.5 * np.arctan(edge[m] * 0.7 / far[m])
            tail = float((alpha ** 2 / (alpha ** 2 + np.tan(h) ** 2)).mean()) if alpha else 0.0
            A, B = a[m].mean(), b[m].mean()
            bar = 1.0 + B * (tail + (3.0 * max(se, 0.0) / math.sqrt(max(n / 36.0, 1.0)) if half else 0.0))
            print("  %s, %s: %d pixels, the mirror %.2f codes, the emitter %.2f; the lobe's tail %.2f %%, the published error %.2f %%" % (eye, name, n, A, B, 100 * tail, 100 * se))
            print("LAW rtreflect.decode_emitter.%s.%s %.3f codes <= %.3f" % (eye, name, abs(A - B), bar))
            fails += not abs(A - B) <= bar
    sys.exit(1 if fails else 0)


main()
