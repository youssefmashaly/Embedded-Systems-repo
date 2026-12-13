/* Host test of config/pico_w_pinout.h against config/pins.h.
 * Catches: a typo in the board table, a pins.h GPIO that is not on the
 * header, and two Pair B signals on the same GPIO.
 * Build + run all host tests: bash tests/host/run_all.sh */
#include <stdio.h>
#include "pins.h"
#include "pico_w_pinout.h"

static int fails = 0, passes = 0;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else passes++; } while (0)

int main(void)
{
    /* 1. Expected physical pins (Pico 2 header mapping, same as docs/PIN_MAP.md). */
    CHECK(pico_w_phys_pin(PIN_BTN_COL1) == 4,        "Column 1 button GP2 -> pin 4");
    CHECK(pico_w_phys_pin(PIN_BTN_COL2) == 5,        "Column 2 button GP3 -> pin 5");
    CHECK(pico_w_phys_pin(PIN_BTN_COL3) == 6,        "Column 3 button GP4 -> pin 6");
    CHECK(pico_w_phys_pin(PIN_BTN_DROP) == 7,        "Drop button GP5 -> pin 7");
    CHECK(pico_w_phys_pin(PIN_BTN_CONFIRM) == 9,     "Confirm button GP6 -> pin 9");
    CHECK(pico_w_phys_pin(PIN_BTN_START_OVER) == 10, "Start Over button GP7 -> pin 10");
    CHECK(pico_w_phys_pin(PIN_LED_STATUS) == 16,     "LED GP12 -> pin 16");
    CHECK(pico_w_phys_pin(PIN_SERVO_DROP) == 20,     "drop servo GP15 -> pin 20");
    CHECK(pico_w_phys_pin(PIN_SERVO_RESET) == 19,    "reset servo GP14 -> pin 19");
    CHECK(pico_w_phys_pin(PIN_MOTOR_PWM) == 21, "motor PWM GP16 -> pin 21");
    CHECK(pico_w_phys_pin(PIN_MOTOR_DIR) == 22, "motor DIR GP17 -> pin 22");
    CHECK(pico_w_phys_pin(PIN_LIMIT_RIGHT) == 24, "right limit GP18 -> physical 24");
    CHECK(pico_w_phys_pin(PIN_US_ECHO) == 31, "sonar Echo GP26 -> physical 31");
    CHECK(pico_w_phys_pin(PIN_US_TRIG) == 32, "sonar Trig GP27 -> physical 32");
    CHECK(pico_w_phys_pin(PIN_BUZZER) == 25,         "buzzer GP19 -> pin 25");

    /* 2. Board table sanity: GP23-25 and out-of-range give 0; never a GND
     *    or power pin; every header pin used at most once. */
    CHECK(pico_w_phys_pin(23) == 0 && pico_w_phys_pin(24) == 0 && pico_w_phys_pin(25) == 0,
          "GP23/24/25 are not on the Pico W header");
    CHECK(pico_w_phys_pin(29) == 0 && pico_w_phys_pin(1000) == 0, "out-of-range GPIO -> 0");
    const unsigned not_gpio[] = { 3, 8, 13, 18, 23, 28, 33, 38, 30, 35, 36, 37, 39, 40 };
    int seen[41] = { 0 }, bad = 0;
    for (unsigned g = 0; g < 29; g++) {
        unsigned p = pico_w_phys_pin(g);
        if (p == 0) continue;
        if (p > 40 || seen[p]++) bad++;
        for (unsigned i = 0; i < sizeof not_gpio / sizeof not_gpio[0]; i++)
            if (p == not_gpio[i]) bad++;
    }
    CHECK(bad == 0, "no GPIO maps to GND/power/RUN pins, no header pin used twice");

    /* 3. pins.h: every Pair B signal is on the header and no GPIO is used twice. */
    const unsigned ours[] = { PIN_BTN_COL1, PIN_BTN_COL2, PIN_BTN_COL3, PIN_BTN_DROP,
                              PIN_BTN_CONFIRM, PIN_BTN_START_OVER, PIN_SERVO_DROP,
                              PIN_SERVO_RESET, PIN_LED_STATUS, PIN_BUZZER, PIN_MOTOR_PWM, PIN_MOTOR_DIR,
                              PIN_LIMIT_RIGHT, PIN_US_ECHO, PIN_US_TRIG };
    const unsigned n = sizeof ours / sizeof ours[0];
    int dup = 0, off = 0;
    for (unsigned i = 0; i < n; i++) {
        if (pico_w_phys_pin(ours[i]) == 0) off++;
        for (unsigned j = i + 1; j < n; j++)
            if (ours[i] == ours[j]) dup++;
    }
    CHECK(off == 0, "every pins.h signal is on the Pico W header");
    CHECK(dup == 0, "no GPIO used twice in unified pins.h");

    /* 4. MG996R: GP16 drives slice 0 at 50 Hz, so slice 0 belongs to the motor alone. GP17 (channel B of
     *    the same slice) is unused in the SERVO_CR build and must never be another signal's PWM output. */
    CHECK(((PIN_MOTOR_PWM >> 1) & 7) == 0 && (PIN_MOTOR_PWM & 1) == 0, "motor signal GP16 = slice 0 channel A");
    CHECK(((PIN_MOTOR_DIR >> 1) & 7) == 0 && (PIN_MOTOR_DIR & 1) == 1, "GP17 = slice 0 channel B (shares the motor slice)");
    CHECK(((PIN_SERVO_RESET >> 1) & 7) == 7 && (PIN_SERVO_RESET & 1) == 0 &&
          ((PIN_SERVO_DROP >> 1) & 7) == 7 && (PIN_SERVO_DROP & 1) == 1,
          "GP14/GP15 share slice 7 but use independent A/B compare channels");
    int slice0 = 0;
    for (unsigned i = 0; i < n; i++)
        if (((ours[i] >> 1) & 7) == 0 && ours[i] != PIN_MOTOR_PWM && ours[i] != PIN_MOTOR_DIR) slice0++;
    CHECK(slice0 == 0, "no other pins.h signal on PWM slice 0 (GP0/GP1/GP16/GP17)");

    printf("%d checks passed, %d failed -> %s\n", passes, fails, fails ? "TEST FAILED" : "ALL TESTS PASSED");
    return fails ? 1 : 0;
}
