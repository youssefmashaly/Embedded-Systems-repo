r"""
make_markers.py - make the printable sheet with the 4 ArUco corner markers (board detection, option A).

Run (from the project folder, venv active):
    python vision\make_markers.py                 # 30 mm markers (default)
    python vision\make_markers.py --size-mm 25    # smaller, if the board corners have less space

Output: vision\markers\aruco_markers_A4.png  (A4 page at 300 dpi)
Print it at 100% / "Actual size" (NOT "Fit to page"), then measure the 10 cm line on the paper.

Each marker goes diagonally OUTSIDE a picture corner, its INNER corner touching the picture corner.
Which marker goes where (as the CAMERA sees the board, "top" = the row with cells 1 2 3):
    ID 0 = top-left     ID 1 = top-right
    ID 3 = bottom-left  ID 2 = bottom-right
"""
import argparse
import struct
import sys
import zlib
from pathlib import Path

import cv2
import numpy as np

ARUCO_DICT = cv2.aruco.DICT_4X4_50          # small 4x4 markers: big black cells, easy to see
CORNER_IDS = {"top-left": 0, "top-right": 1, "bottom-right": 2, "bottom-left": 3}
DPI = 300
A4_MM = (210, 297)
OUT_DIR = Path(__file__).resolve().parent / "markers"


def mm(v):
    """Millimetres -> pixels at DPI."""
    return int(round(v * DPI / 25.4))


def marker_image(marker_id, side_px):
    d = cv2.aruco.getPredefinedDictionary(ARUCO_DICT)
    return cv2.aruco.generateImageMarker(d, marker_id, side_px)


def make_sheet(size_mm=30.0):
    """Return the A4 sheet as a grayscale numpy image."""
    W, H = mm(A4_MM[0]), mm(A4_MM[1])
    page = np.full((H, W), 255, np.uint8)
    side = mm(size_mm)
    font = cv2.FONT_HERSHEY_SIMPLEX

    cv2.putText(page, "Pair C - ArUco corner markers (DICT_4X4_50), %g mm" % size_mm,
                (mm(15), mm(18)), font, 1.4, 0, 3)
    cv2.putText(page, "Print at 100% / Actual size. Cut along the dashed lines (keep the white border).",
                (mm(15), mm(27)), font, 0.9, 0, 2)

    # 2 x 2 layout, same arrangement as on the board
    order = [("top-left", 0, 0), ("top-right", 1, 0), ("bottom-left", 0, 1), ("bottom-right", 1, 1)]
    cell_w, cell_h = mm(90), mm(95)
    for name, cx, cy in order:
        mid = CORNER_IDS[name]
        x0 = mm(15) + cx * cell_w + (cell_w - side) // 2
        y0 = mm(45) + cy * cell_h
        page[y0:y0 + side, x0:x0 + side] = marker_image(mid, side)
        # dashed cut line 5 mm outside the marker: the white border must stay on the marker
        pad = mm(5)
        draw_dashed_rect(page, x0 - pad, y0 - pad, x0 + side + pad, y0 + side + pad)
        cv2.putText(page, "ID %d = %s corner" % (mid, name.upper()),
                    (x0 - pad, y0 + side + pad + mm(8)), font, 1.0, 0, 2)

    # 10 cm scale line to check the print size
    y = mm(250)
    x1, x2 = mm(15), mm(15) + mm(100)
    cv2.line(page, (x1, y), (x2, y), 0, 4)
    for x in (x1, x2):
        cv2.line(page, (x, y - mm(3)), (x, y + mm(3)), 0, 4)
    cv2.putText(page, "This line must measure exactly 10.0 cm on paper.", (x1, y + mm(10)), font, 1.0, 0, 2)
    cv2.putText(page, "If not, print again at 100% (Actual size), not 'Fit to page'.", (x1, y + mm(17)), font, 1.0, 0, 2)
    return page


def draw_dashed_rect(img, x1, y1, x2, y2, dash=25, gray=150):
    for x in range(x1, x2, dash * 2):
        cv2.line(img, (x, y1), (min(x + dash, x2), y1), gray, 2)
        cv2.line(img, (x, y2), (min(x + dash, x2), y2), gray, 2)
    for y in range(y1, y2, dash * 2):
        cv2.line(img, (x1, y), (x1, min(y + dash, y2)), gray, 2)
        cv2.line(img, (x2, y), (x2, min(y + dash, y2)), gray, 2)


def png_with_dpi(img, dpi):
    """Encode as PNG and add a pHYs chunk so printers know the real size (OpenCV does not write it)."""
    ok, buf = cv2.imencode(".png", img)
    assert ok
    data = buf.tobytes()
    ppm = int(round(dpi / 0.0254))                               # pixels per metre
    body = b"pHYs" + struct.pack(">IIB", ppm, ppm, 1)
    chunk = struct.pack(">I", 9) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)
    end_ihdr = 8 + 25                                             # signature + IHDR chunk
    return data[:end_ihdr] + chunk + data[end_ihdr:]


def main():
    ap = argparse.ArgumentParser(description="Make the printable ArUco marker sheet.")
    ap.add_argument("--size-mm", type=float, default=30.0, help="black square size in mm (default 30)")
    args = ap.parse_args()
    if not 10 <= args.size_mm <= 60:
        print("ERROR: choose a size between 10 and 60 mm.")
        return 1
    OUT_DIR.mkdir(exist_ok=True)
    out = OUT_DIR / "aruco_markers_A4.png"
    out.write_bytes(png_with_dpi(make_sheet(args.size_mm), DPI))
    print("Saved %s" % out)
    print("Print at 100% / Actual size, check the 10 cm line, cut, and glue: ID 0 top-left, "
          "ID 1 top-right, ID 2 bottom-right, ID 3 bottom-left (as the camera sees the board).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
