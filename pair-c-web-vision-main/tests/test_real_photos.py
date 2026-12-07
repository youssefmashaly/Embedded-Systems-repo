"""Tests on OUR REAL board photos in vision/test_images/ (named as in vision/test_images/README.md).
They SKIP (never pass by default) while the reference picture, the photos or the thresholds are missing."""
from pathlib import Path

import cv2
import pytest

from vision import image_validator as iv
from vision.score_test_images import expected_wrong_cells

TEST_DIR = iv.VISION_DIR / "test_images"
PHOTOS = sorted(p for p in TEST_DIR.glob("*") if p.suffix.lower() in (".jpg", ".jpeg", ".png"))


def _setup():
    cfg = iv.load_config()
    try:
        ref = iv.load_reference(cfg)
    except FileNotFoundError:
        pytest.skip("no reference picture yet: put it in vision/reference/reference.png")
    missing = [k for k in iv.THRESHOLD_KEYS if cfg["thresholds"].get(k) is None]
    if missing:
        pytest.skip("thresholds not chosen yet (run vision/score_test_images.py): %s" % ", ".join(missing))
    return cfg, ref


@pytest.mark.parametrize("photo", PHOTOS or [None], ids=[p.stem for p in PHOTOS] or ["no-photos"])
def test_real_photo(photo):
    if photo is None:
        pytest.skip("no real photos yet in vision/test_images/ (see its README.md)")
    cfg, ref = _setup()
    name = photo.stem
    out = iv.validate_frame(cv2.imread(str(photo)), cfg, ref)
    if name.startswith("valid_"):
        assert out["result"] == "valid", out["reason"]
    elif name.startswith("invalid_"):
        assert out["result"] == "invalid", out["reason"]
        assert out["wrong_cells"] == sorted(expected_wrong_cells(name))
    elif name.startswith("error_"):
        assert out["result"] == "error", out["reason"]
    elif name.startswith(("dim_", "glare_")):
        assert out["result"] in ("error", "valid"), out["reason"]      # never "invalid" for a correct board
    else:
        pytest.skip("name does not follow vision/test_images/README.md: %s" % name)
