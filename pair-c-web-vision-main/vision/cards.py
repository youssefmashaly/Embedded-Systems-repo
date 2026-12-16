r"""
cards.py - find and recognise the 9 cards in ONE picture, through haze, glare and streaks.

Used by vision/puzzle_validator.py. It measures, it does not decide. Classical OpenCV + numpy, no training.

  1. the picture (half size) and the clean card tiles are turned into "local contrast" pictures (every spot minus
     its surroundings, divided by the local contrast: haze and slow light changes disappear), shrunk to 12 px blocks
  2. locate(): every position of the WHOLE picture is compared with every tile (one matrix product) and the 3x3 grid
     of the clicked region (cell_quads_px) is laid over the best positions: where a moved / nearer / farther / rolled
     camera sees the cards. This only decides WHERE the 9 cells are, never what is in them
  3. the 9 cells are cut out straightened (canvas): the rest of the picture is gone from here on
  4. around each cell every tile, turned 0 / 90 / 180 / 270 degrees, with small tilts and sizes, is compared; the
     cell's own tile and the best others are lined up exactly (ECC) and compared spot by spot: local correlation in
     a small window. Adding light (haze) or losing contrast does not change a correlation; a different card gives
     about 0. Burnt-out (white) spots are masked: only the VISIBLE part is scored, and the visible share is reported

Mirrored pictures: the caller does all this on the picture and on cv2.flip(picture, 1) (puzzle_validator.py).
"""
import json
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import cv2
import numpy as np

VISION_DIR = Path(__file__).resolve().parent
TILES_DIR = VISION_DIR / "reference" / "tiles"

HALF = 2                        # canvas and fine comparison at 1/2 of the photo's pixels
MARGIN_PX = 60                  # canvas margin around the channels, photo pixels
BLOCK = 6                       # coarse block = 6 half pixels = 12 photo pixels
CARD = (72, 114)                # compared centre part of a card, half pixels (144 x 228 of about 150 x 243)
GRID = (CARD[0] // BLOCK, CARD[1] // BLOCK)
TILTS = (-7.0, 0.0, 7.0)
SIZES = (0.90, 1.0, 1.10)
TURNS = (0, 90, 180, 270)
ROT = {0: None, 90: cv2.ROTATE_90_CLOCKWISE, 180: cv2.ROTATE_180, 270: cv2.ROTATE_90_COUNTERCLOCKWISE}
CHANNEL_WEIGHT = np.float32([1.0, 0.5, 0.5])          # L, a, b
BURNT = 244                     # all three colours at least this bright = burnt out, nothing can be read there
NUDGE = 10                      # half pixels: first small search before the exact alignment
N_OTHERS = 2                    # best other tiles / turns that are compared exactly
CLIPPED = 250                   # one colour at its limit: something bright is shining here
WIN = 13                        # window of the local correlation, half pixels
KINDS = [(t, r) for t in range(1, 10) for r in TURNS]        # 36 = 9 tiles x 4 turns
KIND_INDEX = {k: i for i, k in enumerate(KINDS)}
NORM_FLOOR = 0.175 * np.sqrt(3.0 * GRID[0] * GRID[1])  # plain windows (no contrast) score about 0
GRID_SIZES = (0.74, 0.80, 0.87, 0.94, 1.0, 1.08, 1.17)  # grid smaller / bigger than the clicked region
GRID_TURNS = (-10.0, -5.0, 0.0, 5.0, 10.0)               # grid turned (camera rolled), degrees
SECOND_LOOK = 0.60              # own card fits less than this: search it again, wider and with more tilts
WIDE_POSES = [(a, z) for a in (-12.0, -6.0, 0.0, 6.0, 12.0) for z in (0.88, 1.0, 1.12)]
SCOUT_POSES = [(a, z) for a in (-8.0, 0.0, 8.0) for z in (0.78, 0.88, 1.0, 1.13)]


class CardError(Exception):
    """The picture cannot be examined (region / geometry missing)."""


def load_tiles(tiles_dir=TILES_DIR):
    out = []
    for n in range(1, 10):
        t = cv2.imread(str(Path(tiles_dir) / ("tile_%d.png" % n)))
        if t is None:
            raise FileNotFoundError("tile_%d.png missing in %s: run python vision\\make_tiles.py" % (n, tiles_dir))
        out.append(t)
    return out


# ------------------------------------------------------------------ features
def local_contrast(lab):
    """Every channel minus its surroundings, divided by the local contrast (floor: plain areas stay ~0)."""
    f = lab.astype(np.float32)
    d = f - cv2.blur(f, (25, 25))
    sd = np.sqrt(np.maximum(cv2.blur(d * d, (25, 25)), 0))          # rounding can give a tiny negative number
    return d / np.maximum(sd, np.float32([6.0, 3.0, 3.0]))


def _blocks(feat):
    h, w = feat.shape[0] // BLOCK, feat.shape[1] // BLOCK
    return cv2.resize(feat[:h * BLOCK, :w * BLOCK], (w, h), interpolation=cv2.INTER_AREA)


def _unit(v):
    """(n, gh*gw, 3) -> (n, D): per channel mean 0, weighted, length 1 (dot product = correlation)."""
    v = ((v - v.mean(axis=1, keepdims=True)) * CHANNEL_WEIGHT).transpose(0, 2, 1).reshape(len(v), -1)
    return v / np.maximum(np.linalg.norm(v, axis=1, keepdims=True), NORM_FLOOR)


class Model:
    """The 9 clean tiles prepared once: 36 kinds (tile, turn) x 9 small poses."""

    def __init__(self, tiles):
        self.poses = [(a, s) for a in TILTS for s in SIZES]
        coarse, scout, self.fine = [], [], []
        for tile, turn in KINDS:
            t = tiles[tile - 1]
            h, w = t.shape[:2]
            if ROT[turn] is not None:
                t = cv2.resize(cv2.rotate(t, ROT[turn]), (w, h), interpolation=cv2.INTER_AREA)
            t = cv2.resize(t, (w // HALF, h // HALF), interpolation=cv2.INTER_AREA)
            coarse += [self._feature(self._posed(t, a, s)) for a, s in self.poses]
            self.fine.append(_FineTile(self._posed(t, 0.0, 1.0)))
            if turn == 0:
                scout += [self._feature(self._posed(t, a, s)) for a, s in SCOUT_POSES]
        self.coarse = _unit(np.stack(coarse)).T.copy()                  # (D, 36 * 9)
        self.wide = []
        for t in tiles:
            t = cv2.resize(t, (t.shape[1] // HALF, t.shape[0] // HALF), interpolation=cv2.INTER_AREA)
            self.wide.append(_unit(np.stack([self._feature(self._posed(t, a, s)) for a, s in WIDE_POSES])).T.copy())
        self.scout = _unit(np.stack(scout)).T.copy()                    # (D, 9 * 12): upright tiles only

    @staticmethod
    def _posed(t, tilt, size):
        h, w = t.shape[:2]
        M = cv2.getRotationMatrix2D((w / 2.0, h / 2.0), tilt, size)
        M[:, 2] += (CARD[0] / 2.0 - w / 2.0, CARD[1] / 2.0 - h / 2.0)
        return cv2.warpAffine(t, M, CARD, flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REPLICATE)

    @staticmethod
    def _feature(bgr):
        return _blocks(local_contrast(cv2.cvtColor(bgr, cv2.COLOR_BGR2LAB))).reshape(-1, 3)


class _FineTile:
    def __init__(self, bgr):
        self.lab = cv2.cvtColor(bgr, cv2.COLOR_BGR2LAB).astype(np.float32)
        self.ecc = cv2.GaussianBlur(local_contrast(self.lab)[..., 0], (5, 5), 0)
        self.mean = cv2.blur(self.lab, (WIN, WIN))
        self.var = np.maximum(cv2.blur(self.lab * self.lab, (WIN, WIN)) - self.mean ** 2, 0)
        self.wl = np.minimum(np.sqrt(self.var[..., 0]), 30.0)                   # how much there is to see here
        self.wc = np.minimum(np.sqrt(self.var[..., 1] + self.var[..., 2]), 15.0)
        self.total = float(self.wl.sum())
        # the white letters of the logo are white anyway: burnt out there says nothing about glare
        self.white = cv2.dilate((bgr.min(axis=2) >= 205).astype(np.uint8), np.ones((7, 7), np.uint8)) > 0


# ------------------------------------------------------------------ geometry
class Geometry:
    """The straightened canvas (half size) of the clicked region and where the 9 cells are in it."""

    def __init__(self, region):
        quads = region.get("cell_quads_px")
        if not quads:
            raise CardError("the region has no cell_quads_px: run python vision\\make_tiles.py (after pick_regions / "
                            "--calibrate)")
        c = np.float32(region["panel_corners_px"])
        tl, tr, br, bl = c
        w = int(round((np.linalg.norm(tr - tl) + np.linalg.norm(br - bl)) / 2))
        h = int(round((np.linalg.norm(bl - tl) + np.linalg.norm(br - tr)) / 2))
        m = MARGIN_PX
        self.M = cv2.getPerspectiveTransform(c, np.float32([[m, m], [m + w, m], [m + w, m + h], [m, m + h]]) / HALF)
        self.size = ((w + 2 * m) // HALF, (h + 2 * m) // HALF)
        quads = np.float32(quads).reshape(9, 4, 2)
        self.photo_centers = quads.mean(axis=1)                           # (9, 2) in the clicked photo
        q = cv2.perspectiveTransform(quads.reshape(-1, 1, 2), self.M).reshape(9, 4, 2)
        self.quads = q
        self.centers = q.mean(axis=1)                                     # (9, 2) half pixels
        self.card_w = float(np.median(np.linalg.norm(q[:, 1] - q[:, 0], axis=1)))
        self.card_h = float(np.median(np.linalg.norm(q[:, 3] - q[:, 0], axis=1)))


# ------------------------------------------------------------------ coarse search
class Windows:
    """A card-sized window at every block position, ready to be compared with many tiles in one matrix product.
    The tile features have mean 0, so the window mean needs no subtraction; only its length (norm) is needed."""

    def __init__(self, canvas_lab):
        p = _blocks(local_contrast(canvas_lab)) * CHANNEL_WEIGHT
        gw, gh = GRID
        n = gw * gh
        win = np.lib.stride_tricks.sliding_window_view(p, (gh, gw), axis=(0, 1))      # (ny, nx, 3, gh, gw)
        self.ny, self.nx = win.shape[:2]
        self.v = np.ascontiguousarray(win).reshape(self.ny, self.nx, -1)
        box = dict(ddepth=-1, ksize=(gw, gh), anchor=(0, 0), normalize=False, borderType=cv2.BORDER_REPLICATE)
        one, two = cv2.boxFilter(p, **box), cv2.boxFilter(p * p, **box)
        var = np.maximum(two - one * one / n, 0).sum(axis=2)[:self.ny, :self.nx]
        self.norm = np.maximum(np.sqrt(var), NORM_FLOOR)[..., None]

    def scores(self, templates, y0=0, y1=None, x0=0, x1=None):
        v = self.v[y0:y1, x0:x1]
        ny, nx = v.shape[:2]
        return (v.reshape(ny * nx, -1) @ templates).reshape(ny, nx, -1) / self.norm[y0:y1, x0:x1]


def locate(half_lab, model, geo):
    """Find the 3x3 grid in the whole picture. Returns (A (2, 3): clicked photo -> this photo, info dict).
    Every cell votes for "some card is here" and, twice as strong, for "MY card is here": without the second vote a
    camera that moved by one column looks like a puzzle standing one column off."""
    feat = Windows(half_lab)
    ny, nx = feat.ny, feat.nx
    s = feat.scores(model.scout).reshape(ny, nx, 9, len(SCOUT_POSES)).max(axis=3)
    grow = np.ones((3, 3), np.uint8)
    anycard = np.maximum(s.max(axis=2) - 0.40, 0)
    votes = [cv2.dilate(anycard + 2.0 * np.maximum(s[:, :, i] - 0.25, 0), grow) for i in range(9)]
    ref = geo.photo_centers / HALF                                        # half pixels of the clicked photo
    mid = ref.mean(axis=0)
    pad = 70
    votes = [cv2.copyMakeBorder(v, pad, pad, pad, pad, cv2.BORDER_CONSTANT, value=0) for v in votes]
    x = (np.arange(nx) + GRID[0] / 2.0) * BLOCK
    y = (np.arange(ny) + GRID[1] / 2.0) * BLOCK
    away = 0.0006 * np.hypot(x[None, :] - mid[0], y[:, None] - mid[1])     # no evidence: stay at the clicked place
    found = None
    for size in GRID_SIZES:
        for turn in GRID_TURNS:
            t = np.radians(turn)
            R = size * np.float32([[np.cos(t), -np.sin(t)], [np.sin(t), np.cos(t)]])
            d = np.round((ref - mid) @ R.T / BLOCK).astype(int)
            val = -away - 0.3 * abs(size - 1.0) - 0.01 * abs(turn)
            for (dx, dy), v in zip(d, votes):
                val = val + v[pad + dy:pad + dy + ny, pad + dx:pad + dx + nx]
            j = np.unravel_index(int(np.argmax(val)), val.shape)
            if found is None or val[j] > found[0]:
                found = (float(val[j]), R, np.float32([x[j[1]], y[j[0]]]), size, turn)
    fit, R, at, size, turn = found
    A = np.hstack([R, (at - R @ mid)[:, None]])                          # half px -> half px
    # sharpen: the cards that were really found near their cell give the exact move (also a slight keystone / squeeze)
    best = s.max(axis=2)
    pts, got, w = [], [], []
    for i in range(9):
        c = A[:, :2] @ ref[i] + A[:, 2]
        bx, by = c[0] / BLOCK - GRID[0] / 2.0, c[1] / BLOCK - GRID[1] / 2.0
        x0, y0 = max(0, int(round(bx)) - 3), max(0, int(round(by)) - 3)
        part = np.maximum(best[y0:int(round(by)) + 4, x0:int(round(bx)) + 4], s[y0:int(round(by)) + 4, x0:int(round(bx)) + 4, i] + 0.1) \
            if x0 < nx and y0 < ny else np.zeros((0, 0))
        if part.size == 0 or part.max() < 0.45:
            continue
        yy, xx = np.unravel_index(int(part.argmax()), part.shape)
        near = part[max(0, yy - 1):yy + 2, max(0, xx - 1):xx + 2]
        k = np.maximum(near - near.max() + 0.15, 0)
        gy, gx = np.mgrid[max(0, yy - 1):max(0, yy - 1) + near.shape[0], max(0, xx - 1):max(0, xx - 1) + near.shape[1]]
        pts.append(ref[i])
        got.append([(x0 + (gx * k).sum() / k.sum() + GRID[0] / 2.0) * BLOCK, (y0 + (gy * k).sum() / k.sum() + GRID[1] / 2.0) * BLOCK])
        w.append(float(part.max()))
    if len(pts) >= 5:
        P, Q, w = np.c_[np.float32(pts), np.ones(len(pts))], np.float32(got), np.float32(w)
        keep = np.ones(len(pts), bool)
        for _ in range(3):
            if keep.sum() < 5 or np.linalg.matrix_rank(P[keep] - P[keep].mean(axis=0), tol=40) < 2:
                break
            X = np.linalg.lstsq(P[keep] * w[keep, None], Q[keep] * w[keep, None], rcond=None)[0].T
            err = np.linalg.norm(P @ X.T - Q, axis=1)
            sv = np.linalg.svd(X[:, :2], compute_uv=False)
            if sv[0] / max(sv[1], 1e-6) < 1.15 and 0.68 < sv[1] and sv[0] < 1.30:
                A = X
            bad = err > 12.0
            if not (bad & keep).any():
                break
            keep &= ~bad
    size = float(np.sqrt(abs(np.linalg.det(A[:, :2]))))
    turn = float(np.degrees(np.arctan2(A[1, 0] - A[0, 1], A[0, 0] + A[1, 1])))
    move = (A[:, :2] @ mid + A[:, 2] - mid) * HALF
    A = np.hstack([A[:, :2], A[:, 2:] * HALF])                           # photo px -> photo px
    return A, {"shift_px": [round(float(v), 0) for v in move], "size": round(size, 3), "roll_deg": round(turn, 1),
               "fit": round(fit, 2)}


# ------------------------------------------------------------------ fine comparison
def compare(canvas, canvas_ecc, readable, tile, center, tilt, size):
    """Line one tile up with the canvas near `center` and compare spot by spot."""
    t = np.radians(-tilt)
    c, s = np.cos(t) * size, np.sin(t) * size
    cx, cy = (CARD[0] - 1) / 2.0, (CARD[1] - 1) / 2.0
    # W maps tile pixels -> canvas pixels
    W = np.float32([[c, -s, center[0] - c * cx + s * cy], [s, c, center[1] - s * cx - c * cy]])
    # the coarse place is only known to one block (12 photo px): best small step first (repeated text misleads ECC)
    P = W.copy()
    P[:, 2] -= W[:, :2] @ np.float32([NUDGE, NUDGE])
    near = cv2.warpAffine(canvas_ecc, P, (CARD[0] + 2 * NUDGE, CARD[1] + 2 * NUDGE),
                          flags=cv2.INTER_LINEAR | cv2.WARP_INVERSE_MAP, borderMode=cv2.BORDER_REPLICATE)
    _, _, _, best = cv2.minMaxLoc(cv2.matchTemplate(near, tile.ecc, cv2.TM_CCOEFF_NORMED))
    W[:, 2] += W[:, :2] @ np.float32([best[0] - NUDGE, best[1] - NUDGE])
    W0 = W.copy()
    try:
        _, W = cv2.findTransformECC(tile.ecc, canvas_ecc, W, cv2.MOTION_AFFINE,
                                    (cv2.TERM_CRITERIA_EPS | cv2.TERM_CRITERIA_COUNT, 15, 1e-3), readable, 1)
    except cv2.error:
        W = W0
    A = W[:, :2]
    det = float(np.linalg.det(A))
    sv = np.linalg.svd(A, compute_uv=False)
    moved = W @ np.float32([cx, cy, 1]) - np.float32(center)
    if not (0.6 < det < 1.5 and sv[0] / max(sv[1], 1e-6) < 1.25 and np.hypot(*moved) < 0.25 * CARD[0]):
        W, A = W0, W0[:, :2]                                              # the fit ran away: keep the coarse place
    img = cv2.warpAffine(canvas, W, CARD, flags=cv2.INTER_LINEAR | cv2.WARP_INVERSE_MAP, borderMode=cv2.BORDER_REPLICATE)
    burnt = img.min(axis=2) >= BURNT
    f = cv2.cvtColor(img, cv2.COLOR_BGR2LAB).astype(np.float32)
    if burnt.any():                         # correlation over the readable pixels of every window only
        ok = 1.0 - cv2.dilate(burnt.astype(np.uint8), np.ones((3, 3), np.uint8)).astype(np.float32)
        share = cv2.blur(ok, (WIN, WIN))
        vis = (ok > 0) & (share >= 0.35)
        k, n = ok[..., None], np.maximum(share, 0.05)[..., None]
        tm = cv2.blur(tile.lab * k, (WIN, WIN)) / n
        tv = np.maximum(cv2.blur(tile.lab * tile.lab * k, (WIN, WIN)) / n - tm * tm, 0)
        m = cv2.blur(f * k, (WIN, WIN)) / n
        var = np.maximum(cv2.blur(f * f * k, (WIN, WIN)) / n - m * m, 0)
        cov = cv2.blur(f * tile.lab * k, (WIN, WIN)) / n - m * tm
    else:
        vis, tv = True, tile.var
        m = cv2.blur(f, (WIN, WIN))
        var = np.maximum(cv2.blur(f * f, (WIN, WIN)) - m * m, 0)
        cov = cv2.blur(f * tile.lab, (WIN, WIN)) - m * tile.mean
    nl = cov[..., 0] / np.sqrt(tv[..., 0] * var[..., 0] + 4.0 * tv[..., 0] + 1.0)
    nc = (cov[..., 1] + cov[..., 2]) / np.sqrt((tv[..., 1] + tv[..., 2]) * (var[..., 1] + var[..., 2] + 3.0) + 1.0)
    wl, wc = tile.wl * vis, tile.wc * vis * 0.5
    total = float(wl.sum() + wc.sum())
    score = float((wl * nl).sum() + (wc * nc).sum()) / total if total > 1 else 0.0
    expected = tile.total
    if vis is not True:
        expected = max(expected - float(tile.wl[tile.white & ~vis].sum()), 0.4 * tile.total)
    return {"score": score, "visible": min(1.0, float(wl.sum()) / max(expected, 1e-6)), "W": W, "img": img,
            "tilt": float(np.degrees(np.arctan2(A[1, 0], A[0, 0]))), "size": float(np.sqrt(abs(np.linalg.det(A)))),
            "center": W @ np.float32([cx, cy, 1])}


_POOL = ThreadPoolExecutor(max_workers=8)


def half_size(frame):
    h, w = frame.shape[:2]
    return cv2.resize(frame, (w // HALF, h // HALF), interpolation=cv2.INTER_AREA)


def look(half, model, geo):
    """Step 1 + 2 on one picture (already half size): where are the cards?"""
    A, place = locate(cv2.cvtColor(half, cv2.COLOR_BGR2LAB), model, geo)
    return {"half": half, "A": A, "place": place}


def examine(seen, model, geo, width, height):
    """Step 3 + 4 on a picture that look() has located (width x height of the full picture). Returns the 9 cells
    (no decision). cells[i]["cands"][0] is the cell's OWN tile, the right way up; the others are the best other
    tiles / turns. score = correlation of the visible part (about 0 = something else, 1 = the same picture),
    visible = share of the card that is not burnt out."""
    to_half = np.diag([1.0 / HALF, 1.0 / HALF, 1.0])
    M = geo.M @ np.linalg.inv(to_half @ np.vstack([seen["A"], [0, 0, 1]]))    # this picture (half size) -> canvas
    canvas = cv2.warpPerspective(seen["half"], M, geo.size, flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REPLICATE)
    Minv = np.linalg.inv(M @ to_half)                                     # canvas -> this photo
    lab = cv2.cvtColor(canvas, cv2.COLOR_BGR2LAB)
    ecc = cv2.GaussianBlur(local_contrast(lab)[..., 0], (5, 5), 0)
    readable = cv2.erode((canvas.min(axis=2) < BURNT).astype(np.uint8), np.ones((5, 5), np.uint8))
    feat = Windows(lab)
    ny, nx = feat.ny, feat.nx

    def around(center, share_w, share_h):
        """Block positions within this share of a card around a cell centre: (x0, x1), (y0, y1)."""
        out = []
        for c, g, r, n in ((center[0], GRID[0], share_w * geo.card_w, nx), (center[1], GRID[1], share_h * geo.card_h, ny)):
            mid = c / BLOCK - g / 2.0
            out.append((max(0, int(np.floor(mid - r / BLOCK))), min(n, int(np.ceil(mid + r / BLOCK)) + 1)))
        return out
    cells, jobs = [], []
    for i, (cx, cy) in enumerate(geo.centers):
        quad = cv2.perspectiveTransform(geo.quads[i].reshape(-1, 1, 2), Minv).reshape(4, 2)
        inside = bool((quad.min(axis=0) >= -10).all() and quad[:, 0].max() <= width + 10
                      and quad[:, 1].max() <= height + 10)
        (bx, by), (ex, ey) = np.maximum(geo.quads[i].min(axis=0).astype(int), 0), geo.quads[i].max(axis=0).astype(int) + 1
        clipped = float((canvas[by:ey, bx:ex].max(axis=2) >= CLIPPED).mean())      # light at its limit in this cell
        cells.append({"cell": i + 1, "clipped": clipped, "quad_px": quad, "in_picture": inside, "cands": []})
        (x0, x1), (y0, y1) = around((cx, cy), 0.30, 0.24)
        if x1 <= x0 or y1 <= y0:
            cells[-1]["in_picture"] = False
            continue
        s = feat.scores(model.coarse, y0, y1, x0, x1).reshape(
            -1, len(KINDS), len(model.poses)).transpose(1, 0, 2).reshape(len(KINDS), -1)
        peak = s.max(axis=1)
        own = KIND_INDEX[(i + 1, 0)]
        others = [int(k) for k in np.argsort(-peak) if k != own][:N_OTHERS]
        for k in [own, others[0]] + [k for k in others[1:] if peak[k] >= 0.35]:
            at, pose = divmod(int(s[k].argmax()), len(model.poses))
            yy, xx = divmod(at, x1 - x0)
            a, z = model.poses[pose]
            jobs.append((i, k, float(peak[k]), ((xx + x0 + GRID[0] / 2.0) * BLOCK - 0.5,
                                                (yy + y0 + GRID[1] / 2.0) * BLOCK - 0.5), a, z))
    res = list(_POOL.map(lambda j: compare(canvas, ecc, readable, model.fine[j[1]], j[3], j[4], j[5]), jobs))
    # second look: before anybody says "its card is not there", search the own card wider
    again = []
    for n, ((i, k, *_), m) in enumerate(zip(jobs, res)):
        if k == KIND_INDEX[(i + 1, 0)] and m["score"] < SECOND_LOOK:
            (x0, x1), (y0, y1) = around(geo.centers[i], 0.42, 0.34)
            s = feat.scores(model.wide[i], y0, y1, x0, x1)
            for at in np.argsort(-s, axis=None)[:40:20]:                     # the best place and one clearly lower one
                yy, xx, pose = np.unravel_index(int(at), s.shape)
                again.append((n, k, float(s[yy, xx, pose]), ((xx + x0 + GRID[0] / 2.0) * BLOCK - 0.5,
                                                              (yy + y0 + GRID[1] / 2.0) * BLOCK - 0.5), *WIDE_POSES[pose]))
    more = _POOL.map(lambda j: compare(canvas, ecc, readable, model.fine[j[1]], j[3], j[4], j[5]), again)
    for (n, *_), m in zip(again, list(more)):
        if m["score"] * min(1.0, m["visible"]) ** 0.5 > res[n]["score"] * min(1.0, res[n]["visible"]) ** 0.5:
            res[n] = m
    for (i, k, c, *_), m in zip(jobs, res):
        cells[i]["cands"].append(dict(m, tile=KINDS[k][0], turn=KINDS[k][1], coarse=c))
    for c in cells:
        if c["cands"]:
            own = c["cands"][0]["img"]                 # what is on this spot: dark end and contrast of the light
            g = own[..., 1]
            c["dark"], c["bright"] = (float(v) for v in np.percentile(g, (5, 95)))
            c["mean_bgr"] = [round(float(v), 1) for v in own.reshape(-1, 3).mean(axis=0)]
    return cells
