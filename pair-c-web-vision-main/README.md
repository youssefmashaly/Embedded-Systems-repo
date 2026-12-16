# Pair C - web dashboard + camera validation (CSEN701 Team 71, Project 4)

The laptop side of "Surgical Image Reconstruction": six primary web game buttons, live state reported
by the Pico, and a camera check for the finished 3x3 picture. The Pico owns all safety decisions and
counters. Rules and status: `CLAUDE.md`. Limitations: `docs/LIMITATIONS.md`.

## 1. Setup (once per laptop, Windows PowerShell)
Open `pair-c-web-vision-main` (the folder with `CLAUDE.md`) in VS Code, then in its PowerShell terminal:
```
$Python = "$env:LOCALAPPDATA\Programs\Python\Python312\python.exe"
& $Python -m venv .venv
& .\.venv\Scripts\python.exe -m pip install -r requirements.txt
& .\.venv\Scripts\python.exe -m pytest
```
Use the explicit `.venv\Scripts\python.exe` path in each new PowerShell terminal. If Python 3.12 is not at that path, install it from python.org and use the installed `python.exe` path; the `py` launcher is not required.

## 2. Access code
There is NO default code; the team chooses it. Either, in the same PowerShell window as the server:
```
$env:PAIRC_ACCESS_CODE = "the-code-your-team-chose"
```
or write it on the first line of `access_code.local.txt` in this folder (ignored by git, never committed).
The code is checked on the server only. Without a code the page says "Access code not configured".

## 3. Run with the SIMULATOR (no Pico)
```
& .\.venv\Scripts\python.exe -m backend.app
```
Open http://127.0.0.1:8000/ -> access code -> Welcome -> Start -> dashboard with an orange SIMULATED badge.
A fake Pico responds to the six web controls. Stop with Ctrl+C. Options: `--sim-speed 0.5` (slower), `--sim-garbage 5`
(sends broken lines, robustness test).

## 4. Run with the REAL Pico (USB)
1. Close the VS Code Serial Monitor (only one program can open the COM port).
2. Find the port: `& .\.venv\Scripts\python.exe -m serial.tools.list_ports`
3. `& .\.venv\Scripts\python.exe -m backend.app --port COM6` (use your actual COM number). The badge reads LIVE USB after Pico state arrives.
Requires the rebuilt `team71_final.uf2` with `control_ack` support.

For the current hardware bench session, use `--no-vision` with `--port COM6` and open the **HARDWARE TEST** panel. It shows live raw/filtered sonar even during HOMING. TEST BUZZER sends only `buzz test`; TEST DROP sends only the Pico's guarded `dservo test`; TEST RESET STATUS sends only read-only `rservo status`. The panel distinguishes a sent command, Pico queue reply, actuator start/refusal, and reported drop-cycle completion. A Pico reply cannot confirm physical movement: watch and listen. The read-only MOTOR SAFETY panel obtains compile-time interlocks from the Pico's `motion status` diagnostic about every 10 seconds. The six normal game controls still follow the Pico FSM and remain disabled in HOMING. The separate unloaded MD10C direction test requires the new `team71_final.uf2`; follow `MS_03/MS_03_Team_71_Code/docs/MD10C_UNLOADED_WEB_TEST.md` before applying motor power.
The terminal (and the dashboard's "Link" line) tells you where it is:
| Message | Meaning / what to do |
|---|---|
| `Opening COM5...` -> `Connected to COM5, waiting for hello` -> `Got hello ...` -> `Receiving data from COM5` | normal start |
| `COM5 not found - is the Pico plugged in?` | wrong COM number or Pico unplugged: `python -m serial.tools.list_ports` |
| `COM5 busy - close the VS Code Serial Monitor` | another program holds the port: close it, the backend retries by itself |
| `No data from COM5 for 3 s` | port open but silent: Pico not running Pair B's firmware, or wrong port |
| `COM5 disconnected (USB unplugged?)` | cable pulled: plug it back, it reconnects by itself |

### When you connect the hardware (checklist)
1. Plug the Pico in with a **data** USB cable (charge-only cables show no port).
2. `python -m tools.check_hardware` - finds the Pico by its USB id, listens 8 s (sends nothing, moves nothing) and prints
   PASS / FAIL / NOT VERIFIED for: port found, data arriving, `hello`, valid `state`, malformed lines, ultrasonic distance
   reported, motor fault flag, gate states, and the camera. Add `--port COM5`, `--listen 15` or `--no-camera` if needed.
3. `python -m backend.app --port auto` (or `--port COM5`) - same auto-detection for the dashboard. It never guesses when
   there are zero or several candidates. The badge turns green (LIVE) only when real data arrives; if the Pico is
   unplugged later the page shows DISCONNECTED and reconnects by itself.
4. Optional Wi-Fi channel (Pico W): add `--pico-listen 0.0.0.0:5005` to the backend command, and
   `python -m tools.check_hardware --pico-listen 0.0.0.0:5005` checks that the port can be opened (firewall rule:
   Team 71 MS_03 docs/WIFI_SETUP.md). Only for camera checks. NOT VERIFIED with a real Pico W.
5. Use the six dashboard controls once the Pico reports them enabled. GP2–GP7 remain backup inputs. A click is accepted only after a Pico `control_ack`; watch the live state for motion and gate completion. See `docs/WEB_CONTROL_RUNBOOK.md` for the safe first test. Physical behavior remains NOT VERIFIED.

## 5. Camera check (NOT VERIFIED: the Pico gets `error` until the thresholds are verified)
While the server runs it keeps the camera open and looks at the puzzle all the time (`backend/camera_watch.py`). The
dashboard card "Live camera" shows: camera live / lost, CORRECT / NOT CORRECT / UNCERTAIN / CAMERA ERROR, the 9 cells,
mirrored yes / no, and a reflection warning. This is information only; the Pico is never told by it.
When the Pico asks for validation, the answer comes ONLY from 3 new pictures taken after the request (up to 3 retries
in 8 s): `valid`, `invalid` + wrong cells, or `error`. Picture + scores are saved in `logs\`.
- Each picture is tried normal and mirrored. Reflections are expected; a really hidden card gives `error`.
- Only one program can use the camera: stop the server (Ctrl+C) before `take_photo.py`, `pick_regions.py --camera` or
  `puzzle_validator.py --camera`.
- Options: `--camera 1` (other camera), `--warmup 30`, `--no-live` (open the camera only for each check), `--no-vision`.
- Thresholds: `vision\vision_config.json` section `provisional_cards`; measured limits: `docs\TOLERANCES.md`; the rules:
  `docs\VISION_SUCCESS_CRITERIA.md`.
- Check one picture: `python vision\puzzle_validator.py --image <file.jpg>`
- New camera position for good: `python vision\pick_regions.py --image <photo>`, then
  `python vision\make_tiles.py --from <photo> --cards --overwrite`
- Real test photos: `python vision\take_photo.py <name>` (names in `vision\test_images\README.md`)

### 4 markers - DROPPED (code kept, switched off: `rectify.enabled` = false)
The demo laptop is put in front of the machine each time. 4 ArUco markers on the front of the two outer channels let
`vision\rectify.py` straighten every picture back to the reference geometry before the normal check runs.
- Sticker sheet: `python vision\make_markers.py` -> `vision\markers\aruco_markers_A4.png`: 40 x 40 mm stickers =
  30 mm marker + 5 mm white border (sizes from Ahmed: `docs\MACHINE_MEASUREMENTS.md`). Print at 100%, check the 10 cm
  line, cut exactly on the dashed line. Left outer column: TL (ID 0) top, BL (ID 3) bottom. Right outer column:
  TR (ID 1) top, BR (ID 2) bottom. Flat, matte, same plane as the cards. If ONE marker is hidden (e.g. the carriage
  over the right column) the check still runs from 3 markers and says DEGRADED; 2 hidden = error.
- Before each demo: `python vision\rectify.py --live --camera 0` shows the markers and one status line (OK, or the
  reason: markers missing + which, too oblique, too far, markers too small, blurry, or DEGRADED). Move the laptop
  until it says OK.
- Switch on: `vision_config.json` -> `rectify` -> `enabled: true` (or `--markers` on `puzzle_validator.py`).
  It is OFF today: the stored marker positions are SYNTHETIC (drawn on the reference photo).
- Rebuild once the real markers are glued (same plan as in `docs\VISION_SUCCESS_CRITERIA.md` section 9):
  1. take a new reference photo of the correct puzzle WITH the markers at 1920x1080
  2. `python vision\rectify.py --store-reference <new photo>`
  3. `python vision\pick_regions.py --image <new photo> --profile camera --extend-below 0.02`
  4. `python vision\segmentation.py --image <new photo> --calibrate`
  5. `python vision\make_tiles.py --from <new photo> --overwrite`
  Re-run step 2 whenever a marker is re-glued.
- Where the stickers go: `docs\MARKER_PLACEMENT.png` (drawing in cm) and `docs\MARKER_PLACEMENT.md`: centred in each
  5 cm outer strip, top stickers' top edge 3 cm below the top of the acrylic, bottom stickers' bottom edge 3 cm above
  its bottom; IDs TL=0, TR=1, BR=2, BL=3; matte paper, tape on the white border only.
- **Do not re-glue a sticker after storing the reference. If you do, run `python vision\rectify.py --store-reference
  <new photo>` again.**
- Camera (NOT VERIFIED, assumed 70 degree view): lens in front of the middle, about 13 cm above the bottom of the
  acrylic; reference photo straight at about 45 cm; checks at 45-55 cm (all gates pass 41-59.5 cm with the tilt
  targets, 34.5-68.5 cm straight). `python vision\placement_guide.py` recomputes it; `rectify.py --live` confirms it.

## 6. Tests
`python -m pytest`. Tests on real photos are SKIPPED until there are at least 5 correct and 5 wrong REAL photos
(they never pass by default). Tests on synthetic pictures check the code only, not the real machine.

## 7. Files
`backend/` server, Pico link, state, simulator · `frontend/` pages · `vision/` camera + image check ·
`tests/` pytest · `docs/` protocol, demo checklist, limitations, prompt log.
