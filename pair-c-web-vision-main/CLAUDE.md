# CLAUDE.md — CSEN701 Team 71, Pair C: web dashboard + camera validation (read this first)

**MS3 current integration (2026-12-12):** The final firmware target is `team71_final` on Pico W. The six website buttons now send authenticated USB logical game requests to the Pico FSM; physical buttons remain backup. The Pico returns command acknowledgments and authoritative state. This web-control path is host-tested but not yet tested with the real Pico. USB camera reply routing exists in firmware alongside Wi-Fi TCP port 5005; real camera validation returns `error` until calibrated real photos are available. Historical read-only and Pico 2 notes below describe earlier work and are superseded by this paragraph.

## Who/what
Pair C (Mohamed = web/backend, Nour = computer vision; Youssef did Phase 1; Mohamed continues from Phase 2, see docs/HANDOFF_PROMPT.md;
since 2026-11-21 Mohamed also does Nour's computer-vision part; from 2026-11-21 Youssef continues from Mohamed's
handoff, see docs/HANDOFF_PROMPT_2.md) builds the
laptop side of "Surgical Image Reconstruction" (CSEN701, Project 4): a web dashboard that shows the REAL machine state
and a camera check that decides whether the finished 3x3 picture is correct. Windows laptops, VS Code, Python.
The machine (Pair A motor + ultrasonic, Pair B Pico firmware) assembles a 9-piece puzzle: 3 columns x 3 pieces,
six physical buttons, drop servo, reset servo, buzzer. Beginners: short steps, exact Windows commands.

## What Pair C owns / does NOT own
Owns: access code + Welcome + Start screens, live dashboard, camera capture, OpenCV validation, laptop<->Pico link.
Does NOT: move the motor, drive servos, change counters, or replace the physical buttons. Pair B's Pico owns the
authoritative state and counters. The dashboard only DISPLAYS what the Pico reports. Browser refresh or reconnect must
never change the machine.

## Decisions so far (change only with the team)
- Transport: USB serial, one JSON object per line. Backend: Python + FastAPI + pyserial, browser via WebSocket.
- Pair B's current board build is `pico2` (RP2350, no Wi-Fi). Confirm board with Pair B. 2026-12-09: Team 71's MS3
  firmware targets the Pico W and may ALSO send camera checks over Wi-Fi TCP: `--pico-listen HOST:PORT`
  (backend/pico_listener.py, one shared validator). USB stays the main link. Wi-Fi path: host-tested only, NOT VERIFIED.
- Protocol: docs/COMMUNICATION_PROTOCOL.md (v0.1 PROPOSED, built from Pair B's real FSM fields; not agreed yet).
- Until a real Pico is attached, a clearly labelled SIMULATOR feeds the same messages. Every dashboard value carries
  source = "pico" or "sim", and the page shows a visible LIVE / SIMULATED badge.

## Hard rules
- NEVER fake vision: no "counters are 3,3,3 so valid", no random result, no always-true. Validation must process a real
  camera frame against the reference picture. Camera/board not found or result uncertain => `error`, never `valid`.
- Never claim anything passes or runs without the user's evidence. Use PASS / FAIL / PARTIAL / NOT VERIFIED.
- Never claim code runs on the Pico or on a camera if it was only run on a PC / without one.
- Never invent physical dimensions, the access code, or thresholds. Thresholds come from the team's real test photos.
- Access code is configurable (environment variable / config file), not a secret hard-coded in frontend files.
- One validation at a time; ignore results for old request ids or a previous boot_id. Handle camera + serial failures,
  malformed lines and disconnects. No paid or cloud services.
- Course rules: C/C++ only unless the TA approves otherwise by email -> Python/OpenCV + web UI APPROVAL IS PENDING
  (email drafted). Prompts used to generate code must be listed in the report: append one line per change to
  docs/PROMPT_LOG.md. Do not edit Pair A / Pair B firmware from here.
- Project 4 PDF (pages 10-12) has NOT been provided: any enablement rule (Confirm / Start Over) is a guess until checked.

## Phases (update this table; never mark PASS without evidence)
Working plan = the user's Phases 1-6 (2026-11-21). One phase at a time, STOP at each checkpoint until the user says "next".
| Phase | What | Code | Test |
|---|---|---|---|
| C0 | Architecture + protocol proposal | done (docs/COMMUNICATION_PROTOCOL.md) | n/a |
| C2 | Camera capture | vision/camera_test.py | Youssef's laptop: 640x480 OK with `--warmup 30` (2026-11-21; re-run by Claude on Youssef's laptop after the handoff: "OK: 640x480 pixels, average brightness 139/255", picture not looked at yet). Mohamed's laptop camera: PASS for capture, user pasted "OK: 640x480 pixels, average brightness 190/255" with `--warmup 30` (2026-11-21). Board framing/sharpness/glare not checked yet (no board) |
| 1 | Simulator + backend (backend/sim_pico.py, state.py, pico_bridge.py, app.py) | done | PASS (simulator only, no Pico): Mohamed pasted his own run "28 passed, 1 warning" (fresh .venv, Python 3.15, 2026-11-21). Real Pico link: NOT VERIFIED |
| 2 | Web pages (access code, Welcome/Start, dashboard, result, LIVE/SIMULATED badge) | done (frontend/, backend/app.py login + static, tests/test_web.py) | PASS (simulator only, no Pico): Mohamed pasted his own run "36 passed, 1 warning" and checked in the browser (2026-11-21): SIMULATED badge + login page (screenshot), wrong/right code, Welcome/Start, columns filling, "Camera / validation error" box, refresh keeps the current state, Ctrl+C shows DISCONNECTED banner. "Access code not configured" page: server warning pasted + page seen in the browser by Mohamed. Start = UNCONFIRMED |
| 3 | Image validation (OpenCV, reference + test photos, threshold script) | WAITING for photos + Pair B geometry (docs/PHASE3_PHOTOS.md). Board detection = 4 ArUco markers (DICT_4X4_50, IDs 0-3), chosen by Mohamed 2026-11-21. Done: vision/camera.py, take_photo.py, make_markers.py + sheet, image_validator.py (markers -> warp -> 3x3 -> NCC per cell), score_test_images.py, vision_config.json with ALL thresholds null (=> always error), photo checklists. Markers: inner corner touches picture corner (no board size needed) | NOT VERIFIED on real photos. Code tests on computer-drawn boards + fake camera pass (run by Claude); tests/test_real_photos.py SKIPS until photos + thresholds exist |
| 4 | Vision <-> backend (validation_requested -> camera -> validation_result, logs) | done in code: backend/app.py CameraValidator (fresh frame per request, logs/<time>_boot<id>_req<id>.jpg/.json), --camera/--warmup/--no-vision, wrong_cells to dashboard. Answers error until Phase 3 thresholds exist | PARTIAL: Mohamed pasted his own run "54 passed, 2 skipped" and the server start "Vision ON: camera 0, warm-up 30 frames" (2026-11-21). Mohamed confirmed with the real camera + simulator: camera light on at 9 pieces, "Camera / validation error" with reason "reference picture not found", logs/ .jpg (real camera picture) + .json written. valid/invalid from a real board: NOT VERIFIED (needs Phase 3 photos + thresholds) |
| 5 | Real Pico over USB serial (`--port COMx` exists since Phase 1, untested) | blocked: Pair B must implement the protocol. Prep done (Youssef, 2026-11-21): connection messages in backend/pico_bridge.py (Opening / waiting for hello / waiting for state / Receiving / No data for 3 s / busy / not found / disconnected), printed in the terminal once per change and shown on the dashboard, tests/test_link_messages.py | Messages: Claude ran pytest "63 passed, 2 skipped" and the backend with `--port COM99` (printed "COM99 not found ...") and with the simulator, on Youssef's laptop; Youssef then pasted his own run: "63 passed, 2 skipped, 1 warning" and `--port COM99 --no-vision` printing "Link: Opening COM99..." + "Link: COM99 not found ..." (2026-11-21) -> PASS for the not-found + simulator messages. "busy" text only tested with a copied pyserial error string. Real Pico link: NOT VERIFIED |
| H2 | Handoff 2 step 0 on Youssef's laptop | .venv, access_code.local.txt (not committed) | PASS (simulator only): Youssef pasted his own run "54 passed, 2 skipped, 1 warning" (Python 3.14.0, 2026-11-21) and the server start ("Vision ON", "Access code is configured", SIMULATOR); two "reference.png can't open" warnings = camera check fired on validation_requested as expected. Browser view: not reported yet |
| R3 | Wi-Fi TCP listener for camera checks (Team 71 MS3 R3): backend/pico_listener.py, `--pico-listen`, SharedValidator, check_hardware `--pico-listen` | done | Host only, run by Claude (not yet by the user): pytest "88 passed, 2 skipped" (2026-12-09, 73 earlier tests + 15 new) and Team 71's tools/link_e2e.py (33 checks, simulated camera). Real Pico W / network / camera over Wi-Fi: NOT VERIFIED; the user has not run it yet |
| V | Vision rebuild for the real machine (acrylic panel, 3 stacks x 3 pieces, no markers; steps 1-8, 2026-12-12) | done in code: pick_regions.py (clicked panel region), segmentation.py, make_tiles.py (tiles confirmed by Youssef 2026-12-12), matching.py, score_images.py, synth.py + make_synthetic.py (SYNTHETIC pictures, JPGs git-ignored), tolerance_report.py -> docs/TOLERANCES.md, puzzle_validator.py (step 6 decision, now the backend's default check). Thresholds = vision_config.json `provisional_synthetic` (hist >= 0.66, layout >= +0.50, margin >= 0) | NOT VERIFIED on real photos. SYNTHETIC only (run by Claude, not evidence for the machine): all 15 synthetic arrangements + black frame give the expected result. Only one real photo exists (machine_correct_01.jpg, phone, = the tile source, self-check only). No region profile for the laptop camera (640x480) yet -> camera checks answer error. Real-photo tests skip until 5 correct + 5 wrong REAL photos exist |
| B1 | Vision for the new cards + reflections + mirror (2026-12-16): vision/cards.py (finds the 3x3 grid, matches every cell against the clean tiles, glare masked), puzzle_validator.py (both orientations, `mirrored`, missing card -> invalid), card_synth.py, tolerance_report.py -> docs/TOLERANCES.md. Thresholds = `provisional_cards`, verified false. Row V's matcher is replaced (segmentation.py / matching.py kept) | Run by Claude: about 17,000 SYNTHETIC pictures, 0 false valid; first real photos in docs/VISION_SUCCESS_CRITERIA.md section 10. NOT VERIFIED |
| B2 | Live camera: backend/camera_watch.py owns the camera, dashboard card "Live camera", Pico answer only from pictures taken after the request; `--no-live` = old way | Fake camera only (tests/test_camera_watch.py). Real camera loop and real Pico: NOT VERIFIED |
| G | Team 71 PLAY result page (2026-12-16): at 9/9 + HOME one laptop-camera check per round (CameraWatch.game_check: "verified" reported, never sent to the Pico), congrats / try again, buzz win / lose, phone PLAY AGAIN = Clear Puzzle (reset servo, interlocks kept) + new round, laptop camera picture + Clear Puzzle (one tick) | Fake camera + fake Pico only (tests/test_game_web.py, test_camera_watch.py). Real camera / Pico / reset servo in the game: NOT VERIFIED |
| 6 | README, demo checklist, limitations, clean PROMPT_LOG | done: README.md (one page), docs/DEMO_CHECKLIST.md, docs/LIMITATIONS.md, docs/PROMPT_LOG.md (table for the report) (2026-11-21) | docs only; demo checklist NOT VERIFIED until the real demo run. Real-Pico steps depend on Phase 5 |
Validation uses the camera since Phase 4. Since 2026-12-12 (row V) the backend uses vision/puzzle_validator.py with the
PROVISIONAL thresholds (since row B1: `provisional_cards`, NOT VERIFIED on real photos); every reason names them. The old marker check
(image_validator.py, thresholds null) is kept but no longer used by the backend.

## Layout (create as needed, keep it small)
backend/ (app.py, pico_bridge.py, state.py) · vision/ (camera.py, calibration.py, image_validator.py, reference/, test_images/)
frontend/ (index.html, styles.css, app.js) · tests/ (pytest) · docs/ · README.md

## Windows setup
```
py -m venv .venv
.venv\Scripts\activate          (PowerShell blocked? run once: Set-ExecutionPolicy -Scope Process Bypass)
pip install -r requirements.txt
python vision\camera_test.py --warmup 30
python -m pytest                (all tests)
python -m backend.app           (backend + SIMULATOR; add --port COM5 for the real Pico)
```
Only one program can open the Pico's COM port: close VS Code's Serial Monitor before starting the backend.

## Open items
TA approval (Python/OpenCV, laptop-hosted page, built-in camera) · Project 4 PDF · Pico 2 vs Pico 2 W · reference picture +
nine pieces + printed test sheet · real board/piece geometry from Pair B · camera placement test · protocol sign-off by Pair B/A.
2026-11-21 (Youssef): photo of the hardware shows electronics only (breadboard, Pico, 6 buttons, ultrasonic, motor
driver, motor, 2 servos), NO machine body / 3x3 picture area yet, so markers cannot be glued yet. Youssef will print/cut the
markers (not glued). Drawn examples: docs/marker_placement_example.png, docs/pair_c_final_setup_example.png. Next: team builds
the body + gives reference picture file, then Phase 3 photos (docs/PHASE3_PHOTOS.md).
