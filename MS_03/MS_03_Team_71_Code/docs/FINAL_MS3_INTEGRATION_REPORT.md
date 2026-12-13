# Team 71 MS3 software integration status — sonar correction

**USB CDC update (2026-12-12):** The Diagnostics task's 512-word stack was inadequate for its 1536-byte compiler frame plus nested Pico stdio formatting. It is now 2048 words, and USB initialization starts immediately after motor-off initialization. The rebuilt `team71_final.uf2` compiles and 27/27 host tests pass. Physical COM enumeration of this new image remains unverified; see [USB_CDC_RECOVERY.md](USB_CDC_RECOVERY.md).

**FreeRTOS heap report update:** The team's live USB check confirmed all seven tasks and sonar active with Wi-Fi unconfigured, while `rtos` showed `free=0, min=0`. This was the lazy, uninitialized `heap_4` counter state, not evidence of 64 KiB exhaustion. `rtos` and `selftest` now distinguish uninitialized from initialized/exhausted without allocating memory; see [HEAP_DIAGNOSTICS.md](HEAP_DIAGNOSTICS.md). The rebuilt Pico W UF2 compiles and 27/27 host tests pass; the new on-board output remains to be checked.

Branch: `feature/ahmed-ms3-integration`. No flash, push or merge was performed. A pre-correction tracked diff and timed-controller copies are saved under ignored `b/pre_sonar_backup/`; the earlier Git backup branch is `backup-team71-ms3-preintegration-20261212`.

## A. Audit and corrections

The previous MD10C path estimated carriage position by motor-on time and required a physical Confirm after a timed stop. That assumption is obsolete. `src/logic/sonar_motion.c` now uses filtered HC-SR04 echo and a manually captured HOME echo to calculate `x = sign × (echo − HOME echo)`. Target positions are 0, 4, 11 and 18 cm; every request uses target minus current measured x. Motor-on time is used only for watchdog accounting. The physical Confirm shortcut was removed: alignment now requires PWM off and three fresh in-tolerance echoes after settling. The single far NC GP18 HIGH immediately latches a stop fault, including open-wire cases. No automatic reversal follows an unresolved fault. The old timed controller files were removed from this worktree.

## B. Main changed files

- `config/tuning.h`: feedback thresholds, watchdog, travel bound and default-off physical direction/end-protection interlocks. `MOTOR_DIRECTION_VERIFIED=0` and `MOTOR_END_PROTECTION_VERIFIED=0` ship deliberately; `MOTOR_DIR_LEVEL_RIGHT` is a placeholder. Coast compensation remains 0 cm until measured.
- `src/logic/sonar_motion.{c,h}`, `motion_safety.{c,h}`, `rtos_msgs.h`: witnessed sensor orientation, three-ping HOME capture, signed target control, approach duty, settle/verify, deadtime, loss-of-echo, stall, bounds, limit and timeout faults.
- `src/tasks/task_sonar.c`, `task_motor.c`, `task_supervisor.c`, `task_diag.c`, `rtos_app.h`, `src/logic/console.{c,h}`: 3-sample median of validated echoes, status fields and USB commands; no timed Confirm approval.
- `tests/host/test_sonar_motion.c`, `test_console.c`, `tests/host/CMakeLists.txt`: measured-echo simulations for all requested moves, orientation and safety cases.
- `pair-c-web-vision-main/frontend/app.js`, `backend/state.py`, `docs/COMMUNICATION_PROTOCOL.md`: sonar status language and protocol fields; USB state line limit raised to 1024 bytes for the added fields while TCP camera lines remain at 512 bytes. Website remains read-only.
- `docs/CURRENT_HARDWARE_RUNBOOK.md`, `PIN_MAP.md`, `BUILD.md`, `RTOS_ARCHITECTURE.md`: current setup and limitations. Older two-switch documents are historical.

The other uncommitted servo, buzzer, FSM, camera, Wi-Fi, USB and website integration changes from the prior work remain in this branch's working tree.

## C. GPIO

GP2/3/4 columns; GP5 Drop; GP6 Confirm; GP7 Start Over; GP14 reset MG996R; GP15 drop SG90; GP16 MD10C PWM; GP17 MD10C DIR; GP18 far NC switch; GP19 passive buzzer PWM; GP26 HC-SR04 ECHO through divider; GP27 TRIG. GP20 unused. GP14/15 share slice 7 with independent channels.

## D. Motion, calibration and safety

All 12 requested column transitions passed for both sonar directions. Returns 1/2/3→HOME passed. The test injects echo readings from simulated carriage positions; it never derives position from elapsed time. The controller refuses motion until the operator witnesses a 2–6 cm manual echo change, selects sign, returns to marked HOME, and obtains three stable fresh HOME pings. A 9 s motor-on watchdog, 10 s move deadline, 250 ms echo freshness, measured travel bound −1..19 cm, stall check, 350 ms reversal pause and GP18 HIGH stop remain active. HOME_ESTIMATED means sonar-based HOME, never a HOME switch. A lack of a HOME-end switch and unmeasured coast/tolerance prohibit unattended physical rail use.

USB procedure with motor supply OFF: `motion status`; `motion observe`; manually move carriage outward about 4 cm; `motion status`; `motion sign +` for increasing echo or `motion sign -` for decreasing echo; manually return to marked HOME; `motion reference`; `motion status`. The sensor must face a target on the carriage across the full rail. To verify motor direction, uncouple the carriage, keep independent cutoff ready, use a guarded low-duty bench check to determine GP17 outward polarity. Fit and verify independent end protection and cutoff, then set `MOTOR_DIR_LEVEL_RIGHT`, `MOTOR_DIRECTION_VERIFIED=1` and `MOTOR_END_PROTECTION_VERIFIED=1` and rebuild. The default UF2 will not energize the MD10C for game travel.

## E–I. Preserved integration

The reset/drop servos use independent configurable pulse endpoints on slice 7, 50 Hz, with 3 s/5 s holds; actual loaded endpoints and 90° travel still require physical calibration. The GP19 passive buzzer uses PWM patterns and `buzz test`. The FSM counts after completed drop close only; `[3,3,3]` enables validation. Camera VALID/INVALID/ERROR/TIMEOUT and stale request handling, Wi-Fi TCP camera path and USB JSON status remain. The dashboard can select live Pico serial status and has no machine-control endpoint. Real camera calibration, Wi-Fi and physical actuator verification are **NOT TESTED**. The Stateflow `.slx` was not edited or run; update its motion alignment and HOME logic to the sonar feedback behavior and revalidate in MATLAB.

## J. Software evidence

- **PASS** `cmake --build hb -j 4` with MSYS UCRT GCC.
- **PASS** `ctest --test-dir hb --output-on-failure`: 27/27 (debounce, pinout, counters, FSM, servos, buzzer-related actuator patterns, sonar, MD10C feedback configured/unconfigured/missing-end-interlock, optional SERVO_CR regression, console, protocol, link, Stateflow contract).
- **PASS** `hb/test_sonar_motion.exe`: HOME→1 +4, HOME→2 +11, HOME→3 +18; 1→1 0, 1→2 +7, 1→3 +14; 2→1 −7, 2→2 0, 2→3 +7; 3→1 −14, 3→2 −7, 3→3 0 cm; both `sign=+1` and `sign=−1`; return from each column. Also tested invalid reference, sensor loss/stale, GP18, held switch, deadtime, no progress, timeout, overshoot and cancellation.
- **PASS** `cmake --build b --target team71_final -j 4`: configured as `PICO_BOARD=pico_w`, `TEAM71_MOTOR_DRIVER=MD10C`; UF2 `b/team71_final.uf2`.
- **PASS** `git diff --check`.
- **PASS** `python -I MS_03/MS_03_Team_71_Code/tools/ownership_audit.py`: rules R1–R11; `node --check pair-c-web-vision-main/frontend/app.js`; Python syntax compilation of the changed vision modules.
- **NOT RUN** physical rail, servo, buzzer, USB board telemetry, real camera and Wi-Fi tests. Python vision/backend packages are not installed in this Windows environment.

## K–M. Build and next physical work

From PowerShell in the firmware directory, with the Pico SDK environment installed:

```powershell
$env:PICO_BOARD='pico_w'
cmake -S . -B b -G Ninja -DTEAM71_MOTOR_DRIVER=MD10C
cmake --build b --target team71_final -j 4
```

UF2: `MS_03/MS_03_Team_71_Code/b/team71_final.uf2` when built there, or repository `b/team71_final.uf2` for the current build. Follow `CURRENT_HARDWARE_RUNBOOK.md` in order: all power disconnected; USB input/echo diagnostics; independent empty gate and buzzer checks; uncoupled MD10C direction; motor-off sonar witness and HOME reference; protected empty-carriage movement; empty game and camera simulation; website/real camera last. Measure coast, tolerance, sensor repeatability, motor direction, limit stop latency and independent cutoff before placing pieces. Do not treat software PASS as physical verification.
