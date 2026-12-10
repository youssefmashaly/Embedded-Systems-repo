# MG996R positional variant: proposal only (NOT STARTED, not implemented)

> **2026-12-10, confirmed hardware (Ahmed): the carriage is the DC motor on the MD10C (default build). The MG996R only replaces
> the reset-gate SG90 on GP14 (docs/RESET_SERVO_MG996R.md).** This file describes the OPTIONAL, non-default `SERVO_CR` build,
> kept in the tree. Where it says "default", read "optional".

**Status:** NOT STARTED, on purpose. Nothing in the firmware drives a positional servo. The team decides from the options below,
and only after `servo test` ([MOTOR_MG996R.md](MOTOR_MG996R.md)) has shown the unit really is positional.

## Why the current firmware cannot use it as it is

A positional (standard, about 180°) MG996R turns the pulse width into an **angle** and holds it. It is not a speed. The carriage
moves along a rail, so continuous rotation is needed unless the mechanics change. With the CR driver, a positional servo would:
- go to the centre angle at "stop" (neutral);
- go to small angles either side during a move;
- never move the carriage further than the horn can reach;
- trip `FAULT_STALL` (no sonar progress) or the 10 s move timeout.

Those faults are safe, but the result is useless. Open-loop sweeping is not implemented, and must not be added without a decision.

## Options

| # | Option | What changes | Safety consequences | Accuracy consequences |
|---|---|---|---|---|
| A | **Lever/arm with 3 angles.** The servo swings an arm, or a linkage, that places the carriage at column 1/2/3 (and home). | New driver mode: command 4 calibrated pulses, one per position, measured with the sonar and `cal mark`. No speed or ramp: the servo moves at its own internal speed. | The servo moves at **full internal speed** to each angle: no ramp, no low "jog" speed. The limits would stop it only by cutting the pulse. A positional servo **holds** its angle when pulses stop, and its behaviour with no pulse is unknown. Stall current while pushing against a stop. Needs a new fault rule (arm not at the angle within a time) instead of the "progress" rule. | Travel is limited to an arc. The carriage path becomes curved unless the linkage straightens it. Repeatability depends on the servo's internal pot; the backlash is unknown. The sonar must still verify each position (existing VERIFY state). |
| B | **Convert the servo to continuous rotation** (remove the end stop and replace the pot with fixed resistors; a common hobby mod). | No firmware change: the CR driver (already HOST TESTED) applies. Neutral must be trimmed (`servo neutral`). | The mechanical mod risks damaging the servo. Afterwards it behaves like a CR servo: all current CR safety applies. | Same as CR: open-loop speed, position from the sonar only. |
| C | **Buy a CR servo or a geared DC motor** (or go back to the MD10C + DC motor). | CR servo: the default build. DC motor: `-DTEAM71_MOTOR_DRIVER=MD10C`, already kept. | Existing, host-tested paths. | Existing behaviour. |
| D | **Rack-and-pinion with a positional servo.** The pinion turns at most 180°, so the travel is limited to half the pinion's circumference. | Like A: angle per column; needs a big pinion. | Like A. | Like A; the travel is probably too short for 3 columns unless the pinion is large. |

## Recommendation

B or C keep everything that is already tested. A or D need a new driver mode, new calibration fields (one pulse per position), new
fault rules and new tests. Do not start them before the team agrees and the TA accepts the mechanical change.

## What to send back if the unit is positional

- What the horn did in each `servo test` phase (angle roughly, held or returned).
- `servo status` output.
- Which option the team prefers, and the coupling (arm length, pulley, rack) if known.
