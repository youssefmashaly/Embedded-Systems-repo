# vision/test_images/ - real board photos (Phase 3)

Take every photo with `python vision\take_photo.py <name>`. Use the names below so the tests know
what each photo should give. Cells are numbered 1-9 row by row, as seen in the reference picture:

    1 2 3
    4 5 6
    7 8 9

Before you start: fix the camera position (see "Camera placement" in the Phase 3 notes in
docs/PHASE3_PHOTOS.md) and do NOT move the laptop or the board between photos.
No people / faces in the photos: they are committed to git and go in the report.

| # | Name | What is in front of the camera | Expected result |
|---|------|--------------------------------|-----------------|
| 1-5 | `valid_01` ... `valid_05` | correct finished board, normal room light (take them a few minutes apart, lift and put back the board once in between) | valid |
| 6-7 | `invalid_cells-5_wrongpiece_01`, `_02` | correct board, but cell 5 has a WRONG piece (a piece not from this picture, e.g. a blank card or a piece from another picture) | invalid, cell 5 |
| 8-9 | `invalid_cells-2-4_swap_01`, `_02` | correct board with the pieces of cell 2 and cell 4 swapped | invalid, cells 2 and 4 |
| 10 | `invalid_cells-1-9_swap_01` | pieces of cell 1 and cell 9 swapped | invalid, cells 1 and 9 |
| 11 | `invalid_cells-7_rotated_01` | piece in cell 7 turned 180 degrees (ONLY if the machine can hold a piece rotated; otherwise skip) | invalid, cell 7 |
| 12 | `dim_01` | correct board, room lights off / dim | error or valid, never invalid |
| 13 | `glare_01` | correct board, phone torch or desk lamp shining on it to make a bright reflection | error or valid, never invalid |
| 14 | `error_emptyboard_01` | the board with NO pieces in it | error |
| 15 | `error_noboard_01` | camera pointed at the empty table / no board in view | error |
| 16 | `error_covered_01` | correct board, with a sheet of paper covering about one third of it | error |

If a photo name changes (for example other cells), keep the pattern: `invalid_cells-<a>-<b>_<what>_<nn>`.
