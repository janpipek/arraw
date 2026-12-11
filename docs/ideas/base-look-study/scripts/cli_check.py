"""End-to-end check of a candidate Base Look through arraw-cli, against the camera previews (ADR 060 section 4, step 4 proxy).

Until the look is in the catalogue, a render with `--exposure b --tone-curve-luma <points>` stands in for it: with every
Basic Tone slider at 0 the luma curve (luminance ratio, perceptual coordinate, slope one above 1, before the shoulder)
gives the same pixels as the base curve at position b1. Render each Sony shot with
  arraw-cli export --no-sidecar --device cpu --format tiff --bit-depth 16 --resize 1024 --exposure B --tone-curve-luma PTS
and pass the render directory per candidate.

Usage: cli_check.py EMB_DIR OUT.json NAME=RENDER_DIR [NAME=RENDER_DIR ...]
Run  : uv run --with numpy --with pillow --with tifffile python cli_check.py ...
"""
import json, sys, numpy as np, tifffile, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from PIL import Image, ImageOps
from load import lab, fit, LONG, M_SRGB

EMB, OUT = sys.argv[1:3]
CANDS = dict(a.split("=", 1) for a in sys.argv[3:])
ADOBE = {"_DSC2359", "_XYZ9799", "_XYW0937", "_XYW1192", "_A671547"}     # as topend.py
ORI = {"DSC04869": 8, "_DSC2359": 8, "_XYW0937": 8}; OPS = {3: Image.ROTATE_180, 6: Image.ROTATE_270, 8: Image.ROTATE_90}
SHOTS = {"DSC03443": "A6400", "DSC04869": "A6400", "_DSC2359": "A6400", "_XYZ9799": "A6400", "_XYW0937": "A6400",
         "_XYW1192": "A6400", "_A671547": "A6700"}
P = np.arange(1, 100); SHOW = (1, 5, 10, 25, 50, 75, 90, 95, 99)

def lstar(Y): Y = np.clip(Y, 0, 1); return np.where(Y > 216 / 24389, 116 * np.cbrt(Y) - 16, Y * 24389 / 27)

out = {}
for cand, rdir in CANDS.items():
    res = {}
    for s in SHOTS:
        im = ImageOps.exif_transpose(Image.open(f"{EMB}/{s}.jpg")).convert("RGB")
        if ORI.get(s, 1) in OPS: im = im.transpose(OPS[ORI[s]])
        tw, th = im.size
        T = np.percentile(lab(np.asarray(fit(im, LONG)), adobe=s in ADOBE)[..., 0], P)
        a = tifffile.imread(f"{rdir}/{s}.tif").astype(np.float64)[..., :3] / 65535
        h, w = a.shape[:2]
        if abs(w / h - tw / th) > 0.02:          # centre-crop to the preview's aspect, as topend.py
            if w / h > tw / th: nw = round(h * tw / th); a = a[:, (w - nw) // 2:(w - nw) // 2 + nw]
            else: nh = round(w * th / tw); a = a[(h - nh) // 2:(h - nh) // 2 + nh]
        lin = np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)
        dev = np.percentile(lstar(lin @ M_SRGB[1]), P) - T; ok = T < 98
        res[s] = dict(rms=float(np.sqrt(np.mean(dev[ok] ** 2))), bias=float(dev[ok].mean()), dev=dev, ok=ok)
    o = {}
    for body in ("A6400", "A6700"):
        ss = [s for s in SHOTS if SHOTS[s] == body]; allv = np.concatenate([res[s]["dev"][res[s]["ok"]] for s in ss])
        o[body] = dict(rms=round(float(np.sqrt(np.mean(allv ** 2))), 2), bias=round(float(allv.mean()), 2),
                       dev_by_pct={str(p): round(float(np.mean([res[s]["dev"][p - 1] for s in ss if res[s]["ok"][p - 1]])), 2) for p in SHOW},
                       per_shot_rms={s: round(res[s]["rms"], 2) for s in ss})
    out[cand] = o
    print(cand, {b: (v["rms"], v["bias"]) for b, v in o.items()}, "A6400", o["A6400"]["dev_by_pct"], "A6700", o["A6700"]["dev_by_pct"])
json.dump(out, open(OUT, "w"), indent=1)
