r"""
puzzle_validator.py - the decision: valid / invalid / error from real camera frames. The measuring is in cards.py.

Per attempt:
  1. take `frames` pictures (3 by default, 3-5 allowed). Too dark -> the picture is dropped
  2. every picture is looked at TWICE: as it is, and flipped left-right (a camera program may mirror the picture).
     The 3x3 grid is found, every cell gets: own = how well its own card fits (0..1, counted for the visible part
     only), visible = share of the card that is not burnt out by glare, other = the best OTHER card / turned card
  3. per cell the MEDIAN over the pictures decides:
       pass       own >= pass_min, better than every other card by margin, at least visible_min visible
       wrong      another card (or a turned card) clearly fits, or nothing of the own card is there although the spot
                  is clearly visible and free of glare (empty slot, foreign card)
       uncertain  everything else: hidden by glare, washed out, outside the picture
  4. all 9 pass -> valid. Any wrong cell -> invalid (with the wrong cells). Otherwise -> retry, then error.
     No card recognised at all (empty board, black picture, camera pointing elsewhere) -> error.
     Reflection is normal: it only costs visible area, it is never a reason for "invalid"
  5. the orientation in which the cards are recognised counts; the result says "mirrored": true / false. A puzzle
     BUILT in mirror order fits in neither orientation -> invalid. Both orientations valid -> error (impossible)
Up to `max_retries` new attempts (inside time_budget_s; the Pico waits 15 s, the bridge 10 s). Never "valid" by
default: missing thresholds / tiles / region, an exception, or no picture all give "error".

Thresholds: vision_config.json "decision" -> "thresholds" names the section to use ("provisional_cards", chosen on
SYNTHETIC pictures, docs/TOLERANCES.md): NOT VERIFIED on real photos, and every result says so in its reason.

Run once (Windows, from pair-c-web-vision-main, venv active):
    python vision\\puzzle_validator.py --image vision\\reference\\machine_correct_hw_01.jpg
    python vision\\puzzle_validator.py --image a.jpg --image b.jpg --image c.jpg     # 3 frames of one attempt
    python vision\\puzzle_validator.py --camera 0                                     # the laptop camera
    python vision\\puzzle_validator.py --image a.jpg --profile camera_laptop_old      # an archived region
The 4-marker straightening (vision_config.json "rectify", --markers) is switched off: idea dropped, code kept.
"""
import argparse
import json
import sys
import time
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import vision  # noqa: E402,F401  (sets the camera variables: must come before cv2)
import cv2  # noqa: E402
from vision import cards as C  # noqa: E402
from vision import segmentation as S  # noqa: E402

REQUIRED = ("pass_min", "margin_min", "visible_min", "other_min", "absent_max", "absent_visible_min", "absent_dark_max",
            "absent_unsure_max", "absent_clipped_max", "min_identified", "fit_min", "min_brightness")
VIEWS = ("normal", "mirrored")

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


def reference(cfg=None):
    """The prepared tiles, cached until a tile file changes."""
    key = tuple((p.name, p.stat().st_mtime) for p in sorted(C.TILES_DIR.glob("tile_*.png")))
    if _REF.get("key") != key:
        _REF["ref"] = C.Model(C.load_tiles())
        _REF["key"] = key
    return _REF["ref"]


def region_of(cfg, name):
    reg = (cfg.get("regions") or {}).get(name) or (cfg.get("archived_regions") or {}).get(name)
    if not reg:
        raise S.SegmentationError("no region profile %r" % name)
    return reg


# ------------------------------------------------------------------ one picture
def analyse_frame(frame, cfg, ref, th, profile=None):
    """Measure one picture in both orientations. Returns {"ok": bool, "problem": str, "views": {...}}. Decides nothing."""
    if frame is None or getattr(frame, "ndim", 0) != 3 or frame.shape[2] != 3:
        return {"ok": False, "problem": "no usable camera picture"}
    try:
        if profile in (cfg.get("archived_regions") or {}) and profile not in (cfg.get("regions") or {}):
            prof = profile
        else:
            prof = S.pick_profile(cfg, (frame.shape[1], frame.shape[0]), profile)
        region = region_of(cfg, prof)
        geo = C.Geometry(region)
    except (S.SegmentationError, C.CardError) as e:
        return {"ok": False, "problem": str(e)}
    half = C.half_size(frame)
    bright = float(half.mean())
    sharp = float(cv2.Laplacian(cv2.cvtColor(half, cv2.COLOR_BGR2GRAY), cv2.CV_32F).std())
    out = {"ok": False, "profile": prof, "brightness": round(bright, 1), "sharpness": round(sharp, 1)}
    if bright < th["min_brightness"]:
        out["problem"] = "picture too dark (brightness %.0f < %.0f)" % (bright, th["min_brightness"])
        return out
    looks = [C.look(h, ref, geo) for h in (half, cv2.flip(half, 1))]
    fits = [x["place"]["fit"] for x in looks]
    out.update(ok=True, problem=None, views={})
    for name, x, fit in zip(VIEWS, looks, fits):
        # the better orientation is always examined; the other one only if cards seem to be there at all
        cells = None
        if fit == max(fits) or fit >= th["fit_min"]:
            cells = [_cell(c) for c in C.examine(x, ref, geo, frame.shape[1], frame.shape[0])]
        out["views"][name] = dict(x["place"], cells=cells)
    return out


def _cell(c):
    """The numbers of one cell that the decision needs. Evidence = score x sqrt(visible share): a good match on a
    small visible rest is worth less."""
    out = {"cell": c["cell"], "in_picture": c["in_picture"], "own": 0.0, "visible": 0.0, "other": 0.0, "other_tile": None,
           "other_turn": 0, "dark": 255.0, "clipped": round(c["clipped"], 3), "quad_px": [[round(float(a), 1) for a in p] for p in c["quad_px"]]}
    if c["cands"]:
        ev = [max(0.0, k["score"]) * min(1.0, max(0.0, k["visible"])) ** 0.5 for k in c["cands"]]
        j = 1 + int(np.argmax(ev[1:]))
        out.update(own=round(ev[0], 3), visible=round(min(1.0, c["cands"][0]["visible"]), 3), other=round(ev[j], 3),
                   other_tile=c["cands"][j]["tile"], other_turn=c["cands"][j]["turn"], dark=round(c["dark"], 1))
    return out


# ------------------------------------------------------------------ combine + classify
def combine(views):
    """Median of every number over the pictures (one glare picture cannot decide); most frequent other card."""
    cells = []
    for i in range(9):
        v = [x["cells"][i] for x in views]
        names = [(c["other_tile"], c["other_turn"]) for c in v]
        tile, turn = max(set(names), key=lambda n: (names.count(n), str(n)))
        med = {k: round(float(np.median([c[k] for c in v])), 3) for k in ("own", "visible", "dark", "clipped")}
        same = [c["other"] if (c["other_tile"], c["other_turn"]) == (tile, turn) else 0.0 for c in v]
        cells.append(dict(med, cell=i + 1, other=round(float(np.median([c["other"] for c in v])), 3),
                          other_same=round(float(np.median(same)), 3), other_tile=tile, other_turn=turn,
                          in_picture=sum(c["in_picture"] for c in v) * 2 > len(v), quad_px=v[-1]["quad_px"]))
    return cells


def pass_min(th, cell):
    return float((th.get("pass_by_cell") or {}).get(str(cell), th["pass_min"]))


def classify(cells, th):
    """Status of the 9 cells of one orientation: pass / wrong / uncertain, with a confidence 0..1 and a reason."""
    out = []
    for c in cells:
        need = pass_min(th, c["cell"])
        seen = c["in_picture"] and c["visible"] >= th["visible_min"]
        if seen and c["own"] >= need and c["own"] - c["other"] >= th["margin_min"]:
            st, conf, why = "pass", (c["own"] - need) / 0.3, "matches (%.2f, %.0f%% visible)" % (c["own"], 100 * c["visible"])
        elif c["in_picture"] and c["other_same"] >= th["other_min"] and c["other_same"] - c["own"] >= th["margin_min"]:
            st, conf = "wrong", (c["other_same"] - c["own"]) / 0.5
            why = "card %d is turned by %d degrees" % (c["cell"], c["other_turn"]) if c["other_tile"] == c["cell"] else \
                "card %d is here%s" % (c["other_tile"], " (turned)" if c["other_turn"] else "")
        else:
            st, conf = "uncertain", 0.0
            why = "outside the picture" if not c["in_picture"] else \
                "only %.0f%% visible (glare)" % (100 * c["visible"]) if c["visible"] < th["visible_min"] else \
                "glare or plain white over %.0f%% of the cell" % (100 * c["clipped"]) if c["clipped"] > th["absent_clipped_max"] else \
                "not clear enough (%.2f < %.2f, %.0f%% visible)" % (c["own"], need, 100 * c["visible"])
        out.append(dict(c, status=st, confidence=round(min(1.0, max(0.0, conf)), 2), reason=why))
    known = sum(c["status"] != "uncertain" for c in out)
    if known >= th["min_identified"]:                    # the grid is surely in the right place: an empty / foreign spot counts
        for c in out:
            if c["status"] == "uncertain" and c["in_picture"] and c["own"] <= th["absent_max"] \
                    and c["visible"] >= th["absent_visible_min"] and c["dark"] <= th["absent_dark_max"] \
                    and c["clipped"] <= th["absent_clipped_max"]:
                c.update(status="wrong", absent=True, confidence=round(1 - c["own"] / max(1e-6, pass_min(th, c["cell"])), 2),
                         reason="its card is not there: empty or a foreign card")
    return out, known


def _moved_as_block(cells, th):
    """True if every recognised card stands the same number of cells off: the grid, not the puzzle, is displaced."""
    off = {((c["other_tile"] - 1) // 3 - (c["cell"] - 1) // 3, (c["other_tile"] - 1) % 3 - (c["cell"] - 1) % 3)
           for c in cells if c["status"] == "wrong" and c["other_same"] >= th["other_min"] and c["other_turn"] == 0 and c["other_tile"] != c["cell"]}
    return len(off) == 1 and not any(c["status"] == "pass" for c in cells)


def decide_view(views, th):
    """One orientation over all pictures: (result, cells, known cards, reason)."""
    views = [v for v in views if v.get("cells")]
    if not views:
        return None
    cells, known = classify(combine(views), th)
    wrong = [c for c in cells if c["status"] == "wrong"]
    unsure = [c for c in cells if c["status"] == "uncertain"]
    say = lambda cs: "; ".join("%d (%s)" % (c["cell"], c["reason"]) for c in cs)  # noqa: E731
    if known < th["min_identified"]:
        res, why = "error", "no card recognised: empty board, or the camera does not see the cards at the expected size" \
            if known == 0 else "only %d card%s recognised: cannot be trusted" % (known, "" if known == 1 else "s")
    elif _moved_as_block(cells, th):
        res, why = "error", "the cards stand one cell off as a block: put the camera back in front of the panel"
    elif wrong and all(c.get("absent") for c in wrong) and len(unsure) > th["absent_unsure_max"]:
        res, why = "error", "too much is hidden to tell: not sure about cells " + ", ".join(str(c["cell"]) for c in unsure + wrong)
    elif wrong:
        res, why = "invalid", "wrong cells: " + say(wrong) + ("; also unsure: %s" % ", ".join(
            str(c["cell"]) for c in unsure) if unsure else "")
    elif unsure:
        res, why = "error", "not sure about cells: " + say(unsure)
    else:
        res, why = "valid", "all 9 cells match their cards (lowest %.2f)" % min(c["own"] for c in cells)
    return {"result": res, "cells": cells, "known": known, "reason": why, "fit": float(np.median([v["fit"] for v in views]))}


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
    return decide_analyses([analyse_frame(f, cfg, ref, th, profile) for f in frames], th, label, rinfo)


def decide_analyses(analyses, th, label, rinfo=None):
    """The decision on pictures that are already measured (analyse_frame): one attempt, or the live window of
    backend/camera_watch.py. Returns (result dict, retry?)."""
    n_frames = len(analyses)
    good = [a for a in analyses if a.get("ok")]
    problems = [a["problem"] for a in analyses if not a.get("ok")]
    base = {"wrong_cells": [], "cells": [], "mirrored": None, "frames": n_frames, "frames_used": len(good),
            "thresholds": label, "analysis": {"frames": analyses}}
    if rinfo is not None:
        base["analysis"]["rectify"] = rinfo
    if len(good) < max(1, min(int(th.get("min_good_frames", 2)), n_frames)):
        reason = max(set(problems), key=problems.count) if problems else "no usable picture"
        return dict(base, result="error", reason=reason), True
    seen = {n: decide_view([a["views"][n] for a in good], th) for n in VIEWS}
    both = [n for n in VIEWS if seen[n] and seen[n]["result"] == "valid"]
    if len(both) == 2:
        return dict(base, result="error", reason="the picture fits normal AND mirrored: impossible, not trusted"), True
    name = both[0] if both else max((n for n in VIEWS if seen[n]), key=lambda n: (seen[n]["known"], seen[n]["fit"]))
    v = seen[name]
    res = dict(base, result=v["result"], cells=v["cells"], recognised=v["known"],
               mirrored=(name == "mirrored") if v["known"] >= th["min_identified"] else None,
               reason=v["reason"] + (" [picture is mirrored]" if name == "mirrored" and v["known"] else "") +
               ("" if v["result"] == "error" else " [%s]" % label))
    if v["result"] == "invalid":
        res["wrong_cells"] = [c["cell"] for c in v["cells"] if c["status"] == "wrong"]
    return res, v["result"] == "error"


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


def not_verified():
    """The guard: the machine never gets an answer from thresholds that were not confirmed on real photos."""
    return {"result": "error", "reason": "camera thresholds require real-photo validation", "wrong_cells": []}


def validate_from_camera(camera_index=0, warmup=30, cfg=None, width=None, height=None, gap_frames=3):
    """Open the camera once, take `frames` FRESH pictures per attempt (a few frames apart). Returns (result, frame)."""
    cfg = cfg or load_config()
    try:
        th, _ = thresholds(cfg)
    except Exception as e:
        return {"result": "error", "reason": "validator not ready: %s" % e, "wrong_cells": []}, None
    if th.get("verified") is not True:
        return not_verified(), None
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
        print("mirrored picture: %s" % {True: "yes", False: "no"}.get(out.get("mirrored"), "unknown"))
        print("cell status     conf  own  visible  best other  reason")
        for c in out["cells"]:
            print("%3d  %-9s  %.2f  %.2f  %4.0f%%    %s %.2f      %s" % (
                c["cell"], c["status"], c["confidence"], c["own"], 100 * c["visible"], c["other_tile"], c["other"], c["reason"]))
    print("frames used %s of %s, attempts %s, thresholds: %s" % (out.get("frames_used"), out.get("frames"),
                                                                 out.get("attempts"), out.get("thresholds")))


def main(argv=None):
    ap = argparse.ArgumentParser(description="Run the full puzzle check once.")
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
