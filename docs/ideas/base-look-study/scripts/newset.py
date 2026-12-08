import numpy as np
from PIL import Image, ImageOps
from load import lab, fit, LONG
R = "/workspace/samples/curve_check"; S = "/tmp/claude-1000/-workspace/87ab87cb-7e47-4c32-b9fc-2c19e8f40db0"
S += "/scratchpad/out"
P = [5, 25, 50, 75, 90, 95, 99]
def L(path, adobe, crop_to=None):
    im = ImageOps.exif_transpose(Image.open(path)).convert("RGB")
    if crop_to:  # centre-crop to the aspect of crop_to
        w, h = im.size; tw, th = crop_to; 
        if w / h > tw / th: nw = round(h * tw / th); im = im.crop(((w - nw) // 2, 0, (w - nw) // 2 + nw, h))
        else: nh = round(w * th / tw); im = im.crop((0, (h - nh) // 2, w, (h - nh) // 2 + nh))
    return lab(np.asarray(fit(im, LONG)), adobe=adobe)[..., 0]
def pc(x): return np.percentile(x, P)
new = {"IMG_5608": ("G16", False), "IMG_3456": ("G16", False), "IMG_0770": ("G16", False),
       "_XYZ9799": ("A6400", True), "_XYW0937": ("A6400", True), "_XYW1192": ("A6400", True)}
print("1) embedded preview vs camera JPG (L* percentiles diff, embedded - JPG), colour space assumed as the JPG's")
chk = {"DSC03443": False, "IMG_2839": False, "IMG_5608": False, "IMG_3456": False, "IMG_0770": False, "_XYZ9799": True, "_XYW0937": True}
for s, ad in chk.items():
    j = Image.open(f"{R}/{s}.JPG"); e = f"{S}/../emb/{s}.PreviewImage.jpg"
    d = pc(L(e, ad, j.size if j.size[0] < j.size[1] or True else None)) - pc(L(f"{R}/{s}.JPG", ad))
    print(f"{s:9s}", np.round(d, 1))
print("\n2) Arraw (+1.3EV,c40,b-30) - reference, L* percentiles", P)
for s, (body, ad) in new.items():
    import os
    jpg = f"{R}/{s}.JPG"; ref = jpg if os.path.exists(jpg) else f"{S}/../emb/{s}.PreviewImage.jpg"
    a = Image.open(f"{S}/new_c/{s}.jpg"); r = L(ref, ad, a.size)
    x = L(f"{S}/new_c/{s}.jpg", False); d0 = L(f"{S}/new_def/{s}.jpg", False)
    print(f"{s:9s} {body:6s} ref={'JPG' if os.path.exists(jpg) else 'embedded'}  fit-ref {np.round(pc(x)-pc(r),1)}   default-ref {np.round(pc(d0)-pc(r),1)}")
