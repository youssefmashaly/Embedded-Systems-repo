# Gate servo direction and endpoint calibration (Pico W, USB serial)

**Attached RESET servo correction:** The MG996R cannot be detached. Its GP14 PWM now
boots OFF with output LOW. Do **not** follow the MG996R uncoupled sequence below on the
attached gate. Use [RESET_SERVO_ATTACHED_SAFETY.md](RESET_SERVO_ATTACHED_SAFETY.md).
`rservo cal start` without an explicit first pulse is refused. The attached probe is
enabled in this build, while automatic Reset remains disabled. The DROP/SG90 instructions below still apply when its
horn can be disconnected.

The SG90 DROP is on GP15 (PWM slice 7 B); the MG996R RESET is on GP14 (slice 7 A).
The shared timer is initialized once at 50 Hz. Each channel has an independent pulse width.
The firmware boots DROP at the physically observed **2000 us CLOSED** pulse. Its persisted
**1000 us OPEN** pulse moves the upside-down SG90 LEFT. RESET boots PWM OFF/SIO LOW and
remains uncalibrated, so game movement and automatic Reset remain blocked by existing
interlocks. The measured endpoints do not establish an exact 90-degree angle or prove that
the full powered cycle is free of strain. RESET is calibrated separately.

## Before powering either servo

1. Motor 12 V supply OFF and independent motor cutoff open. Servo supply OFF. The RESET horn
   is permanently attached; keep GP14 unpowered and follow its separate safety runbook.
   Inspect the DROP linkage and clear its travel. Ensure GP14 and GP15 signal leads and common ground are correct.
2. Boot the new UF2 and open the Pico USB serial port at 115200 baud. Send `rtos`, `motion status`,
   `dservo status`, `rservo status`. Expect IDLE or HOMING, no pieces, motor stopped/duty 0,
   faults 0, DROP ready at 2000/1000 us, and RESET unarmed. If a condition differs, stop and resolve it.
3. With the drop gate clear of obstructions, power the SG90 from its separate regulated supply.
   GP15 already commands the verified 2000 us CLOSED pulse. Switch power off if it strains,
   buzzes continuously, or hits anything. Send `dservo test` only with no pieces and motor
   power OFF; it commands 1000 us OPEN, holds for 5 seconds, then commands 2000 us CLOSED.

## SG90: optional small-step recalibration after linkage changes

The measured endpoints are already stored in `tuning.h`; routine use needs no manual
recalibration. To investigate a changed linkage, `dservo cal start` begins at **2000 us
CLOSED** rather than 1500 us. The following small-step sequence is for an **uncoupled** horn:

```text
dservo status
dservo cal start
dservo mark closed
dservo step -50
dservo status
dservo step +50
dservo status
```

The first step tests one 50 us move toward the measured OPEN endpoint and the second
returns to CLOSED. At 2000 us the upper bound refuses `+50`; do not extend the range.
If the linkage changes, inspect clearance after every step and never force a stop. At the
visually chosen LEFT position send `dservo mark open`, then step back in 50 us increments
until `dservo status` shows the marked CLOSED pulse (initially 2000 us). Send
`dservo cal finish`. It refuses if either
mark is missing or the shaft command is not back at CLOSED. `dservo test` then runs the
marked OPEN pulse, the 5-second hold, and the marked CLOSED pulse **with the horn still
disconnected**. `dservo status` shows current and draft pulses and whether the gate is ARMED.

## MG996R: attached-gate procedure

The RESET horn is permanently attached. CLOSED is physically observed at 1150 us; lower
pulses move the gate DOWN. Follow [RESET_SERVO_ATTACHED_SAFETY.md](RESET_SERVO_ATTACHED_SAFETY.md)
for the guarded 50 us probe. The standard 1000 us lower limit opened the gate only about
20 degrees. The team physically observed DOWN movement at 700 us; its exact angle was not
established. The current build explicitly opts into a RESET-only 600..999 us **experimental
bench range outside verified servo specifications**. Automatic Reset remains disabled.
Do not use the historical uncoupled or 1500 us center procedures.

## Loaded verification and persistence

After each uncoupled test succeeds, switch servo power OFF, attach the horn with the gate
at its mechanically closed position, then repeat controlled tests with a hand on the servo
power switch. Stop immediately if an endpoint strains or buzzes. Measure the final CLOSED
and OPEN pulse widths and verify the SG90 opens LEFT approximately 90 degrees, the MG996R
opens in its own intended direction, and both gates return fully closed. Gate position is
still a travel-time estimate; there is no servo position sensor.

The SG90 DROP endpoints (2000 us CLOSED, 1000 us OPEN LEFT) are already persisted in
`tuning.h`. RESET's 1150 us CLOSED reference is also persisted, while its OPEN endpoint
and automatic Reset remain unverified and disabled. Any RAM calibration marks are lost on
reboot. Only after a loaded, strain-free DOWN/OPEN endpoint and full return cycle are
physically verified should the RESET OPEN value and verification flags be changed and the
firmware rebuilt. The normal FSM holds Drop OPEN for 5000 ms and Reset OPEN for 3000 ms.
