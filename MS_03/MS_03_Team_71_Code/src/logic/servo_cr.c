/* servo_cr.c - see servo_cr.h. PURE LOGIC. */
#include "servo_cr.h"
#include "tuning.h"

void servo_trim_default(servo_trim_t *t)
{
    t->neutral_us = SERVO_NEUTRAL_DEFAULT_US;
    t->deadband_us = SERVO_DEADBAND_DEFAULT_US;
}

bool servo_neutral_ok(uint32_t us) { return us >= SERVO_NEUTRAL_MIN_US && us <= SERVO_NEUTRAL_MAX_US; }
bool servo_deadband_ok(uint32_t us) { return us <= SERVO_DEADBAND_MAX_US; }
bool servo_trim_valid(const servo_trim_t *t) { return servo_neutral_ok(t->neutral_us) && servo_deadband_ok(t->deadband_us); }

uint16_t servo_clamp_us(int32_t us)
{
    if (us < (int32_t)SERVO_PULSE_MIN_SAFE_US) return SERVO_PULSE_MIN_SAFE_US;
    if (us > (int32_t)SERVO_PULSE_MAX_SAFE_US) return SERVO_PULSE_MAX_SAFE_US;
    return (uint16_t)us;
}

uint16_t servo_cr_pulse(const servo_trim_t *t, int8_t level, uint8_t duty_pct)
{
    servo_trim_t use;
    if (t && servo_trim_valid(t)) use = *t; else servo_trim_default(&use);
    if (duty_pct == 0 || (level != 0 && level != 1)) return servo_clamp_us(use.neutral_us);
    if (duty_pct > MOTOR_MAX_DUTY_PCT) duty_pct = MOTOR_MAX_DUTY_PCT;
    /* offset = deadband + ceil(duty * (span - deadband) / MAX_DUTY): duty 1 already leaves the deadband */
    uint32_t live = SERVO_MAX_SPAN_US - use.deadband_us;                 /* > 0: deadband < span (tuning.h) */
    uint32_t off = use.deadband_us + (duty_pct * live + MOTOR_MAX_DUTY_PCT - 1u) / MOTOR_MAX_DUTY_PCT;
    if (off > SERVO_MAX_SPAN_US) off = SERVO_MAX_SPAN_US;
    int32_t us = (int32_t)use.neutral_us + (level == 1 ? (int32_t)off : -(int32_t)off);
    return servo_clamp_us(us);
}

void servo_cr_off(servo_cr_t *s)
{
    s->duty = 0;
    s->level = -1;
    s->pulse_us = servo_cr_pulse(&s->trim, -1, 0);
}

void servo_cr_init(servo_cr_t *s, const servo_trim_t *t)
{
    if (t && servo_trim_valid(t)) s->trim = *t; else servo_trim_default(&s->trim);
    servo_cr_off(s);
}

bool servo_cr_drive_level(servo_cr_t *s, int8_t dir_level, uint8_t duty_pct)
{
    if (duty_pct == 0 || dir_level < 0) { servo_cr_off(s); return true; }
    if (dir_level > 1) { servo_cr_off(s); return false; }
    if (s->duty != 0 && dir_level != s->level) {      /* reversal while powered: refuse, stop at neutral */
        servo_cr_off(s);
        return false;
    }
    if (duty_pct > MOTOR_MAX_DUTY_PCT) duty_pct = MOTOR_MAX_DUTY_PCT;
    s->level = dir_level;
    s->duty = duty_pct;
    s->pulse_us = servo_cr_pulse(&s->trim, dir_level, duty_pct);
    return true;
}

bool servo_cr_set_trim(servo_cr_t *s, const servo_trim_t *t)
{
    if (s->duty != 0 || !t || !servo_trim_valid(t)) return false;
    s->trim = *t;
    servo_cr_off(s);
    return true;
}
