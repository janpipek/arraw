"""Joint fit: one common tone curve f plus a per-body gain, from quantile-matched Arraw-linear vs embedded-preview L*."""
import json, os, sys, numpy as np
import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
from PIL import Image, ImageOps
from load import lab, fit, LONG
SP = "/tmp/claude-1000/-workspace/87ab87cb-7e47-4c32-b9fc-2c19e8f40db0/scratchpad"
DEF = sys.argv[1] if len(sys.argv) > 1 else f"{SP}/out/all_def"
OUTP = sys.argv[2] if len(sys.argv) > 2 else f"{SP}/out/joint"
os.makedirs(OUTP, exist_ok=True)
ADOBE = {"_DSC2359", "_MG_1870", "_XYZ9799", "_XYW0937", "_XYW1192", "_A670006", "_A670490", "_A671547"}
BODY = {"DSC03443": "A6400", "DSC04869": "A6400", "_DSC2359": "A6400", "_XYZ9799": "A6400", "_XYW0937": "A6400", "_XYW1192": "A6400",
        "_A670006": "A6700", "_A670490": "A6700", "_A671547": "A6700", "IMG_0770": "G16", "IMG_3456": "G16", "IMG_5608": "G16",
        "_MG_1870": "400D", "IMG_2579": "80D", "IMG_2801": "80D", "IMG_2839": "80D", "IMG_2842": "80D"}
ADAPTIVE = {"IMG_2579", "IMG_2801", "IMG_2839", "IMG_2842", "_A670006", "_A670490"}   # Canon ALO on, Sony DRO Auto
EXCLUDE_FIT = set(a for a in sys.argv[3].split(",")) if len(sys.argv) > 3 and sys.argv[3] else set()
Q = np.arange(2, 97, 2.0)
def Ylin(Lstar): return np.where(Lstar > 8, ((Lstar + 16) / 116) ** 3, Lstar / 903.3)
ORI = {"DSC04869": 8, "_DSC2359": 8, "_XYW0937": 8}   # RAW Orientation tag; embedded previews carry none
OPS = {3: Image.ROTATE_180, 6: Image.ROTATE_270, 8: Image.ROTATE_90}
def load(path, adobe, aspect=None, ori=1):
    im = ImageOps.exif_transpose(Image.open(path)).convert("RGB")
    if ori in OPS: im = im.transpose(OPS[ori])
    if aspect:
        w, h = im.size; tw, th = aspect
        if abs(w / h - tw / th) > 0.02:
            if w / h > tw / th: nw = round(h * tw / th); im = im.crop(((w - nw) // 2, 0, (w - nw) // 2 + nw, h))
            else: nh = round(w * th / tw); im = im.crop((0, (h - nh) // 2, w, (h - nh) // 2 + nh))
    return lab(np.asarray(fit(im, LONG)), adobe=adobe)[..., 0]
data = {}
for s in BODY:
    t = Image.open(f"{SP}/emb/{s}.PreviewImage.jpg"); ori = ORI.get(s, 1); tsz = t.size[::-1] if ori in (6, 8) else t.size
    T = np.percentile(load(f"{SP}/emb/{s}.PreviewImage.jpg", s in ADOBE, ori=ori), Q)
    a = Image.open(f"{DEF}/{s}.jpg"); x = np.log2(np.maximum(Ylin(np.percentile(load(f"{DEF}/{s}.jpg", False, tsz), Q)), 1e-5))
    data[s] = (x, T)
K = np.arange(-11, 2.01, 0.5); nK = len(K)
def basis(x):
    A = np.zeros((len(x), nK)); u = np.clip((x - K[0]) / 0.5, 0, nK - 1 - 1e-9); i = u.astype(int); w = u - i
    A[np.arange(len(x)), i] = 1 - w; A[np.arange(len(x)), i + 1] = w; return A
def pav(y, w):
    y = list(y); w = list(w); blocks = [[y[i], w[i], 1] for i in range(len(y))]; out = []
    for b in blocks:
        out.append(b)
        while len(out) > 1 and out[-2][0] > out[-1][0]:
            b2 = out.pop(); b1 = out.pop(); tw = b1[1] + b2[1]; out.append([(b1[0] * b1[1] + b2[0] * b2[1]) / tw, tw, b1[2] + b2[2]])
    return np.concatenate([[b[0]] * b[2] for b in out])
def fit_f(g):
    A = np.vstack([basis(data[s][0] + g[BODY[s]]) for s in fitset]); y = np.concatenate([data[s][1] for s in fitset])
    D = np.diff(np.eye(nK), 2, axis=0); lam = 0.05
    c = np.linalg.solve(A.T @ A + lam * D.T @ D + 1e-6 * np.eye(nK), A.T @ y)
    cnt = A.sum(0) + 1e-3; c = pav(np.clip(c, 0, 100), cnt); return c
def pred(c, x): return np.interp(x, K, c)
fitset = [s for s in BODY if s not in ADAPTIVE and s not in EXCLUDE_FIT]
bodies = sorted(set(BODY.values())); g = {b: 0.0 for b in bodies}
free = [b for b in bodies if b != "A6400"]
for it in range(25):
    c = fit_f(g)
    for b in free:
        ss = [s for s in fitset if BODY[s] == b]
        if not ss: continue
        gs = np.arange(-3.5, 3.5, 0.02)
        err = [sum(np.sum((pred(c, data[s][0] + v) - data[s][1]) ** 2) for s in ss) for v in gs]; g[b] = float(gs[int(np.argmin(err))])
c = fit_f(g)
def rms(s, gain): return float(np.sqrt(np.mean((pred(c, data[s][0] + gain) - data[s][1]) ** 2)))
def bestgain(s):
    gs = np.arange(-3.5, 3.5, 0.02); e = [rms(s, v) for v in gs]; return float(gs[int(np.argmin(e))]), float(min(e))
res = {"gains_EV_vs_A6400": g, "curve": {"stops": K.tolist(), "Lstar": np.round(c, 2).tolist()}, "images": {}}
print("fit images:", fitset); print("body gains (EV rel. to A6400):", {b: round(v, 2) for b, v in g.items()})
print(f"{'image':9s} {'body':6s} {'adapt':5s} {'rms@body':>8s} {'rms@0':>6s} {'best g':>7s} {'rms@best':>8s}")
for s in BODY:
    bg, be = bestgain(s); r1 = rms(s, g[BODY[s]]); r0 = rms(s, 0.0)
    res["images"][s] = dict(body=BODY[s], adaptive=s in ADAPTIVE, rms_body=round(r1, 2), rms_zero=round(r0, 2), best_gain=round(bg, 2), rms_best=round(be, 2))
    print(f"{s:9s} {BODY[s]:6s} {'ALO/DRO' if s in ADAPTIVE else '':5s} {r1:8.1f} {r0:6.1f} {bg:7.2f} {be:8.1f}")
for grp, name in [(fitset, "fit set"), ([s for s in BODY if s in ADAPTIVE], "adaptive (held out)")]:
    print(f"{name}: mean rms @body-gain {np.mean([res['images'][s]['rms_body'] for s in grp]):.2f}  @zero-gain {np.mean([res['images'][s]['rms_zero'] for s in grp]):.2f}  @best-per-image {np.mean([res['images'][s]['rms_best'] for s in grp]):.2f}")
print("curve L* at stops:", {float(k): round(float(v), 1) for k, v in zip(K, c) if k % 1 == 0})
json.dump(res, open(f"{OUTP}/joint.json", "w"), indent=1)
colr = {"A6400": "tab:blue", "A6700": "tab:purple", "G16": "tab:green", "400D": "tab:orange", "80D": "tab:red"}
fig, ax = plt.subplots(1, 2, figsize=(13, 4.8)); xs = np.linspace(-9, 1, 200)
for s, (x, T) in data.items():
    ax[0].plot(x + g[BODY[s]], T, ms=3, ls="none", color=colr[BODY[s]], alpha=.35 if s not in ADAPTIVE else .5, marker="x" if s in ADAPTIVE else ".")
ax[0].plot(xs, pred(c, xs), "k", lw=2); ax[0].set_xlabel("Arraw linear luminance + body gain (stops)"); ax[0].set_ylabel("camera-preview L*"); ax[0].set_title("Common curve (black); x marks = adaptive, held out")
for b in colr: ax[0].plot([], [], "o", color=colr[b], label=f"{b} ({g.get(b,0):+.2f} EV)")
ax[0].legend(fontsize=8)
for s in BODY: ax[1].plot(Q, pred(c, data[s][0] + g[BODY[s]]) - data[s][1], color=colr[BODY[s]], lw=1, ls="--" if s in ADAPTIVE else "-")
ax[1].axhline(0, color="k", lw=.5); ax[1].set_xlabel("percentile"); ax[1].set_ylabel("fit − camera L*"); ax[1].set_title("Residuals (dashed = adaptive)")
fig.tight_layout(); fig.savefig(f"{OUTP}/joint.png", dpi=105)
