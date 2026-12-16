r"""
take_photo.py - helper to take the Phase 3 test photos with the SAME camera position every time.

Run (from the project folder, venv active):
    python vision\take_photo.py valid_01
    python vision\take_photo.py invalid_cells-5_wrongpiece_01
    python vision\take_photo.py reference_board --folder reference

A live preview opens with a thin 3x3 guide grid (the grid is NOT saved in the photo).
  SPACE = save the photo and quit      q / Esc = quit without saving
Photos go to vision\test_images\<name>.jpg (or vision\reference\ with --folder reference).
The name list is in vision\test_images\README.md.
"""
import argparse
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))   # so "vision" imports
import vision  # noqa: E402,F401  (sets the OpenCV camera variables: must come before cv2)

import cv2  # noqa: E402

from vision.camera import CameraError, DEFAULT_WARMUP, open_camera, read_frame  # noqa: E402

VISION_DIR = Path(__file__).resolve().parent
FOLDERS = {"test_images": VISION_DIR / "test_images", "reference": VISION_DIR / "reference"}


def draw_guide(img):
    """Return a COPY of img with a 3x3 guide grid and help text (for the preview only)."""
    out = img.copy()
    h, w = out.shape[:2]
    for i in (1, 2):
        cv2.line(out, (w * i // 3, 0), (w * i // 3, h), (0, 255, 255), 1)
        cv2.line(out, (0, h * i // 3), (w, h * i // 3), (0, 255, 255), 1)
    cv2.putText(out, "SPACE = save   q = quit", (10, 25), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 255), 2)
    return out


def main():
    ap = argparse.ArgumentParser(description="Take one test photo with a live preview.")
    ap.add_argument("name", help="file name without .jpg, e.g. valid_01 (see vision/test_images/README.md)")
    ap.add_argument("--folder", choices=sorted(FOLDERS), default="test_images")
    ap.add_argument("--camera", type=int, default=0, help="camera index (default 0)")
    ap.add_argument("--warmup", type=int, default=DEFAULT_WARMUP)
    ap.add_argument("--width", type=int, default=None, help="camera width to ask for, e.g. 1280 (default: camera default)")
    ap.add_argument("--height", type=int, default=None, help="camera height to ask for, e.g. 720")
    ap.add_argument("--overwrite", action="store_true", help="replace a photo with the same name")
    args = ap.parse_args()

    if not re.fullmatch(r"[A-Za-z0-9_\-]+", args.name):
        print("ERROR: use only letters, digits, _ and - in the name (no spaces, no .jpg).")
        return 1
    out = FOLDERS[args.folder] / (args.name + ".jpg")
    if out.exists() and not args.overwrite:
        print("ERROR: %s already exists. Pick another name or add --overwrite." % out)
        return 1

    try:
        cap = open_camera(args.camera, args.width, args.height)
        read_frame(cap, args.warmup)                   # let exposure settle before the preview
    except CameraError as e:
        print("ERROR:", e)
        return 2

    saved = False
    try:
        while True:
            ok, frame = cap.read()
            if not ok:
                print("ERROR: the camera stopped giving pictures.")
                return 2
            cv2.imshow("take_photo - SPACE save, q quit", draw_guide(frame))
            key = cv2.waitKey(1) & 0xFF
            if key == ord(" "):
                out.parent.mkdir(parents=True, exist_ok=True)
                cv2.imwrite(str(out), frame)           # the clean frame, without the guide grid
                h, w = frame.shape[:2]
                print("Saved %s  (%dx%d, average brightness %.0f/255)" % (out, w, h, frame.mean()))
                saved = True
                break
            if key in (ord("q"), 27):
                break
    finally:
        cap.release()
        cv2.destroyAllWindows()
    if not saved:
        print("Nothing saved.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
