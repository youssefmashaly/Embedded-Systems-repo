# Wi-Fi setup (camera link over TCP)

For the **real website dashboard and hardware controls over Wi-Fi**, use
[`WIFI_DASHBOARD_SETUP.md`](WIFI_DASHBOARD_SETUP.md). This document describes the older
camera-only TCP listener that can run alongside a USB dashboard.

Status: IMPLEMENTED + HOST TESTED (`test_netcfg`, `test_console`) + PICO BUILD PASSED. PENDING-HARDWARE: the
radio, the join, DHCP and the TCP connection have never run on a Pico W.

The firmware needs no secrets at build time. If `config/wifi_secrets.h` is absent, CMake prints a warning and
builds with `WIFI_CONFIGURED=0`. Until you provision Wi-Fi on the console, every camera request over Wi-Fi is
answered with `CAMERA_ERROR` straight away: never a WIN, and never a hang.

Credentials are looked up in this order:
1. the runtime record in flash (`wifi save`);
2. `config/wifi_secrets.h`, if it was present at build time (gitignored; template in `wifi_secrets.h.example`);
3. otherwise "not configured".

A corrupt flash record is ignored, never half-used. `wifi show` and the boot line say which source is active.

## Network requirements

- **2.4 GHz only.** The Pico W radio (CYW43439) cannot see 5 GHz networks.
- **WPA2-PSK (personal) only**, password 8–63 characters. These do not work:
  - WPA2/WPA3-Enterprise networks (eduroam, university logins);
  - captive-portal networks (hotel, café or campus guest pages);
  - WPA3-only networks.
- The Pico and the laptop must be on the **same network**, and that network must allow device-to-device traffic.
  Many campus and guest networks block it ("client isolation").
- **Use a phone hotspot.** It is the most reliable choice:
  - iPhone: Settings → Personal Hotspot, and turn on "Maximize Compatibility" (forces 2.4 GHz).
  - Android: Hotspot → AP band → 2.4 GHz.

  Connect the laptop to the hotspot too.

## 1. Find the laptop's IP address (on the hotspot)

- Windows: `ipconfig`. Under the Wi-Fi adapter connected to the hotspot, read the "IPv4 Address".
- macOS: `ipconfig getifaddr en0`.
- Linux: `ip -4 addr show` (the address on the wlan interface).

The address can change each time the laptop rejoins. Check it on the day, and run `wifi set host` again if it
changed.

## 2. Allow the port through the laptop firewall

The Pico connects to the laptop (laptop = TCP server). The default port is 5005; any port works if both sides agree.

- Windows: open an **administrator** PowerShell and run
  ```powershell
  New-NetFirewallRule -DisplayName "Team71 camera link" -Direction Inbound -Protocol TCP -LocalPort 5005 -Action Allow -Profile Private,Public
  ```
  Remove it afterwards with `Remove-NetFirewallRule -DisplayName "Team71 camera link"`. Alternatively, accept
  the Windows prompt the first time Python listens, ticking the network type the hotspot uses.
- macOS: System Settings → Network → Firewall → Options → allow incoming connections for Python.
- Linux (ufw): `sudo ufw allow 5005/tcp`.

## 3. Start the laptop side

The laptop must be listening before the Pico tries to connect. The Pico retries with backoff anyway.

- Link test only, **no vision**:
  ```
  python tools/laptop_camera_stub.py --port 5005 --mode valid
  ```
  Other modes: `invalid`, `error`, `delayed`, `no-answer`, `stale-id`, `garbage`, `close`.
- Real camera: Pair C's backend in TCP-listener mode (in pair-c-web-vision-main, with its .venv active):
  ```
  python -m backend.app --pico-listen 0.0.0.0:5005
  ```
  Add `--port COM5` to also serve the USB channel. Details: docs/CAMERA_LINK_DECISION.md.

## 4. Provision the Pico (USB console)

Open the serial console (only one program can hold the COM port; close it before Pair C uses USB).

```
wifi set ssid <your hotspot name>
wifi set pass <your hotspot password>
wifi set host <laptop IPv4 from step 1>
wifi set port 5005
wifi show
wifi save
```

- Spaces are allowed in the SSID and the password: everything after the keyword is used.
- `wifi show` prints the SSID, host, port and the password **length only**, for example
  `password=******** (len 12)`. The password never goes into the status stream or the log queue.
- `wifi save` is refused while the carriage is moving. Saving freezes the CPU for one flash erase and program,
  so it happens only while the motor is idle. The camera link then reloads and reconnects at once.
- `wifi clear` erases the record. The Pico then falls back to `wifi_secrets.h` if one was built in, otherwise
  "not configured".

## 5. Test, stage by stage

```
wifi test
```

The test prints one line per stage (`[WIFI-TEST] <stage> PASS|FAIL|SKIP ...`):

| Stage | FAIL usually means |
|---|---|
| config | no credentials: run `wifi set ...` and `wifi save` |
| radio init | CYW43 failed to start. Power-cycle; if it persists, report the code |
| SSID found | hotspot off, on 5 GHz, out of range, or the SSID is misspelled (it is case-sensitive). A hidden SSID can show FAIL here and still join |
| joined | wrong password (code -3 = bad auth), WPA3-only or enterprise network |
| got IP | network gave no DHCP address. Try the phone hotspot |
| TCP connect | laptop not listening, wrong IP or port, firewall rule missing, or the network blocks device-to-device traffic |

While the test runs, any camera request is answered with `CAMERA_ERROR`. The game never shows a WIN without a
real answer.

## 6. During the game

- `rtos` shows the link state; `console verbose` restores the periodic `[S]` line when needed.
- The `[BOOT] wifi:` line at power-up shows the configuration source.
- If the laptop goes away, pending validations end as `CAMERA_ERROR`. The Pico reconnects with backoff;
  press Confirm again to retry.
