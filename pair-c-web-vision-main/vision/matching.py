r"""
matching.py - step 4: compare each of the 9 slices with each of the 9 reference tiles. Classical OpenCV only.

Per slice and per tile it gives TWO scores, plus how the slice had to be moved to match:

  hist    colour-histogram score, 0..1 (1 = same colours). 2-D histogram of the Lab a/b channels (colour
          without brightness), compared with the Bhattacharyya distance: score = 1 - distance.
          Robust to small shifts / tilts / blur. Blind to orientation: an upside-down piece has the SAME colours.
  layout  coarse spatial-layout score, -1..1 (1 = same picture in the same place). The central part is shrunk
          to a 12x20 grid of Lab colours; each channel is normalised (mean 0, spread 1) and the grids are
          compared by correlation (NCC). Ignores overall brightness/contrast; an upside-down or sideways piece
          puts its colours in the wrong cells and scores low.
  combined = hist_weight * hist + layout_weight * max(layout, 0)       used to rank the tiles

Robustness built in:
  - only the central ~70% of a slice / tile is compared (neighbours, gaps and plywood at the edges ignored)
  - search over shifts, rotations (-8..+8 deg) and scales; the best score is kept, with the shift/rotation
  - lighting: CLAHE on the L channel (contrast / gamma), and one colour correction per picture that moves the
    average a/b of all 9 slices onto the average of the 9 tiles (camera white balance; phone vs laptop)
  - glare: very bright + low-saturation pixels are painted over from their surroundings (inpaint) when they
    are at most max_glare_frac of the slice. Printed white (the logo letters) covers more than that and is
    therefore kept as real content, so it still counts when the logo is compared with another tile
  - every tile is turned into several variants in memory (small shifts, rotations, brightness, gamma), so one
    photo is not a single fragile template

All settings: vision_config.json "matching". Decides nothing (decision rule = step 6).
"""
import json
from pathlib import Path

import cv2
import numpy as np

VISION_DIR = Path(__file__).resolve().parent
TILES_DIR = VISION_DIR / "reference" / "tiles"

DEFAULT_MATCH = {
    "norm_size": [120, 200],
    "central_frac": 0.70,
    "grid": [12, 20],
    "shift_x_frac": 0.075,
    "shift_y_frac": 0.10,
    "shift_step_frac": 0.025,
    "rotations_deg": [-8, -6, -4, -2, 0, 2, 4, 6, 8],
    "scales": [0.92, 1.0, 1.08],
    "clahe_clip": 2.0,
    "clahe_grid": 4,
    "hist_bins": 16,
    "hist_range": [48, 208],
    "glare_min_value": 245,
    "glare_max_sat": 40,
    "max_glare_frac": 0.15,
    "layout_channel_weights": [1.0, 0.6, 0.6],
    "hist_weight": 0.5,
    "layout_weight": 0.5,
    "tile_variants": {"rotations_deg": [-3, 3], "shift_frac": 0.04, "brightness": [0.8, 1.2], "gamma": [0.8, 1.25]},
}


def match_params(cfg):
    p = json.loads(json.dumps(DEFAULT_MATCH))
    p.update({k: v for k, v in ((cfg or {}).get("matching") or {}).items() if not k.startswith("_")})
    return p


# ------------------------------------------------------------------ preprocessing
def normalise_size(img, p):
    w, h = p["norm_size"]
    interp = cv2.INTER_AREA if img.shape[0] > h else cv2.INTER_CUBIC
    return cv2.resize(img, (w, h), interpolation=interp)


def remove_glare(bgr, p):
    """Paint over glare (very bright, nearly colourless) if it is a small part of the slice.
    Returns (image, glare_fraction_in_centre, removed?)."""
    hsv = cv2.cvtColor(bgr, cv2.COLOR_BGR2HSV)
    glare = (hsv[..., 2] >= p["glare_min_value"]) & (hsv[..., 1] <= p["glare_max_sat"])
    frac = float(central(glare.astype(np.uint8), p).mean())
    if 0 < frac <= p["max_glare_frac"]:
        m = cv2.dilate(glare.astype(np.uint8) * 255, np.ones((3, 3), np.uint8))
        return cv2.inpaint(bgr, m, 3, cv2.INPAINT_TELEA), frac, True
    return bgr, frac, False


def to_lab(bgr, p, ab_offset=(0.0, 0.0)):
    """Float Lab with CLAHE on L and the picture's colour correction added to a/b."""
    lab = cv2.cvtColor(bgr, cv2.COLOR_BGR2LAB)
    clahe = cv2.createCLAHE(clipLimit=p["clahe_clip"], tileGridSize=(p["clahe_grid"], p["clahe_grid"]))
    lab[..., 0] = clahe.apply(lab[..., 0])
    lab = lab.astype(np.float32)
    lab[..., 1] += ab_offset[0]
    lab[..., 2] += ab_offset[1]
    return lab


def central(img, p, cx=None, cy=None):
    """The central central_frac x central_frac window (optionally centred at cx, cy)."""
    h, w = img.shape[:2]
    cw, ch = int(round(w * p["central_frac"])), int(round(h * p["central_frac"]))
    cx = w / 2.0 if cx is None else cx
    cy = h / 2.0 if cy is None else cy
    x0, y0 = int(round(cx - cw / 2.0)), int(round(cy - ch / 2.0))
    x0, y0 = min(max(x0, 0), w - cw), min(max(y0, 0), h - ch)
    return img[y0:y0 + ch, x0:x0 + cw]


def mean_ab(lab_imgs, p):
    return np.mean([central(l, p)[..., 1:].reshape(-1, 2).mean(axis=0) for l in lab_imgs], axis=0)


def layout_feature(lab_crop, p):
    """12x20 grid of Lab, each channel normalised, weighted, as a unit vector (dot product = correlation)."""
    gw, gh = p["grid"]
    g = cv2.resize(lab_crop, (gw, gh), interpolation=cv2.INTER_AREA)
    parts = []
    for c, wgt in enumerate(p["layout_channel_weights"]):
        ch = g[..., c].ravel()
        ch = (ch - ch.mean()) / max(float(ch.std()), 4.0)     # floor: a flat channel must not amplify noise
        parts.append(wgt * ch)
    v = np.concatenate(parts)
    n = float(np.linalg.norm(v))
    return v / n if n > 1e-6 else v


def ab_hist(lab_crop, p):
    lo, hi = p["hist_range"]
    ab = np.clip(lab_crop[..., 1:].reshape(-1, 2), lo, hi - 1e-3)
    h, _, _ = np.histogram2d(ab[:, 0], ab[:, 1], bins=p["hist_bins"], range=[[lo, hi], [lo, hi]])
    h = cv2.GaussianBlur(h.astype(np.float32), (3, 3), 0)          # neighbouring colours count a little
    return h / max(float(h.sum()), 1e-6)


def hist_score(h1, h2):
    return float(1.0 - cv2.compareHist(h1, h2, cv2.HISTCMP_BHATTACHARYYA))


# ------------------------------------------------------------------ reference tiles
def load_tiles(tiles_dir=TILES_DIR):
    tiles = []
    for n in range(1, 10):
        t = cv2.imread(str(Path(tiles_dir) / ("tile_%d.png" % n)))
        if t is None:
            raise FileNotFoundError("reference tile %d missing in %s: run python vision\\make_tiles.py" % (n, tiles_dir))
        tiles.append(t)
    return tiles


def _variants(bgr, p):
    """The tile itself + small shifts, rotations, brightness and gamma changes (in memory only)."""
    v = p["tile_variants"]
    h, w = bgr.shape[:2]
    out = [("original", bgr)]
    for a in v["rotations_deg"]:
        M = cv2.getRotationMatrix2D((w / 2, h / 2), a, 1.0)
        out.append(("rot%+d" % a, cv2.warpAffine(bgr, M, (w, h), borderMode=cv2.BORDER_REFLECT)))
    s = v["shift_frac"]
    for dx, dy in ((s, 0), (-s, 0), (0, s), (0, -s)):
        M = np.float32([[1, 0, dx * w], [0, 1, dy * h]])
        out.append(("shift%+.2f,%+.2f" % (dx, dy), cv2.warpAffine(bgr, M, (w, h), borderMode=cv2.BORDER_REFLECT)))
    for b in v["brightness"]:
        out.append(("bright%.1f" % b, cv2.convertScaleAbs(bgr, alpha=b, beta=0)))
    for g in v["gamma"]:
        lut = np.clip(((np.arange(256) / 255.0) ** g) * 255, 0, 255).astype(np.uint8)
        out.append(("gamma%.2f" % g, cv2.LUT(bgr, lut)))
    return out


class Reference:
    """The 9 tiles prepared once: normalised, glare-cleaned, Lab, variants -> layout features + histograms."""

    def __init__(self, tiles, cfg=None):
        self.p = match_params(cfg)
        self.raw = [normalise_size(t, self.p) for t in tiles]
        self.clean = [remove_glare(t, self.p)[0] for t in self.raw]
        self.lab = [to_lab(t, self.p) for t in self.clean]
        self.mean_ab = mean_ab(self.lab, self.p)
        feats, owner = [], []
        for i, t in enumerate(self.clean):
            for _, var in _variants(t, self.p):
                feats.append(layout_feature(central(to_lab(var, self.p), self.p), self.p))
                owner.append(i)
        self.feats = np.stack(feats)                    # (9 * n_variants, D)
        self.owner = np.array(owner)
        self.n_variants = len(feats) // 9
        self.hists = [ab_hist(central(l, self.p), self.p) for l in self.lab]


# ------------------------------------------------------------------ search
def _warp(lab, a, s):
    h, w = lab.shape[:2]
    M = cv2.getRotationMatrix2D((w / 2, h / 2), a, s)
    return cv2.warpAffine(lab, M, (w, h), flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REPLICATE)


def _window_origin(w, h, cw, ch, dx, dy):
    x0 = int(round(w / 2.0 + dx * w - cw / 2.0))
    y0 = int(round(h / 2.0 + dy * h - ch / 2.0))
    return min(max(x0, 0), w - cw), min(max(y0, 0), h - ch)


def crop_at(lab, p, t):
    """The central window of the slice for one transform t = (rotation, scale, dx, dy)."""
    a, s, dx, dy = t
    w2 = _warp(lab, a, s)
    h, w = lab.shape[:2]
    cw, ch = int(round(w * p["central_frac"])), int(round(h * p["central_frac"]))
    x0, y0 = _window_origin(w, h, cw, ch, dx, dy)
    return w2[y0:y0 + ch, x0:x0 + cw]


def candidate_features(lab, p):
    """Layout features of every (rotation, scale, shift) of a slice, vectorised: for each rotation/scale one
    integral image gives the grid averages of ALL shifted windows at once (same numbers as resizing each window
    with INTER_AREA when the window splits into whole pixels, as with the default sizes)."""
    h, w = lab.shape[:2]
    cw, ch = int(round(w * p["central_frac"])), int(round(h * p["central_frac"]))
    gw, gh = p["grid"]
    ex = np.round(np.arange(gw + 1) * cw / gw).astype(int)
    ey = np.round(np.arange(gh + 1) * ch / gh).astype(int)
    area = ((ey[1:] - ey[:-1])[:, None] * (ex[1:] - ex[:-1])[None, :]).astype(np.float32)   # (gh, gw)
    step = p["shift_step_frac"]
    nx, ny = int(round(p["shift_x_frac"] / step)), int(round(p["shift_y_frac"] / step))
    dxs = [i * step for i in range(-nx, nx + 1)]
    dys = [j * step for j in range(-ny, ny + 1)]
    origins = [_window_origin(w, h, cw, ch, dx, dy) for dy in dys for dx in dxs]
    X0 = np.array([o[0] for o in origins])
    Y0 = np.array([o[1] for o in origins])
    Xe = X0[:, None] + ex[None, :]                        # (n, gw+1)
    Ye = Y0[:, None] + ey[None, :]                        # (n, gh+1)
    wts = np.array(p["layout_channel_weights"], np.float32)
    feats, params = [], []
    for a in p["rotations_deg"]:
        for s in p["scales"]:
            I = cv2.integral(_warp(lab, a, s))            # (h+1, w+1, 3), float64
            A = I[Ye[:, 1:, None], Xe[:, None, 1:]]
            B = I[Ye[:, :-1, None], Xe[:, None, 1:]]
            C = I[Ye[:, 1:, None], Xe[:, None, :-1]]
            D = I[Ye[:, :-1, None], Xe[:, None, :-1]]
            g = ((A - B - C + D) / area[None, :, :, None]).astype(np.float32)   # (n, gh, gw, 3)
            g = g.reshape(len(origins), gh * gw, 3)
            mu = g.mean(axis=1, keepdims=True)
            sd = np.maximum(g.std(axis=1, keepdims=True), 4.0)
            z = (g - mu) / sd * wts[None, None, :]
            v = np.concatenate([z[:, :, c] for c in range(3)], axis=1)
            v /= np.maximum(np.linalg.norm(v, axis=1, keepdims=True), 1e-6)
            feats.append(v)
            params += [(a, s, dx, dy) for dy in dys for dx in dxs]
    return np.vstack(feats), params


def score_slices(slices, ref):
    """Score the 9 slices (BGR, any size) against the 9 tiles.
    Returns a dict with 9x9 matrices hist / layout / combined, best transform per pair and per-slice info."""
    p = ref.p
    norm = [normalise_size(s, p) for s in slices]
    cleaned = [remove_glare(s, p) for s in norm]
    lab0 = [to_lab(c[0], p) for c in cleaned]
    offset = ref.mean_ab - mean_ab(lab0, p)                       # one colour correction for the picture
    labs = [to_lab(c[0], p, offset) for c in cleaned]
    n = len(slices)
    H = np.zeros((n, 9))
    L = np.zeros((n, 9))
    best = [[None] * 9 for _ in range(n)]
    for i, lab in enumerate(labs):
        F, params = candidate_features(lab, p)
        hist_cache = {}
        S = F @ ref.feats.T                                       # (n_transforms, 9 * n_variants)
        for t in range(9):
            cols = np.where(ref.owner == t)[0]
            sub = S[:, cols]
            k = int(np.argmax(sub.max(axis=1)))
            L[i, t] = float(sub[k].max())
            if k not in hist_cache:
                hist_cache[k] = ab_hist(crop_at(lab, p, params[k]), p)
            H[i, t] = hist_score(hist_cache[k], ref.hists[t])
            a, s, dx, dy = params[k]
            best[i][t] = {"rotation_deg": a, "scale": s, "shift_x_frac": round(dx, 3), "shift_y_frac": round(dy, 3)}
    C = p["hist_weight"] * H + p["layout_weight"] * np.maximum(L, 0)
    per_slice = []
    for i in range(n):
        order = np.argsort(-C[i])
        others = [t for t in range(9) if t != i]
        best_other = max(others, key=lambda t: C[i, t]) if n == 9 else None
        per_slice.append({
            "cell": i + 1,
            "own_hist": float(H[i, i]), "own_layout": float(L[i, i]), "own_combined": float(C[i, i]),
            "best_tile": int(order[0]) + 1, "best_combined": float(C[i, order[0]]),
            "best_other_tile": best_other + 1, "best_other_combined": float(C[i, best_other]),
            "margin": float(C[i, i] - C[i, best_other]),
            "own_transform": best[i][i],
            "glare_frac": round(cleaned[i][1], 3), "glare_removed": cleaned[i][2],
        })
    return {"hist": H, "layout": L, "combined": C, "transforms": best, "slices": per_slice,
            "ab_offset": [round(float(x), 2) for x in offset], "normalised": norm}
