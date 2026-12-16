"""Tests on OUR REAL board photos in vision/test_images/ (names: vision/test_images/README.md), as taken AND flipped
left-right, through the decision (vision/puzzle_validator.py). One photo = one frame, no retries.

  correct_* / valid_*    the correct puzzle: never `invalid`. `valid` is expected, except names with "extreme" (camera
                         far outside the allowed place): there `error` is fine too
  wrong_* / invalid_*    a wrong puzzle: never `valid` (the worst failure). wrong_..._swap_A_B: exactly cells A and B
  error_*                must answer `error`
The photos are not in the repository when people are visible in them: then these tests skip. Passing them does not set
"verified": that stays a decision of the team. synthetic_* pictures are never counted here."""
import re

import cv2
import pytest

from vision import puzzle_validator as PV
from vision import segmentation as S

TEST_DIR = S.VISION_DIR / "test_images"
PHOTOS = sorted(p for p in TEST_DIR.glob("*") if p.suffix.lower() in (".jpg", ".jpeg", ".png")
                and not p.name.lower().startswith("synthetic_"))


@pytest.mark.parametrize("flip", [False, True], ids=["as-taken", "flipped"])
@pytest.mark.parametrize("photo", PHOTOS or [None], ids=[p.stem for p in PHOTOS] or ["no-photos"])
def test_real_photo(photo, flip):
    if photo is None:
        pytest.skip("no real photos in vision/test_images/ (see its README.md)")
    name = photo.stem.lower()
    img = cv2.imread(str(photo))
    out = PV.validate_frames([cv2.flip(img, 1) if flip else img],
                             profile="camera_laptop_old" if "old_background" in name else None)
    if name.startswith(("correct_", "valid_")):
        assert out["result"] in (("valid", "error") if "extreme" in name else ("valid",)), out["reason"]
        assert out["result"] == "error" or out["mirrored"] is flip
    elif name.startswith(("wrong_", "invalid_")):
        assert out["result"] != "valid", out["reason"]
        swap = re.search(r"swap_(\d)_(\d)", name)
        if swap:
            assert out["result"] == "invalid" and out["wrong_cells"] == sorted(int(c) for c in swap.groups()), out["reason"]
    elif name.startswith("error_"):
        assert out["result"] == "error", out["reason"]
    else:
        pytest.skip("name does not follow vision/test_images/README.md: %s" % name)
