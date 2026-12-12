"""Phase 4: the backend runs the camera check on validation_requested.
The camera is FAKED here (tests only): it either fails, returns a plain gray frame (no board),
or returns OUR REAL board photos from vision/test_images/ (skipped until there are at least 5 correct and
5 wrong REAL photos). The decision is vision/puzzle_validator.py (step 6)."""
import json
import time

import cv2
import numpy as np
import pytest

from backend.app import CameraValidator
from backend.pico_bridge import PicoBridge
from backend.sim_pico import SimPico
from backend.state import MachineStore
from tests.test_bridge import HELLO, REQ4, STATE, FakeTransport, run_bridge
from vision import camera
from vision import puzzle_validator as PV
from vision import segmentation as S


def fake_camera(frame):
    """A check() that uses a given frame instead of the real camera, then the REAL step-6 validator."""
    def check(index, warmup):
        return PV.validate_frames([frame]), frame
    return check


def test_camera_missing_gives_error_and_a_log(tmp_path, monkeypatch):
    def broken(*a, **k):
        raise camera.CameraError("could not open camera 7")
    monkeypatch.setattr(camera, "open_camera", broken)
    v = CameraValidator(camera_index=7, warmup=1, logs_dir=tmp_path)   # uses the real validate_from_camera
    v.boot_id_source = lambda: 5
    out = v(4)
    assert out["result"] == "error" and "camera" in out["reason"]
    logs = list(tmp_path.glob("*_boot5_req4.json"))
    assert len(logs) == 1 and not list(tmp_path.glob("*.jpg"))
    rec = json.loads(logs[0].read_text())
    assert rec["result"] == "error" and rec["request_id"] == 4 and rec["boot_id"] == 5


def test_no_board_frame_gives_error_and_saves_frame(tmp_path):
    gray = np.full((480, 640, 3), 120, np.uint8)
    v = CameraValidator(logs_dir=tmp_path, check=fake_camera(gray))
    out = v(1)
    assert out["result"] == "error" and out["wrong_cells"] == []
    assert len(list(tmp_path.glob("*.jpg"))) == 1
    rec = json.loads(next(tmp_path.glob("*.json")).read_text())
    assert rec["analysis"]["frames"][0]["ok"] is False and rec["frame_file"].endswith(".jpg")


def test_crashing_check_gives_error(tmp_path):
    def crash(index, warmup):
        raise RuntimeError("boom")
    assert CameraValidator(logs_dir=tmp_path, check=crash)(1)["result"] == "error"


def test_bridge_sends_camera_result_and_dashboard_gets_wrong_cells(tmp_path):
    """Round trip: validation_requested -> validator -> validation_result with the same id.
    The validator here is a TEST STUB answering invalid (never valid) to check the wiring."""
    t = FakeTransport([HELLO, STATE, REQ4])
    store = MachineStore("pico")
    stub = lambda rid: {"result": "invalid", "reason": "wrong cells: 2, 4", "wrong_cells": [4, 2, 99]}
    run_bridge(PicoBridge(store, lambda: t, validator=stub), lambda: t.written)
    assert t.written == [{"type": "validation_result", "request_id": 4, "result": "invalid"}]
    assert store.last_validation["wrong_cells"] == [2, 4]          # sorted, bad numbers dropped
    assert store.snapshot(0)["validation"]["last"]["wrong_cells"] == [2, 4]


def test_simulated_game_with_camera_validator_never_wins_on_a_board_without_pieces(tmp_path):
    """Full simulated game with the real CameraValidator + real step-6 validator. The frame shows no puzzle,
    so the game must end in CAMERA_ERROR, never WIN."""
    gray = np.full((480, 640, 3), 120, np.uint8)
    v = CameraValidator(logs_dir=tmp_path, check=fake_camera(gray))
    store = MachineStore("sim")
    b = PicoBridge(store, lambda: SimPico(speed=100, loop=False, seed=13), validator=v)
    v.boot_id_source = lambda: store.boot_id
    run_bridge(b, lambda: store.state is not None and store.state["phase"] in ("CAMERA_ERROR", "WIN"),
               timeout=10)
    assert store.state["phase"] == "CAMERA_ERROR"
    assert store.last_validation["result"] == "error"
    assert list(tmp_path.glob("*_req1.json"))


# synthetic_* pictures are computer-made (vision/make_synthetic.py): NEVER treated as real photos here
PHOTOS = sorted(p for p in (S.VISION_DIR / "test_images").glob("*.jpg") if not p.name.lower().startswith("synthetic_"))
ENOUGH = (sum(p.stem.startswith("valid_") for p in PHOTOS) >= 5 and sum(p.stem.startswith("invalid_") for p in PHOTOS) >= 5)


@pytest.mark.parametrize("photo", PHOTOS or [None], ids=[p.stem for p in PHOTOS] or ["no-photos"])
def test_real_photo_through_backend(photo, tmp_path):
    if photo is None:
        pytest.skip("no real photos yet in vision/test_images/")
    if not ENOUGH:
        pytest.skip("fewer than 5 correct + 5 wrong REAL photos: thresholds NOT VERIFIED on real photos")
    out = CameraValidator(logs_dir=tmp_path, check=fake_camera(cv2.imread(str(photo))))(1)
    if photo.stem.startswith("valid_"):
        assert out["result"] == "valid", out["reason"]
    elif photo.stem.startswith("invalid_"):
        assert out["result"] == "invalid", out["reason"]
    elif photo.stem.startswith("error_"):
        assert out["result"] == "error", out["reason"]
