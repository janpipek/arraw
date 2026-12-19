"""Each renderer's L* as a function of the in-camera JPG's L* (quantile matched per image), median over images."""
import os, numpy as np
import matplotlib; matplotlib.use("Agg"); import matplotlib.pyplot as plt
import load as ld
from load import STEMS, ADOBE, LONG, lab, fit, Image
S = "/tmp/claude-1000/-workspace/87ab87cb-7e47-4c32-b9fc-2c19e8f40db0/scratchpad/out"
VARIANTS = {"arraw 0.5.0": f"{S}/arraw-0.5.0", "arraw +1.3EV": f"{S}/exp13", "arraw +1.3EV c40 b-30": f"{S}/exp13c"}
def prep(r, s):
    im = ld.load(r, s)
    if s == "_DSC2359" and im.size[0] != im.size[1]:
        w, h = im.size; o = (h - w) // 2; im = im.crop((0, o, w, o + w))
    return fit(im, LONG)
Q = np.linspace(0.2, 99.8, 400); grid = np.arange(5, 91, 5)
cols = {"greycard": "tab:blue", "lightcraft": "tab:green", "rapidraw": "tab:orange", "arraw 0.5.0": "tab:red", "arraw +1.3EV": "salmon", "arraw +1.3EV c40 b-30": "darkred"}
cache = {s: np.percentile(lab(np.asarray(prep("camera", s)), adobe=s in ADOBE)[..., 0], Q) for s in STEMS}
rows = {}
for name in list(cols):
    ys = []
    for s in STEMS:
        if name.startswith("arraw"):
            ld.ARRAW_DIR = VARIANTS[name]; r = "arraw"
        else: r = name
        L = lab(np.asarray(prep(r, s)))[..., 0]; y = np.percentile(L, Q)
        ys.append(np.interp(grid, cache[s], y, left=np.nan, right=np.nan) - grid)
    ys = np.array(ys); n = np.isfinite(ys).sum(0)
    rows[name] = (np.where(n >= 5, np.nanmedian(ys, 0), np.nan), n)
fig, ax = plt.subplots(figsize=(7.5, 4.6))
for k, (m, n) in rows.items(): ax.plot(grid, m, color=cols[k], label=k, lw=2.2 if k == "arraw 0.5.0" else 1.4)
ax.axhline(0, color="k", lw=.6); ax.set_xlabel("in-camera JPG L*"); ax.set_ylabel("renderer L* − camera L*"); ax.legend(fontsize=8); ax.set_title("Deviation from the in-camera tone curve (median of 8)")
fig.tight_layout(); fig.savefig(f"{S}/vs_camera.png", dpi=105)
print("camL*  " + "  ".join(f"{k[:11]:>11}" for k in rows))
for i, g in enumerate(grid): print(f"{g:5d}  " + "  ".join(f"{rows[k][0][i]:11.1f}" for k in rows) + f"   n={rows['greycard'][1][i]}")
