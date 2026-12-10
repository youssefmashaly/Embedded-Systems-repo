# Passive buzzer on GP19

**Status:**
- Tone patterns and the `b` / `buzz test` command: HOST TESTED (test_actuators, test_console, test_e2e) and PICO BUILD PASSED.
- GP19 output: **gated OFF** (`TEAM71_BUZZER_ENABLED 0` in `config/tuning.h`).
- The module's wiring: **PENDING-HARDWARE**. Nothing here is HARDWARE VERIFIED.

While gated off, GP19 is never configured: it stays a reset-state input (audit R7). `b` or `buzz test` then prints
`GATED OFF: simulated, GP19 untouched`.

## The module has three pins: that does not tell us how to wire it

Three-pin passive buzzer boards are sold with different layouts. Common ones:

| Layout | Pins | Meaning |
|---|---|---|
| A | **S**, **+**, **−** | S = signal, + = module supply (often 3.3–5 V), − = GND |
| B | **S**, (middle unused), **−** | only S and − are used, middle pin not connected |
| C | **I/O**, **VCC**, **GND** | same as A with other names; sometimes the order is different |

Some boards drive the buzzer through a transistor (then S is a logic input and + feeds the buzzer). Others connect S straight to the
buzzer coil, which draws current from the GPIO.

**Never connect unknown pins directly to the Pico.** A wrong guess can short 3V3 or VBUS to GND, or put 5 V on GP19. RP2040 GPIOs
are **not 5 V tolerant**.

## What we need from you (photos or markings)

1. A sharp photo of the **pin labels** printed next to the three pins (S / + / −, I/O / VCC / GND...), both sides of the board.
2. A photo of the **components on the board**: is there a small 3-leg transistor (e.g. marked "S8050", "J3Y", "1AM") and a
   resistor?
3. The **seller page or bag text**: "passive" or "active", operating voltage (3.3 V? 5 V?), and "low-level trigger" or "high-level
   trigger" if it says so.
4. Any marking on the round buzzer itself (size, e.g. 12 mm, impedance, e.g. "16 Ω" or "42 Ω").

## Safety rules before the first test

- Wire with the **Pico unplugged** (no USB).
- **−/GND** → Pico **GND**.
- **+/VCC** → Pico **3V3(OUT)** (physical pin 36) **only if** the photo or seller confirms it works at 3.3 V. Never VBUS/5 V until
  we confirm that S stays a 3.3 V logic input.
- **S/I/O** → **GP19** (physical pin 25), only after we confirm it is a transistor input (photo 2). If S goes straight to the
  coil (no transistor), the coil current may exceed the GPIO's safe drive (a few mA, ASSUMED). Then add a series resistor or a
  transistor stage first. Send the photos and we will tell you which.
- Unknown middle pin: leave it **unconnected**.

## Enabling it (only after the wiring is confirmed)

1. In `config/tuning.h`, set `#define TEAM71_BUZZER_ENABLED 1`. This is the only change: it uses the existing PWM driver
   (`hal_io.c`, GP19 = PWM slice 1 channel B, square wave at 50 % duty).
2. Rebuild and reflash (docs/BUILD.md).
3. On the USB console type **`buzz test`** (or `b`). Expect `[CMD] buzzer test requested (GP19 PWM)` and one 1000 Hz beep of
   200 ms (`TONE_TEST`).
4. If it is silent: unplug USB, re-check the wiring against the photos, then try again. Do not swap pins on a guess while
   powered.

## Patterns (unchanged)

| Event | Pattern (`config/tuning.h`) |
|---|---|
| WIN | 2000 Hz 150 ms, 100 ms gap, 2500 Hz 250 ms |
| LOSE | 700 Hz 300 ms, 150 ms gap, 500 Hz 400 ms |
| FAULT | 400 Hz 600 ms |
| TEST (`b` / `buzz test`) | 1000 Hz 200 ms |
| Camera ERROR / TIMEOUT / no answer | **silent**: the FSM sets no tone (fsm.c), checked by test_e2e |

PWM check: slice 1 is shared with GP18 (right limit switch, slice 1 channel A). GP18 is a plain SIO input and is never muxed to PWM,
so the buzzer frequency does not affect it. The motor (slice 0) and the gate servos (slice 7) are on other slices (`pins.h` static
asserts).
