/* CSEN701 Team 71 - Pico W (RP2040) GPIO map, USB at the top.
 * THE ONLY FILE WITH GPIO NUMBERS. Each GPIO belongs to exactly one component
 * and (in the RTOS build) to exactly one owner task, see docs/RTOS_ARCHITECTURE.md.
 * Current one-switch MS3 rail wiring; historical MS2 maps are superseded.
 * Pure C, no SDK headers (also compiled by the host tests).
 */
#ifndef PINS_H
#define PINS_H

/* Buttons: active-low, internal pull-up, button to GND. Owner: Buttons task. */
#define PIN_BTN_COL1       2  /* physical 4 */
#define PIN_BTN_COL2       3  /* physical 5 */
#define PIN_BTN_COL3       4  /* physical 6 */
#define PIN_BTN_DROP       5  /* physical 7 */
#define PIN_BTN_CONFIRM    6  /* physical 9 */
#define PIN_BTN_START_OVER 7  /* physical 10 */

#define PIN_LED_STATUS    12  /* physical 16; RESERVED, not driven by firmware */

/* Reset MG996R and drop SG90: 50 Hz, both on PWM slice 7. Owner: Actuators task. */
#define PIN_SERVO_RESET   14  /* physical 19; slice 7 channel A */
#define PIN_SERVO_DROP    15  /* physical 20; slice 7 channel B */

/* Motor: Cytron MD10C. Owner: MotorSafetyMotion task. */
#define PIN_MOTOR_PWM     16  /* physical 21; slice 0 channel A. MD10C PWM / optional CR servo signal */
#define PIN_MOTOR_DIR     17  /* physical 22; slice 0 channel B. MD10C DIR / UNUSED with optional CR servo
                                 (input + pull-down, never driven) */

/* Single FAR-end NC limit: LOW = healthy released, HIGH = pressed/open/disconnected.
 * Owner: MotorSafetyMotion task (read only). */
#define PIN_LIMIT_RIGHT   18  /* legacy identifier: installed FAR-LEFT NC switch; physical pin 24 */
/* Proposed HOME-end NC switch: COM->GND, NC->GP20, internal pull-up; LOW healthy.
 * Currently UNFITTED. Firmware must not treat it as installed until commissioned. */
#define PIN_LIMIT_LEFT    20  /* optional HOME-side switch at physical RIGHT; physical pin 26; not installed */

/* Passive HW-508 buzzer: B18 bench-tested through 330 ohm to S. Owner: Actuators task. */
#define PIN_BUZZER        19  /* physical 25; slice 1 channel B */

/* HC-SR04. Owner: Ultrasonic task (+ its echo ISR). */
#define PIN_US_ECHO       26  /* physical 31; THROUGH the 5V->3.3V divider ONLY */
#define PIN_US_TRIG       27  /* physical 32 */

/* ---- compile-time checks ---- */
/* Pico W: GP23, GP24, GP25, GP29 belong to the CYW43 radio interface. */
#define PIN_IS_CYW43_RESERVED(p) ((p) == 23 || (p) == 24 || (p) == 25 || (p) == 29)
#define PINS_ALL_LIST PIN_BTN_COL1, PIN_BTN_COL2, PIN_BTN_COL3, PIN_BTN_DROP, PIN_BTN_CONFIRM, \
    PIN_BTN_START_OVER, PIN_LED_STATUS, PIN_SERVO_RESET, PIN_SERVO_DROP, PIN_MOTOR_PWM,         \
    PIN_MOTOR_DIR, PIN_LIMIT_RIGHT, PIN_LIMIT_LEFT, PIN_BUZZER, PIN_US_ECHO, PIN_US_TRIG
#define PINS_COUNT 16

_Static_assert(!PIN_IS_CYW43_RESERVED(PIN_BTN_COL1) && !PIN_IS_CYW43_RESERVED(PIN_BTN_COL2) &&
               !PIN_IS_CYW43_RESERVED(PIN_BTN_COL3) && !PIN_IS_CYW43_RESERVED(PIN_BTN_DROP) &&
               !PIN_IS_CYW43_RESERVED(PIN_BTN_CONFIRM) && !PIN_IS_CYW43_RESERVED(PIN_BTN_START_OVER) &&
               !PIN_IS_CYW43_RESERVED(PIN_LED_STATUS) && !PIN_IS_CYW43_RESERVED(PIN_SERVO_RESET) &&
               !PIN_IS_CYW43_RESERVED(PIN_SERVO_DROP) && !PIN_IS_CYW43_RESERVED(PIN_MOTOR_PWM) &&
               !PIN_IS_CYW43_RESERVED(PIN_MOTOR_DIR) && !PIN_IS_CYW43_RESERVED(PIN_LIMIT_RIGHT) &&
               !PIN_IS_CYW43_RESERVED(PIN_LIMIT_LEFT) &&
               !PIN_IS_CYW43_RESERVED(PIN_BUZZER) &&
               !PIN_IS_CYW43_RESERVED(PIN_US_ECHO) && !PIN_IS_CYW43_RESERVED(PIN_US_TRIG),
               "a signal uses a CYW43-reserved GPIO (23/24/25/29)");
/* Both servos must share slice 7 (RP2040: slice = gpio/2 % 8), channel A/B. */
_Static_assert(((PIN_SERVO_RESET >> 1) & 7) == 7 && ((PIN_SERVO_DROP >> 1) & 7) == 7,
               "servos must be on PWM slice 7");
_Static_assert((PIN_SERVO_RESET & 1) == 0 && (PIN_SERVO_DROP & 1) == 1, "reset=A, drop=B");
/* Buzzer and motor must not share the servo slice (different PWM periods). */
_Static_assert(((PIN_BUZZER >> 1) & 7) != 7 && ((PIN_MOTOR_PWM >> 1) & 7) != 7, "slice clash");
_Static_assert(((PIN_BUZZER >> 1) & 7) != ((PIN_MOTOR_PWM >> 1) & 7), "buzzer/motor slice clash");
/* GP16/GP17 are the two channels of ONE slice (0): the MG996R driver sets the slice to 50 Hz, so GP17
 * must never be a PWM output in that build (hal_motor_servo_cr.c keeps it a pulled-down input). */
_Static_assert((PIN_MOTOR_PWM >> 1) == (PIN_MOTOR_DIR >> 1) && (PIN_MOTOR_PWM & 1) == 0,
               "motor PWM = slice channel A, GP17 = the same slice's channel B");

#endif /* PINS_H */
