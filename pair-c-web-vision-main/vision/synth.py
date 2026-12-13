r"""
synth.py - SYNTHETIC test pictures made from the phone photo (steps 5 and 7). NOT real photos, NOT evidence.

How a picture is made:
  1. the 9 pieces are found in the photo (step 2) and lifted out as straight rectangles
  2. a "plate" is made: the same photo with the 3 stacks painted over from the surrounding plywood (inpainting)
  3. the pieces are drawn back onto the plate in any arrangement (swapped, turned 180 / 90 degrees, a blank
     card) and with piece perturbations (tilt, sideways shift, stack height, cut size)
  4. camera perturbations are applied to the whole picture (glare, scale, perspective, brightness, contrast,
     gamma, blur, resize to the camera resolution, noise)

Limits (so nobody mistakes this for the real machine): swapped pieces are stretched to the slot they land in,
a 90-degree piece is squeezed into its slot, the plywood behind the pieces and the glare are imitations, lighting is one global
change, and the tiles were cut from the SAME photo. Real photos are still needed for every threshold.
"""
from dataclasses import dataclass, field
from pathlib import Path

import cv2
import numpy as np

from vision import segmentation as S

ROT = {0: None, 90: cv2.ROTATE_90_CLOCKWISE, 180: cv2.ROTATE_180}

# design targets at 100% (the user's list, 2026-12-12)
TARGETS = {
    "tilt_deg": 8.0,            # each piece tilted up to +-8 degrees
    "shift_x_frac": 0.15,       # sideways shift up to +-15% of the piece width
    "stack_y_frac": 0.12,       # vertical shift up to +-12% of the piece height, stacks at different heights
    "cut_frac": 0.05,           # card size difference = up to 5% of a slice height (the new cards measure 237-250 px
                                # high, about +-3%: 2026-12-13, was 10% for the hand-cut old cards)
    "scale": 0.10,              # camera scale +-10%
    "perspective_frac": 0.03,   # keystone: panel corners move 3% of the panel width
    "brightness": 40.0,         # +-40 grey levels
    "contrast": 0.25,           # x(1 +- 0.25) around mid grey
    "gamma": 1.4,               # gamma 1.4 or 1/1.4
    "blur_frac": 0.02,          # Gaussian blur sigma = 2% of a piece width
    "noise": 8.0,               # camera noise sigma, grey levels at the final resolution
    "glare_area": 0.10,         # 2 glare spots, each covering 10% of a piece
    "reflection": 0.40,         # a reflection like the real one: a 290x105 px patch (at 1920x1080) anywhere on the
                                # stacks, brightness up and colour washed out = mixed with white at this strength
}
REFLECTION_SIZE = (290, 105)    # px at 1920 px picture width (measured on machine_correct_new_01.jpg)
ARCHIVE_TILES = Path(__file__).resolve().parent.parent / "archive_old_cards" / "tiles"


@dataclass
class Scene:
    plate: np.ndarray
    pieces: list                 # 9 BGR rectangles (cells 1..9)
    centers: list                # 9 (x, y) centres in the photo
    sizes: list                  # 9 (w, h)
    panel_corners: np.ndarray
    piece_w: float
    piece_h: float
    limits: list = field(default_factory=list)   # per slot (left, right) image x a piece may not cross (dividers)
    seg: dict = field(repr=False, default=None)


def _quad_size(q):
    q = np.float32(q)
    return (int(round((np.linalg.norm(q[1] - q[0]) + np.linalg.norm(q[2] - q[3])) / 2)),
            int(round((np.linalg.norm(q[3] - q[0]) + np.linalg.norm(q[2] - q[1])) / 2)))


def build_scene(img, cfg, profile="camera", pieces_dir=None):
    """pieces_dir: take the 9 piece pictures from these tiles (tile_1.png ...) instead of cutting them from `img`:
    the reference tiles are repainted where the photo has a reflection, and a picture made of them matches what a
    photo WITHOUT that reflection would show. Positions and sizes always come from `img`."""
    seg = S.segment(img, cfg, profile)
    pieces, centers, sizes = [], [], []
    for s in seg["slices"]:
        q = np.float32(s["quad_px"])
        w, h = _quad_size(q)
        M = cv2.getPerspectiveTransform(q, np.float32([[0, 0], [w, 0], [w, h], [0, h]]))
        piece = cv2.warpPerspective(img, M, (w, h))
        if pieces_dir is not None:
            t = cv2.imread(str(Path(pieces_dir) / ("tile_%d.png" % s["cell"])))
            if t is None:
                raise FileNotFoundError("tile_%d.png missing in %s" % (s["cell"], pieces_dir))
            piece = cv2.resize(t, (w, h), interpolation=cv2.INTER_AREA)
        pieces.append(piece)
        centers.append(tuple(q.mean(axis=0)))
        sizes.append((w, h))
    # plate: the stacks painted over from the surrounding plywood (inpainting at 1/4 size, then light grain noise)
    H, W = img.shape[:2]
    cover = np.zeros((H, W), np.uint8)
    for s in seg["slices"]:
        cv2.fillPoly(cover, [np.int32(np.round(s["quad_px"]))], 255)
    cover = cv2.dilate(cover, np.ones((31, 31), np.uint8))       # piece borders reach a little past the slices
    small = cv2.resize(img, (W // 4, H // 4), interpolation=cv2.INTER_AREA)
    small_mask = cv2.resize(cover, (W // 4, H // 4), interpolation=cv2.INTER_NEAREST)
    filled = cv2.resize(cv2.inpaint(small, small_mask, 7, cv2.INPAINT_TELEA), (W, H), interpolation=cv2.INTER_CUBIC)
    grain = np.random.default_rng(7).normal(0, 4, (H, W, 1)).astype(np.float32)
    filled = np.clip(filled.astype(np.float32) + grain, 0, 255).astype(np.uint8)
    plate = img.copy()
    plate[cover > 0] = filled[cover > 0]
    pw = float(np.median([s[0] for s in sizes]))
    ph = float(np.median([s[1] for s in sizes]))
    # dividers: a piece cannot slide through them (half the strip width ~1.5% of the panel width)
    geo, region = seg["geo"], seg["region"]
    half = 0.015 * geo["wr"]
    limits = []
    for s in seg["slices"]:
        cy = (s["rect"][1] + s["rect"][3]) / 2.0
        xs = [S.to_image(geo, [[S.u_to_x(geo, u) + d, cy]])[0][0] for u in region["divider_u"] for d in (-half, half)]
        col = (s["cell"] - 1) % 3
        left = (-1e9, xs[1], xs[3])[col]
        right = (xs[0], xs[2], 1e9)[col]
        limits.append((left, right))
    return Scene(plate, pieces, centers, sizes, np.float32(region["panel_corners_px"]), pw, ph, limits, seg)


# ------------------------------------------------------------------ arrangements
def correct():
    return [(c, 0) for c in range(1, 10)]


def swap(a, b):
    arr = correct()
    arr[a - 1], arr[b - 1] = (b, 0), (a, 0)
    return arr


def turned(cell, deg):
    arr = correct()
    arr[cell - 1] = (cell, deg)
    return arr


def blank(cell):
    arr = correct()
    arr[cell - 1] = ("blank", 0)
    return arr


def foreign(cell, old_tile):
    """A card that does not belong to this puzzle in `cell`: tile `old_tile` of the OLD card set (archive)."""
    arr = correct()
    arr[cell - 1] = ("foreign:%d" % old_tile, 0)
    return arr


def missing(*cells):
    arr = correct()
    for c in cells:
        arr[c - 1] = ("missing", 0)
    return arr


def moved(cell, tilt_deg=0.0, shift_x_frac=0.0, shift_y_frac=0.0):
    """The correct card in `cell`, but tilted / shifted on its own (NOT stopped by the dividers)."""
    arr = correct()
    arr[cell - 1] = (cell, 0, {"tilt_deg": tilt_deg, "shift_x_frac": shift_x_frac, "shift_y_frac": shift_y_frac})
    return arr


def _foreign_card(name, w, h):
    t = cv2.imread(str(ARCHIVE_TILES / ("tile_%s.png" % name.split(":")[1])))
    if t is None:
        raise FileNotFoundError("foreign card %s: %s missing" % (name, ARCHIVE_TILES))
    return cv2.resize(t, (w, h), interpolation=cv2.INTER_AREA)


def _blank_card(w, h, rng):
    card = np.full((h, w, 3), (215, 218, 222), np.uint8)
    card = cv2.add(card, rng.integers(0, 10, card.shape, dtype=np.uint8))
    cv2.rectangle(card, (0, 0), (w - 1, h - 1), (150, 150, 150), 2)
    return card


# ------------------------------------------------------------------ perturbations
def perturbation(name, level, sign=1, seed=0):
    """One factor at `level` (0.5, 1.0, 1.5 = 50/100/150% of the design target). name='combined' = all."""
    p = {}
    names = list(TARGETS) if name == "combined" else [name]
    rng = np.random.default_rng(seed)
    for n in names:
        sg = sign if name != "combined" else (1 if rng.random() < 0.5 else -1)
        p[n] = (level * TARGETS[n], sg)
    p["_seed"] = seed
    return p


def _alt(i):
    return 1 if i % 2 == 0 else -1


def render(scene, arrangement, pert=None, out_size=None, seed=0):
    """Draw the arrangement on the plate, then apply the perturbations. out_size = (w, h) of the camera."""
    pert = pert or {}
    rng = np.random.default_rng(seed + 1000 * int(pert.get("_seed", 0)))
    img = scene.plate.copy()
    H, W = img.shape[:2]
    pw, ph = scene.piece_w, scene.piece_h
    for slot in range(9):                     # top row first, lower rows drawn over it (overlaps)
        src, deg = arrangement[slot][:2]
        own = arrangement[slot][2] if len(arrangement[slot]) > 2 else {}
        w, h = scene.sizes[slot]
        if src == "missing":
            continue
        if src == "blank":
            piece = _blank_card(w, h, rng)
        elif isinstance(src, str) and src.startswith("foreign:"):
            piece = _foreign_card(src, w, h)
        else:
            piece = scene.pieces[src - 1]
            if ROT[deg] is not None:
                piece = cv2.rotate(piece, ROT[deg])
            piece = cv2.resize(piece, (w, h), interpolation=cv2.INTER_AREA)
        col, row = slot % 3, slot // 3
        cx, cy = scene.centers[slot]
        angle = 0.0
        if "tilt_deg" in pert:
            mag, sg = pert["tilt_deg"]
            angle = sg * mag * _alt(slot + row)
        if "shift_x_frac" in pert:          # sideways slack, stopped by the dividers (a real piece cannot pass them)
            mag, sg = pert["shift_x_frac"]
            d = sg * mag * pw * _alt(slot)
            left, right = scene.limits[slot]
            if d > 0:
                d = min(d, max(0.0, right - (cx + w / 2.0)))
            else:
                d = max(d, min(0.0, left - (cx - w / 2.0)))
            cx += d
        if "stack_y_frac" in pert:
            mag, sg = pert["stack_y_frac"]
            cy += sg * mag * ph * (1, -1, 0)[col]
        angle += own.get("tilt_deg", 0.0)
        cx += own.get("shift_x_frac", 0.0) * pw
        cy += own.get("shift_y_frac", 0.0) * ph
        if "cut_frac" in pert:              # hand-cut size: pieces taller/shorter, centres fixed -> gaps/overlaps
            mag, sg = pert["cut_frac"]
            f = 1 + sg * mag * _alt(row)
            piece = cv2.resize(piece, (w, max(4, int(round(h * f)))), interpolation=cv2.INTER_AREA)
        ph_, pw_ = piece.shape[:2]
        M = cv2.getRotationMatrix2D((pw_ / 2.0, ph_ / 2.0), angle, 1.0)
        M[:, 2] += (cx - pw_ / 2.0, cy - ph_ / 2.0)
        warped = cv2.warpAffine(piece, M, (W, H), flags=cv2.INTER_LINEAR)
        alpha = cv2.warpAffine(np.full((ph_, pw_), 255, np.uint8), M, (W, H), flags=cv2.INTER_LINEAR)
        a = (alpha.astype(np.float32) / 255.0)[..., None]
        img = (img * (1 - a) + warped * a).astype(np.uint8)

    if "glare_area" in pert:
        mag, _ = pert["glare_area"]
        for slot in rng.choice(9, size=2, replace=False):
            cx, cy = scene.centers[slot]
            area = mag * pw * ph
            ax = np.sqrt(area / np.pi * 1.6)
            ay = area / (np.pi * ax)
            gx = cx + rng.uniform(-0.2, 0.2) * pw
            gy = cy + rng.uniform(-0.2, 0.2) * ph
            yy, xx = np.mgrid[0:H, 0:W].astype(np.float32)
            d = ((xx - gx) / ax) ** 2 + ((yy - gy) / ay) ** 2
            a = np.clip(1.6 - d, 0, 1)[..., None]                    # flat white core, soft edge
            img = (img * (1 - a) + 255 * a).astype(np.uint8)

    if "reflection" in pert:                  # one real-size reflection patch somewhere on the stacks
        mag, _ = pert["reflection"]
        sc = W / 1920.0
        rw, rh = REFLECTION_SIZE[0] * sc, REFLECTION_SIZE[1] * sc
        c = scene.panel_corners
        gx = rng.uniform(c[:, 0].min() + rw / 4, c[:, 0].max() - rw / 4)
        gy = rng.uniform(c[:, 1].min() + rh / 2, c[:, 1].max() - rh / 2)
        a = np.zeros((H, W), np.float32)
        cv2.rectangle(a, (int(gx - rw / 2), int(gy - rh / 2)), (int(gx + rw / 2), int(gy + rh / 2)), 1.0, -1)
        a = (cv2.GaussianBlur(a, (0, 0), 3 * sc) * min(1.0, mag))[..., None]
        img = (img * (1 - a) + 235 * a).astype(np.uint8)

    corners = scene.panel_corners
    centre = corners.mean(axis=0)
    if "scale" in pert:
        mag, sg = pert["scale"]
        M = cv2.getRotationMatrix2D(tuple(map(float, centre)), 0, 1 + sg * mag)
        img = cv2.warpAffine(img, M, (W, H), borderMode=cv2.BORDER_REPLICATE)
    if "perspective_frac" in pert:
        mag, sg = pert["perspective_frac"]
        d = sg * mag * np.linalg.norm(corners[1] - corners[0])
        moved = corners + np.float32([[d, 0], [-d, 0], [d * 0.3, 0], [-d * 0.3, 0]])   # keystone
        Hm = cv2.getPerspectiveTransform(corners, moved)
        img = cv2.warpPerspective(img, Hm, (W, H), borderMode=cv2.BORDER_REPLICATE)
    f = img.astype(np.float32)
    if "gamma" in pert:
        mag, sg = pert["gamma"]
        g = mag ** sg if mag > 0 else 1.0
        f = 255.0 * (np.clip(f, 0, 255) / 255.0) ** g
    if "contrast" in pert:
        mag, sg = pert["contrast"]
        f = 128 + (f - 128) * (1 + sg * mag)
    if "brightness" in pert:
        mag, sg = pert["brightness"]
        f = f + sg * mag
    img = np.clip(f, 0, 255).astype(np.uint8)
    if "blur_frac" in pert:
        mag, _ = pert["blur_frac"]
        sigma = mag * pw
        if sigma > 0.3:
            img = cv2.GaussianBlur(img, (0, 0), sigma)
    if out_size is not None and (W, H) != tuple(out_size):
        img = cv2.resize(img, tuple(out_size), interpolation=cv2.INTER_AREA)
    if "noise" in pert:
        mag, _ = pert["noise"]
        n = rng.normal(0, mag, img.shape).astype(np.float32)
        img = np.clip(img.astype(np.float32) + n, 0, 255).astype(np.uint8)
    return img


# ------------------------------------------------------------------ the synthetic wrong set (step 7)
WRONG_SET = [
    # name, arrangement, wrong cells, how it was made
    ("synthetic_invalid_swap-in-column_2-5", swap(2, 5), [2, 5], "cells 2 and 5 swapped (same column)"),
    ("synthetic_invalid_swap-in-column_1-4", swap(1, 4), [1, 4], "cells 1 and 4 swapped (same column)"),
    ("synthetic_invalid_swap-in-column_6-9", swap(6, 9), [6, 9], "cells 6 and 9 swapped (same column)"),
    ("synthetic_invalid_swap-in-column_5-8", swap(5, 8), [5, 8], "cells 5 and 8 swapped (same column)"),
    ("synthetic_invalid_swap-between-columns_2-4", swap(2, 4), [2, 4],
     "cells 2 and 4 swapped (different columns; the most similar pair in step 4)"),
    ("synthetic_invalid_swap-between-columns_1-9", swap(1, 9), [1, 9], "cells 1 and 9 swapped (different columns)"),
    ("synthetic_invalid_swap-between-columns_4-6", swap(4, 6), [4, 6], "cells 4 and 6 swapped (different columns)"),
    ("synthetic_invalid_rot180_5", turned(5, 180), [5], "cell 5 turned 180 degrees"),
    ("synthetic_invalid_rot180_9", turned(9, 180), [9], "cell 9 turned 180 degrees"),
    ("synthetic_invalid_rot180_4", turned(4, 180), [4], "cell 4 turned 180 degrees"),
    ("synthetic_invalid_rot90_1", turned(1, 90), [1], "cell 1 turned 90 degrees, squeezed into its slot"),
    ("synthetic_invalid_rot90_5", turned(5, 90), [5], "cell 5 turned 90 degrees, squeezed into its slot"),
    ("synthetic_invalid_blank_7", blank(7), [7], "cell 7 replaced by a blank grey card"),
    ("synthetic_invalid_blank_5", blank(5), [5], "cell 5 replaced by a blank grey card"),
    ("synthetic_invalid_swap-in-column_3-6", swap(3, 6), [3, 6], "cells 3 and 6 swapped (same column)"),
    ("synthetic_invalid_swap-between-columns_7-8", swap(7, 8), [7, 8], "cells 7 and 8 swapped (different columns)"),
    ("synthetic_invalid_swap-between-columns_3-7", swap(3, 7), [3, 7], "cells 3 and 7 swapped (different columns)"),
    ("synthetic_invalid_foreign_3", foreign(3, 5), [3], "cell 3 replaced by a foreign card (old card set, tile 5)"),
    ("synthetic_invalid_foreign_8", foreign(8, 1), [8], "cell 8 replaced by a foreign card (old card set, tile 1)"),
]
CORRECT_NAME = "synthetic_valid_recomposed"
BLACK_NAME = "synthetic_error_black-frame"
