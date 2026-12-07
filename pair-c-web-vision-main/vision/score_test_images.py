r"""
score_test_images.py - print the measurements of EVERY test photo, so we can choose the thresholds
in vision_config.json TOGETHER. It decides nothing.

Run (from the project folder, venv active):
    python vision\score_test_images.py
    python vision\score_test_images.py --csv logs\scores.csv     # also save a spreadsheet

For each photo in vision\test_images\ it prints:
    board   are all 4 corner markers found?
    bright  average brightness 0-255         sharp   sharpness (higher = sharper)
    glare   % of burnt-out white pixels      minstd  texture of the flattest cell (low = empty/covered)
    scores  similarity of cells 1-9 with the reference cells (1.00 = same, about 0 = unrelated)
    best    which reference cell each cell looks most like (should be 1 2 3 4 5 6 7 8 9)
Cells marked * are the ones the file name says are wrong (invalid_cells-2-4_... -> cells 2 and 4).
"""
import argparse
import csv
import re
import sys
from pathlib import Path

import cv2

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from vision.image_validator import VISION_DIR, analyze, load_config, load_reference  # noqa: E402

TEST_DIR = VISION_DIR / "test_images"


def expected_wrong_cells(name):
    """invalid_cells-2-4_swap_01 -> [2, 4]; anything else -> []."""
    m = re.match(r"invalid_cells-([\d-]+)_", name)
    return [int(x) for x in m.group(1).split("-") if x] if m else []


def main():
    ap = argparse.ArgumentParser(description="Print measurements of every test photo.")
    ap.add_argument("--csv", help="also write the table to this CSV file")
    args = ap.parse_args()

    cfg = load_config()
    try:
        reference = load_reference(cfg)
    except FileNotFoundError as e:
        print("ERROR:", e)
        print("Put the original picture in vision\\reference\\reference.png first.")
        return 1
    photos = sorted(p for p in TEST_DIR.glob("*") if p.suffix.lower() in (".jpg", ".jpeg", ".png"))
    if not photos:
        print("No photos in %s yet. See vision\\test_images\\README.md." % TEST_DIR)
        return 1

    rows = []
    print("%-34s %-5s %6s %7s %6s %6s | %-53s | %s" % (
        "photo", "board", "bright", "sharp", "glare", "minstd", "scores cells 1-9", "best"))
    print("-" * 140)
    for p in photos:
        frame = cv2.imread(str(p))
        if frame is None:
            print("%-34s cannot read this file" % p.stem)
            continue
        a = analyze(frame, reference, cfg)
        if not a["board_found"]:
            print("%-34s NO    %s" % (p.stem, a["problem"]))
            rows.append({"photo": p.stem, "board": "no", "problem": a["problem"]})
            continue
        wrong = expected_wrong_cells(p.stem)
        scores = " ".join("%5.2f%s" % (s, "*" if i + 1 in wrong else " ") for i, s in enumerate(a["scores"]))
        print("%-34s %-5s %6.0f %7.0f %5.1f%% %6.1f | %s | %s" % (
            p.stem, "yes", a["brightness"], a["sharpness"], 100 * a["glare_frac"], min(a["cell_std"]),
            scores, " ".join(str(b) for b in a["best_tile"])))
        row = {"photo": p.stem, "board": "yes", "brightness": round(a["brightness"], 1),
               "sharpness": round(a["sharpness"], 1), "glare_frac": round(a["glare_frac"], 4),
               "min_cell_std": round(min(a["cell_std"]), 2)}
        row.update({"cell%d" % (i + 1): round(s, 3) for i, s in enumerate(a["scores"])})
        rows.append(row)

    # Help for choosing: lowest score of a cell that SHOULD match vs highest of a cell that should NOT.
    good, bad = [], []
    for r in rows:
        if r.get("board") != "yes":
            continue
        name, wrong = r["photo"], expected_wrong_cells(r["photo"])
        for i in range(1, 10):
            s = r["cell%d" % i]
            if name.startswith("valid_") or (name.startswith("invalid_") and i not in wrong):
                good.append((s, name, i))
            elif i in wrong:
                bad.append((s, name, i))
    print()
    if good:
        s, n, i = min(good)
        print("Lowest score of a cell that SHOULD match:     %.3f  (%s, cell %d)" % (s, n, i))
    if bad:
        s, n, i = max(bad)
        print("Highest score of a cell that should NOT match: %.3f  (%s, cell %d)" % (s, n, i))
    print("Paste this whole output to choose the thresholds together. Nothing has been decided.")

    if args.csv:
        out = Path(args.csv)
        out.parent.mkdir(parents=True, exist_ok=True)
        keys = sorted({k for r in rows for k in r}, key=lambda k: (k != "photo", k))
        with out.open("w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=keys)
            w.writeheader()
            w.writerows(rows)
        print("Saved %s" % out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
