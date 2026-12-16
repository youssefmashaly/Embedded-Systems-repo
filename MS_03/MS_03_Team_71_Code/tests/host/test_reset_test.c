#include "reset_test.h"
#include "tuning.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    servo_cal_t cal;
    servo_cal_init_at(&cal, RESET_SERVO_CLOSED_US);
    assert(reset_test_ready(&cal, false, 0, true));
    assert(!reset_test_ready(&cal, false, 0, false));
    assert(servo_cal_begin_at(&cal, 1150, 500, 1150) == SC_OK);
    assert(reset_test_ready(&cal, true, 1150, true));
    assert(!reset_test_ready(&cal, true, 1100, true));
    {   /* holding CLOSED after a cycle (PWM on, calibration ended) may start the next test */
        servo_cal_t held = cal; servo_cal_abort(&held);
        assert(reset_test_ready(&held, true, 1150, true) && !reset_test_ready(&held, true, 1100, true));
    }
    reset_test_t t = {0};
    assert(reset_test_tick(&t, 10000, 1150) == 0); /* no startup motion */
    reset_test_start(&t, 0);
    uint16_t pulse = 1150;
    uint32_t open_at = 0, completed_at = 0;
    unsigned opening_steps = 0, closing_steps = 0;
    uint32_t last_close_step_at = 0, closed_cmd_at = 0;
    unsigned pushes = 0;
    for (uint32_t now = 0; now < 30000; now += 5) {
        int16_t step = reset_test_tick(&t, now, pulse);
        if (step) {
            assert(step == -5 || step == 5 || (step == 50 && pulse == 1100) ||
                   (step == (int16_t)RESET_SERVO_SEAT_PUSH_US && pulse == 1150) ||
                   (step == -(int16_t)RESET_SERVO_SEAT_PUSH_US && pulse == 1150 + RESET_SERVO_SEAT_PUSH_US));
            const uint16_t before = pulse;
            pulse = (uint16_t)((int32_t)pulse + step);
            assert(pulse >= 500 && pulse <= 1150 + RESET_SERVO_SEAT_PUSH_US);
            if (before >= 1150 && (step == (int16_t)RESET_SERVO_SEAT_PUSH_US ||
                                   step == -(int16_t)RESET_SERVO_SEAT_PUSH_US)) { pushes += step > 0; continue; }   /* seat pushes at the top */
            if (step < 0) opening_steps++;
            else {
                /* Slow lift: 60 ms in the first/last 50 us, 40 ms between. */
                if (closing_steps) {
                    const uint32_t gap = now - last_close_step_at;
                    assert(gap == (before == 1100 ? 300u : before < 550 ? 60u : 40u));
                }
                closing_steps++; last_close_step_at = now;
                if (pulse == 1150) closed_cmd_at = now;
            }
        }
        if (closed_cmd_at && t.phase != RESET_TEST_COMPLETED)
            assert(t.phase == RESET_TEST_CLOSING && (pulse == 1150 || pulse == 1150 + RESET_SERVO_SEAT_PUSH_US));
        if (t.phase == RESET_TEST_OPEN && !open_at) {
            open_at = now; assert(pulse == 500);
        }
        if (t.phase == RESET_TEST_COMPLETED) {
            completed_at = now; break;
        }
    }
    assert(opening_steps == 130 && closing_steps == 121); /* 120 x 5 us to 1100 + one 50 us seat */
    assert(pushes == RESET_SERVO_SEAT_PUSHES);             /* then short pushes, ending at exactly 1150 */
    assert(completed_at >= closed_cmd_at + 2000 && completed_at <= closed_cmd_at + 2010);
    assert(RESET_SERVO_TEST_HOLD_MS == 6000u);
    assert(pulse == 1150 && completed_at >= open_at + RESET_SERVO_TEST_HOLD_MS);
    assert(t.hold_started_ms == open_at);
    assert(!reset_test_active(&t));
    assert(!t.returning);

    /* Interlock while HOLDING DOWN: return to CLOSED with the same slow lift + seat, never OFF. */
    {
        reset_test_t r = {0};
        uint16_t p = 1150; bool returned = false; uint32_t now = 0;
        assert(!reset_test_return_up(&r, 0));                 /* IDLE: nothing to return */
        reset_test_start(&r, 0);
        assert(!reset_test_return_up(&r, 1));                 /* STARTED: GP14 still at CLOSED */
        for (now = 0; now < 60000; now += 5) {
            if (r.phase == RESET_TEST_HOLDING && !returned && now > r.hold_started_ms + 1000) {
                assert(p == 500 && reset_test_return_up(&r, now) && r.phase == RESET_TEST_CLOSING && r.returning);
                returned = true;
            }
            int16_t step = reset_test_tick(&r, now, p);
            if (returned) assert(step >= 0 || (step == -(int16_t)RESET_SERVO_SEAT_PUSH_US &&
                                               p == 1150 + RESET_SERVO_SEAT_PUSH_US)); /* UP, or a seat push ending */                  /* only UP after the interlock */
            p = (uint16_t)((int32_t)p + step);
            assert(p >= 500 && p <= 1150 + RESET_SERVO_SEAT_PUSH_US && r.phase != RESET_TEST_ABORTED);
            if (r.phase == RESET_TEST_COMPLETED) break;
        }
        assert(returned && r.phase == RESET_TEST_COMPLETED && p == 1150 && r.returning);
        assert(now < 8000u + 60000u);
    }
    /* Interlock early in OPENING (above the seat point): small steps straight back to CLOSED. */
    {
        reset_test_t r = {0};
        uint16_t p = 1150; bool returned = false;
        reset_test_start(&r, 0);
        for (uint32_t now = 0; now < 20000; now += 5) {
            if (r.phase == RESET_TEST_OPENING && p == 1120 && !returned) {
                assert(reset_test_return_up(&r, now)); returned = true;
            }
            int16_t step = reset_test_tick(&r, now, p);
            if (returned) assert(step == 0 || step == 5 || p >= 1150);   /* small steps up, then seat pushes */
            p = (uint16_t)((int32_t)p + step);
            assert(r.phase != RESET_TEST_ABORTED);
            if (r.phase == RESET_TEST_COMPLETED) break;
        }
        assert(returned && r.phase == RESET_TEST_COMPLETED && p == 1150);
    }

    reset_test_start(&t, completed_at + 1000);
    reset_test_abort(&t);
    assert(reset_test_tick(&t, completed_at + 5000, pulse) == 0);
    assert(RESET_SERVO_AUTOMATIC_ENABLED == 0);
    assert(DROP_SERVO_CLOSED_US == 2000 && DROP_SERVO_OPEN_US == 1000 && DROP_HOLD_MS == 5000);
    puts("smooth bounded 500us reset, slow lift, six-second hold, seat pushes, return, interlock returns UP, abort, GP15 regression PASS");
    return 0;
}
