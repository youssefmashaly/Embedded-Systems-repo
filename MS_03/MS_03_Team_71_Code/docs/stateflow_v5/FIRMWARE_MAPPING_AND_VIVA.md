# Team 71 — why V5 matches Youssef's MS3 firmware

Reviewed inputs: `ahmed_package.zip` (the provided MS3 FSM/supervisor/RTOS source) and GitHub `MS_03/MS_03_Team_71_Code/tests/host/test_stateflow_contract.c`.

## Decisions requested by Youssef's Claude

| Question | V5 decision | Evidence / reason |
|---|---|---|
| Undefined code 7 | **Reserved** | Real firmware has typed `qButtons`, `qMotionEvt`, `qCameraResult`, not a `uint8 event_code` bus. Do not invent a 7th event. |
| ROUTE_START | **Removed** | `fsm_init` boots into HOMING; there is no ROUTE_START in `fsm_state_t`. |
| Camera ERROR/TIMEOUT beep? | **No tone** | `handle_validation_result()` defaults to CAMERA_ERROR without writing `out->tone`; the 15s FSM timeout does likewise. Only a real fault produces tone 3. |
| Start Over in PLAYING? | **Refused** | `FSM_START_OVER_ONLY_WHEN_FULL=1`; `start_over_guard()` allows normal Start Over in FULL, WIN, CAMERA_ERROR (and FAULT recovery). Project 4 requirements still need confirmation. |
| After fault | **Reset and clear counters** | Start Over #1 asks motor task to clear a latched fault; Start Over #2 (only after safe clear) opens reset gate. Counts clear on CLOSE_RESET completion. |
| Hold finish 5/15 | **Internal timer** | `fsm.c` advances DROP_HOLDING after `DROP_HOLD_MS` (5s) and RESET_HOLDING after `RESET_HOLD_MS` (3s). Neither emits an RTOS event 5/15. |
| Startup | **HOMING first** | `fsm_init()` sets FSM_HOMING. HOMING→IDLE only after `motion_homed && !motion_fault`. Invalid calibration blocks column and drop guards even outside HOMING. |

## Direct mapping to exact C code (from user-supplied package)

| Actual firmware state | Stateflow location | Critical behavior |
|---|---|---|
| HOMING | top level | Wait for position established. No column/drop while unhomed. |
| IDLE | PLAYING | Column press (1..3) permitted if guard passes and position known. |
| MOVING | PLAYING | Motor task handles movement; READY only after stopped and aligned at selected column; FSM timeout 11s. |
| READY | PLAYING | Drop allowed only if aligned, both gates closed, selected column not full; reselect column or stay on same column. |
| DROP_OPENING | PLAYING/DROP_CYCLE | Gate-open requested; opening completion is a time estimate; 2s timeout. |
| DROP_HOLDING | PLAYING/DROP_CYCLE | Hold for 5000ms, internally timed. |
| DROP_CLOSING | PLAYING/DROP_CYCLE | After close reported, **increment count exactly once**, then FULL on ninth counted drop or READY otherwise; 2s timeout. |
| FULL | VALIDATION | Confirm or allowed Start Over. |
| VALIDATING | VALIDATION | Camera requests carry `request_id` and `session_id`; reject stale IDs/sessions, timeout at 15s. |
| WIN | VALIDATION | Tone 1 once; Start Over resets without loss tone. |
| CAMERA_ERROR | VALIDATION | Silent; counters retained; Confirm retries with new request ID. |
| RESET_OPENING | RESET_CYCLE | Gate open; 2s timeout. |
| RESET_HOLDING | RESET_CYCLE | 3000ms timer internally; physically unverified. |
| RESET_CLOSING | RESET_CYCLE | On close done clear counters and selection; go IDLE if homed else HOMING. |
| FAULT | top level | Stop motor and request tone 3; Start Over first clears fault, second requests reset after safe clearance. |

## What the event input means — IMPORTANT

The V5 diagram is intentionally an **interface abstraction**. There is no `event_code` field in `fsm_inputs_t`. The actual supervisor's typed queues produce the following *semantic equivalents*:

| V5 event_code | Meaning | Real source |
|---:|---|---|
| 0 | None | No new relevant accepted event this tick. |
| 1 | Column accepted | GP2/GP3/GP4 → qButtons; guard checked in `on_column()`; `column_id` is 1..3. |
| 2 | Aligned | MEVT_ALIGNED with a matching selected column; `motion_moving=0`. |
| 3 | Drop accepted | GP5 press; `drop_guard()` passed. |
| 4 | Drop gate open done | AEVT_DONE ACT_OP_OPEN_DROP (time estimate). |
| 5 | RETIRED | The 5-second hold is internal. |
| 6 | Drop gate close done and counted | AEVT_DONE ACT_OP_CLOSE_DROP → `counters_add_piece()`; `puzzle_completed` indicates ninth. |
| 7 | RESERVED | No event invented. |
| 8 | Confirm accepted | GP6 press; new validation request ID. |
| 9 | Camera VALID | Matching request and session IDs; `CAM_VALID`. |
| 10 | Camera INVALID | Matching request/session, produces `reset_request=1`, `reset_is_loss=1`, tone2. |
| 11 | Camera ERROR | Matching request/session but unreadable error; silent camera error state. |
| 12 | Camera TIMEOUT | Timeout from camera service or internal 15-second FSM; silent camera error state. |
| 13 | Start Over | GP7 press; depends on allowed state or FAULT-clear step. |
| 14 | Reset gate opened | AEVT_DONE ACT_OP_OPEN_RESET (time estimate). |
| 15 | RETIRED | 3-second reset hold is internal. |
| 16 | Reset gate closed and counters reset | AEVT_DONE ACT_OP_CLOSE_RESET → counters reset, selection cleared. |

## Scenarios to explain to the TA

1. **Boot uncalibrated:** stays HOMING, no accepted column or drop until the motor task can report a known position.
2. **Drop:** select Column 2 → MOVING → READY after verified alignment → OPENING → HOLDING (5s) → CLOSING → CLOSED event → increment the Column 2 count ONCE. If the ninth piece just completed, transition to FULL.
3. **Correct image:** FULL → Confirm → VALIDATING → accepted VALID result → WIN + tone 1; no automatic clearing of counters.
4. **Wrong image:** accepted INVALID result with current request/session → reset gate sequence + tone 2. Do NOT confuse invalid pattern with broken camera.
5. **Camera failure/timeout:** VALIDATING → CAMERA_ERROR with no buzzer; counts remain [3,3,3], and Confirm retries with a fresh request ID.
6. **Fault:** latch stop and fault tone. First GP7 press requests a safe latch clear; a second GP7 after the fault bits clear and gates report closed starts reset. At close, counts clear, position typically must be re-established.
7. **Unexpected position loss while READY:** firmware refuses moves/drops (`NOT_HOMED`) rather than pretending alignment; it does not silently move. IDLE returns to HOMING if position is lost.

## Still unverified

- Real Pico W hardware, motor stopping distance, ultrasonic accuracy, switches, servo travel and camera recognition.
- Reset hold is still the initial 3-second parameter, not a demonstrated time.
- Whether Project 4's official rules allow Start Over during other states.
- Runtime equivalence of this Stateflow chart to the firmware (diagram update != behavioral simulation).

## Source paths for audit

- `MS_03/MS_03_Team_71_Code/src/logic/fsm.c`
- `MS_03/MS_03_Team_71_Code/src/logic/fsm.h`
- `MS_03/MS_03_Team_71_Code/src/logic/supervisor_logic.c`
- `MS_03/MS_03_Team_71_Code/docs/STATEFLOW_CROSSCHECK.md`
- `MS_03/MS_03_Team_71_Code/tests/host/test_stateflow_contract.c`
