"""
camera.py - grab ONE fresh frame from the laptop camera.

    from vision.camera import capture_frame, CameraError
    frame = capture_frame(index=0, warmup=30)     # numpy BGR image, or raises CameraError

The camera index and the warm-up (frames thrown away so exposure/focus settle) are configurable.
Any problem (no camera, camera busy, no picture) raises CameraError. The validator turns that
into the result "error". It never turns it into "valid".
"""
import sys
import time

import cv2

DEFAULT_INDEX = 0
DEFAULT_WARMUP = 30          # what worked on both laptops with camera_test.py


class CameraError(Exception):
    """The camera could not give us a picture."""


def open_camera(index=DEFAULT_INDEX):
    """Open camera `index`. Returns a cv2.VideoCapture or raises CameraError."""
    # On Windows, DirectShow is usually the most reliable backend for built-in webcams.
    backends = [cv2.CAP_DSHOW, cv2.CAP_ANY] if sys.platform.startswith("win") else [cv2.CAP_ANY]
    for backend in backends:
        cap = cv2.VideoCapture(index, backend)
        if cap.isOpened():
            return cap
        cap.release()
    raise CameraError("could not open camera %d (in use by another app? wrong --camera index?)" % index)


def read_frame(cap, warmup=DEFAULT_WARMUP):
    """Read `warmup` frames from an open camera and return the LAST one (the freshest)."""
    frame = None
    for _ in range(max(int(warmup), 1)):
        ok, img = cap.read()
        if ok and img is not None:
            frame = img
        else:
            time.sleep(0.03)
    if frame is None:
        raise CameraError("the camera opened but returned no picture")
    return frame


def capture_frame(index=DEFAULT_INDEX, warmup=DEFAULT_WARMUP):
    """Open the camera, take one fresh frame, close the camera. Raises CameraError."""
    cap = open_camera(index)
    try:
        return read_frame(cap, warmup)
    finally:
        cap.release()
