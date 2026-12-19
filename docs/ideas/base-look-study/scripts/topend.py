"""Top-end quantile tables: Arraw linear-render luminance (gain undone) against camera-preview L*, per shot.

Study section 9, item 1. Each non-adaptive shot is rendered by arraw-cli at several exposures with the filmic shoulder
off (16-bit sRGB TIFF, 1024 px long edge). Quantiles of the linear luminance Y of each render are taken; the gain is
undone in x (x = log2(Y_render) - E); a quantile is valid for a render only if Y_render stays below CLIP (below the
encoding clip, and below the lowest Y of any pixel with a clipped channel, whose Y is too low). For each percentile the highest valid exposure is used
(best precision in the shadows; the overlap between exposures checks that the gain really undoes).

Usage: topend.py RENDER_ROOT EMB_DIR OUT.json   (RENDER_ROOT holds r<E>/<shot>.tif; EMB_DIR holds <shot>.jpg previews)
Run: uv run --with numpy --with pillow --with tifffile python topend.py ...
"""
import json, re, sys, glob, os, numpy as np, tifffile
from PIL import Image, ImageOps
from load import lab, fit, LONG, M_SRGB

ROOT, EMB, OUT = sys.argv[1:4]
CLIP = 0.90          # render luminance above this is treated as clipped / shoulder territory
CAM_CLIP = 98.0      # camera L* at or above this is clipped white: not usable as a target
ADOBE = {"_DSC2359", "_MG_1870", "_XYZ9799", "_XYW0937", "_XYW1192", "_A671547"}   # preview is Adobe RGB (interop R03)
ORI = {"DSC04869": 8, "_DSC2359": 8, "_XYW0937": 8}     # RAW Orientation tag; embedded previews carry none
BODY = {"DSC03443": "A6400", "DSC04869": "A6400", "_DSC2359": "A6400", "_XYZ9799": "A6400", "_XYW0937": "A6400",
        "_XYW1192": "A6400", "_A671547": "A6700", "IMG_0770": "G16", "IMG_3456": "G16", "IMG_5608": "G16", "_MG_1870": "400D"}
PRIMARY = {"A6400", "A6700"}
# Not rendered, with reasons: adaptive tone (Sony DRO Auto) _A670006, _A670490; (Canon ALO) IMG_2579/2801/2839/2842.
P = np.array([0.1, 0.2, 0.5] + list(range(1, 100)) + [99.5, 99.8, 99.9])
OPS = {3: Image.ROTATE_180, 6: Image.ROTATE_270, 8: Image.ROTATE_90}

def srgb_lin(a): return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)

def camera_L(path, adobe, ori, aspect):
    im = ImageOps.exif_transpose(Image.open(path)).convert("RGB")
    if ori in OPS: im = im.transpose(OPS[ori])
    return lab(np.asarray(fit(im, LONG)), adobe=adobe)[..., 0]

def render_Y(path, aspect):
    a = tifffile.imread(path).astype(np.float64)[..., :3] / 65535.0
    h, w = a.shape[:2]; tw, th = aspect
    if abs(w / h - tw / th) > 0.02:       # centre-crop to the preview's aspect
        if w / h > tw / th: nw = round(h * tw / th); a = a[:, (w - nw) // 2:(w - nw) // 2 + nw]
        else: nh = round(w * th / tw); a = a[(h - nh) // 2:(h - nh) // 2 + nh]
    lin = srgb_lin(a); Y = lin @ M_SRGB[1]    # Y of linear sRGB
    clipped = lin.max(axis=-1) >= 0.99        # a clipped channel makes Y of that pixel too low
    return Y, (Y[clipped].min() if clipped.any() else np.inf)

exps = sorted(int(re.search(r"r(-?\d+)$", d).group(1)) for d in glob.glob(f"{ROOT}/r*") if re.search(r"r-?\d+$", d))
shots = {}
for s, body in BODY.items():
    ori = ORI.get(s, 1); pim = Image.open(f"{EMB}/{s}.jpg"); psz = pim.size[::-1] if ori in (6, 8) else pim.size
    L = camera_L(f"{EMB}/{s}.jpg", s in ADOBE, ori, psz); T = np.percentile(L, P)
    per = {}; ymin = {}
    for E in exps:
        f = f"{ROOT}/r{E}/{s}.tif"
        if os.path.exists(f): Y, ymc = render_Y(f, psz); per[E] = np.percentile(Y, P); ymin[E] = ymc
    rows = []; overlap = []
    for i, p in enumerate(P):
        valid = [E for E in per if per[E][i] < CLIP and per[E][i] > 1e-5 and per[E][i] < ymin[E]]
        if not valid: continue
        E = max(valid); y = per[E][i] / 2 ** E
        if len(valid) > 1: overlap.append(max(abs(np.log2(per[e][i] / 2 ** e) - np.log2(y)) for e in valid))
        rows.append(dict(pct=float(p), x_stops=round(float(np.log2(y)), 4), Y_default=round(float(y), 6), Lstar=round(float(T[i]), 2),
                         exposure_used=E, camera_clipped=bool(T[i] >= CAM_CLIP)))
    use = [r for r in rows if not r["camera_clipped"]]
    shots[s] = dict(body=body, group="primary" if body in PRIMARY else "other", adaptive=False, preview_size=list(psz),
                    adobe_rgb_preview=s in ADOBE, x_max_usable=max(r["x_stops"] for r in use), x_max_any=max(r["x_stops"] for r in rows),
                    pct_max_usable=max(r["pct"] for r in use), max_gain_mismatch_stops=round(float(max(overlap)) if overlap else 0, 4), rows=rows)
    print(f"{s:9s} {body:6s} x_max usable {shots[s]['x_max_usable']:+.2f} (p{shots[s]['pct_max_usable']}), any {shots[s]['x_max_any']:+.2f}, "
          f"camera L* at p99 {T[list(P).index(99)]:.1f}, overlap mismatch {shots[s]['max_gain_mismatch_stops']:.3f} st")
json.dump(dict(note="Arraw linear-render luminance (gain undone, stops = log2 Y, Y=1 is sensor white at default exposure) against camera-preview L*, "
               "per shot; filmic shoulder off; non-adaptive shots only", clip=CLIP, camera_clip_Lstar=CAM_CLIP, exposures=exps, shots=shots),
          open(OUT, "w"), indent=1)
