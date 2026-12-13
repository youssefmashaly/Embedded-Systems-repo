# Passive HW-508 buzzer, GP19

The team's B18 bench test established the wiring: GP19 to S through a 330 ohm series resistor, negative to common GND, middle pin unused. `team71_final` enables GP19 PWM. `buzz test` (or `b`) plays a 2 kHz, 200 ms tone. Win, loss, camera error, and hardware fault use separate nonblocking patterns in `actuator_logic.c`; the Actuators task changes the PWM frequency on slice 1 B. Motor PWM is on slice 0 and gate PWM is on slice 7.

With actuator power initially disconnected, verify polarity and resistor continuity. Then run `buzz test` and listen. This report uses the team's B18 result as prior bench evidence; the integrated firmware has not been physically heard on this board.
