r"""
puzzle_validator.py - step 6: the decision. valid / invalid / error from real camera frames.

Per attempt:
  1. take `frames` pictures (3 by default, 3-5 allowed) from the camera
  2. per picture: panel region -> brightness / sharpness check -> segmentation (step 2) -> scores of every slice
     against every tile (step 4). A picture that is too dark, too blurry or where a piece is not found is dropped.
  3. at least `min_good_frames` pictures must be left; per cell the MEDIAN of hist, layout and margin is used
     (one glare frame cannot decide)
  4. per cell: pass   = hist >= hist_min AND layout >= layout_min AND margin >= margin_min
                fail   = clearly below a threshold (more than the borderline band)
                borderline = within the band of a threshold, nothing clearly failing
  5. any fail -> invalid (wrong cells + a short reason each); all pass -> valid; otherwise borderline -> retry
Up to `max_retries` new attempts (inside time_budget_s, the Pico waits 15 s, the bridge 10 s); still borderline,
dark, blurry or pieces missing after that -> error. Never "valid" by default: missing thresholds / tiles / region,
an exception, or no picture all give "error".

Thresholds: vision_config.json "decision" -> "thresholds" names the section to use. Today that is
"provisional_synthetic" (from docs/TOLERANCES.md, SYNTHETIC pictures only): NOT VERIFIED on real photos, and every
result says so in its reason.

Run once (Windows, from pair-c-web-vision-main, venv active):
    python vision\puzzle_validator.py --image vision\test_images\synthetic_invalid_swap-in-column_2-5.jpg
    python vision\puzzle_validator.py --image a.jpg --image b.jpg --image c.jpg     # 3 frames of one attempt
    python vision\puzzle_validator.py --camera 0                                     # the laptop camera
    python vision\puzzle_validator.py --image a.jpg --markers     # moving camera: straighten with the 4 markers first
Moving camera: vision_config.json "rectify" -> "enabled" (or --markers / --no-markers) straightens every picture
with the 4 ArUco markers (vision/rectify.py) before the steps below; placement problems answer error.
"""
import argparse
import json
import sys
import time
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from vision import matching as MT  # noqa: E402
from vision import segmentation as S  # noqa: E402

REQUIRED = ("hist_min", "layout_min", "margin_min", "min_brightness", "min_sharpness")
SCALE = {"hist": 0.2, "layout": 0.4, "margin": 0.3}       # distance that counts as "fully confident"

_REF = {}


def load_config():
    return S.load_config()


def thresholds(cfg):
    """(thresholds dict, label). Raises ValueError if the chosen section is missing or incomplete."""
    name = ((cfg.get("decision") or {}).get("thresholds"))
    th = cfg.get(name) if name else None
    if not isinstance(th, dict):
        raise ValueError("no decision thresholds configured (vision_config.json decision -> thresholds)")
    missing = [k for k in REQUIRED if th.get(k) is None]
    if missing:
        raise ValueError("thresholds not chosen yet in '%s': %s" % (name, ", ".join(missing)))
    label = name + (" (NOT VERIFIED on real photos)" if th.get("verified") is not True else "")
    return th, label


def reference(cfg):
    """The prepared tiles, cached until a tile file changes."""
    key = tuple((p.name, p.stat().st_mtime) for p in sorted(MT.TILES_DIR.glob("tile_*.png")))
    if _REF.get("key") != key:
        _REF["ref"] = MT.Reference(MT.load_tiles(), cfg)
        _REF["key"] = key
    return _REF["ref"]


# ------------------------------------------------------------------ one picture
def analyse_frame(frame, cfg, ref, th, profile=None):
    """Measure one picture. Returns {"ok": bool, "problem": str, ...}. Decides nothing."""
    if frame is None or getattr(frame, "ndim", 0) != 3:
        return {"ok": False, "problem": "no usable camera picture"}
    try:
        prof = S.pick_profile(cfg, (frame.shape[1], frame.shape[0]), profile)
        prep = S.prepare(frame, cfg, prof)
        bright, sharp = S.quality(prep)
        out = {"ok": False, "profile": prof, "brightness": round(bright, 1), "sharpness": round(sharp, 1)}
        if bright < th["min_brightness"]:
            out["problem"] = "picture too dark (brightness %.0f < %.0f)" % (bright, th["min_brightness"])
            return out
        if sharp < th["min_sharpness"]:
            out["problem"] = "picture too blurry (sharpness %.1f < %.1f)" % (sharp, th["min_sharpness"])
            return out
        seg = S.segment(frame, cfg, prof, prepared=prep)
    except S.SegmentationError as e:
        return {"ok": False, "problem": str(e)}
    r = MT.score_slices(S.cut_slices(seg), ref)
    out.update(ok=True, problem=None, piece_counts=[c["piece_count_estimate"] for c in seg["columns"]],
               cells=[{"cell": s["cell"], "hist": s["own_hist"], "layout": s["own_layout"], "margin": s["margin"],
                       "best_tile": s["best_tile"], "best_other_tile": s["best_other_tile"],
                       "glare_frac": s["glare_frac"], "cut_uncertain": sl.get("cut_uncertain", False),
                       "height_frac": sl.get("height_frac")} for s, sl in zip(r["slices"], seg["slices"])],
               slice_size_px=[x["size_px"] for x in seg["slices"]])
    return out


# ------------------------------------------------------------------ combine + classify
def combine(analyses):
    """Median of every score over the good pictures; best tile = most frequent."""
    good = [a for a in analyses if a.get("ok")]
    cells = []
    for i in range(9):
        vals = [a["cells"][i] for a in good]
        tiles = [v["best_tile"] for v in vals]
        others = [v["best_other_tile"] for v in vals]
        cells.append({"cell": i + 1,
                      "hist": float(np.median([v["hist"] for v in vals])),
                      "layout": float(np.median([v["layout"] for v in vals])),
                      "margin": float(np.median([v["margin"] for v in vals])),
                      "best_tile": max(set(tiles), key=tiles.count),
                      "best_other_tile": max(set(others), key=others.count),
                      "cut_uncertain": sum(bool(v.get("cut_uncertain")) for v in vals) * 2 > len(vals)})
    return cells


def classify(cell, th):
    """pass / fail / borderline for one cell, with a confidence 0..1 and a short reason."""
    band = th.get("borderline_band") or {}
    checks = (("hist", cell["hist"], th["hist_min"]), ("layout", cell["layout"], th["layout_min"]),
              ("margin", cell["margin"], th["margin_min"]))
    fails, borders, dist = [], [], []
    for name, x, t in checks:
        b = float(band.get(name, 0.0))
        if x < t - b:
            fails.append(name)
        elif abs(x - t) <= b:
            borders.append(name)
        dist.append(min(1.0, abs(x - t) / SCALE[name]))
    if fails and cell.get("cut_uncertain") and cell["margin"] >= th["margin_min"]:
        # the cut of this slice is uncertain (height far from one card height) AND its own tile is still the best
        # match: the low score may come from the cut, not from the card -> not trusted (retry, then error).
        # If another tile matches better (margin below the threshold), the card is wrong whatever the cut: invalid
        status, conf = "borderline", 0.0
        reason = "cut uncertain (slice height off by more than the seam limit): %s fails (hist %.2f layout %+.2f " \
                 "margin %+.2f)" % ("/".join(fails), cell["hist"], cell["layout"], cell["margin"])
    elif fails:
        status = "fail"
        conf = max(min(1.0, abs(dict((n, x - t) for n, x, t in checks)[f]) / SCALE[f]) for f in fails)
        if "margin" in fails:
            reason = "tile %d matches better (margin %+.2f)" % (cell["best_other_tile"], cell["margin"])
        elif "layout" in fails:
            reason = "layout %+.2f < %+.2f: wrong piece or turned" % (cell["layout"], th["layout_min"])
        else:
            reason = "colours differ (hist %.2f < %.2f)" % (cell["hist"], th["hist_min"])
    elif borders:
        status, conf = "borderline", 0.0
        reason = "borderline %s (hist %.2f layout %+.2f margin %+.2f)" % ("/".join(borders), cell["hist"],
                                                                         cell["layout"], cell["margin"])
    else:
        status, conf = "pass", min(dist)
        reason = "matches (hist %.2f layout %+.2f margin %+.2f)" % (cell["hist"], cell["layout"], cell["margin"])
    return dict(cell, status=status, confidence=round(conf, 2), reason=reason)


def _plain(obj):
    """JSON-safe copy (numpy numbers -> Python numbers), so the backend log never drops a record."""
    return json.loads(json.dumps(obj, default=lambda o: o.item() if hasattr(o, "item") else
                                 (o.tolist() if hasattr(o, "tolist") else str(o))))


def decide_attempt(frames, cfg, ref, th, label, profile=None):
    """One attempt on a list of pictures. Returns (result dict, retry?)."""
    out, retry = _decide_attempt(frames, cfg, ref, th, label, profile)
    deg = ((out.get("analysis") or {}).get("rectify") or {}).get("degraded")
    if deg:   # one marker missing (e.g. hidden by the carriage): the answer says so
        out["degraded"] = deg
        out["reason"] = "%s [DEGRADED: %s]" % (out["reason"], deg)
    return _plain(out), retry


def _decide_attempt(frames, cfg, ref, th, label, profile=None):
    n_frames = len(frames)
    rinfo = None
    if (cfg.get("rectify") or {}).get("enabled"):
        # moving camera: straighten every picture with the 4 markers first (the exact-size rule is checked on the
        # RAW picture inside rectify_frames), then the normal pipeline runs on the reference geometry
        from vision import rectify as R
        need = max(1, min(int(th.get("min_good_frames", 2)), n_frames))
        try:
            frames, rinfo = R.rectify_frames(frames, cfg, profile, need)
        except R.RectifyError as e:
            return {"result": "error", "reason": "camera placement: %s" % e, "wrong_cells": [], "cells": [],
                    "frames": n_frames, "frames_used": 0, "thresholds": label,
                    "analysis": {"rectify": e.info, "frames": []}}, True
        profile = cfg["rectify"].get("profile", "camera")
    analyses = [analyse_frame(f, cfg, ref, th, profile) for f in frames]
    good = [a for a in analyses if a.get("ok")]
    problems = [a["problem"] for a in analyses if not a.get("ok")]
    base = {"wrong_cells": [], "cells": [], "frames": n_frames, "frames_used": len(good),
            "thresholds": label, "analysis": {"frames": analyses}}
    if rinfo is not None:
        base["analysis"]["rectify"] = rinfo
    if len(good) < max(1, min(int(th.get("min_good_frames", 2)), len(frames))):
        reason = max(set(problems), key=problems.count) if problems else "no usable picture"
        return dict(base, result="error", reason=reason), True
    cells = [classify(c, th) for c in combine(good)]
    base["cells"] = cells
    wrong = [c for c in cells if c["status"] == "fail"]
    unsure = [c for c in cells if c["status"] == "borderline"]
    if wrong:
        reason = "wrong cells: " + "; ".join("%d (%s)" % (c["cell"], c["reason"]) for c in wrong)
        if unsure:
            reason += "; also unsure: %s" % ", ".join(str(c["cell"]) for c in unsure)
        return dict(base, result="invalid", reason=reason + " [%s]" % label,
                    wrong_cells=[c["cell"] for c in wrong]), False
    if unsure:
        return dict(base, result="error", reason="borderline cells: " + "; ".join(
            "%d (%s)" % (c["cell"], c["reason"]) for c in unsure)), True
    return dict(base, result="valid", reason="all 9 cells match their tiles (lowest layout %+.2f) [%s]"
                % (min(c["layout"] for c in cells), label)), False


def validate(grab, cfg=None, profile=None, clock=time.monotonic):
    """grab(n) -> list of n pictures. Attempts until valid / invalid, or error after the retries / time budget."""
    try:
        cfg = cfg or load_config()
        th, label = thresholds(cfg)
        ref = reference(cfg)
    except Exception as e:
        return {"result": "error", "reason": "validator not ready: %s" % e, "wrong_cells": []}
    n = int(min(5, max(3, th.get("frames", 3))))
    retries = int(th.get("max_retries", 3))
    budget = float(th.get("time_budget_s", 8.0))
    start = clock()
    out = None
    for attempt in range(1 + retries):
        try:
            frames = grab(n)
        except Exception as e:
            out, retry = {"result": "error", "reason": "camera: %s" % e, "wrong_cells": []}, True
        else:
            out, retry = decide_attempt(frames, cfg, ref, th, label, profile)
        out["attempts"] = attempt + 1
        if not retry:
            return out
        if clock() - start >= budget:
            break
    out = dict(out)
    out["result"] = "error"
    out["wrong_cells"] = []
    out["reason"] = "%s (after %d attempt%s)" % (out["reason"], out["attempts"], "" if out["attempts"] == 1 else "s")
    return out


def validate_frames(frames, cfg=None, profile=None):
    """Check pictures that were already taken (tests, CLI). No retries: there are no new pictures to take."""
    try:
        cfg = cfg or load_config()
        th, _ = thresholds(cfg)
    except Exception as e:
        return {"result": "error", "reason": "validator not ready: %s" % e, "wrong_cells": []}
    cfg2 = json.loads(json.dumps(cfg))
    sec = cfg2[cfg["decision"]["thresholds"]]
    sec["max_retries"] = 0
    sec["min_good_frames"] = min(int(th.get("min_good_frames", 2)), max(1, len(frames)))
    return validate(lambda n: list(frames), cfg2, profile)


def validate_from_camera(camera_index=0, warmup=30, cfg=None, width=None, height=None, gap_frames=3):
    """Open the camera once, take `frames` FRESH pictures per attempt (a few frames apart). Returns (result, frame)."""
    cfg = cfg or load_config()
    try:
        th, _ = thresholds(cfg)
    except Exception as e:
        return {"result": "error", "reason": "validator not ready: %s" % e, "wrong_cells": []}, None
    if th.get("verified") is not True:
        return {"result": "error", "reason": "camera thresholds require real-photo validation", "wrong_cells": []}, None
    from vision.camera import CameraError, open_camera, read_frame
    last = {}
    try:
        cap = open_camera(camera_index, width, height)
    except CameraError as e:
        return {"result": "error", "reason": "camera: %s" % e, "wrong_cells": []}, None
    try:
        read_frame(cap, warmup)

        def grab(n):
            pics = [read_frame(cap, gap_frames) for _ in range(n)]
            last["frame"] = pics[-1]
            return pics
        out = validate(grab, cfg)
    except CameraError as e:
        out = {"result": "error", "reason": "camera: %s" % e, "wrong_cells": []}
    finally:
        cap.release()
    return out, last.get("frame")


def print_result(out):
    print("RESULT: %s" % out["result"].upper())
    print("reason: %s" % out.get("reason"))
    if out.get("wrong_cells"):
        print("wrong cells: %s" % ", ".join(map(str, out["wrong_cells"])))
    if out.get("cells"):
        print("cell status      conf  hist  layout margin best  reason")
        for c in out["cells"]:
            print("%3d  %-10s  %.2f  %.2f  %+.2f  %+.2f   %d    %s" % (c["cell"], c["status"], c["confidence"], c["hist"],
                                                                     c["layout"], c["margin"], c["best_tile"], c["reason"]))
    print("frames used %s of %s, attempts %s, thresholds: %s" % (out.get("frames_used"), out.get("frames"),
                                                                 out.get("attempts"), out.get("thresholds")))


def main(argv=None):
    import cv2
    ap = argparse.ArgumentParser(description="Run the full puzzle check once (step 6 decision).")
    ap.add_argument("--image", action="append", help="picture file (repeat for several frames of one attempt)")
    ap.add_argument("--camera", type=int, default=None, help="use this camera instead of files")
    ap.add_argument("--warmup", type=int, default=30)
    ap.add_argument("--width", type=int, default=None)
    ap.add_argument("--height", type=int, default=None)
    ap.add_argument("--profile", default=None, help="region profile (default: chosen from the picture size)")
    ap.add_argument("--json", action="store_true", help="also print the full result as JSON")
    mk = ap.add_mutually_exclusive_group()
    mk.add_argument("--markers", dest="markers", action="store_true", default=None,
                    help="straighten with the 4 markers first (moving camera), whatever vision_config.json says")
    mk.add_argument("--no-markers", dest="markers", action="store_false", help="use the clicked region only")
    args = ap.parse_args(argv)
    cfg = load_config()
    if args.markers is not None:
        cfg.setdefault("rectify", {})["enabled"] = args.markers
    if args.camera is not None:
        out, _ = validate_from_camera(args.camera, args.warmup, cfg=cfg, width=args.width, height=args.height)
    elif args.image:
        frames = [cv2.imread(p) for p in args.image]
        for p, f in zip(args.image, frames):
            if f is None:
                print("error: cannot open %s" % p)
                return 2
        out = validate_frames(frames, cfg, profile=args.profile)
    else:
        ap.error("give --image (one or more) or --camera")
    print_result(out)
    if args.json:
        print(json.dumps({k: v for k, v in out.items() if k != "analysis"}, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
