# Team 71 MS3 Pico W pin map

`config/pins.h` is authoritative for `team71_final`. GP20 is unused. The six buttons connect to GND and use internal pull-ups.

| GPIO | Physical pin | Component | Owner |
|---|---:|---|---|
| GP2, GP3, GP4 | 4, 5, 6 | Column 1, 2, 3 buttons | Buttons task |
| GP5, GP6, GP7 | 7, 9, 10 | Drop, Confirm, Start Over buttons | Buttons task |
| GP14 | 19 | MG996R reset gate, PWM slice 7 A, 50 Hz | Actuators task |
| GP15 | 20 | SG90 drop gate, PWM slice 7 B, 50 Hz | Actuators task |
| GP16 | 21 | MD10C PWM, slice 0 A | Motor task |
| GP17 | 22 | MD10C DIR, digital output | Motor task |
| GP18 | 24 | One FAR NC limit: COM to GND, NC to GP18, NO unused. LOW released; HIGH pressed or disconnected | Motor task |
| GP19 | 25 | Passive HW-508 buzzer S via tested 330 ohm series resistor, slice 1 B | Actuators task |
| GP26 | 31 | HC-SR04 ECHO through 5 V to 3.3 V divider | Sonar task |
| GP27 | 32 | HC-SR04 TRIG | Sonar task |

The buzzer negative lead connects to common GND; its middle pin is unused. GP12 is reserved and undriven. The stationary ultrasonic sensor must face a reflector on the moving carriage; verify its reading follows the carriage across the full rail before allowing motion. GP18 is on slice 1 A but remains a digital input; it does not affect the buzzer PWM channel. GP14 and GP15 share one 20 ms period and retain independent channel pulse widths. An external MD10C PWM pull-down and an independent motor power cutoff remain required.
