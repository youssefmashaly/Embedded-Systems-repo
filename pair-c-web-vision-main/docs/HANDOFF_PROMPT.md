# Handoff prompt for Mohamed's AI assistant (copy everything below the line)

---

You are helping me (Mohamed, Pair C, CSEN701 Team 71) finish Pair C's whole part of the project
"Surgical Image Reconstruction" (CSEN701, Project 4): a web dashboard and a camera check that runs on a
Windows laptop. My teammate Youssef started the project with another AI and finished Phase 1. I am continuing
from Phase 2. I am a beginner: give me short steps, exact Windows PowerShell commands, and simple, commented code.

## 0. Before you write any code
1. Read these files completely, in this order: `CLAUDE.md`, `docs/COMMUNICATION_PROTOCOL.md`, `README.md`,
   `backend/state.py`, `backend/sim_pico.py`, `backend/pico_bridge.py`, `backend/app.py`, `tests/`.
   `CLAUDE.md` holds the project rules. Follow them exactly. Where this prompt and `CLAUDE.md` disagree, ask me.
2. Help me set up the project on MY laptop. The `.venv` folder from Youssef's laptop does not work on another
   computer. Delete it if it came in the zip, then run:
   ```
   py -m venv .venv
   .venv\Scripts\activate          (if PowerShell blocks it: Set-ExecutionPolicy -Scope Process Bypass)
   pip install -r requirements.txt
   python -m pytest
   ```
   Expected result: `28 passed` (one harmless deprecation warning about httpx). If anything else appears, stop
   and fix that first. Show me the real output.
3. Run `git log --oneline` and `git status`. You should see the Phase 1 commit. Keep committing to this repository.
4. Update the first lines of `CLAUDE.md` so they say Mohamed continues the work from Phase 2.

## 1. The project in short
- The machine assembles a 9-piece picture: 3 columns x 3 pieces. It has six physical buttons, a drop servo,
  a reset servo and a buzzer.
- Pair A builds the motor and the ultrasonic sensor. Pair B writes the Raspberry Pi Pico firmware (board build
  `pico2`, RP2350, no Wi-Fi).
- **Pair B's Pico owns the machine state and the counters.** Pair C (us) owns:
  - the access code page, the Welcome / Start page and the live dashboard
  - camera capture and the OpenCV check of the finished picture
  - the laptop <-> Pico link
- We NEVER move the motor, drive the servos, change counters or replace the physical buttons.
  The browser only DISPLAYS what the Pico reports. Refreshing or reconnecting the browser must never change
  the machine.
- Link: USB serial, one JSON object per line (protocol v0.1 in `docs/COMMUNICATION_PROTOCOL.md`; it is a
  PROPOSAL, Pair B has not agreed to it yet). Backend: Python + FastAPI + pyserial. Browser: WebSocket.

## 2. What already exists (Phase 1, done)
- `backend/sim_pico.py`: a fake Pico. It sends `hello` (with a random `boot_id`), `state` messages plus a
  heartbeat, human debug lines, and the `validation_requested` event. It accepts `validation_result` and plays
  a scripted 9-piece game in a loop. Its timings, its column order and its Confirm / Start Over rules are
  GUESSES (the Project 4 PDF has not been provided). Distances are always `null`.
- `backend/state.py`: `MachineStore`, which keeps the latest state.
  - Malformed lines are dropped and counted; lines from an old `boot_id` are dropped.
  - "Disconnected" after 3 s with no `state`.
  - One validation at a time: a second request is queued (latest wins); duplicate or already-answered ids
    are ignored.
  - `snapshot(now)` returns everything the browser needs: `source` ("sim"/"pico"), `link`, `connected`,
    `last_state_age_s`, `boot_id`, `hello`, `state` (the raw Pico state message), `phase_text`,
    `validation` (`busy_request`, `queued_request`, `last` = {request_id, result, reason, sent}),
    `stats` (`malformed`, `last_malformed`, `stale`), `debug_lines`, `events`.
- `backend/pico_bridge.py`: `PicoBridge` reads lines from a "transport" (`SerialTransport` for the real Pico
  or `SimPico`) in a worker thread. If the link fails it reconnects every 1 s.
  - It calls `validator(request_id) -> {"result": "valid"|"invalid"|"error", "reason": str}`.
  - It enforces a 10 s deadline (the Pico gives up after 15 s). A crash or timeout gives `error`.
  - It sends `validation_result` with the same `request_id`.
  - The current default validator is `no_vision_validator`. It ALWAYS answers `error` ("vision not connected
    yet"), so the simulated game ends in CAMERA_ERROR. That is correct until Phase 4.
- `backend/app.py`: `create_app(open_transport, source, validator=...)`.
  - Routes: `GET /api/state` and `WS /ws`. `/ws` sends the full snapshot at once on connect, then on every
    change. Anything a browser sends is ignored.
  - Run it with `python -m backend.app` (simulator) or `python -m backend.app --port COM5` (real Pico).
  - Options: `--sim-speed`, `--sim-garbage N`, `--host`, `--http-port` (default 8000).
- `tests/`: 28 pytest tests (state, simulator, bridge, app). `pytest.ini` sets `pythonpath = .`.
- `vision/camera_test.py`: camera test. It worked on Youssef's laptop (640x480, `--warmup 30`). It has NOT
  been tried on my laptop's camera. Test it before Phase 3.
- Status: the 28 tests passed when Youssef's AI ran them on his laptop. In the phase table that is PARTIAL,
  not PASS.

## 3. How we work (mandatory)
Do ONE phase at a time. After each phase:
1. run `python -m pytest` and show me the real output (pass count)
2. update the phase table in `CLAUDE.md` with evidence only:
   - PASS / FAIL / PARTIAL / NOT VERIFIED
   - a test you ran yourself = PARTIAL until I paste my own output
   - something that needs hardware (camera, Pico) is NOT VERIFIED until I paste real output from that hardware
3. append one line to `docs/PROMPT_LOG.md` with the date, the prompt (summarised) and the files changed.
   The course requires us to list every prompt in the report.
4. `git add` + `git commit` with a clear message
5. STOP. Tell me exactly what to run, which URL to open and what I should see. Do not start the next phase
   until I write "next".

Keep the layout small: `backend/` (app.py, pico_bridge.py, state.py, sim_pico.py),
`vision/` (camera.py, calibration.py, image_validator.py, reference/, test_images/),
`frontend/` (index.html, styles.css, app.js), `tests/`, `docs/`, `README.md`.
Do not add frameworks that need a build step (no React, no npm). Plain HTML/CSS/JS served by FastAPI is enough.
No paid or cloud services. Everything runs offline on the laptop.

## 4. Hard rules (never break these)
- **Never fake vision.** Never answer `valid` because the counters are 3,3,3, because of randomness, or as
  a default.
  - Validation must process a REAL camera frame against the reference picture.
  - If the camera or the board is not found, or the match is uncertain, the answer is `error`, never `valid`.
- Never say something passes or runs unless I pasted the evidence. Never claim code runs on the Pico or on
  a camera if it only ran on a PC without one.
- Never invent physical dimensions, the access code or thresholds. Thresholds come from our real test photos.
  If a number is missing, ask me.
- The access code is configurable (environment variable or a config file that is NOT committed to git). It
  must never be hard-coded in the frontend files.
- One validation at a time. Ignore results for old request ids or a previous `boot_id`. Handle camera
  failures, serial failures, malformed lines and disconnects without crashing.
- Do not edit Pair A or Pair B firmware. Do not change the protocol on your own. If something needs a
  protocol change, write it in `docs/COMMUNICATION_PROTOCOL.md` as a question for Pair B.
- Course rule: C/C++ only unless the TA approves otherwise. TA approval for Python/OpenCV + a web UI is
  still PENDING. Do not remove that note anywhere.
- The Project 4 PDF (pages 10-12) has not been provided. Any rule about when Start, Confirm or Start Over is
  enabled is a guess. Mark it **UNCONFIRMED** in the code and in the docs.
- Keep the existing 28 tests passing. Add tests for every new feature.

## 5. The remaining phases

### PHASE 2 - Web pages (`frontend/`, served by the FastAPI app)
- Serve `frontend/` from FastAPI (for example `StaticFiles`) at http://127.0.0.1:8000/.
- **Access code page.**
  - The code comes from an environment variable (for example `PAIRC_ACCESS_CODE`) or from a local config
    file listed in `.gitignore`.
  - The check happens ON THE SERVER, for example `POST /api/login`, which returns a session cookie or token.
    The code must never appear in HTML/JS, and wrong codes must be refused.
  - If no code is configured, the page clearly says "access code not configured" and explains how to set it.
    Do NOT ship a default code, and do not invent one: the team chooses it.
  - Show me how to set it in PowerShell: `$env:PAIRC_ACCESS_CODE = "..."` before `python -m backend.app`.
- **Welcome + Start page** after login. What Start does is UNCONFIRMED. Assumption from protocol question 6.3:
  Start only opens the dashboard in the browser; it sends nothing to the Pico, and the physical buttons work
  regardless. Mark this UNCONFIRMED in a code comment and in the docs.
- **Live dashboard** (WebSocket `/ws`):
  - selected column; counters per column (3 columns, max 3 each); total out of 9
  - `phase_text` and the raw phase
  - flags for the buttons (`col_enabled`, `drop_enabled`, `confirm_enabled`, `start_over_enabled`), shown as
    read-only indicators. They are NOT clickable buttons that control anything.
  - `message`, `error`, `blocked`; motion info (moving / aligned / fault; distance shown as "--" when `null`)
  - a connection status (connected / disconnected after 3 s / link text)
  - a small debug panel (malformed counter, debug lines, events)
  - reconnect automatically if the WebSocket drops
- **A big, always-visible LIVE / SIMULATED badge** taken from `snapshot.source` ("pico" = LIVE, "sim" =
  SIMULATED). When disconnected, the page shows that clearly; it does not keep showing the old values as if
  they were live.
- **Result view:**
  - VALIDATING: "Validating image..."
  - `valid` / WIN: "You Win!"
  - `invalid`: which cells are wrong, once Phase 3 provides that
  - `error`: show the reason
  - Drive it from the Pico `phase` and `validation.last`.
- Pages must still be correct after a refresh. They must never cache or invent machine state.
- Tests:
  - login accepts the configured code, refuses a wrong one, and refuses everything when none is configured
  - the static pages are served
  - the access code does not appear in any file under `frontend/`
- Tell me how to run it, which URL to open, and what each page should show.

### PHASE 3 - Image validation (real OpenCV, never fake)
- First check whether `vision/reference/` (the reference picture) and `vision/test_images/` (my board
  photos) contain files. If they are empty, STOP and give me an exact photo checklist with file names and
  folders. It must include:
  - the reference picture
  - the correct finished board (several, under normal light)
  - one wrong piece; two swapped pieces; a rotated piece if that is possible
  - bad or dim lighting; glare
  - an empty board; no board in view
  - a partly covered board
  Say how to place the laptop camera (fixed position, same distance every time), and ask Pair B for the real
  board and piece geometry. Do not guess sizes.
- Board detection: ask me which markers we will use before choosing them. Options are four printed corner
  markers (for example ArUco from `cv2.aruco`) or the board's outline. Then give me a printable marker sheet
  if needed.
- Pipeline in `vision/image_validator.py`:
  1. capture a frame (`vision/camera.py`; camera index and warm-up are configurable; a missing camera gives
     `error`)
  2. find the board corners
  3. perspective-warp to a fixed square
  4. cut it into a 3x3 grid
  5. compare each cell with the matching reference tile (for example normalised grayscale correlation and/or
     a colour-histogram distance; pick something simple and explainable)
  6. decide:
     - `valid`: every cell clearly matches
     - `invalid`: list the cells (1-9, row by row) that are wrong
     - `error`: board not found, too dark or blurry, or any cell score inside an "uncertain" band
- Thresholds live in ONE config file and come from our photos. Write `vision/score_test_images.py`. It prints
  a table with the score of every cell for every test image, so we can choose the thresholds TOGETHER. Do not
  pick thresholds before I have run it and pasted the output.
- pytest tests that use the real photos in `vision/test_images/`: valid board gives `valid`; wrong piece
  gives `invalid` with the right cell numbers; swapped pieces give `invalid`; no board / empty board gives
  `error`. If the photos are missing, the tests SKIP (`pytest.skip`) with a clear message. They must never
  pass by default.

### PHASE 4 - Connect vision to the backend
- Replace `no_vision_validator` with the real validator in `backend/app.py`. Use the existing `validator=`
  argument of `create_app` and `PicoBridge`; do not rewrite the bridge.
- On `validation_requested`:
  1. capture a FRESH frame (not an old cached one) and run the validator
  2. send `validation_result` with the same `request_id` (the bridge already does this)
  3. push the result with its reason and the wrong cells to the dashboard
  4. save the frame and the result (JSON with time, boot_id, request_id, result, scores) in `logs/`
     (already in `.gitignore`)
- A camera failure, a validator crash or more than 10 s gives `error`. Keep the one-at-a-time and stale-id
  rules.
- Add a backend option to choose the camera index.
- Tests use a fake camera that returns test photos from disk. That is allowed ONLY in tests, and those photos
  must be real board photos.
- Then let me run the full simulated game in the browser. With the real board under the camera, the result
  must come from the real picture.

### PHASE 5 - Real Pico over USB serial
- `--port COMx` already exists. Add a clear connection status message, for example "Opening COM5...",
  "Connected, waiting for hello", "No data for 3 s", "COM5 busy - close the VS Code Serial Monitor".
- Add a helper that lists the available COM ports (`python -m serial.tools.list_ports` or a small script).
- Remind me to close the VS Code Serial Monitor first. Only one program can open the COM port.
- This phase depends on Pair B implementing the protocol (`hello` with `boot_id`, `state` + heartbeat,
  `validation_requested`, reading `validation_result`). Do not edit their firmware. If their messages differ
  from the protocol, write the differences down and ask me, instead of silently changing our side.
- Do not mark anything as working until I paste real output from the real Pico.

### PHASE 6 - Finish
- `README.md`: one page of run instructions (setup, access code, simulator run, real Pico run, camera
  choice, tests).
- A demo checklist for a full 9-piece game with all pairs, step by step, with what the dashboard must show
  at each step.
- A list of known limitations. At least:
  - the protocol is not agreed yet
  - the Confirm / Start Over / Start rules are UNCONFIRMED until we see the Project 4 PDF
  - TA approval is pending
  - camera placement and lighting
  - the thresholds come from our photos only
- A clean `docs/PROMPT_LOG.md` I can paste into the report.
- A final update of the phase table in `CLAUDE.md`, with evidence only.

## 6. Open items you must not decide alone (ask me)
- TA approval (Python/OpenCV, a laptop-hosted page, the built-in camera)
- the Project 4 PDF rules (Start, Confirm, Start Over)
- Pico 2 or Pico 2 W
- the reference picture, the nine pieces and the printed test sheet
- the real board and piece geometry from Pair B
- the camera placement test
- protocol sign-off by Pairs A and B
- the access code value
- the thresholds

Start with step 0 now. Then do PHASE 2 and stop at its checkpoint.
