# Pin map (Pico W, team71_final)

The source of truth is `config/pins.h`. Compile-time checks are in `pins.h`, and a host test in `tests/host/test_pinout.c`. Each
output has exactly one owner task; `tools/ownership_audit.py` R1/R2/R11 checks this. Status: PICO BUILD PASSED; wiring
PENDING-HARDWARE.

| GPIO | Phys. pin | Signal | Direction | PWM slice/ch | Owner |
|---|---|---|---|---|---|
| GP2 | 4 | Column 1 button | in, pull-up, active low | – | Buttons |
| GP3 | 5 | Column 2 button | in | – | Buttons |
| GP4 | 6 | Column 3 button | in | – | Buttons |
| GP5 | 7 | Drop button | in | – | Buttons |
| GP6 | 9 | Confirm button | in | – | Buttons |
| GP7 | 10 | Start Over button | in | – | Buttons |
| GP12 | 16 | status LED (reserved, not driven) | – | – | – |
| GP14 | 19 | reset gate servo: **MG996R** (replaces the SG90, confirmed 2026-12-10; variant UNKNOWN, see [RESET_SERVO_MG996R.md](RESET_SERVO_MG996R.md)); own 5–6 V supply, common GND | out | 7 A, 50 Hz | Actuators |
| GP15 | 20 | drop gate servo (SG90, unchanged) | out | 7 B, 50 Hz | Actuators |
| **GP16** | **21** | **carriage motor:** MD10C PWM (`MD10C`, **default, confirmed hardware**) / MG996R pulse (`SERVO_CR`, optional build) | out | **0 A**: 50 Hz, 1 us (servo) / 20 kHz (MD10C) | **MotorSafetyMotion only** |
| **GP17** | **22** | `MD10C` (default): **DIR** output. `SERVO_CR` (optional): UNUSED, input + pull-down, never driven | in / out | 0 B (never PWM) | MotorSafetyMotion only |
| GP18 | 24 | right limit switch (NC) | in, pull-up, HIGH = pressed/open | – | MotorSafetyMotion |
| GP19 | 25 | passive buzzer, 3-pin module (wiring PENDING, see [BUZZER.md](BUZZER.md)) | out (gated OFF by `TEAM71_BUZZER_ENABLED 0`) | 1 B | Actuators |
| GP20 | 26 | left limit switch (NC) | in, pull-up | – | MotorSafetyMotion |
| GP26 | 31 | HC-SR04 ECHO, **through the 5 V→3.3 V divider only** | in | – | Ultrasonic |
| GP27 | 32 | HC-SR04 TRIG | out | – | Ultrasonic |
| GP23/24/25/29 | – | CYW43 radio: never named by our code (R9) | – | – | – |

## PWM slices

- **Slice 7 (GP14/GP15):** both gate servos, 50 Hz, 1 us per count, configured once in `hal_servo_init`. Each channel has its own
  level, so a GP14 `rservo` trim never changes GP15. Neither the buzzer nor the motor may use slice 7 (`pins.h` static assert).
- **Slice 0 (GP16/GP17):** the carriage motor alone. In the `SERVO_CR` build the slice runs at 50 Hz, so GP17 (channel B) must
  never be a PWM output with another frequency. It stays a pulled-down SIO input. No other `pins.h` signal is on slice 0
  (test_pinout).
- **Slice 1 (GP19):** buzzer, separate from slices 0 and 7. Channel A is GP18 (right limit), a plain input, never PWM.

## Motor wiring per build

| Build | GP16 | GP17 | Notes |
|---|---|---|---|
| `SERVO_CR` (optional, `-DTEAM71_MOTOR_DRIVER=SERVO_CR`) | MG996R signal wire | nothing connected | Servo power from its own supply, common ground with the Pico. MD10C **disconnected**. See [MOTOR_MG996R.md](MOTOR_MG996R.md). |
| `MD10C` (**default**, confirmed hardware) | MD10C PWM | MD10C DIR | The current wiring. A 10 kΩ pull-down on the PWM line keeps the MD10C off during reset (MS2 note). |

During reset and boot, GP16/GP17 are floating inputs until `hal_motor_init()` runs, which is the first call in `main()`. What the
MG996R does without pulses is unknown: see BENCH_CHECKLIST.md.
