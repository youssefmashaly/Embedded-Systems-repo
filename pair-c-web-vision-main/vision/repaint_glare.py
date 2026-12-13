r"""
repaint_glare.py - repaint the reflection on the reference tiles from the single-card photos (PROVISIONAL).

The reference photo machine_correct_new_01.jpg has a reflection on the acrylic panel. It was measured on the
plywood between the stacks (brightness up by about 25, saturation down by about 20; sharp top edge at y 592,
fading out at about y 830; no change left of x 668 or right of x 1212):
    REFLECTION = x 668-1212, y 592-830 (1920x1080 photo)
A real photo without the reflection would not show that pattern, so the tiles must not keep it.

For every tile this script measures the share of its area inside the reflection, in total and inside the central
70% (the part the matcher uses). A tile with more than MAX_CENTRAL_FRAC inside its central 70% is repainted:
    1. SIFT matches between the tile (reflection masked out) and card_<k>.jpg -> RANSAC homography
    2. the card photo is warped onto the tile; the card outline limits the paint to the card itself
    3. colours are matched to the tile in Lab on the clean card area (outside the reflection): mean + std
    4. card pixels inside the reflection are replaced; plywood pixels inside it (off the card) are inpainted
       from the surrounding plywood
Run AFTER make_tiles.py (make_tiles overwrites the tiles). The numbers go into tiles.json -> "repainted".

    python vision\repaint_glare.py            # dry run: table only, previews in vision\debug
    python vision\repaint_glare.py --write    # replace the tiles that need it
"""
import argparse
import json
import sys
from pathlib import Path

import cv2
import numpy as np

VISION_DIR = Path(__file__).resolve().parent
TILES_DIR = VISION_DIR / "reference" / "tiles"
CARDS_DIR = VISION_DIR / "reference" / "cards"
DEBUG_DIR = VISION_DIR / "debug"
REFLECTION = (668, 592, 1212, 830)      # x0, y0, x1, y1 in machine_correct_new_01.jpg, measured on the plywood
MAX_CENTRAL_FRAC = 0.05                 # repaint a tile with more than 5% of its central 70% inside the reflection
CENTRAL = 0.70
FEATHER = 12.0                          # px: blend from the card photo back to the tile outside the reflection
# card_7 and card_9 photos: a stain on the table defeats the automatic outline, so GrabCut starts from a box set by
# hand (x, y, w, h on the photo scaled to 600 px high)
HAND_BOXES = {7: (150, 150, 180, 285), 9: (164, 196, 172, 295)}
CARD_RATIO = 0.61                       # card width / height (measured on the card photos)


def _grabcut_box(card, rect):
    m = np.zeros(card.shape[:2], np.uint8)
    cv2.grabCut(card, m, rect, np.zeros((1, 65)), np.zeros((1, 65)), 6, cv2.GC_INIT_WITH_RECT)
    blob = cv2.morphologyEx(np.where((m == 1) | (m == 3), 255, 0).astype(np.uint8), cv2.MORPH_OPEN, np.ones((7, 7), np.uint8))
    cnts, _ = cv2.findContours(blob, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    return cv2.boxPoints(cv2.minAreaRect(cv2.convexHull(max(cnts, key=cv2.contourArea))))


def _colour_box(card):
    """Largest blob that differs from the table colour sampled at the photo border."""
    lab = cv2.cvtColor(cv2.GaussianBlur(card, (7, 7), 0), cv2.COLOR_BGR2LAB).astype(np.float32)
    b = 20
    border = np.vstack([lab[:b].reshape(-1, 3), lab[-b:].reshape(-1, 3), lab[:, :b].reshape(-1, 3), lab[:, -b:].reshape(-1, 3)])
    med = np.median(border, axis=0)
    thr = np.percentile(np.linalg.norm(border - med, axis=1), 99) * 1.3
    m = (np.linalg.norm(lab - med, axis=2) > thr).astype(np.uint8) * 255
    m = cv2.morphologyEx(m, cv2.MORPH_CLOSE, np.ones((15, 15), np.uint8))
    m = cv2.morphologyEx(m, cv2.MORPH_OPEN, np.ones((9, 9), np.uint8))
    cnts, _ = cv2.findContours(m, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    return cv2.boxPoints(cv2.minAreaRect(max(cnts, key=cv2.contourArea)))


def _ratio(q):
    (_, _), (w, h), _ = cv2.minAreaRect(np.float32(q))
    return min(w, h) / max(w, h)


def card_outline(k, card):
    """Card outline (4 points) in its photo (scaled to 600 px high): the candidate whose width/height is closest to
    the measured card ratio (colour blob, GrabCut from a central box, GrabCut again inside that result), or GrabCut
    from the hand-set box for card_7 / card_9."""
    if k in HAND_BOXES:
        return _grabcut_box(card, HAND_BOXES[k])
    H, W = card.shape[:2]
    cands = [_colour_box(card)]
    q = _grabcut_box(card, (int(0.15 * W), int(0.12 * H), int(0.7 * W), int(0.76 * H)))
    cands.append(q)
    x, y, w, h = cv2.boundingRect(np.int32(q))
    cands.append(_grabcut_box(card, (x + 2, y + 2, w - 4, h - 4)))
    return min(cands, key=lambda c: abs(_ratio(c) - CARD_RATIO))


def load_card(k, cards_dir=CARDS_DIR):
    card = cv2.imread(str(Path(cards_dir) / ("card_%d.jpg" % k)))
    sc = 600.0 / max(card.shape[:2])
    return cv2.resize(card, None, fx=sc, fy=sc, interpolation=cv2.INTER_AREA)


def reflection_mask(tile_info):
    """The reflection rectangle mapped from the photo into the tile (255 inside)."""
    w, h = tile_info["size_px"]
    to_tile = cv2.getPerspectiveTransform(np.float32(tile_info["quad_in_source_px"]),
                                          np.float32([[0, 0], [w, 0], [w, h], [0, h]]))
    x0, y0, x1, y1 = REFLECTION
    r = cv2.perspectiveTransform(np.float32([[x0, y0], [x1, y0], [x1, y1], [x0, y1]]).reshape(-1, 1, 2), to_tile)
    m = np.zeros((h, w), np.uint8)
    cv2.fillPoly(m, [np.int32(np.round(r.reshape(-1, 2)))], 255)
    return m


def central_mask(h, w):
    c = np.zeros((h, w), bool)
    my, mx = int(round(h * (1 - CENTRAL) / 2)), int(round(w * (1 - CENTRAL) / 2))
    c[my:h - my, mx:w - mx] = True
    return c


def repaint(cell, tile, tile_info, cards_dir=CARDS_DIR):
    h, w = tile.shape[:2]
    glare = reflection_mask(tile_info)
    card = load_card(cell, cards_dir)
    outline = np.zeros(card.shape[:2], np.uint8)
    cv2.fillPoly(outline, [np.int32(card_outline(cell, card))], 255)
    up = 3                                                    # tiles are small: match on a 3x upscaled tile
    big = cv2.resize(tile, None, fx=up, fy=up, interpolation=cv2.INTER_CUBIC)
    clean_big = cv2.resize(255 - glare, None, fx=up, fy=up, interpolation=cv2.INTER_NEAREST)
    sift = cv2.SIFT_create()
    k2, d2 = sift.detectAndCompute(cv2.cvtColor(card, cv2.COLOR_BGR2GRAY), outline)
    best = None
    # the reflection is see-through, so the art under it still matches: try the clean part only and the whole
    # tile, keep the homography with the most RANSAC inliers
    for tile_mask in (clean_big, None):
        k1, d1 = sift.detectAndCompute(cv2.cvtColor(big, cv2.COLOR_BGR2GRAY), tile_mask)
        good = [a for a, b in cv2.BFMatcher().knnMatch(d1, d2, k=2) if a.distance < 0.75 * b.distance]
        if len(good) < 10:
            continue
        Hm, inl = cv2.findHomography(np.float32([k2[g.trainIdx].pt for g in good]),
                                     np.float32([k1[g.queryIdx].pt for g in good]) / up, cv2.RANSAC, 3.0)
        if Hm is not None and (best is None or inl.sum() > best[1].sum()):
            best = (Hm, inl, good)
    if best is None:
        raise RuntimeError("tile %d: too few SIFT matches with card_%d.jpg, not repainted" % (cell, cell))
    H, inl, good = best
    warped = cv2.warpPerspective(card, H, (w, h), flags=cv2.INTER_AREA)
    on_card = cv2.erode(cv2.warpPerspective(outline, H, (w, h), flags=cv2.INTER_NEAREST), np.ones((3, 3), np.uint8)) > 0
    clean = on_card & (glare == 0)
    A = cv2.cvtColor(warped, cv2.COLOR_BGR2LAB).astype(np.float32)
    B = cv2.cvtColor(tile, cv2.COLOR_BGR2LAB).astype(np.float32)
    for ch in range(3):
        a, b = A[..., ch][clean], B[..., ch][clean]
        A[..., ch] = (A[..., ch] - a.mean()) * (b.std() / max(a.std(), 1e-3)) + b.mean()
    matched = cv2.cvtColor(np.clip(A, 0, 255).astype(np.uint8), cv2.COLOR_LAB2BGR)
    err = np.abs(matched.astype(int) - tile.astype(int)).mean(axis=2)[clean]
    paint = (glare > 0) & on_card
    off = (glare > 0) & ~on_card
    out = tile.copy()
    if off.any():                                             # plywood under the reflection: fill from around it
        out = cv2.inpaint(out, cv2.dilate(off.astype(np.uint8) * 255, np.ones((3, 3), np.uint8)), 5, cv2.INPAINT_TELEA)
    # card pixels: full card photo inside the reflection, fading over FEATHER px into the original outside it
    # (the reflection fades out at its lower edge, so a hard cut would leave a step)
    inside = (glare > 0).astype(np.uint8)
    dist = cv2.distanceTransform(1 - inside, cv2.DIST_L2, 3)
    alpha = np.clip(1.0 - dist / FEATHER, 0.0, 1.0) * on_card
    out = (out * (1 - alpha[..., None]) + matched * alpha[..., None]).astype(np.uint8)
    ys, xs = np.where(glare > 0)
    return out, {"cell": cell, "from": "vision/reference/cards/card_%d.jpg" % cell,
                 "reflection_box_in_tile": [int(xs.min()), int(ys.min()), int(xs.max()), int(ys.max())],
                 "card_px_repainted": int(paint.sum()), "plywood_px_inpainted": int(off.sum()),
                 "sift_matches": len(good), "ransac_inliers": int(inl.sum()),
                 "colour_error_on_clean_card_area": {"mean": round(float(err.mean()), 1),
                                                     "median": round(float(np.median(err)), 1)}}


def main(argv=None):
    ap = argparse.ArgumentParser(description="Repaint the reflection on the reference tiles from the card photos.")
    ap.add_argument("--write", action="store_true", help="replace the tiles that need it (default: dry run)")
    args = ap.parse_args(argv)
    meta_path = TILES_DIR / "tiles.json"
    meta = json.loads(meta_path.read_text(encoding="utf-8"))
    if meta.get("repainted") and args.write:
        print("tiles.json says the tiles are already repainted: run make_tiles.py --overwrite first")
        return 1
    DEBUG_DIR.mkdir(exist_ok=True)
    table, done = [], []
    print("tile | reflection % of tile | inside central 70% | outside | repainted")
    for cell in range(1, 10):
        info = meta["tiles"][cell - 1]
        tile = cv2.imread(str(TILES_DIR / ("tile_%d.png" % cell)))
        g = reflection_mask(info) > 0
        cen = central_mask(*g.shape)
        total, inside, outside = g.mean(), (g & cen).sum() / cen.sum(), (g & ~cen).sum() / (~cen).sum()
        todo = inside > MAX_CENTRAL_FRAC
        row = {"cell": cell, "reflection_frac": round(float(total), 3), "central_frac": round(float(inside), 3),
               "outside_frac": round(float(outside), 3), "repainted": bool(todo)}
        if todo:
            out, rep = repaint(cell, tile, info)
            row.update(rep)
            cv2.imwrite(str(DEBUG_DIR / ("repaint_tile_%d.png" % cell)),
                        cv2.resize(np.hstack([tile, out]), None, fx=2, fy=2, interpolation=cv2.INTER_NEAREST))
            if args.write:
                cv2.imwrite(str(TILES_DIR / ("tile_%d.png" % cell)), out)
        elif g.any() and args.write:                          # a sliver at the edge: inpaint it, nothing else
            cv2.imwrite(str(TILES_DIR / ("tile_%d.png" % cell)),
                        cv2.inpaint(tile, g.astype(np.uint8) * 255, 5, cv2.INPAINT_TELEA))
            row["edge_sliver_inpainted"] = True
        print("%d | %.1f | %.1f | %.1f | %s%s" % (cell, 100 * total, 100 * inside, 100 * outside,
                                                  "yes" if todo else "no",
                                                  "  (card px %d, plywood px %d, inliers %d, colour error mean %.1f)"
                                                  % (row["card_px_repainted"], row["plywood_px_inpainted"],
                                                     row["ransac_inliers"],
                                                     row["colour_error_on_clean_card_area"]["mean"]) if todo else ""))
        done.append(row)
    if args.write:
        meta["repainted"] = done
        meta["reflection_box_in_photo"] = list(REFLECTION)
        meta_path.write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")
        print("Wrote the repainted tiles and tiles.json -> repainted")
    else:
        print("Dry run: nothing written (add --write). Previews in %s" % DEBUG_DIR)
    return 0


if __name__ == "__main__":
    sys.exit(main())
