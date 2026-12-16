"""Tests for vision/make_tiles.py (step 3) on a computer-drawn board (no real photo needed)."""
import json

import cv2
import numpy as np
import pytest

from vision import make_tiles as mt
from vision import segmentation as S
from tests.test_segmentation import board, cfg


def test_tiles_sheet_and_json_are_written(tmp_path):
    src = tmp_path / "board.png"
    cv2.imwrite(str(src), board())
    written, info = mt.make_tiles(src, "test", tmp_path / "tiles", cfg=cfg())
    for n in range(1, 10):
        t = cv2.imread(str(tmp_path / "tiles" / ("tile_%d.png" % n)))
        assert t is not None and t.shape[0] > t.shape[1]                 # portrait slices
    assert (tmp_path / "tiles" / "contact_sheet.png").exists()
    meta = json.loads((tmp_path / "tiles" / "tiles.json").read_text(encoding="utf-8"))
    assert [t["cell"] for t in meta["tiles"]] == list(range(1, 10)) and meta["profile"] == "test"


def test_existing_tiles_need_overwrite(tmp_path):
    src = tmp_path / "board.png"
    cv2.imwrite(str(src), board())
    mt.make_tiles(src, "test", tmp_path / "tiles", cfg=cfg())
    with pytest.raises(FileExistsError):
        mt.make_tiles(src, "test", tmp_path / "tiles", cfg=cfg())
    mt.make_tiles(src, "test", tmp_path / "tiles", overwrite=True, cfg=cfg())


def test_missing_piece_writes_no_tiles(tmp_path):
    src = tmp_path / "board.png"
    cv2.imwrite(str(src), board(missing={(1, 0)}))
    with pytest.raises(S.SegmentationError):
        mt.make_tiles(src, "test", tmp_path / "tiles", cfg=cfg())
    assert not (tmp_path / "tiles").exists() or not list((tmp_path / "tiles").glob("tile_*.png"))


# ------------------------------------------------------------------ --cards: tiles from the clean card photos
def _tile(n):
    return cv2.imread(str(mt.TILES_DIR / ("tile_%d.png" % n)))


def test_card_tile_takes_no_pixels_from_the_photo():
    photo = _tile(3)
    photo[90:140, 40:90] = 255                                    # a white reflection in the photo
    tile, info = mt.tile_from_card(3, photo)
    assert tile.shape == photo.shape and info["ransac_inliers"] >= mt.MIN_INLIERS
    assert (tile[90:140, 40:90].min(axis=2) > 245).mean() < 0.05


@pytest.mark.parametrize("change", ["other card", "upside down", "mirrored"])
def test_card_that_does_not_fit_the_photo_is_refused(change):
    photo = {"other card": _tile(2), "upside down": cv2.rotate(_tile(3), cv2.ROTATE_180),
             "mirrored": cv2.flip(_tile(3), 1)}[change]
    with pytest.raises(ValueError):
        mt.tile_from_card(3, photo)
