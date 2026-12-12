r"""
score_images.py - step 4: print the matching scores of EVERY image in vision\test_images. Decides nothing.

Run (Windows, from pair-c-web-vision-main, venv active):
    python vision\score_images.py
    python vision\score_images.py --profile camera          # force the region profile
    python vision\score_images.py --no-self-check           # skip the tile source photo

For every image: steps 1-2 (region + segmentation), then per slice (cell 1-9):
    size        slice size in pixels of the ORIGINAL image (how much detail the camera gives us)
    own         scores against its OWN tile: hist (colour, 0..1), layout (-1..1), comb (combined)
    best        the tile that matches best and its combined score (should be the slice's own number)
    other       the best OTHER tile and its combined score
    margin      own comb - best other comb (positive = own tile wins; bigger = safer)
    rot/scale/dx/dy  the alignment that gave the best own score (dx/dy as a fraction of the slice size)
    glare       part of the central area that looked like glare, and whether it was painted over
Debug pictures: vision\debug\scores\<image>_seg.png (segmentation) and <image>_match.png
(slice | own tile | best tile for every cell, plus the 9x9 score matrix).

The photo the tiles were cut from (tiles.json "source_image") is scored first as a SELF-CHECK: it compares the
tiles with themselves, so its scores prove only that the code runs, NOT that matching works.
Images named synthetic_* are computer-made, never real photos.
"""
import argparse
import hashlib
import json
import sys
import time
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from vision import matching as MT  # noqa: E402
from vision import segmentation as S  # noqa: E402

VISION_DIR = Path(__file__).resolve().parent
PROJECT_DIR = VISION_DIR.parent
TEST_DIR = VISION_DIR / "test_images"
OUT_DIR = VISION_DIR / "debug" / "scores"
IMAGE_EXT = {".jpg", ".jpeg", ".png", ".bmp"}


def sha1(path):
    return hashlib.sha1(Path(path).read_bytes()).hexdigest()


def tile_source(tiles_dir=MT.TILES_DIR):
    meta = json.loads((Path(tiles_dir) / "tiles.json").read_text(encoding="utf-8"))
    return PROJECT_DIR / meta["source_image"], meta


def kind_of(path, source_hash):
    if source_hash and sha1(path) == source_hash:
        return "SELF-CHECK (same photo the tiles were cut from - NOT evidence)"
    if Path(path).name.lower().startswith("synthetic_"):
        return "SYNTHETIC (computer-made, not a real photo)"
    return "real photo (by file name)"


def pick_profile(cfg, image_size, forced=None):
    return S.pick_profile(cfg, image_size, forced)


def quad_size(quad):
    q = np.float32(quad)
    w = (np.linalg.norm(q[1] - q[0]) + np.linalg.norm(q[2] - q[3])) / 2
    h = (np.linalg.norm(q[3] - q[0]) + np.linalg.norm(q[2] - q[1])) / 2
    return int(round(w)), int(round(h))


# ------------------------------------------------------------------ debug pictures
def match_sheet(seg, res, ref):
    rows = []
    for s in res["slices"]:
        i = s["cell"] - 1
        cells = [res["normalised"][i], ref.raw[i], ref.raw[s["best_tile"] - 1]]
        row = np.hstack([np.pad(c, ((4, 4), (4, 4), (0, 0)), constant_values=255) for c in cells])
        txt = np.full((row.shape[0], 330, 3), 255, np.uint8)
        ok = s["best_tile"] == s["cell"]
        lines = ["cell %d  (slice | own tile | best tile)" % s["cell"],
                 "own: hist %.2f layout %.2f comb %.2f" % (s["own_hist"], s["own_layout"], s["own_combined"]),
                 "best tile %d (%.2f)%s" % (s["best_tile"], s["best_combined"], "" if ok else "  <-- NOT OWN"),
                 "best other %d (%.2f)  margin %+.2f" % (s["best_other_tile"], s["best_other_combined"], s["margin"]),
                 "rot %+d scale %.2f dx %+.3f dy %+.3f" % (s["own_transform"]["rotation_deg"], s["own_transform"]["scale"],
                                                          s["own_transform"]["shift_x_frac"], s["own_transform"]["shift_y_frac"])]
        for k, line in enumerate(lines):
            cv2.putText(txt, line, (6, 26 + 30 * k), cv2.FONT_HERSHEY_SIMPLEX, 0.5,
                        (0, 0, 200) if (k == 2 and not ok) else (0, 0, 0), 1)
        rows.append(np.hstack([row, txt]))
    sheet = np.vstack(rows)
    # 9x9 combined matrix as a heat map
    C = res["combined"]
    cell = 40
    m = np.full((cell * 10 + 24, cell * 10, 3), 255, np.uint8)
    for i in range(9):
        cv2.putText(m, str(i + 1), (12, cell * (i + 1) + 26), cv2.FONT_HERSHEY_SIMPLEX, 0.6, (0, 0, 0), 1)
        cv2.putText(m, str(i + 1), (cell * (i + 1) + 14, 26), cv2.FONT_HERSHEY_SIMPLEX, 0.6, (0, 0, 0), 1)
        for t in range(9):
            v = float(np.clip(C[i, t], 0, 1))
            color = tuple(int(c) for c in cv2.applyColorMap(np.uint8([[int(255 * v)]]), cv2.COLORMAP_VIRIDIS)[0, 0])
            x0, y0 = cell * (t + 1), cell * (i + 1)
            cv2.rectangle(m, (x0, y0), (x0 + cell - 2, y0 + cell - 2), color, -1)
            cv2.putText(m, "%.2f" % C[i, t], (x0 + 2, y0 + 25), cv2.FONT_HERSHEY_SIMPLEX, 0.36,
                        (255, 255, 255) if v < 0.6 else (0, 0, 0), 1)
    cv2.putText(m, "rows=slice cols=tile", (cell, cell * 10 + 16), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (0, 0, 0), 1)
    pad = np.full((max(0, sheet.shape[0] - m.shape[0]), m.shape[1], 3), 255, np.uint8)
    return np.hstack([sheet, np.vstack([m, pad])[:sheet.shape[0]]])


# ------------------------------------------------------------------ one image
def score_one(path, cfg, ref, kind, forced_profile=None, out_dir=OUT_DIR):
    img = cv2.imread(str(path))
    print("\n=== %s  [%s]" % (Path(path).name, kind))
    if img is None:
        print("error: cannot open the image")
        return None
    t0 = time.time()
    out_dir.mkdir(parents=True, exist_ok=True)
    stem = Path(path).stem
    try:
        profile = pick_profile(cfg, (img.shape[1], img.shape[0]), forced_profile)
        seg = S.segment(img, cfg, profile)
    except S.SegmentationError as e:
        print("image %dx%d -> error: %s" % (img.shape[1], img.shape[0], e))
        try:
            partial = S._partial(img, cfg, profile)
        except Exception:
            partial = {}
        cv2.imwrite(str(out_dir / (stem + "_seg.png")), S.draw_overlay(img, partial, "error: %s" % e))
        return None
    res = MT.score_slices(S.cut_slices(seg), ref)
    dt = time.time() - t0
    print("image %dx%d, profile %s, piece counts %s, colour correction a/b %+.1f/%+.1f, %.1f s"
          % (img.shape[1], img.shape[0], profile, [c["piece_count_estimate"] for c in seg["columns"]],
             res["ab_offset"][0], res["ab_offset"][1], dt))
    print("cell  size(px)  | own: hist layout  comb | best tile    | best other   | margin | rot scale   dx     dy   | glare")
    for s, sl in zip(res["slices"], seg["slices"]):
        w, h = quad_size(sl["quad_px"])
        tr = s["own_transform"]
        flag = "" if s["best_tile"] == s["cell"] else "  <-- best tile is NOT its own"
        print("%3d  %4dx%-4d |      %.2f  %+.2f  %.2f | %d (%.2f)     | %d (%.2f)     | %+.2f  | %+3d  %.2f  %+.3f %+.3f | %4.1f%%%s%s"
              % (s["cell"], w, h, s["own_hist"], s["own_layout"], s["own_combined"], s["best_tile"], s["best_combined"],
                 s["best_other_tile"], s["best_other_combined"], s["margin"], tr["rotation_deg"], tr["scale"],
                 tr["shift_x_frac"], tr["shift_y_frac"], 100 * s["glare_frac"], " painted" if s["glare_removed"] else "",
                 flag))
    margins = [s["margin"] for s in res["slices"]]
    print("lowest own comb %.2f (cell %d), lowest margin %+.2f (cell %d)"
          % (min(s["own_combined"] for s in res["slices"]),
             min(res["slices"], key=lambda s: s["own_combined"])["cell"], min(margins), int(np.argmin(margins)) + 1))
    if kind.startswith("SELF-CHECK"):
        orientation_self_check(seg, ref)
    cv2.imwrite(str(out_dir / (stem + "_seg.png")), S.draw_overlay(img, seg))
    cv2.imwrite(str(out_dir / (stem + "_match.png")), match_sheet(seg, res, ref))
    print("debug: %s, %s" % ((out_dir / (stem + "_seg.png")).resolve(), (out_dir / (stem + "_match.png")).resolve()))
    return res


def orientation_self_check(seg, ref):
    """SELF-CHECK only: each slice turned 180 / 90 degrees IN MEMORY, scored against its own tile.
    Shows whether the layout score can tell orientation apart; the colour histogram cannot."""
    slices = S.cut_slices(seg)
    print("self-check, slice turned in memory vs its OWN tile (layout should drop, hist stays high):")
    for name, code in (("180 deg", cv2.ROTATE_180), ("90 deg", cv2.ROTATE_90_CLOCKWISE)):
        turned = [cv2.rotate(s, code) for s in slices]
        r = MT.score_slices(turned, ref)
        print("  %-7s own hist %s" % (name, " ".join("%.2f" % r["hist"][i, i] for i in range(9))))
        print("  %-7s own layout %s   own comb %s" % ("", " ".join("%+.2f" % r["layout"][i, i] for i in range(9)),
                                                 " ".join("%.2f" % r["combined"][i, i] for i in range(9))))


def main(argv=None):
    ap = argparse.ArgumentParser(description="Print matching scores for every test image.")
    ap.add_argument("--folder", default=str(TEST_DIR))
    ap.add_argument("--profile", default=None, help="region profile (default: chosen from the picture size)")
    ap.add_argument("--no-self-check", action="store_true", help="do not score the tile source photo")
    args = ap.parse_args(argv)
    cfg = S.load_config()
    try:
        src, meta = tile_source()
        ref = MT.Reference(MT.load_tiles(), cfg)
    except (FileNotFoundError, KeyError) as e:
        print("error: reference tiles not usable (%s): run python vision\\make_tiles.py" % e)
        return 1
    src_hash = sha1(src) if src.exists() else None
    print("Reference tiles: %s (from %s, confirmed by user: %s), %d variants per tile"
          % (MT.TILES_DIR, meta["source_image"], meta.get("confirmed_by_user", "NO"), ref.n_variants))
    folder = Path(args.folder)
    images = sorted(p for p in folder.iterdir() if p.suffix.lower() in IMAGE_EXT) if folder.exists() else []
    kinds = {p: kind_of(p, src_hash) for p in images}
    if not args.no_self_check and src.exists() and not any(k.startswith("SELF") for k in kinds.values()):
        score_one(src, cfg, ref, "SELF-CHECK (same photo the tiles were cut from - NOT evidence)", args.profile)
    for p in images:
        score_one(p, cfg, ref, kinds[p], args.profile)

    real = [p.name for p in images if kinds[p].startswith("real")]
    synth = [p.name for p in images if kinds[p].startswith("SYNTHETIC")]
    selfc = [p.name for p in images if kinds[p].startswith("SELF")] or ([src.name] if not args.no_self_check else [])
    print("\n=== Images in %s: %d" % (folder, len(images)))
    print("real photos (%d): %s" % (len(real), ", ".join(real) or "none"))
    print("synthetic  (%d): %s" % (len(synth), ", ".join(synth) or "none"))
    print("self-check (%d): %s  <- tiles were cut from it, its scores are NOT evidence" % (len(selfc), ", ".join(selfc) or "none"))
    if not real:
        print("No real test photos yet: nothing here is evidence that matching works on the machine.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
