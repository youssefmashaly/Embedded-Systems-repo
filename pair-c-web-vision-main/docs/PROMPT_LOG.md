# Prompt log (course AI policy) - Pair C, CSEN701 Team 71

All code in this repository was generated with an AI assistant (Claude) from the prompts below, then run and
checked by the team. "Check" rows are not prompts that generated code: they record the evidence the team
pasted (test output, camera output, browser checks).

| # | Date | Who | Prompt (summary) | Files |
|---|------|-----|------------------|-------|
| 1 | 2026-11-21 | Youssef | Architecture, protocol proposal v0.1 and a camera capture test | docs/COMMUNICATION_PROTOCOL.md, vision/camera_test.py |
| 2 | 2026-11-21 | Youssef | "PHASE 1 - Simulator + backend: sim_pico.py fake Pico (hello/boot_id, state + heartbeat, validation_requested, accepts validation_result, scripted 9-piece game); FastAPI backend reading serial or simulator, WebSocket full state, 3 s disconnect, stale request_id/boot_id ignored, one validation at a time, survives malformed lines and unplugging; pytest tests" | backend/state.py, sim_pico.py, pico_bridge.py, app.py, tests/test_*.py, pytest.ini |
| 3 | 2026-11-21 | Youssef | "Write a fully descriptive prompt for Mohamed's AI to finish Pair C from Phase 2" | docs/HANDOFF_PROMPT.md, CLAUDE.md |
| 4 | 2026-11-21 | Mohamed | "Read the handoff file" (step 0: set up on Mohamed's laptop) | .venv (not committed), CLAUDE.md |
| - | 2026-11-21 | Mohamed | Check: own pytest run 28 passed; camera_test 640x480 OK | CLAUDE.md |
| 5 | 2026-11-21 | Mohamed | "PHASE 2 - Web pages: serve frontend/ from FastAPI; access code from env var / local file checked on the server (POST /api/login, session cookie), no default code; Welcome + Start (UNCONFIRMED, sends nothing); live dashboard over /ws (columns, counters, phase, read-only flags, message/error/blocked, motion, connection, debug, auto-reconnect); LIVE/SIMULATED badge; result view; tests" | backend/app.py, frontend/index.html, app.js, styles.css, tests/test_web.py, tests/test_app.py, .gitignore, README.md |
| - | 2026-11-21 | Mohamed | Check: own pytest run 36 passed; all browser steps correct; "access code not configured" page seen | CLAUDE.md |
| 6 | 2026-11-21 | Mohamed | "PHASE 3 - check reference/test photos; if empty stop and give a photo checklist, camera placement, questions for Pair B, and ask which markers" | vision/camera.py, take_photo.py, reference/README.md, test_images/README.md, docs/PHASE3_PHOTOS.md, tests/test_camera.py |
| 7 | 2026-11-21 | Mohamed | "a" (choose four ArUco corner markers; make the printable sheet) | vision/make_markers.py, vision/markers/aruco_markers_A4.png, tests/test_markers.py |
| 8 | 2026-11-21 | Mohamed | "Do the next parts for now till I print it" (image check pipeline + score script, thresholds left empty) | vision/image_validator.py, score_test_images.py, vision_config.json, tests/test_image_validator.py, tests/test_real_photos.py |
| 9 | 2026-11-21 | Mohamed | "Continue working" (PHASE 4 - camera check connected to the backend, logs, wrong cells on the dashboard) | backend/app.py, pico_bridge.py, state.py, frontend/index.html, app.js, tests/test_vision_link.py |
| - | 2026-11-21 | Mohamed | Check: own pytest run 54 passed 2 skipped; real camera fired on validation_requested, error shown, logs written | CLAUDE.md |
| 10 | 2026-11-21 | Mohamed | "next" (PHASE 6 - README, demo checklist, limitations, clean prompt log) | README.md, docs/DEMO_CHECKLIST.md, docs/LIMITATIONS.md, docs/PROMPT_LOG.md, CLAUDE.md |
| 11 | 2026-11-21 | Youssef | "Read the handoff file and continue executing" (handoff 2, step 0: set up on Youssef's laptop; access code saved in git-ignored access_code.local.txt) | .venv + access_code.local.txt (not committed), CLAUDE.md, docs/HANDOFF_PROMPT_2.md |
| - | 2026-11-21 | Youssef | Check: own pytest run 54 passed 2 skipped; server started with simulator + vision, validation fired (reference picture missing) | CLAUDE.md |
| 12 | 2026-11-21 | Youssef | "proceed with B" (Phase 5 prep: clear connection messages - Opening, waiting for hello, No data for 3 s, COM busy / not found / unplugged - in terminal and dashboard, with tests) | backend/pico_bridge.py, backend/app.py, frontend/app.js, tests/test_link_messages.py, tests/test_bridge.py, README.md, CLAUDE.md |
| - | 2026-11-21 | Youssef | Check: own pytest run 63 passed 2 skipped; --port COM99 shows 'COM99 not found' | CLAUDE.md |
| 13 | 2026-11-21 | Youssef | "create a real life image of how it should look like and what exactly is the 3x3 box" (drawn example of marker placement; picture and machine are made up) | docs/marker_placement_example.png |
| 14 | 2026-11-21 | Youssef | "create me an image of what I am required to do ... final product look for pair C" (drawn example: machine front with markers, table layout, steps after the 9th piece, dashboard results) | docs/pair_c_final_setup_example.png |
| 15 | 2026-12-08 | Youssef | "use the /ui-ux-pro-max to enhance the web UI to the best u can" (web UI redesign: dark/light theme, progress ring, stepper, board with carriage pointer and wrong-cell marking, gates, a11y, local Figtree font) | frontend/index.html, frontend/styles.css, frontend/app.js, frontend/fonts/*, tests/test_frontend_static.py |
| 16 | 2026-12-08 | Youssef | "provide the new folder ... code must be ready for when I connect the parts ... detect the parts working" (--port auto USB detection, tools/check_hardware.py listen-only report, README hardware checklist) | backend/ports.py, backend/app.py, tools/check_hardware.py, tests/test_hardware_detect.py, README.md |
| 17 | 2026-12-09 | Youssef | "Read docs/Team71_MS3_Hardware_Readiness_Prompt.txt completely and follow it exactly, phases R1 to R5" (R3.4: Wi-Fi TCP listener for camera checks, one shared validator for USB + TCP, `--pico-listen HOST:PORT`) | backend/pico_listener.py, backend/app.py |
| 18 | 2026-12-09 | Youssef | same prompt, R3.4: check_hardware reports whether the TCP listener port can be opened (`--pico-listen`; NOT VERIFIED without it) | tools/check_hardware.py |
| 19 | 2026-12-09 | Youssef | same prompt, R3.4/R3.5: host tests for the listener (framing, oversize, malformed, stale boot, duplicate, one camera check for both channels, app wiring). Check: Claude ran pytest 88 passed 2 skipped | tests/test_pico_listener.py |
| 20 | 2026-12-09 | Youssef | same prompt, R3: document the optional Wi-Fi channel (protocol 1.1, README hardware step, CLAUDE.md decision note + phase row) | docs/COMMUNICATION_PROTOCOL.md, README.md, CLAUDE.md, docs/PROMPT_LOG.md |
