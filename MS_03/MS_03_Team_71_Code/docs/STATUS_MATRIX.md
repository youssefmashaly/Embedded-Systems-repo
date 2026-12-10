# Team 71 MS3: status matrix for `team71_final`

Labels: NOT STARTED · IMPLEMENTED · HOST TESTED · PICO BUILD PASSED · HARDWARE VERIFIED · PENDING-HARDWARE · BLOCKED.

**No Pico W, motor, sensor, access point or camera was connected while this was produced, and no bench output has
been pasted by a team member. Nothing here is HARDWARE VERIFIED.** HOST TESTED means pure-logic tests on the PC
(`ctest`). It says nothing about timing or electrical behaviour. PICO BUILD PASSED means the code compiles and links
for `pico_w` with `-Wall -Wextra -Werror`.

Host suites (24, all passing, 1183 checks, 2026-12-10, after the MD10C decisions: FAULT_STALL only in SERVO_CR, so test_motion_safety_servocr and test_servo_motion_servocr were added; reset-servo step added test_rservo; default build = MD10C; R1 added test_calib, test_cal_ctl, test_console; R2 test_netcfg; R3 test_link; R4 test_selftest; V4 cross-check test_stateflow_contract; MG996R test_servo_cr, test_servo_motion). The same 24 suites also pass when the whole tree is compiled with `-DTEAM71_MOTOR_DRIVER=MOTOR_DRV_SERVO_CR`:
- test_debounce 7 checks
- test_pinout 24
- test_counters 39
- test_fsm 90
- test_fsm_startover_anytime 89
- test_fsm_ms3 50
- test_rtos_config 30
- test_actuators 32 (+ reset-gate RAM trims, drop pulses unchanged)
- test_sonar 15
- test_motion_safety 55 (MD10C: never FAULT_STALL; no progress -> MOVE_TIMEOUT)
- test_motion_safety_servocr 56 (same file, SERVO_CR macro: stall checks)
- test_e2e 64 (+ camera TIMEOUT / ERROR / no answer are silent)
- test_proto 55
- test_calib 85
- test_cal_ctl 143
- test_console 63 (+ rservo, buzz test)
- test_netcfg 36
- test_link 49
- test_selftest 38
- test_servo_cr 28 (MG996R mapping, clamp, deadband, window property)
- test_servo_motion 16 (motion_safety output through the CR mapping; MD10C macro: no-progress -> MOVE_TIMEOUT)
- test_servo_motion_servocr 16 (same file, SERVO_CR macro: stall -> FAULT_STALL, neutral)
- test_stateflow_contract 67 (Ahmed's V4 contract points a/b/c + F1 regression through the real supervisor layer)
- test_rservo 36 (reset-servo `rservo` logic: window, refusals, test sequence, abort, preempt, events not forwarded)

Also passing: `tools/ownership_audit.py` (R1–R11), the stub `--self-test` (9 checks), `tools/link_e2e.py` (33 checks,
firmware camlink against Pair C's real backend with a simulated camera) and Pair C's pytest (88 passed, 2 skipped).

## Tasks
| Item | Status | Evidence / what is missing |
|---|---|---|
| T1 MotorSafetyMotion (prio 6, 5 ms) | HOST TESTED (logic) · PICO BUILD PASSED · PENDING-HARDWARE | `test_motion_safety`, `test_e2e`. Measured stop latency + scope: tests C, D, J |
| T2 Ultrasonic (prio 5, 70 ms) | HOST TESTED (validation logic) · PICO BUILD PASSED · PENDING-HARDWARE | `test_sonar`. Echo timing under Wi-Fi: test E |
| T3 SupervisorFSM (prio 4, 10 ms) | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | `test_fsm*`, `test_e2e` (fake queues). Test F/H |
| T4 Buttons (prio 3, 10 ms) | HOST TESTED (debounce) · PICO BUILD PASSED · PENDING-HARDWARE | `test_debounce`. Test B |
| T5 Actuators (prio 3, 10 ms) | HOST TESTED (gate machine, interlock, tones) · PICO BUILD PASSED · PENDING-HARDWARE | `test_actuators`, `test_e2e`. "Done" is a travel-time **estimate**, not a measurement. Test F/G |
| T6 CameraWiFi (prio 2, event-driven) | HOST TESTED (protocol/camlink) · PICO BUILD PASSED · PENDING-HARDWARE | `test_proto`, `test_link`, `link_e2e`. Sockets, cyw43 and USB CDC never ran: test H |
| T7 Diagnostics (prio 1, 250 ms) | PICO BUILD PASSED · PENDING-HARDWARE | output format reviewed only; command parsing HOST TESTED (`test_console`), selftest verdicts HOST TESTED (`test_selftest`). Test A |

## Queues, notifications, event groups (all static, creation checked)
| Item | Status | Notes |
|---|---|---|
| qButtons (16) | HOST TESTED (flow, fake queue) · PICO BUILD PASSED · PENDING-HARDWARE | test B (queue-full) |
| qMotionCmd (4) | HOST TESTED (full queue never causes motion) · PICO BUILD PASSED · PENDING-HARDWARE | `test_e2e` C |
| STOP task notification | HOST TESTED (logic) · PICO BUILD PASSED · PENDING-HARDWARE | |
| qMotionEvt (8) | HOST TESTED (flow) · PICO BUILD PASSED · PENDING-HARDWARE | failed send latches FAULT_QUEUE_FULL |
| qSonarLatest (1, overwrite) | HOST TESTED (semantics in e2e) · PICO BUILD PASSED · PENDING-HARDWARE | |
| qActuatorCmd / qActuatorEvt (8/8) | HOST TESTED (flow) · PICO BUILD PASSED · PENDING-HARDWARE | |
| qCameraReq / qCameraResult (2/4) | HOST TESTED (flow, stale ids) · PICO BUILD PASSED · PENDING-HARDWARE | |
| qLog (16, lossy) | PICO BUILD PASSED · PENDING-HARDWARE | |
| qDiagCmd (4) | PICO BUILD PASSED · PENDING-HARDWARE | |
| qSupStatus / qMotorStatus (1/1, overwrite) | PICO BUILD PASSED · PENDING-HARDWARE | |
| egFaults | HOST TESTED (latch/clear rules) · PICO BUILD PASSED · PENDING-HARDWARE | only the Motor task clears it |
| egStatus | PICO BUILD PASSED · PENDING-HARDWARE | USB_UP added in R3 |
| qCalCmd / qCalReply / qCalStatus (4/8/1) | HOST TESTED (controller logic) · PICO BUILD PASSED · PENDING-HARDWARE | R1 |
| qStoreReq / qStoreRes (1/2) | PICO BUILD PASSED · PENDING-HARDWARE | R2; flash write only with the motor off |
| qCamCtl / qWifiTest (2/8) | PICO BUILD PASSED · PENDING-HARDWARE | R2 |
| qUsbTx / qUsbRx (2/4) | HOST TESTED (camlink logic behind them) · PICO BUILD PASSED · PENDING-HARDWARE | R3; USB CDC never ran |
| egHeartbeat | PICO BUILD PASSED · PENDING-HARDWARE | test A/J |

## Functions
| Item | Status | Notes |
|---|---|---|
| ISR echo capture (raw shared GPIO IRQ + alarm-ended trigger) | IMPLEMENTED · PICO BUILD PASSED · PENDING-HARDWARE | coexistence with the CYW43 IRQ unproven: test E. PIO path NOT STARTED (not needed unless E fails) |
| Motor safety state machine | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | 56 + 62 + 143 checks (+ 16 in test_servo_motion). **Every game move is refused until a VALID calibration exists** (runtime flash record, R1; the compile-time `TEAM71_CALIBRATION_MEASURED` fallback is off) |
| Limit handling (same-tick stop, wrong end, both, stuck, release filter) | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | test C (Zeyad) |
| Stale-sonar fault | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | test D: the latency number must be measured |
| Reversal dead-time 350 ms | HOST TESTED · PENDING-HARDWARE | scope GP16/GP17 (MD10C) / GP16 pulse width (MG996R) |
| Buttons (debounce, one event per press) | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | test B |
| Actuators (slice 7 once, interlock, gated buzzer) | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | test G. Buzzer gate OFF (type unconfirmed) |
| Camera link (USB + Wi-Fi TCP, JSON lines, `link usb/wifi/both`) | HOST TESTED (`test_link`, `tools/link_e2e.py` vs Pair C's real backend, simulated camera) · PICO BUILD PASSED · PENDING-HARDWARE | Pair C sign-off of protocol v0.1 still UNCONFIRMED. USB CDC and radio never ran: test H |
| `selftest` console command (R4, read-only report) | HOST TESTED (`test_selftest`, 38 checks; console parse) · PICO BUILD PASSED · PENDING-HARDWARE | Sends no command to any task. Runbook: docs/HARDWARE_DAY.md |
| Watchdog (1 s, fed only on fresh heartbeats) | IMPLEMENTED · PICO BUILD PASSED · PENDING-HARDWARE | test A/J |
| Halt hooks (stack overflow, malloc fail, assert, creation fail) | IMPLEMENTED · PICO BUILD PASSED · PENDING-HARDWARE | injection build: `TEAM71_INJECT_CREATE_FAIL_TASK` |
| Diagnostics `rtos` command | IMPLEMENTED · PICO BUILD PASSED · PENDING-HARDWARE | test A |
| USB `hello` / `state` JSON stream for Pair C | IMPLEMENTED · PICO BUILD PASSED · PENDING-HARDWARE | field names from Pair C's v0.1 doc |
| Ownership / forbidden-call audit | HOST TESTED | `tools/ownership_audit.py` (also checked to fail on an injected violation) |
| Build `team71_final` (pico_w) | **PICO BUILD PASSED** | After the MD10C decisions (2026-12-10): default `MD10C` `text` 477,604 B, UF2 947,200 B; optional `SERVO_CR` `text` 478,796 B, UF2 949,760 B; both 0 compiler warnings. Earlier, MG996R step (2026-12-10), clean rebuild, 0 compiler warnings (`-Wall -Wextra -Werror` on our sources), both drivers. `SERVO_CR` (default): UF2 940,032 B, `text` 473,964 B, static RAM 165,060 / 270,336 B (61.1 %, 0x20000000 to the end of .bss). `MD10C`: UF2 937,984 B. 8 KiB record sectors reserved at the end of flash. (R5: UF2 926,208 B, static RAM 164,752 B) |
| Build `team71_stage_a`, `team71_rtos_smoke` | PICO BUILD PASSED | |
| FreeRTOS POSIX simulator / Renode | NOT STARTED | not available on this PC; skipped as allowed by the prompt |

## MG996R carriage servo: OPTIONAL non-default `SERVO_CR` build (docs/MOTOR_MG996R.md)
Confirmed hardware 2026-12-10: the carriage is the MD10C DC motor (default). What this work changed for MD10C: docs/MD10C_DEFAULT_AUDIT.md.
Step 0 answers: variant UNKNOWN, coupling UNKNOWN, MD10C kept as compile-time fallback, no datasheet (every pulse/current figure ASSUMED).

| Item | Status | Evidence / what is missing |
|---|---|---|
| Variant (continuous rotation or positional) | **BLOCKED** on the bench `servo test` | if positional: stop, do not couple, see MOTOR_MG996R_POSITIONAL_PROPOSAL.md |
| Compile-time driver select `TEAM71_MOTOR_DRIVER` (MD10C default, SERVO_CR optional + CMake warning) | PICO BUILD PASSED (both) | 22 host suites pass with either macro |
| CR mapping (neutral ± offset, deadband, span, clamp 1300..1700 us) | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | `test_servo_cr` (incl. 200 000-case window property). All numbers ASSUMED |
| HAL `hal_motor_servo_cr.c` (50 Hz, 1 us, neutral before pin mux, GP17 pulled-down input) | IMPLEMENTED · PICO BUILD PASSED · PENDING-HARDWARE | scope GP16: 20 ms frame, 1500 us at boot |
| Neutral on boot / every fault / halt / invalid calibration | HOST TESTED (logic) · PICO BUILD PASSED · PENDING-HARDWARE | `test_servo_motion`. Watchdog reset: GP16 floats until boot, servo behaviour UNKNOWN (BENCH S4) |
| Ramp, reversal dead-time at neutral, stop into limit, stale sonar | HOST TESTED · PENDING-HARDWARE | `test_servo_motion`, `test_motion_safety` |
| Direction sign from `cal findends` | HOST TESTED · PENDING-HARDWARE | `test_cal_ctl` (all 4 orientations, sign checked on the pulse) |
| Stall / no-progress fault `FAULT_STALL` (bit 15), false-positive guard: **`SERVO_CR` build only** (decision 2026-12-10) | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | `test_motion_safety_servocr`; MD10C never raises it (`test_motion_safety`, mutation-checked). Window 1.5 s / 1 cm = POLICY: BENCH S6 |
| Calibration record v2 (neutral + deadband), old v1 record = INVALID (kept for MD10C too: decision 2026-12-10, one recalibration) | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | `test_calib` |
| `servo status / neutral / deadband / test` | HOST TESTED (logic + parsing) · PICO BUILD PASSED · PENDING-HARDWARE | `test_cal_ctl`, `test_console`; refusals in game / fault / limit HIGH / busy / MD10C build |
| `rtos` / `selftest` driver line | IMPLEMENTED · PICO BUILD PASSED · PENDING-HARDWARE | output never seen on a board |
| Audit R11 (GP17 input-only in the servo driver; driver guards), R2 `hal_motor_set_servo_trim` motor task only | PASSING | also checked to fail on an injected violation |
| Neutral value, still band, safe max span, stall current, supply sag | PENDING-HARDWARE | BENCH_CHECKLIST S1–S8 |
| Positional mode | NOT STARTED (by decision) | proposal only |

## Reset-gate MG996R (GP14) and buzzer (GP19)
| Item | Status | Evidence / what is missing |
|---|---|---|
| MG996R variant on GP14 (positional or CR) | **BLOCKED** on the identification test or a label/seller photo | if CR: unsuitable for the gate, do not couple |
| `rservo status / closed / open / test` (RAM trims, window 1000..2000 us ASSUMED, refusals, abort, preempt) | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | `test_rservo`, `test_actuators`, `test_console`. The "no game" context (IDLE/HOMING, no piece) is read in the task: code review only |
| `RESET_SERVO_CLOSED_US` / `OPEN_US` / `TRAVEL_MS` | ASSUMED (1100 / 1900 / 700) · PENDING-HARDWARE | measure with `rservo`, paste the printed lines |
| `RESET_HOLD_MS` 3000, `DROP_SERVO_*`, `DROP_HOLD_MS` 5000 | unchanged | `test_rservo` checks the values |
| GP14/GP15 on PWM slice 7 (A/B), one 50 Hz timer | PICO BUILD PASSED (static asserts) · PENDING-HARDWARE | `pins.h`, `test_pinout`; scope in bench test G |
| Buzzer GP19 gated OFF (`TEAM71_BUZZER_ENABLED 0`), `b` / `buzz test` | HOST TESTED (parsing, patterns) · PICO BUILD PASSED · wiring BLOCKED | docs/BUZZER.md; audit R7 |
| Camera ERROR / TIMEOUT / no answer: silent | HOST TESTED | `test_e2e` |

## Bench tests (`docs/BENCH_CHECKLIST.md`)
| Test | Status | Witness |
|---|---|---|
| A build/flash, 7 tasks alive, `rtos` table | PENDING-HARDWARE (build part: PICO BUILD PASSED) | Ahmed |
| B buttons, debounce, queue full | PENDING-HARDWARE | Ahmed |
| C limits, motor uncoupled | PENDING-HARDWARE | Zeyad |
| D stale sonar stop latency | PENDING-HARDWARE | Zeyad + Adam |
| E echo capture with Wi-Fi traffic | PENDING-HARDWARE | Adam |
| F columns, drops, 4th drop rejected | PENDING-HARDWARE (needs calibration first) | Zeyad + Adam |
| G servos + camera + motor PWM, GP19 silent | PENDING-HARDWARE | Ahmed |
| H camera loss/timeout/stale ids | PENDING-HARDWARE | Ahmed |
| I load + logging, measured table | PENDING-HARDWARE | Ahmed |
| J fault injection | PENDING-HARDWARE | Zeyad + Ahmed |
| RS reset-gate MG996R identification (docs/RESET_SERVO_MG996R.md §3) and closed/open pulse measurement (§4) | PENDING-HARDWARE | Ahmed, Youssef |
| BZ buzzer wiring from photos, then `buzz test` (docs/BUZZER.md) | BLOCKED on the module photos / markings | Ahmed, Youssef |
| S1–S8 MG996R carriage, optional `SERVO_CR` build only (variant, creep, direction, no-pulse behaviour, current, stall, supply sag, Wi-Fi/echo while running) | PENDING-HARDWARE | Zeyad, Adam, Ahmed |

## Hardware-readiness follow-up (R1..R5)
| Item | Status | Evidence / what is missing |
|---|---|---|
| R1 runtime calibration record (flash, CRC, version, validation rules) | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | `test_calib` (encode/decode, torn write, wrong version, bad CRC, every rule good/bad, boot policy). Flash write/read-back and the CPU blocking time never ran on a Pico |
| R1 calibration mode (`cal ...`, jog / findends / mark / save / clear / abort) | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | `test_cal_ctl`: simulated rail, all 4 GP17/sonar orientations, abort at every step, limit/stale sonar/both limits, command flood, property "invalid calibration never moves outside fenced calibration motion". docs/CALIBRATION_RUNBOOK.md |
| R1 console parser | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | `test_console` |
| R2 Wi-Fi without build-time secrets (WIFI_CONFIGURED=0 + CMake warning, runtime record, priority record > header > none) | HOST TESTED · PICO BUILD PASSED (with and without wifi_secrets.h) · PENDING-HARDWARE | `test_netcfg` (record, masking, priority, not-configured -> CAM_ERROR), `test_console` (wifi commands). docs/WIFI_SETUP.md |
| R2 `wifi test` stages (radio init, SSID found, joined, got IP, TCP connect) | PICO BUILD PASSED · PENDING-HARDWARE | cyw43 scan/join/DHCP/TCP never ran |
| R2 audit R10 (no credentials tracked, wifi_secrets.h ignored) | PASSING | `tools/ownership_audit.py`; probe file with three credential patterns was detected (manual check) |
| R3 camera link over USB AND Wi-Fi (`link usb|wifi|both`, first valid answer wins) | HOST TESTED · PICO BUILD PASSED · PENDING-HARDWARE | `test_link`, `tools/link_e2e.py` (valid/invalid/error/timeout/stale/garbage/duplicate × USB/Wi-Fi/both). docs/CAMERA_LINK_DECISION.md |
| R3 Pair C `--pico-listen` TCP listener + shared validator | HOST TESTED (Pair C pytest) | real Pico W, network and camera: NOT VERIFIED |
| R4 `selftest` + docs/HARDWARE_DAY.md | HOST TESTED (verdict logic) · PICO BUILD PASSED · PENDING-HARDWARE | output on a real board never seen |
| V4 Stateflow cross-check (docs/STATEFLOW_CROSSCHECK.md) | HOST TESTED | one mismatch fixed: column/drop/motion now also need `motion_homed` in every state (position lost mid-game -> NOT_HOMED, not a later FAULT). V4 chart itself not simulated here |
| R5 re-verification (motor off on boot/fault, GP16/17 owner, no printf in tasks 1–6, no tracked credentials, invalid calibration ⇒ no move, Wi-Fi unconfigured ⇒ ERROR) | PASS (static + host evidence) / PENDING-HARDWARE | audit R1/R2/R4/R10, `test_cal_ctl` property, `test_link` routing + no-channel, `test_netcfg`, link_e2e "no channel -> immediate ERROR" |
