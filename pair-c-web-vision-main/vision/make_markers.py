r"""
make_markers.py - the printable A4 sheets with the 4 ArUco markers for the moving camera (vision/rectify.py).

Run (from pair-c-web-vision-main, venv active):
    python vision\make_markers.py                 # BOTH sheets: 30 mm and 40 mm markers
    python vision\make_markers.py --size-mm 40    # only one size

Output: vision\markers\aruco_markers_30mm_A4.png and aruco_markers_40mm_A4.png (A4 at 300 dpi).
Print at 100% / "Actual size" (NOT "Fit to page"), then measure the 10 cm line on the paper.
Choose the size on the machine: the marker + its white border must fit on the front of the outer channel.

Where the markers go (as the CAMERA sees the machine; matte paper, flat, same plane as the cards):
    left outer channel:  TL = ID 0 (high)   BL = ID 3 (low)
    right outer channel: TR = ID 1 (high)   BR = ID 2 (low)
Cut along the dashed line: the white border (one marker cell wide) MUST stay on the marker.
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
SHORT = {"top-left": "TL", "top-right": "TR", "bottom-right": "BR", "bottom-left": "BL"}
WHERE = {"top-left": "left channel, high", "top-right": "right channel, high",
         "bottom-right": "right channel, low", "bottom-left": "left channel, low"}
SIZES_MM = (30, 40)
DPI = 300
A4_MM = (210, 297)
OUT_DIR = Path(__file__).resolve().parent / "markers"


def mm(v):
    """Millimetres -> pixels at DPI."""
    return int(round(v * DPI / 25.4))


def marker_image(marker_id, side_px):
    d = cv2.aruco.getPredefinedDictionary(ARUCO_DICT)
    return cv2.aruco.generateImageMarker(d, marker_id, side_px)


def sheet_path(size_mm):
    return OUT_DIR / ("aruco_markers_%dmm_A4.png" % round(size_mm))


def make_sheet(size_mm=40.0):
    """Return the A4 sheet as a grayscale numpy image: 4 markers (2 x 2, as on the machine), big labels."""
    W, H = mm(A4_MM[0]), mm(A4_MM[1])
    page = np.full((H, W), 255, np.uint8)
    side = mm(size_mm)
    pad = max(mm(4), side // 6)                 # white border = one marker cell (6 cells across with the border)
    font = cv2.FONT_HERSHEY_SIMPLEX

    cv2.putText(page, "Pair C - ArUco markers for the moving camera (DICT_4X4_50), %g mm" % size_mm,
                (mm(12), mm(14)), font, 1.25, 0, 3)
    cv2.putText(page, "Print at 100% / Actual size. Cut on the dashed line: keep the white border.",
                (mm(12), mm(22)), font, 0.9, 0, 2)
    cv2.putText(page, "Glue flat, same plane as the cards, on the FRONT of the two outer channels.",
                (mm(12), mm(29)), font, 0.9, 0, 2)

    order = [("top-left", 0, 0), ("top-right", 1, 0), ("bottom-left", 0, 1), ("bottom-right", 1, 1)]
    cell_w, cell_h = mm(93), mm(100)
    for name, cx, cy in order:
        mid = CORNER_IDS[name]
        x0 = mm(12) + cx * cell_w + (cell_w - side) // 2
        y0 = mm(42) + cy * cell_h
        page[y0:y0 + side, x0:x0 + side] = marker_image(mid, side)
        draw_dashed_rect(page, x0 - pad, y0 - pad, x0 + side + pad, y0 + side + pad)
        # big label under the cut line, e.g. "TL  ID 0"
        ty = y0 + side + pad + mm(15)
        cv2.putText(page, SHORT[name], (x0 - pad, ty), font, 4.0, 0, 10)
        cv2.putText(page, "ID %d" % mid, (x0 - pad + mm(30), ty), font, 2.0, 0, 5)
        cv2.putText(page, WHERE[name], (x0 - pad, ty + mm(8)), font, 1.0, 0, 2)

    # 10 cm scale line to check the print size
    y = mm(262)
    x1, x2 = mm(12), mm(12) + mm(100)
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


def write_sheet(size_mm):
    OUT_DIR.mkdir(exist_ok=True)
    out = sheet_path(size_mm)
    out.write_bytes(png_with_dpi(make_sheet(size_mm), DPI))
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description="Make the printable ArUco marker sheets (30 mm and 40 mm).")
    ap.add_argument("--size-mm", type=float, default=None, help="only this size (10-45 mm); default: 30 and 40")
    args = ap.parse_args(argv)
    sizes = SIZES_MM if args.size_mm is None else (args.size_mm,)
    for s in sizes:
        if not 10 <= s <= 45:
            print("ERROR: choose a size between 10 and 45 mm.")
            return 1
    for s in sizes:
        print("Saved %s" % write_sheet(s))
    print("Print at 100% / Actual size, check the 10 cm line, cut on the dashed line (keep the white border).")
    print("Left outer channel: TL (ID 0) high, BL (ID 3) low. Right outer channel: TR (ID 1) high, BR (ID 2) low.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
