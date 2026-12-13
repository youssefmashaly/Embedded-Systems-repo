#include "reset_test.h"
#include "tuning.h"

bool reset_test_ready(const servo_cal_t *cal, bool pwm_active, uint16_t current_pulse,
                      bool context_safe)
{
    /* A supervised operator request may issue the first verified CLOSED pulse. An already
     * energized GP14 may only start from the exact CLOSED pulse and active calibration. */
    return context_safe && (!pwm_active ? !cal->active :
           cal->active && cal->current_us == RESET_SERVO_CLOSED_US &&
           current_pulse == RESET_SERVO_CLOSED_US);
}

void reset_test_start(reset_test_t *t, uint32_t now_ms)
{
    t->phase = RESET_TEST_STARTED;
    t->last_step_ms = now_ms;
    t->hold_started_ms = 0;
}

bool reset_test_active(const reset_test_t *t)
{ return t->phase >= RESET_TEST_STARTED && t->phase <= RESET_TEST_CLOSING; }

void reset_test_abort(reset_test_t *t) { t->phase = RESET_TEST_ABORTED; }

int16_t reset_test_tick(reset_test_t *t, uint32_t now_ms, uint16_t current_pulse)
{
    if (t->phase == RESET_TEST_STARTED) {
        if (now_ms - t->last_step_ms >= RESET_SERVO_TEST_PHASE_REPORT_MS)
            t->phase = RESET_TEST_OPENING;
        return 0;
    }
    if (t->phase == RESET_TEST_OPENING) {
        if (now_ms - t->last_step_ms < RESET_SERVO_EXPERIMENTAL_STEP_DWELL_MS) return 0;
        if (current_pulse <= RESET_SERVO_TEST_OPEN_US ||
            current_pulse - RESET_SERVO_EXPERIMENTAL_STEP_US < RESET_SERVO_TEST_OPEN_US) {
            reset_test_abort(t); return 0;
        }
        t->last_step_ms = now_ms;
        if (current_pulse - RESET_SERVO_EXPERIMENTAL_STEP_US == RESET_SERVO_TEST_OPEN_US) {
            t->phase = RESET_TEST_OPEN;
            t->hold_started_ms = now_ms; /* five seconds start with the 600 us command */
        }
        return -(int16_t)RESET_SERVO_EXPERIMENTAL_STEP_US;
    }
    if (t->phase == RESET_TEST_OPEN) {
        if (current_pulse != RESET_SERVO_TEST_OPEN_US) { reset_test_abort(t); return 0; }
        if (now_ms - t->last_step_ms < RESET_SERVO_TEST_PHASE_REPORT_MS) return 0;
        t->phase = RESET_TEST_HOLDING;
        return 0;
    }
    if (t->phase == RESET_TEST_HOLDING) {
        if (now_ms - t->hold_started_ms >= RESET_SERVO_TEST_HOLD_MS) {
            if (current_pulse != RESET_SERVO_TEST_OPEN_US) {
                reset_test_abort(t); return 0;
            }
            t->phase = RESET_TEST_CLOSING;
            t->last_step_ms = now_ms;
            /* The first return step ends the five-second commanded OPEN hold. */
            return (int16_t)RESET_SERVO_EXPERIMENTAL_STEP_US;
        }
        return 0;
    }
    if (t->phase == RESET_TEST_CLOSING) {
        if (now_ms - t->last_step_ms < RESET_SERVO_EXPERIMENTAL_STEP_DWELL_MS) return 0;
        if (current_pulse >= RESET_SERVO_CLOSED_US ||
            current_pulse + RESET_SERVO_EXPERIMENTAL_STEP_US > RESET_SERVO_CLOSED_US) {
            reset_test_abort(t); return 0;
        }
        t->last_step_ms = now_ms;
        if (current_pulse + RESET_SERVO_EXPERIMENTAL_STEP_US == RESET_SERVO_CLOSED_US)
            t->phase = RESET_TEST_COMPLETED;
        return (int16_t)RESET_SERVO_EXPERIMENTAL_STEP_US;
    }
    return 0;
}

const char *reset_test_phase_name(reset_test_phase_t phase)
{
    static const char *const names[] = {"IDLE", "STARTED", "OPENING", "OPEN", "HOLDING",
                                       "CLOSING", "COMPLETED", "ABORTED"};
    return (unsigned)phase < sizeof names / sizeof names[0] ? names[phase] : "INVALID";
}
