/*
 * servo_cr.h - continuous-rotation MG996R output mapping (PURE LOGIC, host-tested: test_servo_cr).
 * No Pico headers. The HAL (src/hal/hal_motor_servo_cr.c) only turns the returned pulse width into PWM.
 *
 * Same contract as the MD10C HAL call hal_motor_drive_level(dir_level, duty), so motion_safety and cal_ctl
 * do not change:
 *   STOP      = the NEUTRAL pulse (the output keeps running; "no pulses" is NOT a defined stop)
 *   dir_level = sign of the pulse offset: 1 -> neutral + offset, 0 -> neutral - offset, -1 -> stop.
 *               Calibration's dir_right_level is "the sign that moves toward the RIGHT limit" (cal findends).
 *   duty      = speed command 0..MOTOR_MAX_DUTY_PCT. offset = deadband + duty * (span - deadband) / MAX_DUTY,
 *               so the first non-zero duty already leaves the deadband and MAX_DUTY gives exactly the span.
 *   A sign change while powered is refused (output -> neutral, returns false): motion_safety owns the
 *   real reversal dead-time at neutral, exactly as with the MD10C (where GP17 must not change under PWM).
 * Every pulse returned is inside [SERVO_PULSE_MIN_SAFE_US, SERVO_PULSE_MAX_SAFE_US], whatever the inputs.
 */
#ifndef SERVO_CR_H
#define SERVO_CR_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t neutral_us;     /* run-time trimmed (`servo neutral`), saved in the calibration record */
    uint16_t deadband_us;    /* run-time trimmed (`servo deadband`), saved in the calibration record */
} servo_trim_t;

typedef struct {
    servo_trim_t trim;
    int8_t   level;          /* sign last driven: 1 / 0, -1 = stopped (neutral) */
    uint8_t  duty;           /* last applied duty, 0 = neutral */
    uint16_t pulse_us;       /* what the PWM outputs now */
} servo_cr_t;

void     servo_trim_default(servo_trim_t *t);                       /* tuning.h defaults (ASSUMED) */
bool     servo_neutral_ok(uint32_t us);                             /* `servo neutral` window */
bool     servo_deadband_ok(uint32_t us);                            /* `servo deadband` bound */
bool     servo_trim_valid(const servo_trim_t *t);
uint16_t servo_clamp_us(int32_t us);                                /* into the safe window */
/* Pure mapping. Invalid trim -> the default trim is used. */
uint16_t servo_cr_pulse(const servo_trim_t *t, int8_t level, uint8_t duty_pct);

void servo_cr_init(servo_cr_t *s, const servo_trim_t *t);           /* output = neutral */
bool servo_cr_drive_level(servo_cr_t *s, int8_t dir_level, uint8_t duty_pct);
void servo_cr_off(servo_cr_t *s);                                   /* neutral */
/* New trim: only while stopped (returns false and changes nothing otherwise, or if the trim is invalid).
 * Applied at once to the idle (neutral) output. */
bool servo_cr_set_trim(servo_cr_t *s, const servo_trim_t *t);

#endif
