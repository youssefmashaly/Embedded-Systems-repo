# Pair C - web dashboard + camera validation (CSEN701 Team 71, Project 4)

The laptop side of "Surgical Image Reconstruction": a web dashboard that DISPLAYS the machine state reported
by the Pico, and a camera check that decides whether the finished 3x3 picture is correct.
The browser never controls the machine. Rules and status: `CLAUDE.md`. Limitations: `docs/LIMITATIONS.md`.

## 1. Setup (once per laptop, Windows PowerShell)
Open the INNER `pair-c-web-vision` folder (the one with `CLAUDE.md`) in VS Code, then in its terminal:
```
py -m venv .venv
.venv\Scripts\activate          (blocked? run first: Set-ExecutionPolicy -Scope Process Bypass)
pip install -r requirements.txt
python -m pytest                (expected: all passed, some skipped until the real photos exist)
```
Every new terminal: `.venv\Scripts\activate` (the prompt then starts with `(.venv)`).

## 2. Access code
There is NO default code; the team chooses it. Either, in the same PowerShell window as the server:
```
$env:PAIRC_ACCESS_CODE = "the-code-your-team-chose"
```
or write it on the first line of `access_code.local.txt` in this folder (ignored by git, never committed).
The code is checked on the server only. Without a code the page says "Access code not configured".

## 3. Run with the SIMULATOR (no Pico)
```
python -m backend.app
```
Open http://127.0.0.1:8000/ -> access code -> Welcome -> Start -> dashboard with an orange SIMULATED badge.
A fake Pico plays a 9-piece game in a loop. Stop with Ctrl+C. Options: `--sim-speed 0.5` (slower), `--sim-garbage 5`
(sends broken lines, robustness test).

## 4. Run with the REAL Pico (USB)
1. Close the VS Code Serial Monitor (only one program can open the COM port).
2. Find the port: `python -m serial.tools.list_ports`
3. `python -m backend.app --port COM5` (your COM number). The badge turns green: LIVE.
Needs Pair B's firmware to speak `docs/COMMUNICATION_PROTOCOL.md` (not agreed yet, see limitations).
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
5. Motor, servos, buzzer and buttons cannot be proven by the laptop: press the physical buttons and watch the machine
   with the dashboard open. The report marks those NOT VERIFIED on purpose.

## 5. Camera check
When the Pico asks for validation, the backend runs `vision/puzzle_validator.py`: 3 FRESH camera frames, panel
region -> brightness/sharpness check -> 3 columns x 3 slices -> colour histogram + layout score of every slice against
the 9 reference tiles, median over the frames, up to 3 retries in 8 s. Answer: `valid`, `invalid` + wrong cells, or
`error` (dark, blurry, panel/piece not found, still borderline). Frame + per-cell scores are saved in `logs\`.
Options: `--camera 1` (other camera), `--warmup 30`, `--no-vision`.
- Thresholds: `vision\vision_config.json` section `provisional_synthetic` (hist >= 0.66, layout >= +0.50, margin >= 0),
  chosen from SYNTHETIC pictures (`docs\TOLERANCES.md`): NOT VERIFIED on real photos.
- Run once on a picture: `python vision\puzzle_validator.py --image <file.jpg>` (or `--camera 0`)
- Panel region for a new camera: `python vision\pick_regions.py --camera 0` (click 4 corners + 2 dividers)
- Reference tiles: `python vision\make_tiles.py --from <correct photo>`; scores: `python vision\score_images.py`
- SYNTHETIC test pictures (not committed, ~12 MB): `python vision\make_synthetic.py`
- Real test photos: `python vision\take_photo.py valid_01` (names in `vision\test_images\README.md`)
The old marker check (`vision/image_validator.py`) is no longer used by the backend.

## 6. Tests
`python -m pytest`. Tests on real photos are SKIPPED until there are at least 5 correct and 5 wrong REAL photos
(they never pass by default). Tests on synthetic pictures check the code only, not the real machine.

## 7. Files
`backend/` server, Pico link, state, simulator · `frontend/` pages · `vision/` camera + image check ·
`tests/` pytest · `docs/` protocol, demo checklist, limitations, prompt log.
