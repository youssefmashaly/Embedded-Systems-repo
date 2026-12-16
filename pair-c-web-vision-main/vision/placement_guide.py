r"""
placement_guide.py - marker placement drawing + camera placement numbers for the moving camera (vision/rectify.py).

Run (from pair-c-web-vision-main, venv active):
    python vision\placement_guide.py            (writes docs\MARKER_PLACEMENT.png and prints the camera table)
    python vision\placement_guide.py --no-png   (only the camera table)

Inputs = Ahmed's APPROXIMATE measurements (2026-12-13, docs/MACHINE_MEASUREMENTS.md, not measured by Pair C) and the
ASSUMED 70 degree field of view of the camera (NOT VERIFIED). The camera table is a pinhole-camera computation that runs
the REAL gate code (rectify.homography) on computed marker corners: it is NOT a measurement. `rectify.py --live` on
the real machine is what confirms it.
"""
import argparse
import copy
import json
import sys
from pathlib import Path

import cv2
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from vision import rectify as R  # noqa: E402

CONFIG = ROOT / "vision" / "vision_config.json"
OUT_PNG = ROOT / "docs" / "MARKER_PLACEMENT.png"

# ---- Ahmed's approximate numbers (cm) + the chosen placement ------------------------------------------------------
PANEL_W = 29.5          # 29-30 cm
PANEL_H = 29.5          # 29-30 cm
STRIP_W = 5.0           # each outer strip
CARD_W, CARD_H = 4.0, 7.0
STACK_H = 3 * CARD_H    # cards stand on the bottom of the channels (assumed)
STICKER = 4.0           # 30 mm marker + 5 mm white border
MARKER = 3.0
TOP_GAP = 3.0           # top edge of the top stickers, below the top edge of the acrylic
BOTTOM_GAP = 3.0        # bottom edge of the bottom stickers, above the bottom edge of the acrylic
ROI_BELOW = 0.02        # regions.camera roi_extend_below_frac

FRAME = (1920, 1080)
HFOV = 70.0             # ASSUMED, NOT VERIFIED
REF_DISTANCE = 45.0     # suggested distance for the reference photo (cm, lens to acrylic): widest live window


def sticker_centres():
    """Sticker centres in panel cm (x right, y down, origin = top-left corner of the acrylic)."""
    xl, xr = STRIP_W / 2.0, PANEL_W - STRIP_W / 2.0
    yt, yb = TOP_GAP + STICKER / 2.0, PANEL_H - BOTTOM_GAP - STICKER / 2.0
    return {0: (xl, yt), 1: (xr, yt), 2: (xr, yb), 3: (xl, yb)}


def card_area():
    x0, x1 = STRIP_W, PANEL_W - STRIP_W
    y0, y1 = PANEL_H - STACK_H, PANEL_H
    return np.float64([[x0, y0], [x1, y0], [x1, y1], [x0, y1]])


def aim_point():
    """Centre of what must be in view: top of the top stickers .. bottom of the check region."""
    y_top = TOP_GAP
    y_bot = PANEL_H + ROI_BELOW * STACK_H
    return PANEL_W / 2.0, (y_top + y_bot) / 2.0


# ---- pinhole camera -----------------------------------------------------------------------------------------------
def _rot(pitch, yaw, roll):
    p, y, r = np.radians([pitch, yaw, roll])
    rx = np.array([[1, 0, 0], [0, np.cos(p), -np.sin(p)], [0, np.sin(p), np.cos(p)]])
    ry = np.array([[np.cos(y), 0, np.sin(y)], [0, 1, 0], [-np.sin(y), 0, np.cos(y)]])
    rz = np.array([[np.cos(r), -np.sin(r), 0], [np.sin(r), np.cos(r), 0], [0, 0, 1]])
    return rz @ rx @ ry


def project(pts_cm, dist, pitch=0.0, yaw=0.0, roll=0.0, aim_err=(0.0, 0.0)):
    """Camera on a stand at `dist` cm from the aim point, pointed at it (turned by pitch/yaw/roll around it).
    aim_err = how far (cm) the camera actually points away from the aim point."""
    K = R.camera_matrix(FRAME, HFOV)
    ax, ay = aim_point()
    P = np.column_stack([np.asarray(pts_cm, float)[:, 0] - ax - aim_err[0],
                         np.asarray(pts_cm, float)[:, 1] - ay - aim_err[1],
                         np.zeros(len(pts_cm))])
    cam = (_rot(pitch, yaw, roll) @ P.T).T + [0, 0, dist]
    uv = (K @ cam.T).T
    return uv[:, :2] / uv[:, 2:3]


def square(c, side):
    x, y = c
    h = side / 2.0
    return [(x - h, y - h), (x + h, y - h), (x + h, y + h), (x - h, y + h)]


def model_cfg(base):
    """Config whose reference = the straight camera at REF_DISTANCE (what --store-reference would store)."""
    cfg = copy.deepcopy(base)
    rc = cfg["rectify"]
    rc["reference"] = {"image_size": list(FRAME), "synthetic": True, "marker_corners_px": {
        str(i): project(square(c, MARKER), REF_DISTANCE).tolist() for i, c in sticker_centres().items()}}
    region = dict(cfg["regions"][rc.get("profile", "camera")])
    region["image_size"] = list(FRAME)
    region["panel_corners_px"] = project(card_area(), REF_DISTANCE).tolist()
    cfg["regions"][rc.get("profile", "camera")] = region
    return cfg


def check(cfg, dist, pitch=0.0, yaw=0.0, roll=0.0, aim_err=(0.0, 0.0)):
    """None if every gate passes, else the short reason (first gate that fails)."""
    w, h = FRAME
    m = 5.0
    found = {}
    for i, c in sticker_centres().items():
        st = project(square(c, STICKER), dist, pitch, yaw, roll, aim_err)
        if (st[:, 0] < m).any() or (st[:, 0] > w - m).any() or (st[:, 1] < m).any() or (st[:, 1] > h - m).any():
            return "sticker %s outside the picture" % R.NAMES[i]
        found[i] = np.float32(project(square(c, MARKER), dist, pitch, yaw, roll, aim_err))
    try:
        R.homography(found, cfg, FRAME)
    except R.RectifyError as e:
        return str(e).split("(")[0].strip()
    return None


def distance_range(cfg, cases, lo=15.0, hi=120.0, step=0.5):
    """Distances where EVERY case passes, + the reason just outside each end."""
    ds = np.arange(lo, hi + step / 2, step)
    ok = []
    for d in ds:
        reasons = [check(cfg, d, *c[:3], aim_err=c[3]) for c in cases]
        ok.append(next((r for r in reasons if r), None))
    good = [d for d, r in zip(ds, ok) if r is None]
    if not good:
        return None
    a, b = min(good), max(good)
    near = ok[list(ds).index(a) - 1] if a > lo else "-"
    far = ok[list(ds).index(b) + 1] if b < hi else "-"
    return a, b, near, far


def simple_limits():
    """Plain formulas for a straight camera (no gates code)."""
    K = R.camera_matrix(FRAME, HFOV)
    f = K[0, 0]
    _, ref_cfg = None, None
    need_h = (PANEL_H + ROI_BELOW * STACK_H) - TOP_GAP          # stickers top .. check region bottom
    need_w = PANEL_W - 2 * (STRIP_W - STICKER) / 2.0            # sticker outer edges
    return {
        "f_px": f,
        "whole_acrylic_fits_cm": f * PANEL_H / (FRAME[1] - 10),
        "stickers_and_cards_fit_cm": max(f * need_h / (FRAME[1] - 10), f * need_w / (FRAME[0] - 10)),
        "marker_60px_cm": f * MARKER / 60.0,
        "ref_px_per_cm": f / REF_DISTANCE,
    }


def camera_table(base):
    cfg = model_cfg(base)
    _, g = R.settings(cfg)
    signs = [(a, b, c) for a in (1, -1) for b in (1, -1) for c in (1, -1)]
    t = base["rectify"]["targets"]
    P, Y, Ro = t["pitch_deg"], t["yaw_deg"], t["roll_deg"]
    rows = [
        ("camera straight, aimed at the centre", [(0, 0, 0, (0, 0))]),
        ("pitch +-%g only" % P, [(s * P, 0, 0, (0, 0)) for s in (1, -1)]),
        ("yaw +-%g only" % Y, [(0, s * Y, 0, (0, 0)) for s in (1, -1)]),
        ("roll +-%g only" % Ro, [(0, 0, s * Ro, (0, 0)) for s in (1, -1)]),
        ("pitch %g + yaw %g + roll %g together (all signs)" % (P, Y, Ro),
         [(a * P, b * Y, c * Ro, (0, 0)) for a, b, c in signs]),
        ("same + aimed up to 3 cm off centre",
         [(a * P, b * Y, c * Ro, (ex, ey)) for a, b, c in signs for ex in (-3, 3) for ey in (-3, 3)]),
    ]
    out = []
    for name, cases in rows:
        out.append((name, distance_range(cfg, cases)))
    return out, g


def print_report(base):
    s = simple_limits()
    print("ASSUMED field of view %.0f deg, %dx%d, f = %.0f px. NOT VERIFIED (pinhole computation, no camera)."
          % (HFOV, FRAME[0], FRAME[1], s["f_px"]))
    print("Straight camera, plain formulas:")
    print("  whole 29.5 cm acrylic fits in the 1080 px height from      %.1f cm" % s["whole_acrylic_fits_cm"])
    print("  the 4 stickers + the 3 card columns fit from              %.1f cm" % s["stickers_and_cards_fit_cm"])
    print("  30 mm marker is at least 60 px up to                        %.1f cm" % s["marker_60px_cm"])
    print("  reference photo at %.0f cm -> %.1f px/cm (marker %.0f px)"
          % (REF_DISTANCE, s["ref_px_per_cm"], s["ref_px_per_cm"] * MARKER))
    ax, ay = aim_point()
    print("Aim point: %.1f cm from the left edge, %.1f cm below the top edge of the acrylic (%.1f cm above its bottom)"
          % (ax, ay, PANEL_H - ay))
    rows, g = camera_table(base)
    print("Live distance range with ALL gates of rectify.homography (reference photo straight at %.0f cm):"
          % REF_DISTANCE)
    for name, r in rows:
        if r is None:
            print("  %-52s NONE" % name)
        else:
            print("  %-52s %5.1f - %5.1f cm   (nearer: %s | farther: %s)" % (name, r[0], r[1], r[2], r[3]))
    return rows


# ---- drawing ------------------------------------------------------------------------------------------------------
PX = 22                         # drawing pixels per cm
ML, MT = 230, 200               # margins


def P(x, y):
    return int(round(ML + x * PX)), int(round(MT + y * PX))


def text(img, s, xy, scale=0.7, color=(0, 0, 0), thick=2, center=False):
    (tw, th), _ = cv2.getTextSize(s, cv2.FONT_HERSHEY_SIMPLEX, scale, thick)
    x, y = xy
    if center:
        x -= tw // 2
    cv2.putText(img, s, (int(x), int(y)), cv2.FONT_HERSHEY_SIMPLEX, scale, color, thick, cv2.LINE_AA)


def arrow2(img, a, b, color=(0, 0, 200)):
    tip = min(0.45, 10.0 / max(1.0, float(np.hypot(b[0] - a[0], b[1] - a[1]))))     # 10 px arrow heads
    cv2.arrowedLine(img, a, b, color, 2, cv2.LINE_AA, tipLength=tip)
    cv2.arrowedLine(img, b, a, color, 2, cv2.LINE_AA, tipLength=tip)


def draw(camera_rows):
    W = ML + int(PANEL_W * PX) + 640
    H = MT + int(PANEL_H * PX) + 330
    img = np.full((H, W, 3), 255, np.uint8)
    red, blue, grey = (0, 0, 200), (170, 80, 0), (120, 120, 120)
    text(img, "MARKER PLACEMENT - front view, as the camera sees it (all sizes in cm)", (30, 45), 0.95, thick=2)
    text(img, "From Ahmed's APPROXIMATE measurements (2026-12-13). Not measured by Pair C. Stickers: 40 x 40 mm "
              "(30 mm marker + 5 mm white border).", (30, 80), 0.55, grey, 1)

    # carriage zone above the right strip
    cz0, cz1 = P(PANEL_W - STRIP_W - 4, -5.0), P(PANEL_W + 0.5, -0.6)
    ov = img.copy()
    cv2.rectangle(ov, cz0, cz1, (200, 200, 200), -1)
    img[:] = cv2.addWeighted(ov, 0.6, img, 0.4, 0)
    cv2.rectangle(img, cz0, cz1, grey, 1)
    text(img, "carriage + rail (above the acrylic, not on it):", (cz0[0] - 400, cz0[1] + 40), 0.5, grey, 1)
    text(img, "near HOME it is above the RIGHT strip. Camera", (cz0[0] - 400, cz0[1] + 63), 0.5, grey, 1)
    text(img, "high = it may cover the top of TR in the picture", (cz0[0] - 400, cz0[1] + 86), 0.5, grey, 1)

    # acrylic outline, strips, channels, cards
    cv2.rectangle(img, P(0, 0), P(PANEL_W, PANEL_H), (0, 0, 0), 3)
    for x in (STRIP_W, PANEL_W - STRIP_W):
        cv2.line(img, P(x, 0), P(x, PANEL_H), (0, 0, 0), 2)
    ca = card_area()
    inner = PANEL_W - 2 * STRIP_W
    chan = inner / 3.0
    for k in range(3):
        x0 = STRIP_W + k * chan
        for r in range(3):
            cx = x0 + chan / 2.0
            y1 = PANEL_H - r * CARD_H
            cv2.rectangle(img, P(cx - CARD_W / 2, y1 - CARD_H), P(cx + CARD_W / 2, y1), (215, 225, 235), -1)
            cv2.rectangle(img, P(cx - CARD_W / 2, y1 - CARD_H), P(cx + CARD_W / 2, y1), (160, 170, 180), 1)
        text(img, "channel %d" % (k + 1), P(x0 + chan / 2, PANEL_H - STACK_H - 0.6), 0.5, grey, 1, center=True)
    for k in (1, 2):
        cv2.line(img, P(STRIP_W + k * chan, 0), P(STRIP_W + k * chan, PANEL_H), grey, 1)
    text(img, "cards 4 x 7", P(PANEL_W / 2, PANEL_H - 3.5), 0.5, grey, 1, center=True)
    text(img, "LEFT strip", P(STRIP_W / 2, 12), 0.5, grey, 1, center=True)
    text(img, "RIGHT strip", P(PANEL_W - STRIP_W / 2, 12), 0.5, grey, 1, center=True)

    # stickers (real ArUco pictures)
    d = cv2.aruco.getPredefinedDictionary(cv2.aruco.DICT_4X4_50)
    for i, c in sticker_centres().items():
        a, b = P(c[0] - STICKER / 2, c[1] - STICKER / 2), P(c[0] + STICKER / 2, c[1] + STICKER / 2)
        cv2.rectangle(img, a, b, (255, 255, 255), -1)
        cv2.rectangle(img, a, b, (0, 0, 0), 1, cv2.LINE_AA)
        m0, m1 = P(c[0] - MARKER / 2, c[1] - MARKER / 2), P(c[0] + MARKER / 2, c[1] + MARKER / 2)
        side = m1[0] - m0[0]
        mk = cv2.aruco.generateImageMarker(d, i, side)
        img[m0[1]:m0[1] + side, m0[0]:m0[0] + side] = cv2.cvtColor(mk, cv2.COLOR_GRAY2BGR)
        lab = "%s = ID %d" % (R.NAMES[i], i)
        text(img, lab, (b[0] + 22 if i in (1, 2) else a[0] - 150, (a[1] + b[1]) // 2 + 8), 0.7, blue, 2)

    # dimensions
    yt = TOP_GAP
    xl = STRIP_W / 2
    arrow2(img, P(xl + 2.3, 0), P(xl + 2.3, yt))           # 3 cm top
    text(img, "3", (P(xl + 2.3, yt / 2)[0] + 6, P(0, yt / 2)[1] + 8), 0.75, red)
    yb = PANEL_H - BOTTOM_GAP
    arrow2(img, P(xl + 2.3, yb), P(xl + 2.3, PANEL_H))     # 3 cm bottom
    text(img, "3", (P(xl + 2.3, 0)[0] + 6, P(0, (yb + PANEL_H) / 2)[1] + 8), 0.75, red)
    # sticker 4 cm + 0.5 side gaps (left strip, top sticker)
    ys = TOP_GAP + STICKER + 0.6
    arrow2(img, P(0, ys), P(0.5, ys))
    arrow2(img, P(0.5, ys), P(4.5, ys))
    arrow2(img, P(4.5, ys), P(5.0, ys))
    text(img, "0.5", (P(0, ys)[0] - 8, P(0, ys + 0.9)[1]), 0.5, red, 1)
    text(img, "4", (P(2.5, ys)[0] - 6, P(0, ys + 0.9)[1]), 0.65, red)
    text(img, "0.5", (P(4.5, ys)[0] - 6, P(0, ys + 0.9)[1]), 0.5, red, 1)
    # outer sizes
    arrow2(img, P(0, PANEL_H + 3.4), P(PANEL_W, PANEL_H + 3.4))
    text(img, "acrylic width 29-30 (drawn 29.5)", P(PANEL_W / 2, PANEL_H + 4.6), 0.6, red, 1, center=True)
    text(img, "cards stand on the bottom (assumed)", P(PANEL_W / 2, PANEL_H + 5.8), 0.5, grey, 1, center=True)
    arrow2(img, P(-1.2, 0), P(-1.2, PANEL_H))
    text(img, "height", (P(-1.2, 0)[0] - 150, P(0, PANEL_H / 2)[1]), 0.6, red, 1)
    text(img, "29-30", (P(-1.2, 0)[0] - 150, P(0, PANEL_H / 2)[1] + 26), 0.6, red, 1)
    arrow2(img, P(0, PANEL_H + 1.2), P(STRIP_W, PANEL_H + 1.2))
    text(img, "5", (P(STRIP_W / 2, 0)[0] - 6, P(0, PANEL_H + 2.3)[1]), 0.65, red)
    arrow2(img, P(PANEL_W - STRIP_W, PANEL_H + 1.2), P(PANEL_W, PANEL_H + 1.2))
    text(img, "5", (P(PANEL_W - STRIP_W / 2, 0)[0] - 6, P(0, PANEL_H + 2.3)[1]), 0.65, red)

    # right column: steps + camera
    x = ML + int(PANEL_W * PX) + 170
    y = MT + 40
    lines = [
        ("HOW TO STICK THEM", 0.7, (0, 0, 0), 2),
        ("1. Print vision\\markers\\aruco_markers_A4.png", 0.5, (0, 0, 0), 1),
        ("   at 100% on MATTE paper; check the 10 cm line.", 0.5, (0, 0, 0), 1),
        ("2. Cut on the dashed line: 4 x 4 cm stickers.", 0.5, (0, 0, 0), 1),
        ("3. Centre each one in its 5 cm strip:", 0.5, (0, 0, 0), 1),
        ("   0.5 cm free on the left and on the right.", 0.5, (0, 0, 0), 1),
        ("4. TOP stickers: top edge 3 cm below the", 0.5, (0, 0, 0), 1),
        ("   top edge of the acrylic (both the same).", 0.5, (0, 0, 0), 1),
        ("5. BOTTOM stickers: bottom edge 3 cm above", 0.5, (0, 0, 0), 1),
        ("   the bottom edge of the acrylic.", 0.5, (0, 0, 0), 1),
        ("6. IDs: TL=0, TR=1, BR=2, BL=3 (label", 0.5, (0, 0, 0), 1),
        ("   printed under each marker). Upright.", 0.5, (0, 0, 0), 1),
        ("7. Front of the acrylic, flat. Tape ONLY on", 0.5, (0, 0, 0), 1),
        ("   the white border, never on the black.", 0.5, (0, 0, 0), 1),
        ("8. Then store the reference photo. Do NOT", 0.5, red, 1),
        ("   re-glue a sticker after that; if you do,", 0.5, red, 1),
        ("   run rectify.py --store-reference again.", 0.5, red, 1),
        ("", 0.5, (0, 0, 0), 1),
        ("CAMERA (NOT VERIFIED, assumed 70 deg view)", 0.6, (0, 0, 0), 2),
    ]
    ax, ay = aim_point()
    lines += [
        ("Lens in front of the middle of the panel,", 0.5, (0, 0, 0), 1),
        ("about %.0f cm above the acrylic bottom edge." % (PANEL_H - ay), 0.5, (0, 0, 0), 1),
        ("Reference photo: straight, about %.0f cm." % REF_DISTANCE, 0.5, (0, 0, 0), 1),
    ]
    full = camera_rows[-2][1]
    if full:
        lines.append(("Check photos: %.0f-%.0f cm (with the tilt" % (full[0], full[1]), 0.5, (0, 0, 0), 1))
        lines.append(("targets). Confirm with rectify.py --live.", 0.5, (0, 0, 0), 1))
    for s, sc, col, th in lines:
        text(img, s, (x, y), sc, col, th)
        y += 30 if sc < 0.6 else 36
    cv2.imwrite(str(OUT_PNG), img)
    return OUT_PNG


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--no-png", action="store_true")
    a = ap.parse_args(argv)
    base = json.loads(CONFIG.read_text(encoding="utf-8"))
    rows = print_report(base)
    if not a.no_png:
        print("Drawing:", draw(rows))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
