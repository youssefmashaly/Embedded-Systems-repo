# Demo checklist - full 9-piece game with all pairs

What the dashboard must show at each step. Machine behaviour after Confirm / Start Over is UNCONFIRMED
until we have the Project 4 PDF; tick what really happens and write down any difference.

## A. Before the demo (day before)
- [ ] `python -m pytest`: all passed (photo tests passed too, not skipped)
- [ ] Access code chosen by the team and known by the presenters (not written in any committed file)
- [ ] Board in its demo place (no marker stickers: that idea is dropped)
- [ ] Laptop on its tape marks; server NOT running: `python vision\take_photo.py demo_check` shows all 9 cards
- [ ] Server running: the "Live camera" card says CORRECT with the correct puzzle and NOT CORRECT after swapping two cards
- [ ] `verified` is true in `vision_config.json` (only after the real-photo checks), otherwise every check answers error
- [ ] Pair B firmware speaks the protocol (`hello`, `state`, `validation_requested`, reads `validation_result`)

## B. Start-up
| # | Do | Dashboard must show |
|---|----|---------------------|
| 1 | Plug in the Pico, close VS Code Serial Monitor, `python -m serial.tools.list_ports` | (terminal) the Pico's COM port |
| 2 | `$env:PAIRC_ACCESS_CODE = "..."` then `python -m backend.app --port COMx` | (terminal) "Vision ON", "Access code is configured" |
| 3 | Open http://127.0.0.1:8000/ | Access code page, GREEN badge "LIVE · real Pico" |
| 4 | Type a wrong code | "Wrong access code" |
| 5 | Type the right code, then Start | Dashboard; Connection: controller connected, link open, a boot id |
| 6 | Look at the machine | Phase "Idle", counts 0 / 0 / 0, total 0 / 9 |

## C. The game (web controls primary; physical buttons backup)
| # | Do (on the machine) | Dashboard must show |
|---|---------------------|---------------------|
| 7 | Press a column button | "Moving to Column N", Motion: moving yes, then "Ready to drop", aligned yes; selected column highlighted; distance in cm (or "--" if the sensor gives none) |
| 8 | Press Drop | "Dropping", then the column count +1, total +1 |
| 9 | Repeat until 3 / 3 / 3 | Columns full, total 9 / 9, "Nine pieces complete"; flags: column buttons not allowed |
| 10 | Refresh the browser in the middle | Same values come back at once; the machine does not change |
| 11 | Press Confirm | Blue "Validating image..." for a few seconds |
| 12a | Board is correct | Green "You Win!", Camera check: result valid |
| 12b | (second round) swap two pieces, Confirm | "Picture does not match", Wrong cells: the two swapped cells |
| 12c | (optional) cover the camera, Confirm | Red "Camera / validation error" with the reason |
| 13 | Press Start Over | "Resetting", counts back to 0 / 0 / 0 |

## D. Robustness (if time allows)
| # | Do | Dashboard must show |
|---|----|---------------------|
| 14 | Unplug the Pico USB | Within 3 s: red banner, values greyed out, badge "DISCONNECTED" |
| 15 | Plug it back | Reconnects by itself, live values again |
| 16 | Stop the backend (Ctrl+C), start it again | Banner while down; after restart the page asks for the code again |

After the demo: copy `logs\` (pictures + results) for the report.
