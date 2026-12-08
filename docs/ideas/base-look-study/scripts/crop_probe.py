"""Find where the in-camera square crop sits in the portrait renderings of _DSC2359."""
import numpy as np
from load import *
s = "_DSC2359"
ref = np.asarray(fit(load("lightcraft", s), LONG).convert("L").resize((256, 256), Image.BOX), dtype=np.float32)
cam = load("camera", s); print("camera", cam.size)
for r in ["camera", "arraw", "greycard", "rapidraw"]:
    im = load(r, s); w, h = im.size; print(r, im.size)
    if w == h: continue
    g = np.asarray(im.convert("L"), dtype=np.float32)
    best = None
    for off in range(0, h - w + 1, max(1, (h - w) // 100)):
        c = Image.fromarray(g[off:off + w].astype(np.uint8)).resize((256, 256), Image.BOX)
        c = np.asarray(c, dtype=np.float32)
        cc = np.corrcoef(c.ravel(), ref.ravel())[0, 1]
        if best is None or cc > best[0]: best = (cc, off)
    print(r, "best offset", best[1], "of", h - w, "corr", round(best[0], 4))
