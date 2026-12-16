/*
 * task_actuators.c - Actuators task (priority 3, 10 ms). Sole owner of GP14/GP15 PWM (slice 7,
 * configured ONCE in main before the scheduler) and of the GP19 tone driver (compile-time gated).
 * Tick-based, non-blocking: gate state machines in actuator_logic.c (opening -> open -> closing ->
 * closed). "Open"/"closed" are TRAVEL-TIME ESTIMATES (SG90 has no position feedback).
 * Interlock: never both gates open. Interlock refusal -> AEVT_FAULT + FAULT_ACTUATOR latched.
 * qRservoCmd handles independent GP14 reset and GP15 drop calibration/test commands.
 * A Supervisor gate command preempts a bench test and commands the gate closed.
 */
#include "rtos_app.h"
#include "hal.h"
#include "actuator_logic.h"
#include "rservo_logic.h"
#include "servo_cal.h"
#include "manual_demo.h"
#include "reset_test.h"
#include "auto_rail.h"
#include <math.h>

static cal_status_t s_cal;           /* static: large snapshot kept off this task's stack */
static rservo_status_t s_rst;        /* published with xQueueOverwrite (single writer: this task) */
static servo_cal_t s_servo_cal[ACT_GATE_COUNT];
static manual_demo_t s_demo;
static motor_status_t s_demo_motor;   /* Actuators stack stays below its static 768-word allocation */

static void demo_report(uint8_t cmd, bool ok, const char *reason)
{
    s_rst.demo_seq++;
    s_rst.demo_last_cmd = cmd;
    s_rst.demo_last_ok = ok;
    s_rst.demo_reason = reason; /* only static string literals are used */
}

static void reset_test_report(uint8_t cmd, bool ok, const char *reason, const reset_test_t *test)
{
    s_rst.reset_test_seq++;
    s_rst.reset_test_last_cmd = cmd;
    s_rst.reset_test_last_ok = ok;
    s_rst.reset_test_reason = reason; /* static literal */
    s_rst.reset_test_phase = (uint8_t)test->phase;
}

static void send_evt(uint8_t kind, act_op_t op, uint8_t reason)
{
    act_evt_t e = { kind, (uint8_t)op, reason };
    if (xQueueSend(qActuatorEvt, &e, 0) != pdPASS) {
        /* Losing a gate event would desynchronise the FSM: treat as a safety fault, not a log. */
        xEventGroupSetBits(egFaults, FAULT_QUEUE_FULL);
        g_stats[TASK_ACTUATORS].q_drops++;
    }
    app_log(TASK_ACTUATORS, LOG_AEVT, (int16_t)(kind == AEVT_FAULT), (int32_t)op);
}

static void apply(const act_pulse_t *p)
{
    if (!p->set) return;
    if (p->gate == ACT_GATE_RESET) {
#if RESET_SERVO_AUTOMATIC_ENABLED
        if (hal_servo_reset_arm_us(p->pulse_us)) s_rst.gp14_us = p->pulse_us;
#else
        /* No Supervisor or test path may energize an unverified attached reset servo. */
        (void)p;
#endif
    } else {
        if (p->pulse_us != DROP_SERVO_CLOSED_US)
            xEventGroupSetBits(egStatus, STATUS_DROP_ACTIVE);
        hal_servo_set_us(HAL_GATE_DROP, p->pulse_us);
        s_rst.gp15_us = p->pulse_us;
    }
}

static void rservo_report(uint8_t cmd, rsv_result_t res, uint16_t us)
{
    s_rst.seq++;
    s_rst.last_cmd = cmd; s_rst.last_result = (uint8_t)res; s_rst.last_us = us;
}

/* "rservo" preconditions, read fresh each tick from the published snapshots / fault bits. */
static rsv_ctx_t rservo_ctx(void)
{
    rsv_ctx_t c = { false, false, false };
    sup_status_t sup; motor_status_t ms = {0};
    /* same "no game" rule as cal_ctl (task_motor.c): IDLE or HOMING (passive, motor off), and no piece placed */
    c.game_idle = xQueuePeek(qSupStatus, &sup, 0) == pdPASS && (sup.state == FSM_IDLE || sup.state == FSM_HOMING) &&
                  sup.total == 0;
    c.fault = ((uint32_t)xEventGroupGetBits(egFaults) & FAULT_ALL_MASK) != 0;
    bool have_motor = xQueuePeek(qMotorStatus, &ms, 0) == pdPASS;
    bool moving = !have_motor || ms.moving;
    bool cal_mode = xQueuePeek(qCalStatus, &s_cal, 0) == pdPASS && s_cal.mode_active;
    c.motor_busy = moving || cal_mode || ms.duty != 0;
    return c;
}

void task_actuators(void *arg)
{
    (void)arg;
    act_logic_t act;
    tone_seq_t tone;
    uint32_t now = (uint32_t)(time_us_64() / 1000u);
    act_logic_init(&act, now);     /* GP15 has a pulse; GP14 is SIO LOW with PWM OFF */
    tone_seq_init(&tone);
    rservo_t rsv;
    rservo_init(&rsv);
    servo_cal_init_at(&s_servo_cal[ACT_GATE_RESET], RESET_SERVO_CLOSED_US); /* RAM reference only; GP14 stays OFF */
    servo_cal_init(&s_servo_cal[ACT_GATE_DROP]);
    manual_demo_init(&s_demo);
    xEventGroupClearBits(egStatus, STATUS_MANUAL_DEMO);
    reset_test_t reset_test = {0};
    xEventGroupClearBits(egStatus, STATUS_RESET_TEST_ACTIVE);
    uint8_t drop_test_phase = 0; /* 0 idle, 1 opening, 2 hold, 3 closing */
    bool drop_test_aborted = false;
    bool auto_drop_running = false;
    bool game_drop_running = false; /* web PLAY tab drop: counted by auto_rail, not the bench demo */
    uint32_t drop_hold_since = 0;
    uint32_t drop_close_at = 0;          /* close-push timer (0 = none) */
    gate_pos_t drop_prev_pos = GATE_CLOSED;
    uint32_t last_reset_pulse_ms = now;
    s_rst.gp14_us = 0;
    s_rst.gp15_us = DROP_SERVO_CLOSED_US;
    xEventGroupClearBits(egStatus, STATUS_GATES_CLOSED); /* set only after actuator status is evaluated */
    xEventGroupClearBits(egStatus, STATUS_DROP_ACTIVE);

    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_ACTUATORS_MS));
        app_wake_probe(TASK_ACTUATORS, PERIOD_ACTUATORS_MS);
        app_heartbeat(TASK_ACTUATORS);
        now = (uint32_t)(time_us_64() / 1000u);
        act_pulse_t rp;
        uint32_t act_notify = 0;
        (void)xTaskNotifyWait(0, 0xFFFFFFFFu, &act_notify, 0);
        if (act_notify & ACT_NOTIFY_RESET_TEST_STOP) {
            hal_servo_reset_off(); s_rst.gp14_us = 0;
            /* A STOP must also cancel older queued steps/start commands that could re-arm GP14. */
            xQueueReset(qRservoCmd);
            servo_cal_abort(&s_servo_cal[ACT_GATE_RESET]);
            act.calibrated[ACT_GATE_RESET] = false;
            reset_test_abort(&reset_test);
            xEventGroupClearBits(egStatus, STATUS_RESET_TEST_ACTIVE);
            reset_test_report(SERVO_CMD_RESET_TEST_STOP, true, "ABORTED_PWM_OFF", &reset_test);
        }
        if ((act_notify & ACT_NOTIFY_AUTO_DROP_STOP) && (auto_drop_running || game_drop_running) &&
            drop_test_phase) {
            (void)act_logic_command(&act, ACT_OP_CLOSE_DROP, now, &rp);
            apply(&rp); drop_test_phase = 3; drop_test_aborted = true;
        }
        rsv_ctx_t rctx = rservo_ctx();
        bool have_demo_ms = xQueuePeek(qMotorStatus, &s_demo_motor, 0) == pdPASS;
        const motor_status_t *demo_ms = &s_demo_motor;
        EventBits_t links = xEventGroupGetBits(egStatus);
        bool reset_usb_up = reset_test_active(&reset_test) && (links & STATUS_WIFI_RESET_OWNER) ?
                            (links & STATUS_LINK_UP) != 0 :
                            reset_test_active(&reset_test) ? (links & STATUS_USB_UP) != 0 :
                            (links & (STATUS_USB_UP | STATUS_LINK_UP)) != 0;
        bool reset_test_safe = reset_usb_up && rctx.game_idle && !rctx.fault && !rctx.motor_busy &&
                               have_demo_ms && demo_ms->duty == 0 && !demo_ms->moving &&
                               !demo_ms->bench_armed && !demo_ms->bench_running &&
                               !demo_ms->raw_right && !demo_ms->raw_left &&
                               act_logic_both_closed(&act) && !drop_test_phase && !s_demo.drop_running &&
                               !s_servo_cal[ACT_GATE_DROP].active && !rservo_owns_reset(&rsv) &&
                               demo_ms->auto_phase != AR_DROP_WAIT;
        if (s_demo.active) {
            bool stopped = have_demo_ms && !demo_ms->moving && demo_ms->duty == 0 &&
                           !demo_ms->bench_armed && !demo_ms->bench_running;
            manual_demo_sample(&s_demo, demo_ms->sonar_seq, demo_ms->sonar_filtered_cm,
                               demo_ms->sonar_raw_cm,
                               have_demo_ms && demo_ms->sonar_valid && demo_ms->sonar_age_ms <= SONAR_STALE_MS,
                               stopped, have_demo_ms && !demo_ms->raw_right && !demo_ms->raw_left,
                               !rctx.fault && have_demo_ms && !demo_ms->fault_bits);
        }
        /* Interlock during a reset cycle (control link lost, fault, GP18, motor/game busy): the
         * gate may be DOWN, so GP14 OFF would leave it there. Keep GP14 energized and finish the
         * same slow lift to CLOSED instead; the cycle is reported as interrupted. Explicit STOP
         * (rservo demo stop / reset off / cal abort) still switches GP14 OFF. */
        if (reset_test_active(&reset_test) && !reset_test.returning && !reset_test_safe &&
            s_servo_cal[ACT_GATE_RESET].active && hal_servo_reset_pwm_active() &&
            reset_test_return_up(&reset_test, now)) {
            reset_test_report(SERVO_CMD_RESET_TEST_START, false,
                              !reset_usb_up ? "CONTROL_LINK_LOST_RETURNING_UP" :
                              (have_demo_ms && (demo_ms->raw_right || demo_ms->raw_left)) ? "GP18_HIGH_RETURNING_UP" :
                              rctx.fault ? "FAULT_LATCHED_RETURNING_UP" : "INTERLOCK_RETURNING_UP",
                              &reset_test);
        }
        const bool reset_returning = reset_test_active(&reset_test) && reset_test.returning;
        for (int g = 0; g < ACT_GATE_COUNT; ++g)
            if (s_servo_cal[g].active && !(g == ACT_GATE_RESET && reset_returning) &&
                (!rctx.game_idle || rctx.fault || rctx.motor_busy)) {
                servo_cal_abort(&s_servo_cal[g]);
                act.calibrated[g] = false;
                if (g == ACT_GATE_RESET &&   /* at CLOSED: keep holding it UP; elsewhere PWM OFF */
                    !(hal_servo_reset_pwm_active() && s_rst.gp14_us == RESET_SERVO_CLOSED_US)) {
                    hal_servo_reset_off(); s_rst.gp14_us = 0;
                }
                s_rst.last_gate = (uint8_t)g;
                rservo_report(SERVO_CMD_CAL_ABORT, (rsv_result_t)SC_INTERLOCK,
                              s_servo_cal[g].current_us);
                app_log(TASK_ACTUATORS, LOG_CMD_REFUSED, g, 0);
            }
        if (reset_test_active(&reset_test) &&
            ((!reset_test_safe && !reset_test.returning) ||
             !s_servo_cal[ACT_GATE_RESET].active || !hal_servo_reset_pwm_active())) {
            hal_servo_reset_off(); s_rst.gp14_us = 0;
            servo_cal_abort(&s_servo_cal[ACT_GATE_RESET]);
            reset_test_abort(&reset_test);
            xEventGroupClearBits(egStatus, STATUS_RESET_TEST_ACTIVE);
            reset_test_report(SERVO_CMD_RESET_TEST_START, false,
                              !reset_usb_up ? "CONTROL_LINK_LOST_PWM_OFF" :
                              (have_demo_ms && (demo_ms->raw_right || demo_ms->raw_left)) ? "GP18_HIGH_PWM_OFF" :
                              rctx.fault ? "FAULT_LATCHED_PWM_OFF" : "INTERLOCK_DISARMED_PWM_OFF",
                              &reset_test);
        }

        act_cmd_t c;
        while (xQueueReceive(qActuatorCmd, &c, 0) == pdPASS) {
            if (c.op == ACT_OP_TONE) {
                tone_seq_start(&tone, (tone_kind_t)c.tone, now);
                if (!hal_buzzer_hw_enabled()) app_log(TASK_ACTUATORS, LOG_TONE_SIM, c.tone, 0);
                continue;
            }
            if (reset_test_active(&reset_test)) {
                if (reset_test.returning) {
                    /* already finishing the lift to CLOSED */
                } else if (reset_test_return_up(&reset_test, now)) {
                    reset_test_report(SERVO_CMD_RESET_TEST_START, false, "SUPERVISOR_PREEMPTED_RETURNING_UP",
                                      &reset_test);
                } else {
                    hal_servo_reset_off(); s_rst.gp14_us = 0;
                    servo_cal_abort(&s_servo_cal[ACT_GATE_RESET]);
                    reset_test_abort(&reset_test);
                    xEventGroupClearBits(egStatus, STATUS_RESET_TEST_ACTIVE);
                    reset_test_report(SERVO_CMD_RESET_TEST_START, false, "SUPERVISOR_PREEMPTED", &reset_test);
                }
            }
            if (drop_test_phase) {
                (void)act_logic_command(&act, ACT_OP_CLOSE_DROP, now, &rp);
                apply(&rp);
                drop_test_aborted = true;
                drop_test_phase = 0;
                rservo_report(SERVO_CMD_DROP_TEST, RSV_R_TEST_ABORTED, 0);
                if (s_demo.drop_running) {
                    manual_demo_drop_complete(&s_demo, false);
                    if (auto_drop_running) {
                        auto_drop_running = false; s_rst.auto_drop_seq++;
                        s_rst.auto_drop_ok = false; s_rst.auto_drop_reason = "SUPERVISOR_PREEMPTED";
                    } else demo_report(SERVO_CMD_DEMO_DROP, false, "SUPERVISOR_PREEMPTED");
                }
                if (game_drop_running) {
                    game_drop_running = false; s_rst.auto_drop_seq++;
                    s_rst.auto_drop_ok = false; s_rst.auto_drop_reason = "SUPERVISOR_PREEMPTED";
                }
            }
            for (int g = 0; g < ACT_GATE_COUNT; ++g) if (s_servo_cal[g].active) {
                servo_cal_abort(&s_servo_cal[g]); act.calibrated[g] = false;
                if (g == ACT_GATE_RESET) { hal_servo_reset_off(); s_rst.gp14_us = 0; }
                s_rst.last_gate = (uint8_t)g;
                rservo_report(SERVO_CMD_CAL_ABORT, (rsv_result_t)SC_INTERLOCK,
                              s_servo_cal[g].current_us);
            }
            /* a Supervisor gate command ends any "rservo test" first (reset gate commanded CLOSED) */
            rsv_result_t pre = rservo_preempt(&rsv, &act, now, &rp);
            if (pre != RSV_R_NONE) { apply(&rp); rservo_report(RSV_CMD_TEST, pre, 0); }
            if ((c.op == ACT_OP_OPEN_DROP || c.op == ACT_OP_OPEN_RESET) &&
                ((uint32_t)xEventGroupGetBits(egFaults) & FAULT_ALL_MASK)) {
                send_evt(AEVT_FAULT, (act_op_t)c.op, ACT_REFUSED_INTERLOCK);
                continue;
            }
            if (c.op == ACT_OP_OPEN_RESET && !RESET_SERVO_AUTOMATIC_ENABLED) {
                send_evt(AEVT_FAULT, ACT_OP_OPEN_RESET, ACT_REFUSED_UNCALIBRATED);
                continue;
            }
            act_pulse_t p;
            act_cmd_result_t r = act_logic_command(&act, (act_op_t)c.op, now, &p);
            if (r == ACT_ACCEPTED && p.set) {
                apply(&p);
            } else if (r == ACT_NOOP) {
                /* already AT the requested end: confirm it so the FSM's view is consistent */
                act_gate_t g = (c.op == ACT_OP_OPEN_DROP || c.op == ACT_OP_CLOSE_DROP) ? ACT_GATE_DROP : ACT_GATE_RESET;
                bool want_open = (c.op == ACT_OP_OPEN_DROP || c.op == ACT_OP_OPEN_RESET);
                gate_pos_t pos = act_logic_pos(&act, g);
                if ((want_open && pos == GATE_OPEN) || (!want_open && pos == GATE_CLOSED))
                    send_evt(AEVT_DONE, (act_op_t)c.op, 0);
            } else {
                xEventGroupSetBits(egFaults, FAULT_ACTUATOR);
                send_evt(AEVT_FAULT, (act_op_t)c.op, (uint8_t)r);
            }
        }

        rservo_cmd_t rc;
        if (xQueueReceive(qRservoCmd, &rc, 0) == pdPASS) {     /* one console command per tick */
            s_rst.last_gate = rc.gate;
            if (rc.kind == SERVO_CMD_AUTO_DROP) {
                uint8_t col = (uint8_t)rc.us;
                const char *why = NULL;
                if (col < 1 || col > 3) why = "INVALID_COLUMN";
                else if (!have_demo_ms || demo_ms->auto_phase != AR_DROP_WAIT ||
                         !demo_ms->auto_subsystem_mode || demo_ms->auto_column != col)
                    why = "NO_CONFIRMED_AUTO_ARRIVAL";
                else if (!rctx.game_idle || rctx.fault || rctx.motor_busy || demo_ms->duty ||
                         demo_ms->raw_right || demo_ms->raw_left || !demo_ms->sonar_valid ||
                         demo_ms->sonar_age_ms > SONAR_STALE_MS ||
                         fabsf(demo_ms->sonar_filtered_cm - manual_demo_target(col)) > auto_rail_tolerance(col))
                    why = "MOTOR_SONAR_OR_LIMIT_INTERLOCK";
                else if (s_demo.active || drop_test_phase || reset_test_active(&reset_test) ||
                         !act_logic_both_closed(&act) || !act_logic_gate_calibrated(&act, ACT_GATE_DROP) ||
                         s_servo_cal[ACT_GATE_DROP].active || s_servo_cal[ACT_GATE_RESET].active)
                    why = "GATE_OR_MODE_BUSY";
                else if (s_demo.counts[col - 1] >= 3) why = "BENCH_COLUMN_FULL";
                if (!why && act_logic_command(&act, ACT_OP_OPEN_DROP, now, &rp) == ACT_ACCEPTED) {
                    s_demo.column = col; s_demo.drop_running = true;
                    s_demo.drop_phase = DEMO_DROP_OPENING;
                    auto_drop_running = true; s_rst.auto_drop_column = col;
                    apply(&rp); drop_test_phase = 1; drop_test_aborted = false;
                    s_rst.auto_drop_reason = "OPENING_AFTER_SONAR_ARRIVAL";
                } else {
                    s_rst.auto_drop_seq++; s_rst.auto_drop_ok = false;
                    s_rst.auto_drop_reason = why ? why : "DROP_INTERLOCK";
                }
            } else if (rc.kind == SERVO_CMD_GAME_DROP) {
                /* Player-timed drop at a timed (sonar-unverified) column: the rail must be
                 * waiting for this drop at that column with the motor off and no fault. */
                uint8_t col = (uint8_t)rc.us;
                const char *why = NULL;
                if (col < 1 || col > 3) why = "INVALID_COLUMN";
                else if (!have_demo_ms || demo_ms->auto_phase != AR_DROP_WAIT ||
                         !demo_ms->auto_game_active || demo_ms->auto_column != col)
                    why = "NO_GAME_DROP_PENDING_AT_COLUMN";
                else if (!rctx.game_idle) why = "SUPERVISOR_GAME_NOT_IDLE";
                else if (rctx.fault || rctx.motor_busy || demo_ms->duty ||
                         demo_ms->raw_right || demo_ms->raw_left)
                    why = "MOTOR_LIMIT_OR_FAULT_INTERLOCK";
                else if (s_demo.active || drop_test_phase || reset_test_active(&reset_test) ||
                         !act_logic_both_closed(&act) || !act_logic_gate_calibrated(&act, ACT_GATE_DROP) ||
                         s_servo_cal[ACT_GATE_DROP].active || s_servo_cal[ACT_GATE_RESET].active)
                    why = "GATE_OR_MODE_BUSY";
                if (!why && act_logic_command(&act, ACT_OP_OPEN_DROP, now, &rp) == ACT_ACCEPTED) {
                    game_drop_running = true; s_rst.auto_drop_column = col;
                    apply(&rp); drop_test_phase = 1; drop_test_aborted = false;
                    s_rst.auto_drop_reason = "GAME_DROP_OPENING";
                } else {
                    s_rst.auto_drop_seq++; s_rst.auto_drop_ok = false;
                    s_rst.auto_drop_reason = why ? why : "DROP_INTERLOCK";
                }
            } else if (rc.kind == SERVO_CMD_AUTO_DROP_STOP) {
                if ((auto_drop_running || game_drop_running) && drop_test_phase) {
                    (void)act_logic_command(&act, ACT_OP_CLOSE_DROP, now, &rp);
                    apply(&rp); drop_test_phase = 3; drop_test_aborted = true;
                }
            } else if (rc.kind == SERVO_CMD_RESET_TEST_STOP) {
                hal_servo_reset_off(); s_rst.gp14_us = 0;
                servo_cal_abort(&s_servo_cal[ACT_GATE_RESET]);
                act.calibrated[ACT_GATE_RESET] = false;
                reset_test_abort(&reset_test);
                xEventGroupClearBits(egStatus, STATUS_RESET_TEST_ACTIVE);
                reset_test_report(rc.kind, true, "ABORTED_PWM_OFF", &reset_test);
            } else if (rc.kind == SERVO_CMD_RESET_TEST_START) {
                bool ready = reset_test_ready(&s_servo_cal[ACT_GATE_RESET],
                                              hal_servo_reset_pwm_active(), s_rst.gp14_us,
                                              reset_test_safe && !reset_test_active(&reset_test));
                if (!ready) {
                    const char *why = reset_test_active(&reset_test) ? "TEST_BUSY" :
                                      !reset_usb_up ? "CONTROL_LINK_REQUIRED" :
                                      (have_demo_ms && (demo_ms->raw_right || demo_ms->raw_left)) ? "GP18_HIGH" :
                                      rctx.fault ? "FAULT_LATCHED" :
                                      !reset_test_safe ? "MOTOR_GATE_OR_DROP_INTERLOCK" :
                                      !hal_servo_reset_pwm_active() && s_servo_cal[ACT_GATE_RESET].active ?
                                      "PWM_CAL_STATE_MISMATCH" : "NOT_AT_CLOSED_1150";
                    reset_test_report(rc.kind, false, why, &reset_test);
                } else {
                    bool first_pulse_ok = true;
                    if (!hal_servo_reset_pwm_active()) {
                        servo_cal_t *sc = &s_servo_cal[ACT_GATE_RESET];
                        first_pulse_ok = servo_cal_reset_probe_pulse_check(RESET_SERVO_CLOSED_US) == SC_OK &&
                            servo_cal_begin_at(sc, RESET_SERVO_CLOSED_US,
                                               RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US) == SC_OK &&
                            hal_servo_reset_arm_us(RESET_SERVO_CLOSED_US);
                        if (first_pulse_ok) {
                            s_rst.gp14_us = RESET_SERVO_CLOSED_US;
                            last_reset_pulse_ms = now;
                        } else {
                            hal_servo_reset_off(); s_rst.gp14_us = 0;
                            servo_cal_abort(sc);
                        }
                    }
                    else if (!s_servo_cal[ACT_GATE_RESET].active)   /* holding CLOSED from the last cycle */
                        first_pulse_ok = servo_cal_begin_at(&s_servo_cal[ACT_GATE_RESET], RESET_SERVO_CLOSED_US,
                                                            RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US) == SC_OK;
                    if (!first_pulse_ok)
                        reset_test_report(rc.kind, false, "FIRST_CLOSED_PULSE_FAILED_PWM_OFF", &reset_test);
                    else {
                        reset_test_start(&reset_test, now);
                        xEventGroupSetBits(egStatus, STATUS_RESET_TEST_ACTIVE);
                        xTaskNotify(g_task[TASK_MOTOR], MOTOR_NOTIFY_STOP_NOW, eSetBits);
                        reset_test_report(rc.kind, true, "STARTED_AT_CLOSED_1150", &reset_test);
                    }
                }
            } else if (rc.kind >= SERVO_CMD_DEMO_ON && rc.kind <= SERVO_CMD_DEMO_STATUS) {
                bool safe = rctx.game_idle && !rctx.fault && !rctx.motor_busy && have_demo_ms &&
                            demo_ms->duty == 0 && !demo_ms->bench_armed && !demo_ms->bench_running &&
                            !demo_ms->raw_right && !demo_ms->raw_left && act_logic_both_closed(&act) &&
                            !s_servo_cal[ACT_GATE_DROP].active && !s_servo_cal[ACT_GATE_RESET].active &&
                            !rservo_owns_reset(&rsv);
                if (rc.kind == SERVO_CMD_DEMO_STATUS)
                    demo_report(rc.kind, true, "STATUS");
                else if (rc.kind == SERVO_CMD_DEMO_OFF) {
                    if (drop_test_phase) {
                        (void)act_logic_command(&act, ACT_OP_CLOSE_DROP, now, &rp); apply(&rp);
                        drop_test_phase = 3; drop_test_aborted = true;
                    }
                    s_demo.active = false; s_demo.aligned = false;
                    if (!drop_test_phase) xEventGroupClearBits(egStatus, STATUS_MANUAL_DEMO);
                    demo_report(rc.kind, true, "OFF");
                } else if (!safe || drop_test_phase || reset_test_active(&reset_test))
                    demo_report(rc.kind, false, drop_test_phase ? "GATE_BUSY" :
                                reset_test_active(&reset_test) ? "RESET_TEST_BUSY" :
                                !rctx.game_idle ? "FSM_OR_PIECES" :
                                rctx.fault ? "FAULT" : rctx.motor_busy ? "MOTOR_BUSY" :
                                !have_demo_ms ? "MOTOR_STATUS_MISSING" :
                                (demo_ms->bench_armed || demo_ms->bench_running) ? "MOTOR_BENCH_ACTIVE" :
                                (demo_ms->raw_right || demo_ms->raw_left) ? "GP18_HIGH" :
                                !act_logic_both_closed(&act) ? "GATE_NOT_CLOSED" :
                                (s_servo_cal[ACT_GATE_DROP].active || s_servo_cal[ACT_GATE_RESET].active) ?
                                "SERVO_CALIBRATION_ACTIVE" : "RESET_SERVO_BUSY");
                else if (rc.kind == SERVO_CMD_DEMO_ON) {
                    sup_status_t demo_sup = {0};
                    if (xQueuePeek(qSupStatus, &demo_sup, 0) != pdPASS || demo_sup.state != FSM_HOMING)
                        demo_report(rc.kind, false, "HOMING_ONLY");
                    else {
                        s_demo.active = true; manual_demo_select(&s_demo, 0);
                        xEventGroupSetBits(egStatus, STATUS_MANUAL_DEMO);
                        xTaskNotify(g_task[TASK_MOTOR], MOTOR_NOTIFY_STOP_NOW, eSetBits);
                        demo_report(rc.kind, true, "MANUAL_ONLY_MOTOR_PWM_LOCKED");
                    }
                } else if (!s_demo.active)
                    demo_report(rc.kind, false, "MODE_OFF");
                else if (rc.kind == SERVO_CMD_DEMO_SELECT) {
                    if (rc.us < 1 || rc.us > 3) demo_report(rc.kind, false, "COLUMN_1_TO_3_ONLY");
                    else { manual_demo_select(&s_demo, (uint8_t)rc.us); demo_report(rc.kind, true, "MANUAL_POSITION_REQUIRED"); }
                } else if (rc.kind == SERVO_CMD_DEMO_DROP) {
                    if (!manual_demo_drop_allowed(&s_demo))
                        demo_report(rc.kind, false, !s_demo.column ? "SELECT_COLUMN_1_TO_3" :
                                    s_demo.counts[s_demo.column - 1] >= 3 ? "BENCH_COLUMN_FULL" :
                                    "NOT_STABLY_ALIGNED");
                    else if (!demo_ms->sonar_valid || demo_ms->sonar_age_ms > SONAR_STALE_MS ||
                             demo_ms->sonar_seq != s_demo.last_sonar_seq)
                        demo_report(rc.kind, false, "SONAR_STALE");
                    else if (act_logic_command(&act, ACT_OP_OPEN_DROP, now, &rp) == ACT_ACCEPTED) {
                        apply(&rp); drop_test_phase = 1; drop_test_aborted = false;
                        s_demo.drop_running = true; s_demo.drop_phase = DEMO_DROP_OPENING;
                        demo_report(rc.kind, true, "DROP_STARTED_5S_HOLD");
                    } else demo_report(rc.kind, false, "DROP_INTERLOCK");
                }
            } else if (rc.kind == SERVO_CMD_RESET_OFF && rc.gate == ACT_GATE_RESET) {
                hal_servo_reset_off(); s_rst.gp14_us = 0;
                if (reset_test_active(&reset_test)) {
                    reset_test_abort(&reset_test);
                    xEventGroupClearBits(egStatus, STATUS_RESET_TEST_ACTIVE);
                    reset_test_report(SERVO_CMD_RESET_TEST_STOP, true, "RSERVO_OFF_ABORTED", &reset_test);
                }
                rservo_init(&rsv); /* cancel any diagnostic test: no later tick may re-arm GP14 */
                servo_cal_abort(&s_servo_cal[ACT_GATE_RESET]);
                act.calibrated[ACT_GATE_RESET] = false;
                rservo_report(rc.kind, RSV_R_OK, 0);
            } else if (rc.kind >= SERVO_CMD_CAL_START && rc.kind <= SERVO_CMD_CAL_ABORT) {
                servo_cal_result_t result = SC_NOT_ACTIVE;
                bool safe = servo_cal_context_ok(rctx.game_idle, rctx.fault, rctx.motor_busy,
                              act_logic_both_closed(&act), drop_test_phase ||
                              reset_test_active(&reset_test) || rservo_owns_reset(&rsv) || s_demo.active);
                servo_cal_t *sc = &s_servo_cal[rc.gate == ACT_GATE_DROP ? ACT_GATE_DROP : ACT_GATE_RESET];
                act_gate_t gate = rc.gate == ACT_GATE_DROP ? ACT_GATE_DROP : ACT_GATE_RESET;
                if (gate == ACT_GATE_RESET && rc.kind == SERVO_CMD_CAL_ABORT) {
                    hal_servo_reset_off(); s_rst.gp14_us = 0;
                    if (reset_test_active(&reset_test)) {
                        reset_test_abort(&reset_test);
                        xEventGroupClearBits(egStatus, STATUS_RESET_TEST_ACTIVE);
                        reset_test_report(SERVO_CMD_RESET_TEST_STOP, true, "CAL_ABORTED_TEST", &reset_test);
                    }
                    servo_cal_abort(sc); act.calibrated[gate] = false; result = SC_OK;
                } else if (!safe) result = SC_INTERLOCK;
                else if (rc.kind == SERVO_CMD_CAL_START) {
                    if (s_servo_cal[1 - gate].active) result = SC_ALREADY_ACTIVE;
                    else if (gate == ACT_GATE_RESET && !RESET_SERVO_ATTACHED_PROBE_ENABLED)
                        result = SC_DISABLED;
                    else {
                        if (gate == ACT_GATE_RESET) {
                            result = servo_cal_reset_probe_pulse_check(rc.us);
                            if (result == SC_OK)
                                result = servo_cal_begin_at(sc, rc.us, RESET_SERVO_MIN_SAFE_US,
                                                             RESET_SERVO_PROBE_MAX_US);
                        } else result = servo_cal_begin_at(sc, DROP_SERVO_CLOSED_US,
                                                            DROP_SERVO_MIN_SAFE_US, DROP_SERVO_MAX_SAFE_US);
                        if (result == SC_OK) {
                            act.calibrated[gate] = false;
                            if (gate == ACT_GATE_RESET) {
                                if (hal_servo_reset_arm_us(sc->current_us)) {
                                    s_rst.gp14_us = sc->current_us;
                                    last_reset_pulse_ms = now;
                                }
                                else { servo_cal_abort(sc); result = SC_RANGE; }
                            } else { rp = (act_pulse_t){true, gate, sc->current_us}; apply(&rp); }
                        }
                    }
                } else if (rc.kind == SERVO_CMD_STEP) {
                    uint16_t prior_us = sc->current_us;
                    if (gate == ACT_GATE_RESET && sc->active &&
                        RESET_SERVO_EXPERIMENTAL_600US_ENABLED &&
                        !servo_cal_reset_step_dwell_ok(now, last_reset_pulse_ms))
                        result = SC_STEP_WAIT;
                    else if (gate == ACT_GATE_RESET && sc->active &&
                             (int32_t)sc->current_us + rc.step == RESET_SERVO_KNOWN_UP_STALL_US)
                        result = SC_KNOWN_STALL;
                    else if (gate == ACT_GATE_RESET)
                        result = servo_cal_step_reset(sc, rc.step,
                                                       RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US);
                    else
                        result = servo_cal_step(sc, rc.step,
                                                DROP_SERVO_MIN_SAFE_US, DROP_SERVO_MAX_SAFE_US);
                    if (result == SC_OK) {
                        if (gate == ACT_GATE_RESET) {
                            if (hal_servo_reset_arm_us(sc->current_us)) {
                                s_rst.gp14_us = sc->current_us;
                                last_reset_pulse_ms = now;
                            }
                            else {
                                /* A HAL refusal must never leave the draft ahead of the actual pulse. */
                                sc->current_us = prior_us;
                                hal_servo_reset_off(); s_rst.gp14_us = 0;
                                servo_cal_abort(sc); act.calibrated[gate] = false;
                                xEventGroupSetBits(egFaults, FAULT_ACTUATOR);
                                result = SC_INTERLOCK;
                            }
                        } else { rp = (act_pulse_t){true, gate, sc->current_us}; apply(&rp); }
                    }
                } else if (rc.kind == SERVO_CMD_MARK_CLOSED || rc.kind == SERVO_CMD_MARK_OPEN)
                    result = servo_cal_mark(sc, rc.kind == SERVO_CMD_MARK_OPEN);
                else if (rc.kind == SERVO_CMD_CAL_FINISH) {
                    result = servo_cal_finish(sc);
                    if (result == SC_OK && !act_logic_calibrate_gate(&act, gate, sc->closed_us, sc->open_us))
                        result = SC_MARKS_MISSING;
                    if (result == SC_OK && gate == ACT_GATE_RESET) {
                        hal_servo_reset_off(); s_rst.gp14_us = 0;
                    }
                } else { servo_cal_abort(sc); act.calibrated[gate] = false; result = SC_OK; }
                rservo_report(rc.kind, (rsv_result_t)result, sc->current_us);
            } else if (rc.kind == SERVO_CMD_DROP_TEST) { /* dservo test: physical SG90 only */
                rsv_result_t res = RSV_R_REFUSED_UNCALIBRATED;
                if (!s_demo.active && !drop_test_phase && !reset_test_active(&reset_test) &&
                    rctx.game_idle && !rctx.fault && !rctx.motor_busy &&
                    act_logic_both_closed(&act) && act_logic_gate_calibrated(&act, ACT_GATE_DROP) &&
                    !s_servo_cal[ACT_GATE_DROP].active && !s_servo_cal[ACT_GATE_RESET].active) {
                    if (act_logic_command(&act, ACT_OP_OPEN_DROP, now, &rp) == ACT_ACCEPTED) {
                        apply(&rp); drop_test_phase = 1; drop_test_aborted = false; res = RSV_R_TEST_STARTED;
                    }
                } else if (!rctx.game_idle) res = RSV_R_REFUSED_GAME;
                else if (rctx.fault) res = RSV_R_REFUSED_FAULT;
                else if (rctx.motor_busy) res = RSV_R_REFUSED_MOTOR;
                else if (!act_logic_both_closed(&act)) res = RSV_R_REFUSED_GATES;
                else if (drop_test_phase) res = RSV_R_REFUSED_BUSY;
                rservo_report(rc.kind, res, 0);
            } else if (rc.kind == RSV_CMD_CLOSED || rc.kind == RSV_CMD_OPEN) {
                /* Legacy direct endpoint writes could jump into an unknown stop; use +/-50 calibration. */
                rservo_report(rc.kind, RSV_R_REFUSED_LEGACY, rc.us);
            } else {
                rsv_result_t res = !RESET_SERVO_AUTOMATIC_ENABLED ? RSV_R_REFUSED_DISABLED :
                                   act_logic_gate_calibrated(&act, ACT_GATE_RESET) &&
                                   !s_servo_cal[ACT_GATE_RESET].active && !s_servo_cal[ACT_GATE_DROP].active ?
                                   rservo_command(&rsv, &act, &rctx, rc.kind, rc.us, now, &rp) : RSV_R_REFUSED_UNCALIBRATED;
                apply(&rp);
                rservo_report(rc.kind, res, rc.us);
            }
        }

        act_events_t ev;
        bool rsv_owned = rservo_owns_reset(&rsv);   /* the Supervisor never commanded these reset-gate moves */
        bool drop_test_owned = drop_test_phase != 0;
        act_logic_update(&act, now, &ev);
        if (drop_test_phase && drop_test_phase != 3 && (!rctx.game_idle || rctx.fault || rctx.motor_busy)) {
            (void)act_logic_command(&act, ACT_OP_CLOSE_DROP, now, &rp);
            apply(&rp); drop_test_phase = 3; drop_test_aborted = true;
        } else if (drop_test_phase == 1 && ev.opened[ACT_GATE_DROP]) {
            drop_test_phase = 2; drop_hold_since = now;
            if (s_demo.drop_running) s_demo.drop_phase = DEMO_DROP_HOLDING;
        } else if (drop_test_phase == 2 && now - drop_hold_since >= DROP_HOLD_MS) {
            (void)act_logic_command(&act, ACT_OP_CLOSE_DROP, now, &rp);
            apply(&rp); drop_test_phase = 3;
            if (s_demo.drop_running) s_demo.drop_phase = DEMO_DROP_CLOSING;
        } else if (drop_test_phase == 3 && ev.closed[ACT_GATE_DROP]) {
            drop_test_phase = 0;
            if (game_drop_running) {
                bool ok = !drop_test_aborted && !rctx.fault && !rctx.motor_busy;
                game_drop_running = false; s_rst.auto_drop_seq++;
                s_rst.auto_drop_ok = ok;
                s_rst.auto_drop_reason = ok ? "GAME_DROP_CLOSED" : "GAME_DROP_ABORTED";
            }
            if (s_demo.drop_running) {
                bool counted = !drop_test_aborted && (s_demo.active || auto_drop_running) &&
                               !rctx.fault && !rctx.motor_busy;
                manual_demo_drop_complete(&s_demo, counted);
                if (auto_drop_running) {
                    auto_drop_running = false; s_rst.auto_drop_seq++;
                    s_rst.auto_drop_ok = counted;
                    s_rst.auto_drop_reason = counted ? "CLOSED_BENCH_COUNTED" : "DROP_ABORTED_NO_COUNT";
                } else demo_report(SERVO_CMD_DEMO_DROP, counted,
                                   counted ? "CLOSE_TRAVEL_ESTIMATE_BENCH_COUNTED" : "DROP_ABORTED_NO_COUNT");
            }
            rservo_report(SERVO_CMD_DROP_TEST, drop_test_aborted ? RSV_R_TEST_ABORTED : RSV_R_TEST_DONE, 0);
            if (!s_demo.active) xEventGroupClearBits(egStatus, STATUS_MANUAL_DEMO);
        }
        if (drop_test_phase == 2) {   /* re-open kicks while holding the drop gate open */
            uint16_t want = act_drop_kick_pulse_us(act_logic_drop_open_us(&act), act_logic_drop_closed_us(&act),
                                                   now - drop_hold_since);
            if (want != s_rst.gp15_us) { hal_servo_set_us(HAL_GATE_DROP, want); s_rst.gp15_us = want; }
        }
        {   /* close pushes after every drop CLOSE command; GP15 then stays at CLOSED */
            gate_pos_t dp = act_logic_pos(&act, ACT_GATE_DROP);
            if (dp == GATE_CLOSING && drop_prev_pos != GATE_CLOSING) drop_close_at = now ? now : 1u;
            if (dp == GATE_OPENING || dp == GATE_OPEN || s_servo_cal[ACT_GATE_DROP].active) drop_close_at = 0;
            drop_prev_pos = dp;
            if (drop_close_at) {
                const uint32_t since = now - drop_close_at;
                const uint16_t closed = act_logic_drop_closed_us(&act);
                uint16_t want = act_drop_close_push_us(act_logic_drop_open_us(&act), closed, since);
                if (since >= DROP_CLOSE_PUSH_FIRST_MS + DROP_CLOSE_PUSHES * DROP_CLOSE_PUSH_PERIOD_MS) {
                    want = closed; drop_close_at = 0;
                }
                if (want != s_rst.gp15_us && hal_servo_drop_push_us(want)) s_rst.gp15_us = want;
            }
        }
        if (reset_test_active(&reset_test)) {
            reset_test_phase_t before = reset_test.phase;
            int16_t step = reset_test_tick(&reset_test, now, s_servo_cal[ACT_GATE_RESET].current_us);
            if (step) {
                servo_cal_t *sc = &s_servo_cal[ACT_GATE_RESET];
                uint16_t prior = sc->current_us;
                int32_t next = (int32_t)prior + step;
                if (!sc->active || next < (int32_t)RESET_SERVO_TEST_OPEN_US ||
                    next > (int32_t)(RESET_SERVO_CLOSED_US + RESET_SERVO_SEAT_PUSH_US) ||
                    !hal_servo_reset_test_step_us((uint16_t)next)) {
                    sc->current_us = prior;
                    hal_servo_reset_off(); s_rst.gp14_us = 0;
                    servo_cal_abort(sc);
                    reset_test_abort(&reset_test);
                    xEventGroupClearBits(egStatus, STATUS_RESET_TEST_ACTIVE);
                    xEventGroupSetBits(egFaults, FAULT_ACTUATOR);
                    reset_test_report(SERVO_CMD_RESET_TEST_START, false, "STEP_OR_HAL_FAILED_DISARMED", &reset_test);
                } else {
                    sc->current_us = (uint16_t)next;
                    s_rst.gp14_us = sc->current_us;
                    last_reset_pulse_ms = now;
                }
            }
            if (reset_test.phase != before && reset_test.phase != RESET_TEST_ABORTED) {
                if (reset_test.phase == RESET_TEST_COMPLETED) {
                    xEventGroupClearBits(egStatus, STATUS_RESET_TEST_ACTIVE);
                    /* Cycle over: GP14 stays energized at CLOSED (holds the gate UP, and drives it
                     * back UP whenever the 5 V supply returns). Only explicit STOP switches it off. */
                    servo_cal_abort(&s_servo_cal[ACT_GATE_RESET]);
                }
                if (reset_test.returning)   /* GP14 stays at CLOSED; the cycle itself was interrupted */
                    reset_test_report(SERVO_CMD_RESET_TEST_START, false,
                                      reset_test.phase == RESET_TEST_COMPLETED ? "INTERRUPTED_RETURNED_UP" :
                                      "INTERRUPTED_RETURNING_UP", &reset_test);
                else {
                    reset_test_report(SERVO_CMD_RESET_TEST_START, true,
                                      reset_test_phase_name(reset_test.phase), &reset_test);
                }
            } else if (reset_test.phase == RESET_TEST_ABORTED && before != RESET_TEST_ABORTED) {
                hal_servo_reset_off(); s_rst.gp14_us = 0;
                servo_cal_abort(&s_servo_cal[ACT_GATE_RESET]);
                xEventGroupClearBits(egStatus, STATUS_RESET_TEST_ACTIVE);
                xEventGroupSetBits(egFaults, FAULT_ACTUATOR);
                reset_test_report(SERVO_CMD_RESET_TEST_START, false, "PULSE_STATE_INVALID_DISARMED", &reset_test);
            }
        }
        if (!reset_test_active(&reset_test)) xEventGroupClearBits(egStatus, STATUS_WIFI_RESET_OWNER);
        if (ev.opened[ACT_GATE_DROP] && !drop_test_owned)  send_evt(AEVT_DONE, ACT_OP_OPEN_DROP, 0);
        if (ev.closed[ACT_GATE_DROP] && !drop_test_owned)  send_evt(AEVT_DONE, ACT_OP_CLOSE_DROP, 0);
        if (ev.opened[ACT_GATE_RESET] && !rsv_owned) send_evt(AEVT_DONE, ACT_OP_OPEN_RESET, 0);
        if (ev.closed[ACT_GATE_RESET] && !rsv_owned) send_evt(AEVT_DONE, ACT_OP_CLOSE_RESET, 0);
        {
            rsv_result_t res = rservo_update(&rsv, &act, &rctx, &ev, now, &rp);
            apply(&rp);
            if (res != RSV_R_NONE) rservo_report(RSV_CMD_TEST, res, 0);
        }
        s_rst.closed_us = act_logic_reset_closed_us(&act);
        s_rst.open_us   = act_logic_reset_open_us(&act);
        s_rst.drop_closed_us = act_logic_drop_closed_us(&act);
        s_rst.drop_open_us = act_logic_drop_open_us(&act);
        s_rst.drop_draft_closed_us = s_servo_cal[ACT_GATE_DROP].closed_us;
        s_rst.drop_draft_open_us = s_servo_cal[ACT_GATE_DROP].open_us;
        s_rst.reset_draft_closed_us = s_servo_cal[ACT_GATE_RESET].closed_us;
        s_rst.reset_draft_open_us = s_servo_cal[ACT_GATE_RESET].open_us;
        s_rst.drop_cal_active = s_servo_cal[ACT_GATE_DROP].active;
        s_rst.reset_cal_active = s_servo_cal[ACT_GATE_RESET].active;
        s_rst.drop_marked_closed = s_servo_cal[ACT_GATE_DROP].marked_closed;
        s_rst.drop_marked_open = s_servo_cal[ACT_GATE_DROP].marked_open;
        s_rst.reset_marked_closed = s_servo_cal[ACT_GATE_RESET].marked_closed;
        s_rst.reset_marked_open = s_servo_cal[ACT_GATE_RESET].marked_open;
        s_rst.drop_ready = act_logic_gate_calibrated(&act, ACT_GATE_DROP);
        s_rst.reset_ready = act_logic_gate_calibrated(&act, ACT_GATE_RESET);
        s_rst.reset_ready = s_rst.reset_ready && RESET_SERVO_AUTOMATIC_ENABLED;
        s_rst.reset_pwm_active = hal_servo_reset_pwm_active();
        s_rst.reset_holding_closed = s_rst.reset_pwm_active && s_rst.gp14_us == RESET_SERVO_CLOSED_US &&
                                     !reset_test_active(&reset_test) && !s_servo_cal[ACT_GATE_RESET].active &&
                                     !rservo_owns_reset(&rsv);
        s_rst.reset_test_phase = (uint8_t)reset_test.phase;
        s_rst.reset_test_verified = RESET_SERVO_TEST_CYCLE_VERIFIED;
        s_rst.reset_test_ready = reset_test_ready(&s_servo_cal[ACT_GATE_RESET],
                                                  s_rst.reset_pwm_active, s_rst.gp14_us,
                                                  reset_test_safe && !reset_test_active(&reset_test));
        s_rst.demo_active = s_demo.active;
        s_rst.demo_column = s_demo.column;
        s_rst.demo_aligned = s_demo.aligned;
        s_rst.demo_stable = s_demo.stable;
        s_rst.demo_running = s_demo.drop_running;
        s_rst.demo_witness_status = s_demo.witness_status;
        s_rst.demo_drop_phase = s_demo.drop_phase;
        s_rst.auto_drop_running = auto_drop_running || game_drop_running;
        for (int i = 0; i < 3; ++i) s_rst.demo_counts[i] = s_demo.counts[i];
        s_rst.phase     = (uint8_t)rsv.phase;
        s_rst.gate_pos  = (uint8_t)act_logic_pos(&act, ACT_GATE_RESET);
        xQueueOverwrite(qRservoStatus, &s_rst);

        if (act_logic_pos(&act, ACT_GATE_DROP) != GATE_CLOSED || drop_test_phase ||
            s_demo.drop_running || s_servo_cal[ACT_GATE_DROP].active)
            xEventGroupSetBits(egStatus, STATUS_DROP_ACTIVE);
        else xEventGroupClearBits(egStatus, STATUS_DROP_ACTIVE);

        if (act_logic_both_closed(&act) && act_logic_gate_calibrated(&act, ACT_GATE_DROP) &&
            act_logic_gate_calibrated(&act, ACT_GATE_RESET) && RESET_SERVO_AUTOMATIC_ENABLED &&
            !s_servo_cal[ACT_GATE_DROP].active && !s_servo_cal[ACT_GATE_RESET].active)
            xEventGroupSetBits(egStatus, STATUS_GATES_CLOSED);
        else                             xEventGroupClearBits(egStatus, STATUS_GATES_CLOSED);

        uint32_t hz;
        if (tone_seq_update(&tone, now, &hz)) hal_buzzer_tone(hz);   /* no-op while gated */

        g_stats[TASK_ACTUATORS].state = (uint32_t)act_logic_pos(&act, ACT_GATE_DROP) |
                                        ((uint32_t)act_logic_pos(&act, ACT_GATE_RESET) << 4);
    }
}
