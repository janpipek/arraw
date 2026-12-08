"""Recover each renderer's effective tone curve: output L* vs scene-linear Y (from Arraw's linear render), by quantile matching."""
import sys, numpy as np
import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
from load import *
sys.argv += [""]
def prep(r, s):
    im = load(r, s)
    if s == "_DSC2359" and im.size[0] != im.size[1]:
        w, h = im.size; o = (h - w) // 2; im = im.crop((0, o, w, o + w))
    return fit(im, LONG)
Q = np.linspace(0.2, 99.8, 400)
COL = {"camera": "k", "greycard": "tab:blue", "lightcraft": "tab:green", "rapidraw": "tab:orange", "arraw": "tab:red"}
curves = {r: [] for r in RENDERERS}
for s in STEMS:
    L = {r: lab(np.asarray(prep(r, s)), adobe=(r == "camera" and s in ADOBE))[..., 0].ravel() for r in RENDERERS}
    lq = {r: np.percentile(L[r], Q) for r in RENDERERS}
    Y = ((lq["arraw"] + 16) / 116) ** 3          # arraw ≈ linear scene luminance (relative)
    x = np.log2(np.maximum(Y, 1e-4))
    for r in RENDERERS: curves[r].append((x, lq[r]))
grid = np.arange(-8, 0.01, 0.5)
fig, ax = plt.subplots(1, 2, figsize=(13, 4.6))
med = {}
for r in RENDERERS:
    ys = np.array([np.interp(grid, x, y, left=np.nan, right=np.nan) for x, y in curves[r]])
    ok = np.isfinite(ys).sum(0) >= 5
    m = np.where(ok, np.nanmedian(np.where(np.isfinite(ys), ys, np.nan), axis=0), np.nan); med[r] = m
    ax[0].plot(grid, m, "-", color=COL[r], label=r, lw=2.2 if r == "arraw" else 1.4)
    if r != "arraw":
        sl = np.gradient(m, grid); ax[1].plot(grid, sl, color=COL[r], label=r)
ax[0].set_xlabel("scene-linear luminance (stops rel. to Arraw max, log2 Y)"); ax[0].set_ylabel("output L*"); ax[0].legend(); ax[0].set_title("Effective tone curve (median of 8 images)")
ax[1].set_xlabel("stops"); ax[1].set_ylabel("slope  dL*/stop"); ax[1].set_title("Slope: knees show as steps"); ax[1].legend()
fig.tight_layout(); fig.savefig("/tmp/claude-1000/-workspace/87ab87cb-7e47-4c32-b9fc-2c19e8f40db0/scratchpad/out/effective_curves_exp13.png", dpi=105)
print("stops  " + "  ".join(f"{r[:6]:>6}" for r in RENDERERS))
for i, g in enumerate(grid): print(f"{g:5.1f}  " + "  ".join(f"{med[r][i]:6.1f}" for r in RENDERERS))
for r in RENDERERS:
    sl = np.gradient(med[r], grid); k = np.nanargmin(np.diff(sl)); print(r, "steepest slope drop near", grid[k+1], "stops; slopes", np.round(sl[[4,8,10,12,14,16]],1))
