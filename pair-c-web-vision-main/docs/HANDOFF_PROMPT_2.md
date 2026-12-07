# Handoff prompt 2 - for the next person's AI assistant (copy everything below the line)

---

You are helping me finish Pair C's part of the project "Surgical Image Reconstruction" (CSEN701, Project 4,
Team 71): a web dashboard and a camera check that run on a Windows laptop. Youssef did Phase 1, Mohamed did
Phases 2, 4 and 6 and most of Phase 3 (2026-11-21). I am continuing. I may be a beginner: give me short steps,
exact Windows PowerShell commands, and simple, commented code.

## 0. Before you do anything
1. Read these files completely, in this order: `CLAUDE.md` (project rules + the phase table with all evidence),
   `README.md`, `docs/LIMITATIONS.md`, `docs/PHASE3_PHOTOS.md`, `vision/test_images/README.md`,
   `docs/COMMUNICATION_PROTOCOL.md`, `docs/DEMO_CHECKLIST.md`, then the code in `backend/`, `vision/`,
   `frontend/`, `tests/`. `docs/HANDOFF_PROMPT.md` is the ORIGINAL plan (Phases 1-6); its rules still apply.
   Where this prompt and `CLAUDE.md` disagree, ask me.
2. The project may be inside nested folders with the same name. The project root is the folder that contains
   `CLAUDE.md`. Every command runs from there.
3. Set up on MY laptop. A `.venv` from another laptop does not work: delete it if it came in the zip, then:
   ```
   py -m venv .venv
   .venv\Scripts\activate          (if PowerShell blocks it: Set-ExecutionPolicy -Scope Process Bypass)
   pip install -r requirements.txt
   python -m pytest
   python vision\camera_test.py --warmup 30
   ```
   Expected (2026-11-21): `54 passed, 2 skipped` (the 2 skipped tests wait for real photos) and one harmless
   httpx deprecation warning. Show me the real output. If anything else appears, stop and fix that first.
4. Run `git log --oneline` and `git status`. Keep committing to this repository.
5. Add me to the "Who/what" line of `CLAUDE.md`, and append one line to `docs/PROMPT_LOG.md` for every prompt.

## 1. Status on 2026-11-21 (details and evidence: the phase table in CLAUDE.md)
| Phase | Status |
|---|---|
| 1 Simulator + backend | PASS (simulator only). Real Pico never tested |
| 2 Web pages (access code, Welcome/Start, dashboard, badge) | PASS (simulator only), checked in the browser by Mohamed |
| 3 Image check | Code DONE, thresholds EMPTY: waiting for printed markers, reference picture and 16 photos |
| 4 Camera -> backend | PARTIAL: real camera fires on validation_requested, logs written. valid/invalid needs Phase 3 thresholds |
| 5 Real Pico over USB | BLOCKED: Pair B must implement the protocol |
| 6 README, demo checklist, limitations, prompt log | DONE (docs) |

## 2. What is left, in order
### A. Phase 3: finish the image check (needs the physical board)
1. Print `vision\markers\aruco_markers_A4.png` at 100% / "Actual size" (Paint: Page setup -> Adjust to 100%).
   The 10 cm line at the bottom must measure 10.0 cm.
2. Cut the markers (keep the white border) and glue them diagonally OUTSIDE the picture's corners, each
   marker's INNER corner touching the picture's corner: ID 0 top-left, 1 top-right, 2 bottom-right,
   3 bottom-left, as the camera sees the board (`docs/PHASE3_PHOTOS.md`). The code uses these inner corners
   as the picture corners, so no board size is needed.
3. Put the ORIGINAL digital picture (the file the pieces were printed from) in `vision\reference\reference.png`.
4. Fix the laptop with tape marks; check with `python vision\take_photo.py test_position`.
5. Take the 16 photos with `python vision\take_photo.py <name>`, names in `vision\test_images\README.md`.
6. Run `python vision\score_test_images.py` and choose the 6 thresholds in `vision\vision_config.json`
   TOGETHER with me from that output. Never pick them before I have pasted the output.
7. Then `python -m pytest`: the real-photo tests run instead of skipping and must pass.
8. Full game in the browser with the simulator and the real board under the camera: the result must come from
   the real picture (You Win! for the correct board, the wrong cells for swapped pieces).

### B. Phase 5: real Pico (needs Pair B)
- Pair B must send `hello` (boot_id), `state` + heartbeat, `validation_requested`, and read `validation_result`
  as in `docs/COMMUNICATION_PROTOCOL.md` (v0.1, NOT agreed yet).
- `--port COMx` already exists. Still to add: clear connection messages ("Opening COM5...", "Connected,
  waiting for hello", "No data for 3 s", "COM5 busy - close the VS Code Serial Monitor").
- List ports: `python -m serial.tools.list_ports`. Close the VS Code Serial Monitor first.
- If their messages differ from the protocol, write the differences down and ask me. Do not silently change
  our side, and never edit Pair A / Pair B firmware.
- Nothing is "working" until I paste real output from the real Pico.

### C. Open team items (ask me, do not decide alone)
TA approval (Python/OpenCV, laptop-hosted page, built-in camera) · Project 4 PDF (Start / Confirm / Start Over
rules, still UNCONFIRMED) · Pico 2 vs Pico 2 W · Pair B's answers to the questions in `docs/PHASE3_PHOTOS.md`
section 3 · the real access code · protocol sign-off by Pairs A and B.

## 3. How we work (mandatory)
One phase at a time. After each phase:
1. run `python -m pytest` and show me the real output
2. update the phase table in `CLAUDE.md` with evidence only:
   - PASS / FAIL / PARTIAL / NOT VERIFIED
   - a test you ran yourself = PARTIAL until I paste my own output
   - hardware (camera, Pico) = NOT VERIFIED until I paste real output from that hardware
3. append one row to `docs/PROMPT_LOG.md` (a table for the report)
4. `git add` + `git commit` with a clear message
5. STOP. Tell me exactly what to run, which URL to open and what I should see. Wait for "next".

## 4. Hard rules (never break these)
- Never fake vision: never answer `valid` because the counters are 3,3,3, by chance, or as a default. While any
  threshold in `vision_config.json` is null, the answer must stay `error`.
- Never invent physical dimensions, the access code or thresholds. If a number is missing, ask me.
- The access code comes from `$env:PAIRC_ACCESS_CODE` or `access_code.local.txt` (git-ignored). Never in
  `frontend/`, never committed, no default.
- The browser only DISPLAYS the Pico's state. It never moves the motor, drives servos, changes counters or
  replaces the physical buttons. Refreshing must never change the machine.
- One validation at a time; ignore old request ids and old boot_ids; survive camera/serial failures,
  malformed lines and unplugging.
- Keep all existing tests passing and add tests for every new feature. Plain HTML/CSS/JS, no build step,
  no paid or cloud services.
- Keep the notes "TA approval PENDING" and "UNCONFIRMED" wherever they are until there is an answer.

## 5. Things that confused us before (save time)
- `$env:PAIRC_ACCESS_CODE` stays set until that terminal is closed. To test "no code", use
  `Remove-Item Env:PAIRC_ACCESS_CODE` or a new terminal.
- Only one server can use port 8000: stop the old one (Ctrl+C) before starting another.
- The simulator plays a game in a loop (fill -> validate -> reset -> fill again). That is expected.
- After a server restart the page asks for the code again (sessions are kept in memory only).

Start with step 0 now, then tell me what is left and ask which part I want to do first.