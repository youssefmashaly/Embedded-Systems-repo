# Camera link decision: USB serial AND Wi-Fi TCP, behind one abstraction

Status: IMPLEMENTED and HOST TESTED (both channels, end to end against Pair C's real backend code with a
simulated camera). PICO BUILD PASSED. **PENDING-HARDWARE**: neither the USB CDC path nor the radio has carried a
real validation yet.

## 1. Decision

The firmware supports **both** transports for the camera validation and picks at run time:

| `link` mode (flash, default `both`) | Request goes to | Answer accepted from |
|---|---|---|
| `usb` | USB serial only (Wi-Fi is left off) | USB |
| `wifi` | TCP socket only | TCP |
| `both` | every channel that is up at the moment of the request | the **first valid** answer from a channel the request was sent on |

Set it on the console: `link usb`, `link wifi`, `link both`, check with `link`. It is stored in the network flash
record (same record as the Wi-Fi settings; it is saved with the motor off, like every flash write).

## 2. Why both, and not one

| Option | For | Against |
|---|---|---|
| USB only | Pair C's backend already speaks it (`--port COMx`). No radio, no AP, no firewall. Works in a lab with no Wi-Fi | The MS3 brief asks for a Wi-Fi link. The laptop must stay cabled. The console and the protocol share one COM port |
| Wi-Fi only | What the brief asks for. Laptop can sit anywhere on the network | Depends on an AP, DHCP, a firewall rule and device-to-device traffic being allowed. None of that has been tried. If it fails on demo day there is no validation at all |
| **Both (chosen)** | The brief is met, and a cable is a working fallback with no code change. `both` keeps a request alive if one channel dies | More code and more cases to test. Mitigated: one pure module (`camlink`) holds all the rules and is host-tested over both channels |

The deciding point: neither path has been tried on hardware, and the failure modes do not overlap (USB fails
on a busy COM port or an unplugged cable; Wi-Fi fails on the network). Supporting both halves the chance of a
demo with no camera check. The extra code is one host-tested module plus two small queues.

## 3. The abstraction (`src/logic/proto.c`, `camlink_*`)

- `camlink_route(mode, usb_up, wifi_up)` returns the channel mask for a new request. Empty mask: the request
  ends **at once** as `CAM_ERROR` ("no camera link"), never as a WIN.
- `camlink_start(link, request_id, mask, now)` records which channels the request was sent on.
- `camlink_accept(link, channel, line, now)` parses one answer line from any channel. The **first** valid answer
  for the pending request, from a channel it was sent on, ends it. Everything else is ignored and counted:
  stale request id, other session or boot, answer after the end (duplicates are a sub-count), garbage, and
  answers on a channel the request was not sent on.
- `camlink_channel_lost(link, channel, now)` removes a channel. When the last channel of a pending request is
  gone, the request ends as `CAM_ERROR`.
- Timeout: `VALIDATION_TIMEOUT_MS` (15 s) for the request as a whole, whichever channels it went on.
- Result mapping is unchanged: only exactly `"valid"` is a WIN; `"invalid"` is a loss; anything else is
  `CAM_ERROR`.

The CameraWiFi task owns the `camlink_t`. Diagnostics stays the **only** stdout writer:

```
CameraWiFi --qUsbTx (usb_line_t, 2 deep)--> Diagnostics --fputs--> USB CDC --> laptop
laptop --> USB CDC --> Diagnostics console (lines starting with '{', bounded 192 B)
       --> proto_parse_result --> qUsbRx (usb_rx_t, 4 deep) --> CameraWiFi --> camlink_accept(CH_USB)
```
A USB request waits at most one Diagnostics period (250 ms) before it is printed. A full queue drops the line and
counts it. The request then times out as `CAM_ERROR`, and nothing blocks.

## 4. Laptop side (Pair C)

One process serves both channels with **one** validator:

```
python -m backend.app --port COM5 --pico-listen 0.0.0.0:5005
```
- `--port COM5`: the existing USB bridge (`backend/pico_bridge.py`). The Pico prints `validation_requested` on USB
  using Pair C's field names (`type`, `name`, `boot_id`, `request_id`) plus `session_id`, which the bridge ignores.
- `--pico-listen HOST:PORT`: new TCP listener (`backend/pico_listener.py`) for the Pico W.
- `SharedValidator` wraps the existing `CameraValidator`. A request seen on both channels runs the camera
  check **once**, and both channels get the same answer.
- The firewall rule from docs/WIFI_SETUP.md section 3 is still needed for the TCP port.
- `python -m tools.check_hardware --pico-listen 0.0.0.0:5005` reports whether the listener port can be opened.
  Without the option that row is NOT VERIFIED.

## 5. Evidence (host only)

| Test | What it covers | Result |
|---|---|---|
| `tests/host/test_link.c` | routing table, first-answer-wins, duplicates, stale, foreign session/boot, wrong channel, channel loss, timeout, counters | HOST TESTED |
| `tools/link_e2e.py` | firmware `camlink` (via `camlink_cli`) against Pair C's real `PicoBridge` + `PicoListener` + `SharedValidator` + `CameraValidator` with a **simulated camera**: valid, invalid, error, timeout, stale id, garbage, duplicate, over USB, Wi-Fi and both | HOST TESTED (33 checks) |
| Pair C `tests/test_pico_listener.py` | listener framing, oversize, malformed, stale boot, duplicate, one camera check for both channels, app wiring | HOST TESTED (15 tests) |

Not covered: USB CDC timing on a real Pico, the radio, the AP, the firewall, a real camera, and two programs
fighting over the COM port.

## 6. Known limits

- USB mode needs Pair C's backend to hold the COM port, so the human console is not available at the same
  time. Use `link wifi` or close the backend to type commands.
- In `both` mode a request goes only to the channels that are up **at that moment**. A channel that comes up
  later is not used for that request.
- The USB answer has no `session_id` or `boot_id` (Pair C v0.1 has none). On that path the session check rests on
  the request id plus the bridge itself, which drops requests from an older `boot_id`. An answer from a
  previous boot that still matched the current request id would be accepted: not possible in practice, since Pair C's
  store starts a new boot on every `hello` and drops messages from older boots, but not proven on hardware.
