"""Moving camera: vision/rectify.py (marker straightening) and its wiring in puzzle_validator.
The markers in these pictures are SYNTHETIC (drawn by vision/synth.py on the reference photo); the camera moves use
a pinhole model with an ASSUMED 70 degree field of view. These test the CODE, not the real machine (NOT VERIFIED)."""
import json
from pathlib import Path

import cv2
import numpy as np
import pytest

from vision import camera
from vision import make_markers as MM
from vision import puzzle_validator as PV
from vision import rectify as R
from vision import segmentation as S
from vision import synth as Y

PHOTO = Path(S.VISION_DIR) / "reference" / "machine_correct_new_01.jpg"
TILES = Path(S.VISION_DIR) / "reference" / "tiles"
needs_inputs = pytest.mark.skipif(
    not PHOTO.exists() or "camera" not in (S.load_config().get("regions") or {})
    or not (S.load_config().get("rectify") or {}).get("reference"),
    reason="reference photo, 'camera' region or stored marker reference not present")


def cfg_on():
    cfg = S.load_config()
    cfg["rectify"]["enabled"] = True
    return cfg


@pytest.fixture(scope="module")
def marked():
    """The correct puzzle re-drawn, with the SYNTHETIC markers."""
    cfg = S.load_config()
    scene = Y.build_scene(cv2.imread(str(PHOTO)), cfg, "camera", pieces_dir=TILES)
    return Y.draw_markers(Y.render(scene, Y.correct())), scene


def moved(img, **move):
    move.setdefault("_keep_inside", True)
    return Y.apply_camera_move(img, move, S.load_config())


# ------------------------------------------------------------------ marker sheets
def test_both_marker_sheets_have_the_four_markers():
    for size in (30, 40):
        sheet = MM.make_sheet(size)
        found = R.detect(cv2.resize(sheet, None, fx=0.4, fy=0.4))
        assert sorted(found) == [0, 1, 2, 3]
    assert MM.sheet_path(30).name == "aruco_markers_30mm_A4.png"
    assert MM.sheet_path(40).name == "aruco_markers_40mm_A4.png"


def test_flag_is_off_and_reference_is_labelled_synthetic():
    rc = S.load_config()["rectify"]
    assert rc["enabled"] is False
    assert rc["reference"]["synthetic"] is True and "SYNTHETIC" in rc["reference"]["_note"]
    assert "NOT VERIFIED" in rc["_hfov_deg"]


# ------------------------------------------------------------------ geometry
@needs_inputs
def test_unmoved_picture_is_straightened_to_itself(marked):
    img, _ = marked
    out, info = R.check_one(img, cfg_on())
    assert info["residual_px"] < 0.5 and abs(info["pose"]["distance_ratio"] - 1) < 0.02
    assert float(np.mean(cv2.absdiff(out, img))) < 3.0


@needs_inputs
def test_pose_is_estimated_from_the_markers(marked):
    """Same pinhole model as the synthetic move (circular): checks the maths, not the real camera."""
    img, _ = marked
    _, info = R.check_one(moved(img, pitch_deg=15, yaw_deg=-10, roll_deg=5, distance_frac=0.2), cfg_on())
    p = info["pose"]
    assert abs(p["pitch_deg"] - 15) < 1.5 and abs(p["yaw_deg"] + 10) < 1.5 and abs(p["roll_deg"] - 5) < 1.5
    assert abs(p["distance_ratio"] - 1.2) < 0.05


@needs_inputs
def test_missing_marker_is_named(marked):
    img, _ = marked
    with pytest.raises(R.RectifyError, match=r"markers not found: TL \(ID 0\)"):
        R.check_one(Y.cover_marker(img, 0), cfg_on())


@needs_inputs
def test_camera_far_away_gives_markers_too_small(marked):
    img, _ = marked
    with pytest.raises(R.RectifyError, match="camera too far"):
        R.check_one(moved(img, distance_frac=1.0, _keep_inside=False), cfg_on())


@needs_inputs
def test_bent_or_misread_marker_gives_residual_error(marked):
    img, _ = marked
    found = R.detect(img)
    found[2] = found[2].copy()
    found[2][1] += (14.0, -10.0)                                  # one corner of BR off its square: bent / misread
    with pytest.raises(R.RectifyError, match="one flat plane"):
        R.homography(found, cfg_on(), (img.shape[1], img.shape[0]))


@needs_inputs
def test_marker_moved_as_a_whole_is_NOT_caught_by_the_residual(marked):
    """Known limit (documented): 4 markers fit a homography almost exactly, so a marker re-glued elsewhere after the
    reference photo passes the residual gate. Fix on the machine: re-run --store-reference after re-gluing."""
    img, _ = marked
    centres = dict(Y.SYN_MARKERS)
    centres[2] = (centres[2][0] + 25, centres[2][1] - 20)
    _, info = R.check_one(Y.draw_markers(cv2.imread(str(PHOTO)), centres=centres), cfg_on())
    assert info["residual_px"] < 3.0


@needs_inputs
def test_very_oblique_camera_is_an_error(marked):
    img, _ = marked
    with pytest.raises(R.RectifyError, match="oblique|not fully in view|markers not found"):
        R.check_one(moved(img, pitch_deg=45, _keep_inside=False), cfg_on())


# ------------------------------------------------------------------ 3 frames
@needs_inputs
def test_camera_moving_between_frames_is_an_error(marked):
    img, _ = marked
    shifted = np.roll(img, 8, axis=1)
    with pytest.raises(R.RectifyError, match="camera moving"):
        R.rectify_frames([img, img, shifted], cfg_on(), "camera", 2)
    out, info = R.rectify_frames([img, img, np.roll(img, 1, axis=1)], cfg_on(), "camera", 2)
    assert len(out) == 3 and info["corner_motion_px"] <= 3.0


@needs_inputs
def test_camera_moving_is_retried_then_error(marked):
    img, _ = marked
    calls = []

    def grab(n):
        calls.append(n)
        return [img, np.roll(img, 10, axis=0), img]
    out = PV.validate(grab, cfg_on(), "camera")
    assert out["result"] == "error" and "camera moving" in out["reason"]
    assert out["attempts"] == 4 and len(calls) == 4              # retried first, error after the retries


@needs_inputs
def test_exact_size_rule_still_holds_on_the_raw_frame(marked):
    img, _ = marked
    small = cv2.resize(img, (1280, 720), interpolation=cv2.INTER_AREA)
    with pytest.raises(R.RectifyError, match="no panel region was calibrated at 1280x720"):
        R.rectify_frames([small], cfg_on(), None, 1)


# ------------------------------------------------------------------ validator wiring
@needs_inputs
def test_moved_correct_puzzle_is_valid_with_markers(marked):
    img, _ = marked
    out = PV.validate_frames([moved(img, pitch_deg=-15, yaw_deg=10, distance_frac=0.25)], cfg_on(), "camera")
    assert out["result"] == "valid", out["reason"]
    assert out["analysis"]["rectify"]["frames_with_markers"] == 1


@needs_inputs
def test_moved_wrong_puzzle_stays_invalid(marked):
    _, scene = marked
    pic = moved(Y.draw_markers(Y.render(scene, Y.swap(2, 5))), pitch_deg=12, yaw_deg=-8, roll_deg=4)
    out = PV.validate_frames([pic], cfg_on(), "camera")
    assert out["result"] == "invalid" and out["wrong_cells"] == [2, 5], out["reason"]


@needs_inputs
def test_flag_off_uses_the_clicked_region_and_markers_do_not_disturb_it(marked):
    img, _ = marked
    cfg = S.load_config()
    assert PV.validate_frames([img], cfg, "camera")["result"] == "valid"


def test_ahmeds_guard_still_answers_error_with_markers_on(monkeypatch):
    cfg = S.load_config()
    cfg["rectify"]["enabled"] = True
    name = cfg["decision"]["thresholds"]
    assert cfg[name]["verified"] is False

    def must_not_open(*a, **k):
        raise AssertionError("camera opened although the thresholds are not verified")
    monkeypatch.setattr(camera, "open_camera", must_not_open)
    out, frame = PV.validate_from_camera(0, 1, cfg=cfg)
    assert out["result"] == "error" and "real-photo validation" in out["reason"] and frame is None


def test_store_reference_writes_the_four_markers(tmp_path):
    cfg_path = tmp_path / "cfg.json"
    cfg_path.write_text(json.dumps({"rectify": {"aruco_dict": "DICT_4X4_50"}}), encoding="utf-8")
    img = Y.draw_markers(np.full((1080, 1920, 3), 160, np.uint8))
    pic = tmp_path / "ref.png"
    cv2.imwrite(str(pic), img)
    ref = R.store_reference(pic, cfg_path, synthetic=True)
    assert ref["image_size"] == [1920, 1080] and sorted(ref["marker_corners_px"]) == ["0", "1", "2", "3"]
    tl = np.float32(ref["marker_corners_px"]["0"]).mean(axis=0)
    assert np.allclose(tl, Y.SYN_MARKERS[0], atol=1.0)
