# Vision success criteria (the contract)

What the camera check must answer, and how we test it. It applies to `vision/puzzle_validator.py` + `vision/cards.py`,
region profile `camera` (1920x1080), tiles in `vision/reference/tiles/` (from the clean single-card photos).

**Status (2026-12-16): NOT VERIFIED.** The thresholds (`vision_config.json`, section `provisional_cards`) have
`verified: false`, so every live camera check answers `error` to the Pico. Section 10 lists the first real photos.

## 1. The three results

| Result | Meaning | Pico shows |
|---|---|---|
| `valid` | All 9 cells show their own card, the right way up, clearly enough to be sure. | WIN |
| `invalid` | The picture is readable, and at least one cell is wrong: another card, a turned card, a foreign card or no card. The answer lists the wrong cells. | LOSE |
| `error` | The picture cannot be trusted: camera problem, black or frozen picture, a card hidden by glare while no other cell is surely wrong, empty board where no card is found at all, card outside the picture, thresholds not verified. | CAMERA_ERROR (the Pico can retry) |

Rule changed on 2026-12-16 (approved by Youssef): a MISSING card is now `invalid` (it was `error`).

Every answer also says `"mirrored": true / false`. Each picture is tried as it is and flipped left-right. A puzzle that
is physically built in mirror order is wrong in both and gives `invalid`. If both orientations fitted one picture, the
answer would be `error`.

## 2. Priority

1. A wrong puzzle must NEVER be reported `valid` (zero false valid).
2. A correct puzzle must not be called `invalid`. If the check is not sure it tries again, then says `error`.
3. Reflections are NORMAL. The check must read through them as far as possible; a cell that is really hidden is
   "uncertain", never "pass".

## 3. How far a correct puzzle may be disturbed

The design targets (100%) and the measured point where each disturbance stops working are in `docs/TOLERANCES.md`
(one factor at a time, and all together) with curves in `docs/tolerance_curves.svg`. Plain summary: haze, thin streaks,
small bright spots, colour and brightness changes, noise, moderate blur and small camera moves are fine. The weak point
is a large, nearly white window reflection that covers a card: the card cannot be seen, so the answer is `error`.

## 4. Must fail

| Case | Required result |
|---|---|
| Any two cards swapped; columns in another order; mirror order | never `valid`; `invalid` with the wrong cells when readable |
| A card turned 90 / 180 / 270 degrees | same |
| A foreign or blank card | same. A blank card so bright that it is pure white looks like glare: `error` |
| A card missing, one or two columns empty | same |
| Empty board, black / frozen picture, card hidden | `error` |

An old-print card (folder `archive_old_cards`) in its own cell counts as the right card: it is the same drawing.
Cards are recognised by their drawing more than by their colour.

## 5. How it is checked (SYNTHETIC pictures: they test the code, not the machine)

- `python vision\tolerance_report.py`: about 17,000 computer-made pictures (every card in every cell x 4 turns, all 36
  swaps, all column orders, mirror order, missing cards, empty columns, random orders, foreign cards, the correct puzzle
  under every disturbance), writes `docs/TOLERANCES.md`.
- `tests/test_puzzle_validator.py`: the decision rules + drawn pictures in both orientations.
- `tests/test_vision_acceptance.py`: the older picture set (old cards, old region), still checked with the new rules.
- `tests/test_camera_watch.py`: the live loop with a fake camera (stale, frozen, black, lost, hanging camera).

## 6. Real photos: what is needed before `verified` may become true

Photos go in `vision/test_images/` (names in its README.md). Each is tested as taken AND flipped.

- At least 5 correct and 5 wrong REAL photos, taken with the demo laptop on the demo machine.
- Correct photos: `valid` (or `error` if really unreadable), never `invalid`.
- Wrong photos: `invalid` with the right cells, never `valid`.
- Then a run with the live camera and the real Pico, done by the team.

The thresholds must also be confirmed on photos that were NOT used to choose them (see section 10).

# History (older versions, kept for the report)

Sections 7 and 8 describe the OLD matcher, cards and reference. Section 9 describes the 4 marker stickers: that idea is
DROPPED (`rectify.enabled` stays `false`; the code is kept).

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

# Current results

## 10. First real photos (2026-12-16, taken by Youssef, checked from files by Claude)

Every photo was checked as taken and flipped left-right: same answer both ways, and the mirrored flag was right whenever
cards were recognised. One picture per check, no retries. "Lowest" = weakest cell (0.48 is needed, 0.58 for cell 5).

| Photo | Answer | Detail |
|---|---|---|
| new reference `machine_correct_hw_01` | valid | lowest 0.79 |
| `correct_old_background_01` | valid | lowest 0.77 |
| `correct_01_same` | valid | lowest 0.84 |
| `correct_02_strong_glare` | valid | lowest 0.49: only just enough |
| `correct_03_shadow` | valid | lowest 0.77 |
| `correct_04_far_extreme` | error | cards less than half the expected size: not found |
| `correct_05_far_moderate` | valid | lowest 0.66 |
| `correct_06_left` | valid | lowest 0.52: close to the limit |
| `correct_07_right` | valid | lowest 0.78 |
| `correct_08_tilt_extreme` | error | cell 1 outside the picture, glare on cell 3 |
| `correct_09_tilt_mild` | valid | lowest 0.74 |
| `wrong_1_swap_1_4` | invalid | cells 1, 4 |
| `wrong_2_swap_1_3` | invalid | cells 1, 3 |
| `wrong_3_logo_upside_down` | invalid | cell 5 turned by 180 degrees |
| `wrong_4_columns_1_3` | invalid | cells 1, 3, 4, 6, 7, 9 |
| `error_dark`, `error_empty` | error | no card recognised |

**Why this is not yet "verified":** there are only 4 wrong photos (5 are needed); none shows a missing card, an empty
column, a foreign card or a 90 degree turn; photos 02 and 06 had a small influence on the limit 0.48 and on the search
range, so they are not independent evidence; the live camera loop and the real Pico have not been tested.

