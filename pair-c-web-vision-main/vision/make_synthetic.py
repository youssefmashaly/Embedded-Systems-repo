r"""
make_synthetic.py - step 7: computer-made WRONG pictures from machine_correct_01.jpg, plus a black frame.

    python vision\make_synthetic.py              # writes vision\test_images\synthetic_*.jpg + synthetic_manifest.json
    python vision\make_synthetic.py --check      # also scores them (step 4 matching) and prints the evidence

Every file is named synthetic_* and listed in synthetic_manifest.json with how it was made and the expected
result. They are NOT real photos and must never be presented as real photos. The tiles were cut from the same
photo, so these pictures only test the logic, not the real machine.

Expected results:
    synthetic_valid_recomposed          valid   (the correct puzzle, re-drawn by the same code as the wrong ones)
    synthetic_invalid_<what>_<cells>    invalid, wrong cells = <cells>
    synthetic_error_black-frame         error
"""
import argparse
import json
import sys
from datetime import date
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from vision import matching as MT  # noqa: E402
from vision import segmentation as S  # noqa: E402
from vision import synth as Y  # noqa: E402

VISION_DIR = Path(__file__).resolve().parent
SOURCE = VISION_DIR / "reference" / "machine_correct_01.jpg"
OUT = VISION_DIR / "test_images"


def make_all(source=SOURCE, out_dir=OUT, cfg=None):
    cfg = cfg or S.load_config()
    img = cv2.imread(str(source))
    if img is None:
        raise FileNotFoundError(source)
    scene = Y.build_scene(img, cfg)
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    manifest = {"_note": "SYNTHETIC pictures made by vision/make_synthetic.py from %s on %s. NOT real photos; "
                         "the reference tiles come from the same photo, so they are NOT evidence for the real machine."
                         % (Path(source).name, date.today().isoformat()),
                "images": []}
    items = [(Y.CORRECT_NAME, Y.correct(), [], "valid", "correct puzzle re-drawn (pieces lifted and put back)")]
    items += [(n, arr, cells, "invalid", how) for n, arr, cells, how in Y.WRONG_SET]
    for name, arr, cells, expected, how in items:
        cv2.imwrite(str(out_dir / (name + ".jpg")), Y.render(scene, arr), [cv2.IMWRITE_JPEG_QUALITY, 95])
        manifest["images"].append({"file": name + ".jpg", "expected": expected, "wrong_cells": cells, "how": how})
    cv2.imwrite(str(out_dir / (Y.BLACK_NAME + ".jpg")), np.zeros_like(img))
    manifest["images"].append({"file": Y.BLACK_NAME + ".jpg", "expected": "error", "wrong_cells": [],
                               "how": "all-black frame (camera covered / no picture)"})
    (out_dir / "synthetic_manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest


def check(manifest, out_dir=OUT, cfg=None):
    """Score every synthetic picture and print, per picture, the scores of the WRONG cells against the tile
    of their position, next to the weakest correct cell. Decides nothing (thresholds = step 6)."""
    cfg = cfg or S.load_config()
    ref = MT.Reference(MT.load_tiles(), cfg)
    print("SYNTHETIC check (not real photos). Per picture: wrong cells vs the tile of their position | "
          "weakest correct cell")
    rows = []
    for item in manifest["images"]:
        img = cv2.imread(str(Path(out_dir) / item["file"]))
        try:
            seg = S.segment(img, cfg, "reference_photo")
        except S.SegmentationError as e:
            print("%-48s expected %-7s -> segmentation error: %s" % (item["file"], item["expected"], e))
            rows.append((item, None))
            continue
        r = MT.score_slices(S.cut_slices(seg), ref)
        wrong = item["wrong_cells"]
        ok_cells = [s for s in r["slices"] if s["cell"] not in wrong]
        weakest = min(ok_cells, key=lambda s: s["own_layout"])
        parts = []
        for c in wrong:
            s = r["slices"][c - 1]
            parts.append("cell %d: hist %.2f layout %+.2f best tile %d margin %+.2f"
                         % (c, s["own_hist"], s["own_layout"], s["best_tile"], s["margin"]))
        print("%-48s expected %-7s -> %s | weakest correct: cell %d hist %.2f layout %+.2f margin %+.2f"
              % (item["file"], item["expected"], "; ".join(parts) or "no wrong cells", weakest["cell"],
                 weakest["own_hist"], weakest["own_layout"], weakest["margin"]))
        rows.append((item, r))
    return rows


def main(argv=None):
    ap = argparse.ArgumentParser(description="Make the SYNTHETIC wrong pictures (step 7).")
    ap.add_argument("--check", action="store_true", help="also score them and print the evidence")
    args = ap.parse_args(argv)
    manifest = make_all()
    print("Wrote %d SYNTHETIC pictures + synthetic_manifest.json to %s" % (len(manifest["images"]), OUT))
    for it in manifest["images"]:
        print("  %-48s expected %-7s %s" % (it["file"], it["expected"] + (" " + str(it["wrong_cells"]) if it["wrong_cells"] else ""),
                                            it["how"]))
    if args.check:
        check(manifest)
    return 0


if __name__ == "__main__":
    sys.exit(main())
