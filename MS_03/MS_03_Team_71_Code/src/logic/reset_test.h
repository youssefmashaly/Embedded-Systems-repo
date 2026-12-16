#ifndef RESET_TEST_H
#define RESET_TEST_H
#include <stdbool.h>
#include <stdint.h>
#include "servo_cal.h"

typedef enum {
    RESET_TEST_IDLE = 0, RESET_TEST_STARTED, RESET_TEST_OPENING,
    RESET_TEST_OPEN, RESET_TEST_HOLDING, RESET_TEST_CLOSING,
    RESET_TEST_COMPLETED, RESET_TEST_ABORTED
} reset_test_phase_t;
typedef struct {
    reset_test_phase_t phase;
    uint32_t last_step_ms, hold_started_ms;
    bool returning;   /* interrupted by an interlock: finishing the lift to CLOSED, not aborted */
} reset_test_t;

bool reset_test_ready(const servo_cal_t *cal, bool pwm_active, uint16_t current_pulse,
                      bool context_safe);
void reset_test_start(reset_test_t *t, uint32_t now_ms);
int16_t reset_test_tick(reset_test_t *t, uint32_t now_ms, uint16_t current_pulse);
void reset_test_abort(reset_test_t *t);
/* Interlock during a cycle that may have moved the gate DOWN: instead of GP14 OFF (which would
 * leave the gate down), continue the same slow lift to CLOSED and keep it commanded there.
 * Returns false when there is nothing to return (not started moving / already done). */
bool reset_test_return_up(reset_test_t *t, uint32_t now_ms);
bool reset_test_active(const reset_test_t *t);
const char *reset_test_phase_name(reset_test_phase_t phase);
#endif
