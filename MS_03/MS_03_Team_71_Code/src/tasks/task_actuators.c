/*
 * task_actuators.c - Actuators task (priority 3, 10 ms). Sole owner of GP14/GP15 PWM (slice 7,
 * configured ONCE in main before the scheduler) and of the GP19 tone driver (compile-time gated).
 * Tick-based, non-blocking: gate state machines in actuator_logic.c (opening -> open -> closing ->
 * closed). "Open"/"closed" are TRAVEL-TIME ESTIMATES (SG90 has no position feedback).
 * Interlock: never both gates open. Interlock refusal -> AEVT_FAULT + FAULT_ACTUATOR latched.
 */
#include "rtos_app.h"
#include "hal.h"
#include "actuator_logic.h"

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

void task_actuators(void *arg)
{
    (void)arg;
    act_logic_t act;
    tone_seq_t tone;
    uint32_t now = (uint32_t)(time_us_64() / 1000u);
    act_logic_init(&act, now);     /* hal_servo_init() already commanded both CLOSED */
    tone_seq_init(&tone);
    xEventGroupSetBits(egStatus, STATUS_GATES_CLOSED);

    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_ACTUATORS_MS));
        app_wake_probe(TASK_ACTUATORS, PERIOD_ACTUATORS_MS);
        app_heartbeat(TASK_ACTUATORS);
        now = (uint32_t)(time_us_64() / 1000u);

        act_cmd_t c;
        while (xQueueReceive(qActuatorCmd, &c, 0) == pdPASS) {
            if (c.op == ACT_OP_TONE) {
                tone_seq_start(&tone, (tone_kind_t)c.tone, now);
                if (!hal_buzzer_hw_enabled()) app_log(TASK_ACTUATORS, LOG_TONE_SIM, c.tone, 0);
                continue;
            }
            act_pulse_t p;
            act_cmd_result_t r = act_logic_command(&act, (act_op_t)c.op, now, &p);
            if (r == ACT_ACCEPTED && p.set) {
                hal_servo_set_us(p.gate == ACT_GATE_DROP ? HAL_GATE_DROP : HAL_GATE_RESET, p.pulse_us);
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

        act_events_t ev;
        act_logic_update(&act, now, &ev);
        if (ev.opened[ACT_GATE_DROP])  send_evt(AEVT_DONE, ACT_OP_OPEN_DROP, 0);
        if (ev.closed[ACT_GATE_DROP])  send_evt(AEVT_DONE, ACT_OP_CLOSE_DROP, 0);
        if (ev.opened[ACT_GATE_RESET]) send_evt(AEVT_DONE, ACT_OP_OPEN_RESET, 0);
        if (ev.closed[ACT_GATE_RESET]) send_evt(AEVT_DONE, ACT_OP_CLOSE_RESET, 0);

        if (act_logic_both_closed(&act)) xEventGroupSetBits(egStatus, STATUS_GATES_CLOSED);
        else                             xEventGroupClearBits(egStatus, STATUS_GATES_CLOSED);

        uint32_t hz;
        if (tone_seq_update(&tone, now, &hz)) hal_buzzer_tone(hz);   /* no-op while gated */

        g_stats[TASK_ACTUATORS].state = (uint32_t)act_logic_pos(&act, ACT_GATE_DROP) |
                                        ((uint32_t)act_logic_pos(&act, ACT_GATE_RESET) << 4);
    }
}
