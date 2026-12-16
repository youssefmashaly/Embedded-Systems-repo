/* Host test: gate state machines (travel estimates), never-both-open interlock, tone sequencer. */
#include "tiny_test.h"
#include "actuator_logic.h"
#include "tuning.h"

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    act_logic_t a; act_pulse_t p; act_events_t ev;
    act_logic_init(&a, 0);
    CHECK(act_logic_both_closed(&a), "boot: both closed");
    CHECK(act_logic_gate_calibrated(&a, ACT_GATE_DROP) &&
          act_logic_drop_closed_us(&a) == 2000 && act_logic_drop_open_us(&a) == 1000 &&
          !act_logic_gate_calibrated(&a, ACT_GATE_RESET),
          "boot: measured drop endpoints persist, reset remains disabled");
    CHECK(act_logic_command(&a, ACT_OP_OPEN_DROP, 10, &p) == ACT_ACCEPTED &&
          p.gate == ACT_GATE_DROP && p.pulse_us == 1000,
          "normal drop opens LEFT at the persisted endpoint");
    act_logic_update(&a, 10 + DROP_SERVO_TRAVEL_MS, &ev);
    CHECK(ev.opened[ACT_GATE_DROP] && DROP_HOLD_MS == 5000u,
          "drop reaches open state and the configured hold is five seconds");
    CHECK(act_logic_command(&a, ACT_OP_CLOSE_DROP, 10 + DROP_SERVO_TRAVEL_MS + DROP_HOLD_MS, &p) ==
          ACT_ACCEPTED && p.gate == ACT_GATE_DROP && p.pulse_us == 2000,
          "normal drop returns to the persisted closed endpoint");
    act_logic_init(&a, 0); /* custom interlock tests below use an independent fixture */
    CHECK(act_logic_calibrate_gate(&a, ACT_GATE_DROP, 1500, 1550) &&
          act_logic_calibrate_gate(&a, ACT_GATE_RESET, 1500, 1450), "operator-marked test endpoints");

    CHECK(act_logic_command(&a, ACT_OP_OPEN_DROP, 100, &p) == ACT_ACCEPTED && p.set &&
          p.gate == ACT_GATE_DROP && p.pulse_us == 1550, "open drop -> drop pulse OPEN");
    CHECK(!act_logic_both_closed(&a), "drop opening: not both closed");
    CHECK(act_logic_command(&a, ACT_OP_OPEN_RESET, 110, &p) == ACT_REFUSED_INTERLOCK && !p.set,
          "open reset while drop not closed -> REFUSED (never both open)");
    act_logic_update(&a, 100 + DROP_SERVO_TRAVEL_MS - 1, &ev);
    CHECK(!ev.opened[ACT_GATE_DROP] && act_logic_pos(&a, ACT_GATE_DROP) == GATE_OPENING, "not open before travel estimate");
    act_logic_update(&a, 100 + DROP_SERVO_TRAVEL_MS, &ev);
    CHECK(ev.opened[ACT_GATE_DROP] && act_logic_pos(&a, ACT_GATE_DROP) == GATE_OPEN, "open after travel estimate (one event)");
    act_logic_update(&a, 2000, &ev);
    CHECK(!ev.opened[ACT_GATE_DROP], "opened event is reported once");
    CHECK(act_logic_command(&a, ACT_OP_OPEN_DROP, 2000, &p) == ACT_NOOP, "open while open -> NOOP");
    CHECK(act_logic_command(&a, ACT_OP_CLOSE_DROP, 6000, &p) == ACT_ACCEPTED && p.pulse_us == 1500,
          "close drop -> CLOSED pulse");
    CHECK(act_logic_command(&a, ACT_OP_OPEN_RESET, 6100, &p) == ACT_REFUSED_INTERLOCK, "reset still refused while drop CLOSING");
    act_logic_update(&a, 6000 + DROP_SERVO_TRAVEL_MS, &ev);
    CHECK(ev.closed[ACT_GATE_DROP] && act_logic_both_closed(&a), "drop closed -> both closed");
    CHECK(act_logic_command(&a, ACT_OP_OPEN_RESET, 7000, &p) == ACT_ACCEPTED && p.gate == ACT_GATE_RESET &&
          p.pulse_us == 1450, "reset may open once drop is closed");
    CHECK(act_logic_command(&a, ACT_OP_OPEN_DROP, 7001, &p) == ACT_REFUSED_INTERLOCK, "drop refused while reset open");
    CHECK(act_logic_command(&a, ACT_OP_CLOSE_RESET, 7200, &p) == ACT_ACCEPTED, "close during OPENING is allowed (safe direction)");
    act_logic_update(&a, 7200 + RESET_SERVO_TRAVEL_MS, &ev);
    CHECK(ev.closed[ACT_GATE_RESET] && !ev.opened[ACT_GATE_RESET] && act_logic_both_closed(&a), "reset closed");
    CHECK(act_logic_command(&a, ACT_OP_TONE, 0, &p) == ACT_REFUSED_BAD_OP, "tone is not a gate op");

    /* reset-servo RAM trims (MG996R on GP14): only the RESET gate's pulses change; DROP keeps its constants */
    act_logic_init(&a, 0);
    CHECK(act_logic_reset_closed_us(&a) == RESET_SERVO_CLOSED_US && act_logic_reset_open_us(&a) == RESET_SERVO_OPEN_US,
          "boot: reset trims = tuning.h defaults");
    CHECK(act_logic_reset_closed_us(&a) == 1150u && act_logic_reset_open_us(&a) == 1150u &&
          !act_logic_gate_calibrated(&a, ACT_GATE_RESET),
          "observed reset CLOSED is stored; OPEN remains a disabled placeholder");
    CHECK(!act_logic_set_reset_pulses(&a, RESET_SERVO_MIN_SAFE_US - 1, RESET_SERVO_OPEN_US) &&
          !act_logic_set_reset_pulses(&a, RESET_SERVO_CLOSED_US, RESET_SERVO_MAX_SAFE_US + 1) &&
          act_logic_reset_closed_us(&a) == RESET_SERVO_CLOSED_US && act_logic_reset_open_us(&a) == RESET_SERVO_OPEN_US,
          "trims outside the safe window are refused and change nothing");
    CHECK(act_logic_calibrate_gate(&a, ACT_GATE_DROP, 1500, 1550) &&
          act_logic_calibrate_gate(&a, ACT_GATE_RESET, 1500, 1450), "recalibrate after fresh boot");
    CHECK(act_logic_set_reset_pulses(&a, 1234, 1777), "trims inside the window are accepted");
    CHECK(act_logic_command(&a, ACT_OP_OPEN_RESET, 10, &p) == ACT_ACCEPTED && p.pulse_us == 1777, "open uses the open trim");
    CHECK(act_logic_command(&a, ACT_OP_CLOSE_RESET, 20, &p) == ACT_ACCEPTED && p.pulse_us == 1234, "close uses the closed trim");
    act_logic_update(&a, 20 + RESET_SERVO_TRAVEL_MS, &ev);
    CHECK(act_logic_command(&a, ACT_OP_OPEN_DROP, 2000, &p) == ACT_ACCEPTED && p.pulse_us == 1550 &&
          p.gate == ACT_GATE_DROP, "drop open pulse unchanged by reset trims");
    CHECK(act_logic_command(&a, ACT_OP_CLOSE_DROP, 2100, &p) == ACT_ACCEPTED && p.pulse_us == 1500,
          "drop closed pulse unchanged by reset trims");

    /* Pure-logic endpoint mapping: does not enable GP14 or claim a measured OPEN angle. */
    act_logic_init(&a, 0);
    CHECK(act_logic_calibrate_gate(&a, ACT_GATE_RESET, 1150, 1000),
          "operator endpoint mapping can be represented independently in logic");
    CHECK(act_logic_command(&a, ACT_OP_OPEN_RESET, 10, &p) == ACT_ACCEPTED &&
          p.gate == ACT_GATE_RESET && p.pulse_us == 1000,
          "decreasing reset pulse maps to logical DOWN opening");
    CHECK(act_logic_command(&a, ACT_OP_CLOSE_RESET, 20, &p) == ACT_ACCEPTED &&
          p.gate == ACT_GATE_RESET && p.pulse_us == 1150,
          "logical reset closure returns to measured 1150 us reference");

    /* tone sequencer: WIN = f1 150 ms, gap 100 ms, f2 250 ms, then silence */
    tone_seq_t t; uint32_t hz = 99;
    tone_seq_init(&t);
    CHECK(!tone_seq_update(&t, 0, &hz), "idle sequencer: no output change");
    tone_seq_start(&t, TONE_WIN, 1000);
    CHECK(tone_seq_update(&t, 1000, &hz) && hz == TONE_WIN_F1_HZ, "win step 1 frequency");
    CHECK(!tone_seq_update(&t, 1000 + TONE_WIN_T1_MS - 1, &hz), "no change inside step 1");
    CHECK(tone_seq_update(&t, 1000 + TONE_WIN_T1_MS, &hz) && hz == 0, "gap = silent");
    CHECK(tone_seq_update(&t, 1000 + TONE_WIN_T1_MS + TONE_WIN_GAP_MS, &hz) && hz == TONE_WIN_F2_HZ, "win step 2");
    CHECK(tone_seq_update(&t, 1000 + TONE_WIN_T1_MS + TONE_WIN_GAP_MS + TONE_WIN_T2_MS, &hz) && hz == 0 && !t.active,
          "win ends silent");
    tone_seq_start(&t, TONE_LOSE, 5000);
    CHECK(tone_seq_update(&t, 5000, &hz) && hz == TONE_LOSE_F1_HZ, "lose differs from win (step 1)");
    tone_seq_start(&t, TONE_FAULT, 5100);
    CHECK(tone_seq_update(&t, 5100, &hz) && hz == TONE_FAULT_HZ, "a new tone replaces the running one");
    tone_seq_start(&t, TONE_CAMERA, 6000);
    CHECK(tone_seq_update(&t, 6000, &hz) && hz == TONE_CAMERA_HZ, "camera error uses its own pattern");
    CHECK(tone_seq_update(&t, 6000 + TONE_CAMERA_MS, &hz) && hz == 0, "camera error has a silent gap");
    CHECK(tone_seq_update(&t, 6000 + TONE_CAMERA_MS + TONE_CAMERA_GAP_MS, &hz) && hz == TONE_CAMERA_HZ,
          "camera error second pulse");
    CHECK(TONE_WIN_F1_HZ != TONE_LOSE_F1_HZ && TONE_WIN_F2_HZ != TONE_LOSE_F2_HZ, "win and lose are distinct");
    /* drop re-open kicks: OPEN except short back-offs toward CLOSED, never outside the range */
    {
        const uint16_t o = DROP_SERVO_OPEN_US, c = DROP_SERVO_CLOSED_US;
        unsigned backs = 0; bool prev_back = false, in_range = true;
        for (uint32_t t = 0; t < DROP_HOLD_MS; t += 10) {
            uint16_t p = act_drop_kick_pulse_us(o, c, t);
            bool back = p != o;
            if (back && !prev_back) backs++;
            prev_back = back;
            if (p < (o < c ? o : c) || p > (o < c ? c : o)) in_range = false;
        }
        CHECK(backs == DROP_KICK_COUNT, "drop hold repeats OPEN with DROP_KICK_COUNT kicks");
        CHECK(in_range, "kick pulses stay inside the verified CLOSED..OPEN range");
        CHECK(act_drop_kick_pulse_us(o, c, 0) == o, "hold starts OPEN");
        CHECK(act_drop_kick_pulse_us(o, c, DROP_KICK_FIRST_MS) == (uint16_t)(o + DROP_KICK_BACK_US),
              "kick backs off toward CLOSED (higher pulse)");
        CHECK(act_drop_kick_pulse_us(o, c, DROP_KICK_FIRST_MS + DROP_KICK_BACK_MS) == o, "then OPEN again");
        CHECK(act_drop_kick_pulse_us(o, c, DROP_HOLD_MS - 1000u) == o, "gate ends the hold OPEN");
        CHECK(act_drop_kick_pulse_us(2000, 1000, DROP_KICK_FIRST_MS) == 2000 - DROP_KICK_BACK_US,
              "mirrored servo backs off the other way");
        CHECK(act_drop_kick_pulse_us(1000, 1100, DROP_KICK_FIRST_MS) == 1050, "short span: back-off half the span");
        unsigned pushes = 0; bool prev = false, toward_open = false;
        for (uint32_t t = 0; t < 5000; t += 10) {
            uint16_t p = act_drop_close_push_us(o, c, t);
            if (p != c && !prev) pushes++;
            prev = p != c;
            if (p != c && p != c + DROP_CLOSE_PUSH_US) toward_open = true;
        }
        CHECK(pushes == DROP_CLOSE_PUSHES && !toward_open, "close pushes go only past CLOSED, away from OPEN");
        CHECK(act_drop_close_push_us(o, c, 0) == c && act_drop_close_push_us(o, c, 5000) == c, "then CLOSED");
        CHECK(act_drop_close_push_us(2000, 1000, DROP_CLOSE_PUSH_FIRST_MS) == 1000 - DROP_CLOSE_PUSH_US,
              "mirrored servo pushes the other way");
    }
    TT_END("test_actuators");
}
