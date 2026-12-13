# Machine measurements

**From Ahmed, 2026-12-13, not measured by me (Youssef).** Stored as values in `vision/vision_config.json` -> `machine`
and used as sanity checks. Nothing here was measured with a ruler by Pair C.

| What | Value (from Ahmed) |
|---|---|
| Each outer (unused) acrylic column, left and right | 5 cm wide x 29-30 cm high |
| Each card | 4 cm wide x 7 cm high (ratio 4 / 7 = 0.571) |
| Marker sticker | 4 x 4 cm; fits in each 5 cm column, one at the top and one at the bottom; the LEFT column is better |
| Carriage | can sometimes reach or overlap the RIGHT empty column near HOME; the LEFT empty column is generally not reached (limit switch). The right-hand markers (TR, BR) may be hidden at the moment of the check |

## What Pair C derived from them (computed by Claude on `vision/reference/machine_correct_new_01.jpg`)

| Quantity | Value | How |
|---|---|---|
| Card width on the photo | 145.0 px | calibrated `piece_width_u` x panel width (column widths 149 / 145 / 144 px) |
| Card height on the photo | 236.7 px | calibrated `card_h_u` x panel height (stack height / 3: 237.3 / 236.7 / 236.0 px) |
| Ratio on the photo | 0.613 | 145.0 / 236.7 |
| Scale | 36.3 px/cm from the width, 33.8 px/cm from the height, **35.0 px/cm** mean | |
| 30 mm marker on the reference | about 105 px (101-109 px with the two scales) | 3.0 cm x 35 px/cm |
| 40 mm sticker (marker + 5 mm white border) | about 140 px | |
| 5 cm outer column | about 175 px | |

**Which ratio fits the reference photo better: 0.61.** With the ratio 0.61 the three columns count 3.00 / 2.99 / 2.98
cards; with Ahmed's 0.571 (and no calibrated card height) they count 2.80 / 2.80 / 2.79. The 9 single-card photos give
0.54-0.64 (median 0.60). The code keeps 0.61 (what the camera SEES); 0.571 is kept as the physical value.

**Why they differ (about 7%, not proven which part is which):**
- in a stack, cards overlap by 0-8 px at the seams (measured on the reference), so the visible height per card
  (stack height / 3) is a few px shorter than one card;
- the camera does not look exactly straight at the panel: vertical lengths are a little foreshortened;
- the measured card width includes a few px of edge blur, shadow and tilt;
- hand-cut or printed cards may not be exactly 4 x 7 cm.
A ruler on the real cards and a photo taken straight on would settle it.

## Consequences used in the code

- Marker sheet: sticker 40 x 40 mm = 30 mm marker + 5 mm white border (`python vision\make_markers.py`). No 40 mm
  marker.
- `rectify.py --store-reference` refuses a reference photo whose markers are not about 3.0 cm x 35 px/cm (+-20%).
- The right-hand markers may be hidden by the carriage: with exactly one marker missing the picture is straightened
  from the other 3 ("degraded", the answer says which one); with 2 or fewer missing it is an error.
- A 4 cm sticker centred in a 5 cm column leaves about 0.5 cm (17 px) to the card columns, while the straightened
  canvas reaches 30 px past the panel edge: the sticker's white border enters the canvas by about 12 px. Checked on
  the SYNTHETIC stickers: the counts stay 3.00 / 2.99 / 2.98 and the answer stays `valid`.
