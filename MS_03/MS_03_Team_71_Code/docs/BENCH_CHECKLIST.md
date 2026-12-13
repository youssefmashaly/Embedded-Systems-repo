# Team 71 MS3: bench checklist A–J (+ S1–S8 for the MG996R) for `team71_final`

> HISTORICAL: GP20 and carriage-position sonar steps below no longer match the hardware. Use [CURRENT_HARDWARE_RUNBOOK.md](CURRENT_HARDWARE_RUNBOOK.md).

Every test is **PENDING-HARDWARE** until someone runs it on the real machine and pastes the evidence into the
*Result* column (serial log excerpt, scope screenshot file name, photo). Only then may a status become
HARDWARE VERIFIED. Nothing in this file has been run yet.

**Witnesses**
- **Ahmed**: priorities, periods, ownership, bench timing (the `rtos` tables).
- **Zeyad**: motor and limits.
- **Adam**: ultrasonic timing and positions.

**Setup common to all tests**
1. Build as in `docs/BUILD.md`.
2. Flash `build/team71_final.uf2`: hold BOOTSEL, plug USB, copy the file to `RPI-RP2`.
3. Open the serial port at any baud (USB CDC) with a terminal that sends a line on Enter.
   Close the VS Code Serial Monitor first: only one program can hold the port.
4. Type `rtos` + Enter for the task table.
5. Motor tests C, D and F need a **VALID calibration**: run docs/CALIBRATION_RUNBOOK.md (runtime, saved in flash;
   the compile-time `TEAM71_CALIBRATION_MEASURED` fallback is not needed). Until then every game move is refused.
   That is intended. Start with `selftest` (docs/HARDWARE_DAY.md step 2): it moves nothing.
6. **Motor UNCOUPLED** (belt or coupling removed) for the first run of C and D. Keep a hand on the motor power
   switch: the MD10C supply (default build), or the MG996R's own supply in the optional `SERVO_CR` build.
7. MD10C build only: recommended before any coupled run, an external pull-down (e.g. 10 kΩ) on the MD10C PWM input.
   GP16 floats during reset (see RTOS_ARCHITECTURE §4). MG996R: what it does without pulses is unknown, see test S4.
8. Default build = **MD10C** (confirmed hardware): skip S1–S8. Optional `SERVO_CR` build only: run **S1–S8 first** (servo uncoupled). Where tests C, D, F, G, J mention "PWM 0",
   read it as "GP16 back to the neutral pulse", and GP16 in G as a 50 Hz pulse train, not 20 kHz.

| Test | Steps | Expected result | Measurement method | Witness | Result (paste evidence) |
|---|---|---|---|---|---|
| **A** Build, flash, tasks alive | 1. Flash. 2. Wait 5 s. 3. Type `rtos` 3 times, 10 s apart. | `hello` JSON at boot. 7 tasks listed with prio 6/5/4/3/3/2/1. Every periodic task's `worst_late` small vs its period. `stack_hw` > 0 for all. `wd_skip` stays 0. No `[BOOT] previous reset` line. | Copy the 3 `rtos` tables. Fill RTOS_ARCHITECTURE §1 "measured" columns with the worst values. | Ahmed | |
| **B** Buttons | 1. Press each of GP2..GP7 once. 2. Hold one 5 s. 3. Tap one rapidly 20× (bounce). 4. Mash all buttons for 10 s while idle. | One event per press, no repeat on hold. The `btn_events` count matches the presses. No motion caused by the mashing. `qButtons` drops (if any) are counted, never cause motion. | Serial `state` JSON + `rtos` queue line (`qButtons` free/len). Count presses aloud vs log. | Ahmed | |
| **C** Limits, motor UNCOUPLED | 1. Command column moves so the motor turns toward each end. 2. Press the matching limit by hand while it turns. 3. Press the **opposite** limit while it turns. 4. Press both. 5. Pull a limit connector off while idle. | 2: PWM 0 on the same tick, `FAULT_LIMIT_RIGHT/LEFT` latched, `stop_latency_last_us` ≤ 5 ms + J. 3: `WRONG_END` fault. 4: `BOTH_LIMITS` fault. 5: limit reads HIGH and moves are refused. The left limit is never ignored. After a fault, the motor does not move until Start Over (clear) **and** a new command. | `rtos` motor line (`stop_latency_last/worst_us`, raw levels). Scope ch1 = limit pin, ch2 = GP16. Record the edge-to-PWM-low time. | Zeyad | |
| **D** Stale / lost sonar while moving | 1. Start a move (uncoupled). 2. Unplug Echo (or block the sensor). 3. Repeat with the trigger wire removed. | PWM 0 within **≤ 250 ms + 5 ms + J** of the last good sample. `SONAR_STALE` (or `SONAR_INVALID`) latched. No further motion. | Scope GP16 + GP26: time from the last echo pulse to PWM low. Write down the number. | Zeyad + Adam | |
| **E** Echo capture with Wi-Fi load | 1. Wi-Fi configured, stub running: `python tools/laptop_camera_stub.py --mode valid`. 2. Start a ping flood from the laptop to the Pico IP (`ping -t`). 3. Target at ~7–10 cm, then at the far end; 2 min each. | `sonar: OK` steady. `seq` increases about 14/s. No NO_ECHO/TIMEOUT bursts. `isr_max` stays small. Distances stable within ±0.5 cm. | `rtos` sonar line every 30 s (seq, isr_count, isr_max). Count error statuses in the log. Ruler at the target. | Adam | |
| **F** Columns + drops (coupled, after calibration) | 1. From home, go to col 1, 2, 3, and from 3 back to 1 (both directions). 2. At each column do 3 drops. 3. Try a 4th drop on a full column. 4. Try Drop while moving. | Each column within ±0.5 cm (3 fresh samples). Motor stopped (PWM 0) before the drop gate opens. Each drop counted exactly once after the gate closes. 4th drop: `blocked: COLUMN_FULL`. Drop while moving: refused. | Ruler/marks under the carriage. `state` JSON `counts`. Scope GP16 vs GP15 (gate PWM) shows no overlap. | Zeyad + Adam | |
| **G** Servos + camera + motor PWM together | 1. Camera stub running, link up. 2. Run drops and reset cycles while Confirm/validation traffic runs. 3. Probe GP14, GP15, GP16, GP19. | GP14/GP15: steady 50 Hz, 1–2 ms pulses. GP16: 20 kHz. No glitches when another channel changes. `servo_slice7_inits=1`. **GP19 shows no activity at all** (buzzer gate OFF). | Logic analyser on GP14/15/16/19 for 60 s. `rtos` status line. | Ahmed | |
| **H** Camera link faults | With `[3,3,3]` and Confirm, use stub modes: `valid`, `invalid`, `error`, `delayed` (20 s), `no-answer`, `stale-id`, `garbage`, `close`. Also stop the stub and switch off the AP. | `valid` → WIN. `invalid` → lose + reset sequence. All the rest → CAMERA_ERROR (never WIN). Stale/foreign answers are counted as `stale` and ignored. Link comes back by itself after the stub/AP returns (backoff ≤ 30 s). Motor task `worst_late` unchanged and `wd_skip` 0 throughout. | Serial log + `rtos` camera line (answered/stale/garbage/timeouts/link_errors) + stub console. | Ahmed | |
| **I** Load + logging | 1. Ping flood + stub traffic + repeated `rtos` + a full game. 2. 10 min run. | No `wd_skip` growth. No watchdog reset. `worst_late` of Motor < 1 ms target (design: J small). Min stack high-water ≥ 25 % of each stack. `min_ever_free` heap ≥ 25 % of 64 KiB. | 3 `rtos` tables (start/middle/end). Adjust stacks/priorities only from these numbers and record the final table in RTOS_ARCHITECTURE §1. | Ahmed | |
| **J** Fault injection | a) Build with `-DTEAM71_INJECT_CREATE_FAIL_TASK=3`, flash. b) Queue full: mash buttons during a move. c) Unplug sonar (as D). d) Wi-Fi unreachable: wrong laptop IP via `wifi set host <wrong IP>` + `wifi save`. e) Operator reset: press RUN/reset while moving (uncoupled). f) Limit stuck: hold a limit pressed at boot and during a home return. g) Motor stop path: Start Over while a fault is latched. | a) `{"type":"halt",...,"detail":303}` printed every second, motor never moves. b) No motion from dropped events. c) Stale fault. d) CAMERA_ERROR at once on Confirm, never WIN, link retries with backoff. e) Motor stops at reset, `[BOOT]` line on restart, PWM 0 at boot. f) `LIMIT_STUCK`/limit fault, no motion. g) First Start Over clears (if safe), second runs the reset. Re-homing before any move. | Serial log for each, scope GP16 for e). Restore the normal build after a). | Zeyad (b, c, e, f, g), Ahmed (a, d) | |

## MG996R carriage tests (optional `SERVO_CR` build only; see docs/MOTOR_MG996R.md). Reset-gate MG996R: docs/RESET_SERVO_MG996R.md

Servo **uncoupled** for S1–S4, on its **own external supply** (never VBUS/VSYS/3V3), common ground with the Pico, bulk capacitor
near the servo, MD10C disconnected, supply current-limited if possible, hand on the servo supply switch.

| Test | Steps | Expected result | Measurement method | Witness | Result (paste evidence) |
|---|---|---|---|---|---|
| **S1** Variant (CR or positional) | `servo status`, then `servo test`. Watch the horn in each phase. | CR: turns continuously during each 0.5 s pulse, opposite ways. Positional: moves to an angle and holds, returns at neutral → **STOP, do not couple, report**. | Write down per phase what the horn did. Paste `servo status` + replies. | Zeyad | |
| **S2** Neutral creep | Idle after boot (neutral sent continuously), 60 s. Then trim with `servo neutral <us>` (CALIBRATION_RUNBOOK Step 0b). | No horn movement at the chosen neutral. Note the still band (lowest..highest still value). | Tape mark on the horn; watch 60 s per value. Write down the neutral found and the band. | Zeyad | |
| **S3** Direction | `servo test` after the trim. | + phase and − phase turn opposite ways. Write down which way + turns (seen from the horn side). After coupling, `cal findends` must report the same mapping consistently. | Note it. Later compare with the `findends DONE: right = servo-sign <n>` line. | Zeyad | |
| **S4** Behaviour with **no pulses** | Servo supply ON: a) press the Pico RUN/reset button; b) unplug the Pico USB; c) watchdog reset (bench test J e). | **UNKNOWN**: this test finds it out. Safe = the servo stays still or holds. If it runs away, the team must add hardware (e.g. switch the servo supply from the Pico's state) before coupling. | Watch the horn; scope GP16 during reset (expect no pulses until boot reconfigures it). | Zeyad | |
| **S5** Current at normal load | Coupled, after calibration: one full column move. | Within the supply's rating. Datasheet value unknown: record what you measure. | DC ammeter (or supply display) in series with the servo +. Record the peak and the cruise value. | Zeyad | |
| **S6** Stall current + stall fault | Coupled: hold the carriage by hand (**briefly**) during a move. | Motor back to neutral with `FAULT_STALL` within about `STALL_WINDOW_MS` (1.5 s) of no sonar progress. Record the stall current; keep the stall short. | Ammeter as S5; `rtos` faults line; stopwatch or serial timestamps. | Zeyad + Adam | |
| **S7** Supply sag on the Pico | Moves and S6 with a scope on the Pico 3V3 and VSYS. | No dip that resets the Pico (no `[BOOT] previous reset` line), no USB disconnect. | Scope 3V3/VSYS, trigger on a falling edge. Record the minimum. | Ahmed | |
| **S8** Wi-Fi and echo while the servo runs | Repeat test E (echo under Wi-Fi load) during repeated column moves; camera stub linked. | `sonar: OK` steady; link stays up; no `isr_max` growth; Motor `worst_late` unchanged. | `rtos` sonar + camera lines every 30 s. | Adam + Ahmed | |

Also record: the **neutral value found** (S2), the **safe max span** that the coupled carriage tolerates (S5; the default ±100 us is
ASSUMED), the **stall current** (S6), and any **creep** left at neutral.

**After the bench run**
1. Paste the evidence above.
2. Update `docs/STATUS_MATRIX.md`: only rows with pasted evidence may say HARDWARE VERIFIED.
3. Copy the measured stack and latency values into `docs/RTOS_ARCHITECTURE.md` §1.
