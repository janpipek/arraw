"""E5: Contrast +-50 about P (the look's grey) against about greyPivot, under a provisional base curve.

Usage: e5.py <dir with linear PNG renders (--filmic-highlights 0, no sidecar)> [out.json]

Model (mirrors ADR 060 section 2, b1): Y -> u = Y^(1/2.2) -> v = L(u) -> v' = P^(1-s) v^s -> Y' = v'^2.2,
s = 2^(c/200).  L is the joint fit's S (data/joint_fit.json, L* against log2 Y, A6400 gain 0), made strictly monotone and
continued at slope 1 above its white point.  The windows (Shadows, ...) are zero here.
"""
import glob, json, os, sys
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
D = sys.argv[1]
OUT = sys.argv[2] if len(sys.argv) > 2 else os.path.join(HERE, "..", "data", "e5_pivot.json")
GREY = 0.45865646
fit = json.load(open(os.path.join(HERE, "..", "data", "joint_fit.json")))["curve"]
K = np.array(fit["stops"]); Ls = np.array(fit["Lstar"])

def y_of_lstar(L): return np.where(L > 8, ((L + 16) / 116) ** 3, L / 903.3)
def lstar_of_y(Y): return np.where(Y > 216 / 24389, 116 * np.cbrt(Y) - 16, 903.3 * Y)

# Table in perceptual coordinates.  Keep the fit up to its first 100, add a small floor slope so L is strictly monotone.
last = int(np.argmax(Ls >= 100)); K = K[: last + 1]; Ls = Ls[: last + 1]
Yin = 2.0 ** K; Yout = y_of_lstar(Ls)
U = Yin ** (1 / 2.2); V = Yout ** (1 / 2.2)
U = np.concatenate([[0.0], U]); V = np.concatenate([[0.0], V])
V = np.maximum.accumulate(V + np.arange(len(V)) * 1e-4)          # strictly monotone
U1, V1 = U[-1], V[-1]
def L(u):
    u = np.asarray(u, float)
    return np.where(u <= U1, np.interp(u, U, V), V1 + (u - U1))   # slope one above the white point
P = float(L(GREY))

def render(Y, c, pivot):
    s = 2.0 ** (c / 200.0)
    v = L(Y ** (1 / 2.2)); v = pivot ** (1 - s) * np.maximum(v, 0) ** s
    return v ** 2.2
def lstar(Y): return lstar_of_y(np.clip(Y, 0, 1))

def srgb_to_y(a):
    a = a / 255.0; lin = np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)
    return lin @ np.array([0.2126729, 0.7151522, 0.0721750])

res = {"P": P, "P_Lstar": float(lstar_of_y(P ** 2.2)), "greyPivot": GREY, "greyPivot_Lstar_through_L": float(lstar_of_y(L(GREY) ** 2.2)), "images": {}}
pivots = {"P": P, "greyPivot": GREY}
pct = [5, 25, 50, 75, 95]
print(f"P = {P:.4f} (L* of the look's grey {res['P_Lstar']:.1f}); greyPivot {GREY} -> displayed v {float(L(GREY)):.4f}")
print(f"{'image':10s} {'c':>4s} {'pivot':9s} dmedL*   dL* at p5/p25/p50/p75/p95   ; base median L*")
for f in sorted(glob.glob(os.path.join(D, "*.png"))):
    stem = os.path.splitext(os.path.basename(f))[0]
    im = np.asarray(Image.open(f).convert("RGB"), np.float32); Y = srgb_to_y(im).ravel()
    base = lstar(render(Y, 0, P)); b = np.percentile(base, pct)
    r = {"base_median": float(b[2]), "base_pct": b.tolist()}
    for c in (-50, 50):
        for name, pv in pivots.items():
            o = np.percentile(lstar(render(Y, c, pv)), pct)
            r[f"{name}_{c:+d}"] = {"d_median": float(o[2] - b[2]), "d_pct": (o - b).tolist()}
            print(f"{stem:10s} {c:+4d} {name:9s} {o[2]-b[2]:+6.2f}   {np.round(o-b,1)}   ; {b[2]:.1f}")
    res["images"][stem] = r
# the tone curve itself: L* in -> L* out at a few scene greys
tab = {}
for Lin in (10, 20, 30, 40, 50, 60, 70, 80):
    Y = np.array([float(y_of_lstar(Lin))]); base = float(lstar(render(Y, 0, P))[0])
    tab[Lin] = {"base": base}
    for c in (-50, 50):
        for name, pv in pivots.items(): tab[Lin][f"{name}_{c:+d}"] = float(lstar(render(Y, c, pv))[0] - base)
res["by_linear_Lstar"] = tab
print("\nChange in L* by input (linear-render L*): base, then dL* for P -50/+50 and greyPivot -50/+50")
for k, v in tab.items(): print(f"{k:3d}  base {v['base']:5.1f}   P {v['P_-50']:+5.1f} {v['P_+50']:+5.1f}   grey {v['greyPivot_-50']:+5.1f} {v['greyPivot_+50']:+5.1f}")
ms = {n: [np.mean([res['images'][s][f'{n}_{c:+d}']['d_median'] for s in res['images']]) for c in (-50, 50)] for n in pivots}
res["mean_d_median"] = ms; print("mean change in median L* (-50, +50):", ms)
json.dump(res, open(OUT, "w"), indent=1)
