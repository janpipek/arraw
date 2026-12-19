"""Highlight-region check of Filmic Highlights (0/25/50) vs camera JPG.

Region = pixels whose RAW is within 1 stop of clip (any photosite of a 2x2 block >= 0.5 of
black-subtracted full scale). Renders: arraw-cli export --no-sidecar --exposure 1.3 --contrast 40
--blacks -30 --filmic-highlights {0,25,50}. Run: uv run --with numpy --with pillow --with rawpy
python highlights.py <render_root> (containing r0 r25 r50).
"""
import sys, json, numpy as np, rawpy
from PIL import Image, ImageOps
sys.path.insert(0, "."); from load import lab
from scipy.ndimage import uniform_filter
R = sys.argv[1]; S = "/workspace/samples/"
OUT = "/workspace/docs/ideas/base-look-study/"
FILES = {"XYW02519": "", "XYW02872": "", "DSC04869": "curve_check/", "_A670006": "curve_check/",
         "_A671547": "curve_check/", "_XYZ9799": "curve_check/", "_XYW1192": "curve_check/"}
LONG = 1600
def small(im):
    k = LONG / max(im.size); return im.resize((round(im.size[0]*k), round(im.size[1]*k)), Image.BOX)
def mask_for(f, size):
    r = rawpy.imread(f); a = r.raw_image_visible.astype(np.float32)
    a = (a - np.mean(r.black_level_per_channel)) / (r.white_level - np.mean(r.black_level_per_channel))
    h, w = a.shape; a = a[:h//2*2, :w//2*2]
    m = np.maximum.reduce([a[0::2,0::2], a[0::2,1::2], a[1::2,0::2], a[1::2,1::2]]) >= 0.5
    fl = r.sizes.flip; m = {0: m, 3: m[::-1, ::-1], 5: np.rot90(m, 1), 6: np.rot90(m, -1)}.get(fl, m)
    im = Image.fromarray((m*255).astype(np.uint8)).resize(size, Image.BOX)
    return np.asarray(im) > 127
def stats(rgb, L, mask):
    c = rgb[mask].astype(np.float32); lab_ = lab(rgb)
    std = np.sqrt(np.maximum(uniform_filter(L*L, 7) - uniform_filter(L, 7)**2, 0))
    # region interior, so that texture is not measured against the region edge
    return {"white_frac": float((c.min(1) >= 250).mean()), "any_frac": float((c.max(1) >= 250).mean()),
            "R": float((c[:,0] >= 250).mean()), "G": float((c[:,1] >= 250).mean()), "B": float((c[:,2] >= 250).mean()),
            "L": float(lab_[...,0][mask].mean()), "C": float(np.hypot(lab_[...,1], lab_[...,2])[mask].mean()),
            "std": float(std[mask].mean())}
res = {}
for s, d in FILES.items():
    ims = {v: small(ImageOps.exif_transpose(Image.open(f"{R}/r{v}/{s}.png")).convert("RGB")) for v in (0, 25, 50)}
    size = ims[25].size; m = mask_for(f"{S}{d}{s}.ARW", size)
    cam = None
    try: cam = ImageOps.exif_transpose(Image.open(f"{S}{d}{s}.JPG")).convert("RGB").resize(size, Image.BOX)
    except FileNotFoundError: pass
    res[s] = {"region_frac": float(m.mean()), "n": int(m.sum())}
    cols = {str(v): ims[v] for v in ims}
    if cam: cols["cam"] = cam
    for k, im in cols.items():
        rgb = np.asarray(im); L = lab(rgb)[..., 0]
        res[s][k] = stats(rgb, L, m)
    # crop: 400x400 window with the most region pixels
    k = 400; ii = uniform_filter(m.astype(np.float32), k)
    cy, cx = np.unravel_index(np.argmax(ii[k//2:-k//2, k//2:-k//2]), (m.shape[0]-k, m.shape[1]-k))
    box = (cx, cy, cx+k, cy+k)
    tiles = [im.crop(box) for im in cols.values()]
    mk = Image.fromarray((m*255).astype(np.uint8)).convert("RGB").crop(box)
    sheet = Image.new("RGB", (k*(len(tiles)+0), k), "white")
    for i, t in enumerate(tiles): sheet.paste(t, (i*k, 0))
    sheet.save(f"{OUT}figures/highlights_{s}.png")
    print(s, "crop order:", list(cols), flush=True)
json.dump(res, open(f"{OUT}data/highlights.json", "w"), indent=1)
print(f"{'img':10s} reg%  | white% 0/25/50/cam | anyclip% | L* | C* | std")
for s, r in res.items():
    ks = [k for k in ("0","25","50","cam") if k in r]
    f = lambda key, sc=1, p=1: "/".join(f"{r[k][key]*sc:.{p}f}" for k in ks)
    print(f"{s:10s} {r['region_frac']*100:5.2f} | {f('white_frac',100)} | {f('any_frac',100)} | R {f('R',100,0)} G {f('G',100,0)} B {f('B',100,0)} | L {f('L')} | C {f('C')} | std {f('std',1,2)}")
