"""The printable marker sheet must contain the 4 corner markers, findable by OpenCV."""
import cv2

from vision.make_markers import ARUCO_DICT, CORNER_IDS, make_sheet, png_with_dpi


def test_sheet_has_the_four_corner_markers():
    sheet = make_sheet(30)
    small = cv2.resize(sheet, None, fx=0.4, fy=0.4)          # roughly what a camera would see
    detector = cv2.aruco.ArucoDetector(cv2.aruco.getPredefinedDictionary(ARUCO_DICT))
    corners, ids, _ = detector.detectMarkers(small)
    assert ids is not None
    assert sorted(ids.flatten().tolist()) == sorted(CORNER_IDS.values())


def test_png_is_valid_and_keeps_pixels():
    sheet = make_sheet(25)
    data = png_with_dpi(sheet, 300)
    assert b"pHYs" in data[:100]
    import numpy as np
    back = cv2.imdecode(np.frombuffer(data, np.uint8), cv2.IMREAD_GRAYSCALE)
    assert back.shape == sheet.shape and (back == sheet).all()
