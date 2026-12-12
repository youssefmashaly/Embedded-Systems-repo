"""Tests on OUR REAL board photos in vision/test_images/ (named as in vision/test_images/README.md), through the
step-6 decision (vision/puzzle_validator.py). They SKIP (never pass by default) until there are at least 5 correct
(valid_*) and 5 wrong (invalid_*) REAL photos: before that the thresholds are NOT VERIFIED on real photos.
synthetic_* pictures are computer-made (vision/make_synthetic.py) and are NEVER counted here."""
import cv2
import pytest

from vision import puzzle_validator as PV
from vision import segmentation as S
from vision.score_test_images import expected_wrong_cells

TEST_DIR = S.VISION_DIR / "test_images"
PHOTOS = sorted(p for p in TEST_DIR.glob("*") if p.suffix.lower() in (".jpg", ".jpeg", ".png")
                and not p.name.lower().startswith("synthetic_"))
N_VALID = sum(p.stem.startswith("valid_") for p in PHOTOS)
N_INVALID = sum(p.stem.startswith("invalid_") for p in PHOTOS)
MIN_EACH = 5


@pytest.mark.parametrize("photo", PHOTOS or [None], ids=[p.stem for p in PHOTOS] or ["no-photos"])
def test_real_photo(photo):
    if photo is None:
        pytest.skip("no real photos yet in vision/test_images/ (see its README.md)")
    if N_VALID < MIN_EACH or N_INVALID < MIN_EACH:
        pytest.skip("only %d correct + %d wrong REAL photos (need %d + %d): thresholds NOT VERIFIED"
                    % (N_VALID, N_INVALID, MIN_EACH, MIN_EACH))
    name = photo.stem
    out = PV.validate_frames([cv2.imread(str(photo))])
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
