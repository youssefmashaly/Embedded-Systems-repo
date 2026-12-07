# Known limitations (Pair C, 2026-11-21)

1. **Protocol not agreed.** `docs/COMMUNICATION_PROTOCOL.md` v0.1 is our proposal; Pair B has not confirmed it.
   The real Pico link (`--port COMx`) has never run against real firmware.
2. **Start / Confirm / Start Over rules are UNCONFIRMED.** The Project 4 PDF (pages 10-12) was not provided.
   Start only opens the dashboard and sends nothing to the Pico (our assumption). The simulator's rules for
   Confirm and Start Over, and what happens after "invalid", are guesses.
3. **TA approval pending.** The course allows C/C++ only unless the TA approves otherwise. Python, OpenCV and a
   laptop-hosted web page are waiting for that approval.
4. **Camera placement and lighting.** The check assumes the laptop stays on its tape marks, the whole board is
   in view, and the four markers are visible. Moving the laptop, covering a marker, strong glare or a dark room
   give `error`. The built-in camera has fixed focus and 640x480 resolution.
5. **Thresholds come from our photos only.** They will be chosen from our own test photos, one board, one room.
   Other light, another camera or another print of the picture may need new photos and new thresholds.
   Until they are chosen, every check answers `error`.
6. **Marker placement.** The code takes the markers' inner corners as the picture's corners. If the markers are
   glued with a gap, the cells are cut in the wrong place.
7. **Simple comparison.** Each cell is compared with the same reference cell (grayscale normalised correlation).
   Two pieces that look almost the same in grayscale may not be told apart. A piece rotated by 180 degrees is
   only caught if its pattern is not symmetric.
8. **Timing.** The camera check must finish within 10 s (the Pico gives up after 15 s). If the camera hangs, the
   answer is `error`, and the camera may still be busy for the next request.
9. **Access code.** One shared code, kept in memory sessions; a server restart logs everyone out. The page is served
   on 127.0.0.1 only (the laptop itself). No HTTPS.
10. **Distances.** `distance_cm` / `target_cm` come only from Pair A/B; the simulator always sends none ("--").
