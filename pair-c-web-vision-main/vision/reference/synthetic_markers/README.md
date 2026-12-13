# SYNTHETIC marker reference (NOT a real photo)

`machine_correct_new_01_SYNTHETIC_markers.png` = the reference photo `../machine_correct_new_01.jpg` with the 4 ArUco
markers DRAWN on it by `vision/synth.py` (`draw_markers`), at positions chosen by Claude on the two outer channels
(TL/BL left, TR/BR right, 90 px). No real markers exist yet. The marker positions in `vision_config.json` ->
`rectify` -> `reference` were stored from this picture (`synthetic: true`).

Replace it: glue the printed markers on the machine, take a new reference photo at 1920x1080, then follow the
rebuild plan in `docs/VISION_SUCCESS_CRITERIA.md` (`rectify.py --store-reference`, `pick_regions`,
`segmentation --calibrate`, `make_tiles`).
