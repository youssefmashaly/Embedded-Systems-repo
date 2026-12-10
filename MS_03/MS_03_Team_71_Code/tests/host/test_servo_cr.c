/* test_servo_cr.c - MG996R continuous-rotation mapping (prompt section 4): speed -> pulse, clamping at both ends,
 * neutral + deadband, output never outside the safe window (property test), stop = neutral, reversal refused while
 * powered (dead-time stays in motion_safety), trim bounds, and the ramp seen through the mapping. */
#include "tiny_test.h"
#include "servo_cr.h"
#include "tuning.h"
#include <stdlib.h>

static uint32_t rng = 12345u;
static uint32_t rnd(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }

static bool in_safe(uint16_t us) { return us >= SERVO_PULSE_MIN_SAFE_US && us <= SERVO_PULSE_MAX_SAFE_US; }

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    servo_trim_t t; servo_trim_default(&t);
    CHECK(t.neutral_us == SERVO_NEUTRAL_DEFAULT_US && t.deadband_us == SERVO_DEADBAND_DEFAULT_US, "default trim = tuning.h");
    CHECK(servo_trim_valid(&t), "default trim valid");

    /* ---- neutral and deadband ---- */
    CHECK(servo_cr_pulse(&t, 1, 0) == 1500 && servo_cr_pulse(&t, 0, 0) == 1500 && servo_cr_pulse(&t, -1, 50) == 1500,
          "duty 0 or level -1 -> neutral");
    uint16_t p1 = servo_cr_pulse(&t, 1, 1), m1 = servo_cr_pulse(&t, 0, 1);
    CHECK(p1 > 1500 + SERVO_DEADBAND_DEFAULT_US && m1 < 1500 - SERVO_DEADBAND_DEFAULT_US,
          "smallest non-zero duty already leaves the deadband in both directions");
    CHECK(p1 - 1500 == 1500 - m1, "mapping symmetric around neutral");
    CHECK(servo_cr_pulse(&t, 1, MOTOR_MAX_DUTY_PCT) == 1500 + SERVO_MAX_SPAN_US &&
          servo_cr_pulse(&t, 0, MOTOR_MAX_DUTY_PCT) == 1500 - SERVO_MAX_SPAN_US, "max duty -> exactly +/- max span");
    CHECK(servo_cr_pulse(&t, 1, 255) == 1500 + SERVO_MAX_SPAN_US, "duty above the cap is capped (not extrapolated)");
    bool mono = true;
    for (int d = 1; d < MOTOR_MAX_DUTY_PCT; d++)
        if (servo_cr_pulse(&t, 1, (uint8_t)(d + 1)) < servo_cr_pulse(&t, 1, (uint8_t)d)) mono = false;
    CHECK(mono, "offset grows monotonically with duty");
    servo_trim_t tn = { 1530, 20 };
    CHECK(servo_cr_pulse(&tn, 1, 0) == 1530 && servo_cr_pulse(&tn, 1, 1) > 1550 && servo_cr_pulse(&tn, 0, 1) < 1510,
          "trimmed neutral and deadband are used");

    /* ---- clamping at both ends ---- */
    CHECK(servo_clamp_us(0) == SERVO_PULSE_MIN_SAFE_US && servo_clamp_us(-5) == SERVO_PULSE_MIN_SAFE_US, "clamp low");
    CHECK(servo_clamp_us(5000) == SERVO_PULSE_MAX_SAFE_US, "clamp high");
    CHECK(servo_clamp_us(1500) == 1500, "clamp leaves in-window values alone");
    servo_trim_t bad = { 2400, 400 };
    CHECK(!servo_trim_valid(&bad) && servo_cr_pulse(&bad, 1, 0) == SERVO_NEUTRAL_DEFAULT_US,
          "invalid trim -> default neutral, never the bad value");

    /* ---- property: every input combination stays inside the safe window ---- */
    bool all_safe = true;
    for (int i = 0; i < 200000; i++) {
        servo_trim_t r = { (uint16_t)(rnd() % 4000u), (uint16_t)(rnd() % 600u) };
        int8_t lvl = (int8_t)((int)(rnd() % 5u) - 2);
        uint8_t d = (uint8_t)(rnd() % 256u);
        if (!in_safe(servo_cr_pulse(&r, lvl, d))) { all_safe = false; break; }
    }
    CHECK(all_safe, "property: 200000 random (trim, level, duty) -> pulse always in the safe window");
    servo_cr_t s; servo_cr_init(&s, &t);
    bool st_safe = true;
    for (int i = 0; i < 100000; i++) {
        int8_t lvl = (int8_t)((int)(rnd() % 5u) - 2);
        (void)servo_cr_drive_level(&s, lvl, (uint8_t)(rnd() % 256u));
        if (!in_safe(s.pulse_us)) { st_safe = false; break; }
    }
    CHECK(st_safe, "property: 100000 random drive commands -> stateful output always in the safe window");

    /* ---- boot / stop = neutral, reversal refused while powered ---- */
    servo_cr_init(&s, &t);
    CHECK(s.pulse_us == 1500 && s.duty == 0 && s.level == -1, "init (boot) -> neutral, stopped");
    CHECK(servo_cr_drive_level(&s, 1, 25) && s.pulse_us > 1500, "drive + at cruise duty");
    CHECK(!servo_cr_drive_level(&s, 0, 25) && s.pulse_us == 1500 && s.duty == 0,
          "sign change while powered -> refused, output forced to neutral");
    CHECK(servo_cr_drive_level(&s, 0, 25) && s.pulse_us < 1500, "after a stop at neutral the other sign is accepted");
    CHECK(!servo_cr_drive_level(&s, 2, 25) && s.pulse_us == 1500, "bad level -> neutral, false");
    servo_cr_drive_level(&s, 1, 10); servo_cr_off(&s);
    CHECK(s.pulse_us == 1500 && s.duty == 0, "off -> neutral");
    CHECK(servo_cr_drive_level(&s, -1, 40) && s.pulse_us == 1500, "level -1 = stop (motion_safety 'motor off')");

    /* ---- trim changes only while stopped ---- */
    servo_trim_t nt = { 1490, 15 };
    servo_cr_drive_level(&s, 1, 20);
    CHECK(!servo_cr_set_trim(&s, &nt) && s.trim.neutral_us == 1500, "trim refused while the servo is driven");
    servo_cr_off(&s);
    CHECK(servo_cr_set_trim(&s, &nt) && s.pulse_us == 1490, "trim while stopped -> applied to the idle output at once");
    servo_trim_t out = { SERVO_NEUTRAL_MAX_US + 1, 10 };
    CHECK(!servo_cr_set_trim(&s, &out) && s.pulse_us == 1490, "trim outside the neutral window refused");
    CHECK(servo_neutral_ok(SERVO_NEUTRAL_MIN_US) && servo_neutral_ok(SERVO_NEUTRAL_MAX_US) &&
          !servo_neutral_ok(SERVO_NEUTRAL_MIN_US - 1) && !servo_neutral_ok(SERVO_NEUTRAL_MAX_US + 1),
          "`servo neutral` bounds are exactly the window");
    CHECK(servo_deadband_ok(0) && servo_deadband_ok(SERVO_DEADBAND_MAX_US) && !servo_deadband_ok(SERVO_DEADBAND_MAX_US + 1),
          "`servo deadband` bounds");

    /* ---- ramp: motion_safety ramps duty +MOTOR_RAMP_PCT_PER_TICK per tick; the pulse step stays small ---- */
    servo_cr_init(&s, &t);
    uint16_t prev = s.pulse_us; int worst = 0;
    for (uint8_t d = MOTOR_RAMP_PCT_PER_TICK; d <= MOTOR_CRUISE_DUTY_PCT; d += MOTOR_RAMP_PCT_PER_TICK) {
        servo_cr_drive_level(&s, 1, d);
        int step = abs((int)s.pulse_us - (int)prev);
        if (d > MOTOR_RAMP_PCT_PER_TICK && step > worst) worst = step;
        prev = s.pulse_us;
    }
    CHECK(worst <= (int)((SERVO_MAX_SPAN_US - SERVO_DEADBAND_DEFAULT_US) / MOTOR_MAX_DUTY_PCT) + 1,
          "ramp: after the first step, each tick changes the pulse by at most one duty step");

    TT_END("test_servo_cr");
}
