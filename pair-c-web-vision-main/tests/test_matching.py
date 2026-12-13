"""Tests for vision/matching.py (step 4) on computer-drawn tiles: what each score can and cannot see."""
import json

import cv2
import numpy as np
import pytest

from vision import matching as MT
from vision import score_images as SI


def make_tiles():
    """9 different made-up 'pieces' (blobs, bands, a bright corner) - NOT the real picture."""
    tiles = []
    for n in range(9):
        rng = np.random.default_rng(100 + n)
        t = np.zeros((250, 150, 3), np.uint8)
        t[:] = rng.integers(40, 200, 3)
        for _ in range(10):
            c = tuple(int(v) for v in rng.integers(0, 255, 3))
            x, y = int(rng.integers(0, 130)), int(rng.integers(0, 230))
            cv2.circle(t, (x, y), int(rng.integers(12, 40)), c, -1)
        cv2.rectangle(t, (0, 0), (150, 40), tuple(int(v) for v in rng.integers(0, 255, 3)), -1)   # top band
        tiles.append(cv2.GaussianBlur(t, (5, 5), 0))
    return tiles


@pytest.fixture(scope="module")
def ref():
    return MT.Reference(make_tiles(), {})


def test_identical_slices_match_their_own_tile(ref):
    r = MT.score_slices(make_tiles(), ref)
    assert [s["best_tile"] for s in r["slices"]] == list(range(1, 10))
    assert min(s["margin"] for s in r["slices"]) > 0.1


def test_small_shift_tilt_and_light_change_still_own_tile(ref):
    out = []
    for t in make_tiles():
        h, w = t.shape[:2]
        M = cv2.getRotationMatrix2D((w / 2, h / 2), 5, 1.05)
        M[:, 2] += (0.06 * w, -0.05 * h)
        moved = cv2.warpAffine(t, M, (w, h), borderMode=cv2.BORDER_REFLECT)
        out.append(cv2.convertScaleAbs(moved, alpha=1.25, beta=-20))
    r = MT.score_slices(out, ref)
    assert [s["best_tile"] for s in r["slices"]] == list(range(1, 10))
    assert all(abs(s["own_transform"]["rotation_deg"]) >= 2 for s in r["slices"])   # the search found a tilt


def test_upside_down_keeps_colours_but_loses_layout(ref):
    r = MT.score_slices([cv2.rotate(t, cv2.ROTATE_180) for t in make_tiles()], ref)
    own_hist = np.diag(r["hist"])
    own_layout = np.diag(r["layout"])
    assert own_hist.min() > 0.7                     # histogram alone hardly sees it (identical = 1.0) ...
    assert own_layout.max() < 0.6                   # ... the layout score drops from 1.0 to below 0.6
    assert (1 - own_layout).min() > 2 * (1 - own_hist).max()


def test_small_glare_spot_is_painted_over(ref):
    tiles = make_tiles()
    g = tiles[4].copy()
    cv2.circle(g, (75, 130), 22, (255, 255, 255), -1)        # ~10% of the central area
    r = MT.score_slices(tiles[:4] + [g] + tiles[5:], ref)
    s = r["slices"][4]
    assert s["glare_removed"] and 0.03 < s["glare_frac"] <= 0.15
    assert s["best_tile"] == 5


def test_large_white_area_is_not_treated_as_glare(ref):
    tiles = make_tiles()
    g = tiles[4].copy()
    g[60:200, 20:130] = 255                                  # like the printed logo letters: much more than 15%
    r = MT.score_slices(tiles[:4] + [g] + tiles[5:], ref)
    assert not r["slices"][4]["glare_removed"]


def test_self_check_and_synthetic_are_labelled(tmp_path):
    src = tmp_path / "machine_correct_01.jpg"
    src.write_bytes(b"same bytes")
    copy = tmp_path / "valid_01.jpg"
    copy.write_bytes(b"same bytes")
    other = tmp_path / "valid_02.jpg"
    other.write_bytes(b"other bytes")
    syn = tmp_path / "synthetic_swap_2_5.png"
    syn.write_bytes(b"x")
    h = SI.sha1(src)
    assert SI.kind_of(copy, h).startswith("SELF-CHECK")
    assert SI.kind_of(other, h).startswith("real")
    assert SI.kind_of(syn, h).startswith("SYNTHETIC")


def test_profile_is_chosen_by_picture_size():
    cfg = {"regions": {"reference_photo": {"image_size": [1512, 2016]}, "camera": {"image_size": [640, 480]}}}
    assert SI.pick_profile(cfg, (1512, 2016)) == "reference_photo"
    with pytest.raises(Exception):                 # same shape, other size: auto-pick refuses (live camera rule)
        SI.pick_profile(cfg, (756, 1008))
    assert SI.pick_profile(cfg, (756, 1008), "reference_photo") == "reference_photo"   # named explicitly: allowed
    assert SI.pick_profile(cfg, (640, 480)) == "camera"
    with pytest.raises(Exception):
        SI.pick_profile(cfg, (1280, 720))
