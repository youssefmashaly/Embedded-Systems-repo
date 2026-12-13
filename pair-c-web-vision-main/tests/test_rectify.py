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
def test_sticker_sheet_is_30mm_markers_with_5mm_border():
    """Ahmed 2026-12-13: 4 x 4 cm stickers = 30 mm marker + 5 mm white border."""
    sheet = MM.make_sheet()
    found = R.detect(sheet)
    assert sorted(found) == [0, 1, 2, 3]
    for q in found.values():
        assert abs(R.marker_side(q) / 300 * 25.4 - 30.0) < 0.5            # 300 dpi -> mm
    assert MM.MARKER_MM + 2 * MM.BORDER_MM == 40.0
    assert MM.SHEET.name == "aruco_markers_A4.png"


def test_machine_measurements_are_stored_and_fit_the_reference():
    """Ahmed's numbers (not measured by Pair C) vs the reference photo: the card size in cm at 35 px/cm is within 10%."""
    cfg = S.load_config()
    m = cfg["machine"]
    assert m["card_cm"] == [4.0, 7.0] and m["sticker_cm"] == 4.0 and m["marker_cm"] == 3.0
    assert "Ahmed" in m["_note"] and "not measured" in m["_note"]
    reg = cfg["regions"]["camera"]
    c = np.float32(reg["panel_corners_px"])
    wr = (np.linalg.norm(c[1] - c[0]) + np.linalg.norm(c[2] - c[3])) / 2
    hr = (np.linalg.norm(c[3] - c[0]) + np.linalg.norm(c[2] - c[1])) / 2
    w_cm = reg["piece_width_u"] * wr / m["reference_px_per_cm"]
    h_cm = reg["card_h_u"] * hr / m["reference_px_per_cm"]
    assert abs(w_cm / 4.0 - 1) < 0.10 and abs(h_cm / 7.0 - 1) < 0.10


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
@pytest.mark.parametrize("mid,name", [(0, "TL"), (1, "TR"), (2, "BR"), (3, "BL")])
def test_one_hidden_marker_is_degraded_and_named(marked, mid, name):
    img, _ = marked
    _, info = R.check_one(Y.cover_marker(img, mid, (45, 45, 50)), cfg_on())
    assert info["degraded"].startswith("%s (ID %d) missing" % (name, mid))
    assert info["residual_px"] < 1.0 and len(info["markers"]) == 3


@needs_inputs
def test_two_hidden_markers_are_an_error_naming_them(marked):
    img, _ = marked
    with pytest.raises(R.RectifyError, match=r"markers not found: TR \(ID 1\), BR \(ID 2\)"):
        R.check_one(Y.cover_marker(Y.cover_marker(img, 1), 2), cfg_on())


@needs_inputs
def test_hidden_marker_answer_says_degraded(marked):
    img, _ = marked
    out = PV.validate_frames([Y.cover_marker(img, 2, (45, 45, 50))], cfg_on(), "camera")
    assert out["result"] == "valid" and "DEGRADED: BR (ID 2) missing" in out["reason"] and out["degraded"]


def test_store_reference_refuses_markers_of_the_wrong_size(tmp_path):
    cfg_path = tmp_path / "cfg.json"
    cfg_path.write_text(json.dumps({"rectify": {}, "machine": {"reference_px_per_cm": 35.0, "marker_cm": 3.0}}),
                        encoding="utf-8")
    pic = tmp_path / "ref.png"
    cv2.imwrite(str(pic), Y.draw_markers(np.full((1080, 1920, 3), 160, np.uint8), side=70))   # 2 cm, not 3 cm
    with pytest.raises(SystemExit, match="wrong size"):
        R.store_reference(pic, cfg_path)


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
def test_marker_moved_as_a_whole_is_caught_only_when_far(marked):
    """Known limit (documented): a sticker re-glued up to about 25 px (0.7 cm) away from its reference place still
    fits the homography (residual < 3 px); about 32 px (0.9 cm) or more is caught. Re-run --store-reference after
    re-gluing any sticker."""
    photo = cv2.imread(str(PHOTO))

    def moved_marker(d):
        centres = dict(Y.SYN_MARKERS)
        centres[2] = (centres[2][0] + 0.8 * d, centres[2][1] - 0.6 * d)
        return R.detect(Y.draw_markers(photo, centres=centres))
    _, info = R.homography(moved_marker(20), cfg_on(), (1920, 1080))
    assert info["residual_px"] < 3.0                                       # NOT caught
    with pytest.raises(R.RectifyError, match="one flat plane"):
        R.homography(moved_marker(35), cfg_on(), (1920, 1080))             # caught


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
    """The 4 cm stickers reach about 12 px into the straightened canvas (0.5 cm gap to the panel, 30 px margin)."""
    img, _ = marked
    cfg = S.load_config()
    s = S.segment(img, cfg, "camera")
    assert all(abs(c["piece_count_estimate"] - 3.0) <= 0.05 for c in s["columns"])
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


# ------------------------------------------------------------------ placement guide (2026-12-13)
def test_placement_guide_geometry_and_camera_range():
    """The placement guide: stickers inside the 5 cm strips and above the cards; the computed camera window (ASSUMED
    70 deg field of view, NOT VERIFIED) is not empty and its ends are what the gates say."""
    from vision import placement_guide as G
    for i, (x, y) in G.sticker_centres().items():
        assert abs(min(x, G.PANEL_W - x) - G.STRIP_W / 2) < 1e-9        # centred in its strip
    assert G.TOP_GAP + G.STICKER <= G.PANEL_H - G.STACK_H               # top stickers above the cards
    base = json.loads(G.CONFIG.read_text(encoding="utf-8"))
    cfg = G.model_cfg(base)
    assert G.check(cfg, G.REF_DISTANCE) is None                         # the reference itself passes
    assert "outside the picture" in G.check(cfg, 25.0)                   # too near: stickers out
    assert "too small" in G.check(cfg, 80.0)                             # too far: markers < 60 px
    rows, _ = G.camera_table(base)
    straight, combined = rows[0][1], rows[4][1]
    assert straight[0] < G.REF_DISTANCE < straight[1]
    assert combined[0] >= straight[0] and combined[1] <= straight[1]
    assert G.simple_limits()["marker_60px_cm"] > straight[1] - 1
