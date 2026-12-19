import json, sys, numpy as np
import matplotlib; matplotlib.use("Agg")
import matplotlib.pyplot as plt
from load import *

OUT = sys.argv[1]
import os; os.makedirs(OUT, exist_ok=True)
COL = {"camera": "k", "arraw": "tab:red", "greycard": "tab:blue", "lightcraft": "tab:green", "rapidraw": "tab:orange"}
QS = np.array([1, 5, 10, 25, 50, 75, 90, 95, 99])
NSEC = 12

def prep(r, s):
    im = load(r, s)
    if s == "_DSC2359" and im.size[0] != im.size[1]:  # in-camera square crop; found ~centred
        w, h = im.size; o = (h - w) // 2
        im = im.crop((0, o, w, o + w))
    return fit(im, LONG)

imgs, labs = {}, {}
for s in STEMS:
    for r in RENDERERS:
        im = prep(r, s); imgs[r, s] = im
        labs[r, s] = lab(np.asarray(im), adobe=(r == "camera" and s in ADOBE))

def stats(L):
    l = L[..., 0].ravel(); a, b = L[..., 1].ravel(), L[..., 2].ravel(); c = np.hypot(a, b)
    return dict(p=np.percentile(l, QS), std=l.std(), C=c.mean(), a=a.mean(), b=b.mean(),
                dark=(l < 5).mean(), bright=(l > 97).mean())

st = {k: stats(v) for k, v in labs.items()}

def sector_chroma(L):
    c = np.hypot(L[..., 1], L[..., 2]).ravel(); h = (np.degrees(np.arctan2(L[..., 2], L[..., 1])).ravel()) % 360
    sec = (h // (360 / NSEC)).astype(int); m = c > 8
    mean = np.array([c[(sec == i) & m].mean() if ((sec == i) & m).sum() else np.nan for i in range(NSEC)])
    frac = np.array([((sec == i) & m).mean() for i in range(NSEC)])
    return mean, frac
sc = {k: sector_chroma(v) for k, v in labs.items()}

others = [r for r in RENDERERS if r != "arraw"]
def med_p(s): return np.median([st[r, s]["p"] for r in others], axis=0)
def med_q(s):  # per-percentile median of full 1..99 quantiles
    return np.median([np.percentile(labs[r, s][..., 0], np.arange(1, 100)) for r in others], axis=0)

res = {"per_image": {}, "mean": {}}
for r in RENDERERS:
    res["mean"][r] = dict(
        p=np.mean([st[r, s]["p"] for s in STEMS], axis=0).round(1).tolist(),
        std=round(float(np.mean([st[r, s]["std"] for s in STEMS])), 2),
        C=round(float(np.mean([st[r, s]["C"] for s in STEMS])), 2),
        dark=round(float(np.mean([st[r, s]["dark"] for s in STEMS])) * 100, 2),
        bright=round(float(np.mean([st[r, s]["bright"] for s in STEMS])) * 100, 2))
for s in STEMS:
    res["per_image"][s] = {r: dict(p=st[r, s]["p"].round(1).tolist(), std=round(float(st[r, s]["std"]), 1),
                                   C=round(float(st[r, s]["C"]), 1)) for r in RENDERERS}
print(json.dumps(res["mean"], indent=1))
print("per-image  std / meanC  (camera, arraw, greycard, lightcraft, rapidraw)")
for s in STEMS:
    print(f"{s:10s}", "  ".join(f"{st[r,s]['std']:5.1f}/{st[r,s]['C']:5.1f}" for r in RENDERERS))
print("p50 per image:", {s: [round(float(st[r, s]['p'][4]), 1) for r in RENDERERS] for s in STEMS})

# Arraw vs median-of-others: chroma ratio, std ratio, per image
print("\nArraw/median-of-others  std, C:")
for s in STEMS:
    print(f"{s:10s} std {st['arraw',s]['std']/np.median([st[r,s]['std'] for r in others]):.3f}  C {st['arraw',s]['C']/np.median([st[r,s]['C'] for r in others]):.3f}")
print("Arraw/camera std, C:")
for s in STEMS:
    print(f"{s:10s} std {st['arraw',s]['std']/st['camera',s]['std']:.3f}  C {st['arraw',s]['C']/st['camera',s]['C']:.3f}")

# --- figures
# 1 tone-curve: quantile difference vs median-of-others and vs camera
fig, ax = plt.subplots(1, 2, figsize=(11, 4.2)); q = np.arange(1, 100)
for r in RENDERERS:
    if r == "camera": continue
    d = np.mean([np.percentile(labs[r, s][..., 0], q) - med_q(s) for s in STEMS], axis=0)
    ax[0].plot(q, d, color=COL[r], label=r, lw=2.2 if r == "arraw" else 1.2)
    dc = np.mean([np.percentile(labs[r, s][..., 0], q) - np.percentile(labs["camera", s][..., 0], q) for s in STEMS], axis=0)
    ax[1].plot(q, dc, color=COL[r], label=r, lw=2.2 if r == "arraw" else 1.2)
for a, t in zip(ax, ["vs median of the four others", "vs in-camera JPG"]):
    a.axhline(0, color="gray", lw=.6); a.set_title(f"L* quantile difference {t}"); a.set_xlabel("percentile"); a.set_ylabel("ΔL* (mean of 8 images)"); a.legend(fontsize=8)
fig.tight_layout(); fig.savefig(f"{OUT}/tone_quantiles.png", dpi=110); plt.close(fig)

# 2 histograms
fig, axs = plt.subplots(2, 4, figsize=(16, 6.5))
for a, s in zip(axs.ravel(), STEMS):
    for r in RENDERERS:
        h, e = np.histogram(labs[r, s][..., 0], bins=50, range=(0, 100), density=True)
        a.plot((e[1:] + e[:-1]) / 2, h, color=COL[r], label=r, lw=2.2 if r == "arraw" else 1)
    a.set_title(s); a.set_yticks([])
axs[0, 0].legend(fontsize=7); fig.suptitle("L* histograms"); fig.tight_layout(); fig.savefig(f"{OUT}/histograms.png", dpi=100); plt.close(fig)

# 3 sector chroma ratio
fig, ax = plt.subplots(1, 2, figsize=(12, 4))
names = [f"{int(i*360/NSEC)}°" for i in range(NSEC)]; x = np.arange(NSEC)
hue_rgb = [tuple(np.clip(np.array([np.cos(np.radians(i*30+15)), np.cos(np.radians(i*30+15-120)), np.cos(np.radians(i*30+15+120))])*.5+.5,0,1)) for i in range(NSEC)]
sec_table = {}
for k, (ref, title) in enumerate([("median", "vs median of the four others"), ("camera", "vs in-camera JPG")]):
    for j, r in enumerate(["arraw", "greycard", "lightcraft", "rapidraw"] if ref == "camera" else ["arraw", "camera", "greycard", "lightcraft", "rapidraw"]):
        rat = []
        for s in STEMS:
            base = (np.nanmedian([sc[o, s][0] for o in others], axis=0) if ref == "median" else sc["camera", s][0])
            ok = sc["arraw", s][1] > 0.01
            rat.append(np.where(ok, sc[r, s][0] / base, np.nan))
        m = np.nanmean(np.array(rat), axis=0)
        n = len(ax[k].lines)
        ax[k].plot(x, m, "o-", color=COL[r], label=r, lw=2.2 if r == "arraw" else 1)
        if r == "arraw": sec_table[ref] = m.round(2).tolist()
    ax[k].axhline(1, color="gray", lw=.6); ax[k].set_xticks(x); ax[k].set_xticklabels(names, fontsize=7, rotation=45)
    ax[k].set_title(f"Mean chroma ratio by hue sector {title}"); ax[k].set_xlabel("hue angle (CIELAB h°)"); ax[k].legend(fontsize=7)
fig.tight_layout(); fig.savefig(f"{OUT}/hue_chroma.png", dpi=110); plt.close(fig)
print("\nArraw sector chroma ratio vs others-median:", sec_table["median"])
print("Arraw sector chroma ratio vs camera       :", sec_table["camera"])
print("sector 'content' fraction (arraw, mean over imgs):", np.mean([sc["arraw", s][1] for s in STEMS], axis=0).round(3).tolist())

# 4 contact sheets
for s in STEMS:
    ims = [imgs[r, s] for r in RENDERERS]; h = 360
    ims = [i.resize((round(i.size[0] * h / i.size[1]), h)) for i in ims]
    W = sum(i.size[0] for i in ims); sheet = Image.new("RGB", (W, h)); x0 = 0
    for i in ims: sheet.paste(i, (x0, 0)); x0 += i.size[0]
    sheet.save(f"{OUT}/sheet_{s}.jpg", quality=85)
json.dump(res, open(f"{OUT}/stats.json", "w"), indent=1)
