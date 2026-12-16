"""Tests for vision/camera.py with a FAKE camera object (no real camera needed).
These only test the error handling; the real camera is checked by hand with camera_test.py."""
import json
import os
import subprocess
import sys
from pathlib import Path

import numpy as np
import pytest

import vision.camera as camera


class FakeCap:
    def __init__(self, opened=True, frames=()):
        self.opened = opened
        self.frames = list(frames)
        self.released = False

    def isOpened(self):
        return self.opened

    def read(self):
        if self.frames:
            f = self.frames.pop(0)
            return (f is not None), f
        return False, None

    def release(self):
        self.released = True


def test_no_camera_raises_camera_error(monkeypatch):
    monkeypatch.setattr(camera.cv2, "VideoCapture", lambda *a: FakeCap(opened=False))
    with pytest.raises(camera.CameraError):
        camera.capture_frame(index=3, warmup=2)


def test_camera_without_picture_raises_and_is_released(monkeypatch):
    caps = []

    def make(*a):
        caps.append(FakeCap(opened=True, frames=[None, None]))
        return caps[-1]

    monkeypatch.setattr(camera.cv2, "VideoCapture", make)
    with pytest.raises(camera.CameraError):
        camera.capture_frame(warmup=2)
    assert caps[-1].released


def test_returns_the_last_warmup_frame(monkeypatch):
    frames = [np.full((4, 4, 3), v, np.uint8) for v in (10, 20, 30)]
    cap = FakeCap(opened=True, frames=frames)
    monkeypatch.setattr(camera.cv2, "VideoCapture", lambda *a: cap)
    out = camera.capture_frame(warmup=3)
    assert out[0, 0, 0] == 30 and cap.released


# ------------------------------------------------------------------ black-frame fix (OpenCV variables)
# Each entry point runs in a NEW Python process without the two variables. A small hook writes down their values at
# the moment cv2 is FIRST imported: setting them after that can be too late. No camera is opened.
PROJECT = Path(camera.__file__).resolve().parent.parent
HOOK = r"""
import json, os, runpy, sys
NAMES = ("OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS", "OPENCV_VIDEOIO_PRIORITY_MSMF")
seen = []
class Spy:
    def find_spec(self, name, path=None, target=None):
        if name == "cv2" and not seen:
            seen.append([os.environ.get(n) for n in NAMES])
sys.meta_path.insert(0, Spy())
%s
print(json.dumps({"at_cv2_import": seen[0] if seen else None, "after": [os.environ.get(n) for n in NAMES]}))
"""


def run_clean(body, **extra_env):
    env = {k: v for k, v in os.environ.items() if not k.startswith("OPENCV_VIDEOIO_")}
    env.update(extra_env)
    out = subprocess.run([sys.executable, "-c", HOOK % body], cwd=str(PROJECT), env=env, capture_output=True,
                         text=True, timeout=120)
    assert out.returncode == 0, out.stderr
    return json.loads(out.stdout.strip().splitlines()[-1])


def test_camera_module_sets_the_opencv_variables_before_cv2():
    got = run_clean("import vision.camera")
    assert got["at_cv2_import"] == ["0", "0"] and got["after"] == ["0", "0"]


@pytest.mark.parametrize("script", ["camera.py", "camera_test.py", "take_photo.py", "rectify.py", "pick_regions.py",
                                    "puzzle_validator.py"])
def test_camera_scripts_set_the_variables_before_cv2(script):
    # like `python vision\<script>`: the script's own folder is on sys.path, the project folder is not
    body = ("sys.path[0] = r'%s'\nrunpy.run_path(r'%s', run_name='not_main')"
            % (PROJECT / "vision", PROJECT / "vision" / script))
    assert run_clean(body)["at_cv2_import"] == ["0", "0"]


def test_backend_camera_check_sets_the_variables_before_cv2():
    assert run_clean("from backend.app import CameraValidator\nCameraValidator()")["at_cv2_import"] == ["0", "0"]


def test_a_value_set_in_the_terminal_wins():
    got = run_clean("import vision.camera", OPENCV_VIDEOIO_PRIORITY_MSMF="500")
    assert got["at_cv2_import"] == ["0", "500"]
