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

## 9. Moving camera (2026-12-13) - NOT VERIFIED

The demo laptop's camera is NOT fixed: it is put in front of the machine each time (higher, lower, closer,
farther). 4 printed ArUco stickers on the front of the two outer columns (TL = ID 0 and BL = ID 3 on the left,
TR = ID 1 and BR = ID 2 on the right; each sticker 40 x 40 mm = 30 mm marker + 5 mm white border, sheet
`vision/markers/aruco_markers_A4.png`; sizes from Ahmed, see `docs/MACHINE_MEASUREMENTS.md`) let
`vision/rectify.py` warp every camera picture back to the reference geometry (1920x1080). Then the unchanged pipeline
runs (profile `camera`, tiles, thresholds). Switch: `vision_config.json` -> `rectify` -> `enabled` (OFF today).
Ahmed's exact-size rule is checked on the RAW camera picture, and his guard (`verified` must be true) is unchanged.

**Camera-move targets (correct puzzle must give `valid`), starting values, NOT VERIFIED:**

| Move | At 100% |
|---|---|
| Pitch (camera higher / lower) | +-15 degrees |
| Yaw (to the side, turned to the machine) | +-10 degrees |
| Roll (laptop not level) | +-5 degrees |
| Distance | +-25% of the reference distance (25% closer only when the camera is not also turned: see below) |
| Position | anywhere, as long as the 4 markers and the 3 channels are in the picture |
| Light | changes with the position: tested as brightness / contrast / gamma / reflection at 50% with the combined moves |

**Gates (each failure = `error` with the reason; the validator retries first):**

| Gate | Value | Kind |
|---|---|---|
| at least 3 of the 4 markers found | 4 = normal; exactly 3 = DEGRADED (fit from those 3, the answer names the missing one, e.g. TR / BR hidden by the carriage near HOME) | hard (2 or fewer: "markers not found: TR (ID 1), BR (ID 2)") |
| smallest marker side in the RAW picture | >= 60 px (a 30 mm marker is about 105 px on the reference at 35 px/cm) | hard ("camera too far: markers too small") |
| residual of the 16 marker corners after the fit | <= 3 px | hard (bent or misread marker) |
| panel + ROI inside the picture | 5 px margin | hard ("panel not fully in view") |
| enlargement by the straightening | <= x1.7 | hard ("camera too far: picture too small") |
| sharpness of the straightened panel | >= 8 | hard ("picture too blurry") |
| pitch / yaw / roll | 30 / 25 / 15 degrees | wide (angles from an ASSUMED 70 degree field of view) |
| distance | x0.6 - x1.6 | wide |
| marker corners over the 3 frames | move <= 3 px | median corners used; more = "camera moving" -> retry, error after the retries |

**Results (SYNTHETIC: stickers DRAWN on the reference photo at the real size from Ahmed's measurements, camera
moves = pinhole model with the ASSUMED field of view; run by Claude, NOT evidence for the real machine):**
`tests/test_vision_acceptance.py` also runs the moving-camera pictures (group `camera`, checked with the markers ON);
the totals are in docs/PROMPT_LOG.md row 42.
- Correct puzzle: each move at 50% and 100% in both directions -> `valid`; all moves together (+ light at 50%) at
  50% and 100% (3 sign patterns) -> `valid`; 150% -> `valid` or `error`.
- Wrong puzzles (swap 2-5, swap 1-9, rot180 9, blank 5, foreign 3, swap 3-7) under all moves at 100% -> `invalid`
  with the exact cells; at 150% -> never `valid`.
- ONE marker hidden (each of TL, TR, BR, BL; TR / BR as if the carriage covers them), camera still or all moves at
  100% -> `valid` and the answer says DEGRADED; a wrong puzzle with TR or BR hidden -> `invalid` with the exact cells,
  DEGRADED. Two markers hidden (TR + BR, TL + BL) -> `error` naming them.
- Camera twice as far, 45 degrees from above, blurry -> `error`.
- The angle estimate matches the synthetic move within 1.5 degrees (same camera model: this checks the maths only).

**Findings and limits:**
- With the reference framing (panel about 70% of the picture height) the camera can come at most about 20% closer
  while it is also turned or rolled; 25% closer works only straight on. The combined tests cap "closer" at 20%.
- At the target corner (25% farther + 15 degrees pitch) the far edge is enlarged x1.56. SYNTHETIC matching still
  answered correctly up to x2.45, but a computer warp has no real sensor noise or focus loss, so the gate stays at
  x1.7. With the real 30 mm marker (about 105 px on the reference) the smallest marker there is about 72 px (gate 60).
- A 4 cm sticker centred on a 5 cm column leaves about 0.5 cm (17 px) to the cards, and the straightened canvas
  reaches 30 px past the panel: the white border enters the canvas by about 12 px. Checked: counts and answer
  unchanged (3.00 / 2.99 / 2.98, `valid`). Do not glue the stickers closer to the cards than that.
- The carriage may hide TR / BR near HOME: the check then runs DEGRADED from 3 markers (the left column is safer).
- The residual gate catches a bent or misread marker. A sticker re-glued elsewhere after the reference photo is
  caught only if it moved about 0.9 cm (32 px) or more; up to about 0.7 cm (25 px) it is NOT caught and the picture
  is straightened slightly wrong. Re-run `--store-reference` whenever a sticker is re-glued.
- Same plane: the cards stand a few mm behind the acrylic front; markers glued on the front give a small shift when
  the camera is at an angle. Glue them as close to the cards' plane as possible; check on the machine.
- The older single-factor generator scales gamma as level x 1.4 (its 50% gamma = 0.7, as strong as 100%): those
  tests are harder than intended, not easier. The moving-camera light uses 1.4 ^ level.

**Rebuild plan when the real markers are on the machine:**
1. Print `vision/markers/aruco_markers_A4.png` at 100%, cut the 40 x 40 mm stickers on the dashed line, glue them
   flat following `docs/MARKER_PLACEMENT.png` / `.md` (centred in each 5 cm outer strip; top stickers' top edge 3 cm
   below the top edge of the acrylic, bottom stickers' bottom edge 3 cm above its bottom edge; matte; tape on the
   white border only).
2. Take a new reference photo of the correct puzzle WITH the markers, laptop camera at 1920x1080, no reflection.
3. `python vision\rectify.py --store-reference <new photo>` (stores the 4 marker positions; `synthetic` becomes false)
4. `python vision\pick_regions.py --image <new photo> --profile camera --extend-below 0.02`
5. `python vision\segmentation.py --image <new photo> --calibrate`
6. `python vision\make_tiles.py --from <new photo> --overwrite` (check the contact sheet by eye)
7. `python vision\rectify.py --live --camera 0` before each demo; then take real photos from several camera
   positions (5 correct + 5 wrong) before anything may become `verified`.

**Sticker rule:** do not re-glue a sticker after storing the reference. If you do, run
`python vision\rectify.py --store-reference <new photo>` again (a move below about 0.7 cm is not detected).

**Camera placement guide (2026-12-13, NOT VERIFIED: assumed 70 deg field of view, Ahmed's approximate sizes, pinhole
computation through the real gate code; `python vision\placement_guide.py`, details in `docs/MARKER_PLACEMENT.md`):**
- Lens in front of the middle of the panel, about 13 cm above the bottom edge of the acrylic; reference photo straight
  on at about 45 cm (30.5 px/cm, marker about 91 px).
- Straight camera: the whole acrylic fits from 37.8 cm; stickers + cards fit from 34.5 cm; markers >= 60 px up to
  68.6 cm. All gates pass from 34.5 to 68.5 cm.
- With pitch 15 + yaw 10 + roll 5 together (every sign): 41 - 59.5 cm; aimed also up to 3 cm off centre: 50 - 57.5 cm.
  Aim for 45-55 cm on a fixed stand. The limit near is the 1080 px picture height (square panel, wide picture).
- "25% closer" than a 45 cm reference (34 cm) loses the top stickers when the camera is also tilted: that answers
  error, never a wrong valid.
- `python vision\rectify.py --live --camera 0 --width 1920 --height 1080` on the real machine gives the real limits
  (where the status line changes from OK to a reason); they replace these numbers.
