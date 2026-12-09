# Stateflow V5 ↔ firmware audit (Team 71, MS3)

---

## One page for Ahmed: what to change in `Team71_MS03_Build_V5.m`

**Verdict: STATEFLOW V5 NEEDS CHANGES.** The structure is right: 15 firmware states, 4 containers, HOMING first,
two-step fault recovery, a silent CAMERA_ERROR, `after(5,sec)` / `after(3,sec)` / `after(15,sec)`, and no
ROUTE_START. Every guard that V5 *does* draw matches the C code. The problems are what V5 leaves out and how its
outputs and timing are set up. Line numbers below are in `Team71_MS03_Build_V5.m`. The data count stays scalar
and the transition count stays 30.

**MUST (they change behaviour):**

1. **Add the faults that the FSM raises on its own.** V5 can only reach FAULT through the `safety_fault` input. The
   firmware also enters FAULT on these conditions, and none of them is in the chart:

   | Condition | Firmware |
   |---|---|
   | MOVING not aligned in 11 s | `fsm.c:188-190` |
   | Drop gate not reported open in 2 s / not reported closed in 2 s | `fsm.c:197-199`, `:220-222` |
   | Reset gate not reported open in 2 s / not reported closed in 2 s | `fsm.c:238-240`, `:256-258` |
   | Box moving during any gate cycle | `fsm.c:353-354` |

   Minimal generator edit (no new transitions):
   ```matlab
   addData(chart,'motion_moving','Input','boolean','false');     % after line 70
   addData(chart,'internal_fault','Local','boolean','false');    % after line 81
   % MOVING (l.132):       add  'on after(11,sec): internal_fault = true;'
   % DROP_OPENING (l.153), DROP_CLOSING (l.158), RESET_OPENING (l.197), RESET_CLOSING (l.206):
   %                       add  'on after(2,sec): internal_fault = true;'
   % DROP_CYCLE (l.141):   label actions 'du: internal_fault = internal_fault || motion_moving;'
   % FAULT en (l.96):      add  '    internal_fault = false;'
   % l.118-121 guards:     '[safety_fault || internal_fault]'  (RESET_CYCLE: '[safety_fault || internal_fault || motion_moving]')
   %                       and set t.ExecutionOrder = 1 on these four links ("safety first", fsm.c:348-354)
   ```
   If MATLAB rejects `on after(...)` in a state, use `du: internal_fault = internal_fault || temporalCount(sec) >= 2;`
   instead (11 for MOVING). This was **not run in MATLAB**: confirm it with `Team71_MS03_Validate_V5`.

2. **Make camera INVALID (event 10) and Start Over (event 13) explicit.** Today no guard reads `event_code == 10`.
   `VALIDATION → RESET_CYCLE` fires on the `reset_request` input from *any* substate, VALIDATING included, but the
   firmware refuses Start Over while VALIDATING (`fsm.c:66`, `:120-121`). Replace line 110 and drop the
   `reset_request` and `reset_is_loss` inputs (lines 66-67):
   ```matlab
   addData(chart,'validating_active','Local','boolean','false');
   makeLink(chart,validation,reset,['[((event_code == uint8(10) && validating_active) || ' ...
       '(event_code == uint8(13) && ~validating_active)) && ~safety_fault]'],6,12,[910 312 190 30],[]);
   % VALIDATING (l.170): add 'en: validating_active = true;'  and  'ex: validating_active = false;'
   % RESET_OPENING (l.202): 'buzzer_pattern = uint8(2) * uint8(event_code == uint8(10));'
   ```

3. **Simulation timing.** The saved model has an inherited chart sample time, the `VariableStepAuto` solver, and no
   stop time (the Simulink default is 10 s, which is **shorter than the 15 s camera timeout**). Mirror the 10 ms
   supervisor task (`rtos_config.h:39`):
   ```matlab
   chart.ChartUpdate = 'DISCRETE';  chart.SampleTime = '0.01';
   set_param(model,'SolverType','Fixed-step','Solver','FixedStepDiscrete','FixedStep','0.01','StopTime','120');
   ```

4. **Make one-shot outputs one-shot.**
   - `buzzer_pattern` is set to 2 at RESET_OPENING entry and never cleared until RESET_HOLDING. Add
     `du: buzzer_pattern = uint8(0);` to RESET_OPENING.
   - `motor_stop_cmd` is the firmware's one-shot STOP notification, sent **only when FAULT is entered** (`fsm.c:46`,
     `task_supervisor.c:67`). Remove `motor_stop_cmd = true` from IDLE, READY, DROP_OPENING, FULL, VALIDATING, WIN,
     CAMERA_ERROR and RESET_OPENING, and `= false` from MOVING. Add `motor_stop_cmd = false;` to FAULT `du:`.
   - `move_request` (MOVING) and `camera_request` (VALIDATING): add `du: move_request = false;` and
     `du: camera_request = false;`. The firmware sends exactly one MOVE (`supervisor_logic.c:115-119`) and one
     request per Confirm (`:127-131`).

**SHOULD (clarity for the TA; no change in behaviour):**

5. Show the counter. Add a local `total_pieces` (uint8). Line 148 becomes
   `[event_code == uint8(6) && total_pieces < uint8(8)]{total_pieces = total_pieces + uint8(1);}`. Line 109 becomes
   `[event_code == uint8(6) && total_pieces == uint8(8) && ~safety_fault]{total_pieces = uint8(9);}`. Append
   `{total_pieces = uint8(0);}` to lines 111-112. Then drop the `puzzle_completed` input. This shows "+1 once, after
   the close, 9th → FULL" (`fsm.c:212-215`).
6. Events 6 and 16 are drawn on the parent containers, so the chart would accept them in any drop or reset substate.
   Add `closing_active` flags (as `idle_active` already does) or state in the diagram that the adapter emits 6 and 16
   only in DROP_CLOSING and RESET_CLOSING.
7. In `FIRMWARE_MAPPING_AND_VIVA.md`, event 12 should mean **only** the camera link's `CAM_TIMEOUT`. The FSM's own
   15 s timeout *is* the chart's `after(15,sec)`, so it must not also be fed in as event 12. Also note that on the
   Pico **every** FAULT needs two Start Over presses, because FSM-level faults are latched as `FAULT_SUPERVISOR`
   (`task_supervisor.c:68-69`).
8. In `Team71_MS03_Validate_V5.m`, also assert `numel(trans)==30` and that the labels contain `after(5,sec)`,
   `after(3,sec)` and `after(15,sec)`.

---

## A. Firmware version reviewed

| Item | Value |
|---|---|
| Repository | local working copy `c:\Users\youss\OneDrive\Desktop\embedded-systems-project` (**not** GitHub) |
| Firmware path | `MS_03/MS_03_Team_71_Code/` |
| Branch | `main` |
| Commit | `ed76c60e10080339ea56958c451380115a320614` (2026-12-09 20:35 +0200, "V4 Stateflow cross-check for Ahmed; fix: no motion offered without a position") |
| Firmware working tree | clean for all firmware files; the only untracked items are `docs/stateflow_v5/` and two Pair C docs |
| V5 inputs (untracked, unmodified) | `MS_03_Team_71_Diagram_V5.slx` sha256 `5c08b6f06385dd9e…`, `Team71_MS03_Build_V5.m` `2debae51f07e4510…`, `Team71_MS03_Validate_V5.m` `7fcef67a4324f1ec…` |
| SLX origin | `metadata/mwcorePropertiesReleaseInfo.xml`: MATLAB R2026b Update 2 |

Nothing in `src/`, `config/`, `tests/` or `docs/stateflow_v5/` was modified. All builds were done in a temporary
folder outside the repo.

### How the .slx was inspected (MATLAB not available)

The `.slx` was copied to a temp folder and unzipped there. `simulink/stateflow/chart_72.xml` was parsed with a
Python script (stdlib `xml.etree`). Result: chart `GameSupervisor`, `CLUSTER_CHART`, MATLAB action language,
user-specified execution order. It has **19 states (15 + 4 subcharts), 30 transitions (5 defaults), 12 inputs,
8 outputs, 1 local**. The parsed labels match the generator text exactly. In the root system, the chart's 12 inputs
are **not connected** (0 lines), so the model has no test harness. **No native `.slx` compilation, Simulink update
or simulation was performed here.** Ahmed reports "Structural check passed: 19 states, 30 transitions, 5 defaults"
and "PASS: Simulink model update accepted V5". That was not reproduced.

---

## B. State-by-state comparison (15 firmware states)

The firmware has no entry or exit functions. Actions happen in the step that enters a state (`go()`, `fsm.c:15-19`).
Gate levels and `motion_allowed` are recomputed from the state on every step (`fsm.c:368-373`). Each 10 ms step runs
in this order: latched fault → motion during a gate cycle → camera result → time/status progress → buttons
(Start Over, Confirm, Drop, Col1..3) → levels (`fsm.c:338-387`).

| # | Firmware state | V5 path | Entry (firmware) | Action / level | Exit → destinations, guards, timeouts | Fault | Result |
|---|---|---|---|---|---|---|---|
| 1 | `FSM_HOMING` | `HOMING` | boot `fsm_init` (`fsm.c:329`); IDLE with `!motion_homed` (`:177-181`); reset done and not homed (`:254`) | no gate open, motion not allowed, every button refused `NOT_HOMED` (`:64`) | `motion_homed && !motion_fault` → IDLE (`:170-175`) | latched bit → FAULT (`:349-350`) | **PASS** |
| 2 | `FSM_IDLE` | `PLAYING/IDLE` | HOMING (`:172`); reset done and homed (`:254`) | motion allowed if homed (`:372-373`) | column accepted (`column_guard`, `:70-81`) → MOVING (`:310-323`); `!motion_homed` → HOMING (`:177-181`) | → FAULT | **PASS** |
| 3 | `FSM_MOVING` | `PLAYING/MOVING` | column accepted from IDLE/READY (`:321`) | one MOVE via `qMotionCmd` (`supervisor_logic.c:115-119`); aligned mirror cleared (`:119`) | `!motion_moving && aligned_column == selected` → READY (`fsm.c:185-187`); **11 s (`FSM_MOVE_TIMEOUT_MS`) → FAULT (`:188-190`)** | → FAULT | **CHANGE** (11 s timeout missing; output pulses, MUST 1 and 4) |
| 4 | `FSM_READY` | `PLAYING/READY` | aligned (`:186`); drop counted, not full (`:217`) | Drop enabled only if guards pass (`:85-98`) | Drop → DROP_OPENING (`:302-308`); other column → MOVING; same aligned column → no-op (`:314-318`). Position loss does **not** leave READY (presses refused `NOT_HOMED`, `:75`, `:91`) | → FAULT | **PASS** |
| 5 | `FSM_DROP_OPENING` | `PLAYING/DROP_CYCLE/DROP_OPENING` | Drop accepted (`:306`) | `drop_gate_open=1` (`:368`) → one `OPEN_DROP` (`supervisor_logic.c:136`) | `drop_gate_opened` (AEVT_DONE, a travel-time estimate) → HOLDING (`fsm.c:194-196`); **2 s → FAULT (`:197-199`)** | → FAULT; **motion during cycle → FAULT (`:353-354`)** | **CHANGE** (MUST 1) |
| 6 | `FSM_DROP_HOLDING` | `…/DROP_HOLDING` | opened (`:195`) | gate stays open | `elapsed ≥ DROP_HOLD_MS` (5000, `tuning.h:19`) → CLOSING (`:202-207`) | → FAULT; **motion during cycle** | **CHANGE** (motion-during-cycle fault only; `after(5,sec)` PASS) |
| 7 | `FSM_DROP_CLOSING` | `…/DROP_CLOSING` | hold over (`:204`) | `drop_gate_open=0` → one `CLOSE_DROP` (`supervisor_logic.c:134`); "closed" mirror cleared when sent (`:73`) | `drop_gate_closed` → **count +1 (`fsm.c:212`, the only increment)** → FULL if `[3,3,3]` (`:213-215`) else READY (`:217`); **2 s → FAULT (`:220-222`)** | → FAULT; motion during cycle | **CHANGE** (2 s timeout missing; counter not modelled, SHOULD 5) |
| 8 | `FSM_FULL` | `VALIDATION/FULL` | 9th count (`:214`) | Confirm and Start Over enabled | Confirm → VALIDATING (`:289-300`); Start Over → RESET_OPENING, no tone (`:123`, `:286`) | → FAULT | **PASS** (Start Over arrives through the adapter's `reset_request`; see MUST 2) |
| 9 | `FSM_VALIDATING` | `VALIDATION/VALIDATING` | Confirm from FULL / CAMERA_ERROR (`:298`) | new non-zero `request_id` (`:293-297`) → one `qCameraReq {request_id, session_id}` (`supervisor_logic.c:127-131`); every button refused `BUSY` (`fsm.c:66`) | VALID → WIN + tone 1 (`:147-151`); INVALID → RESET_OPENING + tone 2 (`:152-158`); ERROR/TIMEOUT/other → CAMERA_ERROR, no tone (`:159-163`); 15 s (`VALIDATION_TIMEOUT_MS`) → CAMERA_ERROR, no tone, id cleared (`:225-232`) | → FAULT, pending id cleared (`:44`) | **CHANGE** (event 10 unused; Start Over not excluded, MUST 2) |
| 10 | `FSM_WIN` | `VALIDATION/WIN` | VALID (`:148`) | tone WIN once (`:149`); counters kept | Start Over → RESET_OPENING, no lose tone (`:123`); Confirm refused (`:106-108`); later results ignored (`:138`) | → FAULT | **PASS** |
| 11 | `FSM_CAMERA_ERROR` | `VALIDATION/CAMERA_ERROR` | ERROR/TIMEOUT result (`:160`); FSM timeout (`:228`) | error text, **no tone**, counters kept | Confirm → VALIDATING with a **new** id (`:101-109`, `:293`); Start Over → RESET_OPENING | → FAULT | **PASS** |
| 12 | `FSM_RESET_OPENING` | `RESET_CYCLE/RESET_OPENING` | `start_reset` (`:51-57`) from INVALID, Start Over in FULL/WIN/CAMERA_ERROR, FAULT acknowledge | `reset_gate_open=1` (`:369`) → one `OPEN_RESET`; tone 2 only on the INVALID path | `reset_gate_opened` → HOLDING (`:235-237`); **2 s → FAULT (`:238-240`)** | → FAULT; motion during cycle | **CHANGE** (2 s timeout; buzzer not cleared, MUST 1 and 4) |
| 13 | `FSM_RESET_HOLDING` | `…/RESET_HOLDING` | opened (`:236`) | gate stays open | `elapsed ≥ RESET_HOLD_MS` (3000, **UNVERIFIED**, `tuning.h:23`) → CLOSING (`:243-248`) | → FAULT; motion during cycle | **CHANGE** (motion-during-cycle fault only; `after(3,sec)` PASS) |
| 14 | `FSM_RESET_CLOSING` | `…/RESET_CLOSING` | hold over (`:245`) | `reset_gate_open=0` → one `CLOSE_RESET` | `reset_gate_closed` → counters `[0,0,0]`, `selected=0` (`:252-253`) → IDLE if homed else HOMING (`:254`); **2 s → FAULT (`:256-258`)** | → FAULT; motion during cycle | **CHANGE** (MUST 1) |
| 15 | `FSM_FAULT` | `FAULT` | `enter_fault` (`:41-49`) from a latched bit (`:349-350`), motion during a gate cycle (`:353-354`), or the 5 timeouts above | one STOP (`:46` → task notify, `task_supervisor.c:67`), tone 3 once (`fsm.c:47`), pending id cleared; on target an FSM-level fault also latches `FAULT_SUPERVISOR` (`task_supervisor.c:68-69`) | Start Over: fault still latched → `request_fault_clear` only (`fsm.c:278-281`); no fault bit and both gates closed → reset sequence (`:116-118`, `:286`). Never directly to motion. | — | **CHANGE** (entry causes incomplete; `motor_stop_cmd` semantics. Recovery logic itself PASS) |

**Summary:** 7 PASS, 8 CHANGE. Every CHANGE comes from the missing FSM-internal faults (MUST 1), the event-10 /
Start Over modelling (MUST 2) or the output pulses (MUST 4). No guard that V5 draws contradicts the C code.

---

## C. Transition and timing audit

### C.1 All 30 transitions in the native `.slx` (parsed from `chart_72.xml`)

`ord` = stored execution order. All non-fault top-level guards contain `~safety_fault`, so they cannot fire together
with the fault edges, and the order does not change the result today.

| # | SSID | ord | Source → destination | Guard (exact label) | Firmware evidence | Result |
|---|---|---|---|---|---|---|
| T01 | 52 | 1 | default → DROP_OPENING | — | `on_drop` → DROP_OPENING (`fsm.c:306`) | PASS |
| T02 | 53 | 1 | DROP_OPENING → DROP_HOLDING | `[event_code == uint8(4)]` | `fsm.c:194-196` | PASS |
| T03 | 54 | 1 | DROP_HOLDING → DROP_CLOSING | `[after(5,sec)]` | `fsm.c:202-207`, `DROP_HOLD_MS 5000` | PASS (needs MUST 3 for equivalent timing) |
| T04 | 43 | 1 | default → IDLE | — | entering PLAYING = IDLE (`fsm.c:172`, `:254`) | PASS |
| T05 | 44 | 1 | IDLE → MOVING | `[event_code == uint8(1) && column_allowed && homed]` | `fsm.c:310-323`, `:70-81` | PASS |
| T06 | 45 | 1 | MOVING → READY | `[event_code == uint8(2) && alignment_ok]` | `fsm.c:185-187`; fresh ALIGNED required (`supervisor_logic.c:119`) | PASS |
| T07 | 46 | 1 | READY → MOVING | `[event_code == uint8(1) && column_allowed && homed && ~already_aligned]` | `fsm.c:314-321` | PASS |
| T08 | 47 | 2 | READY → DROP_CYCLE | `[event_code == uint8(3) && drop_allowed && homed]` | `fsm.c:302-308`, `:85-98` | PASS |
| T09 | 48 | 1 | DROP_CYCLE → READY | `[event_code == uint8(6) && ~puzzle_completed]` | `fsm.c:216-218` | PASS (fires from any drop substate: SHOULD 6) |
| T10 | 59 | 1 | default → FULL | — | `fsm.c:213-215` | PASS |
| T11 | 60 | 1 | FULL → VALIDATING | `[event_code == uint8(8)]` | `fsm.c:289-300` | PASS |
| T12 | 61 | 1 | VALIDATING → WIN | `[event_code == uint8(9)]` | `fsm.c:147-151` | PASS |
| T13 | 62 | 2 | VALIDATING → CAMERA_ERROR | `[event_code == uint8(11) \|\| event_code == uint8(12)]` | `fsm.c:159-163` (no tone) | PASS |
| T14 | 63 | 3 | VALIDATING → CAMERA_ERROR | `[after(15,sec)]` | `fsm.c:225-232` | PASS (a result in the same step wins in both, `fsm.c:357-358`) |
| T15 | 64 | 1 | CAMERA_ERROR → VALIDATING | `[event_code == uint8(8)]` | `fsm.c:101-109`, new id `:293` | PASS |
| T16 | 68 | 1 | default → RESET_OPENING | — | `start_reset` (`fsm.c:53`) | PASS |
| T17 | 69 | 1 | RESET_OPENING → RESET_HOLDING | `[event_code == uint8(14)]` | `fsm.c:235-237` | PASS |
| T18 | 70 | 1 | RESET_HOLDING → RESET_CLOSING | `[after(3,sec)]` | `fsm.c:243-248`, `RESET_HOLD_MS 3000` (unverified value) | PASS |
| T19 | 27 | 1 | default → HOMING | — | `fsm_init` (`fsm.c:329`) | PASS |
| T20 | 28 | 1 | HOMING → PLAYING | `[homed && ~safety_fault]` | `fsm.c:170-175` | PASS |
| T21 | 33 | 2 | PLAYING → HOMING | `[~homed && idle_active && ~safety_fault]` | `fsm.c:177-182` (IDLE only) | PASS |
| T22 | 29 | 1 | PLAYING → VALIDATION | `[event_code == uint8(6) && puzzle_completed && ~safety_fault]` | `fsm.c:212-215` | PASS (any PLAYING substate: SHOULD 5 and 6) |
| T23 | 37 | 2 | VALIDATION → FAULT | `[safety_fault]` | `fsm.c:349-350` | PASS |
| T24 | 32 | 2 | RESET_CYCLE → HOMING | `[event_code == uint8(16) && ~homed && ~safety_fault]` | `fsm.c:250-254` | PASS (any reset substate: SHOULD 6) |
| T25 | 35 | 2 | HOMING → FAULT | `[safety_fault]` | `fsm.c:349-350` | PASS |
| T26 | 36 | 3 | PLAYING → FAULT | `[safety_fault]` | `fsm.c:349-354`, `:188-190`, `:197-199`, `:220-222` | **CHANGE**: internal faults missing (MUST 1) |
| T27 | 31 | 1 | RESET_CYCLE → PLAYING | `[event_code == uint8(16) && homed && ~safety_fault]` | `fsm.c:250-254` | PASS |
| T28 | 30 | 1 | VALIDATION → RESET_CYCLE | `[reset_request && ~safety_fault]` | INVALID only in VALIDATING (`fsm.c:138`, `:152-158`); Start Over only in FULL/WIN/CAMERA_ERROR (`:120-123`) | **CHANGE** (MUST 2) |
| T29 | 34 | 1 | FAULT → RESET_CYCLE | `[event_code == uint8(13) && safe_to_recover && ~safety_fault]` | `fsm.c:116-118`, `:286` | PASS |
| T30 | 38 | 3 | RESET_CYCLE → FAULT | `[safety_fault]` | `fsm.c:349-354`, `:238-240`, `:256-258` | **CHANGE**: internal faults, motion during cycle (MUST 1) |

**Firmware transitions with no V5 edge:** MOVING→FAULT 11 s; DROP_OPENING, DROP_CLOSING, RESET_OPENING and
RESET_CLOSING→FAULT after 2 s; any DROP_* or RESET_* state→FAULT when the box moves. Scratch probe P1 confirms the
11 s path. With a refused move and no motor event, the FSM entered FAULT after exactly 11000 ms (fault bits = 0 until
then), played tone 3, and on target latched `FAULT_SUPERVISOR` (0x4000).

### C.2 Critical behaviour checks (§3 A–G of the request), verified in code

| Claim | Verified? | Evidence |
|---|---|---|
| Boots in HOMING; no movement or drop until position is known | **Yes** | `fsm.c:329`, `busy_reason` `:64`, `motion_allowed` `:372`; test `test_stateflow_contract.c:190-200` |
| Lost calibration blocks new moves and drops in every state | **Yes** | `fsm.c:75`, `:91`, `:372`; test `:202-216`. Position loss arrives only as `MEVT_CALIBRATING` / `MEVT_FAULT_CLEARED` (`supervisor_logic.c:34-35`). `cal start` is only allowed while the FSM is IDLE/HOMING (`cal_ctl.c:116`) |
| HOMING → IDLE | **Yes**: level `motion_homed && !motion_fault`, set by `MEVT_HOMED` (`supervisor_logic.c:33`). The motor emits it after 3 fresh plausible sonar samples without moving (`motion_safety.c:300-312`) | |
| IDLE → MOVING → READY needs a fresh aligned report | **Yes**: `supervisor_logic.c:119` clears the mirror when the MOVE is sent; `MEVT_ALIGNED` needs PWM 0 + 3 in-tolerance samples (`motion_safety.c:350-361`) | |
| Motor timeout, end switch and sensor faults | **Yes**: motor 10 s `FAULT_MOVE_TIMEOUT` (`motion_safety.c:276-278`), limits / sonar / gate-open latches (`:244-275`) → `egFaults` → `safety_fault`; FSM backstop 11 s (`tuning.h:63`) | |
| Drop hold 5 s; count +1 exactly once **after** close completion | **Yes**: `fsm.c:202-207`, `:209-212`; stale/duplicate "closed" cannot count (`supervisor_logic.c:73`); tests `test_stateflow_contract.c:152-168` | |
| 9th counted drop → completed; 4th drop into a column rejected | **Yes**: `fsm.c:213-215` (`counters_all_full`); `fsm.c:78`, `:95`, `counters.c:14-24`; tests `:170-187` | |
| VALID → WIN + tone 1 | **Yes**: `fsm.c:147-151` | |
| INVALID → reset + tone 2 | **Yes**: `fsm.c:152-158` | |
| **ERROR and TIMEOUT play no tone** | **Yes**. Tones are set in exactly three places, `fsm.c:47` (fault), `:149` (win) and `:156` (lose). The only other tone source is the diagnostic `TONE_TEST` (`task_supervisor.c:65`). Note: `TEAM71_BUZZER_ENABLED 0` (`tuning.h:121`), so on today's build tones are **logged, not sounded** | |
| Stale request id / previous session ignored | **Yes**, at three layers: camlink accepts only the pending id with a matching session/boot (`proto.c:321-329`); supervisor checks the session (`supervisor_logic.c:57`); FSM checks state and id (`fsm.c:138-143`). Validation happens **before** any FSM input is set. Observation: `proto.c:321` treats a result **without** a session field as same-session if the request id matches the pending one | |
| **Counters preserved on camera ERROR/TIMEOUT**; Confirm retries with a new id | **Yes**. Counters change only at `fsm.c:212` (+1), `:252` (reset) and `:332` (init). Retry: `:293` (new id), test `test_stateflow_contract.c:117-124` | |
| Reset hold 3 s; counters and selection cleared only after reset close; IDLE if homed else HOMING | **Yes**: `fsm.c:243-254`; test `:115` (not cleared at INVALID), `:228-232` | |
| Two-step fault recovery; never FAULT → motion | **Yes**. Start Over #1 with a fault still latched only requests a clear (`fsm.c:278-281` → `MCMD_CLEAR_FAULT`, `supervisor_logic.c:120-124`). The motor clears only if not both limits are active and ≥ 350 ms have passed since the stop and since the fault (`motion_safety.c:405-417`); it then **forgets its position** (`:412`). Start Over #2 (no fault bit, both gates closed) → reset sequence (`fsm.c:116-118`). The only exit from FAULT is the reset sequence. **On target every FAULT is two-step**, because FSM-level faults are latched as `FAULT_SUPERVISOR` (`task_supervisor.c:68-69`, probe P1). In the host-only FSM without that latch, an FSM-level fault needs one press | |
| **Start Over rules** | **Verified** with `FSM_START_OVER_ONLY_WHEN_FULL=1` (`tuning.h:140`). Accepted in FULL, WIN, CAMERA_ERROR (`fsm.c:123`) and in FAULT (two-step). Refused in HOMING (`NOT_HOMED`), IDLE/MOVING/READY (`NOT_COMPLETE`, probe P4), DROP_* (`DROP_ACTIVE`), VALIDATING and RESET_* (`BUSY`). The 0-variant (host-tested) also allows IDLE and READY, never MOVING | |
| Project 4 official requirements | **Not available.** No Project 4 PDF is in the repo. The only rule found is the team prompt "Start Over/reset keeps the existing restrictions" (`MS_03/MS_03_Prompts.txt:197`); the code carries "CHECK AGAINST PROJECT 4 PDF, NOT YET PROVIDED" (`fsm.c:113`, `:153-154`). Unconfirmed; not changed | |

### C.3 Event adapter (V5 `event_code`) check

| Code | V5 meaning | Real firmware source | Used in chart? | Result |
|---|---|---|---|---|
| 0 | none | queues drained non-blocking (`task_supervisor.c:51-59`) | — | PASS |
| 1 | column accepted | `qButtons` → `on_column` + `column_guard` | T05, T07 | PASS |
| 2 | aligned | `MEVT_ALIGNED` (`supervisor_logic.c:32`) | T06 | PASS |
| 3 | drop accepted | `qButtons` → `on_drop` + `drop_guard` | T08 | PASS |
| 4 | drop open done | `AEVT_DONE OPEN_DROP` (`task_actuators.c:66`) | T02 | PASS |
| 5 | retired | internal `DROP_HOLD_MS` | no | PASS |
| 6 | drop closed + counted | `AEVT_DONE CLOSE_DROP` → `fsm.c:212` | T09, T22 | PASS (SHOULD 5 and 6) |
| 7 | reserved | none | no | PASS |
| 8 | confirm accepted | `on_confirm` | T11, T15 | PASS |
| 9 | camera VALID | `qCameraResult` after id/session checks | T12 | PASS |
| 10 | camera INVALID | same | **no** (only via `reset_request`) | **CHANGE** (MUST 2) |
| 11 | camera ERROR | same | T13 | PASS |
| 12 | camera TIMEOUT | camera link `CAM_TIMEOUT` (`proto.c:352-358`) | T13 | PASS (SHOULD 7: not the FSM's own timeout) |
| 13 | Start Over | `on_start_over`, state-dependent | T29, `fault_clear_request` | PASS for FAULT; FULL/WIN/CAMERA_ERROR via `reset_request` (MUST 2) |
| 14 | reset open done | `AEVT_DONE OPEN_RESET` | T17 | PASS |
| 15 | retired | internal `RESET_HOLD_MS` | no | PASS |
| 16 | reset closed + cleared | `AEVT_DONE CLOSE_RESET` → `fsm.c:252-254` | T24, T27 | PASS |

**Repeated-command hazard (firmware side): none found.** Button presses are one-step flags cleared after every step
(`supervisor_logic.c:109-111`). MOVE, camera request, tone and fault-clear are one-shot outputs reset at the start
of every `fsm_step` (`fsm.c:340-346`). Gate commands are level → edge, re-sent only until queued
(`supervisor_logic.c:134-137`, `task_supervisor.c:79`). At most one camera result is taken per step
(`task_supervisor.c:58`).

### C.4 Timing semantics

| Timer | Firmware (start → test) | V5 | Same logical start? |
|---|---|---|---|
| Drop hold 5 s | `go(DROP_HOLDING)` at the supervisor step that sees `AEVT_DONE OPEN_DROP` → `now-since ≥ 5000` each 10 ms step | `after(5,sec)` from DROP_HOLDING entry on event 4 | **Yes** |
| Reset hold 3 s | same with `OPEN_RESET` | `after(3,sec)` from entry on event 14 | **Yes** |
| Validation 15 s | `go(VALIDATING)` at the Confirm step (`fsm.c:298`). The camera link's own 15 s starts later, when CameraWiFi takes the request (`proto.c:275`, `:354`), so the FSM timer normally fires first. Both end silently in CAMERA_ERROR, and a late answer is ignored (`fsm.c:227`) | `after(15,sec)` from entry on event 8; re-entry from CAMERA_ERROR restarts it, as `go()` does | **Yes** |
| Move 11 s / 10 s | FSM 11 s backstop; motor 10 s latch | 10 s only, via `safety_fault`; **11 s missing** | — |
| Servo 2 s ×4 | `SERVO_MOVE_TIMEOUT_MS` | **missing** | — |

**Is the Stateflow simulation equivalent? Not as saved.** `after(n,sec)` is evaluated only when the chart wakes up.
The saved model has an inherited sample time, `VariableStepAuto`, unconnected inputs and the default 10 s stop time.
Chart wake-ups are therefore solver-determined, and the 15 s timeout cannot occur in a default run. The firmware
checks `elapsed ≥ T` on a 10 ms period (`rtos_config.h:39`) with uint32 wrap-safe ms (`fsm.c:10-13`). It fires on
the first step at or after T, measured as exactly 5000 ms in probe P5, plus real scheduling jitter on target. With
MUST 3 (discrete 0.01 s chart, fixed-step 0.01 s), `after(5,sec)` fires on the first 10 ms tick at or after 5 s,
which matches. Two inherent differences remain; neither needs a change, but both are worth knowing for the viva:

- One firmware step can do several things: camera result, progress and buttons in order. Probe P3: `MEVT_HOMED` and
  a Col2 press in the same step go HOMING → IDLE → MOVING in one step. Stateflow takes one transition per hierarchy
  level per step, so the chart would drop that press.
- Several buttons pressed in one step are processed in a fixed order (`fsm.c:361-365`). The "one event per chart step"
  adapter must queue them in that order.

---

## D. Output interface audit (8 outputs)

| V5 output | Real firmware operation | Firmware kind | V5 as written | Result |
|---|---|---|---|---|
| `motor_stop_cmd` | `out->stop_motor` (`fsm.c:46`, only in `enter_fault`) → `xTaskNotify(MOTOR_NOTIFY_STOP_NOW)` (`task_supervisor.c:67`); also latches `FAULT_SUPERVISOR` for FSM-level faults (`:68-69`) | **one-shot, FAULT entry only** | level `true` in 9 states, `false` only in MOVING; never cleared after FAULT | **CHANGE** (MUST 4). Normal stops are done by the motor task itself after alignment (`motion_safety.c:328-361`), not by the FSM |
| `move_request` | `out->move_to_column` (`fsm.c:320`) → one `MCMD_MOVE_COLUMN` on `qMotionCmd` (`supervisor_logic.c:115-119`) | one-shot | level for the whole of MOVING | **CHANGE** (MUST 4). A re-sent MOVE would be refused `BUSY` by the motor (`motion_safety.c:326`) |
| `move_target_column` | `motion_cmd.column` 1..3 | value with the one-shot | set at MOVING entry | PASS |
| `drop_gate_open_cmd` | level `drop_gate_open` (`fsm.c:368`) → edge `OPEN_DROP` / `CLOSE_DROP`, re-sent until queued (`supervisor_logic.c:134-136`) | **persistent level** | true in OPENING/HOLDING, false in CLOSING, FAULT, IDLE, HOMING | PASS |
| `reset_gate_open_cmd` | level `reset_gate_open` (`fsm.c:369`) → `OPEN_RESET` / `CLOSE_RESET` (`:135-137`) | persistent level | true in OPENING/HOLDING, false in CLOSING, FAULT, HOMING | PASS |
| `camera_request` | `out->validation_request_id` (`fsm.c:297`) → one `qCameraReq {request_id, session_id}` (`supervisor_logic.c:127-131`) | one-shot carrying a new id | level for the whole of VALIDATING (the rising edge at CAMERA_ERROR→VALIDATING is still produced); request id not modelled | **CHANGE** (MUST 4, pulse) |
| `buzzer_pattern` | `out->tone` (`fsm.c:47`, `:149`, `:156`) → one `ACT_OP_TONE` (`supervisor_logic.c:140-143`); values 0/1/2/3 = `TONE_NONE/WIN/LOSE/FAULT` (`actuator_logic.h:42`, test `test_stateflow_contract.c:105-106`) | one-shot | FAULT and WIN: 1-step pulse (correct). RESET_OPENING: **held for the whole state** | **CHANGE** (MUST 4) |
| `fault_clear_request` | `out->request_fault_clear` (`fsm.c:279`) → one `MCMD_CLEAR_FAULT` (`supervisor_logic.c:120-124`) | one-shot | `du:` recomputed every FAULT step = true only in the step with event 13 and `safety_fault` | PASS |

---

## E. Remaining differences

| ID | What is wrong | Where | File / function | What Ahmed should change | Impact |
|---|---|---|---|---|---|
| D1 | FSM-internal faults (11 s move, 4 × 2 s servo, motion during a gate cycle) are not modelled | Stateflow | `fsm.c` `progress()` `:188-190`, `:197-199`, `:220-222`, `:238-240`, `:256-258`; `fsm_step()` `:353-354` | MUST 1 | **Functional** |
| D2 | Event 10 never read. `VALIDATION→RESET_CYCLE` driven by the `reset_request` input from any substate, VALIDATING included | Stateflow | `fsm.c` `handle_validation_result()` `:152-158`, `start_over_guard()` `:114-130` | MUST 2 | **Functional** (chart correctness depends entirely on the adapter) |
| D3 | Temporal logic runs on an undefined sample time; default stop time 10 s < 15 s timeout | Stateflow model config | `rtos_config.h:39` (10 ms); `fsm.c:10-13` | MUST 3 | **Functional** for any simulation |
| D4 | Outputs held as levels where the firmware sends one-shots (`motor_stop_cmd`, `move_request`, `camera_request`, `buzzer_pattern` in RESET_OPENING) | Stateflow | `supervisor_logic.c` `sup_step()` `:114-143`; `fsm.c:340-346` | MUST 4 | Functional if an adapter acts on levels (repeated STOP/MOVE/tone); otherwise presentation |
| D5 | Event 6 and 16 edges leave from the parent container (any substate) | Stateflow | `fsm.c:209-223`, `:250-259` | SHOULD 6 | Presentation / robustness |
| D6 | Counter and "9th" logic are outside the chart (`puzzle_completed` input) | Stateflow | `fsm.c:212-215` | SHOULD 5 | Presentation (TA question "where is the counter?") |
| D7 | Mapping doc says event 12 also comes from the FSM's own 15 s timeout; it does not say that every target FAULT is two-step | V5 docs | `task_supervisor.c:68-69` | SHOULD 7 | Presentation |
| D8 | Validate script checks states and defaults only | V5 script | — | SHOULD 8 | Presentation |
| D9 | One firmware step can chain progress and a button (probe P3); several buttons can be pressed in one step | inherent | `fsm.c:338-365` | none; state it in the viva notes | Presentation |
| F1 | **Firmware: FIXED after this audit.** Problem found: if a gate "closed" event was lost (only possible after a `qActuatorEvt` overflow, which itself latches `FAULT_QUEUE_FULL`, `task_actuators.c:15-17`), DROP_CLOSING / RESET_CLOSING timed out to FAULT. In FAULT the supervisor never re-sent CLOSE (it only did so while `drop_cmd_open` was set), so `drop_gate_closed` stayed false and Start Over was refused forever after the fault cleared (`fsm.c:117`, probe P2). **Change:** `sup_act_sent()` records when each CLOSE is sent (`drop_close_ms` / `reset_close_ms`). In `sup_step()`, **only while the FSM is in FAULT**, a gate that was last commanded closed but is not reported closed gets CLOSE again, at most once per `SERVO_MOVE_TIMEOUT_MS` (2 s). OPEN is never sent. An already-closed gate answers with DONE (actuator NOOP path, `task_actuators.c:51-57`), so the existing two-step Start Over recovery completes. Guards, `start_over_guard()` and the two-step recovery are unchanged. Outside FAULT, and in FAULT when the "closed" event arrives normally within 2 s, nothing changes. **Tests:** `test_stateflow_contract.c` F1 / F1r sections (drop and reset gate) failed before the fix (65/67) and pass after it (67/67) | **Firmware** | `supervisor_logic.c` `sup_act_sent()` `:75`, `:78`; `sup_step()` `:141-149`; `supervisor_logic.h:24` | none | Fixed. Safe-side liveness in a double-failure path; still not hardware-verified |
| F2 | A camera result with no `session_id` field is treated as same-session if its request id matches the pending one | Firmware (link layer) | `proto.c:321` `camlink_accept()` | none | Observation; the pending request id still has to match |
| F3 | Buzzer hardware gated off (`TEAM71_BUZZER_ENABLED 0`); tones are only logged | Firmware config | `tuning.h:121`, `task_actuators.c:44` | none (say so in the viva) | Presentation |
| F4 | Start Over policy unconfirmed against the official Project 4 requirements (PDF not in repo) | Requirements | `tuning.h:138-141`, `fsm.c:113` | none until the PDF is checked | Open question |

---

## F. Test results (actually executed)

Environment: Windows 11, MSYS2 UCRT64 gcc 13.2.0, CMake 4.3.4 and Ninja 1.13.2 from `%USERPROFILE%\.pico-sdk`,
Pico SDK 2.3.1, arm-none-eabi 15_2_Rel1. Build folders were in a temp directory **outside the repo** (written below
as `$T`).

**Host tests** (from `MS_03/MS_03_Team_71_Code`, PowerShell):
```
cmake -S tests\host -B $T\hostbuild -G Ninja -DCMAKE_C_COMPILER=gcc
cmake --build $T\hostbuild                       # 97/97 steps, exit 0, 0 warnings (-Wall -Wextra -Wpedantic -Werror)
ctest --test-dir $T\hostbuild --output-on-failure
```
Result: **100% tests passed, 0 tests failed out of 19.** Individual check counts (run directly):
`test_stateflow_contract` 54/54, `test_fsm` 90/90, `test_fsm_startover_anytime` 89/89, `test_fsm_ms3` 50/50,
`test_e2e` 62/62. No failed cases, no warnings.

**Pico W firmware build:**
```
$env:PICO_TOOLCHAIN_PATH = "$P\toolchain\15_2_Rel1"
cmake -S . -B $T\picobuild -G Ninja -DPICO_SDK_PATH="$P\sdk\2.3.1" -Dpicotool_DIR="$P\picotool\2.3.1\picotool"
cmake --build $T\picobuild                       # 460/460, exit 0, 0 "warning:" lines
arm-none-eabi-size $T\picobuild\team71_final.elf # text 467276  data 0  bss 159836
```
`team71_final.uf2`, `team71_stage_a.uf2` and `team71_rtos_smoke.uf2` were produced.

**Scratch probe** (temp folder, not committed): `probe.c` linked against the real `supervisor_logic.c`, `fsm.c`,
`counters.c`, `actuator_logic.c` and `rtos_msgs.c`, and simulating `task_supervisor.c:68-69`:
```
gcc -std=c11 -Wall -Wextra -I config -I src/logic probe.c src/logic/{supervisor_logic,fsm,counters,actuator_logic,rtos_msgs}.c
P1 MOVING refused-move: state=FAULT after 11000 ms, tone=3, faults=0x4000
P1 Start Over #1: state=FAULT clear_req=1 reset_open=0
P1 Start Over #2 after clear: state=RESET_OPENING reset_open=1
P2 no CLOSE done -> state=FAULT after 1990 ms, faults=0x4000
P2 SO#2 after clear: state=FAULT reset_open=0 blocked=FAULT, CLOSE_DROP re-sent in 5 s: 0, drop_gate_closed=0
P2 ...if a CLOSE DONE ever arrives: SO -> state=RESET_OPENING
P3 HOMED + Col2 same step: state=MOVING move=1
P4 SO in READY: state=READY blocked=NOT_COMPLETE
P5 DROP_HOLDING lasted 5000 ms (10 ms steps)
```
(P2's 1990 ms is counted from the step after DROP_CLOSING was entered; the FSM measures 2000 ms from entry.)

**Not performed:** MATLAB/Simulink was not available, so there was no native `.slx` load, compile, update or
simulation. The `.slx` was only parsed statically. **No hardware test was done.** Host tests and a clean Pico build
are **not** physical verification. Servo "open/closed" are travel-time estimates, `RESET_HOLD_MS` is unverified,
and calibration values are placeholders until measured.

---

## G. Final recommendation

**STATEFLOW V5 NEEDS CHANGES**: MUST 1–4 in the summary at the top. None of them needs a firmware change. After
Ahmed regenerates, the checked model should be saved as `MS_03/MS_03_Team_71_Diagram.slx`. That file does not exist
yet: `MS_03/` currently holds only `MS_03_Prompts.txt` and the code folder. It should then be re-checked against the
exact commit that is submitted.

Firmware observation **F1** (lost gate-closed event left FAULT impossible to acknowledge) was **fixed after this
audit** by re-sending CLOSE, never OPEN, while in FAULT; see the F1 row in §E. It does not affect the Stateflow diagram.
Other file:line references in this report are to commit `ed76c60`. After the F1 fix, `supervisor_logic.c` lines
from `:3` onward are shifted.
