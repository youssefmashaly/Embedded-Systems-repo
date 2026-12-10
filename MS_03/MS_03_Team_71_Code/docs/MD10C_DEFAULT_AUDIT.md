# MD10C is the default again: what the MG996R carriage work changed for the MD10C build

**Confirmed hardware (Ahmed, 2026-12-10):** the carriage is the DC motor on the MD10C (GP16 PWM, GP17 DIR).
- Default `TEAM71_MOTOR_DRIVER` = `MD10C` (`config/tuning.h`, `CMakeLists.txt`).
- `SERVO_CR` stays in the tree as an optional build. Configuring it prints a CMake warning.

Baseline for the comparison: commit `d4011d7`, the last commit before the MG996R carriage code.
**Team decisions (Youssef, 2026-12-10):**

| # | Decision | Done in |
|---|---|---|
| 1 | **(a) keep record v2**: MD10C users recalibrate once | no code change |
| 2 | **(b) `FAULT_STALL` compiled only in the `SERVO_CR` build**: the default MD10C build behaves as before the MG996R work; the move timeout is again the only no-progress backstop | `src/logic/motion_safety.c:275-287` (`#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_SERVO_CR`); tests below |
| 3 | **(a) keep** the `rtos` / `selftest` driver line | no code change |
| – | `rservo` "no game" rule = FSM IDLE or HOMING with no piece placed: **accepted** | already in `task_actuators.c` |

Tests for decision 2:
- `test_motion_safety` (default MD10C build) has two cases:
  - a powered move with no progress runs past the stall window, latches **only** `FAULT_MOVE_TIMEOUT` at the move timeout (pre-MG996R behaviour) and **never** `FAULT_STALL`;
  - very slow progress (0.29 cm/s) never latches `FAULT_STALL`.
- `test_servo_motion` (default build): no progress → `MOVE_TIMEOUT`, no `FAULT_STALL`.
- The stall checks still run in the default host build as `test_motion_safety_servocr` and `test_servo_motion_servocr`, the same sources compiled with `TEAM71_MOTOR_DRIVER=MOTOR_DRV_SERVO_CR`.
- Mutation check: with the stall block forced on in the MD10C build, the new MD10C checks fail (3 in test_motion_safety, 1 in test_servo_motion).

Remaining MD10C differences from `d4011d7`, all accepted:
- record v2;
- the extra `rtos`/`selftest` info line;
- the refused `servo` commands;
- unused stall/servo fields in structs;
- `m->stall_armed = false` on non-moving ticks: a write to a field nothing reads in the MD10C build.

The table below is the original audit. Item 2's "Fires in the MD10C build" applied before decision 2.

| # | Item | Where | Effect on the MD10C build | Options (team decides) |
|---|---|---|---|---|
| 1 | Flash calibration record **version 2** | `src/logic/calib.h:16` (`CAL_VERSION 2u`), `calib.h:33-34` (servo fields), `calib.c:14-15` defaults, `:30-31` encode, `:49-50` decode, `:74-78` validate | **Yes, forces one recalibration** for anyone holding a v1 record: a v1 record reads `BAD_VERSION`, so the calibration is INVALID and the motor refuses game moves. The servo fields are harmless for MD10C (defaults 1500/10 always pass `:74-78`). No record has been saved on hardware yet (CALIBRATION_RUNBOOK status PENDING-HARDWARE), so today nobody loses data. | (a) keep v2: one recalibration, simplest, **recommended**; (b) also accept v1 in the MD10C build with default servo fields (more code + tests). |
| 2 | **FAULT_STALL** (no ≥ 1.0 cm fresh-sonar progress within 1500 ms while in a moving state) | `src/logic/rtos_msgs.h:106` (bit 15), `src/logic/motion_safety.c:275-287` (was driver-agnostic; now `SERVO_CR` only), `config/tuning.h:111-112` (`STALL_WINDOW_MS` 1500, `STALL_MIN_PROGRESS_CM` 1.0, POLICY) | **Before decision 2:** fired in the MD10C build too (not in the pre-MG996R firmware). **Now: never in MD10C.** Risk for a DC motor: the slow phases (`DECEL_ALIGN` at `MOTOR_APPROACH_DUTY_PCT` 15 % within `MOTION_APPROACH_CM` 3 cm, BACKOFF at `MOTOR_BACKOFF_DUTY_PCT` 15 %) need ≥ 0.67 cm/s. The real speed at 15 % is **unmeasured**; a slow or loaded motor could trip it (a false fault, safe direction: motor off). | (a) keep as is (extra safety, may false-trip); (b) compile it only in `SERVO_CR` (exact pre-MG996R MD10C behaviour); (c) keep it, set the thresholds from a bench run (speed at 15 % duty, logged by `rtos`). Recommended: (c), with (b) as a fallback if it false-trips on the bench. |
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

- 24 host suites pass in the default (MD10C) host build. This includes the two `*_servocr` targets.
- The same 24 also pass with `-DTEAM71_MOTOR_DRIVER=MOTOR_DRV_SERVO_CR` for the whole tree.
- Both Pico builds (`MD10C` default, `SERVO_CR`) compile with 0 warnings.
- Hardware: PENDING-HARDWARE.
