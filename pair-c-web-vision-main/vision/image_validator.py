"""
image_validator.py - is the finished 3x3 picture correct? Decided from a REAL camera frame.

Pipeline:
  1. find the 4 ArUco corner markers (IDs 0-3)               missing marker   -> error
  2. take the corner of each marker that touches the picture, and straighten
     ("perspective-warp") the picture to a fixed rectangle with the reference's shape
  3. image quality: brightness, sharpness, glare             bad              -> error
  4. cut it into 3x3 cells, numbered 1-9 row by row:   1 2 3 / 4 5 6 / 7 8 9
  5. compare each cell with the SAME cell of the reference picture using normalised
     cross-correlation (NCC) of the grayscale cells: 1.0 = same pattern, about 0 = unrelated,
     negative = opposite. NCC ignores overall brightness/contrast, so room light matters less.
  6. decide with the thresholds in vision_config.json:
       every cell >= match_threshold                        -> valid
       some cells < mismatch_threshold, none in between      -> invalid (+ the wrong cells)
       any cell between the two thresholds ("uncertain")     -> error
       a cell with almost no texture (empty / covered)       -> error

NEVER FAKE: while any threshold is null (not chosen yet from our photos) the answer is always
"error". Any exception, missing reference or missing camera is also "error", never "valid".
"""
import json
from pathlib import Path

import cv2
import numpy as np

VISION_DIR = Path(__file__).resolve().parent
CONFIG_PATH = VISION_DIR / "vision_config.json"
THRESHOLD_KEYS = ("min_brightness", "min_sharpness", "max_glare_frac", "min_cell_std",
                  "match_threshold", "mismatch_threshold")
CORNER_ORDER = ("top_left", "top_right", "bottom_right", "bottom_left")
CELL_SIZE = 64          # each cell is shrunk to 64x64 before comparing (small = fast, less noise)
GLARE_LEVEL = 250       # gray value counted as "burnt out" white (fraction is compared to a threshold)


class BoardNotFound(Exception):
    pass


# ------------------------------------------------------------------ loading
def load_config(path=CONFIG_PATH):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def load_reference(cfg, vision_dir=VISION_DIR):
    path = Path(vision_dir) / cfg["reference_image"]
    img = cv2.imread(str(path))
    if img is None:
        raise FileNotFoundError("reference picture not found: %s" % path)
    return img


# ------------------------------------------------------------------ steps 1-2: find + straighten
def find_markers(gray, cfg):
    """Return {marker_id: 4x2 array of its corner points} for every marker seen."""
    dictionary = cv2.aruco.getPredefinedDictionary(getattr(cv2.aruco, cfg["aruco_dict"]))
    detector = cv2.aruco.ArucoDetector(dictionary, cv2.aruco.DetectorParameters())
    corners, ids, _ = detector.detectMarkers(gray)
    found = {}
    if ids is not None:
        for quad, marker_id in zip(corners, ids.flatten()):
            found.setdefault(int(marker_id), quad.reshape(4, 2))
    return found


def picture_corners(found, cfg):
    """The 4 picture corners (top-left, top-right, bottom-right, bottom-left).
    For each marker we take ITS corner that is closest to the middle of the board: the markers are
    glued so that this inner corner touches the picture's corner."""
    ids = cfg["corner_ids"]
    missing = ["%s (ID %d)" % (name, ids[name]) for name in CORNER_ORDER if ids[name] not in found]
    if missing:
        raise BoardNotFound("corner markers not found: " + ", ".join(missing))
    middle = np.mean([found[ids[n]].mean(axis=0) for n in CORNER_ORDER], axis=0)
    pts = []
    for name in CORNER_ORDER:
        quad = found[ids[name]]
        pts.append(quad[np.argmin(np.linalg.norm(quad - middle, axis=1))])
    return np.array(pts, np.float32)


def warp_size(reference, cfg):
    """Size of the straightened picture: fixed width, height from the reference's shape."""
    rh, rw = reference.shape[:2]
    w = int(cfg["warp_width"])
    return (w, int(round(w * rh / rw)))


def warp_picture(frame, corners, size):
    w, h = size
    dst = np.array([[0, 0], [w - 1, 0], [w - 1, h - 1], [0, h - 1]], np.float32)
    matrix = cv2.getPerspectiveTransform(corners, dst)
    return cv2.warpPerspective(frame, matrix, (w, h))


# ------------------------------------------------------------------ steps 4-5: cells + scores
def split_cells(img, margin_frac):
    """Cut into 9 cells (row by row), dropping margin_frac of each cell edge."""
    h, w = img.shape[:2]
    cells = []
    for r in range(3):
        for c in range(3):
            y0, y1 = r * h // 3, (r + 1) * h // 3
            x0, x1 = c * w // 3, (c + 1) * w // 3
            my, mx = int((y1 - y0) * margin_frac), int((x1 - x0) * margin_frac)
            cells.append(img[y0 + my:y1 - my, x0 + mx:x1 - mx])
    return cells


def prepare_cell(cell):
    """Grayscale, fixed size, light blur (hides small misalignment and camera noise)."""
    g = cell if cell.ndim == 2 else cv2.cvtColor(cell, cv2.COLOR_BGR2GRAY)
    g = cv2.resize(g, (CELL_SIZE, CELL_SIZE), interpolation=cv2.INTER_AREA)
    return cv2.GaussianBlur(g, (5, 5), 0).astype(np.float32)


def ncc(a, b):
    """Normalised cross-correlation of two same-size images: -1 .. 1."""
    a = a - a.mean()
    b = b - b.mean()
    den = float(np.sqrt((a * a).sum() * (b * b).sum()))
    return 0.0 if den < 1e-6 else float((a * b).sum() / den)


def analyze(frame, reference, cfg):
    """Measure everything, decide nothing. Returns a JSON-able dict (used by the score script too)."""
    gray = cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY)
    found = find_markers(gray, cfg)
    out = {"markers_found": sorted(found), "board_found": False, "problem": None}
    try:
        corners = picture_corners(found, cfg)
    except BoardNotFound as e:
        out["problem"] = str(e)
        return out
    size = warp_size(reference, cfg)
    picture = warp_picture(frame, corners, size)
    pic_gray = cv2.cvtColor(picture, cv2.COLOR_BGR2GRAY)
    ref = cv2.resize(reference, size, interpolation=cv2.INTER_AREA)
    margin = cfg["cell_margin_frac"]
    cells = [prepare_cell(c) for c in split_cells(picture, margin)]
    tiles = [prepare_cell(t) for t in split_cells(ref, margin)]
    all_scores = [[ncc(cell, tile) for tile in tiles] for cell in cells]   # 9 x 9
    out.update(
        board_found=True,
        brightness=float(pic_gray.mean()),
        sharpness=float(cv2.Laplacian(pic_gray, cv2.CV_64F).var()),
        glare_frac=float((pic_gray >= GLARE_LEVEL).mean()),
        cell_std=[float(c.std()) for c in cells],
        scores=[all_scores[i][i] for i in range(9)],                 # cell i vs reference cell i
        best_tile=[1 + int(np.argmax(row)) for row in all_scores],  # which reference cell it looks most like
    )
    return out


# ------------------------------------------------------------------ step 6: decide
def _result(result, reason, wrong_cells=None, analysis=None):
    return {"result": result, "reason": reason, "wrong_cells": wrong_cells or [], "analysis": analysis}


def _cells(nums):
    return ", ".join(str(n) for n in nums)


def decide(a, cfg):
    th = cfg.get("thresholds") or {}
    if not a["board_found"]:
        return _result("error", "board not found: %s" % a["problem"], analysis=a)
    missing = [k for k in THRESHOLD_KEYS if th.get(k) is None]
    if missing:
        return _result("error", "thresholds not chosen yet (%s): run vision/score_test_images.py first"
                       % ", ".join(missing), analysis=a)
    if th["mismatch_threshold"] > th["match_threshold"]:
        return _result("error", "vision_config.json: mismatch_threshold is above match_threshold", analysis=a)
    if a["brightness"] < th["min_brightness"]:
        return _result("error", "picture too dark (brightness %.0f)" % a["brightness"], analysis=a)
    if a["sharpness"] < th["min_sharpness"]:
        return _result("error", "picture too blurry (sharpness %.0f)" % a["sharpness"], analysis=a)
    if a["glare_frac"] > th["max_glare_frac"]:
        return _result("error", "too much glare (%.1f%% burnt out)" % (100 * a["glare_frac"]), analysis=a)
    blank = [i + 1 for i, s in enumerate(a["cell_std"]) if s < th["min_cell_std"]]
    if blank:
        return _result("error", "cells look empty or covered: %s" % _cells(blank), analysis=a)
    wrong, unsure = [], []
    for i, s in enumerate(a["scores"]):
        if s >= th["match_threshold"]:
            continue
        (wrong if s < th["mismatch_threshold"] else unsure).append(i + 1)
    if unsure:
        return _result("error", "uncertain match in cells %s" % _cells(unsure), analysis=a)
    if wrong:
        return _result("invalid", "wrong cells: %s" % _cells(wrong), wrong_cells=wrong, analysis=a)
    return _result("valid", "all 9 cells match the reference", analysis=a)


# ------------------------------------------------------------------ entry points
def validate_frame(frame, cfg=None, reference=None):
    """Check one camera frame. Any failure -> error (never valid)."""
    try:
        cfg = cfg or load_config()
        reference = reference if reference is not None else load_reference(cfg)
        if frame is None or getattr(frame, "ndim", 0) != 3:
            return _result("error", "no usable camera frame")
        return decide(analyze(frame, reference, cfg), cfg)
    except Exception as e:
        return _result("error", "validator failed: %s" % e)


def validate_from_camera(camera_index=0, warmup=30, cfg=None, reference=None):
    """Take a FRESH frame from the camera and check it. Returns (result_dict, frame or None)."""
    from vision.camera import CameraError, capture_frame
    try:
        frame = capture_frame(camera_index, warmup)
    except CameraError as e:
        return _result("error", "camera: %s" % e), None
    return validate_frame(frame, cfg, reference), frame
