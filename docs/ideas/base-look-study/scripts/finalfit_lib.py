"""Arraw curve path mirror, excerpted verbatim from finalfit.py (which runs a fit on import)."""
import numpy as np
KNEE = 0.875
M_SRGB = np.array([[0.4124564, 0.3575761, 0.1804375], [0.2126729, 0.7151522, 0.0721750], [0.0193339, 0.1191920, 0.9503041]])
M_ADOBE = np.array([[0.5767309, 0.1855540, 0.1881852], [0.2973769, 0.6273491, 0.0752741], [0.0270343, 0.0706872, 0.9911085]])
WHITE = M_SRGB.sum(axis=1)
N_TABLE = 1024
def fc_table(px, py):
    """Mirror of arraw::curvePlanFor (ToneCurve.cpp): Fritsch-Carlson cubic sampled into a float32 table."""
    px = np.asarray(px, float); py = np.asarray(py, float)
    sec = np.diff(py) / np.diff(px); n = len(px)
    tan = np.empty(n); tan[0] = sec[0]; tan[-1] = sec[-1]
    for i in range(1, n - 1):
        tan[i] = 0.0 if sec[i - 1] * sec[i] <= 0 else (sec[i - 1] + sec[i]) / 2
    for i in range(n - 1):
        if sec[i] == 0: tan[i] = tan[i + 1] = 0.0; continue
        a, b = tan[i] / sec[i], tan[i + 1] / sec[i]; sz = a * a + b * b
        if sz > 9: k = 3 / np.sqrt(sz); tan[i] = k * a * sec[i]; tan[i + 1] = k * b * sec[i]
    x = np.arange(N_TABLE) / (N_TABLE - 1)
    seg = np.clip(np.searchsorted(px, x, side="left") - 1, 0, n - 2)     # advances while x > px[seg+1], as the C++ loop
    x0 = px[seg]; w = px[seg + 1] - x0; t = np.clip((x - x0) / w, 0, 1); t2 = t * t; t3 = t2 * t
    y = ((2 * t3 - 3 * t2 + 1) * py[seg] + (t3 - 2 * t2 + t) * w * tan[seg] + (-2 * t3 + 3 * t2) * py[seg + 1]
         + (t3 - t2) * w * tan[seg + 1])
    y[0] = py[0]; y[-1] = py[-1]
    return y.astype(np.float32).astype(float)

def table_curve(tab):
    """Mirror of arraw::evaluateCurve: linear blend of the table, slope one above 1."""
    def f(p):
        p = np.asarray(p, float); pos = np.clip(p, 0, 1) * (N_TABLE - 1)
        i = np.minimum(pos.astype(int), N_TABLE - 2); fr = pos - i
        v = tab[i] + fr * (tab[i + 1] - tab[i])
        return np.where(p >= 1, tab[-1] + (p - 1), np.where(p > 0, v, tab[0]))
    return f

def points_curve(pts): return table_curve(fc_table(*np.asarray(pts, float).T))

def shoulder(Y):
    above = np.maximum(Y - KNEE, 0) / (1 - KNEE)
    return np.where(Y > KNEE, KNEE + (1 - KNEE) * above / (1 + above), Y)

