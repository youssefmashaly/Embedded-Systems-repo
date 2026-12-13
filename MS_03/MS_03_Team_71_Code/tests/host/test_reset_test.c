#include "reset_test.h"
#include "tuning.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    servo_cal_t cal;
    servo_cal_init_at(&cal, RESET_SERVO_CLOSED_US);
    assert(!reset_test_ready(&cal, true, 1150, true)); /* inactive calibration */
    assert(reset_test_ready(&cal, false, 0, true)); /* explicit guarded first CLOSED pulse */
    assert(!reset_test_ready(&cal, false, 0, false)); /* motor/fault/gate/USB interlock */
    assert(servo_cal_begin_at(&cal, 1150, 600, 1150) == SC_OK);
    assert(!reset_test_ready(&cal, false, 1150, true)); /* inconsistent active cal with PWM OFF */
    assert(!reset_test_ready(&cal, true, 1150, false)); /* fault/motor/gate interlock */
    assert(!reset_test_ready(&cal, true, 1100, true)); /* never jump from unknown pulse */
    assert(reset_test_ready(&cal, true, 1150, true));
    reset_test_t t = {0};
    assert(t.phase == RESET_TEST_IDLE && !reset_test_active(&t));
    assert(reset_test_tick(&t, 10000, 1150) == 0); /* boot never emits a step */
    reset_test_start(&t, 0);
    assert(t.phase == RESET_TEST_STARTED && reset_test_tick(&t, 0, 1150) == 0);
    assert(reset_test_tick(&t, 299, 1150) == 0 && t.phase == RESET_TEST_STARTED);
    assert(reset_test_tick(&t, 300, 1150) == 0 && t.phase == RESET_TEST_OPENING);
    assert(reset_test_tick(&t, 499, 1150) == 0);
    uint16_t pulse = 1150;
    for (unsigned i = 1; i <= 11; ++i) {
        int16_t step = reset_test_tick(&t, i * 500, pulse);
        assert(step == -50 && servo_cal_step_reset(&cal, step, 600, 1150) == SC_OK);
        pulse = cal.current_us;
        assert(pulse >= 600 && pulse <= 1150);
    }
    assert(pulse == 600 && t.phase == RESET_TEST_OPEN);
    assert(t.hold_started_ms == 5500); /* hold measured from first 600 us command */
    assert(reset_test_tick(&t, 5799, pulse) == 0 && t.phase == RESET_TEST_OPEN);
    assert(reset_test_tick(&t, 5800, pulse) == 0 && t.phase == RESET_TEST_HOLDING);
    assert(reset_test_tick(&t, 10499, pulse) == 0 && t.phase == RESET_TEST_HOLDING);
    assert(reset_test_tick(&t, 10500, pulse) == 50 && t.phase == RESET_TEST_CLOSING);
    assert(servo_cal_step_reset(&cal, 50, 600, 1150) == SC_OK);
    pulse = cal.current_us;
    assert(pulse == 650); /* exactly 5000 ms of commanded 600 us pulse */
    for (unsigned i = 1; i <= 10; ++i) {
        int16_t step = reset_test_tick(&t, 10500 + i * 500, pulse);
        assert(step == 50 && servo_cal_step_reset(&cal, step, 600, 1150) == SC_OK);
        pulse = cal.current_us;
        assert(pulse >= 600 && pulse <= 1150);
    }
    assert(pulse == 1150 && t.phase == RESET_TEST_COMPLETED && !reset_test_active(&t));
    reset_test_start(&t, 20000);
    reset_test_abort(&t);
    assert(t.phase == RESET_TEST_ABORTED && !reset_test_active(&t));
    assert(reset_test_tick(&t, 30000, 1150) == 0); /* abort cannot rearm */
    assert(RESET_SERVO_AUTOMATIC_ENABLED == 0);
    assert(DROP_SERVO_CLOSED_US == 2000 && DROP_SERVO_OPEN_US == 1000 && DROP_HOLD_MS == 5000);
    puts("supervised first CLOSED pulse, 50us bounded steps, 5s hold, return, abort, GP15 regression PASS");
    return 0;
}
