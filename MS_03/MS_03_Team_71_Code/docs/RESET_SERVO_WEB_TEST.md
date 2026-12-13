# GP14 reset gate: supervised LIVE website test

The attached MG996R's CLOSED pulse is 1150 us. The team physically observed DOWN movement through 600 us. A complete 600 us hold and return has **not yet been physically verified**. The supervised one-click test is now permitted by an explicit operator confirmation; `RESET_SERVO_TEST_CYCLE_VERIFIED=0` remains a diagnostic record, and `RESET_SERVO_AUTOMATIC_ENABLED=0` keeps normal game Reset disabled. GP14 boots PWM OFF/SIO LOW. The GP15 DROP servo is unchanged.

## Before clicking

1. Turn the MD10C 12 V supply **OFF** using its physical cutoff. Firmware cannot verify external power is disconnected. Keep the servo 5 V cutoff within reach, remove pieces and obstructions, and support the gate if needed. The first 1150 us signal is sent only after the explicit request, but an attached servo can still jump when first energized.
2. Verify the gate is physically CLOSED, the clear path is visible, GP18 is LOW, the Pico reports no fault and motor PWM is 0. Do not proceed if the servo or linkage is strained.
3. Start the real website from `pair-c-web-vision-main` with `& .\.venv\Scripts\python.exe -m backend.app --port COM6 --no-vision`. Close any serial monitor that owns COM6. Confirm LIVE REAL PICO.
4. Check the reset-test operator confirmation box, then click **TEST RESET SERVO** once. The Pico starts at the commanded 1150 us CLOSED reference, steps DOWN in 50 us increments no faster than 500 ms, holds the commanded 600 us pulse for 5000 ms, and steps back in 50 us increments. The page reports Pico STARTED, OPENING, HOLDING, CLOSING and COMPLETED, with the commanded pulse. COMPLETED means the command cycle reached 1150 us; verify the physical gate returned without strain.
5. If it stalls, pushes UP, collides or heats, cut the servo 5 V physically. **STOP RESET SERVO** cancels remaining commands and disables GP14 PWM. PWM OFF cannot physically close or hold the gate.

This test can run in HOMING or IDLE, including with manual sonar demo active after 9/9 bench drops. It requires a live USB link, motor stopped at PWM 0, no latched fault, GP18 LOW, closed/nonbusy gates and no concurrent DROP. Losing the USB link or the last authenticated website WebSocket aborts the cycle. A browser or software STOP is not a safety-rated power cutoff. Normal gameplay Reset remains disabled.

The 600-999 us portion is experimental, outside verified servo specifications. The team's observed DOWN endpoint does not establish the servo type or strain-free complete cycle. Record the physical return result before claiming that verification.
