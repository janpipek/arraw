"""Decide the Standard Base Look (ADR 060 section 4): refit the candidate families through Arraw's own curve path.

Differences from fitfamilies.py (whose printed numbers reproduce exactly when it is rerun):
  * every spline is evaluated as Arraw will evaluate it: control points -> Fritsch-Carlson tangents exactly as
    src/core/ToneCurve.cpp (end tangents = end secants, the radius-3 clamp) -> 1024-entry float table -> linear blend,
    slope one above 1 (ToneCurve.h evaluateCurve).  fitfamilies.py used scipy PCHIP, whose end tangents differ;
  * two weightings: "study" (G16 and 400D at 0.15, as fitfamilies.py) and "sony" (G16 and 400D at 0: ADR 060 says the
    other bodies must not pull the fit, and the study weights measurably do);
  * kink-free families: the last segment's secant is fixed at 1, so with FC end tangents the curve meets the slope-one
    continuation above 1 without a change of slope;
  * leave-one-shot-out (LOSO) over the seven Sony shots for every family;
  * E5 redone under the chosen curve from the quantile rows (the map is monotone in Y, so quantiles map through), with a
    third pivot candidate, L(greyPivot).

Input : ../data/topend_quantiles.json          Output: ../data/finalfit.json, ../figures/finalfit_*.png
Run   : uv run --with numpy --with scipy --with matplotlib python finalfit.py      (from this directory; about a minute)
"""
import json, os, numpy as np
from scipy.interpolate import PchipInterpolator
from scipy.optimize import least_squares

HERE = os.path.dirname(os.path.abspath(__file__))
D = json.load(open(f"{HERE}/../data/topend_quantiles.json"))
FIG = f"{HERE}/../figures"; os.makedirs(FIG, exist_ok=True)
KNEE = 0.875
GREY = 0.45865646
WEIGHTINGS = {"study": {"A6400": 1.0, "A6700": 1.0, "G16": 0.15, "400D": 0.15},
              "sony": {"A6400": 1.0, "A6700": 1.0, "G16": 0.0, "400D": 0.0}}
BODIES = ["A6400", "A6700", "G16", "400D"]
PRIMARY = ("A6400", "A6700")
PCTS = [1, 5, 10, 25, 50, 75, 90, 95, 99]

shots = {}
for s, v in D["shots"].items():
    r = [q for q in v["rows"] if 1 <= q["pct"] <= 99 and not q["camera_clipped"]]
    shots[s] = dict(body=v["body"], pct=np.array([q["pct"] for q in r]), x=np.array([q["x_stops"] for q in r]),
                    L=np.array([q["Lstar"] for q in r]))
PRIM = [s for s in shots if shots[s]["body"] in PRIMARY]

def weights(bw, drop=None):
    w = {}
    for s, d in shots.items():
        if bw[d["body"]] > 0 and s != drop:
            n = sum(1 for e in shots.values() if e["body"] == d["body"])   # a body's weight split over its shots and rows
            w[s] = bw[d["body"]] / n / len(d["x"])
    return w

# ---- Arraw's curve path -------------------------------------------------------------------------------------------------
N_TABLE = 1024
def fc_table(px, py):
    """Mirror of arraw::curvePlanFor (ToneCurve.cpp): Fritsch-Carlson cubic sampled into a float32 table."""
    px = np.asarray(px, float); py = np.asarray(py, float)
    sec = np.diff(py) / np.diff(px); n = len(px)
    tan = np.empty(n); tan[0] = sec[0]; tan[-1] = sec[-1]
    for i in range(1, n - 1):
        tan[i] = 0.0 if sec[i - 1] * sec[i] <= 0 else (sec[i - 1] + sec[i]) / 2
    for i in range(n - 1):
        if sec[i] == 0: tan[i] = tan[i + 1] = 0.0; continue
        a, b = tan[i] / sec[i], tan[i + 1] / sec[i]; sz = a * a + b * b
        if sz > 9: k = 3 / np.sqrt(sz); tan[i] = k * a * sec[i]; tan[i + 1] = k * b * sec[i]
    x = np.arange(N_TABLE) / (N_TABLE - 1)
    seg = np.clip(np.searchsorted(px, x, side="left") - 1, 0, n - 2)     # advances while x > px[seg+1], as the C++ loop
    x0 = px[seg]; w = px[seg + 1] - x0; t = np.clip((x - x0) / w, 0, 1); t2 = t * t; t3 = t2 * t
    y = ((2 * t3 - 3 * t2 + 1) * py[seg] + (t3 - 2 * t2 + t) * w * tan[seg] + (-2 * t3 + 3 * t2) * py[seg + 1]
         + (t3 - t2) * w * tan[seg + 1])
    y[0] = py[0]; y[-1] = py[-1]
    return y.astype(np.float32).astype(float)

def table_curve(tab):
    """Mirror of arraw::evaluateCurve: linear blend of the table, slope one above 1."""
    def f(p):
        p = np.asarray(p, float); pos = np.clip(p, 0, 1) * (N_TABLE - 1)
        i = np.minimum(pos.astype(int), N_TABLE - 2); fr = pos - i
        v = tab[i] + fr * (tab[i + 1] - tab[i])
        return np.where(p >= 1, tab[-1] + (p - 1), np.where(p > 0, v, tab[0]))
    return f

def points_curve(pts): return table_curve(fc_table(*np.asarray(pts, float).T))

def shoulder(Y):
    above = np.maximum(Y - KNEE, 0) / (1 - KNEE)
    return np.where(Y > KNEE, KNEE + (1 - KNEE) * above / (1 + above), Y)

def lstar(Y):
    Y = np.clip(Y, 0, 1)
    return np.where(Y > 216 / 24389, 116 * np.cbrt(Y) - 16, Y * 24389 / 27)

def render(curve, b, x, contrast=0.0, pivot=None):
    """Scene x (log2 Y at default exposure, 0 = sensor white) -> displayed L*: ADR 060 section 2 (b1), default shoulder."""
    q = np.maximum(curve((2.0 ** (x + b)) ** (1 / 2.2)), 0)
    if contrast:
        s = 2.0 ** (contrast / 200.0); q = pivot ** (1 - s) * q ** s
    return lstar(shoulder(q ** 2.2))

# ---- families: theta[0] = b, the rest describe L ---------------------------------------------------------------------
def analytic(fn): return lambda p: np.where(p <= 1, fn(np.minimum(p, 1)), fn(np.ones_like(p)) + (p - 1))
def free_knots(K):          # heights by non-negative increments: monotone by construction
    return lambda th: (th[0], points_curve(np.c_[np.r_[0.0, K], np.r_[0.0, np.cumsum(th[1:])]]))
def kinkfree_knots(K):      # free heights at K[:-1]; the last segment rises at slope 1 to x = 1
    def make(th):
        y = np.cumsum(th[1:]); return th[0], points_curve(np.c_[np.r_[0.0, K, 1.0], np.r_[0.0, y, y[-1] + 1 - K[-1]]])
    return make

FAM = {
    "P2 gain + toe": dict(n=2, make=lambda th: (th[0], analytic(lambda p: (1 + th[1]) * p * p / (p + th[1]))),
                          x0=[[1.4, .2], [1.7, .4]], lo=[-1, 1e-3], hi=[4, 3], desc="L = (1+t)p^2/(p+t)"),
    "S3c kink-free, knots .3 .6": dict(n=3, make=kinkfree_knots([.3, .6]), x0=[[1.8, .16, .35], [1.5, .15, .3]],
                                       lo=[-1, 0, 0], hi=[4, .6, .6], desc="points 0, .3, .6, 1; last secant 1"),
    "S3 free, knots .3 .6 1": dict(n=4, make=free_knots([.3, .6, 1.0]), x0=[[1.8, .16, .35, .3], [1.5, .15, .35, .45]],
                                   lo=[-1, 0, 0, .01], hi=[4, 1, 1, 1], desc="points 0, .3, .6, 1 (fitfamilies' 3-knot spline)"),
    "S4c kink-free, knots .3 .6 .85": dict(n=4, make=kinkfree_knots([.3, .6, .85]), x0=[[1.8, .16, .36, .2], [1.5, .15, .3, .25]],
                                           lo=[-1, 0, 0, 0], hi=[4, .6, .6, .6], desc="points 0, .3, .6, .85, 1; last secant 1"),
    "S5 free, knots .1 .25 .45 .7 1": dict(n=6, make=free_knots([.1, .25, .45, .7, 1.0]),
                                           x0=[[1.0, .03, .15, .3, .25, .15], [.8, .04, .18, .33, .27, .15]],
                                           lo=[-1, 0, 0, 0, 0, .01], hi=[4, 1, 1, 1, 1, 1], desc="best-fit reference"),
}

def fit(fam, bw, drop=None):
    w = weights(bw, drop); names = list(w)
    X = np.concatenate([shots[s]["x"] for s in names]); T = np.concatenate([shots[s]["L"] for s in names])
    W = np.sqrt(np.concatenate([np.full(len(shots[s]["x"]), w[s]) for s in names]))
    lo, hi = np.array(fam["lo"], float), np.array(fam["hi"], float)
    def res(th):
        b, c = fam["make"](th); return W * (render(c, b, X) - T)
    rng = np.random.default_rng(1); starts = [np.array(x, float) for x in fam["x0"]]
    for _ in range(6): starts.append(starts[rng.integers(len(fam["x0"]))] * (1 + .25 * rng.standard_normal(len(lo))))
    best = None
    for x0 in starts:
        r = least_squares(res, np.clip(x0, lo + 1e-6, hi - 1e-6), bounds=(lo, hi), diff_step=1e-4)
        if best is None or r.cost < best.cost: best = r
    return best.x

def evaluate(b, c, bodies=BODIES):
    out = {}
    for body in bodies:
        ss = [s for s in shots if shots[s]["body"] == body]
        dev = {s: render(c, b, shots[s]["x"]) - shots[s]["L"] for s in ss}; allv = np.concatenate(list(dev.values()))
        bypct = {}
        for P in PCTS:
            v = [dev[s][shots[s]["pct"] == P][0] for s in ss if (shots[s]["pct"] == P).any()]
            bypct[str(P)] = round(float(np.mean(v)), 2) if v else None
        out[body] = dict(rms=round(float(np.sqrt(np.mean(allv ** 2))), 2), bias=round(float(allv.mean()), 2),
                         per_shot_rms={s: round(float(np.sqrt(np.mean(d ** 2))), 2) for s, d in dev.items()}, dev_by_pct=bypct)
    return out

def shape(c):
    p = np.linspace(0, 1, 4001); q = c(p)
    return dict(L0=round(float(q[0]), 5), L1=round(float(q[-1]), 5), monotone=bool(np.all(np.diff(q) >= -1e-7)),
                slope_below_1=round(float((q[-1] - q[-5]) / (p[-1] - p[-5])), 3), slope_above_1=1.0)

# ---- 1. fits --------------------------------------------------------------------------------------------------------
results = {}
for wname, bw in WEIGHTINGS.items():
    results[wname] = {}
    for name, fam in FAM.items():
        th = fit(fam, bw); b, c = fam["make"](th)
        loso = {}
        for held in PRIM:
            b2, c2 = fam["make"](fit(fam, bw, drop=held)); dv = render(c2, b2, shots[held]["x"]) - shots[held]["L"]
            loso[held] = float(np.sqrt(np.mean(dv ** 2)))
        l64 = float(np.sqrt(np.mean([loso[s] ** 2 for s in PRIM if shots[s]["body"] == "A6400"])))
        results[wname][name] = dict(params=fam["n"], desc=fam["desc"], theta=[round(float(v), 4) for v in th], b=round(float(th[0]), 4),
                                    shape=shape(c), in_sample=evaluate(b, c), loso={k: round(v, 2) for k, v in loso.items()},
                                    loso_A6400=round(l64, 2), loso_A6700=round(loso["_A671547"], 2))
        e = results[wname][name]["in_sample"]
        print(f"[{wname}] {name:32s} n={fam['n']} th={np.round(th, 4)}  in " + " ".join(f"{bd} {e[bd]['rms']:.2f}({e[bd]['bias']:+.1f})" for bd in BODIES)
              + f"  LOSO A6400 {l64:.2f} A6700 {loso['_A671547']:.2f}  slope<1 {shape(c)['slope_below_1']}")

# PCHIP check: fitfamilies' 3-knot spline heights through PCHIP and through Arraw's FC table differ at the ends
pts_ff = [[0, 0], [.3, .160], [.6, .492], [1, .747]]
pch = PchipInterpolator(*np.array(pts_ff).T); fcc = points_curve(pts_ff); pp = np.linspace(0, 1, 1001)
pchip_vs_fc = dict(points=pts_ff, max_abs_diff_L=round(float(np.abs(pch(pp) - fcc(pp)).max()), 4),
                   slope_at_1_pchip=round(float(pch.derivative()(1.0)), 3), slope_at_1_fc=shape(fcc)["slope_below_1"])
print("PCHIP vs FC", pchip_vs_fc)

# ---- 2. the decision: S3c under the Sony weights, rounded as it would be written in the catalogue ------------------------
CHOSEN = "S3c kink-free, knots .3 .6"; ALT = "S4c kink-free, knots .3 .6 .85"
def rounded(name):
    th = results["sony"][name]["theta"]; y = np.cumsum(th[1:]); K = {"S4c": [.3, .6, .85], "S3c": [.3, .6]}[name[:3]]
    pts = [[0.0, 0.0]] + [[k, round(float(v), 3)] for k, v in zip(K, y)] + [[1.0, round(float(y[-1]) + 1 - K[-1], 3)]]
    return round(th[0], 2), pts
b_ch, pts_ch = rounded(CHOSEN); c_ch = points_curve(pts_ch)
b_alt, pts_alt = rounded(ALT); c_alt = points_curve(pts_alt)
chosen = dict(family=CHOSEN, baselineEv=b_ch, points=pts_ch, shape=shape(c_ch), in_sample=evaluate(b_ch, c_ch),
              sensor_white_Lstar=round(float(render(c_ch, b_ch, np.array([0.0]))[0]), 2),
              grey018_Lstar=round(float(render(c_ch, b_ch, np.array([np.log2(0.18)]))[0]), 2))
alternative = dict(family=ALT, baselineEv=b_alt, points=pts_alt, shape=shape(c_alt), in_sample=evaluate(b_alt, c_alt))
print("CHOSEN", b_ch, pts_ch, {k: (v["rms"], v["bias"]) for k, v in chosen["in_sample"].items()}, chosen["shape"])
print("ALT   ", b_alt, pts_alt, {k: (v["rms"], v["bias"]) for k, v in alternative["in_sample"].items()})

# ---- 3. E5 under the chosen curve: three pivot candidates ------------------------------------------------------------
pivots = {"P (ADR: L(greyPivot*2^(b/2.2)))": float(c_ch(np.array([GREY * 2 ** (b_ch / 2.2)]))[0]),
          "greyPivot (constant, after L)": GREY,
          "L(greyPivot)": float(c_ch(np.array([GREY]))[0])}
e5 = dict(pivots={k: dict(value=round(v, 4), Lstar=round(float(lstar(v ** 2.2)), 1)) for k, v in pivots.items()}, shots={}, mean={})
for s in PRIM:
    d = shots[s]; i50 = int(np.argmin(np.abs(d["pct"] - 50))); i95 = int(np.argmin(np.abs(d["pct"] - 95))); i5 = int(np.argmin(np.abs(d["pct"] - 5)))
    base = render(c_ch, b_ch, d["x"]); r = dict(base_median_Lstar=round(float(base[i50]), 1), camera_median_Lstar=round(float(d["L"][i50]), 1))
    for k, v in pivots.items():
        for con in (-50, 50):
            o = render(c_ch, b_ch, d["x"], con, v) - base
            r[f"{k} {con:+d}"] = dict(d_p5=round(float(o[i5]), 2), d_median=round(float(o[i50]), 2), d_p95=round(float(o[i95]), 2))
    e5["shots"][s] = r
for k in pivots:
    for con in (-50, 50):
        e5["mean"][f"{k} {con:+d}"] = {m: round(float(np.mean([e5["shots"][s][f"{k} {con:+d}"][m] for s in PRIM])), 2) for m in ("d_p5", "d_median", "d_p95")}
for k, v in e5["mean"].items(): print("E5", k, v)

# ---- 3b. local contrast (L* per scene stop) by output L* band: candidates against the camera -----------------------------
BANDS = [(40, 50), (50, 60), (60, 70), (70, 75), (75, 80), (80, 85), (85, 90), (90, 95)]
xg = np.linspace(-9, 0.5, 20001)
S3 = results["sony"]["S3 free, knots .3 .6 1"]["theta"]
cands = {"Standard (S3c)": (b_ch, c_ch), "S4c": (b_alt, c_alt),
         "S3 (free, kink at 1)": (S3[0], points_curve([[0, 0], [.3, S3[1]], [.6, S3[1] + S3[2]], [1, S3[1] + S3[2] + S3[3]]]))}
local = {}
for lo_, hi_ in BANDS:
    row = {}
    for k, (b, c) in cands.items():
        L = render(c, b, xg); m = (L >= lo_) & (L < hi_); row[k] = round(float((L[m][-1] - L[m][0]) / (xg[m][-1] - xg[m][0])), 1)
    sl = []
    for s in PRIM:
        d = shots[s]; m = (d["L"] >= lo_) & (d["L"] < hi_)
        if m.sum() >= 2 and np.ptp(d["x"][m]) > 0.05: sl.append(np.polyfit(d["x"][m], d["L"][m], 1)[0])
    row["camera median"] = round(float(np.median(sl)), 1) if sl else None; row["camera shots"] = len(sl)
    local[f"{lo_}-{hi_}"] = row; print("local contrast", lo_, hi_, row)

json.dump(dict(local_contrast_Lstar_per_stop=local, model="ADR 060 2(b1): p=(2^(x+b))^(1/2.2) -> L (Arraw FC table, slope 1 above 1) -> ^2.2 -> shoulder knee 0.875 -> L*",
               weightings=WEIGHTINGS, families=results, pchip_vs_fc=pchip_vs_fc, chosen=chosen, alternative=alternative, e5=e5),
          open(f"{HERE}/../data/finalfit.json", "w"), indent=1)

# ---- 4. figures --------------------------------------------------------------------------------------------------------
import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
INK, MUTED, GRID, C1, C2 = "#0b0b0b", "#52514e", "#e4e3df", "#2a78d6", "#eb6834"
plt.rcParams.update({"font.size": 9, "axes.edgecolor": MUTED, "axes.labelcolor": INK, "xtick.color": MUTED, "ytick.color": MUTED,
                     "axes.spines.top": False, "axes.spines.right": False, "axes.grid": True, "grid.color": GRID, "grid.linewidth": .6})
LAB_CH = f"Standard (3 parameters), b = {b_ch:.2f}"; LAB_ALT = f"4-parameter alternative, b = {b_alt:.2f}"
xs = np.linspace(-11, 0.3, 400)
fig, axs = plt.subplots(2, 4, figsize=(13, 6.4), sharex=True, sharey=True)
for ax, s in zip(axs.flat, PRIM):
    d = shots[s]
    ax.plot(d["x"], d["L"], "o", ms=3, color=INK, alpha=.5, label="camera JPG (p1-p99 quantiles)")
    ax.plot(xs, render(c_ch, b_ch, xs), color=C1, lw=2, label=LAB_CH)
    ax.plot(xs, render(c_alt, b_alt, xs), color=C2, lw=1.5, ls="--", label=LAB_ALT)
    ax.set_title(f"{d['body']} {s}", fontsize=9, color=INK)
axs.flat[-1].axis("off"); h, l = axs.flat[0].get_legend_handles_labels(); axs.flat[-1].legend(h, l, loc="center", frameon=False)
for ax in axs[-1]: ax.set_xlabel("scene log2 Y at default exposure (0 = sensor white)")
for ax in axs[:, 0]: ax.set_ylabel("L*")
fig.suptitle("Camera JPG L* against scene luminance, A6400 and A6700, with Standard and the 4-parameter alternative", color=INK)
fig.tight_layout(); fig.savefig(f"{FIG}/finalfit_curves.png", dpi=120); plt.close(fig)

fig, axs = plt.subplots(1, 2, figsize=(12, 4.2), sharey=True)
for ax, (lab, b, c, col) in zip(axs, [(LAB_CH, b_ch, c_ch, C1), (LAB_ALT, b_alt, c_alt, C2)]):
    for s in PRIM:
        d = shots[s]; ax.plot(d["pct"], render(c, b, d["x"]) - d["L"], lw=1, color=col, alpha=.4)
    m = [np.mean([(render(c, b, shots[s]["x"]) - shots[s]["L"])[shots[s]["pct"] == P][0] for s in PRIM if (shots[s]["pct"] == P).any()]) for P in PCTS]
    ax.plot(PCTS, m, "o-", color=INK, lw=2, ms=5, label="mean over the 7 Sony shots")
    ax.axhline(0, color=MUTED, lw=1); ax.set_title(lab, fontsize=10, color=INK); ax.set_xlabel("percentile"); ax.legend(frameon=False)
axs[0].set_ylabel("model L* minus camera L*")
fig.suptitle("Residuals by percentile, A6400 and A6700 (one thin line per shot)", color=INK)
fig.tight_layout(); fig.savefig(f"{FIG}/finalfit_residuals.png", dpi=120); plt.close(fig)

fig, ax = plt.subplots(figsize=(5.4, 5))
p = np.linspace(0, 1.25, 600)
ax.plot(p, p, color=MUTED, lw=1, label="Linear (identity)")
ax.plot(p, c_ch(p), color=C1, lw=2, label="Standard curve L")
ax.plot(*np.array(pts_ch).T, "o", color=C1, ms=6, mec="white", label="Standard control points")
ax.plot(p, c_alt(p), color=C2, lw=1.5, ls="--", label="4-parameter alternative")
ax.axvline(1, color=GRID, lw=1); ax.set_xlabel("perceptual input p (after the baseline)"); ax.set_ylabel("L(p)")
ax.legend(frameon=False); ax.set_title("Base curves, slope one above 1", fontsize=10, color=INK)
fig.tight_layout(); fig.savefig(f"{FIG}/finalfit_basecurve.png", dpi=120); plt.close(fig)
print("figures in", os.path.abspath(FIG))
