r"""
make_tiles.py - step 3: cut the 9 reference tiles out of a photo of the CORRECT, complete puzzle.

The tiles are what every later camera picture is compared with, so build them only from a photo you have
checked is correct (all 9 pieces in the right place, right way up).

Run (Windows, from pair-c-web-vision-main, venv active):
    python vision\make_tiles.py                                        # from machine_correct_new_01.jpg, profile camera
    python vision\make_tiles.py --from vision\test_images\valid_01.jpg --profile camera --overwrite

Uses step 2 (vision\segmentation.py): the region of --profile must already be picked for that picture.
Writes into vision\reference\tiles\ :
    tile_1.png ... tile_9.png    the full slices, straightened (cells numbered 1 2 3 / 4 5 6 / 7 8 9)
    contact_sheet.png            all 9 in puzzle layout with their numbers, to check by eye
    tiles.json                   where they came from (photo, profile, date, slice rectangles, sizes)
Refuses to overwrite existing tiles unless you add --overwrite. If segmentation fails, NO tiles are written.
"""
import argparse
import json
import sys
from datetime import date
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from vision import segmentation as S  # noqa: E402

VISION_DIR = Path(__file__).resolve().parent
DEFAULT_FROM = VISION_DIR / "reference" / "machine_correct_new_01.jpg"
TILES_DIR = VISION_DIR / "reference" / "tiles"


def contact_sheet(tiles, height=300):
    """3x3 sheet in puzzle layout; every tile scaled to the same height, number + size written under it."""
    cells = []
    for i, t in enumerate(tiles):
        w = max(1, int(round(t.shape[1] * height / t.shape[0])))
        img = cv2.resize(t, (w, height), interpolation=cv2.INTER_AREA if t.shape[0] > height else cv2.INTER_CUBIC)
        label = np.full((44, w, 3), 255, np.uint8)
        cv2.putText(label, "tile %d  (%dx%d)" % (i + 1, t.shape[1], t.shape[0]), (6, 30),
                    cv2.FONT_HERSHEY_SIMPLEX, 0.6, (0, 0, 0), 2)
        cells.append(np.vstack([img, label]))
    col_w = max(c.shape[1] for c in cells)
    pad = lambda c: cv2.copyMakeBorder(c, 8, 8, 8, 8 + col_w - c.shape[1], cv2.BORDER_CONSTANT, value=(255, 255, 255))
    rows = [np.hstack([pad(cells[3 * r + k]) for k in range(3)]) for r in range(3)]
    return np.vstack(rows)


def make_tiles(image_path, profile, out_dir=TILES_DIR, overwrite=False, cfg=None):
    """Returns (list of written paths, info dict). Raises S.SegmentationError / FileExistsError / ValueError."""
    out_dir = Path(out_dir)
    img = cv2.imread(str(image_path))
    if img is None:
        raise ValueError("cannot open image %s" % image_path)
    existing = sorted(out_dir.glob("tile_*.png"))
    if existing and not overwrite:
        raise FileExistsError("%d tiles already exist in %s: add --overwrite to replace them" % (len(existing), out_dir))
    seg = S.segment(img, cfg or S.load_config(), profile)          # SegmentationError -> nothing written
    tiles = S.cut_slices(seg)
    out_dir.mkdir(parents=True, exist_ok=True)
    written = []
    for i, t in enumerate(tiles):
        path = out_dir / ("tile_%d.png" % (i + 1))
        cv2.imwrite(str(path), t)
        written.append(path)
    sheet = out_dir / "contact_sheet.png"
    cv2.imwrite(str(sheet), contact_sheet(tiles))
    written.append(sheet)
    try:
        src = Path(image_path).resolve().relative_to(VISION_DIR.parent).as_posix()
    except ValueError:
        src = str(image_path)
    info = {
        "source_image": src,
        "source_size": [img.shape[1], img.shape[0]],
        "profile": profile,
        "made_on": date.today().isoformat(),
        "piece_width_source": seg["piece_width_source"],
        "piece_count_estimate": [c["piece_count_estimate"] for c in seg["columns"]],
        "tiles": [{"cell": s["cell"], "file": "tile_%d.png" % s["cell"], "size_px": s["size_px"],
                   "canvas_rect": s["rect"], "quad_in_source_px": s["quad_px"]} for s in seg["slices"]],
        "_note": "Full slices from the straightened panel (vision/segmentation.py). Comparison uses only the "
                 "central part (step 4). Confirmed by the user: NOT YET (check contact_sheet.png).",
    }
    (out_dir / "tiles.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    written.append(out_dir / "tiles.json")
    return written, info


def main(argv=None):
    ap = argparse.ArgumentParser(description="Cut the 9 reference tiles from a photo of the correct puzzle.")
    ap.add_argument("--from", dest="src", default=str(DEFAULT_FROM), help="photo of the CORRECT, complete puzzle")
    ap.add_argument("--profile", default="camera", help="region profile picked for this photo")
    ap.add_argument("--out-dir", default=str(TILES_DIR))
    ap.add_argument("--overwrite", action="store_true", help="replace existing tiles")
    args = ap.parse_args(argv)
    try:
        written, info = make_tiles(args.src, args.profile, args.out_dir, args.overwrite)
    except (S.SegmentationError, FileExistsError, ValueError) as e:
        print("error: %s. No tiles written." % e)
        return 1
    print("Tiles from %s (%dx%d), profile %s, piece counts %s"
          % (info["source_image"], info["source_size"][0], info["source_size"][1], info["profile"],
             info["piece_count_estimate"]))
    for t in info["tiles"]:
        print("  tile_%d.png  %dx%d px" % (t["cell"], t["size_px"][0], t["size_px"][1]))
    for p in written[9:]:
        print("Wrote %s" % Path(p).resolve())
    print("Check contact_sheet.png: 1 helicopter, 2 couple, 3 stunt bike / 4 girl with drink, 5 logo, "
          "6 man with sunglasses / 7 yellow car, 8 crocodile + rifle, 9 speedboat + flamingo")
    return 0


if __name__ == "__main__":
    sys.exit(main())
