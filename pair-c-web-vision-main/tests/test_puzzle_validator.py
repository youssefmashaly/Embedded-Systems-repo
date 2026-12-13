"""Tests of the step-6 decision (vision/puzzle_validator.py).
The pictures here are SYNTHETIC (drawn by vision/synth.py from the reference photo machine_correct_new_01.jpg
with the repainted tiles, in memory): they test the CODE,
they are NOT evidence that the real machine works. The thresholds are "provisional_synthetic" (NOT VERIFIED)."""
from pathlib import Path

import cv2
import numpy as np
import pytest

from backend.app import CameraValidator
from vision import camera
from vision import puzzle_validator as PV
from vision import segmentation as S
from vision import synth as Y

PHOTO = Path(S.VISION_DIR) / "reference" / "machine_correct_new_01.jpg"
TILES = Path(S.VISION_DIR) / "reference" / "tiles"
needs_photo = pytest.mark.skipif(
    not PHOTO.exists() or "camera" not in (S.load_config().get("regions") or {}),
    reason="reference photo or its clicked 'camera' region not present")
CAM = (1920, 1080)                             # (w, h) of the reference photo = the 'camera' region
OTHER = (640, 480)                             # a camera size no region was clicked for
PROFILE = "camera"   # picture FILES name their region explicitly; only an explicit name may scale it


@pytest.fixture(scope="module")
def scene():
    return Y.build_scene(cv2.imread(str(PHOTO)), S.load_config(), PROFILE, pieces_dir=TILES)


def run(img):
    return PV.validate_frames([img], profile=PROFILE)


# ------------------------------------------------------------------ config
def test_config_names_the_provisional_synthetic_thresholds():
    cfg = S.load_config()
    assert cfg["decision"]["thresholds"] == "provisional_synthetic"
    th, label = PV.thresholds(cfg)
    assert (th["hist_min"], th["layout_min"], th["margin_min"]) == (0.65, 0.55, 0.0)
    assert th["verified"] is False
    assert "NOT VERIFIED on real photos" in th["_note"] and "NOT VERIFIED" in label
    assert 3 <= th["frames"] <= 5 and th["max_retries"] == 3 and th["time_budget_s"] < 10


def test_missing_thresholds_give_error_never_valid():
    cfg = S.load_config()
    cfg["provisional_synthetic"] = dict(cfg["provisional_synthetic"], layout_min=None)
    out = PV.validate(lambda n: [np.zeros((640, 480, 3), np.uint8)] * n, cfg)
    assert out["result"] == "error" and "layout_min" in out["reason"]
    cfg["decision"]["thresholds"] = "does_not_exist"
    assert PV.validate_frames([np.zeros((640, 480, 3), np.uint8)], cfg)["result"] == "error"


# ------------------------------------------------------------------ classify (numbers only)
TH = {"hist_min": 0.66, "layout_min": 0.50, "margin_min": 0.0,
      "borderline_band": {"hist": 0.03, "layout": 0.05, "margin": 0.03}}


def cell(h, l, m, other=4):
    return {"cell": 1, "hist": h, "layout": l, "margin": m, "best_tile": 1, "best_other_tile": other}


def test_classify_pass_fail_borderline():
    assert PV.classify(cell(0.90, 0.85, 0.30), TH)["status"] == "pass"
    f = PV.classify(cell(0.90, 0.20, 0.10), TH)
    assert f["status"] == "fail" and "layout" in f["reason"]
    f = PV.classify(cell(0.90, 0.60, -0.20, other=7), TH)
    assert f["status"] == "fail" and "tile 7" in f["reason"]
    f = PV.classify(cell(0.50, 0.80, 0.20), TH)
    assert f["status"] == "fail" and "colours" in f["reason"]
    b = PV.classify(cell(0.90, 0.52, 0.20), TH)            # layout just above the threshold: not trusted
    assert b["status"] == "borderline" and b["confidence"] == 0.0
    assert PV.classify(cell(0.90, 0.48, 0.20), TH)["status"] == "borderline"   # just below: retry, not invalid


def fake_attempts(results):
    """Replace one attempt by a scripted answer (numbers only, no pictures)."""
    it = iter(results)
    return lambda frames, cfg, ref, th, label, profile=None: next(it)


def test_borderline_retries_then_error(monkeypatch):
    calls = []
    monkeypatch.setattr(PV, "decide_attempt", fake_attempts(
        [({"result": "error", "reason": "borderline cells: 5", "wrong_cells": []}, True)] * 4))
    out = PV.validate(lambda n: calls.append(n) or [None] * n)
    assert out["result"] == "error" and out["attempts"] == 4 and "after 4 attempts" in out["reason"]
    assert calls == [3, 3, 3, 3]                           # 1 try + 3 retries, 3 fresh frames each


def test_borderline_then_clear_answer_is_used(monkeypatch):
    monkeypatch.setattr(PV, "decide_attempt", fake_attempts(
        [({"result": "error", "reason": "borderline", "wrong_cells": []}, True),
         ({"result": "invalid", "reason": "wrong cells: 5", "wrong_cells": [5]}, False)]))
    out = PV.validate(lambda n: [None] * n)
    assert out["result"] == "invalid" and out["wrong_cells"] == [5] and out["attempts"] == 2


def test_time_budget_stops_retries(monkeypatch):
    t = iter([0.0, 9.0, 9.0, 9.0])
    monkeypatch.setattr(PV, "decide_attempt", fake_attempts(
        [({"result": "error", "reason": "picture too blurry", "wrong_cells": []}, True)] * 4))
    out = PV.validate(lambda n: [None] * n, clock=lambda: next(t))
    assert out["result"] == "error" and out["attempts"] == 1


def test_camera_failure_is_error(monkeypatch):
    def broken(*a, **k):
        raise camera.CameraError("could not open camera 7")
    monkeypatch.setattr(camera, "open_camera", broken)
    out, frame = PV.validate_from_camera(7, 1)
    assert out["result"] == "error" and "camera" in out["reason"] and frame is None


# ------------------------------------------------------------------ synthetic pictures (SYNTHETIC, code test only)
@needs_photo
def test_synthetic_correct_is_valid(scene):
    out = run(Y.render(scene, Y.correct(), out_size=CAM))
    assert out["result"] == "valid", out["reason"]
    assert out["wrong_cells"] == [] and len(out["cells"]) == 9
    assert all(c["status"] == "pass" for c in out["cells"])
    assert "NOT VERIFIED" in out["reason"]


@needs_photo
@pytest.mark.parametrize("name,arr,cells,how", Y.WRONG_SET, ids=[w[0] for w in Y.WRONG_SET])
def test_synthetic_wrong_is_invalid_with_exact_cells(scene, name, arr, cells, how):
    out = run(Y.render(scene, arr, out_size=CAM))
    assert out["result"] == "invalid", out["reason"]
    assert out["wrong_cells"] == sorted(cells), out["reason"]


@needs_photo
def test_median_of_three_frames_ignores_one_bad_frame(scene):
    good = [Y.render(scene, Y.correct(), out_size=CAM, seed=s) for s in (1, 2)]
    out = PV.validate_frames(good + [np.zeros((CAM[1], CAM[0], 3), np.uint8)], profile=PROFILE)
    assert out["result"] == "valid" and out["frames_used"] == 2


@needs_photo
def test_empty_board_is_error(scene):
    plate = cv2.resize(scene.plate, CAM, interpolation=cv2.INTER_AREA)
    out = run(plate)
    assert out["result"] == "error" and "pieces missing" in out["reason"]


def test_black_frame_is_error_too_dark():
    out = run(np.zeros((CAM[1], CAM[0], 3), np.uint8))
    assert out["result"] == "error" and "too dark" in out["reason"]


@needs_photo
def test_heavy_blur_is_error(scene):
    out = run(Y.render(scene, Y.correct(), Y.perturbation("blur_frac", 3.0), out_size=CAM))
    assert out["result"] == "error" and "blurry" in out["reason"]


def test_unknown_camera_size_is_error():
    out = PV.validate_frames([np.full((300, 900, 3), 128, np.uint8)])     # no profile named: auto-pick refuses
    assert out["result"] == "error" and "pick_regions" in out["reason"]


def test_live_camera_frame_of_other_size_is_error(monkeypatch):
    """Ahmed's protection: a LIVE frame never borrows a region picked on a picture of another size, even when
    the thresholds are marked verified. 640x480 = a laptop camera size no region was clicked for."""
    cfg = S.load_config()
    name = cfg["decision"]["thresholds"]
    cfg = dict(cfg, **{name: dict(cfg[name], verified=True)})
    assert all(tuple(r["image_size"]) != OTHER for k, r in cfg["regions"].items() if not k.startswith("_"))
    class FakeCap:
        def release(self):
            pass
    monkeypatch.setattr(camera, "open_camera", lambda *a, **k: FakeCap())
    monkeypatch.setattr(camera, "read_frame", lambda cap, n=1: np.full((OTHER[1], OTHER[0], 3), 128, np.uint8))
    out, frame = PV.validate_from_camera(0, 1, cfg=cfg)
    assert out["result"] == "error" and "no panel region was calibrated at 640x480" in out["reason"]


# ------------------------------------------------------------------ backend wiring
def test_backend_uses_the_puzzle_validator_by_default():
    from vision.puzzle_validator import validate_from_camera
    assert CameraValidator().check is validate_from_camera


@needs_photo
def test_backend_passes_wrong_cells_and_logs_scores(scene, tmp_path):
    img = Y.render(scene, Y.swap(2, 5), out_size=CAM)
    v = CameraValidator(logs_dir=tmp_path, check=lambda i, w: (run(img), img))
    out = v(3)
    assert out["result"] == "invalid" and out["wrong_cells"] == [2, 5]
    import json
    rec = json.loads(next(tmp_path.glob("*_req3.json")).read_text())
    assert rec["wrong_cells"] == [2, 5] and len(rec["analysis"]["frames"][0]["cells"]) == 9
