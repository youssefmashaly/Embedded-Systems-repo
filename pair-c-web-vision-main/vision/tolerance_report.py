r"""
tolerance_report.py - measure the puzzle check on thousands of SYNTHETIC pictures (card_synth.py) and write
docs\TOLERANCES.md + docs\tolerance_curves.svg. Synthetic = NOT evidence for the real machine (NOT VERIFIED).

Run (Windows, from pair-c-web-vision-main, venv active; uses all processor cores for several minutes):
    python vision\tolerance_report.py
    python vision\tolerance_report.py --quick          # about 1/10 of the pictures, only prints, writes nothing

Every picture is judged alone (one frame, no retries): the live check takes the median of 3 frames and retries, so
this is the harder case. Half of all pictures are mirrored (or every case is done both ways).
"""
import argparse
import json
import os
import sys
import time
from multiprocessing import Pool
from pathlib import Path

for _v in ("OPENBLAS_NUM_THREADS", "OMP_NUM_THREADS"):
    os.environ.setdefault(_v, "1")                  # one picture per process: more threads only fight each other

import cv2  # noqa: E402
import numpy as np  # noqa: E402

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from vision import card_synth as Y  # noqa: E402
from vision import puzzle_validator as PV  # noqa: E402

DOCS = Path(__file__).resolve().parent.parent / "docs"
ALL = Y.REFLECTIONS + Y.CAMERA + Y.MOVES
LEVELS = (0.25, 0.5, 0.75, 1.0)
CURVE = (0.25, 0.5, 0.75, 1.0, 1.5, 2.0, 3.0)
SEED0 = 50_000_000                                  # thresholds were chosen on pictures with other seeds
_W = {}


def _init():
    cv2.setNumThreads(1)
    _W["w"] = Y.World()


def _run(job):
    """job = dict(set, arr, p, seed, plate, source, mirror). Returns the job's labels + the answer."""
    w = _W["w"]
    img = Y.render(w, job["arr"], job["p"], job["seed"], job["plate"], job["source"], job["mirror"])
    prof = "camera_laptop_old" if job["plate"] == "old" else "camera"
    out = PV.validate_frames([img], w.cfg, prof)
    return dict(set=job["set"], key=job["key"], level=job["level"], correct=job["arr"] == Y.CORRECT, seed=job["seed"],
                plate=job["plate"], source=job["source"], mirror=job["mirror"], result=out["result"],
                mirrored=out.get("mirrored"), wrong=out.get("wrong_cells"), reason=out["reason"][:160])


def jobs(scale=1.0):
    rng = np.random.default_rng(1)
    out = []

    def add(name, key, arr, names, level, mirror=None, p=None):
        seed = SEED0 + len(out)
        g = np.random.default_rng(seed)
        out.append(dict(set=name, key=key, arr=arr, level=level, seed=seed,
                        p=Y.draw(g, names, level) if p is None else p,
                        plate=("hw", "old", "random")[int(g.integers(3))], source=("tiles", "hw", "old")[int(g.integers(3))],
                        mirror=bool(g.integers(2)) if mirror is None else mirror))

    def n(k):
        return max(1, int(round(k * scale)))
    usual = Y.REFLECTIONS + Y.CAMERA
    # 1. one card wrong: every tile x every cell x 4 turns x both orientations x 3 reflection strengths
    for cell in range(1, 10):
        for tile in range(1, 10):
            for turn in (0, 90, 180, 270):
                for mirror in (False, True):
                    for level in (0.0, 0.5, 1.0):
                        if scale >= 1 or rng.random() < scale:
                            add("one cell: every card x 4 turns", "cell %d" % cell, Y.arrangement((cell, (tile, turn))),
                                usual, level, mirror)
    # 2. whole pictures, everything at once
    for level in LEVELS:
        for _ in range(n(1000)):
            add("correct, all factors together", "up to %d%%" % (100 * level), Y.CORRECT, ALL, level)
    for f in ALL:
        for level in CURVE:
            for _ in range(n(40)):
                s = 1 if rng.random() < 0.5 else -1
                add("correct, one factor", f, Y.CORRECT, (), level, p={f: s * level})
    mixed = lambda: float(rng.uniform(0, 1))  # noqa: E731
    for a in range(1, 10):
        for b in range(a + 1, 10):
            for mirror in (False, True):
                for _ in range(n(10)):
                    add("two cards swapped (all 36)", "%d-%d" % (a, b), Y.swap(a, b), ALL, mixed(), mirror)
    for order in ((1, 3, 2), (2, 1, 3), (2, 3, 1), (3, 1, 2), (3, 2, 1)):
        for mirror in (False, True):
            for _ in range(n(40)):
                name = "built in mirror order (columns 3 2 1)" if order == (3, 2, 1) else "columns in another order"
                add(name, str(order), Y.columns(order), ALL, mixed(), mirror)
    for c in range(1, 10):
        for mirror in (False, True):
            for k in range(n(16)):
                arr = Y.arrangement((c, None))
                add("one card missing", "cell %d" % c, Y.drop(arr) if k % 2 else arr, ALL, mixed(), mirror)
    for e in ((0, 2, 3), (1, 0, 3), (1, 2, 0)):
        for mirror in (False, True):
            for _ in range(n(40)):
                add("one column empty", str(e), Y.columns(e), ALL, mixed(), mirror)
    for e in ((1, 0, 0), (0, 2, 0), (0, 0, 3)):
        for mirror in (False, True):
            for _ in range(n(40)):
                add("two columns empty", str(e), Y.columns(e), ALL, mixed(), mirror)
    for _ in range(n(200)):
        add("empty board", "", [None] * 9, ALL, mixed())
    for k in range(n(2400)):
        while True:
            arr = [(int(t) + 1, int(rng.choice([0, 0, 0, 90, 180, 270])) if k % 2 else 0) for t in rng.permutation(9)]
            if arr != Y.CORRECT:
                break
        add("random order" + (", some cards turned" if k % 2 else ""), "", arr, ALL, mixed())
    for k in range(n(1500)):
        c = int(rng.integers(1, 10))
        e = [("photo", int(rng.integers(10**6))), ("art", int(rng.integers(10**6))), ("blank",),
             ("old", int(rng.choice([t for t in range(1, 10) if t != c])))][k % 4]
        add("one foreign card", e[0], Y.arrangement((c, e)), ALL, mixed())
    return out


# ------------------------------------------------------------------ summary
def count(rows):
    c = {k: sum(r["result"] == k for r in rows) for k in ("valid", "invalid", "error")}
    return len(rows), c["valid"], c["invalid"], c["error"]


def pct(a, b):
    return "%.1f%%" % (100.0 * a / b) if b else "-"


def groups(rows, key):
    g = {}
    for r in rows:
        g.setdefault(r[key], []).append(r)
    return g


def summary(rows):
    """Markdown tables. Correct puzzle: valid is right. Everything else: valid would be a FALSE VALID."""
    L = ["## Wrong puzzles (a `valid` here would be the worst failure)", "",
         "| Set | Pictures | false valid | invalid (right) | error |", "|---|---|---|---|---|"]
    bad = [r for r in rows if not r["correct"]]
    for name, rs in groups(bad, "set").items():
        n, v, i, e = count(rs)
        L.append("| %s | %d | **%d** | %d (%s) | %d (%s) |" % (name, n, v, i, pct(i, n), e, pct(e, n)))
    n, v, i, e = count(bad)
    L.append("| **all wrong puzzles** | %d | **%d** | %d (%s) | %d (%s) |" % (n, v, i, pct(i, n), e, pct(e, n)))
    L += ["", "## Correct puzzle", "", "| Set | Pictures | valid (right) | false invalid | error |", "|---|---|---|---|---|"]
    good = [r for r in rows if r["correct"]]
    for name, rs in groups(good, "set").items():
        if name == "correct, one factor":
            continue
        for lv, q in sorted(groups(rs, "level").items()):
            n, v, i, e = count(q)
            L.append("| %s, strength up to %d%% | %d | %d (%s) | %d (%s) | %d (%s) |" % (
                name, 100 * lv, n, v, pct(v, n), i, pct(i, n), e, pct(e, n)))
    one = [r for r in good if r["set"] == "correct, one factor"]
    L += ["", "## Correct puzzle, one factor at a time", "",
          "Cells: share of `valid` / number of false `invalid`. 100% = the design target in the second column.", "",
          "| Factor | 100% means | " + " | ".join("%d%%" % (100 * c) for c in CURVE) + " | works up to |",
          "|---|---|" + "---|" * (len(CURVE) + 1)]
    for f, rs in groups(one, "key").items():
        by, cells, last = groups(rs, "level"), [], 0
        ok = True
        for lv in CURVE:
            n, v, i, e = count(by.get(lv, []))
            cells.append("%.0f%% / %d" % (100.0 * v / n, i) if n else "-")
            ok = ok and n and v >= 0.95 * n
            last = lv if ok else last
        L.append("| %s | %s | %s | %s |" % (f, Y.TARGETS[f], " | ".join(cells),
                                         "%d%%%s" % (100 * last, " (end of the test)" if last == CURVE[-1] else "") if last else "below 25%"))
    L += ["", "\"Works up to\" = the highest strength where at least 95% of the pictures, there and at every lower strength, are `valid`."]
    seen = [r for r in rows if r["mirrored"] is not None]
    L += ["", "Mirror flag: right in %d of %d pictures where cards were recognised." % (
        sum(r["mirrored"] == r["mirror"] for r in seen), len(seen))]
    return "\n".join(L)


def curves_svg(rows):
    """Small line charts, one per factor: share of valid (line) and of false invalid (dashed) against the strength."""
    one = groups([r for r in rows if r["set"] == "correct, one factor"], "key")
    W, H, cols = 250, 150, 4
    n_rows = -(-len(one) // cols)
    o = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" font-family="sans-serif" font-size="11">' % (W * cols, H * n_rows + 40),
         '<rect width="100%" height="100%" fill="#ffffff"/>',
         '<text x="10" y="20" font-size="14" fill="#222">Correct puzzle, SYNTHETIC pictures: share answered valid (solid) and '
         'invalid (dashed) against the strength of one factor</text>']
    for k, (f, rs) in enumerate(one.items()):
        x0, y0 = (k % cols) * W + 40, (k // cols) * H + 62
        w, h = W - 60, H - 60
        by = groups(rs, "level")
        px = lambda lv: x0 + w * lv / CURVE[-1]  # noqa: E731
        py = lambda v: y0 + h * (1 - v)  # noqa: E731
        o.append('<text x="%d" y="%d" fill="#222" font-weight="bold">%s</text>' % (x0, y0 - 8, f))
        for v in (0, 0.5, 1):
            o.append('<line x1="%d" x2="%d" y1="%.1f" y2="%.1f" stroke="#ddd"/><text x="%d" y="%.1f" text-anchor="end" fill="#666">%d%%</text>'
                     % (x0, x0 + w, py(v), py(v), x0 - 4, py(v) + 4, 100 * v))
        for lv in (1, 2, 3):
            o.append('<text x="%.1f" y="%d" text-anchor="middle" fill="#666">%d%%</text>' % (px(lv), y0 + h + 14, 100 * lv))
        for which, style in ((1, 'stroke="#1f5fa8" stroke-width="2"'), (2, 'stroke="#b3401f" stroke-width="2" stroke-dasharray="4 3"')):
            pts = [(lv, count(by[lv])) for lv in CURVE if lv in by]
            o.append('<polyline fill="none" %s points="%s"/>' % (style, " ".join("%.1f,%.1f" % (px(lv), py(c[which] / c[0])) for lv, c in pts)))
    return "\n".join(o + ["</svg>"])


def main(argv=None):
    ap = argparse.ArgumentParser(description="Measure the puzzle check on synthetic pictures.")
    ap.add_argument("--quick", action="store_true", help="1/10 of the pictures, print only")
    ap.add_argument("--workers", type=int, default=max(1, (os.cpu_count() or 4) - 4))
    ap.add_argument("--rows", default=None, help="also save the raw answers to this .json file")
    args = ap.parse_args(argv)
    todo = jobs(0.1 if args.quick else 1.0)
    t = time.time()
    rows = []
    with Pool(args.workers, _init) as pool:
        for k, r in enumerate(pool.imap_unordered(_run, todo, chunksize=8), 1):
            rows.append(r)
            if k % 1000 == 0:
                print("%d / %d pictures, %.0f s" % (k, len(todo), time.time() - t), flush=True)
    rows.sort(key=lambda r: r["seed"])
    if args.rows:
        Path(args.rows).write_text(json.dumps(rows), encoding="utf-8")
    text = summary(rows)
    print(text)
    for r in [r for r in rows if not r["correct"] and r["result"] == "valid"][:20]:
        print("FALSE VALID:", r)
    if not args.quick:
        cfg = PV.load_config()
        th, label = PV.thresholds(cfg)
        head = ["# Tolerances of the puzzle check (SYNTHETIC pictures, NOT VERIFIED on the real machine)", "",
                "Written by `python vision\\tolerance_report.py`. %d computer-made pictures (vision/card_synth.py), one frame "
                "each, no retries. Thresholds: %s: `%s`." % (len(rows), label, json.dumps({k: v for k, v in th.items() if not k.startswith("_")})),
                "The thresholds were chosen on other random pictures (other seeds). Curves: "
                "[tolerance_curves.svg](tolerance_curves.svg). Real photos: see the end of VISION_SUCCESS_CRITERIA.md.", ""]
        (DOCS / "TOLERANCES.md").write_text("\n".join(head) + "\n" + text + "\n", encoding="utf-8", newline="\n")
        (DOCS / "tolerance_curves.svg").write_text(curves_svg(rows), encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
