r"""
tolerance_report.py - step 5: how much physical / camera variation the matching survives. SYNTHETIC ONLY.

    python vision\tolerance_report.py                    # 1920x1080 (the laptop camera profile), writes docs\TOLERANCES.md
    python vision\tolerance_report.py --no-doc           # print only

For every perturbation of the design-target list (vision/synth.py TARGETS), one at a time (both directions where
there are two) and all together (3 random mixes), at 50%, 100% and 150% of the target, it renders:
    the CORRECT puzzle and the WRONG pictures of vision/synth.py WRONG_SET (swaps, 180/90 degree turns, blank and
    foreign cards)
with the SAME perturbation, runs segmentation + matching, and records
    correct picture: the LOWEST own-tile hist and layout (and margin) of its 9 slices
    wrong pictures : the HIGHEST hist and layout (and margin) of any WRONG slice against the tile of its position
A pair of thresholds (hist >= Th AND layout >= Tl) that accepts every correct slice and rejects every wrong one
exists when each wrong slice is below the correct minimum in hist OR in layout ("gap").

Everything here is SYNTHETIC: pictures re-drawn from the photo the tiles were cut from. It is NOT evidence for the
real machine; real thresholds come only from real photos (step 6).
"""
import argparse
import os
import sys
import time
from datetime import date
from multiprocessing import Pool
from pathlib import Path

import cv2
import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from vision import matching as MT  # noqa: E402
from vision import segmentation as S  # noqa: E402
from vision import synth as Y  # noqa: E402

VISION_DIR = Path(__file__).resolve().parent
SOURCE = VISION_DIR / "reference" / "machine_correct_new_01.jpg"
TILES_DIR = VISION_DIR / "reference" / "tiles"
PROFILE = "camera"
DOC = VISION_DIR.parent / "docs" / "TOLERANCES.md"
LEVELS = (0.5, 1.0, 1.5)
UNSIGNED = {"blur_frac", "noise", "glare_area", "reflection"}
ARRANGEMENTS = [("correct", Y.correct(), [])] + [(n, a, c) for n, a, c, _ in Y.WRONG_SET]

_W = {}


def _init(size):
    cfg = S.load_config()
    _W["cfg"] = cfg
    _W["scene"] = Y.build_scene(cv2.imread(str(SOURCE)), cfg, PROFILE, pieces_dir=TILES_DIR)
    _W["ref"] = MT.Reference(MT.load_tiles(), cfg)
    _W["size"] = size


def conditions():
    out = [("none", 0.0, 1, 0)]
    for lvl in LEVELS:
        for name in Y.TARGETS:
            for sign in ((1,) if name in UNSIGNED else (1, -1)):
                out.append((name, lvl, sign, 0))
        for seed in (1, 2, 3):
            out.append(("combined", lvl, 1, seed))
    return out


def _job(args):
    cond, k = args
    name, lvl, sign, seed = cond
    arr_name, arr, wrong = ARRANGEMENTS[k]
    pert = {} if name == "none" else Y.perturbation(name, lvl, sign, seed)
    img = Y.render(_W["scene"], arr, pert, _W["size"], seed=seed)
    try:
        seg = S.segment(img, _W["cfg"], PROFILE)
    except S.SegmentationError as e:
        return cond, k, {"error": str(e)}
    r = MT.score_slices(S.cut_slices(seg), _W["ref"])
    sl = r["slices"]
    return cond, k, {
        "own": [(s["own_hist"], s["own_layout"], s["margin"]) for s in sl],
        "wrong": [(sl[c - 1]["own_hist"], sl[c - 1]["own_layout"], sl[c - 1]["margin"]) for c in wrong],
        "size": [tuple(x["size_px"]) for x in seg["slices"]],
    }


def run(size, workers):
    conds = conditions()
    jobs = [(c, k) for c in conds for k in range(len(ARRANGEMENTS))]
    t0 = time.time()
    with Pool(workers, initializer=_init, initargs=(size,)) as pool:
        results = pool.map(_job, jobs, chunksize=4)
    res = {}
    for cond, k, out in results:
        res.setdefault(cond, {})[k] = out
    return conds, res, time.time() - t0


# ------------------------------------------------------------------ analysis
def summarise(res_c):
    """One condition: correct minima, wrong maxima, error counts."""
    corr = res_c[0]
    s = {"correct_error": corr.get("error")}
    if "own" in corr:
        own = np.array(corr["own"])
        s.update(c_hist=own[:, 0].min(), c_layout=own[:, 1].min(), c_margin=own[:, 2].min())
    wrong = [w for k, o in res_c.items() if k > 0 and "wrong" in o for w in o["wrong"]]
    s["wrong_errors"] = sum(1 for k, o in res_c.items() if k > 0 and "error" in o)
    if wrong:
        w = np.array(wrong)
        s.update(w_hist=w[:, 0].max(), w_layout=w[:, 1].max(), w_margin=w[:, 2].max(), wrong_slices=w)
    return s


def gap_at(summaries):
    """Pooled over conditions: correct minima vs every wrong slice. Returns dict."""
    ch = min(s["c_hist"] for s in summaries if "c_hist" in s)
    cl = min(s["c_layout"] for s in summaries if "c_layout" in s)
    cm = min(s["c_margin"] for s in summaries if "c_margin" in s)
    w = np.vstack([s["wrong_slices"] for s in summaries if "wrong_slices" in s])
    passes_both = (w[:, 0] >= ch) & (w[:, 1] >= cl)
    return {"c_hist": ch, "c_layout": cl, "c_margin": cm, "w_hist": w[:, 0].max(), "w_layout": w[:, 1].max(),
            "w_margin": w[:, 2].max(), "n_wrong": len(w), "n_inside": int(passes_both.sum()),
            "gap": not passes_both.any(), "layout_alone": w[:, 1].max() < cl, "hist_alone": w[:, 0].max() < ch,
            "correct_errors": sum(1 for s in summaries if s.get("correct_error")), "n": len(summaries)}


def verdicts(res_c, th):
    """Candidate SYNTHETIC verdict for the correct picture and how many wrong pictures would be accepted."""
    corr = res_c[0]
    v = "ERROR" if "error" in corr else ("VALID" if picture_accepted(corr, th) else "not valid")
    accepted = sum(1 for k, o in res_c.items() if k > 0 and picture_accepted(o, th))
    return v, accepted


def picture_accepted(o, th):
    return "own" in o and all(h >= th["hist"] and l >= th["layout"] and m >= th["margin"] for h, l, m in o["own"])


def tradeoff(conds, res, hist_th, margin_th, grid=np.round(np.arange(0.20, 0.81, 0.05), 2)):
    """For each layout threshold: per level, correct pictures accepted and wrong pictures accepted."""
    rows = []
    for tl in grid:
        th = {"hist": hist_th, "layout": float(tl), "margin": margin_th}
        row = {"layout": float(tl)}
        for lvl in (0.0,) + LEVELS:
            cs = [c for c in conds if c[1] == lvl]
            ok = sum(1 for c in cs if picture_accepted(res[c][0], th))
            bad = sum(1 for c in cs for k, o in res[c].items() if k > 0 and picture_accepted(o, th))
            row[lvl] = (ok, len(cs), bad, len(cs) * (len(ARRANGEMENTS) - 1))
        rows.append(row)
    return rows


def candidate_thresholds(conds, res, sums):
    """SYNTHETIC candidates, safest first: a wrong picture must never be accepted, at ANY level (even 150%).
    hist  = second guard: lowest correct hist over the single-factor conditions up to 100%, minus 0.05
    margin = 0: the own tile must at least win
    layout = smallest value on a 0.05 grid with zero wrong pictures accepted at every level, plus 0.05 safety"""
    single = [c for c in conds if c[0] not in ("combined",) and c[1] <= 1.0 and "c_hist" in sums[c]]
    hist_th = round(float(min(sums[c]["c_hist"] for c in single)) - 0.05, 2)
    margin_th = 0.0
    rows = tradeoff(conds, res, hist_th, margin_th)
    safe = [r["layout"] for r in rows if all(r[l][2] == 0 for l in (0.0,) + LEVELS)]
    layout_th = round(min(safe) + 0.05, 2) if safe else None
    return {"hist": hist_th, "layout": layout_th, "margin": margin_th}, rows


def fmt_cond(c):
    name, lvl, sign, seed = c
    if name == "none":
        return "none (re-drawn, no change)"
    tgt = Y.TARGETS.get(name)
    if name == "combined":
        return "combined mix %d" % seed
    sg = "" if name in UNSIGNED else ("+" if sign > 0 else "-")
    return "%s %s%.3g" % (name, sg, lvl * tgt)


def report(conds, res, size, secs):
    L = []
    p = L.append
    p("# Vision tolerances - SYNTHETIC (not evidence for the real machine)")
    p("")
    p("Made by `python vision\\tolerance_report.py` on %s. Pictures: re-drawn from `vision/reference/machine_correct_new_01.jpg` "
      "(PROVISIONAL reference, profile camera) with the cards taken from the reference tiles (tiles 4-9 repainted where the "
      "photo has a reflection), perturbed in software, %dx%d. %d pictures in %.0f s." % (date.today().isoformat(), size[0], size[1],
                                                       len(conds) * len(ARRANGEMENTS), secs))
    p("**SYNTHETIC: this shows what the code tolerates on computer-made pictures. It is NOT proof on the real machine,** "
      "and the candidate thresholds below are NOT written to vision_config.json (step 6 takes thresholds only from real photos).")
    p("")
    p("Scores (vision/matching.py): `hist` colour histogram 0..1, `layout` 12x20 Lab grid correlation -1..1, "
      "`margin` = own combined - best other tile. Correct = lowest of the 9 slices of the correct picture. "
      "Wrong = highest of the wrong slices (vs the tile of their position) over the 14 wrong pictures "
      "(%d wrong pictures: swaps, 180 / 90 deg turns, blank and foreign cards)." % (len(ARRANGEMENTS) - 1))
    p("")
    p("Design targets at 100%%: %s." % ", ".join("%s %s" % (k, v) for k, v in Y.TARGETS.items()))
    p("")
    by_level = {}
    for c in conds:
        by_level.setdefault(c[1], []).append(c)
    sums = {c: summarise(res[c]) for c in conds}
    gaps = {lvl: gap_at([sums[c] for c in cs]) for lvl, cs in by_level.items()}
    p("## 1. Gap per level (all conditions of the level pooled)")
    p("")
    p("| level | correct: min hist | min layout | min margin | wrong: max hist | max layout | max margin | wrong slices inside the correct box | gap? | layout alone? | correct picture errors |")
    p("|---|---|---|---|---|---|---|---|---|---|---|")
    for lvl in sorted(by_level):
        g = gaps[lvl]
        p("| %s | %.2f | %+.2f | %+.2f | %.2f | %+.2f | %+.2f | %d / %d | %s | %s | %d / %d |"
          % ("none" if lvl == 0 else "%d%%" % (100 * lvl), g["c_hist"], g["c_layout"], g["c_margin"], g["w_hist"],
             g["w_layout"], g["w_margin"], g["n_inside"], g["n_wrong"], "YES" if g["gap"] else "NO",
             "yes" if g["layout_alone"] else "no", g["correct_errors"], g["n"]))
    p("")
    th, rows = candidate_thresholds(conds, res, sums)
    p("## 2. Trade-off: layout threshold vs pictures accepted (hist >= %.2f, margin >= %+.2f)" % (th["hist"], th["margin"]))
    p("")
    p("Each cell: correct pictures accepted / pictures, then WRONG pictures accepted / wrong pictures. "
      "Prefer a threshold with 0 wrong accepted everywhere; a correct picture that is not accepted costs a retry "
      "(and ends as error after 3 retries), a wrong one accepted would be a false win.")
    p("")
    p("| layout >= | none | 50% | 100% | 150% |")
    p("|---|---|---|---|---|")
    for r in rows:
        p("| %+.2f | %s |" % (r["layout"], " | ".join("%d/%d, wrong %d/%d" % r[l] for l in (0.0,) + LEVELS)))
    p("")
    if th["layout"] is None:
        p("**No layout threshold in the grid rejects every wrong picture at every level.**")
        th["layout"] = 0.80
    p("**Candidate SYNTHETIC thresholds (NOT verified, NOT in vision_config.json):** hist >= %.2f AND layout >= %+.2f "
      "AND margin >= %+.2f (layout = lowest value with 0 wrong accepted at every level + 0.05 safety)."
      % (th["hist"], th["layout"], th["margin"]))
    p("")
    p("## 3. Per perturbation: correct picture verdict and wrong pictures accepted (candidate thresholds above)")
    p("")
    p("| perturbation | 50% | 100% | 150% |")
    p("|---|---|---|---|")
    keys = []
    for c in conds:
        if c[1] == 0:
            continue
        key = (c[0], c[2], c[3])
        if key not in keys:
            keys.append(key)
    base = sums[("none", 0.0, 1, 0)]
    v0, a0 = verdicts(res[("none", 0.0, 1, 0)], th)
    p("| none | %s, wrong accepted %d/%d (min layout %+.2f) | | |" % (v0, a0, len(ARRANGEMENTS) - 1, base.get("c_layout", float("nan"))))
    for name, sign, seed in keys:
        cells = []
        for lvl in LEVELS:
            c = (name, lvl, sign, seed)
            s = sums[c]
            v, acc = verdicts(res[c], th)
            extra = (" (min hist %.2f layout %+.2f)" % (s["c_hist"], s["c_layout"])) if "c_hist" in s else \
                (" (%s)" % s["correct_error"][:60])
            cells.append("%s%s, wrong accepted %d/%d%s" % (v, extra, acc, len(ARRANGEMENTS) - 1,
                                                          (", %d wrong -> error" % s["wrong_errors"]) if s["wrong_errors"] else ""))
        label = name + ("" if name in UNSIGNED or name == "combined" else (" +" if sign > 0 else " -")) + \
            (" mix %d" % seed if name == "combined" else "")
        p("| %s | %s |" % (label, " | ".join(cells)))
    p("")
    p("## 4. Achievable range with the candidate thresholds (SYNTHETIC)")
    p("")
    p("Highest tested level at which the correct picture is still VALID in every direction / mix, and no wrong picture "
      "is accepted. Below 50%% = not valid even at half the design target.")
    p("")
    p("| perturbation | 100% target | highest level still VALID with 0 wrong accepted |")
    p("|---|---|---|")
    for name in list(Y.TARGETS) + ["combined"]:
        best = "below 50%"
        for lvl in LEVELS:
            cs = [c for c in conds if c[0] == name and c[1] == lvl]
            if cs and all(verdicts(res[c], th) == ("VALID", 0) for c in cs):
                best = "%d%%" % (100 * lvl)
            else:
                break
        p("| %s | %s | %s |" % (name, Y.TARGETS.get(name, "all at once"), best))
    p("")
    return "\n".join(L), gaps, th, sums


def main(argv=None):
    ap = argparse.ArgumentParser(description="SYNTHETIC tolerance report (step 5).")
    ap.add_argument("--size", default="1920x1080", help="picture size WxH after perturbation (default 1920x1080)")
    ap.add_argument("--workers", type=int, default=max(1, (os.cpu_count() or 2) - 2))
    ap.add_argument("--no-doc", action="store_true")
    args = ap.parse_args(argv)
    size = tuple(int(v) for v in args.size.lower().split("x"))
    conds, res, secs = run(size, args.workers)
    text, gaps, th, sums = report(conds, res, size, secs)
    print(text)
    if not args.no_doc:
        DOC.write_text(text + "\n", encoding="utf-8")
        print("\nWrote %s" % DOC)
    return 0


if __name__ == "__main__":
    sys.exit(main())
