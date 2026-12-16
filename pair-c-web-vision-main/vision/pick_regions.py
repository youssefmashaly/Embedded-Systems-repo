r"""
pick_regions.py - tell the vision check WHERE the acrylic panel and its two dividers are.

You click 6 points on a photo; they are written to vision\vision_config.json under
"regions" -> <profile>. Nothing is guessed: until you click, there is no region.

Run (from the pair-c-web-vision-main folder, venv active):
    python vision\pick_regions.py                                   # machine_correct_new_01.jpg (1920x1080), profile camera
    python vision\pick_regions.py --image vision\test_images\x.jpg  # any photo
    python vision\pick_regions.py --camera 0 --width 1280 --height 720   # a fresh camera frame

Click order (the window title and the text at the top always say what to click next):
    1  panel corner TOP-LEFT       (outer corner of the clear acrylic panel)
    2  panel corner TOP-RIGHT
    3  panel corner BOTTOM-RIGHT
    4  panel corner BOTTOM-LEFT
    5  LEFT divider  (click anywhere on the middle of the left clear divider strip)
    6  RIGHT divider (same, right divider)
Keys:  u = undo last click   r = start again   s or Enter = save (after 6 clicks)   q or Esc = quit, save nothing

Profiles: the phone photo and the laptop camera see the panel at different pixel positions, so each
has its own entry. Default profile: "camera" (the laptop camera at 1920x1080, since the new cards 2026-12-13).

Optional printed corner markers (final machine): --markers tries the 4 ArUco markers (IDs 0-3,
vision_config.json "aruco_dict"/"corner_ids") and, if ALL 4 are found, uses them for clicks 1-4;
you still click the two dividers. If they are not all found it says so and you click by hand.
Marker detection has NOT been tested on the real machine (no markers are on it yet).
"""
import argparse
import json
import sys
from datetime import date
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))   # so "vision" imports
import vision  # noqa: E402,F401  (sets the OpenCV camera variables: must come before cv2)

import cv2  # noqa: E402
import numpy as np

VISION_DIR = Path(__file__).resolve().parent
CONFIG_PATH = VISION_DIR / "vision_config.json"
DEFAULT_IMAGE = VISION_DIR / "reference" / "machine_correct_new_01.jpg"
DEBUG_DIR = VISION_DIR / "debug"
DEFAULT_EXTEND_BELOW = 0.06     # ROI goes 6% of the panel height BELOW the panel (lowest middle piece sticks out)

STEPS = ("panel corner TOP-LEFT", "panel corner TOP-RIGHT", "panel corner BOTTOM-RIGHT",
         "panel corner BOTTOM-LEFT", "LEFT divider (middle of the strip)", "RIGHT divider (middle of the strip)")


class RegionError(ValueError):
    """The clicked points do not describe a sensible panel."""


# ------------------------------------------------------------------ geometry (no GUI, tested)
def panel_homography(corners):
    """Matrix that maps image pixels -> panel coordinates (u, v) in 0..1 (u left->right, v top->bottom)."""
    dst = np.float32([[0, 0], [1, 0], [1, 1], [0, 1]])
    return cv2.getPerspectiveTransform(np.float32(corners), dst)


def to_panel_uv(H, pt):
    p = cv2.perspectiveTransform(np.float32([[pt]]), H)[0, 0]
    return float(p[0]), float(p[1])


def from_panel_uv(corners, u, v):
    """Panel coordinates (u, v) -> image pixel (works for v < 0 or v > 1 too: above/below the panel)."""
    Hinv = cv2.getPerspectiveTransform(np.float32([[0, 0], [1, 0], [1, 1], [0, 1]]), np.float32(corners))
    p = cv2.perspectiveTransform(np.float32([[[u, v]]]), Hinv)[0, 0]
    return float(p[0]), float(p[1])


def check_corners(corners, image_size):
    """Reject clicks that are clearly not TL, TR, BR, BL of a panel."""
    c = np.float32(corners)
    w, h = image_size
    if c.shape != (4, 2):
        raise RegionError("need exactly 4 corners")
    if (c[:, 0] < 0).any() or (c[:, 1] < 0).any() or (c[:, 0] >= w).any() or (c[:, 1] >= h).any():
        raise RegionError("a corner is outside the image")
    tl, tr, br, bl = c
    if not (tr[0] > tl[0] and br[0] > bl[0] and bl[1] > tl[1] and br[1] > tr[1]):
        raise RegionError("corners are not in the order TOP-LEFT, TOP-RIGHT, BOTTOM-RIGHT, BOTTOM-LEFT")
    if not cv2.isContourConvex(c.reshape(-1, 1, 2)):
        raise RegionError("the 4 corners do not form a convex shape (wrong order?)")
    area = cv2.contourArea(c)
    if area < 0.02 * w * h:
        raise RegionError("panel is tiny (%.1f%% of the image): wrong clicks?" % (100 * area / (w * h)))


def build_region(corners, divider_points, image_size, extend_below=DEFAULT_EXTEND_BELOW,
                 corner_source="clicks", source=""):
    """Everything later steps need, as a JSON-able dict. Raises RegionError on bad input."""
    check_corners(corners, image_size)
    if len(divider_points) != 2:
        raise RegionError("need exactly 2 divider clicks")
    H = panel_homography(corners)
    u = [to_panel_uv(H, p)[0] for p in divider_points]
    if not (0.05 < u[0] < u[1] < 0.95):
        raise RegionError("dividers must be inside the panel, LEFT one first (got u = %.2f, %.2f)" % tuple(u))
    if not (0.0 <= extend_below <= 0.3):
        raise RegionError("extend_below must be between 0 and 0.3")
    w, h = image_size
    return {
        "source": source,
        "image_size": [int(w), int(h)],
        "corner_source": corner_source,
        "panel_corners_px": [[round(float(x), 1), round(float(y), 1)] for x, y in corners],
        "divider_clicks_px": [[round(float(x), 1), round(float(y), 1)] for x, y in divider_points],
        "divider_u": [round(x, 4) for x in u],
        "column_u": [[0.0, round(u[0], 4)], [round(u[0], 4), round(u[1], 4)], [round(u[1], 4), 1.0]],
        "roi_extend_below_frac": extend_below,
        "picked_on": date.today().isoformat(),
        "_note": "Pixel positions belong to image_size and THIS camera position. Move the camera = pick again. "
                 "u = 0 left edge .. 1 right edge of the panel; the ROI runs from v = 0 to v = 1 + roi_extend_below_frac.",
    }


def roi_polygon(region):
    """Image-pixel polygon of the region of interest: the panel, extended downwards."""
    c = region["panel_corners_px"]
    vb = 1.0 + region["roi_extend_below_frac"]
    return np.float32([from_panel_uv(c, 0, 0), from_panel_uv(c, 1, 0), from_panel_uv(c, 1, vb), from_panel_uv(c, 0, vb)])


def divider_lines(region):
    """Each divider as a line from the top of the panel to the bottom of the ROI (image pixels)."""
    c = region["panel_corners_px"]
    vb = 1.0 + region["roi_extend_below_frac"]
    return [(from_panel_uv(c, u, 0), from_panel_uv(c, u, vb)) for u in region["divider_u"]]


# ------------------------------------------------------------------ config file
def save_region(region, profile, config_path=CONFIG_PATH, archive_as=None):
    """Write region into config["regions"][profile]; every other key in the file is kept as it is.
    archive_as: first keep the region that is replaced under config["archived_regions"][archive_as]. NOT under
    "regions": the live camera needs exactly ONE profile of its picture size there (exact-size rule)."""
    path = Path(config_path)
    cfg = json.loads(path.read_text(encoding="utf-8"))
    regions = cfg.setdefault("regions", {})
    if archive_as and profile in regions:
        archive = cfg.setdefault("archived_regions", {})
        archive.setdefault("_comment", "Old region profiles, kept for old photos and tests. Never used by the live camera.")
        if archive_as in archive:
            raise RegionError("archived_regions already has '%s': leave --archive-as out, or use another name" % archive_as)
        archive[archive_as] = regions[profile]
    regions.setdefault("_comment", "Written by vision/pick_regions.py from the user's clicks. One entry per "
                                   "camera set-up (profile). Not physical sizes: pixel positions in one picture.")
    regions[profile] = region
    path.write_text(json.dumps(cfg, indent=2) + "\n", encoding="utf-8")
    return path


# ------------------------------------------------------------------ drawing
def draw_overlay(img, region):
    out = img.copy()
    t = max(2, int(round(max(img.shape[:2]) / 600)))
    c = np.int32(np.round(region["panel_corners_px"]))
    cv2.polylines(out, [c.reshape(-1, 1, 2)], True, (0, 255, 0), t)                        # panel: green
    cv2.polylines(out, [np.int32(np.round(roi_polygon(region))).reshape(-1, 1, 2)], True, (0, 200, 255), t)  # ROI: orange
    for (p, q) in divider_lines(region):
        cv2.line(out, tuple(int(round(v)) for v in p), tuple(int(round(v)) for v in q), (255, 0, 255), t)
    corners = region["panel_corners_px"]
    for k, (u0, u1) in enumerate(region["column_u"]):
        x, y = from_panel_uv(corners, (u0 + u1) / 2, 0.06)
        cv2.putText(out, "col %d" % (k + 1), (int(x) - 30 * t, int(y)), cv2.FONT_HERSHEY_SIMPLEX, 0.5 * t, (255, 0, 255), t)
    return out


def _draw_clicks(img, pts, scale):
    out = img.copy()
    for i, (x, y) in enumerate(pts):
        p = (int(x * scale), int(y * scale))
        cv2.circle(out, p, 6, (0, 0, 255), 2)
        cv2.putText(out, str(i + 1), (p[0] + 8, p[1] - 8), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 0, 255), 2)
    if 2 <= len(pts) <= 4:
        poly = np.int32([[x * scale, y * scale] for x, y in pts[:4]])
        cv2.polylines(out, [poly.reshape(-1, 1, 2)], len(pts) == 4, (0, 255, 0), 1)
    return out


# ------------------------------------------------------------------ input
def load_image(args):
    if args.camera is not None:
        from vision.camera import CameraError, capture_frame
        try:
            frame = capture_frame(args.camera, args.warmup, width=args.width, height=args.height)
        except CameraError as e:
            raise SystemExit("ERROR: camera: %s" % e)
        return frame, "camera %d (fresh frame)" % args.camera
    path = Path(args.image)
    img = cv2.imread(str(path))
    if img is None:
        raise SystemExit("ERROR: cannot open image %s" % path)
    try:
        src = path.resolve().relative_to(VISION_DIR.parent).as_posix()
    except ValueError:
        src = str(path)
    return img, src


def marker_corners(img):
    """4 panel corners from printed markers, or (None, message). Not tested on the real machine."""
    from vision import image_validator as iv
    cfg = iv.load_config()
    found = iv.find_markers(cv2.cvtColor(img, cv2.COLOR_BGR2GRAY), cfg)
    try:
        return iv.picture_corners(found, cfg).tolist(), "all 4 markers found (IDs %s)" % sorted(found)
    except iv.BoardNotFound as e:
        return None, "%s (found IDs: %s) -> click the corners by hand" % (e, sorted(found) or "none")


def click_points(img, preset_corners=None):
    """Interactive window. Returns the list of 6 clicked points (full-resolution pixels) or None."""
    h, w = img.shape[:2]
    scale = min(1.0, 900.0 / h, 1500.0 / w)           # fit on a laptop screen
    small = cv2.resize(img, (int(w * scale), int(h * scale)), interpolation=cv2.INTER_AREA)
    pts = list(preset_corners or [])
    win = "pick_regions"
    cv2.namedWindow(win, cv2.WINDOW_AUTOSIZE)

    def on_mouse(event, x, y, flags, param):
        if event == cv2.EVENT_LBUTTONDOWN and len(pts) < 6:
            pts.append((x / scale, y / scale))
            print("  click %d (%s): x=%d y=%d" % (len(pts), STEPS[len(pts) - 1], x / scale, y / scale))

    cv2.setMouseCallback(win, on_mouse)
    while True:
        view = _draw_clicks(small, pts, scale)
        msg = ("Click %d of 6: %s" % (len(pts) + 1, STEPS[len(pts)])) if len(pts) < 6 else \
            "6 points done: s/Enter = save,  u = undo,  r = restart,  q = quit"
        cv2.rectangle(view, (0, 0), (view.shape[1], 34), (0, 0, 0), -1)
        cv2.putText(view, msg, (8, 24), cv2.FONT_HERSHEY_SIMPLEX, 0.65, (0, 255, 255), 2)
        cv2.imshow(win, view)
        key = cv2.waitKey(30) & 0xFF
        if key in (ord("q"), 27):
            cv2.destroyAllWindows()
            return None
        if key == ord("u") and pts:
            pts.pop()
            print("  undo -> %d points" % len(pts))
        if key == ord("r"):
            pts.clear()
            print("  restart")
        if key in (ord("s"), 13) and len(pts) == 6:
            cv2.destroyAllWindows()
            return pts
        if cv2.getWindowProperty(win, cv2.WND_PROP_VISIBLE) < 1:     # window closed with the X
            return None


def confirm_overlay(overlay):
    """Show the result; returns True if the user presses s/Enter, False on q/Esc/window closed."""
    h, w = overlay.shape[:2]
    scale = min(1.0, 900.0 / h, 1500.0 / w)
    view = cv2.resize(overlay, (int(w * scale), int(h * scale)), interpolation=cv2.INTER_AREA)
    cv2.rectangle(view, (0, 0), (view.shape[1], 34), (0, 0, 0), -1)
    cv2.putText(view, "Check: green=panel orange=ROI pink=dividers.  s/Enter = SAVE   q = discard",
                (8, 24), cv2.FONT_HERSHEY_SIMPLEX, 0.6, (0, 255, 255), 2)
    win = "pick_regions - check"
    cv2.imshow(win, view)
    while True:
        key = cv2.waitKey(30) & 0xFF
        if key in (ord("s"), 13):
            cv2.destroyAllWindows()
            return True
        if key in (ord("q"), 27) or cv2.getWindowProperty(win, cv2.WND_PROP_VISIBLE) < 1:
            cv2.destroyAllWindows()
            return False


def parse_points(text):
    vals = [float(v) for v in text.replace(";", ",").split(",") if v.strip()]
    if len(vals) != 12:
        raise SystemExit("ERROR: --points needs 12 numbers: x1,y1,...,x6,y6 (4 corners TL TR BR BL, then 2 dividers)")
    return [(vals[i], vals[i + 1]) for i in range(0, 12, 2)]


def main(argv=None):
    ap = argparse.ArgumentParser(description="Click the acrylic panel corners and the two dividers.")
    src = ap.add_mutually_exclusive_group()
    src.add_argument("--image", default=str(DEFAULT_IMAGE), help="photo to click on (default: machine_correct_new_01.jpg)")
    src.add_argument("--camera", type=int, default=None, help="take a fresh frame from this camera instead")
    ap.add_argument("--width", type=int, default=None, help="camera width to ask for, e.g. 1280")
    ap.add_argument("--height", type=int, default=None, help="camera height to ask for, e.g. 720")
    ap.add_argument("--warmup", type=int, default=30)
    ap.add_argument("--profile", default=None, help="name of this set-up in the config (default camera)")
    ap.add_argument("--extend-below", type=float, default=DEFAULT_EXTEND_BELOW,
                    help="ROI extends this fraction of the panel height below the panel (default %.2f)" % DEFAULT_EXTEND_BELOW)
    ap.add_argument("--archive-as", default=None, metavar="NAME",
                    help="before replacing the profile, keep the old one under archived_regions -> NAME")
    ap.add_argument("--markers", action="store_true", help="try printed ArUco corner markers first (final machine only)")
    ap.add_argument("--points", default=None, help="no window: x1,y1,...,x6,y6 (for tests / repeating a pick)")
    ap.add_argument("--dry-run", action="store_true", help="do not write vision_config.json (overlay is still saved)")
    ap.add_argument("--config", default=str(CONFIG_PATH))
    args = ap.parse_args(argv)
    profile = args.profile or "camera"

    img, source = load_image(args)
    h, w = img.shape[:2]
    print("Image: %s  (%dx%d)   profile: %s" % (source, w, h, profile))

    preset, corner_source = None, "clicks"
    if args.markers:
        preset, msg = marker_corners(img)
        print("Markers: " + msg)
        if preset:
            corner_source = "markers"

    if args.points:
        pts = parse_points(args.points)
    else:
        print("Click in this order (see the text at the top of the window):")
        for i, s in enumerate(STEPS):
            print("  %d  %s%s" % (i + 1, s, "  [from markers]" if preset and i < 4 else ""))
        pts = click_points(img, preset)
        if pts is None:
            print("Quit: nothing saved.")
            return 1

    try:
        region = build_region(pts[:4], pts[4:6], (w, h), args.extend_below, corner_source, source)
    except RegionError as e:
        print("ERROR: %s. Nothing saved; run again." % e)
        return 2

    overlay = draw_overlay(img, region)
    DEBUG_DIR.mkdir(parents=True, exist_ok=True)
    out_png = DEBUG_DIR / ("regions_%s.png" % profile)
    cv2.imwrite(str(out_png), overlay)
    print("Overlay saved: %s" % out_png)
    print("Panel corners (TL TR BR BL): %s" % region["panel_corners_px"])
    print("Dividers at u = %.3f and %.3f of the panel width  (column widths %.0f%% / %.0f%% / %.0f%%)"
          % (region["divider_u"][0], region["divider_u"][1], 100 * region["divider_u"][0],
             100 * (region["divider_u"][1] - region["divider_u"][0]), 100 * (1 - region["divider_u"][1])))
    print("ROI extends %.0f%% of the panel height below the panel." % (100 * region["roi_extend_below_frac"]))

    if not args.points and not confirm_overlay(overlay):
        print("Discarded: nothing saved.")
        return 1
    if args.dry_run:
        print("Dry run: vision_config.json NOT changed.")
        return 0
    try:
        path = save_region(region, profile, args.config, args.archive_as)
    except RegionError as e:
        print("ERROR: %s. Nothing saved." % e)
        return 2
    if args.archive_as:
        print("Old '%s' region kept under archived_regions -> %s" % (profile, args.archive_as))
    print("Saved to %s  (regions -> %s)" % (path, profile))
    return 0


if __name__ == "__main__":
    sys.exit(main())
