# vision/test_images/ - real photos of the machine

Take photos with `python vision\take_photo.py <name>` (stop the server first: only one program can use the camera).
The START of the name tells the tests what is right. Every photo is tested as taken and flipped left-right.
Cells are numbered row by row, as in the reference picture:

    1 2 3
    4 5 6
    7 8 9

| Name starts with | What is in front of the camera | Expected |
|---|---|---|
| `correct_` (or `valid_`) | correct puzzle, any light, glare or small camera move | `valid`; `error` only if really unreadable; never `invalid` |
| `wrong_` (or `invalid_`) | readable photo, wrong puzzle: swap, turned card, foreign card, missing card, empty column | `invalid`, never `valid` |
| `error_` | dark, covered, or empty board | `error` |

Useful next photos: one card missing, one column empty, a foreign card, a card turned 90 degrees, and correct puzzles
with a strong window reflection. Say in the name what was done, for example `wrong_5_missing_7`.

No people / faces in photos that are committed to git. `synthetic_manifest.json` belongs to the computer-made pictures.
