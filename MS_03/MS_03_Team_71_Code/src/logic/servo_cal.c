#include "servo_cal.h"
#include "tuning.h"

void servo_cal_init(servo_cal_t *s)
{
    servo_cal_init_at(s, SERVO_CAL_CENTER_US);
}
void servo_cal_init_at(servo_cal_t *s, uint16_t reference_us)
{ *s = (servo_cal_t){ .current_us = reference_us, .closed_us = reference_us, .open_us = reference_us }; }
servo_cal_result_t servo_cal_begin(servo_cal_t *s)
{
    if (s->active) return SC_ALREADY_ACTIVE;
    servo_cal_init(s);
    s->active = true;
    return SC_OK;
}
servo_cal_result_t servo_cal_begin_at(servo_cal_t *s, uint16_t first_us, uint16_t low, uint16_t high)
{
    if (s->active) return SC_ALREADY_ACTIVE;
    if (first_us < low || first_us > high) return SC_RANGE;
    *s = (servo_cal_t){ .active = true, .current_us = first_us,
                        .closed_us = first_us, .open_us = first_us };
    return SC_OK;
}
servo_cal_result_t servo_cal_reset_probe_pulse_check(uint16_t pulse_us)
{
    if (pulse_us == RESET_SERVO_KNOWN_UP_STALL_US) return SC_KNOWN_STALL;
    if (pulse_us < RESET_SERVO_MIN_SAFE_US || pulse_us > RESET_SERVO_PROBE_MAX_US) return SC_RANGE;
    if (RESET_SERVO_EXPERIMENTAL_600US_ENABLED && pulse_us != RESET_SERVO_CLOSED_US)
        return SC_FIRST_PULSE_NOT_CLOSED;
    return SC_OK;
}
static servo_cal_result_t step_bounded(servo_cal_t *s, int16_t delta, uint16_t low,
                                       uint16_t high, bool reset)
{
    if (!s->active) return SC_NOT_ACTIVE;
    bool fine = delta == (int16_t)RESET_SERVO_FINE_STEP_US ||
                delta == -(int16_t)RESET_SERVO_FINE_STEP_US;
    bool coarse = delta == (int16_t)SERVO_CAL_STEP_US ||
                  delta == -(int16_t)SERVO_CAL_STEP_US;
    if (reset ? !(RESET_SERVO_EXPERIMENTAL_600US_ENABLED ? coarse : (fine || coarse)) : !coarse)
        return SC_STEP;
    int32_t next = (int32_t)s->current_us + delta;
    if (next < low || next > high) return SC_RANGE;
    s->current_us = (uint16_t)next;
    return SC_OK;
}
servo_cal_result_t servo_cal_step(servo_cal_t *s, int16_t delta, uint16_t low, uint16_t high)
{ return step_bounded(s, delta, low, high, false); }
servo_cal_result_t servo_cal_step_reset(servo_cal_t *s, int16_t delta, uint16_t low, uint16_t high)
{ return step_bounded(s, delta, low, high, true); }
bool servo_cal_reset_step_dwell_ok(uint32_t now_ms, uint32_t previous_pulse_ms)
{ return (uint32_t)(now_ms - previous_pulse_ms) >= RESET_SERVO_EXPERIMENTAL_STEP_DWELL_MS; }
servo_cal_result_t servo_cal_mark(servo_cal_t *s, bool open)
{
    if (!s->active) return SC_NOT_ACTIVE;
    if (open) { s->open_us = s->current_us; s->marked_open = true; }
    else { s->closed_us = s->current_us; s->marked_closed = true; }
    return SC_OK;
}
servo_cal_result_t servo_cal_finish(servo_cal_t *s)
{
    if (!s->active) return SC_NOT_ACTIVE;
    if (!s->marked_closed || !s->marked_open || s->closed_us == s->open_us) return SC_MARKS_MISSING;
    if (s->current_us != s->closed_us) return SC_NOT_AT_CLOSED;
    s->active = false;
    return SC_OK;
}
void servo_cal_abort(servo_cal_t *s) { s->active = false; }
bool servo_cal_context_ok(bool game_idle, bool fault, bool motor_busy,
                          bool gates_closed, bool test_busy)
{
    return game_idle && !fault && !motor_busy && gates_closed && !test_busy;
}
const char *servo_cal_result_name(servo_cal_result_t r)
{
    static const char *const names[] = { "OK", "NOT_ACTIVE", "ALREADY_ACTIVE", "OUT_OF_RANGE",
        "STEP_NOT_ALLOWED_IN_CURRENT_SERVO_MODE", "MARK_BOTH_ENDPOINTS", "STEP_BACK_TO_CLOSED_FIRST", "INTERLOCK",
        "ATTACHED_RESET_PROBE_DISABLED", "KNOWN_UP_STALL_PULSE_REFUSED",
        "FIRST_PULSE_MUST_BE_VERIFIED_CLOSED_1150_US", "WAIT_BEFORE_NEXT_RESET_STEP" };
    return (unsigned)r < sizeof names / sizeof names[0] ? names[r] : "INVALID";
}
