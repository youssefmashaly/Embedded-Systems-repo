"""The live camera (backend/camera_watch.py) with a FAKE camera: no real camera is opened here.
Most tests replace the measuring by a label written into the picture (fast, exact); the last ones use drawn
(SYNTHETIC) pictures and the real measuring. "verified" is set to true only inside these tests."""
import copy
import threading
import time

import numpy as np
import pytest

from backend import camera_watch as W
from backend.app import CameraValidator, create_app
from vision import card_synth as Y
from vision import puzzle_validator as PV
from vision import segmentation as S

CFG = S.load_config()
NAME = CFG["decision"]["thresholds"]
VERIFIED = copy.deepcopy(CFG)
VERIFIED[NAME]["verified"] = True
VERIFIED[NAME]["time_budget_s"] = 3.0
VALID, INVALID, HIDDEN, BLACK = 200, 100, 50, 0


class FakeCam:
    """read() gives the picture chosen with show(); noise=False repeats exactly the same picture (frozen)."""

    def __init__(self, picture=VALID, period=0.01):
        self.picture, self.period, self.noise, self.dead, self.n = picture, period, True, False, 0
        self.released = 0
        self.block = None

    def read(self):
        time.sleep(self.period)
        if self.block is not None:
            self.block.wait(20)
        if self.dead:
            return False, None
        if isinstance(self.picture, np.ndarray):
            f = self.picture.copy()
        else:
            f = np.full((64, 64, 3), self.picture, np.uint8)
        if self.noise and self.picture is not BLACK:
            self.n += 1
            f[0, 0] = (self.n % 250, self.n // 250 % 250, 7)
        return True, f

    def release(self):
        self.released += 1


def fake_analysis(frame, cfg, ref, th, profile=None):
    v = int(frame[32, 32, 0])
    cell = {"own": 0.85, "visible": 1.0, "other": 0.1, "other_tile": 3, "other_turn": 0, "dark": 60.0, "clipped": 0.0, "in_picture": True, "quad_px": []}
    cells = [dict(cell, cell=n) for n in range(1, 10)]
    if v == INVALID:
        cells[1].update(own=0.1, other=0.9, other_tile=5)
        cells[4].update(own=0.1, other=0.9, other_tile=2)
    if v == HIDDEN:
        cells[3].update(own=0.1, visible=0.1)
    return {"ok": True, "problem": None, "views": {"normal": {"fit": 8.0, "cells": cells}, "mirrored": {"fit": 0.3, "cells": None}}}


@pytest.fixture
def fast(monkeypatch):
    monkeypatch.setattr(W, "MAX_FPS", 50.0)
    monkeypatch.setattr(W, "STALE_S", 0.4)
    monkeypatch.setattr(W, "REOPEN_S", 0.05)
    monkeypatch.setattr(W, "REOPEN_AFTER_S", 0.8)
    monkeypatch.setattr(W, "BUFFER_S", 0.03)
    monkeypatch.setattr(PV, "analyse_frame", fake_analysis)


@pytest.fixture
def watch(fast):
    made = []

    def make(cam, cfg=VERIFIED, **k):
        w = W.CameraWatch(warmup=2, open_camera=lambda *a: cam() if callable(cam) else cam, config=lambda: cfg, **k)
        made.append(w)
        w.start()
        return w
    yield make
    for w in made:
        w.stop()


def until(w, state, timeout=4.0, camera=None):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        s = w.snapshot()
        if s["state"] == state and (camera is None or s["camera"] == camera):
            return s
        time.sleep(0.01)
    raise AssertionError("wanted %s %s, last: %s" % (state, camera, w.snapshot()))


# ------------------------------------------------------------------ live state
def test_live_state_follows_the_puzzle(watch):
    cam = FakeCam(VALID)
    w = watch(cam)
    s = until(w, "CORRECT")
    assert s["camera"] == "LIVE" and s["mirrored"] is False and len(s["cells"]) == 9 and s["verified"] is True
    cam.picture = INVALID
    s = until(w, "NOT_CORRECT")
    assert s["wrong_cells"] == [2, 5]
    cam.picture = HIDDEN
    s = until(w, "UNCERTAIN")
    assert s["glare"] is True and s["cells"][3]["status"] == "uncertain"


def test_one_good_picture_is_not_correct_yet(watch):
    w = watch(FakeCam(VALID, period=0.15))
    seen = set()
    end = time.monotonic() + 3
    while time.monotonic() < end and "CORRECT" not in seen:
        with w._cond:
            n, state = len(w._window), w.snapshot()["state"]
        seen.add(state)
        assert state != "CORRECT" or n >= W.AGREE
        time.sleep(0.005)                                      # without a pause this loop blocks the camera threads
    assert "CORRECT" in seen


# ------------------------------------------------------------------ camera problems
def test_black_frozen_and_lost_camera_are_camera_errors(watch):
    cam = FakeCam(VALID)
    w = watch(cam)
    until(w, "CORRECT")
    cam.picture = BLACK
    until(w, "CAMERA_ERROR", camera="BLACK")
    cam.picture = VALID
    until(w, "CORRECT")                                        # back by itself
    cam.noise = False
    until(w, "CAMERA_ERROR")
    cam.noise = True
    until(w, "CORRECT")
    cam.dead = True
    until(w, "CAMERA_ERROR", camera="LOST")
    end = time.monotonic() + 4                                 # LOST is shown a moment before the loop gives up reading
    while cam.released < 1 and time.monotonic() < end:
        time.sleep(0.01)
    assert cam.released >= 1                                   # really closed ...
    cam.dead = False
    until(w, "CORRECT")                                        # ... and opened again


def test_camera_that_cannot_be_opened_is_retried(watch):
    tries = []

    def opener():
        tries.append(1)
        if len(tries) < 4:
            raise RuntimeError("could not open camera 0")
        return FakeCam(VALID)
    w = watch(opener)
    until(w, "CORRECT")
    assert len(tries) == 4


def test_hanging_camera_is_noticed(watch):
    cam = FakeCam(VALID)
    w = watch(cam)
    until(w, "CORRECT")
    cam.block = threading.Event()
    until(w, "CAMERA_ERROR", camera="LOST")
    assert w.check()[0]["result"] == "error"
    cam.block.set()


# ------------------------------------------------------------------ the answer for the Pico
def test_answer_uses_only_pictures_taken_after_the_request(watch):
    """Stale-frame test: the live state says CORRECT, then the puzzle changes just before the request."""
    cam = FakeCam(VALID)
    w = watch(cam)
    until(w, "CORRECT")
    cam.picture = INVALID
    out, frame = w.check()                                     # window still full of CORRECT pictures
    assert out["result"] == "invalid" and out["wrong_cells"] == [2, 5] and int(frame[32, 32, 0]) == INVALID
    cam.picture = VALID
    assert w.check()[0]["result"] == "valid"


@pytest.mark.parametrize("break_it", ["frozen", "black", "dead"])
def test_frozen_black_or_dead_camera_never_answers_from_old_pictures(watch, break_it):
    cam = FakeCam(VALID)
    w = watch(cam)
    until(w, "CORRECT")
    if break_it == "frozen":
        cam.noise = False
    elif break_it == "black":
        cam.picture = BLACK
    else:
        cam.dead = True
    time.sleep(0.05)
    begin = time.monotonic()
    out, _ = w.check()
    assert out["result"] == "error" and out["reason"].startswith("camera"), out
    assert time.monotonic() - begin < VERIFIED[NAME]["time_budget_s"] + 1.0


def test_hidden_card_retries_then_error(watch):
    w = watch(FakeCam(HIDDEN))
    out, _ = w.check()
    assert out["result"] == "error" and out["attempts"] == 4 and "4 (only 10% visible" in out["reason"]


def test_guard_stays_while_not_verified(watch):
    """Ahmed's guard: verified=false -> the Pico gets error, whatever the live state shows."""
    w = watch(FakeCam(VALID), cfg=CFG)
    s = until(w, "CORRECT")
    assert s["verified"] is False
    out, frame = w.check()
    assert out["result"] == "error" and "real-photo validation" in out["reason"] and frame is None


# ------------------------------------------------------------------ server
def test_dashboard_gets_the_live_state_and_the_camera_is_closed_at_the_end(fast):
    from fastapi.testclient import TestClient
    from backend.sim_pico import SimPico
    cam = FakeCam(INVALID)
    w = W.CameraWatch(warmup=1, open_camera=lambda *a: cam, config=lambda: CFG)
    app = create_app(lambda: SimPico(speed=50), source="sim", access_code="x", camera_watch=w,
                     validator=CameraValidator(check=w.check))
    with TestClient(app) as c:
        assert c.get("/api/state").status_code == 401          # the live state needs the login too
        c.post("/api/login", json={"code": "x"})
        until(w, "NOT_CORRECT")
        v = c.get("/api/state").json()["vision"]
        assert v["state"] == "NOT_CORRECT" and v["wrong_cells"] == [2, 5] and v["verified"] is False
    assert cam.released == 1 and not w._threads


def test_without_live_camera_the_snapshot_says_none():
    from backend.state import MachineStore
    assert MachineStore("sim").snapshot(0)["vision"] is None


# ------------------------------------------------------------------ real measuring on drawn pictures
def test_drawn_pictures_through_the_live_loop():
    """SYNTHETIC pictures, real measuring, both orientations, one after the other from one running camera."""
    world = Y.World()
    cam = FakeCam(Y.render(world, Y.CORRECT, {"haze": 0.4}, 1), period=0.03)
    cfg = copy.deepcopy(VERIFIED)
    cfg[NAME]["time_budget_s"] = 8.0
    w = W.CameraWatch(warmup=0, open_camera=lambda *a: cam, config=lambda: cfg)
    w.start()
    try:
        s = until(w, "CORRECT", 30)
        assert s["mirrored"] is False
        cam.picture = Y.render(world, Y.swap(2, 5), {"haze": 0.4}, 2, mirror=True)
        out, _ = w.check()
        assert out["result"] == "invalid" and out["wrong_cells"] == [2, 5] and out["mirrored"] is True
        s = until(w, "NOT_CORRECT", 30)
        assert s["mirrored"] is True and s["fps"] > 0
    finally:
        w.stop()


def test_asyncio_deadline_is_longer_than_the_camera_budget():
    from backend.pico_bridge import VALIDATION_DEADLINE_S
    assert PV.thresholds(CFG)[0]["time_budget_s"] < VALIDATION_DEADLINE_S


def test_game_check_reports_unverified_but_the_pico_answer_keeps_the_guard(watch):
    """Team 71 PLAY page: the end-of-round check says verified=false instead of refusing; check() is unchanged."""
    w = watch(FakeCam(VALID), cfg=CFG)
    until(w, "CORRECT")
    out, frame = w.game_check()
    assert out["result"] == "valid" and out["verified"] is False and frame is not None
    assert w.check()[0]["result"] == "error"                       # the Pico still gets the guard
    jpg = w.latest_jpeg()
    assert jpg is not None and jpg[:2] == b"\xff\xd8"              # a JPEG for the laptop view


def test_game_check_wrong_puzzle_and_dead_camera(watch):
    cam = FakeCam(INVALID)
    w = watch(cam, cfg=CFG)
    until(w, "NOT_CORRECT")
    out, _ = w.game_check()
    assert out["result"] == "invalid" and out["wrong_cells"] == [2, 5]
    cam.dead = True
    time.sleep(0.05)
    out, _ = w.game_check()
    assert out["result"] == "error" and w.latest_jpeg() is None
