# Calibration runbook (Zeyad, Adam)

> HISTORICAL: This procedure assumes two limits and sonar aimed at the carriage. Do not run `cal findends` on the current single-switch rail. Use [CURRENT_HARDWARE_RUNBOOK.md](CURRENT_HARDWARE_RUNBOOK.md).

Status: IMPLEMENTED + HOST TESTED (test_calib, test_cal_ctl, test_console, test_servo_cr, test_servo_motion).
PENDING-HARDWARE: nothing in this file has been run on the real rail yet. Write down what you actually see.

**Default build = MD10C (confirmed hardware): skip this block.** Only for the optional MG996R carriage build (`SERVO_CR`), order:
1. Find the variant with `servo test` ([MOTOR_MG996R.md](MOTOR_MG996R.md)). If it is POSITIONAL, stop here.
2. **Neutral trim first**, uncoupled: Step 0b below. The horn must not creep at neutral.
3. Direction discovery (`cal findends`).
4. Columns (`cal mark`), then `cal save`.

The word "GP17" below is the MD10C DIR level. In the servo build the same field is the **sign of the pulse offset**: the console
shows it as `servo-sign`, and 1 = a longer pulse than neutral.

The firmware does not ship with calibration numbers. Until a calibration is saved, the motor refuses
every game move and the boot log shows:

```
[BOOT] calibration: INVALID(no calibration saved (run 'cal start')) source=none
```

You measure everything at run time from the USB serial console (any terminal at 115200 baud, line
ending LF or CR+LF). Every command answers with `[CAL] OK ...` or `[CAL] ERR ...`.

## What gets measured

| Field | How | Stored as |
|---|---|---|
| GP17 level (MD10C) / servo-sign (MG996R) that moves the carriage RIGHT (toward GP18) | `cal findends` | dir_right_level |
| Does the sonar reading grow toward the right? | `cal findends` | sonar_increases_to_right |
| Sonar reading at each limit switch | `cal findends` | rail_min_cm, rail_max_cm |
| Home, column 1, 2, 3 | `cal mark ...`, 5 fresh readings averaged | home_cm, col1..3_cm |
| Alignment tolerance | `cal tol <cm>` (optional) | alignment_tolerance_cm |
| Who / when | `cal note <text>` (optional) | note |
| MG996R stop pulse (neutral) | `servo neutral <us>` (Step 0b), copied into the draft by `cal start` | servo_neutral_us |
| MG996R deadband | `servo deadband <us>` (optional) | servo_deadband_us |

`cal save` checks every rule before it writes anything:
- every reading is within 2–400 cm;
- home and the columns are at least `CAL_END_MARGIN_CM` inside both limits;
- the columns are in order along the rail, at least 4 × tolerance apart;
- the direction flags agree with which limit gave which reading;
- servo neutral inside 1450..1550 us and deadband at most 50 us (`SERVO_NEUTRAL_MIN/MAX_US`, `SERVO_DEADBAND_MAX_US`).

It then writes the last flash sector, reads it back, compares the bytes and checks the CRC. Only after
all that does the calibration become active. If anything fails, the reply says why.

## Safety fence (read once)

- The motor turns only after `cal start`, and only on `cal jog` or `cal findends`. Also on `servo test`, which is a fixed 7 s
  bench sequence at a small offset; it needs no sonar and no calibration, and a limit, STOP, abort or fault ends it.
- Calibration moves run at `CAL_JOG_DUTY_PCT`, the slowest duty the motion code already uses.
- One `cal jog` is at most 250 ms. Repeat the command to keep going. Repeating stops anyway after
  2 s, then you send jog again.
- Any limit switch going HIGH stops PWM on the same 5 ms tick. The only exception is the switch you are
  deliberately driving away from, and it must release within 1.5 s.
- Both limits HIGH: stop, leave calibration mode and latch a fault.
- Stale or invalid sonar while moving: stop.
- `cal abort`, the STOP path, or any fault stops the motor at once.
- Flash is written only with the motor stopped. The write freezes the whole CPU for the measured time:
  `cal status` shows `last_block` and `worst_block`.
- You still need the physical power switch within reach. Software is not an E-stop.

## Step 0: before power

1. Carriage can move freely by hand over the whole rail; nothing in the way.
2. Both limit switches wired NC to GP18 (right) / GP20 (left); HC-SR04 aimed at the carriage.
3. Gates closed, no balls in the machine.
4. One person on the console, one person with a hand on the motor power switch.

## Step 0b (MG996R only): neutral trim, UNCOUPLED

Do this before anything else, with the horn/belt free and a hand on the servo supply switch. The full steps are in
[MOTOR_MG996R.md](MOTOR_MG996R.md), "Neutral trim":
1. From boot the Pico sends the neutral pulse continuously. If the horn creeps, change `servo neutral <us>` 1–5 us at a time.
2. Find the still band. Set its middle value; optionally set `servo deadband` to about half the band.
3. `servo status` shows `live neutral=...`. Write the value down: it stays live until reboot and is saved by `cal save` in Step 4.
   `cal start` copies it into the draft. If you reboot before saving, type it again **before** `cal start`.

A wrong neutral means the carriage creeps while the firmware believes it is stopped. Do not continue while the horn creeps.

## Step 1: motor UNCOUPLED (belt/coupling off), first time only

Goal: prove the stop paths before the motor can push the carriage.

1. Flash `team71_final.uf2`. Open the console and expect `[BOOT] calibration: INVALID(...)`.
2. `rtos`: all 7 tasks listed; `motor: ... limits raw R=0 L=0`; `sonar: OK cm=...`.
   If a limit reads 1 with nothing pressed, check its wiring first and do not continue.
3. `cal start`. Expected: `[CAL] OK calibration mode ON (no saved record: direction unknown)`.
4. `cal jog right`. The shaft turns for at most 250 ms. The reply says the direction is a GUESS:
   before findends, "right" just means GP17 = `MOTOR_DIR_LEVEL_RIGHT`.
5. Send `cal jog right` repeatedly. The shaft keeps turning and stops by itself after 2 s.
6. While jogging, press a limit switch by hand. Expect `[CAL] ERR jog stopped: ... limit pressed` at once.
7. While jogging, unplug the HC-SR04 ECHO wire. Expect `[CAL] ERR jog stopped: sonar stale/invalid`.
8. `cal abort`. Expect `calibration mode OFF (aborted)`.

Write down what the shaft did on `jog right`, clockwise or anticlockwise as seen from the shaft end.
MG996R: "shaft" = horn. `jog right` before findends sends neutral + offset when `CAL_UNMAPPED_RIGHT_LEVEL` = 1, else neutral − offset.
At the jog duty (15 %) the offset is 33 us with the default trim.

## Step 2: motor COUPLED, find the ends

1. Move the carriage by hand to the middle of the rail.
2. `cal start`, then `cal findends`.
   - Leg A drives GP17 = 0 in 250 ms steps with 150 ms pauses until a limit triggers. It then
     averages 5 readings at that switch.
   - Leg B drives the other way to the other switch and measures again.
   - Finally it backs off at least `CAL_END_MARGIN_CM` and stops.
   - Expected end: `[CAL] OK findends DONE: right = GP17 <0|1>, sonar INCREASES|DECREASES to the right, rail <a>..<b> cm`.
3. Possible aborts (the motor is stopped in every case; nothing is saved):

| Reply contains | Meaning / what to do |
|---|---|
| `did not move` | Carriage did not move for 5 steps. Belt off, motor stalled, the sonar is not looking at the carriage, or (MG996R) the 33 us jog offset is inside the servo's own deadband. |
| `same limit was reached twice` | The direction does not reverse. MD10C: check the DIR wire. MG996R: neutral is badly trimmed (both signs turn the same way), or the servo is positional. Redo Step 0b. |
| `did not release` | The switch you drove away from stayed HIGH. Check the switch, or the motor direction is reversed. |
| `ends only ... apart` | The sonar does not see the carriage move. Check its aim. |
| `start reading ... outside the ends` | Sonar reflections are inconsistent. Re-aim it, or remove nearby objects. |
| `no limit reached within the leg timeout` | Leg took longer than 20 s. Check the switch wiring. |
| `sonar stale/invalid` | Echo lost while moving. Check the wiring and the aim. |

4. `cal status`. The draft shows `ends=measured right=GP17 ... rail ...`.

## Step 3: mark home and the three columns

For each position:
1. Get the carriage there, either by hand or with `cal jog left` / `cal jog right` (now the real
   direction).
2. Wait for it to settle.
3. Send `cal mark home`, `cal mark c1`, `cal mark c2` or `cal mark c3`.

Each mark averages 5 new readings. If their spread is larger than the tolerance, the reply is
`REJECTED`: hold the carriage still and send the mark again.

Column 1 is the column chosen with the column-1 button, and so on. The firmware only requires the three
columns to be in order along the rail.

Optional:
- `cal tol 0.5` (or whatever tolerance the team decides).
- `cal note Zeyad+Adam 2026-12-10`.

## Step 4: save

1. `cal status`: `draft check: would save OK`, otherwise the message names the first rule that fails.
2. `cal save`. Expected: `[CAL] OK calibration SAVED and read back OK. Mode OFF: the motor re-homes with the new values.`
3. `cal status`. Expect `calibration: VALID (ok) source=flash`, plus the saved values and
   `worst_block=...us`. Copy that blocking time into BENCH_CHECKLIST.md.
4. Power-cycle. Expect `[BOOT] calibration: VALID(ok) source=flash`.
5. Play one column move with the buttons and check alignment with a ruler.

## Changing or removing a calibration

- `cal start` again starts from the saved record, so the direction is already known. Re-run
  `cal findends` only if the mechanics changed. Re-mark what moved, then `cal save`.
- `cal clear` erases the record. From then on the motor refuses every game move until a new save.
- If the record is corrupt (bad CRC, torn write after a power loss), from another firmware version,
  or fails a rule, boot reports `INVALID(...)`. It never falls back to other numbers.

## Record format (for reference)

Last 4 KiB sector of the 2 MiB flash. Layout (little-endian):
- header: u32 magic `T7CA`, u16 version **2**, u16 length **64**, u32 sequence;
- 64-byte payload: flags; rail min/max; right-end reading; home, c1, c2, c3; tolerance; 24-byte note; u16 servo neutral (us);
  u16 servo deadband (us);
- CRC-32 (IEEE) over header and payload.

Version 2 was introduced for the MG996R trim. A version 1 record, saved by the MD10C firmware, now reads as `BAD_VERSION`, so
the calibration is INVALID and the motor refuses to move. Calibrate again; the old numbers are never reused.

`tools/build_and_test.sh` fails the build if the firmware image would reach the two reserved sectors.
