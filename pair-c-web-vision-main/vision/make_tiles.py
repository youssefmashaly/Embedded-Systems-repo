r"""
make_tiles.py - step 3: cut the 9 reference tiles out of a photo of the CORRECT, complete puzzle.

The tiles are what every later camera picture is compared with, so build them only from a photo you have
checked is correct (all 9 pieces in the right place, right way up).

Run (Windows, from pair-c-web-vision-main, venv active):
    python vision\make_tiles.py                                        # from machine_correct_new_01.jpg, profile camera
    python vision\make_tiles.py --from vision\test_images\valid_01.jpg --profile camera --overwrite

    python vision\make_tiles.py --from <reference photo> --cards --overwrite     # pixels from the CLEAN card photos

--cards (2026-12-16): the reference photo has reflections on the acrylic, so it gives only the GEOMETRY (where each
slice is, its size, how the card sits in it). The picture itself comes from vision\reference\cards\card_<cell>.jpg,
lined up on the slice with matching points (SIFT + RANSAC). Colours stay those of the card photos. The small part of a
slice the card does not cover (a gap beside it) is filled from the card's edge. Any card that does not line up safely
= error, no tiles written. tiles.json holds the numbers; everything is PROVISIONAL until the user has checked it.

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


MIN_INLIERS = 20               # fewer agreeing points = the card is not lined up safely
MAX_CORNER_OFF = 0.20          # a card corner may lie at most this fraction of the slice away from the slice corner


def tile_from_card(cell, photo_slice, cards_dir=None):
    """(tile, numbers): the clean card photo of `cell` warped onto the slice cut from the reference photo.
    photo_slice is only used to line the card up, none of its pixels go into the tile."""
    from vision import repaint_glare as RG
    cv2.setRNGSeed(0)                                          # GrabCut / RANSAC: same input, same tile
    card = RG.load_card(cell, cards_dir or RG.CARDS_DIR)
    quad = np.float32(RG.card_outline(cell, card))
    outline = np.zeros(card.shape[:2], np.uint8)
    cv2.fillPoly(outline, [np.int32(quad)], 255)
    h, w = photo_slice.shape[:2]
    up = 3                                                     # the slice is small: look for points on a 3x copy
    big = cv2.resize(photo_slice, None, fx=up, fy=up, interpolation=cv2.INTER_CUBIC)
    sift = cv2.SIFT_create()
    kc, dc = sift.detectAndCompute(cv2.cvtColor(card, cv2.COLOR_BGR2GRAY), outline)
    ks, ds = sift.detectAndCompute(cv2.cvtColor(big, cv2.COLOR_BGR2GRAY), None)
    good = []
    if dc is not None and ds is not None and len(dc) >= 2:
        good = [m[0] for m in cv2.BFMatcher().knnMatch(ds, dc, k=2) if len(m) == 2 and m[0].distance < 0.75 * m[1].distance]
    H, inl = None, None
    if len(good) >= 4:
        H, inl = cv2.findHomography(np.float32([kc[m.trainIdx].pt for m in good]),
                                    np.float32([ks[m.queryIdx].pt for m in good]) / up, cv2.RANSAC, 3.0)
    n_in = int(inl.sum()) if inl is not None else 0
    if H is None or n_in < MIN_INLIERS:
        raise ValueError("card_%d.jpg does not line up with cell %d of the photo (%d matching points, need %d): is the "
                         "right card in that cell, the right way up?" % (cell, cell, n_in, MIN_INLIERS))
    # the card photos are the right way up, so "up" and "right" must stay up and right (not turned, not mirrored)
    m = quad.mean(axis=0)
    o, up_pt, right_pt = cv2.perspectiveTransform(np.float32([m, m + [0, -50], m + [50, 0]]).reshape(-1, 1, 2), H).reshape(-1, 2)
    if not (up_pt[1] < o[1] and abs(up_pt[0] - o[0]) < 0.5 * (o[1] - up_pt[1]) and right_pt[0] > o[0]):
        raise ValueError("card_%d.jpg lines up with cell %d only when turned or mirrored: the photo is not the correct "
                         "puzzle, or it is mirrored" % (cell, cell))
    c = cv2.perspectiveTransform(quad.reshape(-1, 1, 2), H).reshape(-1, 2) / np.float32([w, h])
    ideal = np.float32([[0, 0], [1, 0], [1, 1], [0, 1]])
    off = float(max(np.abs(ideal - p).max(axis=1).min() for p in c))
    if off > MAX_CORNER_OFF:
        raise ValueError("card_%d.jpg: a card corner lands %.0f%% away from the corner of cell %d (limit %.0f%%)"
                         % (cell, 100 * off, cell, 100 * MAX_CORNER_OFF))
    tile = cv2.warpPerspective(card, H, (w, h), flags=cv2.INTER_AREA)
    on = cv2.erode(cv2.warpPerspective(outline, H, (w, h), flags=cv2.INTER_NEAREST), np.ones((3, 3), np.uint8)) > 0
    if not on.all():
        tile = cv2.inpaint(tile, (~on).astype(np.uint8) * 255, 3, cv2.INPAINT_TELEA)
    return tile, {"from": "vision/reference/cards/card_%d.jpg" % cell, "matches": len(good), "ransac_inliers": n_in,
                  "card_covers_frac": round(float(on.mean()), 3), "max_corner_off_frac": round(off, 3)}


def make_tiles(image_path, profile, out_dir=TILES_DIR, overwrite=False, cfg=None, from_cards=False, cards_dir=None):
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
    cards = None
    if from_cards:                                                 # all 9 must line up before anything is written
        built = [tile_from_card(i + 1, t, cards_dir) for i, t in enumerate(tiles)]
        tiles, cards = [b[0] for b in built], [b[1] for b in built]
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
    if cards:
        info["pixels_from"] = "clean card photos (PROVISIONAL), the source_image gives the geometry only"
        for t, c in zip(info["tiles"], cards):
            t["card"] = c
    (out_dir / "tiles.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
    written.append(out_dir / "tiles.json")
    return written, info


def store_cell_quads(profile, info, config_path=None):
    """Write where the 9 cards are in the reference photo into the region: vision/cards.py expects them there."""
    path = Path(config_path or S.CONFIG_PATH)
    cfg = json.loads(path.read_text(encoding="utf-8"))
    region = cfg["regions"][profile]
    region["cell_quads_px"] = [[[round(float(v), 1) for v in p] for p in t["quad_in_source_px"]] for t in info["tiles"]]
    region["_cell_quads_px"] = ("corners (TL TR BR BL) of cells 1-9 in the reference photo, written by make_tiles.py: "
                                "where vision/cards.py expects the cards")
    path.write_text(json.dumps(cfg, indent=2) + "\n", encoding="utf-8")


def main(argv=None):
    ap = argparse.ArgumentParser(description="Cut the 9 reference tiles from a photo of the correct puzzle.")
    ap.add_argument("--from", dest="src", default=str(DEFAULT_FROM), help="photo of the CORRECT, complete puzzle")
    ap.add_argument("--profile", default="camera", help="region profile picked for this photo")
    ap.add_argument("--out-dir", default=str(TILES_DIR))
    ap.add_argument("--overwrite", action="store_true", help="replace existing tiles")
    ap.add_argument("--cards", action="store_true",
                    help="take the picture of every tile from the clean card photos; the photo gives only the geometry")
    args = ap.parse_args(argv)
    try:
        written, info = make_tiles(args.src, args.profile, args.out_dir, args.overwrite, from_cards=args.cards)
    except (S.SegmentationError, FileExistsError, ValueError) as e:
        print("error: %s. No tiles written." % e)
        return 1
    if Path(args.out_dir).resolve() == TILES_DIR.resolve():
        store_cell_quads(args.profile, info)
        print("Card positions written to vision_config.json (region %s)" % args.profile)
    print("Tiles from %s (%dx%d), profile %s, piece counts %s"
          % (info["source_image"], info["source_size"][0], info["source_size"][1], info["profile"],
             info["piece_count_estimate"]))
    for t in info["tiles"]:
        c = t.get("card")
        print("  tile_%d.png  %dx%d px%s" % (t["cell"], t["size_px"][0], t["size_px"][1],
              "  from card_%d.jpg (%d matching points, card covers %.0f%% of the cell)"
              % (t["cell"], c["ransac_inliers"], 100 * c["card_covers_frac"]) if c else ""))
    for p in written[9:]:
        print("Wrote %s" % Path(p).resolve())
    print("Check contact_sheet.png: 1 helicopter, 2 couple, 3 stunt bike / 4 girl with drink, 5 logo, "
          "6 man with sunglasses / 7 yellow car, 8 crocodile + rifle, 9 speedboat + flamingo")
    return 0


if __name__ == "__main__":
    sys.exit(main())
