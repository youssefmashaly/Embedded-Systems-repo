# Known limitations (Pair C, 2026-11-21)

1. **Protocol not agreed.** `docs/COMMUNICATION_PROTOCOL.md` v0.1 is our proposal; Pair B has not confirmed it.
   The real Pico link (`--port COMx`) has never run against real firmware.
2. **Start / Confirm / Start Over rules are UNCONFIRMED.** The Project 4 PDF (pages 10-12) was not provided.
   Start only opens the dashboard and sends nothing to the Pico (our assumption). The simulator's rules for
   Confirm and Start Over, and what happens after "invalid", are guesses.
3. **TA approval pending.** The course allows C/C++ only unless the TA approves otherwise. Python, OpenCV and a
   laptop-hosted web page are waiting for that approval.
4. **Camera placement and lighting.** All 9 cards must be inside the picture and not much smaller or bigger than on
   the reference photo. Reflections are tolerated, but a large nearly white reflection that covers a card hides it:
   the answer is then `error`. Measured limits (computer-made pictures): `docs/TOLERANCES.md`.
5. **Not verified.** The thresholds were chosen on computer-made pictures and checked on a few real photos of one
   machine in one room. `verified` is false, so every live check answers `error` to the Pico.
6. **Markers dropped.** The 4-sticker idea is not used; its code is kept but switched off.
7. **What counts as the right card.** Cards are recognised by their drawing, less by colour. An older print of the
   same card in the right cell counts as right. A blank card that is overexposed to pure white cannot be told from
   glare: `error`, not `invalid`.
8. **Timing.** One picture takes about 0.25 s to check on Youssef's laptop when it is not busy (about 4 per second),
   much longer when other programs use the processor. The answer must come within 10 s (the Pico gives up after 15 s).
   The server keeps the camera open, so no other program can use it at the same time.
9. **Access code.** One shared code, kept in memory sessions; a server restart logs everyone out. The page is served
   on 127.0.0.1 only (the laptop itself). No HTTPS.
10. **Distances.** `distance_cm` / `target_cm` come only from Pair A/B; the simulator always sends none ("--").
