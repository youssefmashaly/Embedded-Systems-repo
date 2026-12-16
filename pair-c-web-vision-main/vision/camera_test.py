r"""
camera_test.py - Pair C, milestone C2, step 1: can we open the laptop camera and grab a picture?

Run (Windows, from the project folder, venv active):
    python vision\camera_test.py              # camera 0, saves a JPG next to this file
    python vision\camera_test.py --index 1    # try the next camera
    python vision\camera_test.py --show       # also open a live preview window (press q to quit)

It only captures and saves a frame. It does NOT validate any puzzle.
"""
import argparse
import sys
import time
from datetime import datetime
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))   # so "vision" imports
import vision  # noqa: E402,F401  (sets the OpenCV camera variables: must come before cv2)

try:
    import cv2
except ImportError:
    sys.exit("OpenCV is not installed. Run:  pip install opencv-python numpy")


def open_camera(index: int):
    # On Windows the DirectShow backend is usually the most reliable for built-in webcams.
    backends = [cv2.CAP_DSHOW, cv2.CAP_ANY] if sys.platform.startswith("win") else [cv2.CAP_ANY]
    for backend in backends:
        cap = cv2.VideoCapture(index, backend)
        if cap.isOpened():
            return cap
        cap.release()
    return None


def main() -> int:
    ap = argparse.ArgumentParser(description="Open the camera and save one frame.")
    ap.add_argument("--index", type=int, default=0, help="camera number (default 0)")
    ap.add_argument("--show", action="store_true", help="show a live preview window")
    ap.add_argument("--warmup", type=int, default=15, help="frames to discard so exposure settles")
    args = ap.parse_args()

    cap = open_camera(args.index)
    if cap is None:
        print(f"ERROR: could not open camera {args.index}.")
        print("Check: another app (Teams, Zoom, browser) is not using it; Windows Settings > Privacy > Camera "
              "allows desktop apps; try --index 1.")
        return 1

    frame = None
    for _ in range(max(args.warmup, 1)):
        ok, frame = cap.read()
        if not ok:
            frame = None
            time.sleep(0.05)

    if frame is None:
        cap.release()
        print("ERROR: the camera opened but returned no picture.")
        return 2

    h, w = frame.shape[:2]
    brightness = float(frame.mean())
    out = Path(__file__).with_name(f"camera_test_{datetime.now():%Y%m%d_%H%M%S}.jpg")
    cv2.imwrite(str(out), frame)
    print(f"OK: {w}x{h} pixels, average brightness {brightness:.0f}/255")
    print(f"Saved: {out}")
    print("Now OPEN the picture and check: can you see the whole 3x3 board, all rows and columns, sharp and not glary?")

    if args.show:
        print("Preview: press q in the window to quit.")
        while True:
            ok, live = cap.read()
            if not ok:
                break
            cv2.imshow("camera_test (q to quit)", live)
            if cv2.waitKey(1) & 0xFF == ord("q"):
                break
        cv2.destroyAllWindows()

    cap.release()
    return 0


if __name__ == "__main__":
    sys.exit(main())
