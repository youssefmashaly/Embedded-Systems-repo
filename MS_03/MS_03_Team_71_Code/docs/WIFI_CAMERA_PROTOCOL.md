# Pico W ↔ laptop camera link: wire protocol

**Status: UNCONFIRMED.** This is Team 71's proposal for MS3. It reuses the message and field names from Pair C's
`docs/COMMUNICATION_PROTOCOL.md` (PROPOSAL v0.1, which is itself not yet agreed). Pair C's backend currently talks
to the Pico over **USB serial only** and has no TCP client or server, so the laptop side of this link does not exist
yet apart from the test stub (see the open question at the end).

Code: `src/logic/proto.c` (framing, parser, formatter, request bookkeeping; host-tested by `tests/host/test_proto.c`)
and `src/tasks/task_camera.c` (sockets, Wi-Fi, timeouts; **PENDING-HARDWARE**).
Laptop test stub: `tools/laptop_camera_stub.py` (**it never looks at a picture**).

## 1. Transport

| Item | Choice | Why |
|---|---|---|
| Network | 2.4 GHz Wi-Fi, WPA2-PSK, DHCP (cyw43 + lwIP, `pico_cyw43_arch_lwip_sys_freertos`) | The only radio on the Pico W. The RTOS-mode lwIP has its own thread, so the socket calls are bounded and never run inside the control tasks |
| Protocol | **TCP**, Pico = client, laptop = server | A validation answer must arrive exactly once and in order. With UDP the firmware would need its own retries, acks and duplicate filtering. TCP also reports a dead peer (reset or close), which becomes a CAMERA_ERROR |
| Address | laptop IPv4 : port (default 5005), from the runtime flash record (`wifi set host/port` + `wifi save`), else `config/wifi_secrets.h` (gitignored), else not configured (docs/WIFI_SETUP.md) | No DNS on the Pico. Credentials never go into git (audit rule R10) |
| Framing | One JSON object per line, UTF-8, ends with `\n` (`\r\n` accepted). Max line 512 bytes | Same as Pair C's USB format, so their parser can be reused |
| Lines | Only lines that start with `{` are protocol. Others are ignored. Unknown fields are ignored. Oversize lines are dropped and counted | Same rules as Pair C |

## 2. Messages

### Pico → laptop

`hello`: sent once on every new TCP connection.
```json
{"type":"hello","proto":1,"board":"pico_w","boot_id":48213,"fw":"team71-ms3","link":"camera"}
```

`validation_requested`: sent when the player presses Confirm with the board at `[3,3,3]`.
```json
{"type":"event","name":"validation_requested","boot_id":48213,"session_id":48213,"request_id":42}
```
- `boot_id`: random, non-zero and different after each reboot (`get_rand_32()`).
- `session_id`: the game session. For MS3 it equals `boot_id`, so one boot is one session.
- `request_id`: a new value for every Confirm. It restarts at 1 after a reboot, so the laptop must key on
  (`boot_id`, `request_id`).

### Laptop → Pico

`validation_result`: exactly one per request.
```json
{"type":"validation_result","request_id":42,"session_id":48213,"result":"valid","reason":"all 9 cells correct","wrong_cells":[]}
```
| Field | Required | Pico behaviour |
|---|---|---|
| `type` | yes | must be `"validation_result"`, otherwise the line is ignored |
| `request_id` | yes | integer 1 … 4294967295. Missing, zero, negative, fractional, too big or a string: the line is dropped and counted as garbage |
| `session_id` | recommended | if present it must equal this boot's session, otherwise the result is ignored as foreign. If absent (Pair C v0.1 has no such field) the open TCP connection identifies the session |
| `result` | yes | exactly `"valid"` → WIN, exactly `"invalid"` → lose signal + reset sequence. **Anything else (missing, `"error"`, `"VALID"`, `true`, …) → CAMERA_ERROR. It can never become a WIN** |
| `reason` | no | short text, cut to 39 characters, logged only |
| `wrong_cells` | no | array; only its length is kept (for logs) |

## 3. Pico-side rules (all in `proto.c` / `task_camera.c`)

1. **Only the pending request is answered.** A result whose `request_id` is not the pending one, whose
   `session_id` is foreign, or that arrives after the request has ended (answered, timed out or failed) is ignored
   and counted as `stale`. The Supervisor/FSM checks the session and request again (defence in depth).
2. **Timeouts** (all in `config/tuning.h`):

   | What | Value | On expiry |
   |---|---|---|
   | Wi-Fi join | `WIFI_CONNECT_TIMEOUT_MS` 15 s | back off |
   | TCP connect | `CAMERA_TCP_CONNECT_TIMEOUT_MS` 3 s | back off |
   | Send one line | `CAMERA_SEND_TIMEOUT_MS` 2 s | link lost |
   | Answer to a request | `VALIDATION_TIMEOUT_MS` 15 s (legacy default, not a performance claim) | `CAM_TIMEOUT` → CAMERA_ERROR, then reconnect (a half-open link is suspected) |
   | Longest single wait in the task | 50 ms slices | heartbeat between slices |

3. **Reconnect backoff**: 1 s, 2 s, 4 s … capped at 30 s. It resets after a successful connect.
4. **Link down while a request is pending, or a request made while there is no link** (Wi-Fi not configured, AP
   unreachable, laptop unreachable, connection reset or closed, send failure): the request ends **at once** as
   `CAM_ERROR` with a reason. The player sees CAMERA_ERROR and can press Confirm again.
5. A new request replaces an older pending one (the FSM has already moved on from the old one).
6. The CameraWiFi task runs at priority 2. cyw43 and the lwIP tcpip thread are also set to priority 2. All of
   them sit below Motor (6), Sonar (5), Supervisor (4), Buttons and Actuators (3). Network load cannot delay a
   motor stop. **Bench test E/G/H/I is still needed to show this on hardware.**

## 4. Laptop-side rules (what the real camera service must do)

1. Accept one TCP connection on the agreed port. A new connection from the Pico replaces the old one.
2. On `validation_requested`: ignore it if (`boot_id`, `request_id`) was already answered. Capture a **fresh**
   frame, run the validator, and send exactly one `validation_result` that copies `request_id` and `session_id`.
3. Answer well within 15 s. A later answer is ignored, and the player has already seen CAMERA_ERROR.
4. Never send `valid` unless the validator really accepted the picture.

## 5. Test stub

```
python tools/laptop_camera_stub.py --port 5005 --mode valid
python tools/laptop_camera_stub.py --self-test
```
Modes: `valid`, `invalid`, `error`, `delayed` (default 20 s), `no-answer`, `stale-id`, `garbage`, `close`. You can
switch modes at run time by typing a mode name. The self-test checks only the stub itself, using a fake Pico
client written in Python.

## 6. Status

| Item | Status |
|---|---|
| Framing, parser, stale/timeout/link-loss rules (`proto.c`) | HOST TESTED (`test_proto`, 55 checks) |
| Stub behaviour | HOST TESTED (`--self-test`, 9 checks) |
| `task_camera.c` with cyw43/lwIP | PICO BUILD PASSED, **PENDING-HARDWARE** (needs a Pico W, an AP and a laptop) |
| Agreement with Pair C | **UNCONFIRMED** |

## 7. Open question for Pair C / the team

Pair C's backend reads the Pico over USB serial and expects `validation_result` to come back the same way. The
MS3 RTOS brief asks for a Wi-Fi link. To make the two meet, either Pair C adds a TCP server that speaks section 2
(their JSON parser can be reused), or the team agrees to keep validation on USB serial. The firmware currently
implements the Wi-Fi path only, and validation requests are **not** printed on USB. The USB stream still carries
`hello` and `state` exactly as in Pair C's document.
