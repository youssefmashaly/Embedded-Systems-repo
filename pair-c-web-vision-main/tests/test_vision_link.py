"""Phase 4: the backend runs the camera check on validation_requested.
The camera is FAKED here (tests only): it either fails, returns a plain gray frame (no board),
or returns a drawn (SYNTHETIC) board. The decision is vision/puzzle_validator.py (step 6)."""
import json
import time

import numpy as np
import pytest

from backend.app import CameraValidator
from backend.pico_bridge import PicoBridge
from backend.sim_pico import SimPico
from backend.state import MachineStore
from tests.test_bridge import HELLO, REQ4, STATE, FakeTransport, run_bridge
from vision import camera
from vision import card_synth as Y
from vision import puzzle_validator as PV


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
    # Warm-up: the FIRST check in a process loads the vision modules (~0.4 s), longer than the simulator's
    # 15 s timeout at speed 100 (0.15 s); without it the test fails when it runs alone (order-dependent).
    assert v(0)["result"] == "error"
    store = MachineStore("sim")
    b = PicoBridge(store, lambda: SimPico(speed=100, loop=False, seed=13), validator=v)
    v.boot_id_source = lambda: store.boot_id
    run_bridge(b, lambda: store.state is not None and store.state["phase"] in ("CAMERA_ERROR", "WIN"),
               timeout=10)
    assert store.state["phase"] == "CAMERA_ERROR"
    assert store.last_validation["result"] == "error"
    assert list(tmp_path.glob("*_req1.json"))


@pytest.mark.parametrize("name,arr,want", [("correct", Y.CORRECT, "valid"), ("swapped", Y.swap(4, 8), "invalid")])
def test_drawn_picture_through_backend(name, arr, want, tmp_path):
    """SYNTHETIC picture -> the real validator -> the backend's answer + log (real photos: tests/test_real_photos.py)."""
    out = CameraValidator(logs_dir=tmp_path, check=fake_camera(Y.render(Y.World(), arr)))(1)
    assert out["result"] == want, out["reason"]
