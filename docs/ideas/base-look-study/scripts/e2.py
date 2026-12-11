"""E2 (ADR 060 section 2d): chroma ratio per hue sector of the Standard Base Look against the camera preview.

The Linear render (arraw-cli, shoulder off, exposure 0, 16-bit sRGB TIFF, 1024 px) is decoded to linear sRGB, then the
look is applied as ADR 060 2(b1) / finalfit.py: baselineEv b = 1.83, Arraw FC table through the points
(0,0)(0.3,0.165)(0.6,0.512)(1,0.912), slope 1 above 1, applied to luminance with the colour carried by the luminance
ratio, then the shoulder (knee 0.875, strength 25), then clip to the display range.  Chroma (CIELAB C*ab and Oklab C) of
the result is compared with the camera preview pixel by pixel (both box-reduced to 256 px long), sectors by the camera hue.

Usage: e2.py RENDER_DIR(r0) EMB_DIR OUT.json         Run: uv run --with numpy --with scipy --with pillow --with tifffile python e2.py ...
"""
import json, os, sys, numpy as np, tifffile
from scipy import ndimage, optimize
from PIL import Image, ImageOps
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import finalfit_lib as F      # noqa  (curve path mirror, split from finalfit.py to avoid its fitting run)

R0, EMB, OUT = sys.argv[1:4]
B = 1.83; PTS = [(0, 0), (0.3, 0.165), (0.6, 0.512), (1, 0.912)]
BODY = {"DSC03443": "A6400", "DSC04869": "A6400", "_DSC2359": "A6400", "_XYZ9799": "A6400", "_XYW0937": "A6400",
        "_XYW1192": "A6400", "_A671547": "A6700", "IMG_0770": "G16", "IMG_3456": "G16", "IMG_5608": "G16", "_MG_1870": "400D"}
ADOBE = {"_DSC2359", "_MG_1870", "_XYZ9799", "_XYW0937", "_XYW1192", "_A671547"}
ORI = {"DSC04869": 8, "_DSC2359": 8, "_XYW0937": 8}; OPS = {3: Image.ROTATE_180, 6: Image.ROTATE_270, 8: Image.ROTATE_90}
SMALL = 256; CMIN = 10.0; LMIN, LMAX = 15.0, 90.0
M_SRGB = F.M_SRGB; M_ADOBE = F.M_ADOBE
SECT = 12; NAMES = ["red-pink 0", "red-orange 30", "skin/orange 60", "yellow 90", "yellow-green 120", "green 150",
                    "green-cyan 180", "cyan 210", "azure 240", "blue 270", "violet 300", "magenta 330"]

def box(a, k):
    h, w = a.shape[:2]; k = max(1, k); h2, w2 = h // k * k, w // k * k
    return a[:h2, :w2].reshape(h2 // k, k, w2 // k, k, -1).mean((1, 3))

def to_xyz(lin, adobe): return lin @ (M_ADOBE if adobe else M_SRGB).T / F.WHITE
def lab_of(xyz):
    f = np.where(xyz > 216 / 24389, np.cbrt(xyz), (24389 / 27 * xyz + 16) / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)
def oklab_C(xyz):
    X, Y, Z = (xyz * F.WHITE[None, None, :])[..., 0], (xyz * F.WHITE)[..., 1], (xyz * F.WHITE)[..., 2]
    l = np.cbrt(0.8189330101 * X + 0.3618667424 * Y - 0.1288597137 * Z)
    m = np.cbrt(0.0329845436 * X + 0.9293118715 * Y + 0.0361456387 * Z)
    s = np.cbrt(0.0482003018 * X + 0.2643662691 * Y + 0.6338517070 * Z)
    a = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s
    b = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s
    return np.hypot(a, b)
def dec(a): return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)

curve = F.points_curve(PTS)
def look(lin):
    Y = np.maximum(lin @ M_SRGB[1], 1e-9)
    q = np.maximum(curve((2.0 ** B * Y) ** (1 / 2.2)), 0)
    Yo = F.shoulder(q ** 2.2)
    return np.clip(lin * (Yo / Y)[..., None], 0, 1)

res = {}
for s, body in BODY.items():
    ad = s in ADOBE; ori = ORI.get(s, 1)
    pim = ImageOps.exif_transpose(Image.open(f"{EMB}/{s}.jpg")).convert("RGB")
    if ori in OPS: pim = pim.transpose(OPS[ori])
    tw, th = pim.size
    a = tifffile.imread(f"{R0}/{s}.tif").astype(np.float64)[..., :3] / 65535
    h, w = a.shape[:2]
    if abs(w / h - tw / th) > 0.02:
        if w / h > tw / th: nw = round(h * tw / th); a = a[:, (w - nw) // 2:(w - nw) // 2 + nw]
        else: nh = round(w * th / tw); a = a[(h - nh) // 2:(h - nh) // 2 + nh]
    pim = pim.resize((a.shape[1], a.shape[0]), Image.BOX)
    cam = np.asarray(pim, float) / 255
    k = max(a.shape[:2]) // SMALL
    camlin = box(dec(cam) if not ad else cam ** 2.19921875, k); rl = box(dec(a), k)
    out = look(rl)                                  # sRGB primaries, linear, display clipped
    # register the preview onto the render (the crops differ by a little scale and shift): maximise the correlation of L*
    Lr0 = lab_of(to_xyz(out, False))[..., 0]; Lc0 = lab_of(to_xyz(camlin, ad))[..., 0]
    hh, ww = Lr0.shape
    def warp(img, p, order=1):
        sc, dx, dy = p; cy, cx = (hh - 1) / 2, (ww - 1) / 2
        yy, xx = np.mgrid[0:hh, 0:ww]
        return ndimage.map_coordinates(img, [cy + (yy - cy) / sc + dy, cx + (xx - cx) / sc + dx], order=order, mode="nearest")
    def cost(p):
        w = warp(Lc0, p); m = slice(8, -8)
        return -np.corrcoef(w[m, m].ravel(), Lr0[m, m].ravel())[0, 1]
    best = min((optimize.minimize(cost, p0, method="Nelder-Mead", options=dict(xatol=1e-3, fatol=1e-6)) for p0 in
                [(1, 0, 0), (1.03, 0, 0), (0.97, 0, 0), (1.06, 0, 0)]), key=lambda r: r.fun)
    P0 = best.x; camlin = np.stack([warp(camlin[..., i], P0) for i in range(3)], -1)
    reg = dict(scale=float(P0[0]), dx=float(P0[1]), dy=float(P0[2]), corr_before=float(-cost((1, 0, 0))), corr_after=float(-best.fun))
    print("  registration", {k: round(v, 3) for k, v in reg.items()})
    Lc = lab_of(to_xyz(camlin, ad)); Lr = lab_of(to_xyz(out, False))
    Cc = np.hypot(Lc[..., 1], Lc[..., 2]); Cr = np.hypot(Lr[..., 1], Lr[..., 2])
    Oc = oklab_C(to_xyz(camlin, ad)); Or = oklab_C(to_xyz(out, False))
    hc = np.degrees(np.arctan2(Lc[..., 2], Lc[..., 1])) % 360; hr = np.degrees(np.arctan2(Lr[..., 2], Lr[..., 1])) % 360
    dh = (hr - hc + 180) % 360 - 180
    def sectors(Lc_, Lr_, Cc_, Cr_, Oc_, Or_, bycam=True):
        hc_ = np.degrees(np.arctan2(Lc_[..., 2], Lc_[..., 1])) % 360; hr_ = np.degrees(np.arctan2(Lr_[..., 2], Lr_[..., 1])) % 360
        ref, hs = (Cc_, hc_) if bycam else (Cr_, hr_); Lref = (Lc_ if bycam else Lr_)[..., 0]
        ok_ = (ref > CMIN) & (Lref > LMIN) & (Lref < LMAX); sec_ = (np.floor(((hs + 15) % 360) / 30)).astype(int)
        dh_ = (hr_ - hc_ + 180) % 360 - 180; rows_ = []
        for i in range(SECT):
            m = ok_ & (sec_ == i); n = int(m.sum())
            rows_.append(dict(n=n, sumC_cam=float(Cc_[m].sum()), sumC_ren=float(Cr_[m].sum()), sumO_cam=float(Oc_[m].sum()), sumO_ren=float(Or_[m].sum()),
                              dh=float(np.mean(dh_[m])) if n else None, dL=float(np.mean(Lr_[..., 0][m] - Lc_[..., 0][m])) if n else None))
        return rows_, ok_
    rows, ok = sectors(Lc, Lr, Cc, Cr, Oc, Or)                        # primary: sector and mask from the camera
    rows_r, _ = sectors(Lc, Lr, Cc, Cr, Oc, Or, bycam=False)          # check: sector and mask from the render
    cx = np.clip(camlin @ np.linalg.inv(M_SRGB).T @ M_SRGB.T if False else (to_xyz(camlin, ad) * F.WHITE) @ np.linalg.inv(M_SRGB).T, 0, 1)
    Lcx = lab_of(to_xyz(cx, False)); Ccx = np.hypot(Lcx[..., 1], Lcx[..., 2]); Ocx = oklab_C(to_xyz(cx, False))
    rows_x, _ = sectors(Lcx, Lr, Ccx, Cr, Ocx, Or)                    # check: camera clipped to sRGB first
    clipfrac = float(((camlin @ np.eye(3)).max(-1) > 1).mean())
    La = (Lc[..., 0] > LMIN) & (Lc[..., 0] < LMAX)
    allr = dict(mean_C_cam=float(Cc[La].mean()), mean_C_ren=float(Cr[La].mean()), ratio=float(Cr[La].sum() / Cc[La].sum()), share_Ccam_lt10=float((Cc[La] <= CMIN).mean()))
    res[s] = dict(all_pixels=allr, registration=reg, body=body, n_all=int(ok.size), n_ok=int(ok.sum()), sectors=rows, sectors_byrender=rows_r, sectors_camsrgb=rows_x,
                  lum_rms=float(np.sqrt(np.mean((Lr[..., 0] - Lc[..., 0]) ** 2))),
                  corr=float(np.corrcoef(Lr[..., 0].ravel(), Lc[..., 0].ravel())[0, 1]))
    print("  all pixels L* 15-90:", {k: round(v, 3) for k, v in allr.items()})
    print(s, body, "eligible %.1f%%" % (100 * ok.mean()), "L* rms %.2f corr %.3f" % (res[s]["lum_rms"], res[s]["corr"]))

def pool(shots, key='sectors'):
    out = []
    tot = sum(r["n"] for s in shots for r in res[s][key])
    for i in range(SECT):
        n = sum(res[s][key][i]["n"] for s in shots)
        sc = sum(res[s][key][i]["sumC_cam"] for s in shots); sr = sum(res[s][key][i]["sumC_ren"] for s in shots)
        oc = sum(res[s][key][i]["sumO_cam"] for s in shots); orr = sum(res[s][key][i]["sumO_ren"] for s in shots)
        per = [res[s][key][i]["sumC_ren"] / res[s][key][i]["sumC_cam"] for s in shots if res[s][key][i]["n"] >= 50]
        dh = [(res[s][key][i]["dh"], res[s][key][i]["n"]) for s in shots if res[s][key][i]["n"]]
        out.append(dict(sector=NAMES[i], n=n, share=n / tot if tot else 0, shots=len(per), ratio_Cab=sr / sc if sc else None,
                        ratio_oklab=orr / oc if oc else None, per_shot_range=[min(per), max(per)] if per else None,
                        mean_dh_deg=sum(d * w for d, w in dh) / sum(w for _, w in dh) if dh else None))
    return out
groups = {"A6400": [s for s in BODY if BODY[s] == "A6400"], "A6700": ["_A671547"], "A6400+A6700": [s for s in BODY if BODY[s] in ("A6400", "A6700")],
          "A6400 Neutral style": ["DSC03443", "DSC04869", "_DSC2359"], "A6400 Standard style": ["_XYW0937", "_XYZ9799", "_XYW1192"],
          "G16": [s for s in BODY if BODY[s] == "G16"], "400D": ["_MG_1870"]}
P = {g: pool(v) for g, v in groups.items()}
PX = {g: {k: pool(v, k) for k in ('sectors_byrender', 'sectors_camsrgb')} for g, v in groups.items() if g != 'G16' or True}
for g, rows in P.items():
    print("\n" + g)
    for r in rows:
        print("  %-18s n=%7d share %4.1f%% shots %d  C*ab ratio %s  Oklab %s  range %s  dh %s" % (r["sector"], r["n"], 100 * r["share"], r["shots"],
              "%.3f" % r["ratio_Cab"] if r["ratio_Cab"] else "  -  ", "%.3f" % r["ratio_oklab"] if r["ratio_oklab"] else "  -  ",
              "%.2f-%.2f" % tuple(r["per_shot_range"]) if r["per_shot_range"] else "-", "%+.1f" % r["mean_dh_deg"] if r["mean_dh_deg"] is not None else "-"))
json.dump(dict(look=dict(b=B, points=PTS, shoulder=25), cmin=CMIN, lrange=[LMIN, LMAX], shots=res, pooled=P, pooled_checks=PX), open(OUT, "w"), indent=1)
