r"""
camera.py - grab ONE fresh frame from the laptop camera.

    from vision.camera import capture_frame, CameraError
    frame = capture_frame(index=0, warmup=30)     # numpy BGR image, or raises CameraError
    frame = capture_frame(0, 30, width=1280, height=720)   # ASK for 1280x720 (the camera may refuse)

Try a resolution by hand (saves vision/camera_<w>x<h>.jpg and prints the size the camera REALLY gave):
    python vision\camera.py --width 1280 --height 720

The camera index and the warm-up (frames thrown away so exposure/focus settle) are configurable.
Any problem (no camera, camera busy, no picture) raises CameraError. The validator turns that
into the result "error". It never turns it into "valid".
"""
import argparse
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))   # so "vision" imports
import vision  # noqa: E402,F401  (sets the OpenCV camera variables: must come before cv2)

import cv2  # noqa: E402

DEFAULT_INDEX = 0
DEFAULT_WARMUP = 30          # what worked on both laptops with camera_test.py


class CameraError(Exception):
    """The camera could not give us a picture."""


def open_camera(index=DEFAULT_INDEX, width=None, height=None):
    """Open camera `index`. Returns a cv2.VideoCapture or raises CameraError.
    width/height: resolution to ASK for (None = camera default, usually 640x480). The camera may give
    another size; the real size is the frame's shape, never assume the asked one."""
    # On Windows, DirectShow is usually the most reliable backend for built-in webcams.
    backends = [cv2.CAP_DSHOW, cv2.CAP_ANY] if sys.platform.startswith("win") else [cv2.CAP_ANY]
    for backend in backends:
        cap = cv2.VideoCapture(index, backend)
        if cap.isOpened():
            if width:
                cap.set(cv2.CAP_PROP_FRAME_WIDTH, int(width))
            if height:
                cap.set(cv2.CAP_PROP_FRAME_HEIGHT, int(height))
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


def capture_frame(index=DEFAULT_INDEX, warmup=DEFAULT_WARMUP, width=None, height=None):
    """Open the camera, take one fresh frame, close the camera. Raises CameraError."""
    cap = open_camera(index, width, height)
    try:
        return read_frame(cap, warmup)
    finally:
        cap.release()


def main(argv=None):
    ap = argparse.ArgumentParser(description="Take one frame at a chosen resolution and report the REAL size.")
    ap.add_argument("--camera", type=int, default=DEFAULT_INDEX)
    ap.add_argument("--warmup", type=int, default=DEFAULT_WARMUP)
    ap.add_argument("--width", type=int, default=None, help="e.g. 1280")
    ap.add_argument("--height", type=int, default=None, help="e.g. 720")
    args = ap.parse_args(argv)
    try:
        frame = capture_frame(args.camera, args.warmup, args.width, args.height)
    except CameraError as e:
        print("ERROR:", e)
        return 2
    h, w = frame.shape[:2]
    asked = "%sx%s" % (args.width or "default", args.height or "default")
    out = Path(__file__).with_name("camera_%dx%d.jpg" % (w, h))
    cv2.imwrite(str(out), frame)
    print("Asked %s, camera gave %dx%d (average brightness %.0f/255). Saved %s" % (asked, w, h, frame.mean(), out))
    if args.width and args.height and (w, h) != (args.width, args.height):
        print("NOTE: the camera does not support %dx%d (or ignored it)." % (args.width, args.height))
    return 0


if __name__ == "__main__":
    sys.exit(main())
