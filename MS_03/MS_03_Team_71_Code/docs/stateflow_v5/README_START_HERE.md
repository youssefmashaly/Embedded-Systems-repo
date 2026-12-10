# Team 71 — MS3 Stateflow V5 (firmware-aligned)

## What this package is
A fresh Stateflow generation + validation workflow, plus visual previews and a contract mapping based on the actual MS3 `fsm.c`, `fsm.h`, `supervisor_logic.c`, `rtos_msgs.h`, and `STATEFLOW_CROSSCHECK.md` supplied in `ahmeds_package.zip` on 2026-12-09. See `FIRMWARE_MAPPING_AND_VIVA.md` for details.

V5 is **not** a native, already-validated `.slx` or executable Pico firmware. It is a MATLAB generator that creates a native `.slx` **in your own MATLAB environment**. The code has been statically inspected here, but MATLAB/Stateflow isn't installed in the working environment. A successful Simulink update alone is still not a behavior simulation or hardware test.

## Two commands, in a NEW MATLAB Online folder

1. Make a fresh folder `Team71_Stateflow_V5` in MATLAB Drive.
2. Upload `Team71_MS03_Build_V5.m` and `Team71_MS03_Validate_V5.m` into it.
3. Make that folder the MATLAB Current Folder.
4. Run these one at a time in the Command Window:

```matlab
Team71_MS03_Build_V5
Team71_MS03_Validate_V5
```

- Command 1 saves `MS_03_Team_71_Diagram_V5.slx` **beside the script**.
- Command 2 **first backs it up**, checks all states/default arrows, runs Simulink `update`, then saves on success.
- V4 is **not** read, changed or deleted. Never run the builder twice in the same folder without first moving the existing `.slx`; the builder refuses to overwrite it.
- If you get a red error, copy the first message + line number. The generator has **not** been run in MATLAB here.
- `Ctrl+D` is an optional model update check only; it is not a runtime demonstration.

## Navigate the model

- Open `GameSupervisor` top level: `HOMING`, `PLAYING`, `VALIDATION`, `RESET_CYCLE`, `FAULT`.
- Double-click `PLAYING` to see `IDLE`, `MOVING`, `READY`, `DROP_CYCLE`.
- Double-click `DROP_CYCLE` to see `DROP_OPENING`, `DROP_HOLDING`, `DROP_CLOSING`.
- Double-click `VALIDATION` to see `FULL`, `VALIDATING`, `WIN`, `CAMERA_ERROR`.
- Double-click `RESET_CYCLE` to see the three reset gate stages.

The top-level states `PLAYING`, `VALIDATION`, `RESET_CYCLE` and the nested `DROP_CYCLE` are **visual organization containers**; they are NOT additional firmware FSM enum states. The 15 actual firmware states all appear.

## Improvements over V4

- Starts at `HOMING` and waits for valid motor position; no fictitious `ROUTE_START`.
- Fault flow: first Start Over in FAULT requests motor fault clear (task decides when safe); a later Start Over after clearance initiates **reset**, clearing counters only once gate closes.
- Camera INVALID / accepted request triggers reset+loss sound; ERROR/TIMEOUT becomes silent `CAMERA_ERROR` and allows retry.
- Drop hold uses **Stateflow internal** `after(5,sec)`; reset hold uses `after(3,sec)`, corresponding to the firmware's own timer branches. 
- Event codes 5/15 are retired and 7 is reserved. `event_code` is an **explanatory adapter**: the real firmware uses typed RTOS queues, not a numeric code input.
- Reset completion returns to IDLE (through PLAYING) if homed, otherwise HOMING.
- Start Over during PLAYING is **not enabled** in the diagram, consistent with current firmware's configured restriction.

## Physical and software caveats

- No way to verify servo gates physically reach a target without additional sensing; their completion events are based on travel-time estimates.
- The 3,000 ms reset hold is **not physically validated**.
- The chart cannot substitute for FreeRTOS implementation, camera service, or motor safety.
- Confirm whether the **original Project 4 requirements** allow/reset Start Over in additional states before final submission.
- Camera responses must be matched by request and session IDs in firmware **before** generating a semantic `event_code`.
- Reconcile the finished `.slx` against the **exact commit** submitted by Youssef; do not assume a later firmware update still matches this draft.

## Final submission rename (only after real validation)

Use MATLAB **Save As** to save the checked model as `MS_03_Team_71_Diagram.slx`. Put the `.slx` under your team's required `MS_03` deliverables. Reopen the saved file and rerun the update check. Keep V4/V5 and the generated backup untouched for recovery.
