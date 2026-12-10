# MD10C is the default again: what the MG996R carriage work changed for the MD10C build

**Confirmed hardware (Ahmed, 2026-12-10):** the carriage is the DC motor on the MD10C (GP16 PWM, GP17 DIR).
- Default `TEAM71_MOTOR_DRIVER` = `MD10C` (`config/tuning.h`, `CMakeLists.txt`).
- `SERVO_CR` stays in the tree as an optional build. Configuring it prints a CMake warning.

Baseline for the comparison: commit `d4011d7`, the last commit before the MG996R carriage code.
**Nothing below was removed or loosened.** Each item is a proposal for the team to decide.

| # | Item | Where | Effect on the MD10C build | Options (team decides) |
|---|---|---|---|---|
| 1 | Flash calibration record **version 2** | `src/logic/calib.h:16` (`CAL_VERSION 2u`), `calib.h:33-34` (servo fields), `calib.c:14-15` defaults, `:30-31` encode, `:49-50` decode, `:74-78` validate | **Yes, forces one recalibration** for anyone holding a v1 record: a v1 record reads `BAD_VERSION`, so the calibration is INVALID and the motor refuses game moves. The servo fields are harmless for MD10C (defaults 1500/10 always pass `:74-78`). No record has been saved on hardware yet (CALIBRATION_RUNBOOK status PENDING-HARDWARE), so today nobody loses data. | (a) keep v2: one recalibration, simplest, **recommended**; (b) also accept v1 in the MD10C build with default servo fields (more code + tests). |
| 2 | **FAULT_STALL** (no ≥ 1.0 cm fresh-sonar progress within 1500 ms while in a moving state) | `src/logic/rtos_msgs.h:103` (bit 15), `src/logic/motion_safety.c:275-283` (driver-agnostic), `config/tuning.h:111-112` (`STALL_WINDOW_MS` 1500, `STALL_MIN_PROGRESS_CM` 1.0, POLICY) | **Fires in the MD10C build too.** Not in the pre-MG996R firmware. Risk for a DC motor: the slow phases (`DECEL_ALIGN` at `MOTOR_APPROACH_DUTY_PCT` 15 % within `MOTION_APPROACH_CM` 3 cm, BACKOFF at `MOTOR_BACKOFF_DUTY_PCT` 15 %) need ≥ 0.67 cm/s. The real speed at 15 % is **unmeasured**; a slow or loaded motor could trip it (a false fault, safe direction: motor off). | (a) keep as is (extra safety, may false-trip); (b) compile it only in `SERVO_CR` (exact pre-MG996R MD10C behaviour); (c) keep it, set the thresholds from a bench run (speed at 15 % duty, logged by `rtos`). Recommended: (c), with (b) as a fallback if it false-trips on the bench. |
| 3 | `rtos` / `selftest` output | `src/tasks/task_diag.c:294-298` (`motor driver: MD10C pulse=0us neutral=1500us deadband=10us max_span=+-0us ...`), `task_diag.c:391-395` (selftest INFO row) | One extra **information line**; no verdict changes. For MD10C the `neutral/deadband` figures are meaningless (servo-only). Pair C parses only `{` JSON lines, so the dashboard is unaffected. | (a) keep; (b) print only `motor driver: MD10C calibration=...` in the MD10C build (cosmetic). |
| 4 | `servo ...` commands | `src/logic/console.c` (`parse_servo`), `src/logic/cal_ctl.c` (refused: "this build drives the MD10C"), `task_diag.c:177-183` | Present but **refused** in MD10C; `servo status` says "this build drives the MD10C: no servo". | keep (harmless). |
| 5 | Motor task plumbing | `src/tasks/task_motor.c:206` (`driver_md10c`), `:218` (`hal_motor_set_servo_trim`, MD10C stub returns false: no-op), `:281-284` (status fields) | No behaviour change; `motor_status_t` / `cal_status_t` are a few bytes larger. | keep. |
| 6 | Calibration `cal start` / `cal save` | `src/logic/cal_ctl.c` | Copies the default servo fields into the draft; the MD10C steps (findends with GP17, marks, tol) are unchanged and host-tested with `-DTEAM71_MOTOR_DRIVER=MOTOR_DRV_MD10C`. | keep. |

## GP17 in the default build

`src/hal/hal_motor_limits.c` is compiled only under `#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C` (line 17). That code is identical
to `d4011d7` apart from the guard and three stubs:
- `gpio_init` / `gpio_put(0)` / `GPIO_OUT` on GP17 (lines 25-27);
- direction written only while PWM is 0 (lines 64-66);
- powered reversal refused (lines 60-63).

GP17 is the MD10C **DIR output**, as before.

## Ownership audit R11

R11 applies only to the servo driver:
- `tools/ownership_audit.py:135-140` checks GP17 only when the file is `src/hal/hal_motor_servo_cr.c`;
- `:166-170` checks that each driver file is under its own guard: servo file → `SERVO_CR`, `hal_motor_limits.c` → `MD10C`.

These are static source checks. In the MD10C build `hal_motor_servo_cr.c` compiles to nothing. R1/R2 still restrict GP16/GP17
writes to the two motor HAL files and their calls to the motor task.

## Tested

- 22 host suites pass with the default (MD10C) macro.
- The `SERVO_CR` Pico build compiles with 0 warnings.
- Hardware: PENDING-HARDWARE.
