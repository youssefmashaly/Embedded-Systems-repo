"""Tests for vision/camera.py with a FAKE camera object (no real camera needed).
These only test the error handling; the real camera is checked by hand with camera_test.py."""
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
