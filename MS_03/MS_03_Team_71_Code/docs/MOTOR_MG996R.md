# MG996R carriage servo

> **2026-12-10, confirmed hardware (Ahmed): the carriage is the DC motor on the MD10C (default build). The MG996R only replaces
> the reset-gate SG90 on GP14 (docs/RESET_SERVO_MG996R.md).** This file describes the OPTIONAL, non-default `SERVO_CR` build,
> kept in the tree. Where it says "default", read "optional".

**Status:**
- Continuous-rotation (CR) driver, servo commands, stall fault, record v2: HOST TESTED + PICO BUILD PASSED (both drivers, 0 warnings).
- Everything on real hardware: PENDING-HARDWARE. Nothing in this file is HARDWARE VERIFIED.
- Positional mode: NOT STARTED, on purpose. See [MOTOR_MG996R_POSITIONAL_PROPOSAL.md](MOTOR_MG996R_POSITIONAL_PROPOSAL.md).

The carriage used a brushed DC motor on a Cytron MD10C. The team now has an MG996R hobby servo. A servo takes one 50 Hz signal
wire where the **pulse width** is the command. It must not be connected to the MD10C.

## What we know and what we do not (Step 0 answers, 2026-12-10)

| Question | Answer from the team | Consequence |
|---|---|---|
| Q1 Continuous rotation (CR) or positional? | **Not known yet.** | The CR driver is implemented, because only a CR servo can drive the rail. The variant is found with `servo test` (below). |
| Q2 How is it coupled to the carriage? | **Not known yet.** | No travel or speed numbers exist. The sonar, the limits and the stall fault are the only feedback. |
| Q3 MD10C? | Kept as a compile-time fallback. Default is the servo. | `-DTEAM71_MOTOR_DRIVER=MD10C` builds the old driver. |
| Q4 Datasheet? | **None yet.** | Every pulse and current figure below is **ASSUMED**. The safety-critical ones (neutral, deadband) can be trimmed at run time. |

> **If `servo test` shows the servo is POSITIONAL, STOP.** Do not couple it to the carriage. Send the result (what the horn did,
> `servo status` output) back first. A positional servo moves to an angle and holds it. The CR driver would command it to angles
> near the centre and the stall/move faults would fire, but it cannot drive a rail. The options are in the proposal document.

## Find out which variant you have (uncoupled, hand on the power switch)

You need:
- the servo **not coupled** to the carriage: belt off or horn free. A paper flag or tape mark on the horn helps you see it move;
- the servo on its **own external supply**, never the Pico's pins (see Wiring);
- both limit switches wired and not pressed. A disconnected NC switch reads HIGH, and `servo test` refuses to run with a limit HIGH.

One person types, one person keeps a **hand on the servo supply switch** the whole time.

1. Flash a `team71_final.uf2` built with `-DTEAM71_MOTOR_DRIVER=SERVO_CR` (optional build; the default is MD10C). Open the USB console at 115200.
2. Power the servo supply. From boot on, the Pico sends the neutral pulse continuously.
   Watch the horn for 10 s and write down one of:
   - "still";
   - "creeps slowly one way" (a CR servo whose neutral is not trimmed yet);
   - "moved to a position and holds it" (typical of a positional servo).
3. `servo status`. Expect `driver=SERVO_CR (MG996R) pulse_now=1500us duty=0%` and `live neutral=1500us deadband=10us`.
4. `rtos`. Check `limits raw R=0 L=0`, `gates_closed=1` and `faults: none`.
5. `servo test`. Expected reply: `[CAL] OK servo test: neutral 2000 ms, +15% 500 ms, neutral, -15% 500 ms, neutral. STOP ends it`.
   The sequence takes about 7 s:

   | Phase | Pulse with the defaults | CR servo | Positional servo |
   |---|---|---|---|
   | neutral 2 s | 1500 us | still (or slow creep) | holds its centre angle |
   | + offset 0.5 s | 1533 us | turns slowly one way, then stops | turns by a small angle and holds there |
   | neutral 2 s | 1500 us | still | goes back to the centre angle |
   | − offset 0.5 s | 1467 us | turns slowly the other way, then stops | turns a small angle the other way and holds |
   | neutral 2 s | 1500 us | still | back to centre |

   `[CAL] OK servo test DONE: neutral...` ends it. Pressing a limit switch, `cal abort`, a STOP or any fault ends it at once, at neutral.
6. Decide:
   - **CR**: during the pulses it *kept turning* for the whole 0.5 s. Continue with neutral trimming below, then the calibration runbook.
   - **Positional**: it moved to an angle and stopped, then *returned* when the pulse returned to neutral. **STOP. Do not couple it.** Send
     the observation and `servo status` output first.
   - **Nothing moved in either pulse**: inconclusive. The test offset (33 us) may sit inside this unit's own deadband. Check the
     supply and the GP16 wire. If both are fine, send the result; do not widen the constants in `tuning.h` yourselves.
7. Unknown hazard: what the servo does while the Pico is in reset or not yet running is **unknown** (GP16 floats, no pulses). Note
   what it does when you press the Pico's reset or unplug USB while the servo supply stays on. This is in BENCH_CHECKLIST.md.

## Neutral trim (CR only, still uncoupled)

A CR servo's stop pulse differs per unit and drifts. Neutral is the most safety-relevant number: a wrong neutral means the carriage
creeps while the firmware believes it is stopped.

1. If the horn creeps at neutral, try `servo neutral 1495` / `servo neutral 1505` and so on, 1–5 us at a time. Each value is applied
   at once to the idle output.
2. Find the lowest and the highest value where the horn is still. Set the middle one: `servo neutral <mid>`. Optionally set
   `servo deadband <us>` to about half the still band (at most 50).
3. Write the values down. They are **live only**. They are stored in flash only together with a full calibration: `cal start`
   copies the live trim into the draft, and `cal save` writes it. After a reboot without a saved record, type them again before
   `cal start`.

Rules: accepted only while the motor is stopped, with no fault latched, and either in calibration mode or outside a game. Whole
microseconds inside `SERVO_NEUTRAL_MIN_US..MAX_US` (1450..1550); deadband 0..50. Anything else is refused and nothing changes.

## Semantics (how the firmware drives a CR servo)

| | What the firmware does |
|---|---|
| Signal | GP16, hardware PWM slice 0 A, 50 Hz frame (`SERVO_CR_PERIOD_US` = 20000), 1 us per count (clkdiv = clk_sys / 1 MHz). |
| GP17 | **Unused.** SIO input with pull-down, never driven, never muxed to PWM. It shares slice 0, whose B level is kept at 0. |
| STOP | The **neutral pulse, still running**, never "no pulses". |
| Clamp | Every pulse is clamped to `[SERVO_PULSE_MIN_SAFE_US, SERVO_PULSE_MAX_SAFE_US]` = 1300..1700 us. A console command cannot widen it. |
| Forward / back | neutral ± offset, with offset = deadband + ⌈duty × (span − deadband) / 60⌉, capped at `SERVO_MAX_SPAN_US` = 100 us. |
| Speed | The same duty % the MD10C used: ramp +1 %/tick, cruise 25 %, approach and back-off 15 %, calibration jog 15 %, cap 60 %. With the defaults that is ±12 us at 1 %, ±33 us at 15 %, ±48 us at 25 %, and ±100 us at the 60 % cap. **Real speed is unknown.** |
| Direction | `dir_right_level` in the calibration record is the **sign** of the offset that moves the carriage RIGHT (toward GP18): 1 = longer pulse than neutral. `cal findends` discovers it; nobody guesses it. Console text shows it as `servo-sign`. |
| Reversal | The same `MOTOR_REVERSE_DEADTIME_MS` (350 ms) at neutral before the sign may change. The HAL also refuses a powered sign change (→ neutral). |

STOP = neutral on every path:
- **boot:** `hal_motor_init()` is the first thing in `main()`, before the scheduler. The pin is held low, the PWM is configured with
  the neutral level, then the pin is muxed;
- **every fault, limit, stale/invalid sonar, stall, timeout, STOP, invalid calibration:** motion_safety outputs duty 0, and the task
  calls `hal_motor_drive_level(-1, 0)`, which gives neutral;
- **halt paths:** stack overflow, malloc failure, assert, object creation failure and scheduler return all go through
  `team71_safe_halt()`, which calls `hal_motor_off()` (= neutral) in a loop. The PWM hardware keeps sending neutral with interrupts off;
- **watchdog reset:** the chip resets and GP16 floats (no pulses) until `hal_motor_init()` runs again, a few ms into boot. What the
  servo does in that gap is **unknown**: see the bench checklist.

Tests:
- test_servo_cr: mapping, clamp, deadband, random window property;
- test_servo_motion: every motion_safety output fed through the mapping. Covers neutral at boot, invalid calibration and every
  fault; ramp; dead-time; window property;
- test_cal_ctl: servo commands, `servo test` refusals and sequence, direction sign from findends in all 4 orientations;
- test_calib: record v2;
- test_motion_safety: stall;
- test_console: parsing.

## Stall / no-progress fault (`FAULT_STALL`, bit 15): `SERVO_CR` build only

Compiled only in this optional build (team decision 2026-12-10). The default MD10C build never raises it.

While a game move is powered (ACCELERATE, CRUISE, DECEL_ALIGN or BACKOFF), the fresh sonar position must change by at least
`STALL_MIN_PROGRESS_CM` (1.0 cm) within every `STALL_WINDOW_MS` (1500 ms). Otherwise the motor goes to neutral and `FAULT_STALL`
latches. Recovery is the normal two-step Start Over.
- The 10 s motor move timeout and the 11 s Supervisor timeout are unchanged.
- Calibration findends keeps its own stall abort (`CAL_FIND_STALL_STEPS`).
- Both numbers are POLICY, not measured. If a correct but slow move trips it on the rail, raise the window, but only after you
  measure the real speed at 15 %.
- Limit: sonar noise larger than 1 cm can look like progress and delay the fault. The 10 s timeout is still the backstop.

## Console commands (new)

```
servo help                 command list
servo status               driver, pulse now, live/saved/draft neutral + deadband, clamp, span, calibration state
servo neutral <us>         live stop pulse, 1450..1550, stopped + (cal mode or no game), no fault
servo deadband <us>        0..50, same rules
servo test                 bench only (see above): refused in a game, with a fault, with a limit HIGH, while busy
```
`rtos` and `selftest` now also print `motor driver: SERVO_CR (MG996R) pulse=...us neutral=...us deadband=...us max_span=+-100us
calibration=VALID|INVALID`. Diagnostics prints them from the motor task's status snapshot. The motor task never prints.

## Numbers (all from `config/tuning.h`; none is from a datasheet)

| Constant | Value | Kind |
|---|---|---|
| `SERVO_CR_PERIOD_US` | 20000 | ASSUMED (standard hobby servo frame) |
| `SERVO_PULSE_MIN_SAFE_US` / `MAX` | 1300 / 1700 | ASSUMED / POLICY (narrower than the usual 1000..2000) |
| `SERVO_NEUTRAL_DEFAULT_US` | 1500 | ASSUMED, trim at run time |
| `SERVO_NEUTRAL_MIN_US` / `MAX` | 1450 / 1550 | POLICY |
| `SERVO_DEADBAND_DEFAULT_US` / `MAX` | 10 / 50 | ASSUMED / POLICY |
| `SERVO_MAX_SPAN_US` | 100 | ASSUMED / POLICY (slow on purpose) |
| `SERVO_TEST_HOLD_MS` / `PULSE_MS` / `DUTY_PCT` | 2000 / 500 / 15 | POLICY (from the prompt) |
| `STALL_WINDOW_MS` / `STALL_MIN_PROGRESS_CM` | 1500 / 1.0 | POLICY |
| Supply voltage, stall current | — | **unknown**: measure (BENCH_CHECKLIST) or read the datasheet when you get it |

## Wiring and power (do this before the first power-up)

1. **Signal** (servo orange/yellow wire) → **GP16**, physical pin 21. Nothing on GP17.
2. **Ground** (servo brown/black) → servo supply − **and** a Pico GND pin. The common ground is required; without it the signal is
   meaningless.
3. **Power** (servo red) → its **own external supply**. **Never** VBUS, VSYS or 3V3. The voltage and current must come from the
   datasheet or the supplier page. The often-quoted 4.8–7.2 V and about 2.5 A stall are **unverified** figures.
4. **Bulk capacitor** across the servo supply, close to the servo. The value is not chosen here: ask the lab/TA or follow the supply
   maker's advice.
5. **MD10C disconnected** from GP16/GP17 in the `SERVO_CR` build. Never both on GP16.
6. First power-up with the **horn/belt disconnected**, the supply **current-limited** if it can be, and a **hand near the power switch**.
7. Limit switches stay as before: NC to GP18 (right) / GP20 (left), pull-up, HIGH = pressed or open.
8. GP16 floats during reset and boot: servo behaviour without pulses is **unknown** until you test it (BENCH_CHECKLIST).

## Building the optional SERVO_CR build

```
cmake -S . -B build -G Ninja -DTEAM71_MOTOR_DRIVER=SERVO_CR   (default: MD10C)
```
Do not switch the macro without also switching the wiring. The macro is compile-time only, on purpose: a console typo cannot change
the driver.
