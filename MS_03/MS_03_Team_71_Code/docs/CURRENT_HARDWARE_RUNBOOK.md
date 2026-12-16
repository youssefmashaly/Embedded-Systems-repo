# Current MS3 hardware sequence: sonar feedback and single far limit

All four saved echo targets remain provisional: `MOTOR_SONAR_TARGETS_VERIFIED=0` blocks automatic motion even after the direction and end-protection flags are verified. HOME and C1 have the additional `MOTOR_SONAR_NEAR_TARGETS_VERIFIED=0` block. Change these compile-time flags only after the respective physical repeatability, reflector tracking, coast and end-protection checks.

**Servo correction:** Direct endpoint writes are refused. GP15 DROP boots at the physically observed CLOSED pulse of 2000 us; its OPEN pulse is 1000 us (LEFT).
GP14 RESET boots SIO LOW with PWM OFF because its horn is permanently attached.
Follow [RESET_SERVO_ATTACHED_SAFETY.md](RESET_SERVO_ATTACHED_SAFETY.md) before applying
reset-servo 5 V. Its measured CLOSED pulse is 1150 us; decreasing the pulse moves DOWN,
but 1000 us opened only about 20 degrees. This bench build explicitly enables RESET-only
550..999 us manual 50 us steps, **outside verified servo specifications**; the team observed
550 us DOWN travel, while the smooth return cycle remains to be witnessed. Commands above the 1150 us CLOSED reference are blocked. Automatic Reset
stays disabled. Follow [SERVO_CALIBRATION_RUNBOOK.md](SERVO_CALIBRATION_RUNBOOK.md) for
the disconnectable DROP horn.

This supersedes older timed-travel notes. No puzzle pieces until empty reset and recovery cycles pass. The stationary HC-SR04 must face a reflective target fixed to the carriage. GP27 is TRIG; GP26 is ECHO through the voltage divider. GP18 is at the physical far LEFT end: COM is GND, NC is the input, LOW released and HIGH pressed **or disconnected**. The installed rail mode has only GP18; GP20 is not read. GP17=0 drives LEFT and increases the sonar reading; GP17=1 drives RIGHT and decreases it. A physical HOME-side motor-power cutoff and a manual 12 V cutoff are required before powered HOME travel. The HOME protection need not use GP20. See [AUTO_RAIL_COMMISSIONING.md](AUTO_RAIL_COMMISSIONING.md).

1. **Power disconnected:** inspect supply polarity, common grounds, GP26 divider, GP18 continuity, servo power, MD10C PWM pull-down, reflective target, end protection, and cutoff. Default `MOTOR_DIRECTION_VERIFIED=0` inhibits motion.
2. **USB only, motor supply disconnected:** use `rtos`, `selftest`, and `motion status`. Check six button events, GP18 LOW/HIGH, raw and filtered sonar readings, and that manually moving the carriage changes echo distance. Inspect USB JSON `state`. `buzz test` checks passive GP19 PWM.
3. **Gate checks, no pieces, motor supply disconnected:** inspect the SG90 at its verified 2000 us CLOSED startup pulse, then run `dservo test` for the 1000 us OPEN (LEFT), 5-second hold, and 2000 us CLOSE cycle. Stop servo power if it buzzes, strains, or collides; this has not yet been verified for the full powered cycle. The attached MG996R RESET remains PWM OFF and automatic Reset disabled. Follow its separate attached-servo safety runbook before any GP14 probe. Normal game movement remains subject to the motor and reset-gate interlocks.
4. **Verify motor direction without carriage coupled:** with cutoff ready, briefly check low-duty MD10C direction using an isolated bench procedure. Confirm which GP17 level moves outward and set `MOTOR_DIR_LEVEL_RIGHT`. Fit and check independent end protection and motor cutoff. Only after both checks set `MOTOR_DIRECTION_VERIFIED=1` and `MOTOR_END_PROTECTION_VERIFIED=1`, then rebuild. No serial command bypasses these default interlocks. Check approach/cruise duty under load, stop/coast distance, maximum travel time, and sonar response before physical game use.
5. **Reference HOME, motor supply OFF:** manually establish and mark 0 cm, verify GP18 LOW, and put the reflective carriage target in view. Run `motion status` then `motion observe`. Move the carriage by hand about +4 cm, still without motor power. Check echo changed 2–6 cm. Use `motion sign +` if the reading increased, or `motion sign -` if it decreased. Return it by hand to marked HOME and issue `motion reference`; three stable fresh pings record HOME distance in RAM. Then manually mark all three physical columns with `motion mark 1`, `motion mark 2`, `motion mark 3`, in any order. `motion status` shows the measured RAM marks. With motor interlocks at 0, `calibrated=0` remains expected. Repeat after boot or cleared fault. A stationary background echo or missing reflector fails this witness procedure.
6. **Protected rail, no pieces (future stage):** the configured absolute echo targets are HOME 2.30, C1 2.90, C2 9.90, C3 16.20 cm. HOME/C1 automatic travel remains explicitly disabled because they are near the sensor's minimum and stopping distance is unverified; the motor direction and end-protection flags also remain 0. After the physical checks and a later safety review, C2/C3 targets use the configured absolute echo minus live filtered echo, in either direction. `motion status` shows relative-to-captured-HOME x/target plus the absolute echo constants; three fresh stable in-tolerance readings with PWM off are needed for alignment. `motion stop` cancels movement. Return to HOME remains disabled pending near-range and independent HOME-end protection verification. GP18 HIGH, invalid/stale echo, no progress, travel bounds, open gate, or watchdog expiry stops PWM and latches fault.
7. **Empty simulated game:** exercise Drop and Start Over only after the reset gate opens, holds, closes and pieces can be retrieved. Check counters increment once after a completed drop. Use host tests and mock camera path for VALID/INVALID/ERROR/TIMEOUT before real pieces or camera connection. Old `cal findends` commands are disabled for MD10C.
8. **Website and real camera last:** start Pair C backend with `--port COMx` for real Pico status. Provision Wi-Fi and TCP port 5005 for camera validation only after mechanical tests. Calibrate the six-point region at the captured resolution, collect real correct/incorrect photos, tune thresholds, and check request IDs. Synthetic images do not validate real thresholds.

**Before unattended rail use:** add independent HOME-end protection or a second end stop, verify cutoff, measure coast and tolerance under load, and validate sonar across the entire travel. Reflection and noise mean software cannot guarantee centimeter accuracy or physical HOME confirmation.

## MD10C preparation with the 12 V supply OFF

Open USB serial at 115200 baud. Send each line separately:

```text
console status
motion status
rtos
selftest
```

`motion status` prints raw/filtered echo, HOME echo, position, target, error, motor duty/direction, echo age, GP18, alignment and faults. Expect duty 0, GP18 LOW, fresh valid sonar, and HOME unreferenced before calibration. `selftest` is a diagnostic: an unreferenced rail is not a ready-to-move result. Do not send `motion return`, click a column, or energize the 12 V supply during these checks. `motion stop` is the available cancellation command; it cannot initiate motion. Manually testing GP18 HIGH will latch a fault because a pressed NC switch and a broken NC wire look the same to firmware.

The current MD10C firmware has **no serial motor-jog command**. `MOTOR_DIRECTION_VERIFIED=0` and `MOTOR_END_PROTECTION_VERIFIED=0` intentionally prevent all column travel. The GP17 outward polarity in `MOTOR_DIR_LEVEL_RIGHT=0` is only a placeholder. Cytron's board test buttons can show that an uncoupled motor turns both ways, but that alone does not identify the GP17 logic level for outward travel.

For the separate uncoupled direction bench check, first disconnect power and physically disengage the drive from the carriage. Secure the motor, keep the cutoff within reach, and disconnect the Pico's GP16/GP17 leads from the MD10C inputs so two controllers cannot drive them. Use a current-limited 3.3 V logic PWM source on the MD10C PWM input and a defined 0/3.3 V logic source on DIR, sharing the MD10C signal ground. With PWM held LOW, select DIR=0; then apply a brief low-duty PWM pulse and record shaft rotation. Stop PWM and let the motor stop before selecting DIR=1 and repeating. Identify which *shaft* rotation would move the installed carriage outward from the drive geometry; record that DIR level as the candidate `MOTOR_DIR_LEVEL_RIGHT`. A board test button or a shaft rotation without known drive geometry does not establish carriage direction. If a suitable isolated signal source is unavailable, defer this check; the production firmware has no bypass command for it. Reconnect GP16/GP17 only with power removed, and verify PWM stays LOW through Pico boot. The external GP16 PWM pull-down and independent motor-power cutoff remain required.

## Sonar witness and HOME reference, motor power OFF

Keep the 12 V cutoff open. Attach a reflector to the carriage, mark a repeatable manual HOME, and make sure the entire reflector path stays in the HC-SR04 field of view. The sensor's rated 2 cm minimum applies to the *actual sensor-to-reflector distance*, including at HOME. Move the carriage by hand, with the drive disengaged if necessary:

```text
motion status
motion observe
```

At `motion observe`, the firmware stores the current filtered echo as a witness. Move the carriage about 4 cm outward, wait for several 70 ms sonar periods, then send `motion status`. The filtered echo must change by 2–6 cm and remain stable. If it increased, send `motion sign +`; if it decreased, send `motion sign -`. A stationary background echo, invalid reading, wrong sign, or change outside 2–6 cm is refused. Return the carriage by hand to the marked HOME, check the reading returns close to its original value, then send:

```text
motion reference
motion status
```

Three fresh HOME readings within 0.5 cm spread establish the RAM-only HOME echo. In `motion status`, check `reference=1`, HOME echo, `x` near 0, the selected sign, `sensor_valid=1`, age at most 250 ms, duty 0 and GP18 LOW. With the two physical motor interlocks still set to 0, `calibrated=0` is expected even after all three column captures; no motor movement is authorized. Reference again after reboot or fault recovery.

Without motor power, manually place the carriage at each *actual mechanical* column location. Send `motion mark 1`, `motion mark 2`, or `motion mark 3` at that position, then `motion status` after three new valid pings (about 210 ms). These commands record measured positions relative to HOME in RAM; they do not drive the motor. Marks may be entered in any order but must increase outward, be separated by at least 0.40 cm, and lie within the current 0.40–18 cm sonar-offset survey bound. A 0.33 cm change is refused; the observed ~0.60 cm C1 offset may be recorded but remains unsuitable for automatic travel. The persisted movement targets are the **absolute** echoes in `tuning.h`; the manual survey must agree with them within 0.25 cm before motion readiness, and that match alone does not establish repeatability. The MD10C sonar controller now uses a provisional 0.10 cm stop band and ±0.20 cm alignment band, smaller than half the HOME/C1 target gap; motor coast and achievable sensor noise are unmeasured, so these numbers must not be called validated accuracy.

**Current hardware observation:** `gates_closed=0` is expected while GP14 automatic RESET is disabled. In this firmware the bit means the powered-movement gate interlock is ready: both logical gate positions CLOSED, both servos calibrated, neither servo calibration active, and automatic RESET enabled. It is not a physical gate sensor. The four manual `motion observe`, `motion sign`, `motion reference`, and `motion mark` commands now ignore this movement-only bit; they still require a stopped motor, fresh valid sonar, GP18 LOW, and the appropriate HOMING/IDLE state. Software cannot detect whether external 12 V is disconnected: leave the physical cutoff open. GP14 remains PWM OFF and automatic RESET remains disabled.

**Current reported 2.01 cm HOME to 4.58 cm farther outward:** this is a 2.57 cm outward increase, within the 2–6 cm direction witness *if* `motion observe` was issued at HOME and a fresh stable echo was captured at the outward location. Return by hand to the marked HOME before `motion reference`. The 2.01 cm HOME reading is nearly at the HC-SR04 rated 2 cm minimum, so small noise may produce `OUT_OF_RANGE`. `motion status` now displays the calculated raw distance for an out-of-range pulse while showing filtered `INVALID`; the invalid sample is never used for HOME, marks, or motion. If raw is below 2 cm, move the sensor/reflector farther apart at HOME and repeat the witness. If raw is above 400 cm, check target alignment and nearby reflections. If status is NO_ECHO, TIMEOUT, or ECHO_STUCK_HIGH, inspect target, wiring, divider and power instead. Do not weaken the witness or sensor-validity thresholds to accept bad readings.

**Exact manual survey after this UF2 is flashed by the operator, with 12 V physically OFF:**

```text
motion status
motion observe
```

Move outward by hand until the filtered echo is fresh and 2–6 cm greater than the observed HOME echo. Then:

```text
motion status
motion sign +
```

Return by hand to the marked HOME and wait for valid fresh echoes:

```text
motion reference
motion status
```

At the actual physical C1, C2 and C3 locations, respectively, wait for fresh echoes and send one command at a time:

```text
motion mark 1
motion status
motion mark 2
motion status
motion mark 3
motion status
```

The three marks require stable valid samples and sonar offsets within the current 0.40–18 cm survey bound. They are RAM-only; the four nominal absolute echo targets are compiled into the UF2 and persist across reboot. `motion status` shows `nominal_match` after all three marks. With motor direction and HOME-end protection unverified, `calibrated=0`, motor duty 0, and FSM HOMING are expected after the survey; no column or return motion is authorized.

## Current measured target reliability

| Site | Absolute echo configured in firmware | Status before powered validation |
|---|---:|---|
| HOME | 2.30 cm | Automatic return **BLOCKED**: near the HC-SR04 2 cm minimum, intermittent out-of-range echoes, no independent HOME-end protection. |
| C1 | 2.90 cm | Automatic C1 **BLOCKED**: only 0.60 cm from nominal HOME; measured ranges and unmeasured coast/noise leave insufficient proven separation. Manual mark is allowed. |
| C2 | 9.90 cm | **PROVISIONAL**: manual echo measured, but repeatability, reflector tracking and powered stopping are not verified. Motor flags still block travel. |
| C3 | 16.20 cm | Manual bench witness permits fresh stable raw and filtered echoes from 16.00 to 16.30 cm only while GP18 is LOW and no fault is latched. This is **not** a verified powered stopping zone; GP18 is close and motor flags still block travel. |

At each site with motor power physically OFF, move the carriage in by hand from both sides and repeat `motion status` at least ten times, recording raw/filtered echo, invalid status, and range. Repeat `motion mark N` only after the carriage settles. Keep GP18 LOW and check that the echo follows the *same reflector* through the full path. The HOME-to-C1 nominal separation is 0.60 cm; the ±0.20 cm software band leaves only 0.20 cm between bands before noise and coast. Move the HC-SR04 farther from the HOME reflector so HOME is comfortably beyond its 2 cm minimum, then verify that a mechanically measured movement produces a matching echo change. Merely adding a fixed offset to both distances does not increase their 0.60 cm separation. If the gap still stays near 0.60 cm for a much larger physical move, correct reflector alignment/geometry or use position sensing suited to the required separation (for example a carriage encoder or additional position markers); do not enable C1 or HOME automatic travel on the present data.

Before any **powered carriage travel**, install and test an independent HOME-end limit/cutoff or equivalent end-of-travel protection that removes motor power independently of the Pico; keep the existing far-end GP18 NC switch and physical cutoff. A passive hard stop alone can stall the motor and is insufficient. Verify both end protections and cutoff with the carriage uncoupled or power limited, then verify the actual GP17 outward polarity before changing either compile-time interlock. Do not set the flags based only on sonar or a successful build. No HOME-end switch is currently present, so the present build is for USB/sonar diagnostics and the separate uncoupled direction check only.
