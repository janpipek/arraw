"""Load renderings of curve_check samples into a common space (sRGB-linear/Lab, ~1024 px)."""
import numpy as np
from PIL import Image, ImageOps

ROOT = "/workspace/samples/curve_check"
import os
ARRAW_DIR = os.environ.get("ARRAW_DIR", f"{ROOT}/arraw")
STEMS = ["DSC03443", "DSC04869", "IMG_2579", "IMG_2801", "IMG_2839", "IMG_2842", "_DSC2359", "_MG_1870"]
ADOBE = {"_DSC2359", "_MG_1870"}  # camera JPGs tagged Adobe RGB
RENDERERS = ["camera", "arraw", "greycard", "lightcraft", "rapidraw"]
LONG = 1024

def path(r, s):
    return {"camera": f"{ROOT}/{s}.JPG", "arraw": f"{ARRAW_DIR}/{s}.jpg",
            "greycard": f"{ROOT}/greycard/{s}.greycard.jpg",
            "lightcraft": f"{ROOT}/lightcraft/{s}-lightcraft.jpg",
            "rapidraw": f"{ROOT}/rapidraw/{s}.jpg"}[r]

M_SRGB = np.array([[0.4124564, 0.3575761, 0.1804375], [0.2126729, 0.7151522, 0.0721750], [0.0193339, 0.1191920, 0.9503041]])
M_ADOBE = np.array([[0.5767309, 0.1855540, 0.1881852], [0.2973769, 0.6273491, 0.0752741], [0.0270343, 0.0706872, 0.9911085]])
WHITE = M_SRGB.sum(axis=1)

def to_lin(a, adobe):
    if adobe:
        return a ** 2.19921875
    return np.where(a <= 0.04045, a / 12.92, ((a + 0.055) / 1.055) ** 2.4)

def lab(rgb8, adobe=False):
    lin = to_lin(rgb8.astype(np.float32) / 255, adobe)
    xyz = lin @ (M_ADOBE if adobe else M_SRGB).T / WHITE
    f = np.where(xyz > 216 / 24389, np.cbrt(xyz), (24389 / 27 * xyz + 16) / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]), 200 * (f[..., 1] - f[..., 2])], -1)

def fit(im, size):
    w, h = im.size
    k = LONG / max(w, h)
    return im.resize((round(w * k), round(h * k)), Image.BOX if k < 1 else Image.BILINEAR)

def load(r, s):
    im = ImageOps.exif_transpose(Image.open(path(r, s))).convert("RGB")
    return im
