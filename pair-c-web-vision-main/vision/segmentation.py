r"""
segmentation.py - step 2: find the stack of pieces in each of the 3 columns and cut it into 3 slices.

No rigid 3x3 grid: the stacks sit at different heights, so every column is handled on its own.

  1. straighten the clicked panel (vision_config.json "regions" -> profile, from pick_regions.py) into a
     rectangle "canvas": panel + roi_extend_below_frac below it + a side margin left/right
  2. piece mask: a pixel is BACKGROUND if it has the plywood colour (warm hue near the plywood hue peak
     found in THIS image, moderate saturation, not dark); everything else (purple/blue/pink art, white
     letters, black outlines) is PIECE. The clear acrylic shows plywood, so it is background too.
  3. per column, search window = the column, widened by side_margin_outer_col_frac of a column width at the
     outer edges of the clicked box (a piece shifted sideways past the box is not cut off) and by only
     side_margin_divider_col_frac at a divider (a piece cannot pass through the acrylic divider):
       x-extent of the stack = widest run of mask columns,  y-extent = longest run of mask rows
       piece width = median of the per-row mask width (tilt-proof)
       pieces in the stack ~ stack height / (piece width / 0.6)      not 3 -> "error: pieces missing"
  4. split the stack into 3 slices; each of the 2 boundaries is moved inside +-boundary_search_frac of a
     slice height to the row that looks most like a seam (background gap + horizontal edge + sideways jump
     of the piece edge). Each slice gets its own left/right edges (pieces shift sideways one by one).

Cells are numbered 1-9 row by row: slice r of column k -> cell 3*r + k + 1.

Run (Windows, from pair-c-web-vision-main, venv active):
    python vision\segmentation.py                       # machine_correct_01.jpg, profile reference_photo
    python vision\segmentation.py --image vision\test_images\x.jpg --profile camera
Writes vision\debug\segmentation.png (overlay | piece mask).
"""
import argparse
import json
import sys
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
VISION_DIR = Path(__file__).resolve().parent
CONFIG_PATH = VISION_DIR / "vision_config.json"
DEFAULT_IMAGE = VISION_DIR / "reference" / "machine_correct_01.jpg"
DEBUG_DIR = VISION_DIR / "debug"

DEFAULT_SEG = {
    "side_margin_outer_col_frac": 0.14,
    "side_margin_divider_col_frac": 0.03,
    "pieces_per_column": 3,
    "piece_aspect_w_over_h": 0.6,
    "piece_count_tolerance": 0.5,
    "boundary_search_frac": 0.10,
    "plywood_hue_search": [5, 35],
    "plywood_hue_tol": 5,
    "plywood_sat_range": [12, 140],
    "plywood_min_value": 60,
    "min_stack_width_col_frac": 0.35,
    "top_margin_slice_frac": 0.05,
    "max_piece_width_change": 0.20,
    "edge_canny": [60, 150],
    "edge_density_min": 0.15,
    "max_hole_fill_slice_frac": 0.5,
    "row_edge_frac_min": 0.10,
    "rescue_min_value_frac": 0.6,
    "min_end_segment_slice_frac": 0.10,
    "row_mask_frac_with_edges": 0.25,
}


class SegmentationError(Exception):
    """Panel region missing / unusable, or a column does not hold 3 pieces."""


def load_config(path=CONFIG_PATH):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def seg_params(cfg):
    p = dict(DEFAULT_SEG)
    p.update({k: v for k, v in (cfg.get("segmentation") or {}).items() if not k.startswith("_")})
    return p


def get_region(cfg, profile, image_size):
    """The clicked region for this profile, scaled if the image is the same picture at another size."""
    region = ((cfg.get("regions") or {}).get(profile))
    if not region:
        raise SegmentationError("panel region '%s' not set: run python vision\\pick_regions.py first" % profile)
    rw, rh = region["image_size"]
    w, h = image_size
    corners = np.float32(region["panel_corners_px"])
    if (w, h) != (rw, rh):
        if abs(w / rw - h / rh) > 0.01:
            raise SegmentationError("regions '%s' were picked on a %dx%d picture, this one is %dx%d (other shape): "
                                    "pick the regions again for this camera" % (profile, rw, rh, w, h))
        corners = corners * np.float32([w / rw, h / rh])
    return dict(region, panel_corners_px=corners.tolist())


# ------------------------------------------------------------------ 1. straighten
def rectify(img, region, side_margin, top_margin=0.0):
    """Warp panel (+ROI below, + side margins, + a small top margin) to a canvas.
    Returns canvas, valid-mask, geometry dict."""
    c = np.float32(region["panel_corners_px"])
    tl, tr, br, bl = c
    wr = int(round((np.linalg.norm(tr - tl) + np.linalg.norm(br - bl)) / 2))
    hr = int(round((np.linalg.norm(bl - tl) + np.linalg.norm(br - tr)) / 2))
    col_u = region["column_u"]
    pad_u = side_margin * max(u1 - u0 for u0, u1 in col_u)
    px = pad_u * wr
    py = top_margin * hr / 3.0                      # top_margin is a fraction of a slice height (~ box height / 3)
    W = int(round(wr + 2 * px))
    Hc = int(round(py + hr * (1 + region["roi_extend_below_frac"])))
    dst = np.float32([[px, py], [px + wr, py], [px + wr, py + hr], [px, py + hr]])
    M = cv2.getPerspectiveTransform(c, dst)
    canvas = cv2.warpPerspective(img, M, (W, Hc), flags=cv2.INTER_LINEAR, borderValue=(0, 0, 0))
    valid = cv2.warpPerspective(np.full(img.shape[:2], 255, np.uint8), M, (W, Hc), flags=cv2.INTER_NEAREST) > 0
    geo = {"M": M, "Minv": np.linalg.inv(M), "wr": wr, "hr": hr, "px": px, "py": py, "W": W, "H": Hc}
    return canvas, valid, geo


def u_to_x(geo, u):
    return geo["px"] + u * geo["wr"]


def to_image(geo, pts):
    return cv2.perspectiveTransform(np.float32(pts).reshape(-1, 1, 2), geo["Minv"]).reshape(-1, 2)


# ------------------------------------------------------------------ 2. piece mask
def plywood_hue(hsv, valid, p):
    """Hue (OpenCV 0-180) of the plywood in THIS picture: the peak of warm, mid-saturation pixels."""
    h, s, v = hsv[..., 0], hsv[..., 1], hsv[..., 2]
    lo, hi = p["plywood_hue_search"]
    sel = valid & (h >= lo) & (h <= hi) & (s >= p["plywood_sat_range"][0]) & (s <= p["plywood_sat_range"][1]) \
        & (v >= p["plywood_min_value"])
    if sel.sum() < 0.01 * valid.sum():
        return None
    hist = np.bincount(h[sel].ravel(), minlength=181).astype(np.float32)
    hist = np.convolve(hist, np.ones(3, np.float32) / 3, mode="same")
    return int(np.argmax(hist))


def fill_enclosed_holes(mask, max_area):
    """Fill background blobs that are completely surrounded by piece pixels (yellow / orange / skin areas
    that look like plywood), up to max_area pixels. Blobs touching the canvas edge are real background."""
    inv = (~mask).astype(np.uint8)
    n, labels, stats, _ = cv2.connectedComponentsWithStats(inv, connectivity=4)
    H, W = mask.shape
    out = mask.copy()
    for i in range(1, n):
        x, y, w, h, area = stats[i]
        if x > 0 and y > 0 and x + w < W and y + h < H and area <= max_area:
            out[labels == i] = True
    return out


def piece_mask(canvas, valid, p, geo=None):
    """True where a piece is (not plywood / clear acrylic). Three cues, then clean-up:
      colour      plywood = hue near this picture's plywood peak + plywood saturation + not dark
      saturation+ a plywood-HUED pixel is still piece if it is more saturated than most plywood, sits in a
      edges       busy-edge area (printed art; plain wood grain has few strong edges) and is not in shadow
      clean-up    open (specks), close (small gaps), fill holes enclosed by piece pixels"""
    hsv = cv2.cvtColor(canvas, cv2.COLOR_BGR2HSV)
    hue0 = plywood_hue(hsv, valid, p)
    h, s, v = hsv[..., 0].astype(int), hsv[..., 1], hsv[..., 2]
    if hue0 is None:
        bg = np.zeros(h.shape, bool)
    else:
        bg = (np.abs(h - hue0) <= p["plywood_hue_tol"]) & (s >= p["plywood_sat_range"][0]) \
            & (s <= p["plywood_sat_range"][1]) & (v >= p["plywood_min_value"])
    if bg.any():
        ply = bg & valid
        sat_ply = float(np.percentile(s[ply], 75)) if ply.any() else 255.0
        val_ply = float(np.median(v[ply])) if ply.any() else 0.0
        if geo is not None:
            # rescue = busy with edges AND more saturated than most plywood AND not in shadow
            # (the dark slot / shadows are saturated brown wood: they must stay background)
            busy = edge_map(cv2.cvtColor(canvas, cv2.COLOR_BGR2GRAY), p, geo)
            bg = bg & ~(busy & (s > sat_ply) & (v > p["rescue_min_value_frac"] * val_ply))
    mask = (~bg & valid).astype(np.uint8) * 255
    # kernel sizes scale with the canvas (same meaning at 360x480 and at 1512x2016)
    small = min(canvas.shape[:2])
    k_open = int(round(small / 120)) | 1                 # 5 px on the phone photo, 1 (= no opening) when tiny
    k_close = int(round(small / 60)) | 1                 # 11 px on the phone photo, 3 px at 360x480
    if k_open > 1:
        mask = cv2.morphologyEx(mask, cv2.MORPH_OPEN, np.ones((k_open, k_open), np.uint8))   # specks / glints
    mask = cv2.morphologyEx(mask, cv2.MORPH_CLOSE, np.ones((k_close, k_close), np.uint8))
    mask = mask > 0
    if geo is not None:
        slice_area = (geo["wr"] / 3.0) * (geo["hr"] / 3.0)
        mask = fill_enclosed_holes(mask, p["max_hole_fill_slice_frac"] * slice_area)
    return mask, hue0


# ------------------------------------------------------------------ 3-4. per column
def _runs(flags, max_gap):
    """Contiguous True runs as (start, end_exclusive), bridging False gaps <= max_gap."""
    runs, start, gap = [], None, 0
    for i, f in enumerate(flags):
        if f:
            if start is None:
                start = i
            gap, last = 0, i
        elif start is not None:
            gap += 1
            if gap > max_gap:
                runs.append((start, last + 1))
                start, gap = None, 0
    if start is not None:
        runs.append((start, last + 1))
    return runs


def _best_run(values, thresh, max_gap):
    runs = _runs(values > thresh, max_gap)
    if not runs:
        return None
    return max(runs, key=lambda r: values[r[0]:r[1]].sum())


def _trim_thin_ends(flags, run, min_len):
    """Drop short pieces of True hanging at either end of a bridged run, e.g. the thin bright bottom edge of
    the acrylic or a divider highlight that the gap-bridging glued onto the stack."""
    segs = _runs(flags[run[0]:run[1]], 0)
    segs = [(a + run[0], b + run[0]) for a, b in segs]
    while len(segs) > 1 and segs[0][1] - segs[0][0] < min_len:
        segs.pop(0)
    while len(segs) > 1 and segs[-1][1] - segs[-1][0] < min_len:
        segs.pop()
    return segs[0][0], segs[-1][1]


def _row_edges(mask_rows):
    """Left/right mask edge per row (NaN where the row is empty)."""
    any_ = mask_rows.any(axis=1)
    left = np.where(any_, mask_rows.argmax(axis=1), np.nan).astype(float)
    right = np.where(any_, mask_rows.shape[1] - 1 - mask_rows[:, ::-1].argmax(axis=1), np.nan).astype(float)
    return left, right


def _seam_score(gray, mask, y_lo, y_hi, x0, x1, nominal):
    """Per-row seam evidence in rows y_lo..y_hi (higher = more like the cut between two pieces).
    gap      = background showing through between the pieces
    coverage = fraction of the row width with a horizontal edge: the cut runs across the WHOLE piece,
               while edges inside the artwork usually cover only part of it
    jump     = sideways step of the piece's left/right edge (pieces shift one by one)
    prior    = a mild pull towards the nominal 1/3 position when there is no clear evidence"""
    rows = slice(y_lo, y_hi)
    m = mask[rows, x0:x1]
    gap = 1.0 - m.mean(axis=1)
    gy = np.abs(cv2.Sobel(cv2.GaussianBlur(gray, (3, 3), 0), cv2.CV_32F, 0, 1, ksize=3))[rows, x0:x1]
    edge_level = max(40.0, 2.0 * float(np.median(gy)))
    coverage = (gy > edge_level).mean(axis=1)
    left, right = _row_edges(m)
    jump = np.nan_to_num(np.abs(np.gradient(np.nan_to_num(left, nan=0))) +
                         np.abs(np.gradient(np.nan_to_num(right, nan=0))))

    def z(a):
        a = cv2.GaussianBlur(a.astype(np.float32).reshape(-1, 1), (1, 3), 0).ravel()
        sd = a.std()
        return (a - a.mean()) / sd if sd > 1e-6 else np.zeros_like(a)
    d = (np.arange(y_lo, y_hi) - nominal) / max(1.0, (y_hi - y_lo) / 2.0)
    return z(gap) + 1.5 * z(coverage) + 0.5 * z(jump) - 0.5 * d * d


def _edge_window(geo):
    """Edge-density window: about 1/18 of a piece width (9 px on the phone photo), so the cue means the same
    thing at every resolution. A piece is about a quarter of the panel width."""
    return max(3, int(round(geo["wr"] / 4 / 18)) | 1)


def edge_map(gray, p, geo):
    """True where the picture is busy with strong edges (printed art); plywood rows score ~0."""
    lo, hi = p["edge_canny"]
    w = _edge_window(geo)
    g = cv2.GaussianBlur(gray, (5, 5) if w >= 7 else (3, 3), 0)
    return cv2.blur((cv2.Canny(g, lo, hi) > 0).astype(np.float32), (w, w)) > p["edge_density_min"]


def search_window(k, geo, region, p):
    """Canvas x-range searched for column k: wide margin at the outer box edges, small one at a divider."""
    u0, u1 = region["column_u"][k]
    cw = u1 - u0
    left = p["side_margin_outer_col_frac"] if k == 0 else p["side_margin_divider_col_frac"]
    right = p["side_margin_outer_col_frac"] if k == 2 else p["side_margin_divider_col_frac"]
    return (max(0, int(round(u_to_x(geo, u0 - left * cw)))), min(geo["W"], int(round(u_to_x(geo, u1 + right * cw)))))


def find_stack(k, mask, geo, region, p, edges=None):
    """Pass 1: where is the stack in column k and how wide is one piece (row SPAN, so holes do not matter)."""
    u0, u1 = region["column_u"][k]
    xa, xb = search_window(k, geo, region, p)
    col_w = (u1 - u0) * geo["wr"]
    info = {"column": k + 1, "search_x": [xa, xb]}
    win = mask[:, xa:xb]
    H = mask.shape[0]

    col_frac = win.mean(axis=0)
    if col_frac.max() < 0.08:
        raise SegmentationError("pieces missing: column %d is empty" % (k + 1))
    xr = _best_run(col_frac, 0.5 * np.percentile(col_frac, 95), max(2, int(0.02 * (xb - xa))))
    sx0, sx1 = xa + xr[0], xa + xr[1]
    row_frac = mask[:, sx0:sx1].mean(axis=1)
    row_ok = row_frac > 0.5
    if edges is not None:     # a row of art that looks like plywood still has edges; plain plywood rows do not
        edge_frac = edges[:, sx0:sx1].mean(axis=1)
        row_ok |= (edge_frac > p["row_edge_frac_min"]) & (row_frac > p["row_mask_frac_with_edges"])
    yr = _best_run(row_ok.astype(np.float32), 0.5, max(2, int(0.02 * H)))
    if yr is None:
        raise SegmentationError("pieces missing: no stack found in column %d" % (k + 1))
    sy0, sy1 = _trim_thin_ends(row_ok, yr, p["min_end_segment_slice_frac"] * geo["hr"] / 3.0)
    left, right = _row_edges(mask[sy0:sy1, sx0:sx1])
    piece_w = float(np.nanmedian(right - left + 1))
    info.update(stack=[int(sx0), int(sy0), int(sx1), int(sy1)], piece_width_px=round(piece_w, 1))
    if piece_w < p["min_stack_width_col_frac"] * col_w:
        raise SegmentationError("pieces missing: column %d stack is only %.0f%% of the column wide"
                                % (k + 1, 100 * piece_w / col_w))
    return info


def count_pieces(info, shared_w, p):
    """Pieces in the stack = stack height / piece height, piece height from the SHARED piece width."""
    sy0, sy1 = info["stack"][1], info["stack"][3]
    count = (sy1 - sy0) / (shared_w / p["piece_aspect_w_over_h"])
    info["piece_count_estimate"] = round(count, 2)
    if abs(count - p["pieces_per_column"]) > p["piece_count_tolerance"]:
        raise SegmentationError("pieces missing: column %d holds about %.1f pieces, expected %d"
                                % (info["column"], count, p["pieces_per_column"]))


def split_column(info, mask, gray, geo, p):
    """Pass 2: cut the stack into slices, each boundary refined inside +-boundary_search_frac."""
    k = info["column"] - 1
    sx0, sy0, sx1, sy1 = info["stack"]
    n = p["pieces_per_column"]

    # split + refine the boundaries
    slice_h = (sy1 - sy0) / n
    search = max(1, int(round(p["boundary_search_frac"] * slice_h)))
    bounds = [sy0]
    shifts = []
    for j in range(1, n):
        nominal = int(round(sy0 + j * slice_h))
        lo, hi = max(sy0 + 1, nominal - search), min(sy1 - 1, nominal + search + 1)
        score = _seam_score(gray, mask, lo, hi, sx0, sx1, nominal)
        best = lo + int(np.argmax(score))
        bounds.append(best)
        shifts.append(round((best - nominal) / slice_h, 3))
    bounds.append(sy1)
    info["boundary_shift_frac"] = shifts

    slices = []
    xa, xb = info["search_x"]
    for r in range(n):
        y0, y1 = bounds[r], bounds[r + 1]
        # each piece may slide sideways on its own: find its x-range in the WHOLE search window (not only
        # where the stack as a whole is), as the run of mask columns that overlaps the stack
        inner = mask[y0 + (y1 - y0) // 10: y1 - (y1 - y0) // 10, xa:xb]
        frac = inner.mean(axis=0)
        runs = [(a0 + xa, a1 + xa) for a0, a1 in _runs(frac > 0.5, max(1, int(0.02 * (xb - xa))))]
        runs = [ru for ru in runs if ru[1] > sx0 and ru[0] < sx1]
        if not runs:
            raise SegmentationError("pieces missing: column %d slice %d is empty" % (k + 1, r + 1))
        x0, x1 = max(runs, key=lambda ru: min(ru[1], sx1) - max(ru[0], sx0))
        quad = to_image(geo, [[x0, y0], [x1, y0], [x1, y1], [x0, y1]])
        slices.append({"cell": 3 * r + k + 1, "row": r + 1, "rect": [x0, int(y0), x1, int(y1)],
                       "size_px": [x1 - x0, int(y1 - y0)], "quad_px": np.round(quad, 1).tolist()})
    info["slices"] = slices
    return info


def shared_piece_width(infos, region, geo, p):
    """ONE piece width for all 3 columns: the calibrated value of this profile (vision_config.json
    regions -> <profile> -> piece_width_u, a fraction of the panel width) if it exists, checked against the
    median of the 3 measured columns; otherwise that median. Returns (width_px, measured_u, source)."""
    measured_u = float(np.median([c["piece_width_px"] for c in infos])) / geo["wr"]
    cal = region.get("piece_width_u")
    if cal:
        change = measured_u / cal - 1.0
        if abs(change) > p["max_piece_width_change"]:
            raise SegmentationError("pieces look %+.0f%% wider than calibrated (%.3f vs %.3f of the panel width): "
                                    "camera moved or wrong region -> pick regions / calibrate again"
                                    % (100 * change, measured_u, cal))
        return cal * geo["wr"], measured_u, "calibrated"
    return measured_u * geo["wr"], measured_u, "median of 3 columns (profile not calibrated)"


def prepare(img, cfg, profile):
    """Rectified canvas, piece mask, gray, geometry, region, params."""
    if img is None or getattr(img, "ndim", 0) != 3:
        raise SegmentationError("no usable picture")
    p = seg_params(cfg)
    region = get_region(cfg, profile, (img.shape[1], img.shape[0]))
    canvas, valid, geo = rectify(img, region, p["side_margin_outer_col_frac"], p["top_margin_slice_frac"])
    mask, hue0 = piece_mask(canvas, valid, p, geo)
    return {"profile": profile, "canvas": canvas, "mask": mask, "gray": cv2.cvtColor(canvas, cv2.COLOR_BGR2GRAY),
            "geo": geo, "region": region, "params": p, "plywood_hue": hue0, "columns": [], "error": None,
            "valid": valid}


def pick_profile(cfg, image_size, forced=None):
    """The region profile for a picture: the one picked on a picture of this size (or the same shape)."""
    if forced:
        return forced
    regions = {k: v for k, v in (cfg.get("regions") or {}).items() if not k.startswith("_")}
    w, h = image_size
    exact = [k for k, r in regions.items() if tuple(r["image_size"]) == (w, h)]
    if len(exact) == 1:
        return exact[0]
    same_shape = [k for k, r in regions.items() if abs(w / r["image_size"][0] - h / r["image_size"][1]) < 0.01]
    if len(same_shape) == 1:
        return same_shape[0]
    raise SegmentationError("no panel region fits a %dx%d picture (profiles: %s): run "
                            "python vision\\pick_regions.py --camera 0 (or --image) for this camera"
                            % (w, h, ", ".join(regions) or "none"))


def quality(prep):
    """Brightness (mean grey 0-255) and sharpness (variance of the Laplacian, panel resized to 300 px wide)
    of the straightened panel area."""
    g, geo = prep["gray"], prep["geo"]
    valid = prep.get("valid")
    b = float(g[valid].mean()) if valid is not None and valid.any() else float(g.mean())
    small = cv2.resize(g, (300, max(1, int(round(g.shape[0] * 300.0 / g.shape[1])))), interpolation=cv2.INTER_AREA)
    return b, float(cv2.Laplacian(small, cv2.CV_64F).var())


def segment(img, cfg, profile, prepared=None):
    """Run steps 1-4. Returns a dict; raises SegmentationError (-> validator answers error)."""
    out = prepared if prepared is not None else prepare(img, cfg, profile)
    p, geo, mask = out["params"], out["geo"], out["mask"]
    if out["plywood_hue"] is None:
        raise SegmentationError("plywood background not found inside the panel region (wrong region / camera moved?)")
    out["edges"] = edge_map(out["gray"], p, geo)
    out["columns"] = [find_stack(k, mask, geo, out["region"], p, out["edges"]) for k in range(3)]
    shared_w, measured_u, source = shared_piece_width(out["columns"], out["region"], geo, p)
    out.update(shared_piece_width_px=round(shared_w, 1), measured_piece_width_u=round(measured_u, 4),
               piece_width_source=source)
    for c in out["columns"]:
        count_pieces(c, shared_w, p)
    for c in out["columns"]:
        split_column(c, mask, out["gray"], geo, p)
    out["slices"] = sorted((s for c in out["columns"] for s in c["slices"]), key=lambda s: s["cell"])
    return out


def save_piece_width(profile, width_u, source, config_path=CONFIG_PATH):
    path = Path(config_path)
    cfg = json.loads(path.read_text(encoding="utf-8"))
    region = cfg["regions"][profile]
    region["piece_width_u"] = round(float(width_u), 4)
    region["_piece_width_u"] = ("shared piece width as a fraction of the panel width = median of the 3 columns "
                                "measured on %s (python vision\\segmentation.py --calibrate)" % Path(source).name)
    path.write_text(json.dumps(cfg, indent=2) + "\n", encoding="utf-8")


def cut_slices(seg):
    """The 9 slice images (cells 1..9) cut from the straightened canvas."""
    return [seg["canvas"][s["rect"][1]:s["rect"][3], s["rect"][0]:s["rect"][2]].copy() for s in seg["slices"]]


# ------------------------------------------------------------------ overlay
def draw_overlay(img, seg, error=None):
    out = img.copy()
    t = max(1, int(round(max(img.shape[:2]) / 700)))
    region = seg.get("region")
    if region is not None and "geo" in seg:
        geo = seg["geo"]
        py = geo.get("py", 0)
        roi = to_image(geo, [[geo["px"], py], [geo["px"] + geo["wr"], py], [geo["px"] + geo["wr"], geo["H"]],
                             [geo["px"], geo["H"]]])
        cv2.polylines(out, [np.int32(roi).reshape(-1, 1, 2)], True, (0, 200, 255), t)
        for c in seg.get("columns", []):
            xa, xb = c["search_x"]
            q = to_image(geo, [[xa, 0], [xb, 0], [xb, geo["H"]], [xa, geo["H"]]])
            cv2.polylines(out, [np.int32(q).reshape(-1, 1, 2)], True, (255, 255, 0), 1)
            for s in c.get("slices", []):
                q = np.int32(np.round(s["quad_px"]))
                cv2.polylines(out, [q.reshape(-1, 1, 2)], True, (0, 255, 0), 2 * t)
                cx, cy = q.mean(axis=0).astype(int)
                cv2.putText(out, str(s["cell"]), (cx - 12 * t, cy + 12 * t), cv2.FONT_HERSHEY_SIMPLEX,
                            1.2 * t, (0, 0, 0), 5 * t)
                cv2.putText(out, str(s["cell"]), (cx - 12 * t, cy + 12 * t), cv2.FONT_HERSHEY_SIMPLEX,
                            1.2 * t, (0, 255, 255), 2 * t)
        # crop around the ROI for a readable picture
        x0, y0 = np.maximum(roi.min(axis=0) - 60, 0).astype(int)
        x1, y1 = np.minimum(roi.max(axis=0) + 60, [img.shape[1], img.shape[0]]).astype(int)
        out = out[y0:y1, x0:x1]
    if error:
        cv2.putText(out, error[:70], (10, 30 * t), cv2.FONT_HERSHEY_SIMPLEX, 0.6 * t, (0, 0, 255), 2 * t)
    if "mask" in seg:
        m = cv2.cvtColor(seg["mask"].astype(np.uint8) * 255, cv2.COLOR_GRAY2BGR)
        for c in seg.get("columns", []):
            xa, xb = c["search_x"]
            cv2.rectangle(m, (xa, 0), (xb - 1, m.shape[0] - 1), (255, 255, 0), 1)
            if "stack" in c:
                cv2.rectangle(m, tuple(c["stack"][:2]), tuple(c["stack"][2:]), (0, 0, 255), 2)
        scale = out.shape[0] / m.shape[0]
        m = cv2.resize(m, (int(m.shape[1] * scale), out.shape[0]), interpolation=cv2.INTER_NEAREST)
        out = np.hstack([out, np.full((out.shape[0], 10, 3), 255, np.uint8), m])
    return out


def _partial(img, cfg, profile):
    """For the overlay when segmentation fails: whatever could be computed."""
    try:
        out = prepare(img, cfg, profile)
        p, region, geo, mask = out["params"], out["region"], out["geo"], out["mask"]
        cols = []
        for k in range(3):
            try:
                cols.append(find_stack(k, mask, geo, region, p, edge_map(out["gray"], p, geo)))
            except SegmentationError:
                cols.append({"search_x": list(search_window(k, geo, region, p))})
        return {"region": region, "geo": geo, "mask": mask, "columns": cols}
    except Exception:
        return {}


def main(argv=None):
    ap = argparse.ArgumentParser(description="Find the 3 stacks and cut them into 9 slices.")
    ap.add_argument("--image", default=str(DEFAULT_IMAGE))
    ap.add_argument("--profile", default="reference_photo")
    ap.add_argument("--out", default=str(DEBUG_DIR / "segmentation.png"))
    ap.add_argument("--calibrate", action="store_true",
                    help="store this picture's median piece width as the profile's shared piece width "
                         "(use ONLY on a photo of the correct, complete puzzle)")
    args = ap.parse_args(argv)
    img = cv2.imread(args.image)
    if img is None:
        print("ERROR: cannot open %s" % args.image)
        return 2
    cfg = load_config()
    Path(args.out).parent.mkdir(parents=True, exist_ok=True)
    try:
        seg = segment(img, cfg, args.profile)
    except SegmentationError as e:
        cv2.imwrite(args.out, draw_overlay(img, _partial(img, cfg, args.profile), "error: %s" % e))
        print("error: %s" % e)
        print("Overlay: %s" % Path(args.out).resolve())
        return 1
    print("Image %s (%dx%d), profile %s, plywood hue %d, canvas %dx%d"
          % (args.image, img.shape[1], img.shape[0], args.profile, seg["plywood_hue"], seg["geo"]["W"], seg["geo"]["H"]))
    print("shared piece width %.1f px (%s); median measured now %.4f of the panel width"
          % (seg["shared_piece_width_px"], seg["piece_width_source"], seg["measured_piece_width_u"]))
    for c in seg["columns"]:
        print("column %d: stack x %d-%d y %d-%d, own width %.0f px, ~%.2f pieces, boundary shifts %s (of a slice height)"
              % (c["column"], c["stack"][0], c["stack"][2], c["stack"][1], c["stack"][3], c["piece_width_px"],
                 c["piece_count_estimate"], ", ".join("%+.0f%%" % (100 * s) for s in c["boundary_shift_frac"])))
    for s in seg["slices"]:
        print("  cell %d: %dx%d px (canvas)" % (s["cell"], s["size_px"][0], s["size_px"][1]))
    cv2.imwrite(args.out, draw_overlay(img, seg))
    print("Overlay: %s" % Path(args.out).resolve())
    if args.calibrate:
        save_piece_width(args.profile, seg["measured_piece_width_u"], args.image)
        print("Calibrated: regions -> %s -> piece_width_u = %.4f written to %s"
              % (args.profile, seg["measured_piece_width_u"], CONFIG_PATH))
    return 0


if __name__ == "__main__":
    sys.exit(main())
