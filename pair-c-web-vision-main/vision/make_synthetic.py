r"""
make_synthetic.py - the SYNTHETIC acceptance set (docs/VISION_SUCCESS_CRITERIA.md), made from the reference photo.

    python vision\make_synthetic.py              # writes vision\test_images\synthetic_*.jpg + synthetic_manifest.json
    python vision\make_synthetic.py --check      # also runs every picture through the validator and prints the table

Every file is named synthetic_* and listed in synthetic_manifest.json with how it was made and the expected result.
Since 2026-12-16 this is the small fixed set on the OLD reference photo (archived region camera_laptop_old), incl. the
marker code that is switched off; the big reflection / mirror tests are vision\tolerance_report.py (card_synth.py).
They are NOT real photos and must never be presented as real photos: the tiles come from the SAME photo, so these
pictures test the logic, not the real machine. The JPGs are git-ignored; the manifest is committed and the pictures
are re-made from it (same seeds) whenever they are missing.

Groups and expected results (the contract):
    correct     the correct puzzle: re-drawn, every single factor at 100% (both directions), all factors at 50%
                -> valid
    wrong       swaps (same / different column), 180 / 90 degree turns, blank cards, foreign cards, also with all
                factors at 50%; a missing card -> invalid, with exactly the wrong cells
    error       black frame, very dark, very blurry, covered, empty board -> error
    outside     beyond the margin: one card tilted 20 degrees or shifted 40% up -> not valid (invalid or error);
                the correct puzzle with one card shifted 40% sideways, a single factor at 150% or all factors at 100% -> valid or error
                (never invalid: the puzzle IS correct). All factors at 150% at once: any answer (recorded only; a
                false `invalid` does happen there)
    camera      MOVING CAMERA (vision/rectify.py, checked with the markers ON): SYNTHETIC markers drawn on the
                outer channels, then the picture is warped as a moved camera would see it. Correct puzzle: each
                camera factor (pitch, yaw, roll, distance, position) at 50% / 100% -> valid, at 150% -> valid or
                error; all camera factors together (+ lighting at 50%) at 50% / 100% -> valid, 150% -> valid or
                error. Wrong puzzles under the combined moves: 100% -> invalid with the exact cells, 150% -> not
                valid. ONE marker hidden (each of the 4; TR / BR as if the carriage covers them): valid / invalid as
                usual and the answer says DEGRADED. Two markers hidden, camera far too far / too oblique, blurry ->
                error.
"""
import argparse
import json
import sys
from datetime import date
from multiprocessing import Pool
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from vision import synth as Y  # noqa: E402

VISION_DIR = Path(__file__).resolve().parent
SOURCE = VISION_DIR / "reference" / "machine_correct_new_01.jpg"
OUT = VISION_DIR / "test_images"
MANIFEST = OUT / "synthetic_manifest.json"
TILES_DIR = VISION_DIR / "reference" / "tiles"
PROFILE = "camera"
UNSIGNED = {"blur_frac", "noise", "glare_area", "reflection"}
CAM_WRONG = ("synthetic_invalid_swap-in-column_2-5", "synthetic_invalid_swap-between-columns_1-9",
             "synthetic_invalid_rot180_9", "synthetic_invalid_blank_5", "synthetic_invalid_foreign_3",
             "synthetic_invalid_swap-between-columns_3-7")
WRONG_UNDER_50 = ("synthetic_invalid_swap-in-column_2-5", "synthetic_invalid_swap-between-columns_1-9",
                  "synthetic_invalid_rot180_9", "synthetic_invalid_blank_5", "synthetic_invalid_foreign_3")


def _factor_variants(level):
    out = []
    for name in Y.TARGETS:
        for sign in ((1,) if name in UNSIGNED else (1, -1)):
            out.append((name, sign))
    return out


def plan():
    """The list of pictures: (name, group, expected, wrong cells, arrangement, perturbation spec, post, how)."""
    items = [(Y.CORRECT_NAME, "correct", "valid", [], Y.correct(), None, None,
              "correct puzzle re-drawn (pieces lifted and put back)")]
    for name, sign in _factor_variants(1.0):
        tag = name + ("" if name in UNSIGNED else ("+" if sign > 0 else "-"))
        items.append(("synthetic_valid_%s_100" % tag, "correct", "valid", [], Y.correct(), (name, 1.0, sign, 0), None,
                      "correct puzzle, %s at 100%% of the target" % tag))
    for seed in (1, 2, 3):
        items.append(("synthetic_valid_all-factors-50_mix%d" % seed, "correct", "valid", [], Y.correct(),
                      ("combined", 0.5, 1, seed), None, "correct puzzle, all factors at 50%% (mix %d)" % seed))
    for name, arr, cells, how in Y.WRONG_SET:
        items.append((name, "wrong", "invalid", cells, arr, None, None, how))
    wrong = {n: (a, c, h) for n, a, c, h in Y.WRONG_SET}
    for i, name in enumerate(WRONG_UNDER_50):
        arr, cells, how = wrong[name]
        items.append((name + "_all-factors-50", "wrong", "invalid", cells, arr, ("combined", 0.5, 1, i + 1), None,
                      how + ", all factors at 50%% (mix %d)" % (i + 1)))
    items += [
        (Y.BLACK_NAME, "error", "error", [], None, None, "black", "all-black frame (camera covered / no picture)"),
        ("synthetic_error_very-dark", "error", "error", [], Y.correct(), None, "dark",
         "correct puzzle, picture 85% darker (lights off)"),
        ("synthetic_error_very-blurry", "error", "error", [], Y.correct(), None, "blur",
         "correct puzzle, strong blur (sigma 10% of a card width: camera far out of focus)"),
        ("synthetic_error_covered", "error", "error", [], Y.correct(), None, "cover",
         "correct puzzle, 70% of the panel covered by a flat dark object (a hand)"),
        ("synthetic_invalid_missing_5", "wrong", "invalid", [5], Y.missing(5), None, None, "cell 5 missing"),
        ("synthetic_invalid_missing_1", "wrong", "invalid", [1], Y.missing(1), None, None, "cell 1 missing"),
        ("synthetic_invalid_missing_9", "wrong", "invalid", [9], Y.missing(9), None, None, "cell 9 missing"),
        ("synthetic_error_empty-board", "error", "error", [], Y.missing(*range(1, 10)), None, None, "empty board"),
        ("synthetic_outside_tilt20_5", "outside", "not_valid", [5], Y.moved(5, tilt_deg=20), None, None,
         "cell 5 tilted 20 degrees (beyond the +-8 degree margin)"),
        ("synthetic_outside_shift-x40_4", "outside", "valid_or_error", [], Y.moved(4, shift_x_frac=0.4), None, None,
         "cell 4 shifted 40% of a card width sideways (beyond +-15%; still the right card in its own cell)"),
        ("synthetic_outside_shift-y40_8", "outside", "not_valid", [8], Y.moved(8, shift_y_frac=-0.4), None, None,
         "cell 8 shifted 40% of a card height up (beyond +-12%)"),
    ]
    for name, sign in _factor_variants(1.5):
        tag = name + ("" if name in UNSIGNED else ("+" if sign > 0 else "-"))
        items.append(("synthetic_outside_%s_150" % tag, "outside", "valid_or_error", [], Y.correct(),
                      (name, 1.5, sign, 0), None, "correct puzzle, %s at 150%% of the target" % tag))
    for lvl in (1.0, 1.5):
        for seed in (1, 2, 3):
            items.append(("synthetic_outside_all-factors-%d_mix%d" % (100 * lvl, seed), "outside", "valid_or_error" if lvl <= 1 else "any", [],
                          Y.correct(), ("combined", lvl, 1, seed), None,
                          "correct puzzle, all factors at %d%% (mix %d)" % (100 * lvl, seed)))
    return items


def cam_plan():
    """Moving-camera pictures: (name, group, expected, wrong cells, arrangement, camera move, lighting, post, how)."""
    items = [("synthetic_camera_valid_markers-only", "camera", "valid", [], Y.correct(), None, None, None,
              "correct puzzle with the SYNTHETIC markers, camera not moved")]
    for name in Y.CAMERA_TARGETS:
        for level in (0.5, 1.0, 1.5):
            for sign in (1, -1):
                tag = "%s%s_%d" % (name, "+" if sign > 0 else "-", 100 * level)
                items.append(("synthetic_camera_%s_%s" % ("valid" if level <= 1 else "outside", tag), "camera",
                              "valid" if level <= 1 else "valid_or_error", [], Y.correct(),
                              (name, level, sign, 1), None, None,
                              "correct puzzle, camera %s at %d%% of the target" % (name, 100 * level)))
    for level in (0.5, 1.0, 1.5):
        for mix in (1, 2, 3):
            items.append(("synthetic_camera_%s_all-moves-%d_mix%d" % ("valid" if level <= 1 else "outside",
                          100 * level, mix), "camera", "valid" if level <= 1 else "valid_or_error", [], Y.correct(),
                          ("combined", level, 1, mix), 0.5, None,
                          "correct puzzle, all camera moves at %d%% (pattern %d) + lighting at 50%%" % (100 * level, mix)))
    wrong = {n: (a, c, h) for n, a, c, h in Y.WRONG_SET}
    for i, name in enumerate(CAM_WRONG):
        arr, cells, how = wrong[name]
        mix = 1 + i % 3
        short = name[len("synthetic_invalid_"):]
        items.append(("synthetic_camera_invalid_%s_all-moves-100" % short, "camera", "invalid", cells, arr,
                      ("combined", 1.0, 1, mix), 0.5, None, how + ", all camera moves at 100%% (pattern %d)" % mix))
        items.append(("synthetic_camera_outside_%s_all-moves-150" % short, "camera", "not_valid", cells, arr,
                      ("combined", 1.5, 1, mix), 0.5, None, how + ", all camera moves at 150%% (pattern %d)" % mix))
    for mid, name in ((0, "TL"), (1, "TR"), (2, "BR"), (3, "BL")):
        by = "hidden by the carriage" if mid in (1, 2) else "missing / covered"
        items.append(("synthetic_camera_valid_hidden-%s" % name, "camera", "valid", [], Y.correct(), None, None,
                      "hide%d" % mid, "correct puzzle, marker %s %s, camera not moved -> DEGRADED" % (name, by)))
        items.append(("synthetic_camera_valid_hidden-%s_all-moves-100" % name, "camera", "valid", [], Y.correct(),
                      ("combined", 1.0, 1, 1 + mid % 3), None, "hide%d" % mid,
                      "correct puzzle, marker %s %s, all camera moves at 100%% (pattern %d) -> DEGRADED"
                      % (name, by, 1 + mid % 3)))
    items += [
        ("synthetic_camera_invalid_swap-in-column_2-5_hidden-BR_all-moves-100", "camera", "invalid", [2, 5],
         Y.swap(2, 5), ("combined", 1.0, 1, 1), None, "hide2",
         "cells 2 and 5 swapped, marker BR hidden by the carriage, all camera moves at 100% -> DEGRADED"),
        ("synthetic_camera_invalid_rot180_9_hidden-TR_all-moves-100", "camera", "invalid", [9],
         Y.turned(9, 180), ("combined", 1.0, 1, 2), None, "hide1",
         "cell 9 turned 180 degrees, marker TR hidden by the carriage, all camera moves at 100% -> DEGRADED"),
        ("synthetic_camera_error_markers-TR-BR-hidden", "camera", "error", [], Y.correct(), None, None, "hide12",
         "correct puzzle, markers TR and BR hidden by the carriage (2 missing)"),
        ("synthetic_camera_error_markers-TL-BL-covered", "camera", "error", [], Y.correct(), None, None, "hide03",
         "correct puzzle, markers TL and BL covered (2 missing)"),
        ("synthetic_camera_error_far", "camera", "error", [], Y.correct(), ("distance_frac", 4.0, 1, 1), None, None,
         "correct puzzle, camera twice as far (markers about 45 px)"),
        ("synthetic_camera_error_oblique", "camera", "error", [], Y.correct(), ("pitch_deg", 3.0, 1, 1), None, None,
         "correct puzzle, camera 45 degrees from above"),
        ("synthetic_camera_error_blurry", "camera", "error", [], Y.correct(), ("yaw_deg", 0.5, 1, 1), None, "blur",
         "correct puzzle, camera turned 5 degrees and far out of focus"),
    ]
    return items


def _cam_picture(scene, cfg, arr, move, light, post):
    pic = Y.render(scene, arr, Y.camera_lighting(light, move[3]) if light else None, seed=move[3] if move else 0)
    pic = Y.draw_markers(pic)
    if post and post.startswith("hide"):
        for ch in post[4:]:
            mid = int(ch)
            # TR / BR: the carriage (dark) parked over the right column; TL / BL: sticker covered (plywood colour)
            pic = Y.cover_marker(pic, mid, (45, 45, 50) if mid in (1, 2) else (150, 160, 170))
    if move:
        pic = Y.apply_camera_move(pic, Y.camera_move(*move), cfg)
    if post == "blur":
        pic = cv2.GaussianBlur(pic, (0, 0), 0.10 * scene.piece_w)
    return pic


def _post(img, kind, scene):
    if kind == "dark":
        return (img.astype(np.float32) * 0.15).astype(np.uint8)
    if kind == "blur":
        return cv2.GaussianBlur(img, (0, 0), 0.10 * scene.piece_w)
    if kind == "cover":
        out = img.copy()
        c = scene.panel_corners
        x0, x1 = c[:, 0].min(), c[:, 0].max()
        y0, y1 = c[:, 1].min(), c[:, 1].max()
        cx0, cx1 = x0 + 0.15 * (x1 - x0), x1 - 0.15 * (x1 - x0)
        cv2.rectangle(out, (int(cx0), int(y0 + 0.1 * (y1 - y0))), (int(cx1), int(y1 - 0.1 * (y1 - y0))), (70, 85, 110), -1)
        return out
    return img


def make_all(source=SOURCE, out_dir=OUT, cfg=None):
    cfg = cfg or Y.old_config()
    img = cv2.imread(str(source))
    if img is None:
        raise FileNotFoundError(source)
    scene = Y.build_scene(img, cfg, PROFILE, pieces_dir=TILES_DIR)
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    manifest = {"_note": "SYNTHETIC pictures made by vision/make_synthetic.py from %s on %s (profile %s). NOT real "
                         "photos; the reference tiles come from the same photo, so they are NOT evidence for the real "
                         "machine. expected: valid / invalid (exact wrong cells) / error / not_valid (invalid or "
                         "error) / valid_or_error. markers = checked with the marker straightening ON (moving camera); "
                         "the markers in these pictures are SYNTHETIC (drawn)." % (Path(source).name, date.today().isoformat(), PROFILE),
                "targets_at_100": Y.TARGETS, "images": []}
    for name, group, expected, cells, arr, pert, post, how in plan():
        if post == "black":
            pic = np.zeros_like(img)
        else:
            p = Y.perturbation(*pert) if pert else None
            seed = pert[3] if pert else 0
            pic = _post(Y.render(scene, arr, p, seed=seed), post, scene)
        cv2.imwrite(str(out_dir / (name + ".jpg")), pic, [cv2.IMWRITE_JPEG_QUALITY, 95])
        manifest["images"].append({"file": name + ".jpg", "group": group, "expected": expected,
                                   "wrong_cells": cells, "how": how})
    for name, group, expected, cells, arr, move, light, post, how in cam_plan():
        pic = _cam_picture(scene, cfg, arr, move, light, post)
        cv2.imwrite(str(out_dir / (name + ".jpg")), pic, [cv2.IMWRITE_JPEG_QUALITY, 95])
        manifest["images"].append({"file": name + ".jpg", "group": group, "expected": expected,
                                   "wrong_cells": cells, "how": how, "markers": True,
                                   "note": "DEGRADED" if "DEGRADED" in how else None,
                                   "camera_move": {k: v for k, v in Y.camera_move(*move).items()
                                                   if not k.startswith("_")} if move else None})
    text = json.dumps(manifest, indent=2) + "\n"
    (out_dir / "synthetic_manifest.json").write_text(text, encoding="utf-8")
    return json.loads(text)                     # exactly what is on disk (tuples become lists)


def images_missing(manifest, out_dir=OUT):
    return [it["file"] for it in manifest["images"] if not (Path(out_dir) / it["file"]).exists()]


def judge(item, out):
    """PASS if the validator answer meets the contract for this picture."""
    got = out["result"]
    exp = item["expected"]
    if item.get("note") and item["note"] not in (out.get("reason") or ""):
        return False                            # e.g. a hidden marker must be reported as DEGRADED
    if exp == "invalid":
        return got == "invalid" and sorted(out.get("wrong_cells") or []) == sorted(item["wrong_cells"])
    if exp == "any":
        return got in ("valid", "invalid", "error")
    if exp == "not_valid":
        return got in ("invalid", "error")
    if exp == "valid_or_error":
        return got in ("valid", "error")
    return got == exp


def _evaluate_one(args):
    path, item = args
    from vision import puzzle_validator as PV
    img = cv2.imread(str(path))
    cfg = Y.old_config()
    cfg.setdefault("rectify", {})["enabled"] = bool(item.get("markers"))   # moving-camera pictures: markers ON
    out = PV.validate_frames([img], cfg, PROFILE) if img is not None else \
        {"result": "error", "reason": "file missing", "wrong_cells": []}
    return {"file": item["file"], "group": item["group"], "expected": item["expected"],
            "expected_cells": item["wrong_cells"], "got": out["result"], "got_cells": out.get("wrong_cells") or [],
            "reason": out.get("reason", ""), "pass": judge(item, out)}


def evaluate(manifest, out_dir=OUT, workers=None):
    jobs = [(Path(out_dir) / it["file"], it) for it in manifest["images"]]
    if workers == 1:
        return [_evaluate_one(j) for j in jobs]
    with Pool(workers) as pool:
        return pool.map(_evaluate_one, jobs, chunksize=2)


def table(rows):
    lines = ["| image | expected | got | wrong cells (expected -> got) | result |", "|---|---|---|---|---|"]
    for r in rows:
        lines.append("| %s | %s | %s | %s -> %s | %s |" % (
            r["file"][len("synthetic_"):-4], r["expected"],
            r["got"] + (" (degraded)" if "DEGRADED" in (r.get("reason") or "") else ""),
            ",".join(map(str, r["expected_cells"])) or "-", ",".join(map(str, r["got_cells"])) or "-",
            "PASS" if r["pass"] else "**FAIL** (%s)" % r["reason"][:90]))
    n = sum(r["pass"] for r in rows)
    lines.append("")
    lines.append("%d of %d pictures meet the contract (SYNTHETIC, NOT VERIFIED on real photos)." % (n, len(rows)))
    return "\n".join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description="Make the SYNTHETIC acceptance pictures.")
    ap.add_argument("--check", action="store_true", help="also run them through the validator and print the table")
    args = ap.parse_args(argv)
    manifest = make_all()
    print("Wrote %d SYNTHETIC pictures + synthetic_manifest.json to %s" % (len(manifest["images"]), OUT))
    if args.check:
        print(table(evaluate(manifest)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
