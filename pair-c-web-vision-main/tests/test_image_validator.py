"""Tests of the image_validator CODE with a computer-drawn board (markers + a random picture),
seen at a slight angle. They prove the steps work (find markers, straighten, cut, compare); they
say NOTHING about real photos or real thresholds. Real photos: tests/test_real_photos.py."""
import copy

import cv2
import numpy as np
import pytest

from vision import image_validator as iv

MARKER = 60       # marker size in the drawn board, pixels
PIC = 300         # picture size in the drawn board, pixels


def make_reference(seed=1):
    """A 300x300 'picture': 9 tiles of different smooth random patterns."""
    rng = np.random.default_rng(seed)
    small = rng.integers(0, 256, (12, 12, 3), dtype=np.uint8)
    return cv2.resize(small, (PIC, PIC), interpolation=cv2.INTER_CUBIC)


def tile(img, n):
    r, c = divmod(n - 1, 3)
    return img[r * 100:(r + 1) * 100, c * 100:(c + 1) * 100]


def swap(img, a, b):
    out = img.copy()
    ta, tb = tile(img, a).copy(), tile(img, b).copy()
    tile(out, a)[:] = tb
    tile(out, b)[:] = ta
    return out


def make_frame(picture, hide_marker=None):
    """Board = picture with a marker diagonally outside each corner (inner corner touching the
    picture corner), on a white card, then warped into a 640x480 'camera frame' at an angle."""
    d = cv2.aruco.getPredefinedDictionary(cv2.aruco.DICT_4X4_50)
    pad = 30
    size = PIC + 2 * MARKER + 2 * pad
    board = np.full((size, size, 3), 255, np.uint8)
    p0 = pad + MARKER
    board[p0:p0 + PIC, p0:p0 + PIC] = picture
    spots = {0: (pad, pad), 1: (p0 + PIC, pad), 2: (p0 + PIC, p0 + PIC), 3: (pad, p0 + PIC)}
    for mid, (x, y) in spots.items():
        if mid != hide_marker:
            board[y:y + MARKER, x:x + MARKER] = cv2.cvtColor(
                cv2.aruco.generateImageMarker(d, mid, MARKER), cv2.COLOR_GRAY2BGR)
    src = np.float32([[0, 0], [size, 0], [size, size], [0, size]])
    dst = np.float32([[150, 40], [520, 60], [500, 440], [130, 420]])      # slight perspective
    frame = cv2.warpPerspective(board, cv2.getPerspectiveTransform(src, dst), (640, 480),
                                borderValue=(90, 90, 90))
    return frame


@pytest.fixture
def cfg():
    c = iv.load_config()
    c["warp_width"] = 300
    return c


def test_shipped_config_has_no_thresholds_yet():
    th = iv.load_config()["thresholds"]
    assert all(th[k] is None for k in iv.THRESHOLD_KEYS), \
        "thresholds must come from real photos (score_test_images.py), not be set before"


def test_correct_board_matches_every_cell(cfg):
    ref = make_reference()
    a = iv.analyze(make_frame(ref), ref, cfg)
    assert a["board_found"] and a["markers_found"] == [0, 1, 2, 3]
    assert min(a["scores"]) > 0.8
    assert a["best_tile"] == list(range(1, 10))


def test_swapped_cells_score_low_and_point_to_each_other(cfg):
    ref = make_reference()
    a = iv.analyze(make_frame(swap(ref, 2, 4)), ref, cfg)
    assert a["scores"][1] < 0.5 and a["scores"][3] < 0.5          # cells 2 and 4
    assert a["best_tile"][1] == 4 and a["best_tile"][3] == 2
    others = [s for i, s in enumerate(a["scores"]) if i not in (1, 3)]
    assert min(others) > 0.8


def test_missing_marker_or_no_board_is_error(cfg):
    ref = make_reference()
    out = iv.validate_frame(make_frame(ref, hide_marker=2), cfg, ref)
    assert out["result"] == "error" and "bottom_right" in out["reason"]
    blank = np.full((480, 640, 3), 128, np.uint8)
    assert iv.validate_frame(blank, cfg, ref)["result"] == "error"


def test_without_thresholds_even_a_perfect_board_is_error(cfg):
    ref = make_reference()
    out = iv.validate_frame(make_frame(ref), cfg, ref)
    assert out["result"] == "error" and "thresholds not chosen" in out["reason"]


def test_bad_input_and_missing_reference_are_error(cfg, tmp_path):
    assert iv.validate_frame(None, cfg, make_reference())["result"] == "error"
    c = copy.deepcopy(cfg)
    c["reference_image"] = "does_not_exist.png"
    out = iv.validate_frame(make_frame(make_reference()), c)
    assert out["result"] == "error" and "reference" in out["reason"]


def test_decision_rules(cfg):
    """The decision LOGIC, with made-up TEST-ONLY numbers (not our real thresholds)."""
    c = copy.deepcopy(cfg)
    c["thresholds"] = {"min_brightness": 40, "min_sharpness": 10, "max_glare_frac": 0.2,
                       "min_cell_std": 5, "match_threshold": 0.7, "mismatch_threshold": 0.4}
    ref = make_reference()
    assert iv.validate_frame(make_frame(ref), c, ref)["result"] == "valid"
    out = iv.validate_frame(make_frame(swap(ref, 2, 4)), c, ref)
    assert out["result"] == "invalid" and out["wrong_cells"] == [2, 4]
    a = iv.analyze(make_frame(ref), ref, c)
    a["scores"][4] = 0.55                                            # between the two thresholds
    assert iv.decide(a, c)["result"] == "error"
    a = iv.analyze(make_frame(ref), ref, c)
    a["cell_std"][0] = 1.0                                           # flat cell: empty / covered
    assert iv.decide(a, c)["result"] == "error"
    dark = (make_frame(ref) * 0.1).astype(np.uint8)
    assert iv.validate_frame(dark, c, ref)["result"] == "error"
    c["thresholds"]["mismatch_threshold"] = 0.9                      # nonsense config
    assert iv.validate_frame(make_frame(ref), c, ref)["result"] == "error"


def test_camera_failure_is_error(monkeypatch):
    import vision.camera as camera

    def broken(*a, **k):
        raise camera.CameraError("no camera")

    monkeypatch.setattr(camera, "capture_frame", broken)
    out, frame = iv.validate_from_camera(0, 1)
    assert out["result"] == "error" and frame is None
