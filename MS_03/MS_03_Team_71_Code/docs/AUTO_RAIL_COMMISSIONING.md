# Team 71 single-far-limit rail commissioning

The installed mode is `RAIL_LIMIT_CONFIGURATION=RAIL_SINGLE_FAR_LIMIT`.
GP18 is the far-LEFT NC switch: COM to GND, NC to GP18, LOW released,
HIGH pressed or disconnected. GP20 is not installed or sampled. The optional
two-limit build requires a fitted GP20.

The supplied image records the operator's observed attached-carriage A/B
direction mapping. End protection, target reliability, near-range reliability
and coast verification remain 0. Full bidirectional rail and automatic DROP
remain blocked. `rail reference` does not set any physical verification flag.

## Operator-confirmed reference, one timed move

The LIVE website's **CONFIRM MANUAL HOME** button sends `rail manualhome`.
With motor 12 V OFF, place the carriage at the physical HOME mark, check GP18
LOW and the clear gate/rail path, then confirm. This records the operator's
statement only; `home_witnessed` remains false. No sonar HOME reading is
required for this action. Turn the manual sonar demo off and disarm reset PWM.

Check the rail/cutoff confirmation, restore 12 V with the cutoff in hand,
then click **AUTO MOVE C1** or **AUTO MOVE C2** once. A separate ARM click is
optional for this timed path. The reference expires after 60 seconds and is
consumed by the run. The timed plan uses the saved
GP17=0 LEFT cruise duty and speed, and the operator-confirmed reference:
HOME to C1 is nominally 0.60 cm; HOME to C2 is 7.60 cm. The effective speed
was measured from actual PWM-on time including the duty ramp, so the ramp is
not added a second time. The motor still ramps to the saved duty. The
planned run is bounded by 15 seconds motor-on and 17 seconds wall time. GP18,
STOP, faults, actuator interlocks and loss of the owning USB/Wi-Fi link stop
PWM. Sonar remains visible as advisory telemetry but neither starts nor ends
this timed run. The firmware reports `TIMED_DONE` and
`TIMED_RUN_COMPLETE_POSITION_UNVERIFIED`, never `ARRIVED`; no DROP or count
is authorized. Measure the actual final carriage location before any further
movement. A timed stop consumes the reference. With motor power off, the
operator may confirm the carriage at C1 or C2 using `rail manualc1` or
`rail manualc2` before another move. C1 to C2 uses nominal 7.00 cm and the
same measured LEFT profile. RIGHT travel requires an independent HOME-end
cutoff and its own measured RIGHT profile. C3 additionally requires verified
far-end stopping clearance. These conditions remain unset on the installed
machine. Full routes and automatic DROP are not enabled by timed completion.

With no HOME-end independent cutoff and an encoderless motor, elapsed time
cannot guarantee position. The GP18 switch protects the far LEFT end only;
the physical 12 V cutoff must remain accessible. If real speed or stopping
distance differs from the saved profile, stop the trial and investigate.

## Guided measured time calibration

The motor's 27 RPM describes its output shaft at rated conditions. It does not
establish carriage cm/s at a chosen PWM. Until a real speed record is captured
or loaded from flash, a move refuses with
`MEASURED_DIRECTION_SPEED_CALIBRATION_REQUIRED` and GP16 stays off.

In the protected central rail section (7 to 12 cm), with GP18 LOW, a clear
path, closed gates and the 12 V cutoff accessible, click **CALIBRATE MOTOR -
ARM CAPTURE** (`rail calibrate`). This command does not move the motor. Use the
existing A/GP17=0 hold-to-jog at a supervised 20 to 40 percent duty; release
after a clear displacement within the protected section. The Pico retains the
jog after release and evaluates it after three fresh settled echoes. The first
valid run becomes a cruise profile. A later valid lower-duty run adds an
approach profile. One valid LEFT cruise profile is enough to plan a supervised
C1/C2 move; its measured duty is also used near the target until an approach
profile exists. It never commands an unmeasured 15 percent approach duty.
Browser button release sends `jog release`, which stops only the jog and lets
the rail task finish capturing the settled record. The separate STOP MOTOR
control sends `jog stop` and also cancels an active rail session. A valid
record remains available after release; save it before flashing a new UF2.

Capture requires at least 300 ms actual motor-on time, full requested PWM,
at least 0.60 cm driven and settled travel in the expected direction, three
settled echoes with no more than 0.25 cm spread, plausible speed and bounded
coast. The 9.1 to 8.8 cm A result is only -0.3 cm and conflicts with the
expected sign, so it is rejected as too small to distinguish from sensor
noise. `auto_rail.calibration_reason` gives the exact decision. Repeat runs
to assess speed and coast repeatability; one capture does not prove it.

Review the measured duty, cm/s and coast. With motor off and no fault, click
**SAVE MEASURED CALIBRATION** (`rail calsave`). The motor task writes a
CRC-checked record to a dedicated third flash sector. It rejects a record
from a different target or GP17 direction configuration on boot. New captures
are unsaved until explicitly saved; a full flash erase removes them.
Saving a stopped record does not require the normal game to be ready or a
fresh sonar echo. PWM must be zero, the jog settled, GP18 LOW, the motor bench
disarmed, no fault latched and no actuator cycle active. `calibration_reason`
reports the specific failed guard or flash/readback failure.
For each move the Pico plans PWM-on time from target minus real starting echo,
the measured cruise speed and, when available, a lower-duty approach profile
and its measured coast. With one profile the same measured duty is used throughout.
If a saved lower-duty approach profile makes the three-centimeter approach
plan exceed the bounded motor-on watchdog in the supervised LEFT-only
C1/C2 mode, the Pico plans and commands the saved LEFT cruise profile for the
whole move instead. It uses that profile's measured coast, reserves time for
the duty ramp, and still stops early on fresh sonar and verifies arrival after
PWM is off. It never substitutes the nominal 15 percent approach setting.
The rail status and website show cruise, approach, ramp and watchdog times.
It still checks live sonar, GP18, link, direction, progress and bounds while
driving. It stops at the earlier of the planned PWM-on time or a fresh sonar
approach/stop witness. The supervised LEFT-only C1/C2 motor-on watchdog is
15 seconds with a 17-second wall deadline for settling; other routes retain
their 9-second motor-on and 10-second wall deadlines. A plan beyond its
applicable watchdog is refused. The backend terminal-result deadline for
C1/C2 is 20 seconds, so it cannot cancel an otherwise valid 10-second run.
After PWM-off settling it reports ARRIVED only after three fresh agreeing
in-band echoes. A timer expiry outside the band is
`POSITION_UNVERIFIED...`, blocks DROP and latches a fault. The website labels
the actual sonar and approximate time-integrated estimate separately.

## Supervised LEFT-only C1/C2 attempt on installed hardware

With the motor supply OFF, confirm GP18 reads LOW released and HIGH when
pressed or unplugged. Place the carriage at HOME, verify fresh sonar within
2.00–2.30 cm, and use VERIFY HOME. Keep the manual 12 V cutoff in hand and
the rail clear. On the website, check the rail confirmation and click ARM
RAIL TEST, then AUTO MOVE C1. This commands GP17=0 (physical LEFT, increasing
sonar distance) with bounded calibrated PWM and time-assisted planning;
three agreeing stopped real echoes are required for ARRIVED.
AUTO MOVE C2 selects 9.90 cm directly and passes C1 without a C1 stop. The
dashboard retains the Pico move ID, starting/final echo, maximum actual PWM,
motor-on time and first terminal cause. A later STOP command does not erase
that cause. `SENSOR_PAUSE` means PWM is already zero after a bad echo; two
fresh valid echoes are needed to resume after the direction-change pause,
otherwise the 250 ms sensor-loss deadline faults.
If C1 overshoots, the controller stops and faults instead of reversing toward
the unprotected HOME end. If it arrives, AUTO MOVE C2 may be clicked without
another arm. C3, RIGHT return, sequences and integrated DROP are refused
in this limited session. This is a supervised positioning trial, not proof of
repeatability or a fully protected autonomous rail. It requires a functioning
Pico, GP18 input and operator at the physical cutoff; it has no independent
automatic far-end power interrupt if the Pico itself fails.

The 0.60 cm HOME-to-C1 separation may be smaller than real coast and sonar
jitter. A failed C1 arrival is a measurement result; keep power off and
measure stopping distance before adjusting duty, target or tolerance.

## HOME witness, motor 12 V OFF

Manually place the carriage at HOME. Check GP18 LOW, PWM 0, no fault and fresh
sonar within 2.00–2.30 cm. Confirm the HOME checkbox and click VERIFY HOME (MOTOR OFF),
or type `rail reference`. The Pico observes nine new filtered echoes, requires
at least five inside 2.00–2.30 cm, and limits their spread to 0.30 cm.
Rejected short echoes remain visible in raw sonar diagnostics.
If near-range echoes are unstable or indistinguishable from C1, the witness
is refused. A fault or reboot requires a new witness. This is sonar-estimated,
never switch-confirmed HOME.

## Physical prerequisites

1. Install and physically test an independent HOME-side NC end switch wired
   to a latching 12 V motor-power cutoff or equivalent external interlock.
   GP20 wiring is optional in this mode. The cutoff must remove power even if
   the Pico or sonar fails; provide a manual recovery/reset procedure. Keep
   the accessible manual 12 V cutoff and a suitable physical rail stop.
2. Test GP18 pressed and unplugged: both must read HIGH and stop LEFTWARD PWM.
   Verify that the installed cutoff/driver permits a safe supervised RIGHT
   retreat. A broken GP18 wire cannot be distinguished from a press.
3. The attached carriage was observed moving LEFT for MOTOR A (GP17=0)
   and RIGHT for MOTOR B (GP17=1). Confirm the filtered sonar distance
   increases for A and decreases for B before marking the sonar sign verified.
4. Repeat HOME/C1/C2/C3 sonar samples with PWM off. HOME and C1 acceptance
   bands must remain separate. C3 must have clearance before GP18. Measure
   minimum effective duty and coast/stopping distance in both directions,
   including C3 and near HOME. Configure coast and verification flags from
   physical evidence, rebuild, then flash manually. Never set a flag merely
   to expose a website button.

## Controller

After full physical commissioning, `rail arm` permits one move for 10 seconds.
`rail c1`, `rail c2`, `rail c3`, `rail home`, `rail sequence` (C2-C3-C2),
and `rail full` (HOME-C1-C2-C3-C2-HOME) use fresh sonar feedback,
bounded PWM, approach speed, stopped stable arrival echoes and a watchdog.
`rail stop` requests PWM off. GP18 HIGH reports FAR_LIMIT_TRIGGERED and
never counts as C3 arrival.

`rail retreat` is never automatic. It requires an inspected far switch and
cutoff, a retained HOME witness, only the far-limit fault, healthy sonar and
operator authorization. It drives RIGHT only and stops at sonar HOME. The
fault stays latched. If GP18 may be disconnected, cut 12 V and repair it
before recovery. No software command substitutes for the physical cutoff.

`sub arm` uses the same physical rail interlocks as `rail arm`.
`sub c1`, `sub c2`, and `sub c3` request a real sonar-guided arrival followed
by the existing GP15 DROP cycle. `sub sequence` requests C2-C3-C2 with a
DROP after each arrival. `sub full` requests C1-C2-C3-C2-HOME from witnessed
HOME and drops only at columns. Each gate opens, holds five seconds, closes,
then advances its BENCH count, up to three per column. A move or gate
failure stops the route without increasing the count. `sub stop` cancels
motor output and requests GP15 closure. This is a command sequence, not
feedback that the gate physically reached its angle.

The existing manual sonar demo remains available. Both manual and integrated
subsystem modes use the Pico BENCH counts; neither changes game counters.
