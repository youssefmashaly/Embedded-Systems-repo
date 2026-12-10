/*
 * task_actuators.c - Actuators task (priority 3, 10 ms). Sole owner of GP14/GP15 PWM (slice 7,
 * configured ONCE in main before the scheduler) and of the GP19 tone driver (compile-time gated).
 * Tick-based, non-blocking: gate state machines in actuator_logic.c (opening -> open -> closing ->
 * closed). "Open"/"closed" are TRAVEL-TIME ESTIMATES (SG90 has no position feedback).
 * Interlock: never both gates open. Interlock refusal -> AEVT_FAULT + FAULT_ACTUATOR latched.
 * "rservo ..." (qRservoCmd, Diagnostics): RESET gate (GP14, MG996R) RAM trims + OPEN-hold-CLOSE test, rules in
 * rservo_logic.c. A Supervisor gate command always wins (the test is aborted, gate closed). GP15 is never touched.
 */
#include "rtos_app.h"
#include "hal.h"
#include "actuator_logic.h"
#include "rservo_logic.h"

static cal_status_t s_cal;           /* static: large snapshot kept off this task's stack */
static rservo_status_t s_rst;        /* published with xQueueOverwrite (single writer: this task) */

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
    hal_servo_set_us(p->gate == ACT_GATE_DROP ? HAL_GATE_DROP : HAL_GATE_RESET, p->pulse_us);
    if (p->gate == ACT_GATE_RESET) s_rst.gp14_us = p->pulse_us;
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
    sup_status_t sup; motor_status_t ms;
    /* same "no game" rule as cal_ctl (task_motor.c): IDLE or HOMING (passive, motor off), and no piece placed */
    c.game_idle = xQueuePeek(qSupStatus, &sup, 0) == pdPASS && (sup.state == FSM_IDLE || sup.state == FSM_HOMING) &&
                  sup.total == 0;
    c.fault = ((uint32_t)xEventGroupGetBits(egFaults) & FAULT_ALL_MASK) != 0;
    bool moving = xQueuePeek(qMotorStatus, &ms, 0) == pdPASS && ms.moving;
    bool cal_mode = xQueuePeek(qCalStatus, &s_cal, 0) == pdPASS && s_cal.mode_active;
    c.motor_busy = moving || cal_mode;
    return c;
}

void task_actuators(void *arg)
{
    (void)arg;
    act_logic_t act;
    tone_seq_t tone;
    uint32_t now = (uint32_t)(time_us_64() / 1000u);
    act_logic_init(&act, now);     /* hal_servo_init() already commanded both CLOSED */
    tone_seq_init(&tone);
    rservo_t rsv;
    rservo_init(&rsv);
    s_rst.gp14_us = RESET_SERVO_CLOSED_US;   /* what hal_servo_init() wrote */
    xEventGroupSetBits(egStatus, STATUS_GATES_CLOSED);

    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_ACTUATORS_MS));
        app_wake_probe(TASK_ACTUATORS, PERIOD_ACTUATORS_MS);
        app_heartbeat(TASK_ACTUATORS);
        now = (uint32_t)(time_us_64() / 1000u);
        rsv_ctx_t rctx = rservo_ctx();
        act_pulse_t rp;

        act_cmd_t c;
        while (xQueueReceive(qActuatorCmd, &c, 0) == pdPASS) {
            if (c.op == ACT_OP_TONE) {
                tone_seq_start(&tone, (tone_kind_t)c.tone, now);
                if (!hal_buzzer_hw_enabled()) app_log(TASK_ACTUATORS, LOG_TONE_SIM, c.tone, 0);
                continue;
            }
            /* a Supervisor gate command ends any "rservo test" first (reset gate commanded CLOSED) */
            rsv_result_t pre = rservo_preempt(&rsv, &act, now, &rp);
            if (pre != RSV_R_NONE) { apply(&rp); rservo_report(RSV_CMD_TEST, pre, 0); }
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
            rsv_result_t res = rservo_command(&rsv, &act, &rctx, rc.kind, rc.us, now, &rp);
            apply(&rp);
            rservo_report(rc.kind, res, rc.us);
        }

        act_events_t ev;
        bool rsv_owned = rservo_owns_reset(&rsv);   /* the Supervisor never commanded these reset-gate moves */
        act_logic_update(&act, now, &ev);
        if (ev.opened[ACT_GATE_DROP])  send_evt(AEVT_DONE, ACT_OP_OPEN_DROP, 0);
        if (ev.closed[ACT_GATE_DROP])  send_evt(AEVT_DONE, ACT_OP_CLOSE_DROP, 0);
        if (ev.opened[ACT_GATE_RESET] && !rsv_owned) send_evt(AEVT_DONE, ACT_OP_OPEN_RESET, 0);
        if (ev.closed[ACT_GATE_RESET] && !rsv_owned) send_evt(AEVT_DONE, ACT_OP_CLOSE_RESET, 0);
        {
            rsv_result_t res = rservo_update(&rsv, &act, &rctx, &ev, now, &rp);
            apply(&rp);
            if (res != RSV_R_NONE) rservo_report(RSV_CMD_TEST, res, 0);
        }
        s_rst.closed_us = act_logic_reset_closed_us(&act);
        s_rst.open_us   = act_logic_reset_open_us(&act);
        s_rst.phase     = (uint8_t)rsv.phase;
        s_rst.gate_pos  = (uint8_t)act_logic_pos(&act, ACT_GATE_RESET);
        xQueueOverwrite(qRservoStatus, &s_rst);

        if (act_logic_both_closed(&act)) xEventGroupSetBits(egStatus, STATUS_GATES_CLOSED);
        else                             xEventGroupClearBits(egStatus, STATUS_GATES_CLOSED);

        uint32_t hz;
        if (tone_seq_update(&tone, now, &hz)) hal_buzzer_tone(hz);   /* no-op while gated */

        g_stats[TASK_ACTUATORS].state = (uint32_t)act_logic_pos(&act, ACT_GATE_DROP) |
                                        ((uint32_t)act_logic_pos(&act, ACT_GATE_RESET) << 4);
    }
}
