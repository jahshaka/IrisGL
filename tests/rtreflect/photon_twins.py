# photon_twins.py <work dir> <part> [measure | red] - the laws of photon_twins.sh's parts. A picture is its green channel; a CODE is the display's:
# 255 x the sRGB curve. EIGHT PICTURES OF ONE LIGHT give its mean and that mean's variance, s^2 / 8. K( p, nu ) is Student's two-sided quantile.
#   nee_pair     in the mean over the reflecting pixels of an eye, the light with the sampling less without is 0 within 4 of its own standard errors
#                (each of the sixteen pictures gives one mean, so what its pixels share is in the error) and a half float's half step, 2^-12.
#   nee_firefly  the sampling's variance, the median over the plate's pixels the emitter reaches, is at most a quarter of the lobe's ray's alone
#                (the old row's quarter). PRINTED: the pictures' own root mean square relative error beside the published two.
#   steps        NO FLICKER AT REST: two following frames differ by no more than K( 0.01 / n, 14 ) s sqrt( 2 ) + 1 code, s the PIXEL's own deviation off eight
#                pictures past one another's memory (on the display's curve carried past white: a light over 1 is 255 in all eight, and its clipped
#                deviation 0; the clip only shortens the step that is judged) and n every comparison the row makes (the pixels x 11 steps x 2 eyes x 2 scenes): never the view's mean
#                error, which a dim pixel's is six times. Judged where the ray answers: the panel's view, the plate. PRINTED: photon-firefly's walls, the
#                probes' lobe, which reads over. On the plate, which the ray answers alone, the published error is the pictures' own within a half:
#                half the pictures' own <= it (the bar below, by its reciprocal) <= twice. The whole view's is not the ray's: the walls are the probes'.
#   blend        D = the light with the screen's answer less the rays' alone. No two neighbours of the mirror, off the rays' picture's edges (a step of 4
#                codes, 3 pixels about it), have | D | under 1 code on one and over 12 on the other. CONTROL: the screen answers (D is not 0).
#   walk_*       at the walk's frames 14, 28, 59, W the eight walks' mean, C( k ) the light converged at frame k's pose:
#                | W - C( k ) | <= ( N - 1 ) | C( k + 1 ) - C( k ) | + K( 0.0027, 14 ) sqrt( sW^2 / 8 + sC^2 / 8 ) + 1 code, N = 12 the memory (an exponential mean of N
#                frames stands N - 1 of them behind): at most 1 % of the reflecting pixels over. walk_rough*: one walk's own error,
#                root mean square and relative, at most the published one's (the probes' lobe's) mean + 3 of its standard errors: what the seed twins asked, on every
#                pair at once; on the glass, two lobes and two published errors, it is PRINTED.
#   stop         W( 0 ) the picture at the stop, W( f ) the one f frames after it, C the converged: a mean of 12 frames forgets 1/12 of what it held a
#                frame, so | W( f ) - C | <= ( 11 / 12 )^f | W( 0 ) - C | + K( 0.0027, 14 ) sqrt( sW^2 / 8 + sC^2 / 8 ) + 1 code (the lag after a stop): at most 1 % over.
#                And no picture after the stop is further from C than the one before it, in the root mean square less its own error (the rise).
#   mirror_*     flat_mirror.py's laws; `sparkles`: no pixel over K( 0.01 / n, 14 ) x the error of the difference + 1 code.
#   mirror_moving   at frames 30, 60, 90: walks 8 and 9 apart by no more than K( 0.01 / n, 7 ) sqrt( 2 ) s + 1 code, s the first eight walks' own: a step
#                that the eight do not know is a firefly.
import contextlib, io, json, math, os, sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
WD, PART = sys.argv[1:3]; MODE = (sys.argv[3:] + [""])[0]
fails = 0


def pfm(path):
    with open(path, "rb") as f:
        f.readline(); w, h = map(int, f.readline().split()); f.readline()
        return np.frombuffer(f.read(), np.float32).reshape(h, w, 3)[::-1].astype(float)


def codes(c):
    c = np.clip(c, 0.0, 1.0)
    return 255.0 * np.where(c <= 0.0031308, 12.92 * c, 1.055 * np.maximum(c, 1e-9) ** (1 / 2.4) - 0.055)


def slope(c):   # codes a unit of light
    c = np.clip(c, 0.0, 1.0)
    return 255.0 * np.where(c <= 0.0031308, 12.92, 1.055 / 2.4 * np.maximum(c, 1e-6) ** (1 / 2.4 - 1))


def K(p, nu):
    c = math.exp(math.lgamma((nu + 1) / 2) - math.lgamma(nu / 2)) / math.sqrt(nu * math.pi)
    lo, hi = 0.0, 1e3
    for _ in range(60):   # the tail by Simpson's rule in s = 1 / t, where it is smooth
        t = 0.5 * (lo + hi); s = np.linspace(1e-9, 1.0 / max(t, 1e-9), 2001); y = c * (1 + 1 / (s * s * nu)) ** (-(nu + 1) / 2) / (s * s)
        tail = 2 * (s[1] - s[0]) / 3 * (y[0] + y[-1] + 4 * y[1:-1:2].sum() + 2 * y[2:-1:2].sum())
        lo, hi = (t, hi) if tail > p else (lo, t)
    return hi


def law(name, value, bar, note=""):
    global fails
    print("%s %s %.5g <= %.5g %s" % ("PRINTED" if MODE == "measure" else "LAW", name, value, bar, note))
    fails += int(MODE != "measure" and not value <= bar)


def need(ok, what):
    global fails
    if not ok: print("FAIL: " + what); fails += 1


def shots(env, names): return np.stack([pfm("%s/%s/shots/%s.pfm" % (WD, env, n)) for n in names])
def eight(env, name): return shots(env, [name + str(k) for k in range(8)])[..., 1]
def eyes(*stacks):
    W = stacks[0].shape[2] // 2
    for e, name in enumerate(("left", "right")): yield name, [s[:, :, e * W:(e + 1) * W] for s in stacks]
def published(env, name):   # the ray's lobes', the probes' lobe's
    with open("%s/%s/%s.json" % (WD, env, name)) as f: g = json.loads(f.read().strip().splitlines()[-1])["gi"]["gather"]
    return g["photonReflectSe"], g["photonRoughSe"]
def relative(x, on): return math.sqrt((x.var(0, ddof=1)[on] / x.mean(0)[on] ** 2).mean())


def dilated(m, k):
    o = m.copy()
    for y in range(-k, k + 1):
        for x in range(-k, k + 1): o |= np.roll(np.roll(m, y, 0), x, 1)
    return o


def nee():
    for env in ("photon-firefly", "photon-rough")[:1 if PART == "nee_firefly" else 2]:
        for eye, (a, b) in eyes(eight(env, "on"), eight(env, "off")):
            on = b.mean(0) > 1e-4; n = int(on.sum()); need(n > 2000, "%s, %s eye: %d reflecting pixels" % (env, eye, n))
            if PART == "nee_pair":
                ma, mb = (np.array([p[on].mean() for p in x]) for x in (a, b))
                law("%s.%s.mean" % (env, eye), abs(ma.mean() - mb.mean()), 4 * math.sqrt((ma.var(ddof=1) + mb.var(ddof=1)) / 8) + mb.mean() / 4096, "of %.4f (%+.3f %%)" % (mb.mean(), 100 * (ma.mean() / mb.mean() - 1)))
            else:
                va, vb = a.var(0, ddof=1), b.var(0, ddof=1); far = on & (vb > np.percentile(vb[on], 75))
                law("%s.%s.variance" % (env, eye), np.median(va[far]), 0.25 * np.median(vb[far]), "over the %d pixels the lobe's ray alone is noisiest at" % far.sum())
                print("PRINTED %s.%s.error %.4f, published %.4f the ray's, %.4f the probes'; without the sampling %.4f, published %.4f, %.4f" % ((env, eye, relative(a, on)) + published(env, "s_on") + (relative(b, on),) + published(env, "s_off")))


def mirror_mask(x, H, W, side):   # photon-glass's far mirror (x -0.8 .. 0.8, y 0.4 .. 2.4, z -3.97) from ( x, 3, 1 ) toward ( 0, 0.8, -4 ), 6 cm and 4 pixels inside
    e = np.array((x, 3.0, 1.0)); f = np.array((0.0, 0.8, -4.0)) - e; f /= np.linalg.norm(f); r = np.cross(f, (0, 1, 0)); r /= np.linalg.norm(r); u = np.cross(r, f)
    e = e + side * 0.0315 * r; ty = math.tan(math.radians(22.5)); ys, xs = np.mgrid[0:H, 0:W] + 0.5
    d = f + ((xs / (0.5 * W) - 1) * ty * W / H)[..., None] * r + ((1 - ys / (0.5 * H)) * ty)[..., None] * u
    P = e + d * ((-3.97 - e[2]) / d[..., 2])[..., None]
    return ~dilated(~((abs(P[..., 0]) < 0.74) & (abs(P[..., 1] - 1.4) < 0.94)), 4)


def plate_mask(H, W, side):   # photon-firefly's plate (3 x 3 m about 0, its top at y 0.02), 10 cm inside, from its stop
    e = np.array((0.0, 1.6, 2.4)); f = np.array((0.0, 0.0, -0.5)) - e; f /= np.linalg.norm(f); r = np.cross(f, (0, 1, 0)); r /= np.linalg.norm(r); u = np.cross(r, f)
    e = e + side * 0.0315 * r; ty = math.tan(math.radians(22.5)); ys, xs = np.mgrid[0:H, 0:W] + 0.5
    d = f + ((xs / (0.5 * W) - 1) * ty * W / H)[..., None] * r + ((1 - ys / (0.5 * H)) * ty)[..., None] * u
    P = e + d * ((0.02 - e[1]) / np.minimum(d[..., 1], -1e-6))[..., None]
    return (d[..., 1] < 0) & (abs(P[..., 0]) < 1.4) & (abs(P[..., 2]) < 1.4)


def steps():
    views = [(env, eye, e, f) for env in ("flat-mirror", "photon-firefly") for eye, (e, f) in eyes(eight(env, "e"), shots(env, ["f%d" % k for k in range(12)])[..., 1])]
    lit = [e.mean(0) > 1e-4 for _, _, e, _ in views]; k = K(0.01 / (11 * sum(int(m.sum()) for m in lit)), 14)
    for (env, eye, e, f), on in zip(views, lit):
        need(on.sum() > 20000, "%d reflecting pixels" % on.sum()); s = (codes(e) + 255 * 1.055 * (np.maximum(e, 1.0) ** (1 / 2.4) - 1)).std(0, ddof=1); step = np.abs(np.diff(codes(f), axis=0))
        past = step > k * math.sqrt(2) * s + 1; m = on & plate_mask(*on.shape, -1 if eye == "left" else 1) if env == "photon-firefly" else on
        said = lambda q: "pixels and steps of %d x 11; the largest step %.1f codes, %.3f %% over 2 codes" % (q.sum(), step[:, q].max(), 100 * (step[:, q] > 2).mean())
        law("%s.%s.over" % (env, eye), (m & past).sum(), 0, said(m))
        if env == "photon-firefly":
            print("PRINTED, NOT JUDGED %s.%s.walls: %d over, %s (the probes' lobe about a small bright emitter)" % (env, eye, (on & ~m & past).sum(), said(on & ~m)))
            own, said = relative(e, m), published(env, "s_e")[0]; need(m.sum() > 20000, "%d plate pixels" % m.sum())
            law("%s.%s.published" % (env, eye), max(own / said, said / own), 2, "the plate's own relative error %.4f, published %.4f" % (own, said))


def blend():
    for x in ("1.2", "1.5", "1.8"):
        for eye, (b, r) in eyes(eight("photon-glass", "b" + x), eight("photon-glass", "r" + x)):
            B, R = codes(b).mean(0), codes(r).mean(0); D = np.abs(B - R); M = mirror_mask(float(x), *B.shape, -1 if eye == "left" else 1)
            edge = np.zeros_like(M); edge[:, 1:] |= np.abs(np.diff(R, axis=1)) > 4; edge[1:] |= np.abs(np.diff(R, axis=0)) > 4
            M0 = M; M = M & ~dilated(edge, 3); pairs = 0
            for p, q, m, l in ((D[:, 1:], D[:, :-1], M[:, 1:], M[:, :-1]), (D[1:], D[:-1], M[1:], M[:-1])): pairs += int((m & l & (np.minimum(p, q) <= 1) & (np.maximum(p, q) >= 12)).sum())
            need(M0.sum() > 4000 and (D[M0] > 0).any(), "pose %s, %s eye: the mirror holds %d pixels, and the screen answers in it" % (x, eye, M0.sum()))
            law("pose_%s.%s.seams" % (x, eye), pairs, 0, "over %d of %d mirror pixels; | D | over 1 code on %d, the most %.1f" % (M.sum(), M0.sum(), (D[M0] > 1).sum(), D[M0].max()))


def walk():
    t = K(0.0027, 14); env = {"walk_rough": "photon-rough", "walk_rough_nm": "photon-rough-nm"}.get(PART, "photon-glass")
    for k in (14, 28, 59):
        w, c, d = shots(env, ["w%d_%d" % (i, k) for i in range(8)])[..., 1], eight(env, "c%d_" % k), eight(env, "c%d_" % (k + 1))
        said = np.array([published(env, "s_w%d_%d" % (i, k)) for i in range(8)])
        for eye, (w_, c_, d_) in eyes(w, c, d):
            C = c_.mean(0); on = C > 1e-3; s = slope(C); se = np.sqrt((w_.var(0, ddof=1) + c_.var(0, ddof=1)) / 8)
            over = on & (np.abs(w_.mean(0) - C) * s > 11 * np.abs(d_.mean(0) - C) * s + t * se * s + 1); need(on.sum() > 20000, "%d reflecting pixels" % on.sum())
            law("frame_%d.%s.lag_share" % (k, eye), over.sum() / on.sum(), 0.01, "of %d pixels; the walks' mean %+.2f %% off the converged" % (on.sum(), 100 * (w_.mean(0)[on].mean() / C[on].mean() - 1)))
            if "rough" in PART: law("frame_%d.%s.error" % (k, eye), relative(w_, on), said[:, 1].mean() + 3 * said[:, 1].std(ddof=1) / math.sqrt(8), "relative, one walk's against the published")
            else: print("PRINTED frame_%d.%s.error %.4f relative, one walk's; published %.4f the ray's, %.4f the probes'" % ((k, eye, relative(w_, on)) + tuple(said.mean(0))))


def stop():
    t = K(0.0027, 14); last = {}
    for f in (0, 6, 12, 24, 48):
        w = shots("photon-glass", ["s%d_%d" % (i, f) if f else "w%d_60" % i for i in range(8)])[..., 1]; z = shots("photon-glass", ["w%d_60" % i for i in range(8)])[..., 1]
        for eye, (w_, z_, c_) in eyes(w, z, eight("photon-glass", "c")):
            C = c_.mean(0); on = C > 1e-3; s = slope(C); se = np.sqrt((w_.var(0, ddof=1) + c_.var(0, ddof=1)) / 8) * s; off = np.abs(w_.mean(0) - C) * s; need(on.sum() > 20000, "%d reflecting pixels" % on.sum())
            far = math.sqrt(max((off[on] ** 2 - se[on] ** 2).mean(), 0.0))
            if f:
                law("after_%d.%s.lag_share" % (f, eye), (on & (off > (11 / 12) ** f * np.abs(z_.mean(0) - C) * s + t * se + 1)).sum() / on.sum(), 0.01)
                law("after_%d.%s.rise" % (f, eye), far, last[eye] + 4 * math.sqrt((se[on] ** 4).mean() * 2 / on.sum()) ** 0.5, "codes, root mean square")
            last[eye] = far


def mirror():
    import flat_mirror as F
    if PART == "mirror_moving":
        for s in (30, 60, 90):
            w = shots("flat-mirror", ["w%d_%d" % (i, s) for i in range(10)])[..., 1]; m = F.panel_mask((-1.2 + 0.01 * s, 1.3, 1.6), w.shape[2], w.shape[1]); n = int(m.sum())
            c = codes(w); sd = c[:8].std(0, ddof=1); off = np.abs(c[8] - c[9]) - K(0.01 / n, 7) * math.sqrt(2) * sd - 1
            need(n > 1000, "%d mirror pixels" % n)
            law("frame_%d.over" % s, (off[m] > 0).sum(), 0, "of %d pixels, the worst %+.2f codes past its bar; the median error %.2f codes, over one code apart %.2f %%" % (n, off[m].max(), np.median(sd[m]), 100 * (np.abs(c[8] - c[9])[m] > 1).mean()))
        return
    real, mir = (codes(shots("flat-mirror", [n + str(k) for k in range(8)])) for n in ("real", "mir")); mir = mir[:, :, ::-1]
    H, W = real.shape[1:3]; lab = F.labels(W, H)[:, ::-1]; M = F.panel_mask(F.EYE, W, H); band = F.band_of(lab)
    if PART == "mirror_sparkles":
        m = M & ~band; n = int(m.sum()); need(n > 1000, "%d mirror pixels" % n)
        off = np.abs(real.mean(0) - mir.mean(0)) - K(0.01 / n, 14) * np.sqrt((real.var(0, ddof=1) + mir.var(0, ddof=1)) / 8) - 1; off = off.max(2)
        for name, r in F.regions(lab): print("  %s: %d of %d pixels over" % (name, (off[m & r] > 0).sum(), (m & r).sum()))
        law("sparkles.over", (off[m] > 0).sum(), 0, "of %d pixels; the worst %+.2f codes past its bar" % (n, off[m].max()))
        return
    F.held = lambda _: (real[:4].mean(0), real[4:].mean(0), mir[:4].mean(0), mir[4:].mean(0), M, lab, band)
    said = io.StringIO()
    with contextlib.redirect_stdout(said): bad = {"mirror_image": F.law_image, "mirror_edges": F.law_edges}[PART](None)
    print(said.getvalue().replace("FAIL:", "PRINTED") if MODE == "measure" else said.getvalue(), end="")
    need(MODE == "measure" or not bad, "flat_mirror.py's law")


{"nee_pair": nee, "nee_firefly": nee, "steps": steps, "blend": blend, "walk_rays": walk, "walk_hybrid": walk, "stop": stop, "walk_rough": walk, "walk_rough_nm": walk}.get(PART, mirror)()
sys.exit(1 if fails else 0)
