#include "tiny_test.h"
#include "servo_cal.h"
#include "actuator_logic.h"
#include "tuning.h"

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    servo_cal_t d, r; act_logic_t a; act_pulse_t p;
    servo_cal_init(&d); servo_cal_init(&r); act_logic_init(&a, 0);
    CHECK(d.current_us == 1500 && r.current_us == 1500, "both start at center");
    servo_cal_init_at(&r, RESET_SERVO_CLOSED_US);
    CHECK(r.current_us == 1150 && r.closed_us == 1150 && r.open_us == 1150 && !r.active,
          "verified CLOSED is a RAM reference only and does not arm GP14");
    CHECK(act_logic_gate_calibrated(&a, ACT_GATE_DROP) &&
          act_logic_drop_closed_us(&a) == 2000 && act_logic_drop_open_us(&a) == 1000 &&
          act_logic_command(&a, ACT_OP_OPEN_DROP, 0, &p) == ACT_ACCEPTED && p.set &&
          p.gate == ACT_GATE_DROP && p.pulse_us == 1000,
          "verified drop endpoints persist and opening uses 1000 us");
    act_logic_init(&a, 0); /* Reset the logic fixture after the opening command. */
    CHECK(act_logic_command(&a, ACT_OP_OPEN_RESET, 0, &p) == ACT_REFUSED_UNCALIBRATED && !p.set,
          "reset cannot open before operator calibration");
    CHECK(servo_cal_step(&d, 50, 1000, 2000) == SC_NOT_ACTIVE, "step outside mode refused");
    CHECK(servo_cal_context_ok(true, false, false, true, false), "idle HOMING/IDLE context allowed");
    CHECK(RESET_SERVO_ATTACHED_PROBE_ENABLED == 1 && RESET_SERVO_AUTOMATIC_ENABLED == 0 &&
          RESET_SERVO_EXPERIMENTAL_600US_ENABLED == 1 && RESET_SERVO_MIN_SAFE_US == 500 &&
          RESET_SERVO_PROBE_MAX_US == 1150 && RESET_SERVO_EXPERIMENTAL_STEP_US == 50 &&
          RESET_SERVO_POSITIONAL_VERIFIED == 0 && RESET_SERVO_DOWN_TRAVEL_VERIFIED == 0,
          "explicit 600 us bench probe enabled, automatic movement still disabled");
    CHECK(servo_cal_reset_probe_pulse_check(1500) == SC_KNOWN_STALL &&
          servo_cal_reset_probe_pulse_check(1150) == SC_OK &&
          servo_cal_reset_probe_pulse_check(1200) == SC_RANGE &&
          servo_cal_reset_probe_pulse_check(700) == SC_FIRST_PULSE_NOT_CLOSED &&
          servo_cal_reset_probe_pulse_check(600) == SC_FIRST_PULSE_NOT_CLOSED &&
          servo_cal_reset_probe_pulse_check(550) == SC_FIRST_PULSE_NOT_CLOSED &&
          servo_cal_reset_probe_pulse_check(500) == SC_FIRST_PULSE_NOT_CLOSED &&
          servo_cal_reset_probe_pulse_check(450) == SC_RANGE,
          "first pulse must be 1150; UP, 1500 stall, and below-500 requests refused");
    CHECK(!servo_cal_reset_step_dwell_ok(1499, 1000) &&
          servo_cal_reset_step_dwell_ok(1500, 1000) &&
          servo_cal_reset_step_dwell_ok(10, UINT32_MAX - 499),
          "rapid RESET steps refused; 500 ms dwell handles timer wrap");
    CHECK(servo_cal_begin_at(&r, 450, RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US) == SC_RANGE && !r.active,
          "below-500 first pulse cannot start calibration");
    CHECK(servo_cal_begin_at(&r, RESET_SERVO_CLOSED_US, RESET_SERVO_MIN_SAFE_US,
                             RESET_SERVO_PROBE_MAX_US) == SC_OK && r.current_us == 1150,
          "manual reset probe starts at the physically observed CLOSED pulse");
    CHECK(servo_cal_step_reset(&r, 50, RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US) == SC_RANGE &&
          r.current_us == 1150, "experimental RESET refuses UP movement past CLOSED");
    CHECK(servo_cal_step_reset(&r, -50, RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US) == SC_OK &&
          r.current_us == 1100,
          "one 50 us step decreases pulse toward DOWN");
    CHECK(servo_cal_step_reset(&r, 50, RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US) == SC_OK &&
          r.current_us == 1150,
          "one 50 us step returns to observed CLOSED pulse");
    CHECK(servo_cal_step_reset(&r, -10, RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US) == SC_STEP,
          "arbitrary RESET step refused");
    CHECK(servo_cal_step_reset(&r, -25, RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US) == SC_STEP &&
          r.current_us == 1150, "experimental RESET path refuses 25 us steps");
    for (unsigned i = 0; i < 13; ++i)
        CHECK(servo_cal_step_reset(&r, -50, RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US) == SC_OK,
              "one manually modeled 50 us decrement stays within experimental range");
    CHECK(r.current_us == 500, "13 distinct 50 us steps reach 500 from verified 1150");
    CHECK(servo_cal_step_reset(&r, -50, RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US) == SC_RANGE &&
          r.current_us == 500,
          "below-500 RESET pulse refused in experimental mode");
    CHECK(servo_cal_step_reset(&r, 50, RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US) == SC_OK &&
          r.current_us == 550, "one 50 us return step works");
    servo_cal_abort(&r);
    CHECK(!servo_cal_context_ok(false, false, false, true, false), "game interlock");
    CHECK(!servo_cal_context_ok(true, true, false, true, false), "fault interlock");
    CHECK(!servo_cal_context_ok(true, false, true, true, false), "motor interlock");
    CHECK(!servo_cal_context_ok(true, false, false, false, false), "open gate interlock");
    CHECK(!servo_cal_context_ok(true, false, false, true, true), "other servo test interlock");
    CHECK(servo_cal_begin(&d) == SC_OK && servo_cal_mark(&d, false) == SC_OK, "drop begin and mark closed");
    CHECK(servo_cal_step(&d, -500, 1000, 2000) == SC_STEP && d.current_us == 1500, "large jump refused");
    CHECK(servo_cal_step(&d, -50, 1000, 2000) == SC_OK && d.current_us == 1450, "negative direction");
    CHECK(servo_cal_mark(&d, true) == SC_OK && servo_cal_finish(&d) == SC_NOT_AT_CLOSED,
          "must step back before arming");
    CHECK(servo_cal_step(&d, 50, 1000, 2000) == SC_OK && servo_cal_finish(&d) == SC_OK,
          "positive direction returns to closed");
    CHECK(act_logic_calibrate_gate(&a, ACT_GATE_DROP, d.closed_us, d.open_us) &&
          act_logic_command(&a, ACT_OP_OPEN_DROP, 10, &p) == ACT_ACCEPTED &&
          p.gate == ACT_GATE_DROP && p.pulse_us == 1450, "drop open uses negative pulse direction");
    CHECK(act_logic_command(&a, ACT_OP_CLOSE_DROP, 20, &p) == ACT_ACCEPTED && p.pulse_us == 1500,
          "drop returns to marked closed");
    act_events_t ev; act_logic_update(&a, 20 + DROP_SERVO_TRAVEL_MS, &ev);
    CHECK(servo_cal_begin(&r) == SC_OK && servo_cal_mark(&r, false) == SC_OK, "reset independent begin");
    CHECK(servo_cal_step(&r, 50, 1000, 2000) == SC_OK && servo_cal_mark(&r, true) == SC_OK,
          "reset can use positive pulse direction");
    CHECK(servo_cal_step(&r, -50, 1000, 2000) == SC_OK && servo_cal_finish(&r) == SC_OK,
          "reset return to closed");
    CHECK(act_logic_calibrate_gate(&a, ACT_GATE_RESET, r.closed_us, r.open_us) &&
          act_logic_command(&a, ACT_OP_OPEN_RESET, 1000, &p) == ACT_ACCEPTED &&
          p.gate == ACT_GATE_RESET && p.pulse_us == 1550, "reset open uses positive pulse direction");
    CHECK(act_logic_drop_open_us(&a) == 1450 && act_logic_reset_open_us(&a) == 1550,
          "channels remain independent");
    CHECK(servo_cal_begin(&d) == SC_OK && servo_cal_step(&d, -50, 1500, 1550) == SC_RANGE,
          "per-gate safe bound enforced");
    CHECK(servo_cal_step(&d, 50, 1450, 1500) == SC_RANGE && d.current_us == 1500,
          "upper safe bound enforced without changing pulse");
    CHECK(servo_cal_finish(&d) == SC_MARKS_MISSING, "missing endpoint marks cannot arm");
    servo_cal_abort(&d);
    CHECK(!d.active && servo_cal_step(&d, 50, 1000, 2000) == SC_NOT_ACTIVE,
          "abort disables further pulse changes");
    CHECK(servo_cal_begin_at(&d, DROP_SERVO_CLOSED_US, DROP_SERVO_MIN_SAFE_US,
                             DROP_SERVO_MAX_SAFE_US) == SC_OK && d.current_us == 2000,
          "production drop recalibration starts at the verified closed pulse");
    CHECK(servo_cal_step(&d, 50, DROP_SERVO_MIN_SAFE_US, DROP_SERVO_MAX_SAFE_US) == SC_RANGE &&
          d.current_us == 2000,
          "drop cannot step past the verified upper endpoint");
    CHECK(servo_cal_step(&d, -50, DROP_SERVO_MIN_SAFE_US, DROP_SERVO_MAX_SAFE_US) == SC_OK &&
          d.current_us == 1950,
          "drop can make one small step toward its observed opening direction");
    servo_cal_abort(&d);
    CHECK(DROP_HOLD_MS == 5000 && RESET_HOLD_MS == 3000 && SERVO_PWM_PERIOD_US == 20000,
          "game hold durations and 50 Hz unchanged");
    TT_END("servo_cal");
}
