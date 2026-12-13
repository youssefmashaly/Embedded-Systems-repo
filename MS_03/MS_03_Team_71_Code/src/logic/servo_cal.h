#ifndef SERVO_CAL_H
#define SERVO_CAL_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool active, marked_closed, marked_open;
    uint16_t current_us, closed_us, open_us;
} servo_cal_t;

typedef enum { SC_OK = 0, SC_NOT_ACTIVE, SC_ALREADY_ACTIVE, SC_RANGE, SC_STEP,
               SC_MARKS_MISSING, SC_NOT_AT_CLOSED, SC_INTERLOCK, SC_DISABLED,
               SC_KNOWN_STALL, SC_FIRST_PULSE_NOT_CLOSED, SC_STEP_WAIT } servo_cal_result_t;

void servo_cal_init(servo_cal_t *s);
void servo_cal_init_at(servo_cal_t *s, uint16_t reference_us); /* no hardware pulse */
servo_cal_result_t servo_cal_begin(servo_cal_t *s);
servo_cal_result_t servo_cal_begin_at(servo_cal_t *s, uint16_t first_us, uint16_t low, uint16_t high);
servo_cal_result_t servo_cal_reset_probe_pulse_check(uint16_t pulse_us);
servo_cal_result_t servo_cal_step(servo_cal_t *s, int16_t delta, uint16_t low, uint16_t high);
servo_cal_result_t servo_cal_step_reset(servo_cal_t *s, int16_t delta, uint16_t low, uint16_t high);
bool servo_cal_reset_step_dwell_ok(uint32_t now_ms, uint32_t previous_pulse_ms);
servo_cal_result_t servo_cal_mark(servo_cal_t *s, bool open);
servo_cal_result_t servo_cal_finish(servo_cal_t *s);
void servo_cal_abort(servo_cal_t *s);
bool servo_cal_context_ok(bool game_idle, bool fault, bool motor_busy,
                          bool gates_closed, bool test_busy);
const char *servo_cal_result_name(servo_cal_result_t r);
#endif
