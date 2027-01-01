# screen_source.py <data root> <env> [measure] - rtreflect.screen_source_unbiased's law. A is the reflection with the screen's answer, B with the rays'
# alone (reflect.screenOff), eight pictures each past one another's memory; a and b their means, s^2 / 8 each one's variance of the mean.
#   PIXEL BY PIXEL: | a - b | <= k sqrt( sa^2 + sb^2 ) + 1 code, and AT AN EDGE + the spread (max - min) of b over the 3 x 3 pixels about it: the
#   screen's answer is a bilinear read of four pixels of a picture, in error by at most their spread, which no deviation carries.
#   k: the largest of n Student variables of 14 degrees of freedom passes t( 1 - 0.01 / n ) once in a hundred pictures.
#   IN THE MEAN: the mean of a - b over the eye's reflecting pixels is 0 within 3 of its own standard errors (its eight pictures' own) and
#   what the store rounds: a half float's half step, 2^-12 of the light, which does not average out.
#   `measure`: the lines are PRINTED and judge nothing; no reflecting pixel, or a screen that answers nothing, still fails.
# A code is the display's at that light: the sRGB curve's slope, 1 / 255.
import os, sys, math
import numpy as np
d, env = sys.argv[1:3]; judge = sys.argv[3:] != ["measure"]; word = "LAW" if judge else "PRINTED"
def pfm(f):
    b = open(f, "rb"); b.readline(); w, h = map(int, b.readline().split()); b.readline()
    return np.frombuffer(b.read(), np.float32).reshape(h, w, 3)[::-1].astype(float)
def t_tail(t, nu):   # the two-sided tail, by Simpson's rule over the density
    c = math.exp(math.lgamma((nu + 1) / 2) - math.lgamma(nu / 2)) / math.sqrt(nu * math.pi)
    x = np.linspace(0.0, t, 4001); y = c * (1 + x * x / nu) ** (-(nu + 1) / 2)
    return 1 - 2 * (t / 4000 / 3) * (y[0] + y[-1] + 4 * y[1:-1:2].sum() + 2 * y[2:-1:2].sum())
def quantile(p, nu):
    lo, hi = 0.0, 1e3
    for _ in range(80):
        mid = 0.5 * (lo + hi); lo, hi = (mid, hi) if t_tail(mid, nu) > p else (lo, mid)
    return hi
P = {k: np.stack([pfm(os.path.join(d, "shots", "%s%d.pfm" % (k, i))) for i in range(8)])[..., 1] for k in "ab"}
W = P["a"].shape[2] // 2; bad = 0
slope = lambda c: np.where(c <= 0.0031308, 12.92, 1.055 / 2.4 * np.maximum(c, 1e-6) ** (1 / 2.4 - 1)) * 255   # codes a unit of light
for eye, name in enumerate(("left", "right")):
    a, b = (P[k][:, :, eye * W:(eye + 1) * W] for k in "ab"); ma, mb = a.mean(0), b.mean(0)
    on = mb > 1e-4; n = int(on.sum())
    if n < 500: print("FAIL: %s, %s eye: %d reflecting pixels" % (env, name, n)); bad = 1; continue
    k = quantile(0.01 / n, 14); pad = np.pad(mb, 1, mode="edge")
    near = np.stack([pad[1 + y:1 + y + mb.shape[0], 1 + x:1 + x + W] for y in (-1, 0, 1) for x in (-1, 0, 1)]); spread = near.max(0) - near.min(0)
    c = slope(np.minimum(mb, 1.0)); se = np.sqrt((a.var(0, ddof=1) + b.var(0, ddof=1)) / 8); off = np.abs(ma - mb)
    over = (off - spread) * c - k * se * c - 1
    each = np.array([(x[on] - y[on]).mean() for x, y in zip(a, b)]); m = each.mean(); bar = 3 * each.std(ddof=1) / math.sqrt(8) + mb[on].mean() / 4096
    w = np.unravel_index(np.argmax(np.where(on, over, -1e9)), over.shape)
    print(word + " screen_source.%s.%s.pixel: the worst %+.2f codes past its own bar (at %d,%d: %.4f against %.4f), %d of %d pixels over, <= 0" % (env, name, over[w], w[1], w[0], ma[w], mb[w], (over[on] > 0).sum(), n))
    print(word + " screen_source.%s.%s.mean: %+.3e, allowed %.3e, of %.4f (%+.3f %%)" % (env, name, m, bar, mb[on].mean(), 100 * m / mb[on].mean()))
    if not (off > 0).any(): print("FAIL: the screen answers nothing"); bad = 1
    bad |= int(judge and (over[w] > 0 or abs(m) > bar))
sys.exit(bad)
