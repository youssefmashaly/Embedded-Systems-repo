# Pico <-> laptop protocol — PROPOSAL v0.1 (NOT agreed yet)

From: Pair C (web + camera)  To: Pair B (Youssef, Ahmed). Pair A only supplies the distance values via Pair B.
Status: proposal. Built from the real Pair B code (`drivers/fsm.h`, `docs/FSM.md`, `fsm_motion.h`).
Nothing here is final until Pair B confirms it. All example values are ILLUSTRATIVE, not sensor data.

## 1. Transport and framing
- USB serial (CDC) between the Pico and the laptop. One JSON object per line, ending `\n`, UTF-8.
- Only lines that START with `{` are protocol. Any other line is a human debug log: the backend ignores it
  for logic and may show it in a debug panel. So Pair B can keep its current `[  1.234] ...` log lines.
- Max line length 512 bytes. Unknown fields must be ignored (so either side can add fields later).
- Only ONE program can open the COM port at a time: close the VS Code Serial Monitor before starting the backend.
- Pair B builds JSON with `snprintf` (no JSON library needed). Distances that are invalid are `null`.

### 1.1 Optional second channel: Wi-Fi TCP (added 2026-12-09, Team 71 MS3 R3)
- Only for camera validation. `python -m backend.app --pico-listen 0.0.0.0:5005` also opens a TCP listener
  (`backend/pico_listener.py`); the Pico W connects to it as a client. Same framing: one JSON object per line, 512 B max.
- On TCP the Pico sends `hello` and `validation_requested` (with an extra `session_id`, ignored on USB). The listener
  answers `validation_result` and also copies `session_id`, `boot_id` and `reason`.
- USB and TCP share ONE validator (`SharedValidator`): a request seen on both channels runs the camera check once and
  both channels get the same answer. The Pico takes the first valid answer and ignores the other.
- Status: host-tested only (pytest + Team 71's `tools/link_e2e.py`, simulated camera). Real Pico W / network: NOT VERIFIED.

## 2. Pico -> laptop

### 2.1 `hello` (once at every boot)
```json
{"type":"hello","proto":1,"board":"pico2","boot_id":48213,"fw":"pairb-b7"}
```
`boot_id` must differ after every reboot (e.g. from the free-running timer). The FSM request ids restart at 1
after a reboot, so the backend uses `boot_id` to drop any answer that belongs to a previous boot.

### 2.2 `state` (on every change, plus a heartbeat: every 200 ms while moving, every 1 s otherwise)
```json
{"type":"state","proto":1,"boot_id":48213,"t_ms":84231,
 "phase":"READY","selected_column":2,
 "counts":[1,0,2],"total":3,
 "col_enabled":[true,true,true],
 "drop_enabled":true,"confirm_enabled":false,"start_over_enabled":false,
 "motion":{"moving":false,"aligned":true,"fault":false,"distance_cm":12.8,"target_cm":13.0},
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
| `motion.*` | `motion_snapshot_t` | `distance_cm`/`target_cm` = `null` when invalid / no target |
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

No other commands are proposed. The browser cannot press buttons, move the box or change counters.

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
