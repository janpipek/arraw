import numpy as np, load as ld
from load import STEMS, ADOBE, LONG, lab, fit
S = "/tmp/claude-1000/-workspace/87ab87cb-7e47-4c32-b9fc-2c19e8f40db0/scratchpad/out"
V = {"shoulder 0": f"{S}/sh0", "shoulder 25": f"{S}/exp13c", "shoulder 50": f"{S}/sh50"}
def prep(r, s):
    im = ld.load(r, s)
    if s == "_DSC2359" and im.size[0] != im.size[1]:
        w, h = im.size; o = (h - w) // 2; im = im.crop((0, o, w, o + w))
    return fit(im, LONG)
P = [90, 95, 98, 99.5]
cam = {s: np.percentile(lab(np.asarray(prep("camera", s)), adobe=s in ADOBE)[..., 0], P) for s in STEMS}
print("per-image Arraw - camera L* at p90/p95/p98/p99.5 ; then mean and worst |dev|")
for k, d in V.items():
    ld.ARRAW_DIR = d; dev = []
    for s in STEMS: dev.append(np.percentile(lab(np.asarray(prep("arraw", s)))[..., 0], P) - cam[s])
    dev = np.array(dev); print(f"{k:12s} mean {np.round(dev.mean(0),1)}  worst|dev| {np.round(np.abs(dev).max(0),1)}  rms {np.round(np.sqrt((dev**2).mean(0)),1)}")
    if k == "shoulder 25": print("   per image p95 dev:", dict(zip(STEMS, np.round(dev[:, 1], 1))))
