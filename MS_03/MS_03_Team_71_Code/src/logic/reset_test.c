#include "reset_test.h"
#include "tuning.h"

bool reset_test_ready(const servo_cal_t *cal, bool pwm_active, uint16_t current_pulse,
                      bool context_safe)
{
    /* A supervised operator request may issue the first verified CLOSED pulse. An already
     * energized GP14 may only start from the exact CLOSED pulse and active calibration. */
    /* Holding CLOSED after a cycle (PWM on, calibration ended) is also a valid start. */
    return context_safe && (!pwm_active ? !cal->active :
           current_pulse == RESET_SERVO_CLOSED_US &&
           (!cal->active || cal->current_us == RESET_SERVO_CLOSED_US));
}

void reset_test_start(reset_test_t *t, uint32_t now_ms)
{
    t->phase = RESET_TEST_STARTED;
    t->last_step_ms = now_ms;
    t->hold_started_ms = 0;
    t->returning = false;
}

bool reset_test_return_up(reset_test_t *t, uint32_t now_ms)
{
    if (t->phase < RESET_TEST_OPENING || t->phase > RESET_TEST_CLOSING) return false;
    if (t->phase != RESET_TEST_CLOSING) t->last_step_ms = now_ms;
    t->phase = RESET_TEST_CLOSING;
    t->returning = true;
    return true;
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
        uint32_t interval = current_pulse >= RESET_SERVO_CLOSED_US - 50u ||
                            current_pulse <= RESET_SERVO_TEST_OPEN_US + 50u ?
                            RESET_SERVO_TEST_END_INTERVAL_MS : RESET_SERVO_TEST_SMOOTH_INTERVAL_MS;
        if (now_ms - t->last_step_ms < interval) return 0;
        if (current_pulse <= RESET_SERVO_TEST_OPEN_US ||
            current_pulse - RESET_SERVO_TEST_SMOOTH_STEP_US < RESET_SERVO_TEST_OPEN_US) {
            reset_test_abort(t); return 0;
        }
        t->last_step_ms = now_ms;
        if (current_pulse - RESET_SERVO_TEST_SMOOTH_STEP_US == RESET_SERVO_TEST_OPEN_US) {
            t->phase = RESET_TEST_OPEN;
            t->hold_started_ms = now_ms; /* five seconds start with the DOWN-endpoint command */
        }
        return -(int16_t)RESET_SERVO_TEST_SMOOTH_STEP_US;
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
            /* The first return step ends the five-second commanded OPEN hold. */
            t->last_step_ms = now_ms;
            return (int16_t)RESET_SERVO_TEST_CLOSE_STEP_US;
        }
        return 0;
    }
    if (t->phase == RESET_TEST_CLOSING) {
        if (current_pulse == RESET_SERVO_CLOSED_US ||
            current_pulse == RESET_SERVO_CLOSED_US + RESET_SERVO_SEAT_PUSH_US) {
            /* Keep commanding CLOSED so the servo finishes travel and seats under load, with
             * short pushes just past CLOSED (last_step_ms = start of the CLOSED lock). */
            const uint32_t in_lock = now_ms - t->last_step_ms;
            bool push = false;
            for (uint32_t k = 0; k < RESET_SERVO_SEAT_PUSHES; ++k) {
                const uint32_t at = RESET_SERVO_SEAT_PUSH_FIRST_MS + k * RESET_SERVO_SEAT_PUSH_PERIOD_MS;
                if (in_lock >= at && in_lock < at + RESET_SERVO_SEAT_PUSH_MS) push = true;
            }
            if (RESET_SERVO_SEAT_PUSH_US && push && current_pulse == RESET_SERVO_CLOSED_US)
                return (int16_t)RESET_SERVO_SEAT_PUSH_US;
            if (RESET_SERVO_SEAT_PUSH_US && !push && current_pulse != RESET_SERVO_CLOSED_US)
                return -(int16_t)RESET_SERVO_SEAT_PUSH_US;
            if (current_pulse == RESET_SERVO_CLOSED_US && in_lock >= RESET_SERVO_TEST_LOCK_MS)
                t->phase = RESET_TEST_COMPLETED;
            return 0;
        }
        /* Lift finished up to CLOSED - SEAT: let the servo catch up, then one firm
         * step to exactly CLOSED so the loaded gate is driven fully home. */
        if (current_pulse == RESET_SERVO_CLOSED_US - RESET_SERVO_TEST_SEAT_STEP_US) {
            if (now_ms - t->last_step_ms < RESET_SERVO_TEST_SEAT_SETTLE_MS) return 0;
            t->last_step_ms = now_ms; /* starts the CLOSED lock hold */
            return (int16_t)RESET_SERVO_TEST_SEAT_STEP_US;
        }
        /* Slow, low-current lift with a gentle departure from OPEN. */
        uint32_t interval = current_pulse < RESET_SERVO_TEST_OPEN_US + 50u ?
                            RESET_SERVO_TEST_END_INTERVAL_MS : RESET_SERVO_TEST_CLOSE_INTERVAL_MS;
        if (now_ms - t->last_step_ms < interval) return 0;
        if (current_pulse > RESET_SERVO_CLOSED_US - RESET_SERVO_TEST_SEAT_STEP_US) {
            /* Returned from early OPENING (above the seat point): finish in small steps. */
            if (current_pulse + RESET_SERVO_TEST_CLOSE_STEP_US > RESET_SERVO_CLOSED_US) {
                reset_test_abort(t); return 0;
            }
            t->last_step_ms = now_ms;
            return (int16_t)RESET_SERVO_TEST_CLOSE_STEP_US;
        }
        if (current_pulse + RESET_SERVO_TEST_CLOSE_STEP_US >
            RESET_SERVO_CLOSED_US - RESET_SERVO_TEST_SEAT_STEP_US) {
            reset_test_abort(t); return 0;
        }
        t->last_step_ms = now_ms;
        return (int16_t)RESET_SERVO_TEST_CLOSE_STEP_US;
    }
    return 0;
}

const char *reset_test_phase_name(reset_test_phase_t phase)
{
    static const char *const names[] = {"IDLE", "STARTED", "OPENING", "OPEN", "HOLDING",
                                       "CLOSING", "COMPLETED", "ABORTED"};
    return (unsigned)phase < sizeof names / sizeof names[0] ? names[phase] : "INVALID";
}
