/* test_rservo.c - `rservo ...` console logic for the MG996R RESET servo on GP14 (rservo_logic.c + actuator_logic.c). */
#include "tiny_test.h"
#include "rservo_logic.h"
#include "actuator_logic.h"
#include "tuning.h"

static const rsv_ctx_t OK_CTX = { true, false, false };

/* Run ticks every 10 ms from t0 to t1; returns the first non-NONE update result (or NONE).
 * *fwd_open / *fwd_closed count reset-gate events that WOULD be forwarded to the Supervisor. */
static rsv_result_t run(rservo_t *r, act_logic_t *a, const rsv_ctx_t *c, uint32_t t0, uint32_t t1,
                        int *fwd_open, int *fwd_closed, uint16_t *last_pulse)
{
    rsv_result_t first = RSV_R_NONE;
    for (uint32_t t = t0; t <= t1; t += 10) {
        act_events_t ev; act_pulse_t p;
        bool owned = rservo_owns_reset(r);
        act_logic_update(a, t, &ev);
        if (!owned) { *fwd_open += ev.opened[ACT_GATE_RESET]; *fwd_closed += ev.closed[ACT_GATE_RESET]; }
        rsv_result_t res = rservo_update(r, a, c, &ev, t, &p);
        if (p.set) { if (p.gate != ACT_GATE_RESET) *last_pulse = 0; else *last_pulse = p.pulse_us; }
        if (res != RSV_R_NONE && first == RSV_R_NONE) first = res;
    }
    return first;
}

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    rservo_t r; act_logic_t a; act_pulse_t p; act_events_t ev;
    int fo = 0, fc = 0; uint16_t last = 0;
    rservo_init(&r); act_logic_init(&a, 0);

    /* refusals: game, fault, motor, range, unknown */
    rsv_ctx_t game = OK_CTX;  game.game_idle = false;
    rsv_ctx_t fault = OK_CTX; fault.fault = true;
    rsv_ctx_t motor = OK_CTX; motor.motor_busy = true;
    CHECK(rservo_command(&r, &a, &game, RSV_CMD_CLOSED, 1500, 0, &p) == RSV_R_REFUSED_GAME && !p.set, "closed refused during a game");
    CHECK(rservo_command(&r, &a, &fault, RSV_CMD_OPEN, 1500, 0, &p) == RSV_R_REFUSED_FAULT && !p.set, "open refused with a fault");
    CHECK(rservo_command(&r, &a, &fault, RSV_CMD_TEST, 0, 0, &p) == RSV_R_REFUSED_FAULT && !p.set &&
          act_logic_pos(&a, ACT_GATE_RESET) == GATE_CLOSED, "test refused with a fault, gate untouched");
    CHECK(rservo_command(&r, &a, &game, RSV_CMD_TEST, 0, 0, &p) == RSV_R_REFUSED_GAME, "test refused during a game");
    CHECK(rservo_command(&r, &a, &motor, RSV_CMD_TEST, 0, 0, &p) == RSV_R_REFUSED_MOTOR, "test refused while motor busy");
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_CLOSED, RESET_SERVO_MIN_SAFE_US - 1, 0, &p) == RSV_R_REFUSED_RANGE && !p.set,
          "closed below the safe window refused");
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_OPEN, RESET_SERVO_MAX_SAFE_US + 1, 0, &p) == RSV_R_REFUSED_RANGE,
          "open above the safe window refused");
    CHECK(rservo_command(&r, &a, &OK_CTX, 99, 1500, 0, &p) == RSV_R_BAD_CMD, "unknown command refused");
    CHECK(act_logic_reset_closed_us(&a) == RESET_SERVO_CLOSED_US && act_logic_reset_open_us(&a) == RESET_SERVO_OPEN_US,
          "refusals change no trim");
    CHECK(act_logic_calibrate_gate(&a, ACT_GATE_RESET, 1500, 1550) &&
          act_logic_calibrate_gate(&a, ACT_GATE_DROP, 1500, 1450), "test fixture operator calibration");

    /* closed <us>: stored and sent to GP14 at once (identification sweep around 1500 us) */
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_CLOSED, 1500, 0, &p) == RSV_R_OK && p.set &&
          p.gate == ACT_GATE_RESET && p.pulse_us == 1500, "closed 1500 -> pulse 1500 on the reset gate now");
    CHECK(act_logic_reset_closed_us(&a) == 1500 && act_logic_pos(&a, ACT_GATE_RESET) == GATE_CLOSED,
          "closed trim stored, gate still CLOSED");
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_CLOSED, RESET_SERVO_MIN_SAFE_US, 0, &p) == RSV_R_OK &&
          p.pulse_us == RESET_SERVO_MIN_SAFE_US, "window edge accepted");
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_CLOSED, 1200, 0, &p) == RSV_R_OK, "closed 1200");
    /* open <us>: stored only */
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_OPEN, 1800, 0, &p) == RSV_R_OK && !p.set &&
          act_logic_reset_open_us(&a) == 1800 && act_logic_reset_closed_us(&a) == 1200, "open trim stored, nothing moves");

    /* test: OPEN -> hold -> CLOSE, events not forwarded, DONE once */
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_TEST, 0, 1000, &p) == RSV_R_TEST_STARTED && p.set &&
          p.gate == ACT_GATE_RESET && p.pulse_us == 1800, "test starts with the OPEN trim");
    CHECK(rservo_owns_reset(&r), "test owns the reset gate");
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_CLOSED, 1300, 1005, &p) == RSV_R_REFUSED_BUSY && !p.set &&
          act_logic_reset_closed_us(&a) == 1200, "trims refused while the test runs");
    uint32_t t_closed_cmd = 1000 + RESET_SERVO_TRAVEL_MS + RSERVO_TEST_HOLD_MS;
    CHECK(run(&r, &a, &OK_CTX, 1010, t_closed_cmd - 20, &fo, &fc, &last) == RSV_R_NONE &&
          act_logic_pos(&a, ACT_GATE_RESET) == GATE_OPEN, "open + holding");
    rsv_result_t res = run(&r, &a, &OK_CTX, t_closed_cmd - 10, t_closed_cmd + RESET_SERVO_TRAVEL_MS + 100, &fo, &fc, &last);
    CHECK(res == RSV_R_TEST_DONE && last == 1200 && act_logic_pos(&a, ACT_GATE_RESET) == GATE_CLOSED && !rservo_owns_reset(&r),
          "test closes with the CLOSED trim and reports DONE");
    CHECK(fo == 0 && fc == 0, "test gate events are not forwarded to the Supervisor");

    /* test refused when the drop gate is not closed (interlock) */
    CHECK(act_logic_command(&a, ACT_OP_OPEN_DROP, 10000, &p) == ACT_ACCEPTED, "drop opens (Supervisor)");
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_TEST, 0, 10010, &p) == RSV_R_REFUSED_GATES && !p.set &&
          act_logic_pos(&a, ACT_GATE_RESET) == GATE_CLOSED, "test refused while the drop gate is not CLOSED");
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_CLOSED, 1250, 10010, &p) == RSV_R_OK && p.pulse_us == 1250 &&
          p.gate == ACT_GATE_RESET, "closed trim still only drives the reset gate");
    act_logic_update(&a, 10000 + DROP_SERVO_TRAVEL_MS, &ev);
    (void)act_logic_command(&a, ACT_OP_CLOSE_DROP, 11000, &p);
    act_logic_update(&a, 11000 + DROP_SERVO_TRAVEL_MS, &ev);
    CHECK(act_logic_both_closed(&a), "both closed again");

    /* abort: a fault latches during HOLD -> gate commanded CLOSED, ABORTED reported */
    fo = fc = 0;
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_TEST, 0, 20000, &p) == RSV_R_TEST_STARTED, "test 2 starts");
    (void)run(&r, &a, &OK_CTX, 20010, 20000 + RESET_SERVO_TRAVEL_MS + 100, &fo, &fc, &last);
    CHECK(act_logic_pos(&a, ACT_GATE_RESET) == GATE_OPEN, "test 2 holding open");
    last = 0;
    res = run(&r, &a, &fault, 20000 + RESET_SERVO_TRAVEL_MS + 110, 20000 + 2 * RESET_SERVO_TRAVEL_MS + 200, &fo, &fc, &last);
    CHECK(res == RSV_R_TEST_ABORTED && last == 1250 && act_logic_pos(&a, ACT_GATE_RESET) == GATE_CLOSED,
          "fault during the test -> closed, ABORTED");
    CHECK(fo == 0 && fc == 0, "aborted test events not forwarded either");

    /* abort: game starts while OPENING */
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_TEST, 0, 30000, &p) == RSV_R_TEST_STARTED, "test 3 starts");
    last = 0;
    res = run(&r, &a, &game, 30010, 30010 + RESET_SERVO_TRAVEL_MS + 100, &fo, &fc, &last);
    CHECK(res == RSV_R_TEST_ABORTED && last == 1250 && act_logic_both_closed(&a), "game start during the test -> ABORTED, closed");

    /* preempt: Supervisor gate command during the test */
    CHECK(rservo_command(&r, &a, &OK_CTX, RSV_CMD_TEST, 0, 40000, &p) == RSV_R_TEST_STARTED, "test 4 starts");
    CHECK(rservo_preempt(&r, &a, 40050, &p) == RSV_R_TEST_ABORTED && p.set && p.pulse_us == 1250 &&
          act_logic_pos(&a, ACT_GATE_RESET) == GATE_CLOSING && !rservo_owns_reset(&r),
          "Supervisor command preempts: CLOSE commanded, gate handed back");
    CHECK(rservo_preempt(&r, &a, 40060, &p) == RSV_R_NONE && !p.set, "preempt when idle does nothing");
    fo = fc = 0;
    (void)run(&r, &a, &OK_CTX, 40060, 40060 + RESET_SERVO_TRAVEL_MS + 100, &fo, &fc, &last);
    CHECK(fc == 1 && fo == 0, "after a preempt the CLOSED event reaches the Supervisor (harmless: it sets 'closed')");

    /* names */
    CHECK(rsv_result_text(RSV_R_COUNT)[0] == '?' && rsv_phase_name(RSV_PH_HOLD)[0] == 'H' && rsv_cmd_name(RSV_CMD_TEST)[0] == 't',
          "names");
    CHECK(DROP_SERVO_CLOSED_US == 2000u && DROP_SERVO_OPEN_US == 1000u &&
          DROP_SERVO_ENDPOINTS_VERIFIED == 1u && DROP_HOLD_MS == 5000u && RESET_HOLD_MS == 3000u,
          "physically observed drop endpoints and both hold times");
    TT_END("test_rservo");
}
