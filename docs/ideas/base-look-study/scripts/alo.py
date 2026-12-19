import numpy as np, load as ld
from load import STEMS, ADOBE, LONG, lab, fit
S = "/tmp/claude-1000/-workspace/87ab87cb-7e47-4c32-b9fc-2c19e8f40db0/scratchpad/out"
ld.ARRAW_DIR = f"{S}/exp13c"          # +1.3 EV, contrast 40, blacks -30, shoulder 25
GROUP = {"DSC03443": "Sony", "DSC04869": "Sony", "_DSC2359": "Sony", "_MG_1870": "400D",
         "IMG_2579": "80D+ALO", "IMG_2801": "80D+ALO", "IMG_2839": "80D+ALO", "IMG_2842": "80D+ALO"}
def prep(r, s):
    im = ld.load(r, s)
    if s == "_DSC2359" and im.size[0] != im.size[1]:
        w, h = im.size; o = (h - w) // 2; im = im.crop((0, o, w, o + w))
    return fit(im, LONG)
P = [25, 50, 75, 90, 95]
print("Arraw(+1.3EV,c40,b-30) - camera, L* at p25/50/75/90/95")
rows = {}
for s in STEMS:
    c = np.percentile(lab(np.asarray(prep("camera", s)), adobe=s in ADOBE)[..., 0], P)
    a = np.percentile(lab(np.asarray(prep("arraw", s)))[..., 0], P)
    rows[s] = a - c; print(f"{s:9s} {GROUP[s]:8s}", np.round(a - c, 1))
for g in ["Sony", "400D", "80D+ALO"]:
    d = np.array([rows[s] for s in STEMS if GROUP[s] == g]); print(f"{g:8s} mean", np.round(d.mean(0), 1), " range", np.round(d.max(0) - d.min(0), 1))
d = np.array([rows[s] for s in STEMS if GROUP[s] != "80D+ALO"]); print("non-ALO (4) range of per-image dev:", np.round(d.max(0) - d.min(0), 1))
