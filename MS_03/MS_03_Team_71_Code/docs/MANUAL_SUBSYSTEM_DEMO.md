# Team 71: real C1/C2/C3 manual sonar + drop demonstration

This mode is a physical bench demonstration, **not** automatic carriage travel or the nine-piece game. The Pico owns the SG90 and the separate bench counters. The MD10C PWM output is locked to zero while the mode is active. Software cannot sense whether the external 12 V motor supply is actually disconnected.

## Setup

1. Disconnect the external 12 V motor supply using its physical cutoff. Verify the carriage can be repositioned by hand without driving the motor. Keep GP18 released (LOW) and the gate path clear. Confirm the reset gate is physically CLOSED; GP14 remains disarmed.
2. Manually flash the newly built `b/team71_final.uf2` only when you are ready. Connect the Pico normally. Close VS Code Serial Monitor so the website can own COM6.
3. In PowerShell from `pair-c-web-vision-main`, run `& .\.venv\Scripts\python.exe -m backend.app --port COM6 --no-vision`. Open `http://127.0.0.1:8000`, log in, and verify **LIVE USB** and live sonar. If the COM number changed, replace `COM6`.
4. In Game controls, check **Motor 12 V supply is OFF; reset gate physically CLOSED**, then click **ENABLE MANUAL SONAR DEMO**. Wait for Pico `ACCEPTED` / `MANUAL_ONLY_MOTOR_PWM_LOCKED`. A `QUEUED` message alone is not acceptance.

## C1 → DROP → C2 → DROP → C3 → DROP

The three existing game-column buttons select the corresponding **manual** sonar target while this mode is active. A selected button stays highlighted. The target, actual echo, signed error, and stable witness count come from Pico telemetry. The picture board and progress ring show the Pico's separate BENCH counts, visibly marked MANUAL DEMO. This does not command motor travel. C1 uses a narrower ±0.10 cm target tolerance and 0.10 cm spread limit because HOME is only 0.60 cm away; a noisy near-range echo shows SENSOR UNSTABLE and cannot enable DROP. C3 is 16.20 cm nominal; manual DROP requires three fresh stable raw and filtered echoes within the inclusive 16.00–16.30 cm band, GP18 LOW, and no latched fault. If GP18 triggers anywhere in the band, move farther from the end stop and resolve the actual fault before continuing. This band is not a verified powered stopping zone.

1. Click **Column 1**, then move the carriage by hand toward **2.90 cm**. Wait for **ALIGNED — DROP READY** after three new valid echoes. Click **Drop** once and wait for the Pico to report COMPLETE and increment the separate C1 bench counter.
2. Repeat with **Column 2** at **9.90 cm** and **Column 3** at **16.20 cm**. Motor 12 V remains OFF throughout.

## C2 → DROP → C3 → DROP → C2

1. Click the existing **Column 2** button. The Pico selects the manual C2 witness; **no motor travel is commanded**. Move the carriage by hand until the live echo is around **9.90 cm**. Release it. Three distinct fresh valid raw **and** filtered echoes must remain within ±0.15 cm of 9.90; the filtered echoes must stay within 0.15 cm of the first echo. Wait for **stable echo confirmed** and motor PWM 0%.
2. Click the existing **Drop** button once. Watch the real SG90 open at 1000 µs, hold for five seconds, and receive the 2000 µs close command. The separate **C2 BENCH drops** count increments only after the Pico's timed close transition reports completion. Visually verify the gate closed; the servo has no position sensor.
3. Click **Column 3**, move the carriage by hand to **16.20 cm**, release, wait for the same stable witness, then click **Drop** once. Check the separate C3 bench count.
4. Click **Column 2** again and reposition the carriage by hand to 9.90 cm. This confirms reselection and reverse manual travel; the motor remains off. End the mode with **END MANUAL SONAR DEMO**.

The real game counters remain unchanged. If sonar is stale, out of tolerance, GP18 HIGH, the motor is active, a fault is latched, the gate is busy, or the FSM has left HOMING, the Pico refuses the action. The displayed bench count records a commanded servo cycle reaching its **travel-time close estimate**, not measured piece passage. Use only a recoverable test piece while automatic reset is unverified.

## Before powered automatic rail travel

Keep all motor verification flags at 0 until the **actual carriage**, with the belt engaged, is observed moving toward increasing sonar readings on GP17 DIR=0 and decreasing readings on DIR=1; the belt remains tensioned in both runs; an independent HOME-end protection/cutoff is installed and tested; GP18 stop and the 12 V cutoff are tested; C2/C3 echo repeatability and stopping/coast distance are measured; and the reset gate's DOWN-open endpoint and return to 1150 µs CLOSED are physically verified without stalls. Then record HOME and all column echoes with the existing `motion observe`, `motion sign +`, `motion reference`, and `motion mark 1/2/3` survey commands. The automatic controller already targets the absolute 2.90/9.90/16.20 cm echoes and uses live sonar. Do not change the four `MOTOR_*_VERIFIED` flags based on shaft rotation or a passing software test. HOME/C1 remain separately blocked pending near-range verification.
