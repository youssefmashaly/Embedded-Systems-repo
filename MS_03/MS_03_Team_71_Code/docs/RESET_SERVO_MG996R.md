# MG996R reset-gate servo on GP14

**Current correction:** The entire procedure below is historical and must not be followed
on the glued reset gate. GP14 boots with PWM OFF/SIO LOW; an explicit first pulse may
still move the attached servo abruptly. Use
[RESET_SERVO_ATTACHED_SAFETY.md](RESET_SERVO_ATTACHED_SAFETY.md). The direct
`rservo closed/open <us>` commands are refused; automatic Reset remains disabled.

**Measured update:** 1150 us is CLOSED on the attached gate. Decreasing pulse width
opens DOWN; 1000 us produced only about 20 degrees. The OPEN endpoint and servo variant's
sub-1000 us support remain unverified. The current **explicit experimental bench build**
permits RESET-only, manually stepped 600..999 us pulses outside verified servo
specifications; automatic Reset remains disabled. Follow the attached safety runbook.

**Current evidence:** The team reports that both gate servos physically moved in B15, including the reset gate's successful opening direction. Their final loaded CLOSED/OPEN pulse widths and travel limits still need calibration. See [CURRENT_HARDWARE_RUNBOOK.md](CURRENT_HARDWARE_RUNBOOK.md).

**Confirmed hardware (Ahmed, 2026-12-10):** the MG996R replaces only the SG90 **reset-gate** servo on **GP14**. The SG90
**drop** servo stays on **GP15**, unchanged. The carriage stays the DC motor on the MD10C (GP16 PWM / GP17 DIR).

**Status:**
- `rservo` console commands, RAM-only trims, safe window, refusals: HOST TESTED (test_rservo, test_actuators,
  test_console) and PICO BUILD PASSED (MD10C default build and SERVO_CR build, 0 warnings).
- Everything on the real servo: PENDING-HARDWARE. Nothing here is HARDWARE VERIFIED.
- MG996R variant (positional or continuous rotation): **UNKNOWN**. Every pulse figure is **ASSUMED**.

## 1. Positional or continuous rotation: why it matters

"MG996R" is sold in two versions that look the same from outside.

| | Positional (standard, 180°) | Continuous rotation (CR, "360°") |
|---|---|---|
| What the pulse means | an **angle**: about 1000 us = one end, 1500 us = middle, 2000 us = other end | a **speed and direction**: about 1500 us = stop, shorter = one way, longer = the other way |
| With a steady pulse | moves to the angle, then **holds** it | **keeps turning** (unless the pulse is exactly its stop point) |
| Position feedback | yes, internal potentiometer | **none**, because the potentiometer is removed or fixed |
| Good for the reset gate? | **Yes.** The gate needs two fixed angles (closed, open). | **No.** See below. |

**If it is CR, it is not suitable for this gate.** The firmware would send the "closed" pulse forever, and a CR servo
reads that as "turn at this speed". It would spin the gate round and round, or stall it against a stop. Timing a short spin
("turn for 300 ms, then stop") does not give a repeatable angle: the speed depends on the supply voltage, the load and the
temperature, and nothing measures where the gate ended. **We do not offer a time-only approximation as a gate position.**
If it is CR: get a positional MG996R (or keep the SG90) for the reset gate.

### What we need to identify the unit without powering it

Send any of these (a phone photo is fine):
1. The **label** on the servo case: full model text, for example "MG996R", "MG996R 360", "MG996R continuous", "180°".
2. The **box or bag** it came in, or the **seller page / order line** (the title often says "180°" or "360° continuous").
3. A **datasheet** or spec table if the seller gave one: operating voltage, stall current, pulse range.
4. Any marking on the **horn bag** or a sticker on the cable.

If none of these exists, the power test below decides it.

## 2. Wiring (identification and later use)

| Servo wire (usual MG996R colours, CHECK the label) | Goes to | Status |
|---|---|---|
| Brown or black = GND | external supply **−** AND Pico **GND** (common ground) | PENDING-HARDWARE |
| Red = V+ | external **regulated 5–6 V** supply **+**, able to give the startup/stall current (ASSUMED up to ~2.5 A, no datasheet) | PENDING-HARDWARE |
| Orange or yellow = signal | Pico **GP14** (physical pin 19) | PENDING-HARDWARE |

Rules:
- **Never power the MG996R from the Pico's 3V3 pin or from VBUS/VSYS.** It can draw amps at startup and stall. The Pico or the
  laptop's USB port can brown out or be damaged.
- The supply **−** and the Pico **GND** must be connected (common ground), or the signal has no reference.
- The signal is 3.3 V from the Pico. Most MG996R units accept this. That is ASSUMED, because there is no datasheet.
- The drop SG90 on GP15 is not rewired. Its wiring does not change.

## 3. Identification test (servo UNCOUPLED from the gate)

**Safety:**
- The horn is **not** attached to the gate: remove the screw or the linkage. Put a paper flag or a tape mark on the horn so you
  can see it move.
- One person types, one person keeps a **hand on the servo supply switch** the whole time. Switch off at once if it buzzes
  loudly, gets warm, or hits anything.
- Do not hold or force the shaft. No pulses outside 1000–2000 us (the firmware refuses them anyway). No long stall.

**Steps:**
1. Servo supply **OFF**. Flash `team71_final.uf2` (default MD10C build). The MD10C motor supply stays **off**. Open the USB
   console at 115200 baud.
   - Firmware note: from boot, GP14 sends `RESET_SERVO_CLOSED_US` = **1100 us** at 50 Hz (`hal_servo_init`). We do not want
     the servo's first pulse to be 1100 us, so set 1500 us **before** powering the servo.
2. `rservo status`. Expect `gate=CLOSED test=IDLE GP14 now=1100us`.
   - If a later command is refused with "game in progress" or "fault", read `rtos` and the `[S]` line.
   - `rservo` works in IDLE or HOMING (a fresh, uncalibrated board stays in HOMING), with no piece placed, no fault, motor
     stopped and no calibration mode.
3. `rservo closed 1500`. Expect `[RSERVO] closed 1500: ok (GP14 now 1500us)`. Nothing moves yet, because the servo has no
   power.
4. Switch **on** the servo supply and watch the horn for 10 s:
   - Positional: the horn moves once to the **middle** and **holds** there.
   - CR: the horn **stops** or **creeps slowly**. 1500 us is near its stop point.
5. Small steps around the middle, one command at a time, a few seconds each:
   `rservo closed 1450`, `rservo closed 1550`, `rservo closed 1400`, `rservo closed 1600`.
   - **Positional:** each step moves the horn a **small, fixed angle** (about 9° per 100 us, ASSUMED), and it **stops and
     holds**. Going back to 1500 returns it to the same middle position.
   - **CR:** the horn **keeps turning** while the value is away from about 1500, one way below and the other way above, faster
     the further away. It never settles at an angle.
6. `rservo closed 1500`. Then switch off the servo supply and write down the result: **positional** or **CR**, plus what the horn
   did at each step.
7. Before the next reboot, switch the servo supply off. After a reboot GP14 is back at 1100 us, and a CR servo would turn.

**If CR: stop here.** Do not attach it to the gate. Tell us (section G of the report). We will not tune a CR servo as a gate.

## 4. Measuring the real CLOSED / OPEN pulses (positional only, still uncoupled first)

`RESET_SERVO_CLOSED_US` 1100, `RESET_SERVO_OPEN_US` 1900, `RESET_SERVO_TRAVEL_MS` 700 and `RESET_HOLD_MS` 3000 in
`config/tuning.h` are **starting points**. The trims live in RAM only. They are lost at reboot, and the flash calibration record
is not touched.

1. **Uncoupled:**
   - Find the horn angle for "closed" with `rservo closed <us>` in steps of 50 us, then 10 us.
   - Set a candidate open with `rservo open <us>`. It is stored, nothing moves.
   - `rservo test` runs OPEN, holds 1 s (`RSERVO_TEST_HOLD_MS`), then CLOSED. Watch both angles.
2. **Coupled (horn on the gate, gate free to move, hand on the switch):**
   - repeat with small changes until the gate is fully closed (no gap, no strain or buzz at the end) and fully open (pieces can
     fall);
   - **avoid end stops:** if the servo buzzes or strains at a position, move 20–30 us back. A positional servo pushing
     against a stop draws stall current continuously.
3. **Keep it:** every accepted command prints:
   ```
   #define RESET_SERVO_CLOSED_US   <x>u
   #define RESET_SERVO_OPEN_US     <y>u
   ```
   Paste these into `config/tuning.h` (replace the two lines and change the comment to the date and who measured), rebuild,
   reflash.
4. **Travel time and the 2 s gate timeout.** The firmware does not measure the position. "Open/closed" is the time estimate
   `RESET_SERVO_TRAVEL_MS` = 700 ms.
   - Film `rservo test` with a phone (slow-motion if possible) and measure how long the gate really takes each way.
   - If it takes longer than 700 ms, raise `RESET_SERVO_TRAVEL_MS` to the measured time plus a margin (≈ +30 %).
   - It must stay well under `SERVO_MOVE_TIMEOUT_MS` = 2000 ms, or the Supervisor reports a gate timeout fault.
   - `RESET_HOLD_MS` stays **3000 ms** (game rule).
5. **Do not change** `DROP_SERVO_*` or `DROP_HOLD_MS` (5000 ms). `rservo` never moves GP15.

## 5. What the firmware does (code facts)

- `rservo closed|open <us>` accepts **1000..2000 us** only (`RESET_SERVO_MIN_SAFE_US` / `MAX_SAFE_US`, ASSUMED usual hobby-servo
  range). The HAL's own clamp (500..2500 us) stays as the last line.
- Refused:
  - during a game (FSM not IDLE/HOMING, or a piece placed);
  - with any fault latched;
  - while the motor moves or calibration mode is on;
  - while a test runs.
- `rservo test` also needs both gates CLOSED: the interlock means never both open.
- During `rservo test`:
  - the gate events are not sent to the Supervisor (it did not ask for them);
  - a Supervisor gate command, a fault, a game start or motor activity ends the test and commands the reset gate CLOSED
    (`[RSERVO] test: test ABORTED ...`).
- While the reset gate is open, `STATUS_GATES_CLOSED` is clear, so the motor refuses every move. **Do not press game buttons
  during `rservo test`.** A column press would be refused by the motor task and can end in a FAULT that needs Start Over.
- **Residual risk:** if a wrong `rservo closed` value leaves the gate physically open, the firmware still believes it is
  "closed" (there is no position sensor). Check the gate by eye after every change.
- PWM: GP14 = slice 7 channel A and GP15 = slice 7 channel B. They share one 50 Hz timer (1 us per count, wrap 19999), set once
  in `hal_servo_init`. Each channel has its own compare level, so a GP14 trim never changes the GP15 pulse (`pins.h` static
  asserts, `test_pinout`).
