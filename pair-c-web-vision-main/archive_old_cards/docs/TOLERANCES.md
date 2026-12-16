# Vision tolerances - SYNTHETIC (not evidence for the real machine)

Made by `python vision\tolerance_report.py` on 2026-12-12. Pictures: re-drawn from `vision/reference/machine_correct_01.jpg`, the SAME photo the reference tiles were cut from, perturbed in software and resized to 480x640 (laptop-camera-like). 1095 pictures in 307 s.
**SYNTHETIC: this shows what the code tolerates on computer-made pictures. It is NOT proof on the real machine,** and the candidate thresholds below are NOT written to vision_config.json (step 6 takes thresholds only from real photos).

Scores (vision/matching.py): `hist` colour histogram 0..1, `layout` 12x20 Lab grid correlation -1..1, `margin` = own combined - best other tile. Correct = lowest of the 9 slices of the correct picture. Wrong = highest of the wrong slices (vs the tile of their position) over the 14 wrong pictures (7 swaps, 3 x 180 deg, 2 x 90 deg, 2 blank cards).

Design targets at 100%: tilt_deg 8.0, shift_x_frac 0.15, stack_y_frac 0.12, cut_frac 0.1, scale 0.1, perspective_frac 0.03, brightness 40.0, contrast 0.25, gamma 1.4, blur_frac 0.02, noise 8.0, glare_area 0.1.

## 1. Gap per level (all conditions of the level pooled)

| level | correct: min hist | min layout | min margin | wrong: max hist | max layout | max margin | wrong slices inside the correct box | gap? | layout alone? | correct picture errors |
|---|---|---|---|---|---|---|---|---|---|---|
| none | 0.93 | +0.88 | +0.37 | 0.96 | +0.42 | +0.25 | 0 / 21 | YES | yes | 0 / 1 |
| 50% | 0.74 | +0.53 | +0.19 | 0.98 | +0.43 | +0.26 | 0 / 504 | YES | yes | 0 / 24 |
| 100% | 0.65 | +0.22 | +0.01 | 0.98 | +0.44 | +0.26 | 186 / 504 | NO | no | 0 / 24 |
| 150% | 0.58 | +0.08 | -0.11 | 0.98 | +0.43 | +0.26 | 375 / 460 | NO | no | 2 / 24 |

## 2. Trade-off: layout threshold vs pictures accepted (hist >= 0.66, margin >= +0.00)

Each cell: correct pictures accepted / pictures, then WRONG pictures accepted / wrong pictures. Prefer a threshold with 0 wrong accepted everywhere; a correct picture that is not accepted costs a retry (and ends as error after 3 retries), a wrong one accepted would be a false win.

| layout >= | none | 50% | 100% | 150% |
|---|---|---|---|---|
| +0.20 | 1/1, wrong 4/14 | 24/24, wrong 93/336 | 23/24, wrong 87/336 | 20/24, wrong 70/336 |
| +0.25 | 1/1, wrong 4/14 | 24/24, wrong 78/336 | 23/24, wrong 76/336 | 20/24, wrong 52/336 |
| +0.30 | 1/1, wrong 1/14 | 24/24, wrong 24/336 | 23/24, wrong 23/336 | 19/24, wrong 22/336 |
| +0.35 | 1/1, wrong 1/14 | 24/24, wrong 24/336 | 22/24, wrong 19/336 | 19/24, wrong 15/336 |
| +0.40 | 1/1, wrong 1/14 | 24/24, wrong 8/336 | 22/24, wrong 8/336 | 19/24, wrong 6/336 |
| +0.45 | 1/1, wrong 0/14 | 24/24, wrong 0/336 | 22/24, wrong 0/336 | 18/24, wrong 0/336 |
| +0.50 | 1/1, wrong 0/14 | 24/24, wrong 0/336 | 22/24, wrong 0/336 | 17/24, wrong 0/336 |
| +0.55 | 1/1, wrong 0/14 | 23/24, wrong 0/336 | 22/24, wrong 0/336 | 17/24, wrong 0/336 |
| +0.60 | 1/1, wrong 0/14 | 23/24, wrong 0/336 | 22/24, wrong 0/336 | 17/24, wrong 0/336 |
| +0.65 | 1/1, wrong 0/14 | 23/24, wrong 0/336 | 20/24, wrong 0/336 | 17/24, wrong 0/336 |
| +0.70 | 1/1, wrong 0/14 | 21/24, wrong 0/336 | 20/24, wrong 0/336 | 15/24, wrong 0/336 |
| +0.75 | 1/1, wrong 0/14 | 20/24, wrong 0/336 | 20/24, wrong 0/336 | 15/24, wrong 0/336 |
| +0.80 | 1/1, wrong 0/14 | 20/24, wrong 0/336 | 20/24, wrong 0/336 | 13/24, wrong 0/336 |

**Candidate SYNTHETIC thresholds (NOT verified, NOT in vision_config.json):** hist >= 0.66 AND layout >= +0.50 AND margin >= +0.00 (layout = lowest value with 0 wrong accepted at every level + 0.05 safety).

## 3. Per perturbation: correct picture verdict and wrong pictures accepted (candidate thresholds above)

| perturbation | 50% | 100% | 150% |
|---|---|---|---|
| none | VALID, wrong accepted 0/14 (min layout +0.88) | | |
| tilt_deg + | VALID (min hist 0.92 layout +0.85), wrong accepted 0/14 | VALID (min hist 0.93 layout +0.91), wrong accepted 0/14 | VALID (min hist 0.91 layout +0.69), wrong accepted 0/14 |
| tilt_deg - | VALID (min hist 0.93 layout +0.86), wrong accepted 0/14 | VALID (min hist 0.92 layout +0.87), wrong accepted 0/14 | VALID (min hist 0.92 layout +0.79), wrong accepted 0/14 |
| shift_x_frac + | VALID (min hist 0.94 layout +0.86), wrong accepted 0/14 | VALID (min hist 0.92 layout +0.86), wrong accepted 0/14 | VALID (min hist 0.92 layout +0.87), wrong accepted 0/14 |
| shift_x_frac - | VALID (min hist 0.94 layout +0.90), wrong accepted 0/14 | VALID (min hist 0.91 layout +0.94), wrong accepted 0/14 | VALID (min hist 0.91 layout +0.91), wrong accepted 0/14 |
| stack_y_frac + | VALID (min hist 0.93 layout +0.91), wrong accepted 0/14 | VALID (min hist 0.90 layout +0.89), wrong accepted 0/14 | VALID (min hist 0.92 layout +0.88), wrong accepted 0/14 |
| stack_y_frac - | VALID (min hist 0.93 layout +0.89), wrong accepted 0/14 | VALID (min hist 0.93 layout +0.88), wrong accepted 0/14 | VALID (min hist 0.92 layout +0.86), wrong accepted 0/14 |
| cut_frac + | VALID (min hist 0.88 layout +0.87), wrong accepted 0/14 | VALID (min hist 0.91 layout +0.80), wrong accepted 0/14 | VALID (min hist 0.91 layout +0.65), wrong accepted 0/14 |
| cut_frac - | VALID (min hist 0.93 layout +0.91), wrong accepted 0/14 | VALID (min hist 0.92 layout +0.91), wrong accepted 0/14 | VALID (min hist 0.93 layout +0.91), wrong accepted 0/14 |
| scale + | VALID (min hist 0.87 layout +0.88), wrong accepted 0/14 | VALID (min hist 0.93 layout +0.82), wrong accepted 0/14 | VALID (min hist 0.90 layout +0.85), wrong accepted 0/14 |
| scale - | VALID (min hist 0.92 layout +0.87), wrong accepted 0/14 | VALID (min hist 0.88 layout +0.88), wrong accepted 0/14 | ERROR (pieces missing: column 2 holds about 2.5 pieces, expected 3), wrong accepted 0/14, 14 wrong -> error |
| perspective_frac + | VALID (min hist 0.93 layout +0.89), wrong accepted 0/14 | VALID (min hist 0.92 layout +0.87), wrong accepted 0/14 | VALID (min hist 0.91 layout +0.84), wrong accepted 0/14 |
| perspective_frac - | VALID (min hist 0.90 layout +0.87), wrong accepted 0/14 | VALID (min hist 0.94 layout +0.85), wrong accepted 0/14 | VALID (min hist 0.90 layout +0.86), wrong accepted 0/14 |
| brightness + | VALID (min hist 0.93 layout +0.88), wrong accepted 0/14 | VALID (min hist 0.83 layout +0.87), wrong accepted 0/14 | VALID (min hist 0.85 layout +0.85), wrong accepted 0/14 |
| brightness - | VALID (min hist 0.90 layout +0.89), wrong accepted 0/14 | VALID (min hist 0.89 layout +0.87), wrong accepted 0/14 | VALID (min hist 0.83 layout +0.87), wrong accepted 0/14 |
| contrast + | VALID (min hist 0.83 layout +0.88), wrong accepted 0/14 | VALID (min hist 0.71 layout +0.89), wrong accepted 0/14 | not valid (min hist 0.61 layout +0.88), wrong accepted 0/14 |
| contrast - | VALID (min hist 0.83 layout +0.90), wrong accepted 0/14 | VALID (min hist 0.76 layout +0.90), wrong accepted 0/14 | VALID (min hist 0.71 layout +0.87), wrong accepted 0/14 |
| gamma + | VALID (min hist 0.87 layout +0.89), wrong accepted 0/14 | VALID (min hist 0.83 layout +0.82), wrong accepted 0/14 | VALID (min hist 0.73 layout +0.84), wrong accepted 0/14, 2 wrong -> error |
| gamma - | VALID (min hist 0.82 layout +0.82), wrong accepted 0/14 | VALID (min hist 0.87 layout +0.88), wrong accepted 0/14 | VALID (min hist 0.75 layout +0.88), wrong accepted 0/14 |
| blur_frac | VALID (min hist 0.94 layout +0.88), wrong accepted 0/14 | VALID (min hist 0.91 layout +0.86), wrong accepted 0/14 | VALID (min hist 0.88 layout +0.76), wrong accepted 0/14 |
| noise | VALID (min hist 0.87 layout +0.84), wrong accepted 0/14 | VALID (min hist 0.81 layout +0.83), wrong accepted 0/14 | not valid (min hist 0.67 layout +0.48), wrong accepted 0/14 |
| glare_area | VALID (min hist 0.92 layout +0.71), wrong accepted 0/14 | VALID (min hist 0.86 layout +0.61), wrong accepted 0/14 | not valid (min hist 0.79 layout +0.43), wrong accepted 0/14 |
| combined mix 1 | VALID (min hist 0.74 layout +0.69), wrong accepted 0/14 | VALID (min hist 0.78 layout +0.64), wrong accepted 0/14 | not valid (min hist 0.78 layout +0.29), wrong accepted 0/14 |
| combined mix 2 | VALID (min hist 0.86 layout +0.53), wrong accepted 0/14 | not valid (min hist 0.65 layout +0.22), wrong accepted 0/14 | not valid (min hist 0.58 layout +0.08), wrong accepted 0/14 |
| combined mix 3 | VALID (min hist 0.77 layout +0.70), wrong accepted 0/14 | not valid (min hist 0.81 layout +0.34), wrong accepted 0/14 | ERROR (pieces look +51% wider than calibrated (0.377 vs 0.249 of th), wrong accepted 0/14, 14 wrong -> error |

## 4. Achievable range with the candidate thresholds (SYNTHETIC)

Highest tested level at which the correct picture is still VALID in every direction / mix, and no wrong picture is accepted. Below 50%% = not valid even at half the design target.

| perturbation | 100% target | highest level still VALID with 0 wrong accepted |
|---|---|---|
| tilt_deg | 8.0 | 150% |
| shift_x_frac | 0.15 | 150% |
| stack_y_frac | 0.12 | 150% |
| cut_frac | 0.1 | 150% |
| scale | 0.1 | 100% |
| perspective_frac | 0.03 | 150% |
| brightness | 40.0 | 150% |
| contrast | 0.25 | 100% |
| gamma | 1.4 | 150% |
| blur_frac | 0.02 | 150% |
| noise | 8.0 | 100% |
| glare_area | 0.1 | 100% |
| combined | all at once | 50% |

