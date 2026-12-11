"""Highlight-region check of Filmic Highlights 0/25/50/100 under the Standard proxy (b 1.83 + S3c luma curve).

Same region and metrics as highlights.py, plus mean a*, b* of the region, the share of region pixels
with one or two channels clipped (the hue-shift case), and the mean |dL*| outside the region against
shoulder 25. Renders: arraw-cli export --no-sidecar --device cpu --format png --exposure 1.83
--tone-curve-luma "0,0;0.3,0.165;0.6,0.512;1,0.912" --filmic-highlights {0,25,50,100} into ROOT/r{0,25,50,100}.
Run: uv run --with numpy --with pillow --with rawpy --with scipy python highlights_standard.py ROOT
"""
import sys, json, os, numpy as np, rawpy
sys.path.insert(0, "/workspace/docs/ideas/base-look-study/scripts")
from load import lab
from PIL import Image, ImageOps
from scipy.ndimage import uniform_filter

R = sys.argv[1]; OUT = "/workspace/docs/ideas/base-look-study"
S = "/workspace/samples/"
FILES = {"XYW02519": "", "XYW02872": "", "DSC04869": "curve_check/", "_A670006": "curve_check/",
         "_A671547": "curve_check/", "_XYZ9799": "curve_check/", "_XYW1192": "curve_check/"}
V = tuple(int(x) for x in os.environ.get("HLV", "0,25,50,100").split(","))
LONG = 1600


def small(im):
    k = LONG / max(im.size)
    return im.resize((round(im.size[0] * k), round(im.size[1] * k)), Image.BOX)


def mask_for(f, size):
    r = rawpy.imread(f)
    a = r.raw_image_visible.astype(np.float32)
    bl = np.mean(r.black_level_per_channel)
    a = (a - bl) / (r.white_level - bl)
    h, w = a.shape
    a = a[:h // 2 * 2, :w // 2 * 2]
    m = np.maximum.reduce([a[0::2, 0::2], a[0::2, 1::2], a[1::2, 0::2], a[1::2, 1::2]]) >= 0.5
    m = {0: m, 3: m[::-1, ::-1], 5: np.rot90(m, 1), 6: np.rot90(m, -1)}.get(r.sizes.flip, m)
    return np.asarray(Image.fromarray((m * 255).astype(np.uint8)).resize(size, Image.BOX)) > 127


res = {}
for s, d in FILES.items():
    ims = {v: small(ImageOps.exif_transpose(Image.open(f"{R}/r{v}/{s}.png")).convert("RGB")) for v in V}
    size = ims[25].size
    m = mask_for(f"{S}{d}{s}.ARW", size)
    labs = {v: lab(np.asarray(ims[v])) for v in V}
    res[s] = {"region_frac": float(m.mean())}
    for v in V:
        rgb = np.asarray(ims[v]); c = rgb[m].astype(np.float32); L = labs[v][..., 0]
        std = np.sqrt(np.maximum(uniform_filter(L * L, 7) - uniform_filter(L, 7) ** 2, 0))
        nclip = (c >= 250).sum(1)
        res[s][str(v)] = {
            "white": float((nclip == 3).mean()), "partial": float(((nclip == 1) | (nclip == 2)).mean()),
            "L": float(L[m].mean()), "a": float(labs[v][..., 1][m].mean()), "b": float(labs[v][..., 2][m].mean()),
            "C": float(np.hypot(labs[v][..., 1], labs[v][..., 2])[m].mean()), "std": float(std[m].mean()),
            "dL_out_vs25": float(np.abs(L - labs[25][..., 0])[~m].mean()),
            "p99_L_all": float(np.percentile(L, 99)), "white_all": float((rgb.min(2) >= 250).mean())}
    k = 400
    ii = uniform_filter(m.astype(np.float32), k)
    cy, cx = np.unravel_index(np.argmax(ii[k // 2:-k // 2, k // 2:-k // 2]), (m.shape[0] - k, m.shape[1] - k))
    box = (cx, cy, cx + k, cy + k)
    sheet = Image.new("RGB", (k * len(V), k), "white")
    for i, v in enumerate(V):
        sheet.paste(ims[v].crop(box), (i * k, 0))
    sheet.save(f"{OUT}/figures/highlights_standard_{s}.png")
json.dump(res, open(f"{OUT}/data/highlights_standard.json", "w"), indent=1)
print("img        reg% | white% 0/25/50/100 | partial% | L* | a* | b* | C* | std | dL* outside vs 25 | img white%")
for s, r in res.items():
    f = lambda key, sc=1, p=1: "/".join(f"{r[str(v)][key] * sc:.{p}f}" for v in V)
    print(f"{s:10s} {r['region_frac'] * 100:5.2f} | {f('white', 100)} | {f('partial', 100)} | {f('L')} | {f('a')} | {f('b')} | "
          f"{f('C')} | {f('std', 1, 2)} | {f('dL_out_vs25', 1, 2)} | {f('white_all', 100, 2)}")
