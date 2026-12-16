# Marker placement and camera placement (2026-12-13)

Drawing: `docs/MARKER_PLACEMENT.png` (front view with sizes in cm). Rebuild it:
`python vision\placement_guide.py`.
Measurements: Ahmed's APPROXIMATE numbers (`docs/MACHINE_MEASUREMENTS.md`), not measured by Pair C. The stickers are
**not glued yet**.

## Stickers (for Ahmed, with a ruler)

1. Print `vision\markers\aruco_markers_A4.png` at 100% ("Actual size", not "Fit to page") on **matte** paper. Measure
   the 10 cm line on the paper: it must be 10 cm.
2. Cut on the dashed lines: four stickers of **4 x 4 cm** (30 mm black marker + 5 mm white border).
3. **Left and right:** centre each sticker in its 5 cm outer strip, with about 0.5 cm free on each side. Measure the
   strip at the sticker height and centre the sticker in what you measure.
4. **Top stickers (TL, TR):** top edge of the sticker **3 cm below the top edge of the acrylic**. Use the same height
   left and right.
5. **Bottom stickers (BL, BR):** bottom edge of the sticker **3 cm above the bottom edge of the acrylic**. Use the same
   height left and right.
6. **IDs, as seen from the front (the camera side):** TL = 0 (left strip, top), TR = 1 (right strip, top),
   BR = 2 (right strip, bottom), BL = 3 (left strip, bottom). The label printed on each sticker says which one it is.
   Keep them upright, not turned.
7. Stick them on the **front** of the acrylic, flat, with no bubbles. Put tape **only on the white border**, never over
   the black marker.
8. Then take and store the reference photo. **Do not re-glue a sticker after storing the reference. If you do, run
   `python vision\rectify.py --store-reference <new photo>` again.** A sticker moved by less than about 0.7 cm is
   NOT detected: the check would then straighten the picture slightly wrong without noticing.

Note: the carriage is above the acrylic and does not touch it. But when the camera is HIGHER than the panel, the carriage
plate can cover the top of the right strip (TR) in the picture. The check still runs with 3 markers ("degraded"); with 2
hidden it answers error.

### Is the proposal right? (checked by Claude against the geometry of the photo)

Yes. I would keep it, with only two additions (already in the steps above):
- Measure each strip where the sticker goes and centre it there. The total width does not add up (28.5 vs 29-30 cm),
  and the photo shows walls between the strips and the channels.
- Use the same height left and right, measured from the ACRYLIC edge, not from the wooden frame.

What I checked:
- **3 cm from the top:** this keeps TR 3.5-6 cm below the carriage in the front view. The stickers stay above the cards,
  which start 8-9 cm below the top.
- **Stickers 1.5 cm lower at the top:** this would only gain about 1.5 cm of usable camera distance. Not worth it.
- **3 cm from the bottom:** the bottom stickers sit next to the bottom cards. The 4 markers span 19.5 cm vertically and
  24.5 cm horizontally, centre to centre, which is wide enough for the straightening.

## Camera placement: NOT VERIFIED (computed, not measured)

**How it was computed.** The camera's field of view is ASSUMED to be 70 degrees across (horizontal), not measured. The
picture is 1920 x 1080. The panel is 29.5 x 29.5 cm (the middle of 29-30). The cards are assumed to stand on the
bottom. The stickers are placed as above.

The script `vision\placement_guide.py` computes where the markers would appear for a camera on a stand. It then runs
the **real** gate code (`rectify.homography`: all stickers in the picture, smallest marker >= 60 px, panel in view,
pose gates, distance 0.6-1.6 x the reference, enlargement <= x1.7). No camera was used.

**Where to put the camera.**
- Put the lens in front of the middle of the panel (14.8 cm from the left edge of the acrylic).
- Put it about **13 cm above the bottom edge of the acrylic**, which is 16.5 cm below the top edge. That is the centre
  of what must be visible: the top of the top stickers down to the bottom of the cards.
- A camera at this height or lower also keeps the carriage away from the TR sticker in the picture.
- Take the **reference photo straight on, at about 45 cm** (lens to acrylic). The scale is then 30.5 px/cm and a marker
  is about 91 px.

Straight camera, plain formulas:

| Condition | Distance |
|---|---|
| The whole 29.5 cm acrylic fits in the 1080 px height | from 37.8 cm |
| The 4 stickers + the 3 card columns fit | from 34.5 cm |
| Every 30 mm marker is at least 60 px | up to 68.6 cm |

Distance range where ALL gates pass (reference photo straight at 45 cm):

| Camera | Range | Too near | Too far |
|---|---|---|---|
| straight, aimed at the centre | **34.5 - 68.5 cm** | a sticker leaves the picture | markers < 60 px |
| pitch +-15 deg only | 37 - 63 cm | sticker out | markers < 60 px |
| yaw +-10 deg only | 37 - 64.5 cm | sticker out | markers < 60 px |
| roll +-5 deg only | 38 - 68.5 cm | sticker out | markers < 60 px |
| pitch 15 + yaw 10 + roll 5 together, every sign | **41 - 59.5 cm** | sticker out | markers < 60 px |
| the same, and aimed up to 3 cm off centre | 50 - 57.5 cm | sticker out | markers < 60 px |

**What this means.**
- Aim for **45-55 cm**, centred, on a fixed stand.
- The tightest limit is the 1080 px **height**: the panel is square and the picture is wide. So the window is narrow
  when the camera is also tilted and badly aimed.
- The target "25% closer" (34 cm from a 45 cm reference) puts the top stickers out of the picture when the camera is
  tilted. That gives a clear error ("panel not fully in view" / markers missing), **never a wrong valid**.

**How `rectify.py --live` confirms it on the real machine.** With the stickers glued and the reference stored:
```
python vision\rectify.py --live --camera 0 --width 1920 --height 1080
```
- It shows the camera picture with the markers it found.
- It prints one status line: `OK`, `OK (DEGRADED: ...)`, or `NOT OK: <reason>`. The reason can be markers missing
  (which ones), too far / markers too small, too close, too oblique, panel not fully in view, blurry, or camera moving.
- Move the camera nearer and farther, and tilt it, and write down where the status changes. Those are the REAL limits.
  They replace the computed table above.
- The angle numbers stay estimates until the camera's field of view is measured.
