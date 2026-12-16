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

## Final numbers (from Ahmed, 2026-12-13, approximate, not measured by me)

Ahmed's second message, with a front photo of the EMPTY machine (`docs/machine_front_ahmed.jpg`). The photo is blurry and
full of reflections: it is used ONLY to see the layout (empty panel, outer strips, carriage), never as a reference
picture for the vision check.

| What | Value (from Ahmed, approximate) |
|---|---|
| Acrylic panel | 29-30 cm wide x 29-30 cm high |
| Outer strips, left and right | 5 cm wide x 29-30 cm high each, empty |
| Puzzle channels | 3, each 5.5 cm wide |
| Walls between puzzle channels | 1 cm each |
| Cards | 4 x 7 cm, 9 cards in 3 columns |
| Carriage | travels on the rail ABOVE the acrylic; near HOME it is above the right outer strip; it does not touch the acrylic; nothing physically covers the sticker places |

### Consistency check (Claude)

- **Width does not add up.** 5 + 3 x 5.5 + 2 x 1 + 5 = **28.5 cm**, but the panel is 29-30 cm. **0.5-1.5 cm is
  missing.**
- **The photo shows 4 inner walls, not 2.** There is a wall between each outer strip and channel 1 / channel 3, plus the
  2 walls between channels. Measured roughly on the photo (scale from the panel width, blur and perspective included):
  - top edge: left strip about 4.9 cm, middle part about 19.3 cm, right strip about 5.4 cm;
  - bottom edge: about 5.2 / 19.0 / 5.3 cm.
  
  So the middle part (3 channels + walls) is about 19 cm, not 18.5 cm. The likely reason is the 2 extra walls (about
  0.5 cm each) or channels about 5.7 cm wide. The photo is too blurry to decide.
- **The height cannot be checked on the photo.** The photo was taken from above at an angle: the top edge is 1046 px
  wide and the bottom edge 988 px. The panel looks about 0.94 as high as wide, which fits a square panel seen from
  above.
- **Room above the cards:** 3 cards = 21 cm, so if the cards stand on the bottom, there is 8-9 cm of empty channel above
  them. The top stickers (3-7 cm from the top) are above the cards.
- **What this changes:** almost nothing for the stickers. Each sticker is centred in its own strip, so Ahmed should
  measure the strip at the sticker height and centre the sticker in what he measures. Do not compute the position from
  the total width.
- **Carriage, "nothing obstructs" vs the first message "may hide the right markers near HOME":** both can be true.
  Physically the carriage does not cover the stickers. In the PICTURE, a camera placed higher than the panel looks down
  past the carriage, so the carriage (in front of and above the acrylic) can still cover the top of the right strip. On
  the photo the bottom of the carriage is about 0.5-3 cm above the top edge of the acrylic, and the TR sticker starts
  3 cm below that edge. The degraded mode (3 markers) stays.
- **Blue LED strip:** the photo shows a blue LED strip glowing behind the top of channel 3. It is not on a sticker place,
  but it can add glare at the top of channel 3.

### Intended, NOT VERIFIED (Ahmed's words: "intended behavior rather than a confirmed runtime result")

- After the ninth DROP, the carriage **should** stay at column 3 during VALIDATING.
- If the far-end GP18 limit switch fires, the carriage **should** stop and return toward HOME.
- The whole automatic validation / return sequence has **not** been run on the machine. The camera check does not rely
  on either point: TR or BR hidden = degraded (still checked), 2 hidden = error.

Stored in `vision/vision_config.json` -> `machine` (`panel_cm`, `channel_cm`, `divider_cm`, `sticker_placement`).
Placement: `docs/MARKER_PLACEMENT.md` and `docs/MARKER_PLACEMENT.png`.
