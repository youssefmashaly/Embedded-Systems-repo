# Hardware day: one ordered runbook

> HISTORICAL: GP20 and carriage-position sonar steps below no longer match the hardware. Use [CURRENT_HARDWARE_RUNBOOK.md](CURRENT_HARDWARE_RUNBOOK.md).

Status: written before any hardware run. **Nothing below has been run on a Pico yet.** Every step is
PENDING-HARDWARE until its output is pasted back (step 7). A PASS printed by `selftest` is a reading taken by the
firmware, not HARDWARE VERIFIED: that needs the witness and the pasted evidence.

People: one person on the console, one with a hand on the motor power switch at all times when the motor is powered.
That is the MD10C supply in the default build (confirmed hardware), or the MG996R's own supply only in the optional `SERVO_CR` build. Witnesses as in BENCH_CHECKLIST.md: Ahmed (RTOS timing), Zeyad (motor, limits), Adam (sonar).

Do the steps **in order**. Do not skip ahead to a coupled motor run.

## 0R. Reset-gate MG996R (GP14) and buzzer (GP19): before anything is powered

- Reset gate: the MG996R replaces the SG90 on **GP14** only (drop SG90 on GP15 unchanged). Own regulated 5–6 V supply, common
  GND, never Pico 3V3. Run the **identification test uncoupled first**: docs/RESET_SERVO_MG996R.md §3. If it is continuous
  rotation, stop: it cannot hold a gate angle.
- Buzzer: stays gated OFF (`TEAM71_BUZZER_ENABLED 0`). Do not wire the 3-pin module until the photos in docs/BUZZER.md are checked.

## 0. (Optional `SERVO_CR` build only, NOT the confirmed hardware) MG996R carriage wiring and power

Full details: docs/MOTOR_MG996R.md and docs/PIN_MAP.md. Every figure here is ASSUMED: no datasheet yet.
1. Servo **signal → GP16** (physical pin 21). **Nothing on GP17.** The MD10C is **disconnected** from GP16/GP17.
2. Servo **ground → servo supply − AND a Pico GND** (common ground).
3. Servo **+ → its own external supply**. **Never** VBUS, VSYS or 3V3. Voltage and current: from the datasheet once you have it.
4. **Bulk capacitor** across the servo supply, close to the servo.
5. **Horn/belt disconnected** for the first power-up. Supply **current-limited** if the supply can do it.
   **Hand near the power switch.**
6. GP16 floats while the Pico is in reset or not yet running. What the servo does without pulses is **unknown**: BENCH_CHECKLIST S4.
7. After step 3 below, before step 4: run `servo test` (MOTOR_MG996R.md "Find out which variant you have") and BENCH_CHECKLIST
   S1–S4. **If the servo is POSITIONAL: stop and send the result before coupling it to the carriage.**

## 1. Flash the UF2

1. Build (build/ is not in git, so build on the laptop that flashes):
   ```
   bash tools/build_and_test.sh
   ```
   Expected at the end: `100% tests passed`, `ownership_audit: PASSED (R1-R11)`, `link_e2e: ... PASSED`,
   and `build/team71_final.uf2`.
2. Motor power **OFF**. Hold BOOTSEL, plug the Pico into the laptop, release BOOTSEL. Copy
   `build\team71_final.uf2` to the `RPI-RP2` drive (or `picotool load -x build\team71_final.uf2`).
3. Open the serial console (any baud, USB CDC). Close the VS Code Serial Monitor and Pair C's backend first:
   only one program can hold the COM port. Find the port with:
   ```
   python -m serial.tools.list_ports
   ```
4. Expected within 2 s of reset:
   ```
   {"type":"hello","proto":1,"board":"pico_w","boot_id":...}
   [BOOT] calibration: INVALID(...) source=...
   [BOOT] wifi: NOT CONFIGURED (...) link_mode=both ...
   ```
   The boot console is now quiet: periodic `[S]` and JSON `state` lines are suppressed
   until `console verbose` or a USB telemetry subscription, respectively. `INVALID` and
   `NOT CONFIGURED` are correct on a fresh board.

## 2. Run the self-test (moves nothing)

```
selftest
```
It prints one row per check (`PASS`, `FAIL` or `NOT VERIFIED`) and a summary line. It sends **no** motor, servo,
buzzer, calibration or flash command. Expected on a fresh board with nothing pressed:

| Row | Expected now | Why |
|---|---|---|
| task ×7, stack ×7, heap | PASS | all tasks alive, budgets ≥ 25 % (BENCH_CHECKLIST I) |
| limit GP18 / GP20 | PASS (LOW) | NC switches to GND read LOW at rest |
| sonar | PASS with a distance | HC-SR04 sees the carriage |
| button ×6 | NOT VERIFIED (released) | a level cannot prove a button works: step 3 |
| calibration | FAIL INVALID(...) | expected until step 4; the motor refuses every game move |
| wifi rows | FAIL "NOT CONFIGURED" / NOT VERIFIED | expected until step 5 |
| usb link | PASS | you are typing on it |
| watchdog, gates, faults | PASS | |
| buzzer gate | PASS, shows ENABLED or GATED OFF | build option |
| INFO motor driver | `SERVO_CR (MG996R) pulse=1500us neutral=1500us ...` | information only, not a verdict |

Also run `rtos` once and keep both outputs for step 7.

## 3. Limits, sonar and buttons with the motor UNCOUPLED

Belt or coupling **off**. Motor power may stay off for this step.

1. Press the right limit (GP18) by hand and type `selftest`: `limit GP18 (right)` must turn FAIL (HIGH). Release:
   PASS again. Same for GP20 (left). Pull one limit's connector: that row must read FAIL (HIGH) = open.
2. Move the carriage by hand from one end to the other while typing `rtos` a few times: `sonar: OK cm=...` must
   change smoothly. Hold a ruler against the rail and note 3 readings against the ruler (Adam).
3. Hold each button and type `selftest`: only that button's row turns FAIL ("reads PRESSED"). Release: NOT VERIFIED
   again. Then run BENCH_CHECKLIST test **B** (one event per press).

## 4. Calibration

Follow docs/CALIBRATION_RUNBOOK.md steps 0 to 4 exactly. MG996R order: variant (`servo test`), **neutral trim uncoupled**
(Step 0b), then coupled `cal findends` (direction), marks, save.
After `cal save`:
```
cal status
selftest
```
`calibration` must read PASS VALID(ok). Power-cycle and check `[BOOT] calibration: VALID(ok) source=flash`.

## 5. Camera link: Wi-Fi and/or USB

Pick one or both (docs/CAMERA_LINK_DECISION.md). Default mode is `both`.

**Wi-Fi:** docs/WIFI_SETUP.md sections 1 to 5. Laptop side, in `pair-c-web-vision-main` with its `.venv` active:
```
python -m backend.app --pico-listen 0.0.0.0:5005
```
On the Pico console: `wifi set ...`, `wifi save`, then `wifi test` and `selftest` (the three wifi rows must be PASS).

**USB:** the backend holds the COM port, so the human console is not available at the same time. Close your
terminal, then:
```
python -m backend.app --port COM5
```
(add `--pico-listen 0.0.0.0:5005` for both channels). To type console commands again, stop the backend first.
`link usb`, `link wifi` or `link both` selects the channels (stored in flash; `link` shows the mode).

Before any real camera check, the link alone can be tested with the stub (no vision):
`python tools/laptop_camera_stub.py --port 5005 --mode valid`.

## 6. Bench tests A–J

docs/BENCH_CHECKLIST.md, in order A → J, with the named witness for each. Motor tests C, D and F start UNCOUPLED.
Paste the evidence into its *Result* column.

## 7. What to paste back (copy-paste items)

| # | Item | Command / where |
|---|---|---|
| 1 | Boot lines (hello, `[BOOT] ...`) | reset the Pico with the console open, copy the first lines |
| 2 | Self-test, fresh board | `selftest` (step 2) |
| 3 | Task table | `rtos` (step 2), and 3 more during test I (start / middle / end) |
| 4 | Self-test after limits/buttons | `selftest` while pressing GP18, then GP20, then one button (step 3) |
| 5 | Sonar vs ruler | 3 pairs "ruler cm / `rtos` sonar cm" (step 3) |
| 6 | Calibration | `cal status` after `cal save`, and the `[BOOT] calibration:` line after a power-cycle |
| 6b | MG996R | `servo status`, what the horn did in each `servo test` phase (CR or positional), the neutral value found, the still band, S4–S7 measurements |
| 7 | Wi-Fi | every `[WIFI-TEST]` line from `wifi test`, and `wifi show` (shows the password length only) |
| 8 | Link mode | `link` |
| 9 | Laptop side | the backend's terminal lines around each validation (`--pico-listen` / `--port`) |
| 10 | Bench tests A–J | the Result column of BENCH_CHECKLIST.md, with witness names |
| 11 | Any error | the exact text of every `ERR`, `FAIL`, `[HALT]` or fault line, plus what you were doing |

Do **not** paste the Wi-Fi password anywhere. `wifi show` never prints it.

## 8. If X then Y (troubleshooting)

| Symptom | Check / do |
|---|---|
| No serial output at all | Data-capable USB cable? Right COM port (`python -m serial.tools.list_ports`)? Another program holds the port (VS Code Serial Monitor, Pair C backend)? Re-flash the UF2. No `RPI-RP2` drive in BOOTSEL = cable or board problem |
| Output stops after a few lines / the Pico resets | Watchdog: copy the `[BOOT] previous reset:` line. `selftest` rows `task ...` / `watchdog` show which heartbeat is stale |
| `limit GP18` / `GP20` reads HIGH with nothing pressed | Switch wired NO instead of NC, connector off, broken wire, or the switch is not to GND. Fix before any motor power. Motion stays refused |
| Both limits HIGH | Common GND of the switches missing |
| `sonar` always FAIL (NO_ECHO / TIMEOUT / stale) | 5 V supply to the HC-SR04, common GND, ECHO through the 5 V→3.3 V divider to GP26, TRIG on GP27 (config/pins.h), trigger wire, aim at a flat target within range |
| `sonar` OK but distance wrong vs the ruler | aim/reflections; recalibrate (CALIBRATION_RUNBOOK) |
| A button reads PRESSED at rest | wired to the wrong rail, shorted, or stuck. Buttons are active-low with pull-ups |
| `wifi test` FAIL at config / radio init / SSID found / joined / got IP / TCP connect | see the stage table in WIFI_SETUP.md section 5 (bad auth = code -3, 5 GHz hotspot, missing firewall rule, wrong host IP) |
| `tcp to laptop` FAIL but joined | backend not started with `--pico-listen`, wrong `wifi set host`, firewall, or the network blocks device-to-device traffic |
| Motor refuses to move | `selftest`: calibration INVALID → do CALIBRATION_RUNBOOK; gates not closed; a fault latched; limit reads HIGH; sonar FAIL. This is the designed behaviour, not a bug |
| Fault latched (`faults` FAIL) | read the fault names; remove the cause (limit, sonar, gate), then press Start Over (first press clears if safe, second runs the reset: BENCH_CHECKLIST J g). The motor stays off while latched |
| Camera check times out (CAMERA_ERROR after 15 s) | `link` mode vs what is running on the laptop; `selftest` rows `usb link` / `tcp to laptop`; the backend terminal shows whether the request arrived; with USB, only one program may hold the COM port |
| `wifi save` / `cal save` refused | the carriage is moving; flash writes happen only with the motor idle |
| MG996R creeps while "stopped" | neutral not trimmed: `servo neutral <us>` (CALIBRATION_RUNBOOK Step 0b) |
| `servo test` refused | read the reason: game in progress, fault latched, a limit HIGH (an unplugged NC switch reads HIGH), gates not closed, or this is an MD10C build |
| MG996R moves to an angle and holds | positional servo: **stop, do not couple**, see MOTOR_MG996R_POSITIONAL_PROPOSAL.md |
| `FAULT_STALL` (`SERVO_CR` build only) | powered move without 1 cm of sonar progress in 1.5 s: jammed carriage, belt slipping, servo too weak at this offset, or the sonar is not seeing the carriage |
| Calibration INVALID with `BAD_VERSION` after the update | the old (v1, MD10C) record is rejected on purpose: calibrate again |
