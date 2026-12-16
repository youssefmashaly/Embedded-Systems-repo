r"""
card_synth.py - SYNTHETIC test pictures of the 9-card machine, with reflections. NOT real photos, NOT evidence for
the real machine: they show how much haze / glare / blur / movement the check survives, and where it stops.

A picture = background + cards + camera move + reflections + light + blur + noise (+ mirror):
  backgrounds   "hw"     the new reference photo with the cards painted out (inpainting)
                "old"    the photo in front of the old background, cards painted out
                "random" the same panel, everything outside the 3 channels replaced by random stripes / blobs / noise
  card pictures "tiles"  the clean card tiles through a random camera colour model (weak contrast, colour cast)
                "hw" / "old"  the cards as the laptop camera really saw them, cut out of that photo
  an arrangement = 9 entries, one per cell: (tile 1-9, turn 0/90/180/270[, "flip"]), None = no card,
                 ("old", n) = card n of the old card set: the SAME pictures in an older print, so in its own cell it
                 counts as the right card; ("photo", n) = a piece of the room photo, ("art", n) = random picture,
                 ("blank",) = a white card
Every factor has a strength in FULL units (1.0 = the design target in TARGETS); draw() picks random strengths.
"""
from pathlib import Path

import cv2
import numpy as np

from vision import cards as C
from vision import segmentation as S

VISION_DIR = Path(__file__).resolve().parent
FOREIGN_DIR = VISION_DIR.parent / "archive_old_cards" / "tiles"
PHOTOS = {"hw": (VISION_DIR / "reference" / "machine_correct_hw_01.jpg", ("regions", "camera")),
          "old": (VISION_DIR / "test_images" / "correct_old_background_01.jpg", ("archived_regions", "camera_laptop_old"))}

TARGETS = {                  # strength 1.0 of every factor
    "haze": 0.60,            # soft milky gradient over the acrylic: up to 60% veil at its strongest side
    "veil": 0.25,            # the same veil everywhere
    "windows": 0.35,         # 1-3 window-shaped bright patches, together this share of the acrylic area
    "streaks": 0.60,         # 2-4 vertical bright lines / bands, up to 60% veil
    "spots": 3,              # small burnt-out lamp spots
    "tint": 0.18,            # bluish or warm light: red / blue gain +-18%
    "brightness": 40.0,      # +-40 grey levels
    "contrast": 0.30,        # x (1 +- 0.30)
    "gamma": 1.4,            # 1.4 or 1 / 1.4
    "blur": 3.0,             # blur sigma, pixels at 1920 x 1080
    "noise": 8.0,            # camera noise sigma, grey levels
    "shift_x": 230.0,        # camera moved sideways: 12% of the picture width
    "shift_y": 130.0,        # up / down: 12% of the picture height
    "roll": 4.0,             # camera turned, degrees
    "scale": 0.10,           # camera 10% nearer / farther
    "perspective": 0.04,     # keystone, share of the panel width
    "card_tilt": 8.0,        # every card tilted on its own, degrees
    "card_shift": 0.12,      # every card shifted on its own, share of its width / height
}
REFLECTIONS = ("haze", "veil", "windows", "streaks", "spots")
CAMERA = ("tint", "brightness", "contrast", "gamma", "blur", "noise")
MOVES = ("shift_x", "shift_y", "roll", "scale", "perspective", "card_tilt", "card_shift")

CORRECT = [(c, 0) for c in range(1, 10)]


def region_of(cfg, name):
    top, prof = PHOTOS[name][1]
    return cfg[top][prof]


class World:
    """Everything that is loaded once: plates, card pictures, regions."""

    def __init__(self, cfg=None):
        self.cfg = cfg or S.load_config()
        self.tiles = C.load_tiles()
        self.foreign = [cv2.imread(str(FOREIGN_DIR / ("tile_%d.png" % n))) for n in range(1, 10)]
        self.plates, self.slices, self.quads, self.panel, self.region = {}, {}, {}, {}, {}
        for name, (path, _) in PHOTOS.items():
            img = cv2.imread(str(path))
            if img is None:
                raise FileNotFoundError(path)
            reg = region_of(self.cfg, name)
            q = np.float32(reg["cell_quads_px"])
            self.region[name], self.quads[name] = reg, q
            self.panel[name] = np.float32(reg["panel_corners_px"])
            self.slices[name] = [self._cut(img, k) for k in q]
            H, W = img.shape[:2]
            cover = np.zeros((H, W), np.uint8)
            for k in q:
                cv2.fillPoly(cover, [np.int32(np.round(k))], 255)
            cover = cv2.dilate(cover, np.ones((31, 31), np.uint8))
            small = cv2.inpaint(cv2.resize(img, (W // 4, H // 4), interpolation=cv2.INTER_AREA),
                                cv2.resize(cover, (W // 4, H // 4), interpolation=cv2.INTER_NEAREST), 7, cv2.INPAINT_TELEA)
            fill = cv2.resize(small, (W, H), interpolation=cv2.INTER_CUBIC).astype(np.float32)
            fill += np.random.default_rng(7).normal(0, 4, (H, W, 1))
            plate = img.copy()
            plate[cover > 0] = np.clip(fill, 0, 255).astype(np.uint8)[cover > 0]
            self.plates[name] = plate

    @staticmethod
    def _cut(img, quad):
        w = int(round(np.linalg.norm(quad[1] - quad[0])))
        h = int(round(np.linalg.norm(quad[3] - quad[0])))
        M = cv2.getPerspectiveTransform(np.float32(quad), np.float32([[0, 0], [w, 0], [w, h], [0, h]]))
        return cv2.warpPerspective(img, M, (w, h))

    def card(self, entry, source, rng):
        if entry[0] == "blank":
            return np.full((240, 150, 3), (215, 218, 222), np.uint8)
        if entry[0] == "old":
            img = self.foreign[entry[1] - 1]
        elif entry[0] == "photo":                    # things that are really in the room: a hard "foreign card"
            g = np.random.default_rng(entry[1])
            x, y = int(g.integers(0, 340)), int(g.integers(0, 840))
            src = self.plates[("hw", "old")[entry[1] % 2]]
            img = src[y:y + 240, (x if g.random() < 0.5 else 1920 - 150 - x):][:, :150]
        elif entry[0] == "art":
            img = random_background(np.random.default_rng(entry[1]), (150, 240))
        else:
            img = (self.tiles if source == "tiles" else self.slices[source])[entry[0] - 1]
            turn = C.ROT[entry[1]]
            if turn is not None:
                img = cv2.rotate(img, turn)
            if len(entry) > 2 and entry[2] == "flip":
                img = cv2.flip(img, 1)
        return img


# ------------------------------------------------------------------ arrangements
def arrangement(*changes):
    """The correct puzzle with changes: (cell, entry) pairs."""
    arr = list(CORRECT)
    for cell, entry in changes:
        arr[cell - 1] = entry
    return arr


def swap(a, b):
    return arrangement((a, (b, 0)), (b, (a, 0)))


def columns(order):
    """order = which column's cards stand in column 1, 2, 3 (0 = empty)."""
    return [None if order[c] == 0 else (3 * r + order[c], 0) for r in range(3) for c in range(3)]


def drop(arr):
    """Cards slide down in their channel when a lower card is missing."""
    out = [None] * 9
    for c in range(3):
        have = [arr[3 * r + c] for r in range(3) if arr[3 * r + c] is not None]
        for k, e in enumerate(reversed(have)):
            out[3 * (2 - k) + c] = e
    return out


def draw(rng, names, level=1.0):
    """Random strengths (0 .. level) for the named factors; signed factors get a random sign."""
    return {n: float(rng.uniform(0, level) * (1 if rng.random() < 0.5 else -1)) for n in names}


# ------------------------------------------------------------------ reflections
def _soft_rect(size, quad, soft):
    w, h = size
    a = np.zeros((h // 4, w // 4), np.float32)
    cv2.fillConvexPoly(a, np.int32(np.round(np.float32(quad) / 4)), 1.0)
    return cv2.resize(cv2.GaussianBlur(a, (0, 0), max(0.6, soft / 4)), (w, h), interpolation=cv2.INTER_LINEAR)


def reflections(size, panel, p, rng):
    """Veil picture (h, w, 3), 0..1+: how much light the acrylic adds at every pixel."""
    w, h = size
    veil = np.zeros((h, w, 3), np.float32)
    x0, y0 = panel.min(axis=0)
    x1, y1 = panel.max(axis=0)
    pw, ph = x1 - x0, y1 - y0

    def colour():
        c = np.float32([1.0, 0.97, 0.94])
        k = rng.uniform(-0.12, 0.12)
        return c * np.float32([1 + k, 1, 1 - k])
    if p.get("veil"):
        veil += abs(p["veil"]) * TARGETS["veil"] * colour()
    if p.get("haze"):
        t = rng.uniform(0, 2 * np.pi)
        yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
        g = ((xx - (x0 + x1) / 2) / pw * np.cos(t) + (yy - (y0 + y1) / 2) / ph * np.sin(t)) + 0.5
        veil += (np.clip(g, 0, 1) * abs(p["haze"]) * TARGETS["haze"])[..., None] * colour()
    if p.get("windows"):
        share = abs(p["windows"]) * TARGETS["windows"]
        parts = rng.dirichlet(np.ones(int(rng.integers(1, 4))) * 2) * share
        for s in parts:
            asp = rng.uniform(0.5, 2.2)
            ww, wh = np.sqrt(s * pw * ph / asp), np.sqrt(s * pw * ph * asp)
            wh = min(wh, ph)
            ww = min(s * pw * ph / wh, pw)
            cx, cy = rng.uniform(x0 + ww / 2, x1 - ww / 2 + 1), rng.uniform(y0 + wh / 2, y1 - wh / 2 + 1)
            sk = rng.uniform(-0.15, 0.15) * ww
            q = [[cx - ww / 2 + sk, cy - wh / 2], [cx + ww / 2 + sk, cy - wh / 2],
                 [cx + ww / 2 - sk, cy + wh / 2], [cx - ww / 2 - sk, cy + wh / 2]]
            a = _soft_rect(size, q, rng.uniform(3, 18)) * rng.uniform(0.4, 1.15)
            if rng.random() < 0.6:                            # window bars / things outside seen in the reflection
                step = rng.uniform(0.2, 0.5) * ww
                xs = np.arange(w, dtype=np.float32)
                a = a * (1 - rng.uniform(0.2, 0.7) * (np.sin(2 * np.pi * (xs - cx) / step) > 0.75))[None, :]
            veil += a[..., None] * colour()
    if p.get("streaks"):
        xs = np.arange(w, dtype=np.float32)
        for _ in range(int(rng.integers(2, 5))):
            cx, sw = rng.uniform(x0, x1), rng.uniform(4, 45)
            a = np.exp(-((xs - cx) / sw) ** 2) * abs(p["streaks"]) * TARGETS["streaks"] * rng.uniform(0.5, 1)
            veil += a[None, :, None] * colour()
    if p.get("spots"):
        for _ in range(int(np.ceil(abs(p["spots"]) * TARGETS["spots"]))):
            c = (int(rng.uniform(x0, x1)) // 4, int(rng.uniform(y0, y1)) // 4)
            a = np.zeros((h // 4, w // 4), np.float32)
            cv2.ellipse(a, c, (int(rng.uniform(2, 8)), int(rng.uniform(2, 10))), 0, 0, 360, 2.0, -1)
            veil += cv2.resize(cv2.GaussianBlur(a, (0, 0), 2), (w, h))[..., None]
    return veil


# ------------------------------------------------------------------ one picture
def random_background(rng, size):
    """Something that is not a card: stripes, blobs, noise of any colour."""
    w, h = size
    small = rng.integers(0, 256, (int(rng.integers(3, 14)), int(rng.integers(3, 20)), 3), dtype=np.uint8)
    img = cv2.resize(small, size, interpolation=[cv2.INTER_NEAREST, cv2.INTER_LINEAR, cv2.INTER_CUBIC][rng.integers(3)])
    for _ in range(int(rng.integers(3, 14))):
        col = tuple(int(v) for v in rng.integers(0, 256, 3))
        a = (int(rng.integers(0, w)), int(rng.integers(0, h)))
        b = (int(rng.integers(0, w)), int(rng.integers(0, h)))
        if rng.random() < 0.5:
            cv2.rectangle(img, a, b, col, int(rng.choice([-1, 4, 15])))
        else:
            cv2.circle(img, a, int(rng.integers(10, 250)), col, int(rng.choice([-1, 4, 15])))
    return img


def render(world, arr, p=None, seed=0, plate="hw", source="tiles", mirror=False):
    """One camera picture (1920 x 1080). plate: hw / old / random. The region that belongs to it: region(plate)."""
    p = p or {}
    rng = np.random.default_rng(seed)
    base = "hw" if plate == "random" else plate
    img = world.plates[base]
    H, W = img.shape[:2]
    quads, panel = world.quads[base], world.panel[base]
    if plate == "random":
        bg = random_background(rng, (W, H))
        keep = np.zeros((H, W), np.uint8)
        cv2.fillConvexPoly(keep, np.int32(np.round(panel)), 1)
        img = np.where(keep[..., None] > 0, img, bg)
    img = img.copy()
    look = None
    if source == "tiles":                        # how a weak camera sees the clean cards: less contrast, colour cast
        gain = rng.uniform(0.50, 0.95)
        look = (gain * rng.uniform(0.92, 1.08, 3), rng.uniform(10, 60) + rng.uniform(-8, 8, 3))
    pw, ph = C.CARD[0] * 2, C.CARD[1] * 2
    for i in range(9):                           # upper cards first, the lower ones overlap them
        if arr[i] is None:
            continue
        card = world.card(arr[i], source, rng)
        h, w = card.shape[:2]
        q = quads[i]
        c = q.mean(axis=0)
        t = np.radians(rng.uniform(-1.5, 1.5) + p.get("card_tilt", 0) * TARGETS["card_tilt"] * rng.choice([-1, 1]))
        R = np.float32([[np.cos(t), -np.sin(t)], [np.sin(t), np.cos(t)]])
        sh = p.get("card_shift", 0) * TARGETS["card_shift"]
        d = np.float32([sh * pw * rng.choice([-1, 1]) + rng.uniform(-4, 4), sh * ph * rng.choice([-1, 0, 1]) + rng.uniform(-3, 3)])
        q2 = (q - c) * rng.uniform(0.985, 1.015) @ R.T + c + d
        bx, by = np.maximum(np.floor(q2.min(axis=0)).astype(int), 0)
        ex, ey = np.ceil(q2.max(axis=0)).astype(int)
        box = img[by:ey, bx:ex]
        M = cv2.getPerspectiveTransform(np.float32([[0, 0], [w, 0], [w, h], [0, h]]), np.float32(q2 - (bx, by)))
        warped = cv2.warpPerspective(card, M, (box.shape[1], box.shape[0]), flags=cv2.INTER_LINEAR)
        alpha = cv2.warpPerspective(np.full((h, w), 255, np.uint8), M, (box.shape[1], box.shape[0]))
        if look is not None:
            warped = np.clip(warped * look[0] + look[1], 0, 255).astype(np.uint8)
        box[alpha > 127] = warped[alpha > 127]
    # camera move (the machine moves in the picture), then the acrylic reflections at the new place
    mid = panel.mean(axis=0)
    M = np.eye(3)
    A = cv2.getRotationMatrix2D(tuple(map(float, mid)), p.get("roll", 0) * TARGETS["roll"],
                                1 + p.get("scale", 0) * TARGETS["scale"])
    A[:, 2] += (p.get("shift_x", 0) * TARGETS["shift_x"], p.get("shift_y", 0) * TARGETS["shift_y"])
    M[:2] = A
    if p.get("perspective"):
        d = p["perspective"] * TARGETS["perspective"] * np.linalg.norm(panel[1] - panel[0])
        k = rng.uniform(-1, 1, (4, 2)) * 0.4 * abs(d) + np.float32([[d, 0], [-d, 0], [0, 0], [0, 0]])
        M = M @ cv2.getPerspectiveTransform(panel, np.float32(panel + k))
    if not np.allclose(M, np.eye(3)):
        img = cv2.warpPerspective(img, M, (W, H), borderMode=cv2.BORDER_REPLICATE)
        panel = cv2.perspectiveTransform(np.float32(panel).reshape(-1, 1, 2), M).reshape(-1, 2)
    f = img.astype(np.float32)
    if any(p.get(n) for n in REFLECTIONS):
        veil = reflections((W, H), panel, p, rng)
        f = f + veil * 250.0 * (1 - 0.5 * f / 255.0)          # light is added; bright places gain a little less
    if p.get("tint"):
        k = p["tint"] * TARGETS["tint"]
        f = f * np.float32([1 + k, 1, 1 - k])
    if p.get("gamma"):
        f = 255.0 * (np.clip(f, 0, 500) / 255.0) ** (TARGETS["gamma"] ** p["gamma"])      # light above white stays white
    if p.get("contrast"):
        f = 128 + (f - 128) * (1 + p["contrast"] * TARGETS["contrast"])
    if p.get("brightness"):
        f = f + p["brightness"] * TARGETS["brightness"]
    img = np.clip(f, 0, 255).astype(np.uint8)
    if p.get("blur") and abs(p["blur"]) * TARGETS["blur"] > 0.3:
        img = cv2.GaussianBlur(img, (0, 0), abs(p["blur"]) * TARGETS["blur"])
    if p.get("noise"):
        n = np.zeros(img.shape, np.int16)
        cv2.setRNGSeed(int(seed) % 2**31)
        cv2.randn(n, 0, abs(p["noise"]) * TARGETS["noise"])
        img = np.clip(img.astype(np.int16) + n, 0, 255).astype(np.uint8)
    return cv2.flip(img, 1) if mirror else img


def region_for(world, plate):
    return world.region["hw" if plate == "random" else plate]
