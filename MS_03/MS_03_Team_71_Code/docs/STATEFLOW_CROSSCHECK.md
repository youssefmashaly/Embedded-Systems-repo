# V4 Stateflow contract ↔ firmware cross-check (for Ahmed)

**Servo calibration update (2026-12-12):** Add `drop_servo_ready`, `reset_servo_ready`,
and `servo_cal_active` as guards for normal column, Drop, Confirm, and Start Over events.
Uncalibrated gates cannot be commanded open. Diagnostic calibration is allowed only with
the motor stopped in empty IDLE/HOMING and no latched fault; it is outside the game FSM.
An empty-game fault can return to HOMING after the fault clears without opening an
uncalibrated reset gate. OPEN/CLOSED events are travel-time estimates, not feedback.
The `.slx` has not been edited or validated.

**Web control update (2026-12-12):** Model the six authenticated USB commands as a second source of the
same `BTN_EV_PRESS` logical events as GP2–GP7. Add wrong-boot, duplicate-ID and busy rejection before
the event, and a post-FSM acknowledgment carrying accepted/rejected and the block reason. No state or
counter transition changes are required. The `.slx` was not edited or validated.

Source of the contract: `pair-c-web-vision-main/docs/V4_STATEFLOW_INTERFACE_CONTRACT.txt` (DRAFT, 2026-12-09).
Firmware compared: `MS_03/MS_03_Team_71_Code` at the commit that adds this file. All file:line references are to
that commit. The `.slx` was **not** opened or changed.

**Status of everything below: HOST TESTED (PC unit tests of the pure logic) and PICO BUILD PASSED.
Nothing is HARDWARE VERIFIED.** Gate "opened/closed" are servo travel-time estimates (no position sensor).

## 0. One mismatch found and fixed (point c)

| | |
|---|---|
| What | After the motor lost its position mid-game (`cal clear` typed while the carriage is parked and the game is in READY / MOVING-idle), the FSM stayed in READY and still reported `col_enabled = 1` and `motion_allowed = 1`. A column press was accepted and sent a MOVE. The motor refused it (`MS_CAL_REQUIRED`), and the FSM latched a FAULT 11 s later (`FSM_MOVE_TIMEOUT_MS`). The motor never moved, so this was **not unsafe**, but it contradicted contract point 3 / point c: "never pretend calibrated position exists" and "column_allowed calculated and enforced by FSM". |
| Why it was reachable | `cal start` is refused unless the game is IDLE/HOMING (`src/logic/cal_ctl.c:116`), but `cal clear` outside calibration mode only needs the motor parked (`src/logic/cal_ctl.c:298`), and the FSM only re-checked `motion_homed` in IDLE (`src/logic/fsm.c:177`). |
| Fix | `column_guard` and `drop_guard` refuse with `FSM_BLOCK_NOT_HOMED` when `motion_homed` is false in **any** state (`src/logic/fsm.c:75`, `:91`); `motion_allowed` also requires `motion_homed` (`src/logic/fsm.c:372`). Refusals only: no new motion path. Counters are kept. |
| Proof | `tests/host/test_stateflow_contract.c:202-216`. Before the fix: 4 checks FAILED (output in the commit message of this change); after: 54/54 pass. All earlier suites still pass. |

No other behaviour was changed.

## 1. Answers to items A–G

### A. FSM states (`src/logic/fsm.h:22-39`) and entry/exit actions

The firmware has **no separate entry/exit functions**. Actions happen in the transition that enters a state
(`go()` at `src/logic/fsm.c:15`), and the **output levels are derived from the state every step**
(`src/logic/fsm.c:368-373`). Every 10 ms step: safety check → camera result → time/status progress → buttons →
levels (`src/logic/fsm.c:338-387`).

| State | Entered by (file:line) | Action on entry | Level while in state | Left by |
|---|---|---|---|---|
| `FSM_HOMING` | boot `fsm_init` (`fsm.c:327-336`); IDLE when position lost (`fsm.c:177-181`); end of reset if not homed (`fsm.c:254`) | none | no gate open, motion not allowed, all buttons refused (`busy_reason` `fsm.c:64`) | `motion_homed && !motion_fault` → IDLE (`fsm.c:170-175`) |
| `FSM_IDLE` | HOMING (`fsm.c:172`), reset done (`fsm.c:254`) | message only | motion allowed if homed | column press → MOVING (`fsm.c:310-323`); position lost → HOMING |
| `FSM_MOVING` | column accepted (`fsm.c:321`) | `move_to_column` = MOVE command (`supervisor_logic.c:115-119`, aligned mirror cleared) | motion allowed | `!moving && aligned_column == selected` → READY (`fsm.c:184-188`); `FSM_MOVE_TIMEOUT_MS` 11 s → FAULT (`fsm.c:189`) |
| `FSM_READY` | aligned (`fsm.c:186`); drop counted, not full (`fsm.c:217`) | none | Drop enabled if guards hold (`fsm.c:85-98`) | Drop → DROP_OPENING (`fsm.c:302-308`); column → MOVING |
| `FSM_DROP_OPENING` | Drop accepted (`fsm.c:306`) | — | `drop_gate_open = 1` (`fsm.c:368`) → OPEN_DROP sent once (`supervisor_logic.c:136`) | gate opened → DROP_HOLDING (`fsm.c:193-197`); 2 s → FAULT (`fsm.c:198`) |
| `FSM_DROP_HOLDING` | `fsm.c:195` | — | `drop_gate_open = 1` | `DROP_HOLD_MS` 5000 → DROP_CLOSING (`fsm.c:202-207`) |
| `FSM_DROP_CLOSING` | `fsm.c:204` | `drop_gate_open = 0` → CLOSE_DROP sent (`supervisor_logic.c:134`) | — | gate closed → **count +1** (`fsm.c:212`) → FULL or READY (`fsm.c:213-218`); 2 s → FAULT (`fsm.c:221`) |
| `FSM_FULL` | 9th counted drop (`fsm.c:214`) | message "press Confirm" | Confirm and Start Over enabled | Confirm → VALIDATING; Start Over → RESET_OPENING |
| `FSM_VALIDATING` | Confirm (`fsm.c:289-300`) | new `request_id` → `validation_request_id` → qCameraReq (`supervisor_logic.c:127-131`) | everything refused (BUSY) | VALID → WIN; INVALID → RESET_OPENING + LOSE; ERROR/TIMEOUT → CAMERA_ERROR (`fsm.c:134-165`); own 15 s timeout → CAMERA_ERROR (`fsm.c:225-231`) |
| `FSM_WIN` | `fsm.c:148` | tone WIN (1) (`fsm.c:149`) | Start Over enabled | Start Over → RESET_OPENING (no loss) |
| `FSM_CAMERA_ERROR` | `fsm.c:160`, `fsm.c:228` | error text, **no tone** | Confirm (retry, new id) and Start Over enabled | Confirm → VALIDATING; Start Over → RESET_OPENING |
| `FSM_RESET_OPENING` | `start_reset` (`fsm.c:51-57`) from INVALID, Start Over, FAULT acknowledge | `pending_request_id = 0` | `reset_gate_open = 1` (`fsm.c:369`) | opened → RESET_HOLDING (`fsm.c:234-238`); 2 s → FAULT |
| `FSM_RESET_HOLDING` | `fsm.c:236` | — | `reset_gate_open = 1` | `RESET_HOLD_MS` 3000 (UNVERIFIED value) → RESET_CLOSING (`fsm.c:243-248`) |
| `FSM_RESET_CLOSING` | `fsm.c:245` | CLOSE_RESET sent | — | closed → **counters [0,0,0]**, selected 0 (`fsm.c:252-253`) → IDLE if homed else HOMING (`fsm.c:254`); 2 s → FAULT |
| `FSM_FAULT` | `enter_fault` (`fsm.c:41-49`) from: latched safety bit (`fsm.c:349-350`), box moving in a gate cycle (`fsm.c:353-354`), move/gate timeouts | `stop_motor` (→ task notify STOP), tone FAULT (3), `pending_request_id = 0`; FSM-level faults also latch `FAULT_SUPERVISOR` system-wide (`task_supervisor.c:68-69`) | nothing enabled except Start Over | see FAULT recovery in §3c |

### B. Accepted events (no numeric `event_code` in firmware)

The firmware does not use one `uint8 event_code`. Each input is a **typed queue message** that the supervisor
turns into a one-step flag or a level in `fsm_inputs_t` (`src/logic/fsm.h:72-95`). Numeric IDs that do exist:

| Source | Type / IDs (file:line) |
|---|---|
| Buttons → `qButtons` | `btn_id_t`: COL1=0, COL2=1, COL3=2, DROP=3, CONFIRM=4, START_OVER=5; `BTN_EV_PRESS=1`, `RELEASE=2` (`src/logic/rtos_msgs.h:12-14`). Only PRESS is used (`supervisor_logic.c:16`). |
| Motor → `qMotionEvt` | `MEVT_MOVING=1, ALIGNED=2, STOPPED=3, LIMIT_HIT=4, ABORTED=5, STALE_SONAR=6, FAULT=7, HOMED=8, FAULT_CLEARED=9, REFUSED=10, CALIBRATING=11` (`rtos_msgs.h:22-35`), mapped at `supervisor_logic.c:28-41` |
| Actuators → `qActuatorEvt` | `AEVT_DONE=1, AEVT_FAULT=2` with `act_op_t` OPEN_DROP=1, CLOSE_DROP=2, OPEN_RESET=3, CLOSE_RESET=4 (`actuator_logic.h:18-23`, `rtos_msgs.h:55-56`), mapped at `supervisor_logic.c:43-52` |
| CameraWiFi → `qCameraResult` | `CAM_VALID=1, CAM_INVALID=2, CAM_ERROR=3, CAM_TIMEOUT=4` + `request_id`, `session_id` (`rtos_msgs.h:59-61`), mapped at `supervisor_logic.c:55-66` (TIMEOUT and anything unknown → `FSM_VAL_ERROR`) |
| Faults → `egFaults` bits | 15 bits `FAULT_LIMIT_RIGHT` … `FAULT_SUPERVISOR` (`rtos_msgs.h:88-103`); any bit → `motion_fault` (`supervisor_logic.c:102`) |
| Tones (output) | `TONE_NONE=0, WIN=1, LOSE=2, FAULT=3` (`actuator_logic.h:42`) = V4 `buzzer_pattern` 0..3 (checked: `test_stateflow_contract.c:105-106`) |

### C. Gate close → counter → puzzle full (actual sequence)

1. Drop press accepted → `FSM_DROP_OPENING`; `drop_gate_open=1` → supervisor sends `ACT_OP_OPEN_DROP`
   (`fsm.c:302-308`, `supervisor_logic.c:136`). Count unchanged.
2. Actuators: travel estimate over → `AEVT_DONE OPEN_DROP` (`task_actuators.c:66`) → `drop_gate_opened`
   (`supervisor_logic.c:47`) → `FSM_DROP_HOLDING` (`fsm.c:193-197`).
3. `DROP_HOLD_MS` (5000) → `FSM_DROP_CLOSING` (`fsm.c:202-207`); supervisor sends `ACT_OP_CLOSE_DROP`
   (`supervisor_logic.c:134`) and, when the queue accepted it, **clears its "closed" mirror**
   (`sup_act_sent`, `supervisor_logic.c:73`), so an old "closed" cannot count.
4. Actuators: close travel over → `AEVT_DONE CLOSE_DROP` (`task_actuators.c:67`) → `drop_gate_closed=1`
   (`supervisor_logic.c:48`).
5. Next supervisor step, in `FSM_DROP_CLOSING`: `counters_add_piece(selected)` — **the only increment in the
   firmware** (`fsm.c:212`; counters refuse a 4th: `counters.c:18-19`).
6. Same step: `counters_all_full` → `FSM_FULL` ("puzzle_completed"), else READY (`fsm.c:213-218`).
   `confirm_enabled` becomes true on that step (`fsm.c:379`, guard `fsm.c:101-109`).

### D. Camera VALID / INVALID / ERROR / TIMEOUT and reset paths

```
Confirm (FULL or CAMERA_ERROR, [3,3,3])         fsm.c:289-300  new request_id (never 0)
  → qCameraReq {request_id, session_id=boot id}  supervisor_logic.c:127-131, task_supervisor.c:74
  → CameraWiFi sends validation_requested on USB and/or Wi-Fi (task_camera.c:91-110)
  ← first valid answer for the pending id (camlink, proto.c)  → qCameraResult (task_camera.c:127)
  → sup_on_cam_result: other session → ignored + counted   supervisor_logic.c:57
  → fsm handle_validation_result: wrong state / id → STALE_RESULT, ignored   fsm.c:138-143
       VALID   → FSM_WIN, tone 1                          fsm.c:147-151
       INVALID → start_reset (RESET_OPENING), tone 2      fsm.c:152-158
       ERROR / TIMEOUT / unknown → FSM_CAMERA_ERROR, no tone   fsm.c:159-163
  no answer in VALIDATION_TIMEOUT_MS (15 s) → FSM_CAMERA_ERROR, id cleared  fsm.c:225-231
Reset sequence: RESET_OPENING → RESET_HOLDING (3 s) → RESET_CLOSING → counters 0 → IDLE / HOMING  fsm.c:234-259
```
Camera link layer (also host-tested): no channel → immediate `CAM_ERROR`; link timeout → `CAM_TIMEOUT`;
garbage, duplicates, stale ids, other boot dropped before the supervisor (docs/CAMERA_LINK_DECISION.md).

### E. Boot / home / calibration and when motion is enabled

| Stage | Where | What happens |
|---|---|---|
| Power-on | `src/main.c:19-24` | motor OFF first (PWM 0 before pin mux), limits, servos **closed**, buzzer gated, buttons |
| Calibration load | `src/main.c:31-33` (`cal_boot_select`) | flash record decoded + CRC + rules; any problem → INVALID (no fallback unless the compile-time option is on; it is off) |
| Motor task start | `motion_safety.c:154-161` | valid calibration → `MS_HOMING`; invalid → `MS_CAL_REQUIRED` |
| `MS_CAL_REQUIRED` | `motion_safety.c:295-298` | PWM 0, every MOVE refused (`MEVT_REFUSED`). **No timeout, no HOMED, ever.** Only fenced calibration-mode jog/findends can turn the motor |
| `MS_HOMING` | `motion_safety.c:300-312` | PWM 0, **no blind move**: waits for `MOTION_ALIGN_SAMPLES` (3) fresh plausible sonar samples → `MEVT_HOMED`; none within `HOMING_TIMEOUT_MS` (5 s) → `FAULT_HOMING` latched |
| FSM | `fsm.c:327-336`, `:170-175` | boot in `FSM_HOMING`; leaves to IDLE only on `MEVT_HOMED` and no fault |
| Motion enabled | `fsm.c:372-373`, guards `fsm.c:70-98`, `supervisor_logic.c:115` | a MOVE is only sent when: FSM in IDLE/MOVING/READY, **homed**, no fault bit, column not full, **both gates reported closed** |
| Position lost later | `supervisor_logic.c:34-35`, `fsm.c:75,91,177` | `MEVT_CALIBRATING` (calibration mode or calibration cleared) or `MEVT_FAULT_CLEARED` → `motion_homed = 0` → no column/drop accepted (fixed, §0) |
| Calibration mode | `cal_ctl.c:116` | `cal start` only while the game is IDLE/HOMING; jog ≤ 250 ms (2 s cap), limits + sonar checked each 5 ms tick |

### F. Producer / consumer of every V4 signal and object ownership

| V4 signal | Firmware producer (file:line) | Transport | Consumer |
|---|---|---|---|
| events 1, 3, 8, 13 (buttons) | Buttons task, debounce → one PRESS per press (`task_buttons.c:32-34`) | `qButtons` (16) | Supervisor `sup_on_button` (`supervisor_logic.c:14-26`) |
| event 2 MOTION_ALIGNED, `alignment_ok` | MotorSafety `MS_VERIFY`: 3 fresh in-tolerance samples, PWM 0 (`motion_safety.c:350-361`) | `qMotionEvt` (8) | `supervisor_logic.c:32` → `aligned_column` |
| events 4, 6, 14, 16 (gate done) | Actuators: travel estimate (`actuator_logic.c:43-52`, `task_actuators.c:66-69`) | `qActuatorEvt` (8) | `supervisor_logic.c:43-52` |
| events 5, 15 (hold finished) | **inside the FSM** (timers `fsm.c:202-207`, `:243-248`) | — | — |
| events 9–12 (camera) | CameraWiFi (`task_camera.c:127`) | `qCameraResult` (4) | `supervisor_logic.c:55-66` → `fsm.c:134-165` |
| `puzzle_completed` | FSM itself, `fsm.c:213-214` (state FULL) | — | — |
| `reset_request`, `reset_is_loss` | FSM itself: `start_reset` + tone (`fsm.c:152-158`, `:286`) | — | — |
| `safety_fault` | MotorSafety, Actuators, Supervisor set bits; **only MotorSafety clears** | `egFaults` | Supervisor (`task_supervisor.c:63`), Motor (every tick, independently of the FSM) |
| `safe_to_recover` | Motor decides (`motion_safety.c:402-420`) + FSM `start_over_guard` (`fsm.c:116-118`) | `qMotionCmd` CLEAR_FAULT / `MEVT_FAULT_CLEARED` | — |
| `drop_allowed`, `column_allowed` | FSM guards (`fsm.c:70-98`, published `:375-378`) | `qSupStatus` | Diagnostics / Pair C dashboard (display only) |
| out `motor_stop_cmd` | `fsm.c:46` → `supervisor_logic.c:114` | **task notification** `MOTOR_NOTIFY_STOP_NOW` (`task_supervisor.c:67`), never a queue | MotorSafety (`task_motor.c:184-185`) |
| out `move_request`, `move_target_column` | `fsm.c:320` → `supervisor_logic.c:115-119` | `qMotionCmd` (4) | MotorSafety |
| out `drop_gate_open_cmd`, `reset_gate_open_cmd` | levels `fsm.c:368-369` → edge commands `supervisor_logic.c:134-137` | `qActuatorCmd` (8) | Actuators (interlock: never both open, `actuator_logic.c:28-31`) |
| out `camera_request` | `fsm.c:297` → `supervisor_logic.c:127-131` | `qCameraReq` (2) | CameraWiFi |
| out `buzzer_pattern` | `fsm.c:47,149,156` → `supervisor_logic.c:140-143` | `qActuatorCmd` (`ACT_OP_TONE`) | Actuators (GP19 only if `TEAM71_BUZZER_ENABLED=1`; gate OFF today) |

All queue/event-group ownership: `docs/RTOS_ARCHITECTURE.md` §2 (copied in `ahmed_package/`).

### G. Task creation, priorities, periods, queues, stacks, safety results

- Creation: `rtos_app_create()` in `src/tasks/rtos_app.c:62-107`: 21 static queues (`MKQ`, lines 64-84),
  3 static event groups (lines 86-88), 7 static tasks (`xTaskCreateStatic`, line 100). Any failure → motor-off
  safe halt with an object index.
- Table (`src/tasks/rtos_app.c:17-23`, values `config/rtos_config.h:23-55`):

| Task | Prio | Period | Stack (words) | Stack high-water |
|---|---|---|---|---|
| MotorSafety | 6 | 5 ms | 1024 | PENDING-HARDWARE |
| Ultrasonic | 5 | 70 ms | 768 | PENDING-HARDWARE |
| SupervisorFSM | 4 | 10 ms | 1024 | PENDING-HARDWARE |
| Buttons | 3 | 10 ms | 512 | PENDING-HARDWARE |
| Actuators | 3 | 10 ms | 768 | PENDING-HARDWARE |
| CameraWiFi | 2 | event-driven, ≤ 50 ms slices | 2048 | PENDING-HARDWARE |
| Diagnostics | 1 | 250 ms | 2048 | PENDING-HARDWARE |

- Stack high-water marks: **not measured** (no hardware). `rtos` and `selftest` print them on the board
  (docs/HARDWARE_DAY.md).
- Safety results: host only. 19/19 suites, ownership audit R1–R10 (see the final report of this change).
  Bench tests A–J (docs/BENCH_CHECKLIST.md) are all PENDING-HARDWARE.

## 2. Event code table (contract 0–16, inputs and outputs)

Status meaning: MATCH = same semantics, host-tested; MISMATCH = different behaviour; NOT IMPLEMENTED; N/A.

| Code | Contract name / rule | Firmware producer → consumer (file:line) | Status | Evidence |
|---|---|---|---|---|
| 0 | NONE | no message in the queue that step | MATCH | queues drained non-blocking (`task_supervisor.c:51-59`) |
| 1 | COLUMN_SELECTED (column_allowed, valid id) | Buttons → `sup_on_button` (`supervisor_logic.c:20`) → `on_column` + `column_guard` (`fsm.c:310-323`, `:70-83`) | MATCH | `test_fsm_ms3.c:60-62`, `test_stateflow_contract.c:172-174` (full column refused), `:191-216` (not homed refused) |
| 2 | MOTION_ALIGNED (aligned, stopped, stable) | Motor `MS_VERIFY` 3 fresh samples, PWM 0 (`motion_safety.c:350-361`) → `supervisor_logic.c:32` → `fsm.c:184-188` | MATCH | `test_fsm_ms3.c:65-68` (other column does not count), `test_motion_safety` |
| 3 | DROP_PRESSED (drop_allowed, gate/motor safe) | Buttons → `on_drop` + `drop_guard` (`fsm.c:302-308`, `:85-98`) | MATCH | `test_fsm_ms3.c:63-73` (moving, gate open refused), `test_stateflow_contract.c:154` |
| 4 | DROP_GATE_OPENED (timed or sensed) | Actuators travel estimate (`actuator_logic.c:49`, `task_actuators.c:66`) → `supervisor_logic.c:47` → `fsm.c:193-197` | MATCH (timed, not sensed) | `test_stateflow_contract.c:156`, `test_actuators` |
| 5 | DROP_HOLD_FINISHED | **FSM internal timer** `DROP_HOLD_MS` 5000 (`fsm.c:202-207`) — not an external event | MATCH (internal) | `test_stateflow_contract.c:159` |
| 6 | DROP_CYCLE_DONE (after gate closed, +1 once) | Actuators `AEVT_DONE CLOSE_DROP` (`task_actuators.c:67`) → `supervisor_logic.c:48` → count at `fsm.c:212` | MATCH | `test_stateflow_contract.c:154-168`, `test_fsm_ms3.c:78-90`, `test_e2e.c:169-172` |
| 7 | **(not defined in the contract)** | — | N/A | contract skips 7: open question (§5) |
| 8 | CONFIRM_PRESSED (only when complete) | Buttons → `on_confirm` + `confirm_guard` (FULL or CAMERA_ERROR, [3,3,3]) (`fsm.c:289-300`, `:101-110`) | MATCH | `test_fsm_ms3.c:98-101`, `test_stateflow_contract.c:122,184` |
| 9 | CAMERA_VALID (matching current id) | CameraWiFi → `supervisor_logic.c:57,61` → `fsm.c:138-151` | MATCH | `test_stateflow_contract.c:141-147`, `test_fsm_ms3.c:126-128` |
| 10 | CAMERA_INVALID → reset_request=1, reset_is_loss=1 | `supervisor_logic.c:62` → `fsm.c:152-158` (consumed **directly** by the C FSM) | MATCH (semantics; V4 consumes it via reset_request instead) | `test_stateflow_contract.c:110-115`, `test_e2e.c:200` |
| 11 | CAMERA_ERROR | `supervisor_logic.c:63` → `fsm.c:159-163` | MATCH (buzzer differs, see §4) | `test_stateflow_contract.c:119` |
| 12 | CAMERA_TIMEOUT | link `CAM_TIMEOUT` → `supervisor_logic.c:63`; FSM own timeout `fsm.c:225-231` | MATCH | `test_stateflow_contract.c:124,128-130` |
| 13 | START_OVER_PRESSED (rules, safe_to_recover) | Buttons → `on_start_over` + `start_over_guard` (`fsm.c:274-287`, `:114-130`) | MATCH for FULL/WIN/CAMERA_ERROR/FAULT; firmware **refuses** it in PLAYING (rule `FSM_START_OVER_ONLY_WHEN_FULL=1`, `config/tuning.h:139-140`) | `test_fsm.c` (both variants), `test_stateflow_contract.c:149,198,223-227` |
| 14 | RESET_GATE_OPENED | `task_actuators.c:68` → `supervisor_logic.c:49` → `fsm.c:234-238` | MATCH (timed) | `test_stateflow_contract.c:227-229` |
| 15 | RESET_HOLD_FINISHED | **FSM internal timer** `RESET_HOLD_MS` 3000 (UNVERIFIED value) (`fsm.c:243-248`) | MATCH (internal) | `test_fsm_ms3.c:141` |
| 16 | RESET_CYCLE_DONE (after gate closed, counts cleared) | `task_actuators.c:69` → `supervisor_logic.c:50` → `fsm.c:250-254` | MATCH | `test_stateflow_contract.c:232` |

Other inputs and outputs:

| Contract signal | Firmware | Status | Evidence |
|---|---|---|---|
| `puzzle_completed` | state FULL entered on the step of the 9th count (`fsm.c:213-214`) | MATCH | `test_stateflow_contract.c:177-187` |
| `reset_request` | `start_reset()` from INVALID, Start Over (allowed states), FAULT acknowledge | MATCH | `test_stateflow_contract.c:113,149,227` |
| `reset_is_loss` | tone LOSE (2) emitted only in the INVALID branch (`fsm.c:156`) | MATCH | `:114`, `:149` (Start Over after WIN: no lose tone) |
| `safety_fault` | any `egFaults` bit (`supervisor_logic.c:102`); motor stops on its own tick regardless of the FSM | MATCH | `test_motion_safety`, `test_stateflow_contract.c:221` |
| `safe_to_recover` | motor: not both limits and ≥ 350 ms since stop and since fault (`motion_safety.c:402-420`); FSM: no fault bit and both gates closed (`fsm.c:116-118`) | MATCH | `test_fsm_ms3.c:130-145`, `test_stateflow_contract.c:223-232` |
| `alignment_ok`, `already_aligned` | `aligned_column` from MEVT_ALIGNED; "already at that column" no-op (`fsm.c:314-318`) | MATCH | `test_fsm_ms3.c:65-68` |
| `drop_allowed`, `column_allowed` | computed by the same guards that accept the press (`fsm.c:375-378`) | MATCH (after the §0 fix) | `test_stateflow_contract.c:194,206` |
| `motor_stop_cmd` | task notification | MATCH | `test_stateflow_contract.c:221` |
| `move_request`, `move_target_column` | `qMotionCmd` MOVE_COLUMN 1..3 | MATCH | `test_stateflow_contract.c:216` |
| `drop_gate_open_cmd`, `reset_gate_open_cmd` | levels → edge commands, closes before opens | MATCH | `test_stateflow_contract.c:113,154,159` |
| `camera_request` | `qCameraReq` with request_id + session_id | MATCH | `test_stateflow_contract.c:110` |
| `buzzer_pattern` 0/1/2/3 | `TONE_*` 0/1/2/3 | MATCH for win/lose/fault; **camera error gives no tone** (V4 says 3 "error/fault") | `test_stateflow_contract.c:105-106,119` |

## 3. Ahmed's three points

### a) CAMERA_INVALID → reset_request=1, reset_is_loss=1, lose pattern 2; never for ERROR/TIMEOUT/stale/other session

Code path: `task_camera.c:127` (qCameraResult) → `task_supervisor.c:55-59` (one accepted result per step) →
`sup_on_cam_result` session check `supervisor_logic.c:57`, mapping `:60-64` → `fsm.c:138-143` (state + id check)
→ INVALID branch `fsm.c:152-158`: `start_reset()` (RESET_OPENING, reset gate opens) + `FSM_TONE_LOSE` → tone 2
via `supervisor_logic.c:140-143`. ERROR, TIMEOUT and unknown values take the `default` branch `fsm.c:159-163`
(CAMERA_ERROR, no tone, counters kept).

Host tests (`tests/host/test_stateflow_contract.c`):
- `:110-115` INVALID → reset gate opens, tone 2, counts not cleared before the reset gate closed
- `:119` ERROR → CAMERA_ERROR, no reset, no tone; `:124` link TIMEOUT → same; `:128` FSM 15 s timeout → same
- `:130` late INVALID after the timeout → ignored
- `:134-135` stale request id → ignored (STALE_RESULT)
- `:137-143` other session INVALID / VALID → rejected and counted, no reset, no win
- `:147` second answer after WIN ignored; `:149` Start Over after WIN → reset with **no** lose tone
Also `test_fsm_ms3.c:98-128`, `test_e2e.c:182-200`, `test_link.c` (link level).

### b) Counter +1 exactly once after the drop gate closed; puzzle_completed after the 9th counted drop; 4th drop rejected

Code path: §1 C. The single increment is `fsm.c:212`; it runs only in `FSM_DROP_CLOSING` and only when
`drop_gate_closed` is set by `AEVT_DONE CLOSE_DROP` (`supervisor_logic.c:48`), which is cleared when the close
command is sent (`supervisor_logic.c:73`). The state then leaves DROP_CLOSING, so the same "closed" level can
never count twice. FULL is entered on that same step (`fsm.c:213-214`). Fourth drop: `drop_guard`
`counters_can_add` (`fsm.c:95`) and `column_guard` (`fsm.c:78`); `counters_add_piece` also refuses above 3
(`counters.c:18-19`).

Host tests (`test_stateflow_contract.c`):
- `:154-164` not counted at press, while open, while holding, after close sent; counted once when close is done
- `:161` a stale "closed" from before the close command does not count
- `:166` duplicate "closed" events never count again; `:167-168` 2nd and 3rd cycle
- `:170-174` 4th drop rejected (no gate open, count stays 3), full column not selectable
- `:180-187` 9th Drop press does not complete; FULL only on the step the 9th close is counted
Also `test_fsm_ms3.c:78-96`, `test_e2e.c:169-176`.

### c) Startup, homing, calibration

Firmware states and rules: §1 E. Host tests (`test_stateflow_contract.c`):
- `:191-194` boot = HOMING, nothing enabled, column refused (no move)
- `:196` invalid calibration (no HOMED for 60 s simulated) → stays HOMING, never moves
- `:198` Start Over refused while HOMING; `:200` HOMED → IDLE
- `:202-216` position lost mid-game → no column/drop/motion, no spurious fault, counts kept, re-homed → accepted (**the §0 fix**)
- `:221-232` fault → STOP + tone 3 → Start Over = clear request → cleared → Start Over = reset → counters 0 → HOMING
Also `test_cal_ctl.c` ("game move with invalid calibration: motor never moves" + property test), `test_motion_safety`.

**States in the firmware but not in V4, and a proposal:**

| Firmware | Not in V4 | Proposal for V4 |
|---|---|---|
| `FSM_HOMING` (boot, after fault reset, after position loss from IDLE) | yes | Add `HOMING` as the **default entry of ACTIVE** (before `ROUTE_START`/PLAYING), with input `homed` (bool, from the motor task's MEVT_HOMED). `HOMING → PLAYING.IDLE` when `homed && !safety_fault`. No outputs except `motor_stop_cmd = 0`, `move_request = 0`. |
| Motor `MS_CAL_REQUIRED` (invalid calibration) | yes | Do **not** model inside the game chart: model as "`homed` never becomes true". Optionally add an input `calibration_valid` and a display-only substate `HOMING.CAL_REQUIRED` with no exit except `calibration_valid` → `HOMING.WAIT_POSITION`. |
| Motor `MS_CALIBRATING` (operator calibration mode) | yes | Same input `homed` dropping to false. In PLAYING, guard `column_allowed`/`drop_allowed` with `homed` (as the firmware now does) instead of adding a transition. |
| Position lost in IDLE → HOMING | yes | Transition `PLAYING.IDLE → HOMING` on `!homed`. |
| `FAULT → (Start Over) → RESET_CYCLE → HOMING` | partly (V4 has ACTIVE↔FAULT) | `FAULT` exit only via `START_OVER_PRESSED && safe_to_recover` into `RESET_CYCLE`, and `RESET_CYCLE` exits to `HOMING` when `!homed`, else `PLAYING.IDLE`. First Start Over in FAULT while the fault is still latched only outputs a "clear fault" request (new output `fault_clear_request`). |

## 4. Differences in both directions

**In the firmware, not in V4:**
1. `HOMING` and the motor's `CAL_REQUIRED` / `CALIBRATING` (§3c).
2. Two-step FAULT recovery: Start Over #1 = `MCMD_CLEAR_FAULT` request (motor decides if safe); Start Over #2
   (fault bits clear, both gates closed) = reset sequence; then HOMING because the position was forgotten
   (`fsm.c:274-287`, `motion_safety.c:402-420`). V4 has a direct `safe_to_recover` edge.
3. FAULT recovery **clears the counters** (it goes through the reset cycle). If V4 resumes the game after a
   fault, that is a difference to decide.
4. Extra FAULT causes raised by the FSM itself: move timeout 11 s, gate open/close timeout 2 s, box moving during
   a gate cycle (`fsm.c:189,198,221,239,257,353-354`), each also latching `FAULT_SUPERVISOR`.
5. Hold timers 5 s / 3 s are inside the FSM; V4 expects events 5 and 15 from outside.
6. Camera link details (USB and Wi-Fi, first answer wins, session/boot ids) — below the chart.
7. Every refused press gives a reason code (`fsm_block_t`, `fsm.h:56-70`), shown on the dashboard.

**In V4, not (or not the same) in the firmware:**
1. Event code 7 is missing in the contract numbering.
2. `ROUTE_START` state: the firmware has no equivalent (boot goes HOMING → IDLE). Need to know what it routes.
3. Camera ERROR / TIMEOUT: V4 `buzzer_pattern` 3 "error/fault"; the firmware plays **no tone** on a camera error
   (only on a safety/FSM fault). Not changed: it is not one of the three points and needs a team decision.
4. Start Over during PLAYING: firmware refuses it (`FSM_START_OVER_ONLY_WHEN_FULL=1`, MS2 rule "keep existing
   reset restrictions"; a 0-variant exists and is host-tested). Allowed in FULL, WIN, CAMERA_ERROR, FAULT
   (two-step). Refused in HOMING, VALIDATING and during gate cycles. **Project 4 PDF not provided: unconfirmed.**
5. Start Over in FULL (before Confirm) is allowed in the firmware: reset without loss. Check V4.
6. Events 5/15 as external inputs: the firmware does not produce them as messages.

## 5. Open questions for Ahmed / the team

1. What is event code 7 meant to be (puzzle_completed? reserved)?
2. What does `ROUTE_START` decide?
3. Should a camera ERROR/TIMEOUT beep (pattern 3)? Firmware: silent today.
4. Start Over during PLAYING: allowed or not? Firmware: not allowed (needs the Project 4 PDF).
5. After FAULT recovery, keep or clear the counters? Firmware: clears (reset cycle).
6. Will V4 add HOMING as proposed in §3c, with a `homed` input?
7. `RESET_HOLD_MS` 3000 is marked UNVERIFIED in `config/tuning.h:23`.
