"""Tests of the decision (vision/puzzle_validator.py): the rules on plain numbers, then pictures.
The drawn pictures are SYNTHETIC (vision/card_synth.py): they test the CODE, they are NOT evidence that the real
machine works. The big measurement (thousands of pictures) is vision/tolerance_report.py. Two real photos are used
too: the reference photo and the photo in front of the old background; thresholds stay NOT VERIFIED."""
import json

import cv2
import numpy as np
import pytest

from backend.app import CameraValidator
from vision import camera
from vision import card_synth as Y
from vision import puzzle_validator as PV
from vision import segmentation as S

CAM = (1920, 1080)
OTHER = (640, 480)                             # a camera size no region was clicked for
PROFILE = {"hw": "camera", "random": "camera", "old": "camera_laptop_old"}


@pytest.fixture(scope="module")
def world():
    return Y.World()


def run(img, plate="hw"):
    return PV.validate_frames([img], profile=PROFILE[plate])


# ------------------------------------------------------------------ config
def test_config_names_the_provisional_thresholds():
    cfg = S.load_config()
    assert cfg["decision"]["thresholds"] == "provisional_cards"
    th, label = PV.thresholds(cfg)
    assert th["verified"] is False and "NOT VERIFIED" in label
    assert 3 <= th["frames"] <= 5 and th["max_retries"] == 3 and th["time_budget_s"] < 10
    assert (cfg.get("rectify") or {}).get("enabled") is False


def test_missing_thresholds_give_error_never_valid():
    cfg = S.load_config()
    cfg["provisional_cards"] = dict(cfg["provisional_cards"], pass_min=None)
    out = PV.validate(lambda n: [np.zeros((1080, 1920, 3), np.uint8)] * n, cfg)
    assert out["result"] == "error" and "pass_min" in out["reason"]
    cfg["decision"]["thresholds"] = "does_not_exist"
    assert PV.validate_frames([np.zeros((1080, 1920, 3), np.uint8)], cfg)["result"] == "error"


def test_region_without_card_positions_is_an_error():
    cfg = S.load_config()
    cfg["regions"]["camera"].pop("cell_quads_px")
    out = PV.validate_frames([np.full((1080, 1920, 3), 128, np.uint8)], cfg)
    assert out["result"] == "error" and "make_tiles" in out["reason"]


# ------------------------------------------------------------------ the rules (numbers only)
TH = PV.thresholds(S.load_config())[0]


def cell(n, own=0.85, visible=1.0, other=0.2, tile=None, turn=0, dark=80.0, inside=True, clipped=0.0):
    return {"cell": n, "own": own, "visible": visible, "other": other, "other_tile": tile or n % 9 + 1,
            "other_turn": turn, "dark": dark, "in_picture": inside, "clipped": clipped, "quad_px": []}


def view(**changed):
    """One picture: all cells right, except cells given as c5=dict(...)."""
    return {"fit": 8.0, "cells": [cell(n, **changed.get("c%d" % n, {})) for n in range(1, 10)]}


def answer(*views):
    return PV.decide_view(list(views), TH)


def test_all_nine_cells_must_pass():
    assert answer(view())["result"] == "valid"
    for n in range(1, 10):
        assert answer(view(**{"c%d" % n: dict(own=0.1, other=0.8)}))["result"] == "invalid"


def test_glare_is_uncertain_never_a_pass_and_never_wrong():
    for hidden in (dict(own=0.0, visible=0.05), dict(own=0.2, visible=0.5), dict(own=0.9, visible=0.2),
                   dict(own=0.1, visible=0.95, clipped=0.4), dict(own=0.1, visible=1.0, dark=230.0)):                      # milky white: nothing can be read
        v = answer(view(c4=hidden))
        assert v["result"] == "error" and v["cells"][3]["status"] == "uncertain"


def test_own_card_still_fits_a_little_is_uncertain():
    assert answer(view(c4=dict(own=0.40, other=0.2)))["result"] == "error"


def test_wrong_turned_and_missing_cards_are_named():
    v = answer(view(c2=dict(own=0.1, other=0.8, tile=5), c5=dict(own=0.4, other=0.9, tile=5, turn=180), c7=dict(own=0.05, other=0.1)))
    assert v["result"] == "invalid"
    assert [c["cell"] for c in v["cells"] if c["status"] == "wrong"] == [2, 5, 7]
    assert "card 5 is here" in v["reason"] and "turned by 180" in v["reason"] and "empty or a foreign card" in v["reason"]


def test_nothing_recognised_is_error_not_invalid():
    empty = {"fit": 0.4, "cells": [cell(n, own=0.05, other=0.1) for n in range(1, 10)]}
    v = answer(empty)
    assert v["result"] == "error" and "no card recognised" in v["reason"]


def test_two_cards_alike_never_pass():
    assert answer(view(c3=dict(own=0.80, other=0.76)))["result"] != "valid"


def test_grid_one_column_off_is_error():
    """The camera moved by one column: cells 1, 2, 4, 5, 7, 8 show cards 2, 3, 5, 6, 8, 9. Not the puzzle's fault."""
    v = {"fit": 5.0, "cells": [cell(n, own=0.1, other=0.85, tile=n + 1) if n % 3 else cell(n, own=0.05, other=0.1)
                               for n in range(1, 10)]}
    assert answer(v)["result"] == "error"


def test_median_of_three_pictures():
    bad = view(c6=dict(own=0.1, other=0.1))
    assert answer(view(), bad, view())["result"] == "valid"
    assert answer(bad, bad, view())["result"] == "invalid"


def test_both_orientations_valid_is_an_error(monkeypatch):
    both = {"ok": True, "problem": None, "views": {"normal": view(), "mirrored": view()}}
    monkeypatch.setattr(PV, "analyse_frame", lambda *a: both)
    out, retry = PV.decide_attempt([None], S.load_config(), None, TH, "x")
    assert out["result"] == "error" and "impossible" in out["reason"] and retry


# ------------------------------------------------------------------ retries, time, camera
def fake_attempts(results):
    """Replace one attempt by a scripted answer (numbers only, no pictures)."""
    it = iter(results)
    return lambda frames, cfg, ref, th, label, profile=None: next(it)


def test_uncertain_retries_then_error(monkeypatch):
    calls = []
    monkeypatch.setattr(PV, "decide_attempt", fake_attempts(
        [({"result": "error", "reason": "not sure about cells: 5", "wrong_cells": []}, True)] * 4))
    out = PV.validate(lambda n: calls.append(n) or [None] * n)
    assert out["result"] == "error" and out["attempts"] == 4 and "after 4 attempts" in out["reason"]
    assert calls == [3, 3, 3, 3]                           # 1 try + 3 retries, 3 fresh frames each


def test_uncertain_then_clear_answer_is_used(monkeypatch):
    monkeypatch.setattr(PV, "decide_attempt", fake_attempts(
        [({"result": "error", "reason": "not sure", "wrong_cells": []}, True),
         ({"result": "invalid", "reason": "wrong cells: 5", "wrong_cells": [5]}, False)]))
    out = PV.validate(lambda n: [None] * n)
    assert out["result"] == "invalid" and out["wrong_cells"] == [5] and out["attempts"] == 2


def test_time_budget_stops_retries(monkeypatch):
    t = iter([0.0, 9.0, 9.0, 9.0])
    monkeypatch.setattr(PV, "decide_attempt", fake_attempts(
        [({"result": "error", "reason": "picture too dark", "wrong_cells": []}, True)] * 4))
    out = PV.validate(lambda n: [None] * n, clock=lambda: next(t))
    assert out["result"] == "error" and out["attempts"] == 1


def test_camera_failure_is_error(monkeypatch):
    def broken(*a, **k):
        raise camera.CameraError("could not open camera 7")
    monkeypatch.setattr(camera, "open_camera", broken)
    out, frame = PV.validate_from_camera(7, 1)
    assert out["result"] == "error" and "camera" in out["reason"] and frame is None


# ------------------------------------------------------------------ real photos that are in the repository
REAL = [("hw", Y.PHOTOS["hw"][0]), ("old", Y.PHOTOS["old"][0])]


@pytest.mark.parametrize("plate,path", REAL, ids=[r[0] for r in REAL])
@pytest.mark.parametrize("flip", [False, True])
def test_real_reference_photos_are_valid_in_both_orientations(plate, path, flip):
    img = cv2.imread(str(path))
    out = run(cv2.flip(img, 1) if flip else img, plate)
    assert out["result"] == "valid" and out["mirrored"] is flip, out["reason"]
    assert out["wrong_cells"] == [] and "NOT VERIFIED" in out["reason"]


# ------------------------------------------------------------------ drawn pictures (SYNTHETIC, code test only)
SETS = [("swap in a column", Y.swap(2, 5), [2, 5]), ("swap between columns", Y.swap(1, 9), [1, 9]),
        ("turned 180", Y.arrangement((5, (5, 180))), [5]), ("turned 90", Y.arrangement((1, (1, 90))), [1]),
        ("foreign card", Y.arrangement((3, ("photo", 5))), [3]),
        ("same card twice", Y.arrangement((4, (6, 0))), [4]), ("missing card", Y.arrangement((9, None)), [9]),
        ("column 1 empty", Y.columns((0, 2, 3)), [1, 4, 7]), ("columns 2 + 3 empty", Y.columns((1, 0, 0)), [2, 3, 5, 6, 8, 9]),
        ("columns 2 and 3 exchanged", Y.columns((1, 3, 2)), [2, 3, 5, 6, 8, 9]),
        ("built in mirror order", Y.columns((3, 2, 1)), [1, 3, 4, 6, 7, 9])]


@pytest.mark.parametrize("mirror", [False, True])
@pytest.mark.parametrize("plate", ["hw", "old", "random"])
def test_drawn_correct_puzzle_is_valid(world, plate, mirror):
    out = run(Y.render(world, Y.CORRECT, {"haze": 0.5, "streaks": 0.5, "shift_x": -0.6, "scale": 0.5}, 3, plate, "hw", mirror), plate)
    assert out["result"] == "valid" and out["mirrored"] is mirror, out["reason"]


@pytest.mark.parametrize("mirror", [False, True])
@pytest.mark.parametrize("name,arr,cells", SETS, ids=[s[0] for s in SETS])
def test_drawn_wrong_puzzle_is_invalid_with_the_exact_cells(world, name, arr, cells, mirror):
    out = run(Y.render(world, arr, {"haze": 0.4}, 4, "hw", "tiles", mirror))
    assert out["result"] == "invalid" and out["wrong_cells"] == cells and out["mirrored"] is mirror, out["reason"]


def test_blank_card_is_invalid_but_a_burnt_out_white_one_is_error(world):
    """A white card at the limit of the camera cannot be told from a glare patch: error (never valid, never a claim)."""
    arr = Y.arrangement((7, ("blank",)))
    normal, burnt = run(Y.render(world, arr, {"haze": 0.4}, 5)), run(Y.render(world, arr, {"haze": 0.4}, 4))
    assert normal["result"] == "invalid" and normal["wrong_cells"] == [7], normal["reason"]
    assert burnt["result"] == "error" and "7 (glare or plain white" in burnt["reason"], burnt["reason"]


def test_card_hidden_by_a_burnt_out_patch_is_error(world):
    img = Y.render(world, Y.CORRECT, {}, 5)
    q = np.int32(world.quads["hw"][4])
    cv2.fillConvexPoly(img, q, (255, 255, 255))
    out = run(img)
    assert out["result"] == "error" and "5 (" in out["reason"] and "glare" in out["reason"] and out["wrong_cells"] == []


def test_empty_board_is_error(world):
    for plate in ("hw", "old"):
        out = run(Y.render(world, [None] * 9, {}, 6, plate), plate)
        assert out["result"] == "error" and "recognised" in out["reason"]


def test_one_bad_picture_of_three_is_dropped(world):
    good = [Y.render(world, Y.CORRECT, {"noise": 0.5}, s) for s in (1, 2)]
    out = PV.validate_frames(good + [np.zeros((1080, 1920, 3), np.uint8)], profile="camera")
    assert out["result"] == "valid" and out["frames_used"] == 2


def test_black_frame_is_error_too_dark():
    out = run(np.zeros((1080, 1920, 3), np.uint8))
    assert out["result"] == "error" and "too dark" in out["reason"]


def test_heavy_blur_is_error(world):
    assert run(cv2.GaussianBlur(Y.render(world, Y.CORRECT), (0, 0), 15))["result"] == "error"


def test_unknown_camera_size_is_error():
    out = PV.validate_frames([np.full((300, 900, 3), 128, np.uint8)])     # no profile named: auto-pick refuses
    assert out["result"] == "error" and "pick_regions" in out["reason"]


def test_live_camera_frame_of_other_size_is_error(monkeypatch):
    """Ahmed's protection: a LIVE frame never borrows a region picked on a picture of another size, even when
    the thresholds are marked verified. 640x480 = a laptop camera size no region was clicked for."""
    cfg = S.load_config()
    name = cfg["decision"]["thresholds"]
    cfg = dict(cfg, **{name: dict(cfg[name], verified=True)})
    assert all(tuple(r["image_size"]) != OTHER for k, r in cfg["regions"].items() if not k.startswith("_"))

    class FakeCap:
        def release(self):
            pass
    monkeypatch.setattr(camera, "open_camera", lambda *a, **k: FakeCap())
    monkeypatch.setattr(camera, "read_frame", lambda cap, n=1: np.full((OTHER[1], OTHER[0], 3), 128, np.uint8))
    out, frame = PV.validate_from_camera(0, 1, cfg=cfg)
    assert out["result"] == "error" and "no panel region was calibrated at 640x480" in out["reason"]


# ------------------------------------------------------------------ backend wiring
def test_backend_uses_the_puzzle_validator_by_default():
    from vision.puzzle_validator import validate_from_camera
    assert CameraValidator().check is validate_from_camera


def test_backend_passes_wrong_cells_and_logs_scores(world, tmp_path):
    img = Y.render(world, Y.swap(2, 5))
    v = CameraValidator(logs_dir=tmp_path, check=lambda i, w: (run(img), img))
    out = v(3)
    assert out["result"] == "invalid" and out["wrong_cells"] == [2, 5]
    rec = json.loads(next(tmp_path.glob("*_req3.json")).read_text())
    assert rec["wrong_cells"] == [2, 5] and len(rec["analysis"]["frames"][0]["views"]["normal"]["cells"]) == 9
