"""Tests for the SYNTHETIC picture maker (vision/synth.py, make_synthetic.py) and the tolerance report logic.
They use the reference photo machine_correct_new_01.jpg + its clicked 'camera' region + the repainted tiles;
skipped if those are not present."""
import json
from pathlib import Path

import cv2
import numpy as np
import pytest

from vision import make_synthetic as MS
from vision import segmentation as S
from vision import synth as Y
from vision import tolerance_report as TR

PHOTO = Path(S.VISION_DIR) / "reference" / "machine_correct_new_01.jpg"
TILES = Path(S.VISION_DIR) / "reference" / "tiles"
PROFILE = "camera"
needs_photo = pytest.mark.skipif(
    not PHOTO.exists() or PROFILE not in (S.load_config().get("regions") or {}),
    reason="reference photo or its clicked 'camera' region not present")


@pytest.fixture(scope="module")
def scene():
    return Y.build_scene(cv2.imread(str(PHOTO)), S.load_config(), PROFILE, pieces_dir=TILES)


@needs_photo
def test_plate_is_an_empty_board(scene):
    with pytest.raises(S.SegmentationError, match="pieces missing"):
        S.segment(scene.plate, S.load_config(), PROFILE)


@needs_photo
def test_redrawn_correct_puzzle_segments_like_the_photo(scene):
    s = S.segment(Y.render(scene, Y.correct()), S.load_config(), PROFILE)
    assert all(abs(c["piece_count_estimate"] - 3) < 0.15 for c in s["columns"])


@needs_photo
def test_sideways_shift_stops_at_the_dividers(scene):
    img = Y.render(scene, Y.correct(), Y.perturbation("shift_x_frac", 1.5, 1))
    s = S.segment(img, S.load_config(), PROFILE)
    for sl in s["slices"]:
        left, right = scene.limits[sl["cell"] - 1]
        q = np.float32(sl["quad_px"])
        assert q[:, 0].min() >= left - 6 and q[:, 0].max() <= right + 6


@needs_photo
def test_make_synthetic_writes_labelled_files(tmp_path):
    manifest = MS.make_all(out_dir=tmp_path)
    names = [it["file"] for it in manifest["images"]]
    assert all(n.startswith("synthetic_") for n in names)
    assert "NOT real photos" in manifest["_note"]
    assert {it["expected"] for it in manifest["images"]} == {"valid", "invalid", "error", "not_valid",
                                                             "valid_or_error"}
    assert {it["group"] for it in manifest["images"]} == {"correct", "wrong", "error", "outside", "camera"}
    wrong = [it for it in manifest["images"] if it["expected"] == "invalid"]
    hidden = [it for it in wrong if "hidden" in it["file"]]               # wrong puzzles with one marker hidden
    assert len(hidden) == 2 and all(it["note"] == "DEGRADED" for it in hidden)
    assert len(wrong) == len(Y.WRONG_SET) + len(MS.WRONG_UNDER_50) + len(MS.CAM_WRONG) + len(hidden)
    cam = [it for it in manifest["images"] if it["group"] == "camera"]
    assert cam and all(it["markers"] for it in cam) and not any(it.get("markers") for it in manifest["images"]
                                                                if it["group"] != "camera")
    assert all(it["wrong_cells"] for it in wrong)
    saved = json.loads((tmp_path / "synthetic_manifest.json").read_text(encoding="utf-8"))
    assert saved == manifest and not MS.images_missing(saved, tmp_path)
    assert Y.BLACK_NAME + ".jpg" in [it["file"] for it in saved["images"]]
    black = cv2.imread(str(tmp_path / (Y.BLACK_NAME + ".jpg")))
    with pytest.raises(S.SegmentationError):
        S.segment(black, S.load_config(), PROFILE)


def test_wrong_set_covers_every_required_kind():
    hows = " ".join(how for _, _, _, how in Y.WRONG_SET)
    for needle in ("same column", "different columns", "180 degrees", "90 degrees", "blank", "old"):
        assert needle in hows


def test_picture_is_accepted_only_if_every_slice_passes():
    th = {"hist": 0.6, "layout": 0.5, "margin": 0.0}
    good = {"own": [(0.9, 0.9, 0.3)] * 9}
    one_bad = {"own": [(0.9, 0.9, 0.3)] * 8 + [(0.95, 0.42, 0.25)]}      # like a 180-degree piece
    assert TR.picture_accepted(good, th)
    assert not TR.picture_accepted(one_bad, th)
    assert not TR.picture_accepted({"error": "pieces missing"}, th)


def test_gap_logic():
    s_ok = {"c_hist": 0.8, "c_layout": 0.6, "c_margin": 0.2, "wrong_slices": np.array([[0.95, 0.4, 0.2], [0.5, 0.7, -0.3]])}
    g = TR.gap_at([s_ok])
    assert g["gap"] and not g["layout_alone"] and not g["hist_alone"]
    s_bad = dict(s_ok, wrong_slices=np.array([[0.9, 0.65, 0.1]]))
    assert not TR.gap_at([s_bad])["gap"]
