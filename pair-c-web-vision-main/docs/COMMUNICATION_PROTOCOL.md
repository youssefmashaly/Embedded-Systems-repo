# Pico W <-> laptop protocol v1 (code contract; physical link not yet verified)

From: Pair C (web + camera)  To: Pair B (Youssef, Ahmed). Pair A only supplies the distance values via Pair B.
Status: firmware and backend code contract for `team71_final` on Pico W. USB and TCP behavior is host tested; physical transport and camera remain unverified. Example values are illustrative, not sensor data.

## 1. Transport and framing
- USB serial (CDC) between the Pico and the laptop. One JSON object per line, ending `\n`, UTF-8.
- Only lines that START with `{` are protocol. Any other line is a human debug log: the backend ignores it
  for logic and may show it in a debug panel. So Pair B can keep its current `[  1.234] ...` log lines.
- USB state line limit 4096 bytes to carry the complete sonar, motor, rail, jog, demo and reset snapshot. JSON numeric values must not contain a leading `+`. Unknown fields must be ignored. Camera request/reply lines remain below 512 bytes on TCP.

Unloaded MD10C bench diagnostics are fixed text commands over the same USB CDC link. A new firmware announces `"bench_proto":2` in `hello`; the backend refuses motor bench actions without it. `motor bench arm unloaded [1|2|3]` selects one bounded pulse (10%/150 ms, 20%/250 ms, or 30%/300 ms). `motor bench a` and `motor bench b` use GP17 levels 0 and 1; `motor bench stop` sends the direct motor-task STOP notification. The Pico replies `[MOTOR-BENCH] QUEUED` first, then a motor-task `ARMED`, `STARTED_A/B`, `COMPLETED`, or `REFUSED_*` line with `level`, requested duty/duration, HAL-commanded duty, and guard reason. `QUEUED` alone never means PWM was commanded. The `state.motion` snapshot carries `bench_result_seq`, `bench_last_result`, `bench_level`, `bench_completed_level`, and guard bits for diagnosis if a reply is lost. None of these commands authorizes rail movement.
- Only ONE program can open the COM port at a time: close the VS Code Serial Monitor before starting the backend.
- Pair B builds JSON with `snprintf` (no JSON library needed). Distances that are invalid are `null`.

### 1.1 Wi-Fi TCP
- For a real Wi-Fi dashboard, run `python -m backend.app --wifi-listen 0.0.0.0:5005`. The Pico W connects to the laptop as a TCP client and the backend's single `PicoBridge` owns this session. It carries the same JSON-line state, six game controls and `control_ack`, bounded hardware-test commands and replies, and camera validation requests/results as USB. Telemetry is subscribed with `telemetry on`; the Pico forwards only allowlisted dashboard commands to its existing Diagnostics parser and FSM. The backend waits for a Pico W `hello` and a fresh authoritative `state` before accepting actions. TCP/USB transport success alone never means an actuator moved.
- `--wifi-listen` is exclusive with `--port` and the legacy `--pico-listen`; one website transport owns controls. USB diagnostics remain available, but USB actuation requests are refused while the Wi-Fi dashboard is subscribed. USB STOP remains available. A camera-only Wi-Fi listener does not claim dashboard ownership.
- The existing `--pico-listen 0.0.0.0:5005` mode still provides a **camera-only** Wi-Fi link alongside a USB dashboard. The Pico connects outbound in both modes. For a real Wi-Fi dashboard, use `--wifi-listen`, not `--pico-listen`.
- Pico TCP inbound camera replies and dashboard commands remain bounded to 512 B; dashboard state/ack outbound lines may be up to 4096 B.
- On TCP the Pico sends `hello` and `validation_requested` (with an extra `session_id`, ignored on USB). The listener
  answers `validation_result` and also copies `session_id`, `boot_id` and `reason`.
- USB and TCP share ONE validator (`SharedValidator`): a request seen on both channels runs the camera check once and
  both channels get the same answer. The Pico takes the first valid answer and ignores the other.
- Status: host-tested only (pytest + Team 71's `tools/link_e2e.py`, simulated camera). Real Pico W / iPhone hotspot: NOT VERIFIED.

## 2. Pico -> laptop

### 2.1 `hello` (once at every boot)
```json
{"type":"hello","proto":1,"board":"pico_w","boot_id":48213,"fw":"team71-ms3-rtos"}
```
`boot_id` must differ after every reboot (e.g. from the free-running timer). The FSM request ids restart at 1
after a reboot, so the backend uses `boot_id` to drop any answer that belongs to a previous boot.

### 2.2 `state` (while USB telemetry is subscribed: on change, plus a 200 ms moving / 1 s idle heartbeat)
```json
{"type":"state","proto":1,"boot_id":48213,"t_ms":84231,
 "phase":"READY","selected_column":2,
 "counts":[1,0,2],"total":3,
 "col_enabled":[true,true,true],
 "drop_enabled":true,"confirm_enabled":false,"start_over_enabled":false,
 "motion":{"moving":false,"aligned":true,"fault":false,"distance_cm":7.6,"target_cm":7.6,"sonar_filtered_cm":9.9,"home_distance_cm":2.3,"position_estimated":true,"home_estimated":true},
 "drop_gate_open":false,"reset_gate_open":false,
 "pending_request_id":null,"blocked":null,"message":null,"error":null}
```
Fields map 1:1 to `fsm_outputs_t` and `motion_snapshot_t`:
| JSON | Source | Notes |
|---|---|---|
| `phase` | `fsm_state_name()` | one of the 14 names in section 5 |
| `selected_column` | `selected_column` | 0 = none |
| `counts`, `total` | `counts[]`, `total` | the ONLY official counters (Pair B owns them) |
| `col_enabled`, `drop_enabled`, `confirm_enabled`, `start_over_enabled` | same names | the dashboard greys things out from these, it never decides |
| `motion.*` | Motor task status | `distance_cm` and `target_cm` are positions relative to captured HOME; `sonar_filtered_cm` is the absolute sensor echo. A 9.90 cm absolute C2 target therefore appears as `target_cm=7.60` when HOME is 2.30 cm. Invalid or stale echo is `null`. `position_estimated=true` signals measurement uncertainty; `home_estimated=true` means no independent HOME switch. Alignment requires three fresh in-tolerance readings with PWM off. Extra diagnostics: `sonar_raw_cm`, `home_distance_cm`, `error_cm`, `sonar_age_ms`, `sonar_valid`, `sonar_sign`, `selected_column`, `gp18_high`, `fault_bits`, `direction`, `pwm_pct`. `fault_bits` is the Pico's latched fault mask; an out-of-target manual reading alone is not a fault. The browser displays these values and cannot edit them. |
| `manual_demo.counts`, `manual_demo_detail.*` | Actuator task | During active MANUAL SONAR DEMO, `counts` are the separate Pico bench counters shown on the picture board. Normal `counts` remain unchanged. `manual_demo_detail` reports `target_cm`, inclusive `band_min_cm`/`band_max_cm`, signed `error_cm`, witness state, and Drop phase. C3 manual band is 16.00–16.30 cm around nominal 16.20 cm, with three fresh stable echoes, GP18 LOW and no fault required. This band does not verify powered motor stopping. |
| `pending_request_id` | `pending_request_id` | `null` when 0 |
| `blocked` | `fsm_block_name()` | last refused action, `null` for NONE |
| `message`, `error` | `message`, `error_text` | short text or `null` |

### 2.3 `event` (one-shot)
```json
{"type":"event","name":"validation_requested","boot_id":48213,"request_id":42}
```
Other proposed events: `reset_started`, `reset_complete`, `fault`, `win`. Only `validation_requested` is needed for the first
integration; the dashboard can follow the others from `phase`.

## 3. Laptop -> Pico

### 3.1 `validation_result`
```json
{"type":"validation_result","request_id":42,"result":"valid"}
```
`result` is exactly `valid`, `invalid` or `error` (anything else is treated as `error` by the FSM).
The Pico already ignores a result whose `request_id` is not the pending one (`BLOCKED:STALE_RESULT`) and
times out after `VALIDATION_TIMEOUT_MS` (15 s) as CAMERA_ERROR. So the camera must answer in well under 15 s.

### 3.2 Web game controls (USB or Wi-Fi dashboard TCP, firmware `team71_final`)

The authenticated local browser posts one of six actions to `/api/control`. The backend sends exactly one
compact JSON line in this order (the firmware parser is intentionally strict and bounded):

```json
{"type":"control","boot_id":48213,"command_id":1780000000000000,"action":"column_2"}
```

`action` is exactly `column_1`, `column_2`, `column_3`, `drop`, `confirm`, or `start_over`.
The backend generates a monotonic numeric `command_id` (1 through 2^53-1), scoped to the Pico boot. The Pico rejects a wrong
`boot_id`, a command ID not greater than the last one received, unknown actions, and concurrent physical
presses. An ID is consumed even if busy, so a delayed replay cannot become a later Drop. Commands never
address GPIO or calibration directly; SupervisorFSM converts a permitted command into the same logical
press event as GP2–GP7 and applies the existing FSM guards.

The Pico responds after the FSM step:

```json
{"type":"control_ack","proto":1,"boot_id":48213,"command_id":1780000000000000,"action":"column_2","accepted":true,"reason":"NONE","phase":"MOVING","selected_column":2,"counts":[0,0,0],"total":0}
```

`accepted` means the FSM accepted the request; it does not mean movement or gate travel has completed.
`reason` is an FSM block reason such as `NOT_HOMED` or `MOVING`, or transport reasons `STALE_BOOT`,
`DUPLICATE`, `BUSY`, `INVALID`, `QUEUE_FULL`. The normal `state` stream remains authoritative for
completion, counters, position, faults and camera results. The backend never retries a control command
after timeout, disconnect, or reboot. The browser POST also carries a UUID `request_id` so repeated HTTP
requests return the first result without a second serial write.

The Pico re-sends `hello` when USB CDC DTR opens. The real USB backend then sends the
plain diagnostic line `telemetry on`; this is a read-only output subscription and does
not create a game event. The Pico immediately publishes a full authoritative `state`
and keeps change/heartbeat states flowing while the backend renews the 5 s lease every
2 s. A disconnect, `telemetry off`, or lease expiry stops periodic state output. USB
control ACKs and camera request/reply lines remain independent of the lease. The backend
refuses live controls without a current Pico W `hello` and a fresh `state`. Simulator
mode sends no subscription to real hardware.

The human `console quiet|verbose|status` setting is independent: boot defaults to quiet
and suppresses only the periodic `[S]` text line. `console verbose` restores that line;
it does not subscribe JSON. A Serial Monitor normally sees one `hello`, one-shot replies,
and safety messages, with no periodic state stream.

### 3.3 Camera channel

`validation_result` stays a separate message, matched to the camera `request_id`. The existing CameraWiFi
task routes camera requests over USB when USB is open and the saved `link` mode permits it (`usb` or
`both`), so USB-only camera validation is available in code. Wi-Fi TCP port 5005 remains supported for
`wifi` or `both`. Neither route changes the requirement for real camera calibration photographs.

### 3.4 Integrated automatic subsystem (bench counters)

The authenticated, allowlisted hardware-test bridge sends `sub arm`, `sub c1`,
`sub c2`, `sub c3`, `sub sequence` (C2-C3-C2 with three DROP cycles),
`sub full` (HOME-C1-C2-C3-C2-HOME, DROP at each column), or `sub stop`.
Each request uses the existing backend `request_id`; the Pico's monotonic
`auto_rail.result_seq` and `phase/reason` correlate its response. `DROP_WAIT`
means the motor has stopped and the actuator result is pending.
`ARRIVED_AND_DROP_CLOSED_BENCH_COUNTED` or `SUBSYSTEM_SEQUENCE_COMPLETED`
is terminal. `auto_drop.phase/seq/ok/reason` and `manual_demo.counts` come
from the Pico. The website displays those counts as BENCH counts only while
`auto_rail.subsystem_mode` is true. Normal game counts remain separate.
`sub stop` requests motor PWM off and a GP15 close; the physical 12 V cutoff
is the independent emergency measure.

In the installed single-far-limit setup, `rail arm` may report
`ARMED_SUPERVISED_LEFT_ONLY_C1_C2` after a fresh HOME witness. In that mode
only the existing `rail c1` and `rail c2` buttons may drive GP17=0 physically
LEFT toward
larger sonar distances. A stable stopped arrival reports
`ARRIVED_SUPERVISED_LEFT_ONLY_3_ECHOES`. The mode never reverses to correct
overshoot and refuses C3, HOME return, sequences and integrated DROP. The
`auto_rail.left_only` field identifies this limited session. Full routes
retain the independent end-protection, target and coast commissioning gates.
The Pico `auto_rail.move_id` increments for each movement segment. `move_start_cm`,
`move_end_cm`, `move_delta_cm`, `move_dir_gp17`, `max_actual_pwm_pct`, `motor_on_ms`,
`last_phase`, and `last_reason` retain the first terminal movement result after
a later STOP. The authenticated web request retains its own `request_id` and
`source`; these are distinct from the Pico move ID. `sonar_detail` carries raw
and filtered readings, status, age, HOME baseline and HOME witness spread.
`SENSOR_PAUSE` commands PWM zero while a short echo failure is assessed; loss
beyond the firmware deadline becomes `SONAR_LOST_OR_STALE`.

Timed routes from a known (operator-confirmed or tracked) position are planned by the
firmware. `auto_rail.route_ms[4]` gives the motor-on time to HOME/C1/C2/C3.
`route_adj_ms[4]` gives the signed bench correction, which can be negative (for example
C3->C2). `route_dir[4]` gives the direction, and `route_block[4]` gives the refusal reason.
The LEFT RETREAT button sends `rail_retreat` -> `rail seek`. The carriage drives LEFT from
the known position past C3 until GP18 trips; `seek_ms` is the bound and `seek_block` is the
refusal reason. The web request completes when the Pico reports
`LIMIT_SEEK_GP18_REACHED_RETURN_PENDING`. The Pico then makes one automatic RIGHT return of
the C3->HOME time plus the measured time past C3, reported as
`gp18_return.past_c3_ms`/`return_ms`. FAULT_LIMIT_RIGHT stays latched until the operator
clears it. If no GP18 trip happens by the bound, the result is
`LIMIT_SEEK_GP18_NOT_FOUND_PWM_OFF` and there is no return.

**Player game (PLAY tab).** The Pico owns the game. The fields are in `auto_rail.game`:
`active`, `counts[3]`, `total`, `state`, `reason`, `seq`, `home_in_ms` and `per_column` (3).
The `state` values are:

- `NONE`
- `PLAYING`
- `HOMING_COUNTDOWN`
- `RETURNING_HOME`
- `COMPLETE_HOME_ESTIMATED`
- `ENDED_BY_OPERATOR`
- `ABORTED_STOPPED`
- `ABORTED_FAULT`
- `AUTO_HOME_REFUSED_USE_ADMIN`

The operator starts a game with `rail_game_start` (hardware-test route, `confirmed_rail` required).
The backend first sends `rail manualhome`, then `rail gamestart`. `rail_game_end` sends `rail gameend`.

Only the one player-phone session may call `POST /api/game`, with `c1`/`c2`/`c3`/`drop`/`stop`.
These become the timed column runs `rail c1..c3`, `rail gamedrop` and `rail stop`. The phone gets the
lock with `POST /api/game/claim`. Any other logged-in session releases it with `/api/game/release`.
While the phone holds the lock, the admin routes refuse it.

`rail gamedrop` cycles GP15 only while the carriage rests at a tracked column holding fewer than
3 pieces. The Pico counts a drop only after the gate is commanded closed. After the 9th drop
the Pico waits 5 s (`home_in_ms`), and the page shows the warning. Then the Pico runs one timed
RIGHT move HOME. Any STOP or fault ends the game. The game commands answer through `game.seq`
and `game.reason`. The buzzer has `buzz_win` -> `buzz win` and `buzz_lose` -> `buzz lose`.
The camera check is not wired to the game yet.

Time-assisted rail calibration uses the existing authenticated hardware-test
route with allowlisted `rail_calibrate` -> `rail calibrate` and
`rail_cal_save` -> `rail calsave`. The first command only arms measurement; it
does not move GP16. The Pico automatically evaluates each completed,
motor-off central-section jog after three stable settled echoes. A valid first
run becomes that direction's cruise profile. A later lower-duty run adds an
approach profile. One measured LEFT cruise run permits only the supervised
C1/C2 session; full routes still require their physical protection checks.
The browser sends `jog release` when a held A/B button is released. This stops
the jog without cancelling the rail calibration session. Explicit STOP MOTOR
sends `jog stop` and cancels rail movement. The save command accepts a valid
settled record when PWM is off, GP18 is LOW, no fault or actuator cycle is
active and the motor bench is disarmed; its refusal names the failed guard.
The older explicit capture commands remain accepted for diagnostics.
`auto_rail.calibration` has four compact records ordered GP17=0 approach,
GP17=0 cruise, GP17=1 approach, GP17=1 cruise. Each record is
`[pwm_pct, cm_per_s, coast_cm, valid_0_or_1]`. The status also carries
`calibration_armed`, `calibration_saved`, and the exact `calibration_reason`.
After review, the explicit save command writes a CRC-checked record to a
separate flash sector; a target/direction configuration change invalidates it.
`planned_motor_on_ms` and `estimated_time_position_cm` are
calculations, while `sonar_detail.raw_cm` and `filtered_cm` are sensor data.
`auto_rail` also reports `planned_travel_cm`, cruise/approach/ramp milliseconds,
the selected profile, and the applicable watchdog. Supervised LEFT-only C1/C2
uses a bounded 15-second motor-on watchdog and 17-second move deadline; the
backend waits 20 seconds for a terminal result. HOME witness readings must be
fresh and inside 2.00–2.30 cm; C1 still has a separate narrow target band.
`ARRIVED` still requires three fresh stopped sensor readings in the target
band. A timed stop outside the band reports `POSITION_UNVERIFIED...` and
does not start DROP or advance a BENCH count.

## Timed rail trial over LIVE USB

The authenticated LIVE hardware allowlist supports `rail_manual_home`
(`rail manualhome`) and `rail_manual_c1/c2/c3` (`rail manualc1/c2/c3`). Each
requires explicit operator confirmation with motor power off; no sonar
reference is inferred. `rail c1/c2/c3` or `rail home` requests one timed
movement directly from the confirmed reference; a separate `rail arm` is
optional. The reference expires after 60 seconds and is consumed by the run.
Current physical
commissioning permits LEFT C1/C2 moves; C3 and RIGHT return remain blocked.
`TIMED_RUN_COMPLETE_POSITION_UNVERIFIED` means the PWM run ended, not that
the target was reached; it never permits automatic DROP. The Pico state
carries `auto_rail.manual_ref_valid`, `manual_ref_column`, `timed_only`, the
planned and actual motor-on times, and separate real sonar telemetry.

## 4. Rules for the backend (Pair C)
1. The first `state` after `hello` replaces everything; browsers that (re)connect get the latest state at once.
2. No `state` for 3 s = "controller disconnected" on the dashboard. Reconnecting never resets the machine.
3. On `validation_requested`: ignore it if `boot_id` is old or this `request_id` was already answered;
   capture a FRESH frame, run the validator, send exactly one `validation_result` with the same `request_id`.
4. A second request while one is being processed is queued or rejected, never run in parallel.
5. Malformed or oversized line: drop it, count it, show a counter in the debug panel.
6. Every dashboard value carries `source`: `pico` (real) or `sim` (simulator). The page shows a visible badge.

## 5. Dashboard wording for the Pico `phase` (presentation only)
IDLE "Idle" · MOVING "Moving to Column N" · READY "Ready to drop" · DROP_OPENING / DROP_HOLDING / DROP_CLOSING "Dropping" ·
FULL "Nine pieces complete" · VALIDATING "Validating image..." · WIN "You Win!" · CAMERA_ERROR "Camera / validation error" ·
RESET_OPENING / RESET_HOLDING / RESET_CLOSING "Resetting" · FAULT "Hardware error".

## 6. Questions Pair C needs answered (Pair B / TA)
1. Is JSON-lines over USB serial OK, with the `{`-prefix rule so debug logs can stay?
2. Your zip builds for `pico2` (RP2350, no Wi-Fi). Is that a plain Pico 2, or a Pico 2 W? (Decides whether Wi-Fi is possible at all.)
3. The access code and Welcome/Start screens exist only on the web. Does the Pico need to know about Start (a locked state),
   or may the physical buttons work from power-on regardless of the browser? We assume the latter.
4. Can Pair B send `boot_id`, the heartbeat and `validation_requested` as above?
5. Rule check against the Project 4 PDF (not yet provided): when are Confirm and Start Over enabled?
6. TA: is a laptop-hosted web server with Python/OpenCV allowed, or must the Pico host the page?
