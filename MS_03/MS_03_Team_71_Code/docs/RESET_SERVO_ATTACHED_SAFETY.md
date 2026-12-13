# GP14 attached MG996R reset gate: startup and commissioning

The MG996R is permanently attached to the cardboard gate. The current `team71_final`
build drives GP14 as SIO LOW, with PWM **OFF**, from the first application instruction.
GP15 DROP PWM remains on slice 7 channel B at 50 Hz. `rservo status` reports `GP14 PWM=OFF`.
Neither HOMING, IDLE, USB connection, FreeRTOS startup, `rservo test`, Start Over, nor a
camera result may produce a reset pulse in the current build. The guarded, explicit
`rservo cal start 1150` probe **can** produce a pulse; never send it until the
mechanical precautions below are complete. `rservo off` forces GP14 back to LOW/PWM OFF
and aborts any reset calibration.

**Measured reference:** 1150 us is CLOSED on this attached gate. Lower pulse widths
move it DOWN; 1000 us opens it about 20 degrees, and 700 us produced additional DOWN
movement. The 600 us endpoint has NOT been tested. These observations do not establish a
90-degree OPEN pulse. The configured OPEN value remains an unverified placeholder, and
automatic Reset remains disabled. The firmware does not convert pulse width to angle.

**Pulse-range evidence:** [TowerPro's MG996R product page](https://towerpro.com.tw/product/mg996R/)
does not specify a pulse-width minimum and warns that counterfeit/other variants exist.
The [Rotorama MG996R manual](https://www.rotorama.com/assets/docs/1df44e2667bda4fdad929e5e94711454/47748-1/mg996r-manual-en.pdf)
specifies 1000..2000 us for its product. Neither identifies the exact attached Team 71
unit or verifies a lower bound below 1000 us. This build explicitly enables a **RESET-only
600..999 us EXPERIMENTAL bench probe** despite that lack of verification, at the team's
request. It is outside verified servo specifications and may hit an internal or gate stop.
The flag is `RESET_SERVO_EXPERIMENTAL_600US_ENABLED=1` in `tuning.h`; automatic Reset remains
OFF and GP15 DROP keeps its independent 1000..2000 us range. A broader generic-servo
range is not evidence for this unit.

**This is a command safety measure, not a mechanical guarantee.** Before the application
starts, during BOOTSEL/reset, or when the Pico is unpowered, firmware cannot drive GP14.
Fit an approximately 10 kOhm external signal-to-GND pull-down at the servo input to define
that interval; verify it with a meter. Even with a definite LOW signal, an externally
powered servo may twitch, seek an internal failsafe position, or be back-driven by the
gate. A servo with wrong wiring, a damaged control board, an unstable 5 V supply, or a
continuous-rotation variant may behave differently. Firmware cannot guarantee the gate
stays closed. Keep servo power physically disconnected until the linkage is made safe.

## Safe order with the permanently attached gate

1. Servo 5 V and motor 12 V supplies OFF; motor cutoff open. Inspect wiring, common GND,
   supply polarity and rating, GP14 signal, and gate clearance. Support or latch the gate
   mechanically. Do not connect 5 V to a gate that can jam against the UP stop.
2. Boot the Pico on USB only. Send `rservo status`, `rservo off`, `rservo status`. Require
   `GP14 PWM=OFF`, `SIO=LOW`, no reset calibration, and no motor activity. Check GP14 LOW
   with a meter or scope. This tests the firmware output, not the powered servo.
3. Verify the gate is physically CLOSED at the observed reference, with its travel clear.
   With servo 5 V **OFF**, send `rservo cal start 1150` and then `rservo status`; require
   GP14 PWM ACTIVE at 1150 us before applying servo power. This is an explicit command,
   never a startup action. Keep a physical servo-power cutoff in hand and use a suitable
   current-limited supply. Apply 5 V only under direct observation. **If the gate jumps,
   buzzes continuously, strains, or stalls, cut servo 5 V power immediately.** Sending
   `rservo off` does not guarantee the attached powered servo will hold position.
4. If stable at CLOSED, send `rservo step -50` once; observe a small DOWN movement.
   Send `rservo status` to inspect the actual pulse (1100 us expected), then
   `rservo step +50` once to return to 1150 us CLOSED. Stop if either movement is wrong.
   Power the servo OFF before sending `rservo off` or touching the gate. The earlier
   1500 us UP-stall pulse remains refused. Never sweep automatically.
5. This bench build has `RESET_SERVO_ATTACHED_PROBE_ENABLED=1`,
   `RESET_SERVO_EXPERIMENTAL_600US_ENABLED=1`, and `RESET_SERVO_AUTOMATIC_ENABLED=0`.
   The first pulse is restricted to 1150 us. Only manually entered `rservo step -50` or
   `rservo step +50` commands are accepted, with at least 500 ms between accepted pulses;
   faster requests are rejected. **Do not paste a batch of steps or use an automated
   sender.** Inspect the gate, servo sound, supply current and clearance after
   every step, especially below 1000 us. Stop before any mechanical stop or stall; do not
   treat 600 us as a target. A step from 600 to 550 us, or from 1150 to 1200 us, is
   refused. Do not extrapolate a
   pulse from the observed 20-degree result.
6. If the unit is positional, verify CLOSED and DOWN/OPEN pulse widths and an approximately
   90-degree path without strain under load. Enter these independently in `tuning.h`.
   Only then set `RESET_SERVO_POSITIONAL_VERIFIED=1`,
   `RESET_SERVO_DOWN_TRAVEL_VERIFIED=1`, `RESET_SERVO_ENDPOINTS_VERIFIED=1`, and
   `RESET_SERVO_AUTOMATIC_ENABLED=1`, rebuild, and test an empty Reset with the power
   cutoff ready. Automatic Reset uses OPEN -> 3-second HOLD -> CLOSED. The firmware has
   no angle sensor; the 90-degree result is a visual mechanical verification.

If the servo is continuous rotation, do not enable `RESET_SERVO_AUTOMATIC_ENABLED`.
Timed rotation cannot guarantee a 90-degree position or a closed gate. Replace it with a
positional servo or add suitable angle/limit feedback and redesign the control logic.
