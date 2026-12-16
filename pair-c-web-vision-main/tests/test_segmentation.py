"""Tests for vision/segmentation.py (step 2). Computer-drawn boards; one regression check on the real phone photo."""
from pathlib import Path

import cv2
import numpy as np
import pytest

from vision import segmentation as S

PLYWOOD_BGR = (120, 170, 200)        # warm beige, OpenCV hue ~19 like the real plywood
PIECE_W, PIECE_H = 100, 167          # aspect 0.6


def region(w=900, h=1000):
    return {"image_size": [w, h], "panel_corners_px": [[150, 100], [750, 100], [750, 900], [150, 900]],
            "column_u": [[0.0, 1 / 3], [1 / 3, 2 / 3], [2 / 3, 1.0]], "roi_extend_below_frac": 0.06}


# values for these DRAWN test boards only (not the real cards: those live in vision_config.json)
BOARD_SEG = {"piece_aspect_w_over_h": 0.6, "piece_count_tolerance": 0.5, "plywood_hue_search": [5, 35],
             "plywood_hue_tol": 5, "plywood_sat_range": [12, 140], "plywood_min_value": 60}


def cfg():
    return {"regions": {"test": region()}, "segmentation": dict(BOARD_SEG)}


def piece(seed):
    rng = np.random.default_rng(seed)
    base = rng.integers(0, 3)
    img = np.zeros((PIECE_H, PIECE_W, 3), np.uint8)
    img[:] = [(200, 60, 140), (220, 120, 40), (150, 40, 200)][base]          # purple / blue / pink
    for _ in range(12):
        x, y = rng.integers(0, PIECE_W - 20), rng.integers(0, PIECE_H - 20)
        cv2.rectangle(img, (int(x), int(y)), (int(x + 20), int(y + 20)), tuple(int(v) for v in rng.integers(0, 255, 3)), -1)
    return img


def board(missing=(), bottoms=(900, 930, 900), shift_x=(0, 0, 0), gap=0):
    """3 stacks resting at different heights. missing = set of (col, row) left out; stacks fall down (gravity)."""
    img = np.zeros((1000, 900, 3), np.uint8)
    img[:] = PLYWOOD_BGR
    img = cv2.add(img, np.random.default_rng(0).integers(0, 12, img.shape, dtype=np.uint8))   # wood grain-ish noise
    for k in range(3):
        cx = 150 + 100 + 200 * k + shift_x[k]
        rows = [r for r in range(3) if (k, r) not in missing]
        y = bottoms[k]
        for i, r in enumerate(reversed(rows)):
            img[y - PIECE_H:y, cx - PIECE_W // 2:cx + PIECE_W // 2] = piece(10 * k + r)
            y -= PIECE_H + gap
    return img


def test_full_board_gives_9_slices_in_order():
    s = S.segment(board(), cfg(), "test")
    assert [x["cell"] for x in s["slices"]] == list(range(1, 10))
    for c in s["columns"]:
        assert abs(c["piece_count_estimate"] - 3) < 0.2
    # middle column sits 30 px lower: its slices must follow it
    assert s["slices"][1]["rect"][3] > s["slices"][0]["rect"][3] + 20


def test_seamless_boundaries_stay_within_10_percent():
    """Pieces touching with no gap and no edge step: little evidence, must still stay inside +-10% of a slice."""
    s = S.segment(board(), cfg(), "test")
    for k, bottom in enumerate((900, 930, 900)):
        col = s["columns"][k]["slices"]
        for r, sl in enumerate(col[:2]):
            true_seam = bottom - (2 - r) * PIECE_H - 100 + s["geo"]["py"]   # canvas y = image y - panel top + top margin
            assert abs(sl["rect"][3] - true_seam) <= 0.10 * PIECE_H


def test_boundaries_find_a_small_gap_between_pieces():
    gap = 4
    s = S.segment(board(gap=gap), cfg(), "test")
    for k, bottom in enumerate((900, 930, 900)):
        col = s["columns"][k]["slices"]
        for r, sl in enumerate(col[:2]):
            gap_top = bottom - (2 - r) * PIECE_H - (2 - r) * gap - 100 + s["geo"]["py"]
            assert gap_top - 3 <= sl["rect"][3] <= gap_top + gap + 3


@pytest.mark.parametrize("missing", [{(0, 0)}, {(1, 2)}, {(2, 1)}, {(1, 0), (1, 1)}])
def test_missing_piece_is_an_error(missing):
    with pytest.raises(S.SegmentationError, match="pieces missing"):
        S.segment(board(missing=missing), cfg(), "test")


def test_empty_board_is_an_error():
    with pytest.raises(S.SegmentationError, match="pieces missing"):
        S.segment(board(missing={(k, r) for k in range(3) for r in range(3)}), cfg(), "test")


def test_stack_shifted_past_the_box_is_still_found():
    # left stack pushed 30 px left: its left edge is 20 px outside the clicked panel box (side margin 8%)
    s = S.segment(board(shift_x=(-70, 0, 0)), cfg(), "test")
    assert s["columns"][0]["piece_width_px"] >= 0.95 * PIECE_W


def test_missing_region_and_wrong_shape_are_errors():
    with pytest.raises(S.SegmentationError, match="pick_regions"):
        S.segment(board(), {"regions": {}, "segmentation": dict(BOARD_SEG)}, "camera")
    with pytest.raises(S.SegmentationError, match="other shape"):
        S.segment(cv2.resize(board(), (900, 600)), cfg(), "test")


def test_same_picture_smaller_is_scaled():
    s = S.segment(cv2.resize(board(), (450, 500), interpolation=cv2.INTER_AREA), cfg(), "test")
    assert len(s["slices"]) == 9


def test_black_frame_is_an_error():
    with pytest.raises(S.SegmentationError):
        S.segment(np.zeros((1000, 900, 3), np.uint8), cfg(), "test")


from vision.synth import old_config  # noqa: E402  (the photo below belongs to the archived region)

PHOTO = Path(S.VISION_DIR) / "reference" / "machine_correct_new_01.jpg"
needs_photo = pytest.mark.skipif(not PHOTO.exists() or "camera" not in (old_config().get("regions") or {}),
                                 reason="reference photo or its clicked 'camera' region not present")


@needs_photo
def test_reference_photo_regression():
    """Regression only (the same photo the settings were calibrated on), not proof of accuracy."""
    s = S.segment(cv2.imread(str(PHOTO)), old_config(), "camera")
    assert len(s["slices"]) == 9
    assert all(abs(c["piece_count_estimate"] - 3.0) <= 0.1 for c in s["columns"])
    assert all(c["card_h_source"] == "stack height" for c in s["columns"])


def test_top_margin_extends_the_search_upwards():
    s = S.segment(board(), cfg(), "test")
    assert s["geo"]["py"] == pytest.approx(0.05 * 800 / 3, abs=0.5)      # 5% of a slice height (box 800 px / 3)


def test_one_shared_piece_width_is_used_for_counting():
    s = S.segment(board(), cfg(), "test")
    assert s["piece_width_source"].startswith("median")
    assert s["shared_piece_width_px"] == pytest.approx(PIECE_W, abs=4)
    c = cfg()
    c["regions"]["test"]["piece_width_u"] = PIECE_W / 600.0              # calibrated value (panel 600 px wide)
    s = S.segment(board(), c, "test")
    assert s["piece_width_source"] == "calibrated"


def test_piece_width_far_from_calibration_is_an_error():
    c = cfg()
    c["regions"]["test"]["piece_width_u"] = 1.5 * PIECE_W / 600.0         # as if the camera moved closer/farther
    with pytest.raises(S.SegmentationError, match="calibrated"):
        S.segment(board(), c, "test")


def test_holes_inside_a_piece_are_filled():
    img = board()
    # paint a plywood-coloured patch INSIDE the middle piece of column 1 (like the yellow car)
    img[580:640, 220:280] = PLYWOOD_BGR
    s = S.segment(img, cfg(), "test")
    c = s["columns"][0]
    assert abs(c["piece_count_estimate"] - 3) < 0.2
    assert c["piece_width_px"] >= 0.95 * PIECE_W


def _recolour_to_plywood_hue(img, quads, hue, sat=None, band=(8, 40)):
    hsv = cv2.cvtColor(img, cv2.COLOR_BGR2HSV)
    area = np.zeros(img.shape[:2], np.uint8)
    for q in quads:
        cv2.fillPoly(area, [np.int32(q)], 1)
    sel = (area > 0) & (hsv[..., 0] >= band[0]) & (hsv[..., 0] <= band[1])
    hsv[..., 0][sel] = hue
    if sat is not None:
        hsv[..., 1][sel] = sat
    return cv2.cvtColor(hsv, cv2.COLOR_HSV2BGR), sel[area > 0].mean()


@needs_photo
@pytest.mark.parametrize("sat", [None, 55])
def test_pink_art_recoloured_to_plywood_hue_still_segments(sat):
    """New cards: the pink / magenta art of cells 7 and 9 (hue 140-179, ~25% of those cards) pushed to the plywood
    hue. With plywood saturation (55) counts stay ~3.0 and the boundaries stay within 10% of a slice height. With the
    card's own (higher) saturation column 1 loses part of card 7 (count ~2.5, still inside +-0.5): known weak point
    (docs/VISION_SUCCESS_CRITERIA.md section 7). The validator no longer uses these cuts (2026-12-16, vision/cards.py):
    it knows a card by its drawing more than by its colours, and the puzzle IS correct, so never `invalid`."""
    cfg_real = old_config()
    img = cv2.imread(str(PHOTO))
    base = S.segment(img, cfg_real, "camera")
    quads = [base["slices"][6]["quad_px"], base["slices"][8]["quad_px"]]
    edited, frac = _recolour_to_plywood_hue(img, quads, base["plywood_hue"], sat, band=(140, 179))
    assert frac > 0.10                                                    # a real change: >10% of those cells
    if sat is None:
        from vision import puzzle_validator as PV
        assert PV.validate_frames([edited], cfg_real, "camera")["result"] != "invalid"
        return
    s = S.segment(edited, cfg_real, "camera")
    for c, c0 in zip(s["columns"], base["columns"]):
        assert abs(c["piece_count_estimate"] - 3.0) <= 0.15
        slice_h = (c0["stack"][3] - c0["stack"][1]) / 3
        for a, b in zip(c["slices"][:2], c0["slices"][:2]):
            assert abs(a["rect"][3] - b["rect"][3]) <= 0.10 * slice_h
