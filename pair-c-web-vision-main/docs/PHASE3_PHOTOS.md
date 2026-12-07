# Phase 3 - what we need before writing the image check

Status: WAITING for the printed markers, the reference picture and the photos. Marker choice: done (A).
The pipeline code exists (vision/image_validator.py) but every threshold is null, so it ALWAYS answers
error until we choose the thresholds together from vision/score_test_images.py on our real photos.

## 1. Camera placement (do this once, before any photo)
1. Put the laptop in ONE fixed place where the built-in camera sees the whole finished 3x3 picture.
   Mark the laptop's position on the table with tape, and mark the screen angle (for example a
   piece of tape on the hinge), so it is the same at the demo.
2. Run `python vision\take_photo.py test_position` and look at the preview: the whole picture must
   be inside the frame, with some empty space around it, not cut at the edges.
3. Same distance every time. Write the distance (camera to board, in cm, measured with a ruler)
   here: ______ cm. Do NOT guess it.
4. Avoid a window or a lamp behind the board or reflected in it.
5. Do not move the laptop or the board between photos. If it moves, put it back on the tape marks.

## 2. Board detection: CHOSEN = A, four ArUco markers (Mohamed, 2026-11-21)
Sheet: `python vision\make_markers.py` -> `vision/markers/aruco_markers_A4.png` (DICT_4X4_50, IDs 0-3, 30 mm).
Glue (as the camera sees the board): ID 0 top-left, ID 1 top-right, ID 2 bottom-right, ID 3 bottom-left,
outside the picture area, flat, keeping the white border. Glue them BEFORE taking the test photos.
IMPORTANT: put each marker diagonally OUTSIDE its corner so that the marker's INNER corner touches the
picture's corner exactly (the code uses those 4 inner corners as the picture's corners):

    [0]           [1]
       +---------+
       | picture |
       +---------+
    [3]           [2]

This way we do not need the board size: the picture's shape is taken from reference.png.
If the board's frame makes this impossible, tell Claude and measure the real gap instead.

Options that were considered:
- **A. Four printed ArUco markers** (recommended): four small black-and-white squares glued at the
  four corners of the board, outside the picture area. OpenCV finds them reliably even with
  some tilt, and each marker has its own number, so we always know which corner is which.
  We will give you a printable PDF/PNG sheet. Needs: space at the four corners, about 3 cm x 3 cm each.
- **B. The board's outline**: OpenCV looks for the biggest 4-sided shape. No printing needed,
  but it fails more easily if the board edge has low contrast with the table, under glare,
  or if a hand or a cable crosses the edge.

## 3. Questions for Pair B (ask them, do not guess)
1. Outside size of the board / frame that holds the finished picture (width x height, cm).
2. Size of one piece (width x height, cm), and the gap between pieces, if any.
3. How the 3 machine columns map to the picture: is machine column 1 the LEFT column of the picture
   as the camera sees it? Which piece is at the top of a column: the first dropped or the last?
4. Is there free space at the four corners of the board for markers (option A)?
5. Can a piece end up rotated in the machine, or does the drop always keep it upright?
6. Where will the board be during the demo, relative to the laptop?

## 4. Photo checklist
File names and what each photo shows: `vision/test_images/README.md`.
The correct picture: `vision/reference/README.md`.
