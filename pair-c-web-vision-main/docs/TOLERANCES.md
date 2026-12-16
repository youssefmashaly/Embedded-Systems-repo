# Tolerances of the puzzle check (SYNTHETIC pictures, NOT VERIFIED on the real machine)

Written by `python vision\tolerance_report.py`. 16972 computer-made pictures (vision/card_synth.py), one frame each, no retries. Thresholds: provisional_cards (NOT VERIFIED on real photos): `{"verified": false, "pass_min": 0.48, "pass_by_cell": {"5": 0.58}, "margin_min": 0.1, "visible_min": 0.3, "other_min": 0.55, "absent_max": 0.25, "absent_visible_min": 0.75, "absent_dark_max": 190, "min_identified": 3, "fit_min": 1.5, "min_brightness": 40, "frames": 3, "min_good_frames": 2, "max_retries": 3, "time_budget_s": 8.0, "absent_unsure_max": 2, "absent_clipped_max": 0.12}`.
The thresholds were chosen on other random pictures (other seeds). Curves: [tolerance_curves.svg](tolerance_curves.svg). Real photos: see the end of VISION_SUCCESS_CRITERIA.md.

## Wrong puzzles (a `valid` here would be the worst failure)

| Set | Pictures | false valid | invalid (right) | error |
|---|---|---|---|---|
| one cell: every card x 4 turns | 1890 | **0** | 1690 (89.4%) | 200 (10.6%) |
| two cards swapped (all 36) | 720 | **0** | 705 (97.9%) | 15 (2.1%) |
| columns in another order | 320 | **0** | 280 (87.5%) | 40 (12.5%) |
| built in mirror order (columns 3 2 1) | 80 | **0** | 71 (88.8%) | 9 (11.2%) |
| one card missing | 288 | **0** | 226 (78.5%) | 62 (21.5%) |
| one column empty | 240 | **0** | 177 (73.8%) | 63 (26.2%) |
| two columns empty | 240 | **0** | 136 (56.7%) | 104 (43.3%) |
| empty board | 200 | **0** | 0 (0.0%) | 200 (100.0%) |
| random order | 1200 | **0** | 1120 (93.3%) | 80 (6.7%) |
| random order, some cards turned | 1200 | **0** | 1006 (83.8%) | 194 (16.2%) |
| one foreign card | 1500 | **0** | 846 (56.4%) | 654 (43.6%) |
| **all wrong puzzles** | 7878 | **0** | 6257 (79.4%) | 1621 (20.6%) |

## Correct puzzle

| Set | Pictures | valid (right) | false invalid | error |
|---|---|---|---|---|
| one cell: every card x 4 turns, strength up to 0% | 18 | 18 (100.0%) | 0 (0.0%) | 0 (0.0%) |
| one cell: every card x 4 turns, strength up to 50% | 18 | 10 (55.6%) | 0 (0.0%) | 8 (44.4%) |
| one cell: every card x 4 turns, strength up to 100% | 18 | 3 (16.7%) | 0 (0.0%) | 15 (83.3%) |
| correct, all factors together, strength up to 25% | 1000 | 911 (91.1%) | 0 (0.0%) | 89 (8.9%) |
| correct, all factors together, strength up to 50% | 1000 | 642 (64.2%) | 0 (0.0%) | 358 (35.8%) |
| correct, all factors together, strength up to 75% | 1000 | 382 (38.2%) | 1 (0.1%) | 617 (61.7%) |
| correct, all factors together, strength up to 100% | 1000 | 215 (21.5%) | 2 (0.2%) | 783 (78.3%) |

## Correct puzzle, one factor at a time

Cells: share of `valid` / number of false `invalid`. 100% = the design target in the second column.

| Factor | 100% means | 25% | 50% | 75% | 100% | 150% | 200% | 300% | works up to |
|---|---|---|---|---|---|---|---|---|---|
| haze | 0.6 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 8% / 0 | 0% / 0 | 0% / 0 | 100% |
| veil | 0.25 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 98% / 0 | 2% / 0 | 200% |
| windows | 0.35 | 72% / 1 | 48% / 0 | 22% / 0 | 20% / 0 | 10% / 0 | 5% / 0 | 0% / 0 | below 25% |
| streaks | 0.6 | 100% / 0 | 100% / 0 | 98% / 0 | 95% / 0 | 70% / 3 | 55% / 1 | 40% / 0 | 100% |
| spots | 3 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 300% (end of the test) |
| tint | 0.18 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 300% (end of the test) |
| brightness | 40.0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 12% / 0 | 200% |
| contrast | 0.3 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 98% / 0 | 300% (end of the test) |
| gamma | 1.4 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 300% (end of the test) |
| blur | 3.0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 30% / 0 | 0% / 0 | 150% |
| noise | 8.0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 300% (end of the test) |
| shift_x | 230.0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 55% / 0 | 200% |
| shift_y | 130.0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 50% / 0 | 0% / 0 | 0% / 0 | 100% |
| roll | 4.0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 300% (end of the test) |
| scale | 0.1 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 58% / 3 | 200% |
| perspective | 0.04 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 62% / 6 | 200% |
| card_tilt | 8.0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 100% / 0 | 0% / 0 | 200% |
| card_shift | 0.12 | 100% / 0 | 100% / 0 | 100% / 0 | 98% / 1 | 62% / 12 | 30% / 23 | 0% / 37 | 100% |

"Works up to" = the highest strength where at least 95% of the pictures, there and at every lower strength, are `valid`.

Mirror flag: right in 16253 of 16253 pictures where cards were recognised.
