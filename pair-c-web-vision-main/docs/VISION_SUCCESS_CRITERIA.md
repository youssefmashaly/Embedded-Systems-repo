# Vision success criteria (the contract)

This page says what the camera check must answer, and how we test it. It applies to `vision/puzzle_validator.py`
with region profile `camera` (1920x1080) and the tiles in `vision/reference/tiles/`.

**Status (2026-12-13): NOT VERIFIED.** The reference photo `vision/reference/machine_correct_new_01.jpg` is PROVISIONAL
(the only real photo of the new cards; the hardware is with a teammate). The thresholds in `vision_config.json`
(`provisional_synthetic`: hist >= 0.65, layout >= +0.55, margin >= 0) were chosen from SYNTHETIC pictures only and are
not verified (`verified: false`), so live camera checks answer `error`. Real-photo tests are skipped. Nothing on this
page has been proven on the real machine yet.

## 1. The three results

| Result | Meaning | Pico shows |
|---|---|---|
| `valid` | All 9 cells match their own card: hist, layout and margin are all above the thresholds. | WIN |
| `invalid` | The picture is good enough to judge, but at least one cell is wrong. The answer lists the wrong cells and the reason for each. | LOSE |
| `error` | The check cannot judge. Examples: panel, stack or card not found; cards missing (piece count outside the tolerance); empty board; picture too dark, too blurry or covered; camera failure; still borderline after the retries; thresholds missing or not verified; wrong picture size. | CAMERA_ERROR (the Pico can retry) |

## 2. Priority

1. A wrong puzzle must NEVER be reported `valid` (zero false valid).
2. A correct puzzle inside the margin of error (section 3) must give `valid`.
3. Everything else may give `error`, but never a wrong answer.

## 3. Margin of error: a correct puzzle must still be valid

| Factor | Range at 100% |
|---|---|
| Card tilt | up to +-8 degrees, each card |
| Card shift | up to +-15% of its width and +-12% of its height |
| Seams (card boundaries) | inside the 0.15 search window: the real seam offset PLUS the test shift must stay within 0.15 of a slice height (the real seams are already up to about 8% off an even split, so tests do not add a full extra +-10%) |
| Card size (cut) | +-5% of a card height. Reason: the new cards measure 237-250 px high on the reference photo, about +-3%; +-10% would break the rule that all cards have the same size |
| Scale | +-10% |
| Light | brightness +-40, contrast +-25%, gamma 1.4 (both ways) |
| Blur | Gaussian blur, sigma 2% of a card width |
| Noise | sensor noise, sigma 8 grey levels |
| Perspective | keystone: the two top panel corners move 3% of the panel width = about 18 px each at 1920x1080 (panel 594 px wide), the bottom corners about 5 px |
| Glare spots | small bright spots, 10% of the panel area in total |
| Reflection | a patch like the real one: about 290x105 px at 1920x1080, brighter, colour washed out (40% at 100%) |

The seam position is only a DIAGNOSTIC (limit 12 px = 5% of a card height), because the matcher searches +-10%
vertically and ignores the outer 15% of each slice. The real pass/fail for every factor is the END-TO-END result
(`valid`) in `docs/TOLERANCES.md` and in the acceptance test.

- Each factor alone at 100%: `valid`.
- All factors together at 50%: `valid`.
- Above that (for example 150%): `valid` is not required, but the answer must be `error` or `invalid`, never a wrong
  `valid`. At 150% the seam shift may go outside the 0.15 window; such cases are listed in the test report, not hidden.

## 4. Must fail

| Case | Required result |
|---|---|
| Any two cards swapped (same column or different columns) | `invalid`, with the exact wrong cells |
| A card turned 180 or 90 degrees | `invalid`, with the exact wrong cell |
| A wrong or foreign card | `invalid`, with the exact wrong cell |
| A blank card | `invalid`, with the exact wrong cell |
| A card missing, empty board | `error` |
| Black frame, very dark, very blurry or covered picture | `error` |
| A correct card tilted 20 degrees or shifted 40% | never `valid` |

## 5. How it is checked

`tests/test_vision_acceptance.py`:

1. loads `vision/test_images/synthetic_manifest.json` (every synthetic image with its expected result and wrong cells);
2. regenerates the synthetic images if they are missing (`vision/make_synthetic.py`; the JPGs are git-ignored);
3. runs every image through the validator with profile `camera`;
4. fails if any result differs from the expected one (result AND wrong cells).

It prints a table: image, expected, got, wrong cells. Synthetic images are computer-made from the reference photo and
the tiles. Passing them shows the code follows this contract. It is NOT evidence that the real machine works.

Run it: `python -m pytest tests\test_vision_acceptance.py -s` (about 2 minutes; it re-makes missing pictures first).
To re-make all pictures and print the table: `python vision\make_synthetic.py --check`.

Groups in the manifest (89 pictures): `correct` (re-drawn + each factor at 100% both ways + all factors at 50%,
3 mixes) -> `valid`; `wrong` (19 swaps / turns / blank / foreign cards + 5 of them with all factors at 50%) ->
`invalid` with the exact cells; `error` (black, very dark, very blurry, covered, card 1 / 5 / 9 missing, empty board)
-> `error`; `outside` (a card tilted 20 degrees or shifted 40%) -> not `valid`; the correct puzzle with one factor at
150% or all factors at 100% / 150% -> `valid` or `error` (never `invalid`: the puzzle IS correct).

## 6. Real photos (later, hardware needed)

- At least 5 photos of a correct puzzle: all `valid`.
- At least 5 photos of a wrong puzzle: all `invalid`, with the right cells.
- Error cases (missing card, empty board, covered, dark): all `error`.
- Dim-light and glare photos: `valid` or `error`, never `invalid`.

Only when all of these pass may `verified` become `true` in `vision_config.json`. Until then everything is NOT VERIFIED.

## 7. Known weak points and fixes (2026-12-13, Phase C)

All results below are SYNTHETIC (computer-made from the reference photo): NOT VERIFIED on the real machine.

- **Seams (fixed):** equal card heights (anchored from the stack bottom, every slice within +-8% of one card
  height); each seam at the visible top edge of the lower card, along the lower card's tilt. Overlap rule: the seam
  is the visible TOP EDGE OF THE LOWER CARD (real overlaps 0-8 px). On the reference all 6 seams are within 5 px of the
  true seams. Seam diagnostic (12 px), single factors at 100%: 21 of 23 within 12 px. Perspective is over: + (top
  corners inward 18 px) up to 52 px, - up to 23 px. End to end both perspective directions are still `valid` at 100%
  (lowest layout +0.95), so no smaller size is needed for the contract. A fixed camera should keep the panel keystone
  under about 18 px per top corner; re-run `pick_regions.py` if the camera moves more.
- **When the stack height and the piece width disagree** (a dim picture takes plywood as card, or pale card edges make
  the piece look narrower/wider), three card heights are tried (stack height, piece width, calibrated card height) and
  the cut whose seams sit on the strongest horizontal edges is kept.
- **Cut uncertain:** a slice whose height differs more than 6% from one card height (reference: up to 4.7%) has an
  uncertain cut. If such a cell fails but its own tile is still its best match (margin >= 0), the answer is
  borderline (retry, then `error`), never `invalid`. If another tile matches better, it is `invalid` as usual.
- **Glare and colour (fixed):** holes inside the stack are bridged (up to 0.6 card height) and filled before counting;
  the picture is white-balanced so the plywood matches the reference plywood before the mask; the calibrated stack
  x-range of each column is the prior when the stack found is much narrower; pale plywood counts as plywood if it is
  grey in the raw picture OR after the white balance, and its brightness limit follows the picture's plywood (dim
  pictures). Results: a 290x105 px glare patch at 12 places over the stacks: counts 2.98-3.00; 15% warmer, 30% warmer,
  15% cooler: counts 2.98-3.00; logo letters recoloured to plywood: 2.98-3.00; any one card missing, empty board, black
  frame: `error`.
- **Still weak:** the pink art of cells 7 and 9 recoloured to the plywood HUE at the card's own saturation: column 1
  loses part of card 7 (count 2.52, inside the +-0.5 tolerance) and the answer is `invalid` with cells 4 and 7 (cell 4
  is a real card cut badly). Not a false `valid`, but a wrong cell. At plywood saturation it segments correctly. The
  count tolerance cannot be tightened to +-0.3: scale -10% (must be `valid`) already counts 2.68. All factors together at 100% or 150% give `error` (allowed by the contract).

## 8. Provisional reference (until the hardware is back)

- The reference photo `vision/reference/machine_correct_new_01.jpg` is PROVISIONAL: it is the only real photo of the
  new cards, and a real reflection lies over cells 4-9. Measured on the plywood (brighter by about 25, less saturated
  by about 20): x 668-1212, y 592-830 in the photo.
- Tiles 4, 5, 6, 7, 8 and 9 are REPAINTED (provisional) from the single-card photos `vision/reference/cards/card_N.jpg`
  inside that reflection area, only where the card is (`vision/repaint_glare.py`; areas in
  `vision/reference/tiles/tiles.json` -> `repainted`). Share of each tile inside the reflection: 4 36.6%, 5 36.9%,
  6 32.2%, 7 62.1%, 8 62.0%, 9 51.2% (all above 5% inside the central 70%); tiles 1-3: 0%, not repainted.
  Tiles confirmed by the user: YES (2026-12-13).
- Plan when the hardware is back: retake the reference photo WITHOUT the reflection with the laptop camera at
  1920x1080, then rebuild:
  1. `python vision\pick_regions.py --image <new photo> --profile camera --extend-below 0.02`
  2. `python vision\segmentation.py --image <new photo> --calibrate`
  3. `python vision\make_tiles.py --from <new photo> --overwrite`
  The repaint is then no longer needed. The user checks the new contact sheet by eye before anything else.
