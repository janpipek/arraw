"""Fit candidate Base Looks (baseline gain b + tone curve L) to the camera-JPG target (ADR 060), by family of parameter count.

Input : ../data/topend_quantiles.json (per shot: scene x = log2 Y at default, Y=1 sensor white; camera preview L*).
Model : Y_in = 2^(x+b); p = Y_in^(1/2.2); q = L(p) (L(0)=0, monotone, slope 1 continued above p=1, ADR 060 2c);
        Y = q^2.2; shoulder of 25 (knee 0.875 linear, ratio (above/(1+above))); L* of min(Y, 1).
Fit   : weighted least squares in L* at the quantile rows p1..p99 that are not camera-clipped. Body weights (total per body):
        A6400 1, A6700 1, G16 and 400D 0.15 each; split evenly over a body's shots and rows.
Output: ../data/fitfamilies.json (fits, in-sample and leave-one-body-out errors per body, deviations by percentile).
Run   : uv run --with numpy --with scipy python fitfamilies.py     (from this directory)
Note  : the spline families use scipy PCHIP as a stand-in for Arraw's Fritsch-Carlson spline; verify the winner through arraw-cli.
"""
import json, os, numpy as np
from scipy.interpolate import PchipInterpolator
from scipy.optimize import least_squares

HERE = os.path.dirname(os.path.abspath(__file__))
D = json.load(open(f"{HERE}/../data/topend_quantiles.json"))
KNEE = 0.875
BODYW = {"A6400": 1.0, "A6700": 1.0, "G16": 0.15, "400D": 0.15}

# ---- data ---------------------------------------------------------------------------------------------------------------
shots = {}
for s, v in D["shots"].items():
    r = [q for q in v["rows"] if 1 <= q["pct"] <= 99 and not q["camera_clipped"]]
    shots[s] = dict(body=v["body"], pct=np.array([q["pct"] for q in r]), x=np.array([q["x_stops"] for q in r]),
                    L=np.array([q["Lstar"] for q in r]))
BODIES = ["A6400", "A6700", "G16", "400D"]

def weights(train_bodies):
    w = {}
    for s, d in shots.items():
        if d["body"] in train_bodies:
            n = sum(1 for e in shots.values() if e["body"] == d["body"])
            w[s] = BODYW[d["body"]] / n / len(d["x"])
    return w

# ---- model --------------------------------------------------------------------------------------------------------------
def shoulder(Y):
    above = np.maximum(Y - KNEE, 0) / (1 - KNEE)
    return np.where(Y > KNEE, KNEE + (1 - KNEE) * above / (1 + above), Y)

def Lstar(Y):
    Y = np.clip(Y, 0, 1)
    return np.where(Y > 216 / 24389, 116 * np.cbrt(Y) - 16, Y * 24389 / 27)

def render(curve, b, x):
    p = (2.0 ** (x + b)) ** (1 / 2.2)
    q = np.where(p <= 1, curve(np.minimum(p, 1)), curve(np.ones_like(p)) + (p - 1))
    return Lstar(shoulder(np.maximum(q, 0) ** 2.2))

class Family:
    def __init__(self, name, n, make, x0s, lo, hi, desc):
        self.name, self.n, self.make, self.x0s, self.lo, self.hi, self.desc = name, n, make, x0s, lo, hi, desc

def pw(c):               # u = p^c ; identity at c=1
    return lambda p: p ** c
def toe(c, t, a=1.0):    # q = a (1+t) u^2/(u+t), u = p^c : zero slope at 0, a at p=1
    return lambda p: a * (1 + t) * (p ** c) ** 2 / (p ** c + t)

def spline(knots):
    def mk(theta):       # theta[0]=b is stripped by caller; theta = increments of y at the knots (>=0)
        y = np.cumsum(theta)
        f = PchipInterpolator(np.r_[0.0, knots], np.r_[0.0, y])
        return lambda p: f(np.minimum(p, 1.0))
    return mk

FAM = []
FAM.append(Family("gain only (b)", 1, lambda th: (th[0], lambda p: p), [[1.3]], [-1], [4], "L = identity"))
FAM.append(Family("gain + gamma", 2, lambda th: (th[0], pw(th[1])), [[1.3, 1.0], [0.8, 1.3]], [-1, .5], [4, 2.5], "L = p^c"))
FAM.append(Family("gain + gamma + toe", 3, lambda th: (th[0], toe(th[1], th[2])), [[1.3, 1.0, .05], [1.0, 1.2, .3], [2, .9, .1]],
                  [-1, .5, 1e-3], [4, 2.5, 3], "L = (1+t) u^2/(u+t), u = p^c"))
FAM.append(Family("gain + gamma + toe + top", 4, lambda th: (th[0], toe(th[1], th[2], th[3])), [[1.3, 1.0, .05, 1.0], [1.0, 1.2, .3, .9]],
                  [-1, .5, 1e-3, .5], [4, 2.5, 3, 1.5], "as above with L(1) = a free"))
def spl(knots, nparam):
    mk = spline(knots)
    return lambda th: (th[0], mk(th[1:]))
K2 = [0.5, 1.0]; K3 = [0.3, 0.6, 1.0]; K5 = [0.1, 0.25, 0.45, 0.7, 1.0]
def sinit(knots, ys): return [1.3] + list(np.diff(np.r_[0, ys]))
FAM.append(Family("spline 2 knots", 3, spl(K2, 2), [sinit(K2, [.45, 1.0]), sinit(K2, [.55, .95]), sinit(K2, [.4, .9])],
                  [-1, 0, .01], [4, 1.5, 1.5], "knots p=.5,1"))
FAM.append(Family("spline 3 knots", 4, spl(K3, 3), [sinit(K3, [.2, .55, 1.0]), sinit(K3, [.3, .65, 1.0]), sinit(K3, [.15, .5, .95])],
                  [-1, 0, 0, .01], [4, 1.5, 1.5, 1.5], "knots p=.3,.6,1"))
FAM.append(Family("spline 5 knots", 6, spl(K5, 5), [sinit(K5, [.02, .1, .3, .65, 1.0]), sinit(K5, [.04, .15, .4, .7, 1.0]),
                                                      sinit(K5, [.01, .08, .25, .6, .95])],
                  [-1] + [0] * 4 + [.01], [4] + [1.5] * 5, "knots p=.1,.25,.45,.7,1"))

# ---- fitting ------------------------------------------------------------------------------------------------------------
def fit(fam, train, drop=None):
    w = weights(train); names = [n for n in w if n != drop]
    X = np.concatenate([shots[s]["x"] for s in names]); T = np.concatenate([shots[s]["L"] for s in names])
    W = np.sqrt(np.concatenate([np.full(len(shots[s]["x"]), w[s]) for s in names]))
    def res(th):
        b, c = fam.make(th); return W * (render(c, b, X) - T)
    best = None
    rng = np.random.default_rng(1)
    starts = [np.array(x0, float) for x0 in fam.x0s]
    for _ in range(12):
        x0 = starts[rng.integers(len(starts))] * (1 + 0.25 * rng.standard_normal(len(starts[0])))
        starts.append(np.clip(x0, np.array(fam.lo) + 1e-6, np.array(fam.hi) - 1e-6))
    for x0 in starts:
        x0 = np.clip(x0, np.array(fam.lo) + 1e-6, np.array(fam.hi) - 1e-6)
        r = least_squares(res, x0, bounds=(fam.lo, fam.hi), diff_step=1e-4)
        if best is None or r.cost < best.cost: best = r
    return best.x

PCTS = [1, 5, 10, 25, 50, 75, 90, 95, 99]
def evaluate(fam, th, bodies):
    b, c = fam.make(th); out = {}
    for body in bodies:
        ss = [s for s in shots if shots[s]["body"] == body]
        dev = {s: render(c, b, shots[s]["x"]) - shots[s]["L"] for s in ss}
        allv = np.concatenate(list(dev.values()))
        bypct = {}
        for P in PCTS:
            v = [dev[s][shots[s]["pct"] == P][0] for s in ss if (shots[s]["pct"] == P).any()]
            bypct[str(P)] = round(float(np.mean(v)), 2) if v else None
        out[body] = dict(rms=round(float(np.sqrt(np.mean(allv ** 2))), 2), bias=round(float(allv.mean()), 2),
                         maxabs=round(float(np.abs(allv).max()), 2),
                         per_shot_rms={s: round(float(np.sqrt(np.mean(dev[s] ** 2))), 2) for s in ss}, dev_by_pct=bypct)
    return out

def checks(fam, th):
    b, c = fam.make(th); p = np.linspace(0, 1, 2001); q = c(p); sl = np.gradient(q, p)
    return dict(L0=round(float(c(np.array([0.0]))[0]), 4), L1=round(float(c(np.array([1.0]))[0]), 4), monotone=bool(np.all(np.diff(q) >= -1e-9)),
                slope_at_1=round(float(sl[-1]), 3), slope_at_greyPivot=round(float(np.interp(0.45865646, p, sl)), 3))

res = {}
for fam in FAM:
    th = fit(fam, BODIES); ins = evaluate(fam, th, BODIES)
    loo = {}
    for held in BODIES:
        th2 = fit(fam, [b for b in BODIES if b != held]); loo[held] = evaluate(fam, th2, [held])[held]
        loo[held]["theta"] = [round(float(v), 4) for v in th2]
    # leave-one-shot-out over the A6400/A6700 shots: trained on every other shot (all bodies, same weights)
    loso = {}
    for held in [s for s in shots if shots[s]["body"] in ("A6400", "A6700")]:
        w = weights(BODIES); n_b = sum(1 for e in shots.values() if e["body"] == shots[held]["body"])
        th3 = fit(fam, BODIES, drop=held); b, c = fam.make(th3); dv = render(c, b, shots[held]["x"]) - shots[held]["L"]
        loso[held] = dict(body=shots[held]["body"], rms=round(float(np.sqrt(np.mean(dv ** 2))), 2), bias=round(float(dv.mean()), 2))
    res[fam.name] = dict(loso=loso, params=fam.n, desc=fam.desc, theta=[round(float(v), 4) for v in th], b_ev=round(float(th[0]), 3),
                         checks=checks(fam, th), in_sample=ins, leave_one_body_out=loo)
    print(f"{fam.name:28s} n={fam.n}  theta={np.round(th, 3)}  " + "  ".join(
        f"{b}: {ins[b]['rms']:.2f}/{loo[b]['rms']:.2f}" for b in BODIES), "LOSO", {k: v["rms"] for k, v in loso.items()})

# reference: Linear (b=0) and the study's gain-only +1.3
ref = {}
for name, b in [("Linear (b=0)", 0.0), ("gain 1.3 EV, identity", 1.3)]:
    ref[name] = evaluate(FAM[0], np.array([b]), BODIES)
res["_reference"] = ref
json.dump(dict(weights=BODYW, shoulder_knee=KNEE, pct_range=[1, 99], families=res), open(f"{HERE}/../data/fitfamilies.json", "w"), indent=1)
for k, v in ref.items(): print(k, {b: v[b]["rms"] for b in BODIES})
