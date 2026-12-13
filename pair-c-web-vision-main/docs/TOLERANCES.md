# Vision tolerances - SYNTHETIC (not evidence for the real machine)


> **Note (2026-12-13, written by hand after this run):** this report scores each picture with raw numbers only. It does
> NOT apply the validator's retry / borderline band or the "cut uncertain" rule. The thresholds actually set in
> `vision_config.json` -> `provisional_synthetic` are hist >= 0.65 (not 0.71: hist never separates a wrong card here,
> and 0.71 put one correct all-factors-50% picture in the borderline band), layout >= +0.55, margin >= 0.
> End to end (`tests/test_vision_acceptance.py`): 89 of 89 synthetic pictures meet the contract. "combined mix 1" at
> 100% (raw layout +0.41 below) answers `error` in the validator (cut uncertain, own tile still best), which the
> contract allows. SYNTHETIC only, NOT VERIFIED on real photos.

Made by `python vision\tolerance_report.py` on 2026-12-13. Pictures: re-drawn from `vision/reference/machine_correct_new_01.jpg` (PROVISIONAL reference, profile camera) with the cards taken from the reference tiles (tiles 4-9 repainted where the photo has a reflection), perturbed in software, 1920x1080. 1520 pictures in 403 s.
**SYNTHETIC: this shows what the code tolerates on computer-made pictures. It is NOT proof on the real machine,** and the candidate thresholds below are NOT written to vision_config.json (step 6 takes thresholds only from real photos).

Scores (vision/matching.py): `hist` colour histogram 0..1, `layout` 12x20 Lab grid correlation -1..1, `margin` = own combined - best other tile. Correct = lowest of the 9 slices of the correct picture. Wrong = highest of the wrong slices (vs the tile of their position) over the 14 wrong pictures (19 wrong pictures: swaps, 180 / 90 deg turns, blank and foreign cards).

Design targets at 100%: tilt_deg 8.0, shift_x_frac 0.15, stack_y_frac 0.12, cut_frac 0.05, scale 0.1, perspective_frac 0.03, brightness 40.0, contrast 0.25, gamma 1.4, blur_frac 0.02, noise 8.0, glare_area 0.1, reflection 0.4.

## 1. Gap per level (all conditions of the level pooled)

| level | correct: min hist | min layout | min margin | wrong: max hist | max layout | max margin | wrong slices inside the correct box | gap? | layout alone? | correct picture errors |
|---|---|---|---|---|---|---|---|---|---|---|
| none | 0.96 | +0.96 | +0.40 | 0.97 | +0.42 | +0.19 | 0 / 29 | YES | yes | 0 / 1 |
| 50% | 0.72 | +0.70 | +0.25 | 0.98 | +0.43 | +0.20 | 0 / 720 | YES | yes | 0 / 25 |
| 100% | 0.75 | +0.41 | +0.10 | 0.98 | +0.44 | +0.21 | 24 / 687 | NO | no | 1 / 25 |
| 150% | 0.71 | +0.42 | +0.11 | 0.99 | +0.48 | +0.22 | 14 / 577 | NO | no | 5 / 25 |

## 2. Trade-off: layout threshold vs pictures accepted (hist >= 0.71, margin >= +0.00)

Each cell: correct pictures accepted / pictures, then WRONG pictures accepted / wrong pictures. Prefer a threshold with 0 wrong accepted everywhere; a correct picture that is not accepted costs a retry (and ends as error after 3 retries), a wrong one accepted would be a false win.

| layout >= | none | 50% | 100% | 150% |
|---|---|---|---|---|
| +0.20 | 1/1, wrong 4/19 | 25/25, wrong 99/475 | 24/25, wrong 92/475 | 20/25, wrong 73/475 |
| +0.25 | 1/1, wrong 4/19 | 25/25, wrong 94/475 | 24/25, wrong 90/475 | 20/25, wrong 68/475 |
| +0.30 | 1/1, wrong 1/19 | 25/25, wrong 29/475 | 24/25, wrong 29/475 | 20/25, wrong 27/475 |
| +0.35 | 1/1, wrong 1/19 | 25/25, wrong 25/475 | 24/25, wrong 24/475 | 20/25, wrong 19/475 |
| +0.40 | 1/1, wrong 1/19 | 25/25, wrong 23/475 | 24/25, wrong 24/475 | 20/25, wrong 19/475 |
| +0.45 | 1/1, wrong 0/19 | 25/25, wrong 0/475 | 23/25, wrong 0/475 | 19/25, wrong 4/475 |
| +0.50 | 1/1, wrong 0/19 | 25/25, wrong 0/475 | 23/25, wrong 0/475 | 19/25, wrong 0/475 |
| +0.55 | 1/1, wrong 0/19 | 25/25, wrong 0/475 | 23/25, wrong 0/475 | 19/25, wrong 0/475 |
| +0.60 | 1/1, wrong 0/19 | 25/25, wrong 0/475 | 22/25, wrong 0/475 | 17/25, wrong 0/475 |
| +0.65 | 1/1, wrong 0/19 | 25/25, wrong 0/475 | 21/25, wrong 0/475 | 17/25, wrong 0/475 |
| +0.70 | 1/1, wrong 0/19 | 25/25, wrong 0/475 | 20/25, wrong 0/475 | 17/25, wrong 0/475 |
| +0.75 | 1/1, wrong 0/19 | 24/25, wrong 0/475 | 20/25, wrong 0/475 | 17/25, wrong 0/475 |
| +0.80 | 1/1, wrong 0/19 | 23/25, wrong 0/475 | 20/25, wrong 0/475 | 16/25, wrong 0/475 |

**Candidate SYNTHETIC thresholds (NOT verified, NOT in vision_config.json):** hist >= 0.71 AND layout >= +0.55 AND margin >= +0.00 (layout = lowest value with 0 wrong accepted at every level + 0.05 safety).

## 3. Per perturbation: correct picture verdict and wrong pictures accepted (candidate thresholds above)

| perturbation | 50% | 100% | 150% |
|---|---|---|---|
| none | VALID, wrong accepted 0/19 (min layout +0.96) | | |
| tilt_deg + | VALID (min hist 0.95 layout +0.96), wrong accepted 0/19 | VALID (min hist 0.95 layout +0.95), wrong accepted 0/19 | VALID (min hist 0.89 layout +0.93), wrong accepted 0/19 |
| tilt_deg - | VALID (min hist 0.94 layout +0.93), wrong accepted 0/19 | VALID (min hist 0.94 layout +0.96), wrong accepted 0/19 | VALID (min hist 0.89 layout +0.90), wrong accepted 0/19 |
| shift_x_frac + | VALID (min hist 0.96 layout +0.96), wrong accepted 0/19 | VALID (min hist 0.96 layout +0.97), wrong accepted 0/19 | VALID (min hist 0.92 layout +0.95), wrong accepted 0/19 |
| shift_x_frac - | VALID (min hist 0.96 layout +0.97), wrong accepted 0/19 | VALID (min hist 0.96 layout +0.95), wrong accepted 0/19 | VALID (min hist 0.88 layout +0.97), wrong accepted 0/19 |
| stack_y_frac + | VALID (min hist 0.96 layout +0.96), wrong accepted 0/19 | VALID (min hist 0.96 layout +0.98), wrong accepted 0/19 | VALID (min hist 0.96 layout +0.96), wrong accepted 0/19 |
| stack_y_frac - | VALID (min hist 0.96 layout +0.96), wrong accepted 0/19 | VALID (min hist 0.96 layout +0.96), wrong accepted 0/19 | VALID (min hist 0.94 layout +0.88), wrong accepted 0/19 |
| cut_frac + | VALID (min hist 0.96 layout +0.97), wrong accepted 0/19 | VALID (min hist 0.95 layout +0.88), wrong accepted 0/19 | VALID (min hist 0.95 layout +0.87), wrong accepted 0/19 |
| cut_frac - | VALID (min hist 0.96 layout +0.95), wrong accepted 0/19 | VALID (min hist 0.96 layout +0.95), wrong accepted 0/19 | VALID (min hist 0.96 layout +0.95), wrong accepted 0/19 |
| scale + | VALID (min hist 0.96 layout +0.96), wrong accepted 0/19 | VALID (min hist 0.95 layout +0.95), wrong accepted 0/19 | VALID (min hist 0.90 layout +0.94), wrong accepted 0/19 |
| scale - | VALID (min hist 0.91 layout +0.97), wrong accepted 0/19 | VALID (min hist 0.89 layout +0.99), wrong accepted 0/19 | ERROR (card in cell 7 sits +30% of a card width sideways (limit 30%), wrong accepted 0/19, 17 wrong -> error |
| perspective_frac + | VALID (min hist 0.96 layout +0.96), wrong accepted 0/19 | VALID (min hist 0.93 layout +0.57), wrong accepted 0/19 | VALID (min hist 0.89 layout +0.56), wrong accepted 0/19 |
| perspective_frac - | VALID (min hist 0.96 layout +0.95), wrong accepted 0/19 | VALID (min hist 0.96 layout +0.94), wrong accepted 0/19 | VALID (min hist 0.95 layout +0.88), wrong accepted 0/19 |
| brightness + | VALID (min hist 0.89 layout +0.95), wrong accepted 0/19 | VALID (min hist 0.91 layout +0.94), wrong accepted 0/19, 3 wrong -> error | VALID (min hist 0.92 layout +0.90), wrong accepted 0/19, 3 wrong -> error |
| brightness - | VALID (min hist 0.90 layout +0.99), wrong accepted 0/19 | VALID (min hist 0.87 layout +0.98), wrong accepted 0/19 | VALID (min hist 0.80 layout +0.88), wrong accepted 0/19 |
| contrast + | VALID (min hist 0.83 layout +0.97), wrong accepted 0/19 | VALID (min hist 0.76 layout +0.97), wrong accepted 0/19 | VALID (min hist 0.72 layout +0.97), wrong accepted 0/19 |
| contrast - | VALID (min hist 0.91 layout +0.96), wrong accepted 0/19 | VALID (min hist 0.82 layout +0.96), wrong accepted 0/19, 3 wrong -> error | VALID (min hist 0.77 layout +0.92), wrong accepted 0/19, 3 wrong -> error |
| gamma + | VALID (min hist 0.88 layout +0.93), wrong accepted 0/19, 2 wrong -> error | VALID (min hist 0.80 layout +0.97), wrong accepted 0/19 | not valid (min hist 0.71 layout +0.42), wrong accepted 0/19 |
| gamma - | VALID (min hist 0.79 layout +0.96), wrong accepted 0/19 | VALID (min hist 0.88 layout +0.94), wrong accepted 0/19, 1 wrong -> error | ERROR (pieces missing: column 1 holds about 2.0 pieces, expected 3), wrong accepted 0/19, 19 wrong -> error |
| blur_frac | VALID (min hist 0.95 layout +0.97), wrong accepted 0/19 | VALID (min hist 0.88 layout +0.89), wrong accepted 0/19 | VALID (min hist 0.87 layout +0.85), wrong accepted 0/19 |
| noise | VALID (min hist 0.93 layout +0.96), wrong accepted 0/19 | VALID (min hist 0.88 layout +0.95), wrong accepted 0/19 | VALID (min hist 0.85 layout +0.91), wrong accepted 0/19 |
| glare_area | VALID (min hist 0.88 layout +0.81), wrong accepted 0/19 | VALID (min hist 0.88 layout +0.70), wrong accepted 0/19 | VALID (min hist 0.86 layout +0.58), wrong accepted 0/19 |
| reflection | VALID (min hist 0.88 layout +0.94), wrong accepted 0/19 | VALID (min hist 0.88 layout +0.84), wrong accepted 0/19 | VALID (min hist 0.89 layout +0.77), wrong accepted 0/19 |
| combined mix 1 | VALID (min hist 0.72 layout +0.70), wrong accepted 0/19 | not valid (min hist 0.79 layout +0.41), wrong accepted 0/19, 1 wrong -> error | ERROR (pieces missing: column 1 holds about 2.4 pieces, expected 3), wrong accepted 0/19, 19 wrong -> error |
| combined mix 2 | VALID (min hist 0.89 layout +0.80), wrong accepted 0/19, 3 wrong -> error | VALID (min hist 0.75 layout +0.65), wrong accepted 0/19 | ERROR (card in cell 6 sits -33% of a card width sideways (limit 30%), wrong accepted 0/19, 19 wrong -> error |
| combined mix 3 | VALID (min hist 0.77 layout +0.82), wrong accepted 0/19 | ERROR (pieces missing: column 1 holds about 2.0 pieces, expected 3), wrong accepted 0/19, 19 wrong -> error | ERROR (pieces missing: no stack found in column 1), wrong accepted 0/19, 19 wrong -> error |

## 4. Achievable range with the candidate thresholds (SYNTHETIC)

Highest tested level at which the correct picture is still VALID in every direction / mix, and no wrong picture is accepted. Below 50%% = not valid even at half the design target.

| perturbation | 100% target | highest level still VALID with 0 wrong accepted |
|---|---|---|
| tilt_deg | 8.0 | 150% |
| shift_x_frac | 0.15 | 150% |
| stack_y_frac | 0.12 | 150% |
| cut_frac | 0.05 | 150% |
| scale | 0.1 | 100% |
| perspective_frac | 0.03 | 150% |
| brightness | 40.0 | 150% |
| contrast | 0.25 | 150% |
| gamma | 1.4 | 100% |
| blur_frac | 0.02 | 150% |
| noise | 8.0 | 150% |
| glare_area | 0.1 | 150% |
| reflection | 0.4 | 150% |
| combined | all at once | 50% |

