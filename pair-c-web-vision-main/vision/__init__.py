"""vision package. This file runs before any vision.* module, so it is the ONE place for settings OpenCV needs
BEFORE `import cv2`.

Windows laptop, 2026-12-16: OpenCV gave all-black camera frames (brightness 0/255) until these two were set.
setdefault: a value you set yourself in the terminal still wins.
Scripts started as `python vision\\x.py` must `import vision` before `import cv2` (tests/test_camera.py checks it).
"""
import os

CAMERA_ENV = {
    "OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS": "0",
    "OPENCV_VIDEOIO_PRIORITY_MSMF": "0",
}
for _name, _value in CAMERA_ENV.items():
    os.environ.setdefault(_name, _value)
