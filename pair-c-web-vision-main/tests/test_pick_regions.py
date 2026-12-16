"""Tests for vision/pick_regions.py geometry + config writing, and camera width/height (no GUI, no camera)."""
import json

import numpy as np
import pytest

import vision.camera as camera
import vision.pick_regions as pr

SIZE = (1000, 800)
CORNERS = [(100, 100), (900, 100), (900, 700), (100, 700)]
DIVIDERS = [(366, 400), (633, 300)]


def test_dividers_become_panel_fractions():
    r = pr.build_region(CORNERS, DIVIDERS, SIZE)
    assert r["divider_u"] == pytest.approx([0.3325, 0.66625], abs=1e-3)
    assert r["column_u"][0][0] == 0.0 and r["column_u"][2][1] == 1.0
    assert r["image_size"] == [1000, 800]


def test_roi_extends_below_the_panel():
    r = pr.build_region(CORNERS, DIVIDERS, SIZE, extend_below=0.06)
    roi = pr.roi_polygon(r)
    assert roi[2][1] == pytest.approx(700 + 0.06 * 600, abs=0.5)      # bottom edge 6% of panel height lower
    assert roi[0][1] == pytest.approx(100, abs=0.5)                   # top edge unchanged


def test_perspective_panel_divider_u():
    corners = [(120, 90), (880, 110), (860, 690), (140, 710)]         # tilted / perspective
    H = pr.panel_homography(corners)
    mid = pr.from_panel_uv(corners, 0.4, 0.5)
    assert pr.to_panel_uv(H, mid) == pytest.approx((0.4, 0.5), abs=1e-4)


@pytest.mark.parametrize("corners, msg", [
    ([(900, 100), (100, 100), (100, 700), (900, 700)], "order"),        # left/right swapped
    ([(100, 100), (900, 100), (100, 700), (900, 700)], "order"),        # BR/BL swapped
    ([(100, 100), (900, 100), (900, 700), (100, 1700)], "outside"),
    ([(100, 100), (130, 100), (130, 130), (100, 130)], "tiny"),
])
def test_bad_corner_clicks_are_rejected(corners, msg):
    with pytest.raises(pr.RegionError, match=msg):
        pr.build_region(corners, DIVIDERS, SIZE)


def test_dividers_must_be_left_then_right_and_inside():
    with pytest.raises(pr.RegionError):
        pr.build_region(CORNERS, list(reversed(DIVIDERS)), SIZE)
    with pytest.raises(pr.RegionError):
        pr.build_region(CORNERS, [(50, 400), (633, 300)], SIZE)


def test_save_keeps_every_other_config_key(tmp_path):
    path = tmp_path / "cfg.json"
    original = {"reference_image": "x.png", "thresholds": {"match_threshold": None}}
    path.write_text(json.dumps(original), encoding="utf-8")
    pr.save_region(pr.build_region(CORNERS, DIVIDERS, SIZE), "camera", path)
    cfg = json.loads(path.read_text(encoding="utf-8"))
    assert cfg["reference_image"] == "x.png" and cfg["thresholds"] == {"match_threshold": None}
    assert cfg["regions"]["camera"]["divider_u"][0] == pytest.approx(0.3325, abs=1e-3)


def test_points_mode_dry_run_writes_nothing(tmp_path, monkeypatch):
    import cv2
    img_path = tmp_path / "board.png"
    cv2.imwrite(str(img_path), np.full((800, 1000, 3), 128, np.uint8))
    cfg_path = tmp_path / "cfg.json"
    cfg_path.write_text("{}", encoding="utf-8")
    monkeypatch.setattr(pr, "DEBUG_DIR", tmp_path / "debug")
    pts = ",".join("%d,%d" % p for p in CORNERS + DIVIDERS)
    assert pr.main(["--image", str(img_path), "--points", pts, "--dry-run", "--config", str(cfg_path)]) == 0
    assert json.loads(cfg_path.read_text(encoding="utf-8")) == {}
    assert (tmp_path / "debug" / "regions_camera.png").exists()          # default profile = camera (new photo)
    assert pr.main(["--image", str(img_path), "--points", pts, "--config", str(cfg_path)]) == 0
    assert "camera" in json.loads(cfg_path.read_text(encoding="utf-8"))["regions"]


def test_camera_width_height_are_requested(monkeypatch):
    class Cap:
        def __init__(self):
            self.props = {}

        def isOpened(self):
            return True

        def set(self, k, v):
            self.props[k] = v

        def read(self):
            return True, np.zeros((720, 1280, 3), np.uint8)

        def release(self):
            pass

    cap = Cap()
    monkeypatch.setattr(camera.cv2, "VideoCapture", lambda *a: cap)
    frame = camera.capture_frame(warmup=1, width=1280, height=720)
    assert cap.props == {camera.cv2.CAP_PROP_FRAME_WIDTH: 1280, camera.cv2.CAP_PROP_FRAME_HEIGHT: 720}
    assert frame.shape[:2] == (720, 1280)


def test_archive_keeps_the_old_region_outside_regions(tmp_path):
    path = tmp_path / "cfg.json"
    path.write_text(json.dumps({"regions": {"camera": {"image_size": [1920, 1080], "source": "old"}}}), encoding="utf-8")
    new = pr.build_region(CORNERS, DIVIDERS, SIZE)
    pr.save_region(new, "camera", path, archive_as="camera_laptop_old")
    cfg = json.loads(path.read_text(encoding="utf-8"))
    assert cfg["archived_regions"]["camera_laptop_old"]["source"] == "old"
    assert "camera_laptop_old" not in cfg["regions"]              # the live camera must see ONE profile of its size
    with pytest.raises(pr.RegionError):                           # never overwrite an archive
        pr.save_region(new, "camera", path, archive_as="camera_laptop_old")
