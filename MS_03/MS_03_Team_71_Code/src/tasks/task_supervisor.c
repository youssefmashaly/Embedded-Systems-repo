/*
 * task_supervisor.c - SupervisorFSM task (priority 4, 10 ms). SOLE WRITER of fsm_t, counters and
 * game rules. Each period: drain qButtons / qMotionEvt / qActuatorEvt (all non-blocking), take at
 * most one camera result, run the FSM (supervisor_logic.c -> fsm.c), then issue commands:
 *   STOP      -> xTaskNotify(motor, STOP) : bypasses qMotionCmd, can never be lost to a full queue
 *   MOVE/CLR  -> qMotionCmd (non-blocking; if full the FSM times out to FAULT = safe)
 *   gates     -> qActuatorCmd (re-sent each period until queued)
 *   camera    -> qCameraReq {request_id, session_id}
 * Ordered stages are FSM states; there is no sleep or delay in the game logic.
 */
#include "rtos_app.h"
#include "supervisor_logic.h"
#include "actuator_logic.h"
#include "motion_safety.h"
#include "web_control.h"
#include <string.h>

static void publish(const sup_t *s)
{
    sup_status_t st;
    memset(&st, 0, sizeof st);
    const fsm_outputs_t *o = &s->out;
    st.change_seq = s->change_seq;
    st.state = (uint8_t)o->state; st.selected = (uint8_t)o->selected_column; st.total = o->total;
    st.blocked = (uint8_t)s->last_blocked;          /* Pair C: "last refused action" */
    for (int i = 0; i < 3; i++) { st.counts[i] = o->counts[i]; st.col_enabled[i] = o->col_enabled[i]; }
    st.drop_enabled = o->drop_enabled; st.confirm_enabled = o->confirm_enabled;
    st.start_over_enabled = o->start_over_enabled;
    st.drop_gate_open = o->drop_gate_open; st.reset_gate_open = o->reset_gate_open;
    st.motion_moving = s->in.motion_moving; st.motion_aligned = s->in.aligned_column != 0;
    st.motion_fault = s->in.motion_fault; st.homed = s->in.motion_homed;
    st.pending_request_id = o->pending_request_id;
    st.message = s->last_message; st.error_text = o->error_text;
    st.last_cam_result = s->last_cam_result;
    st.stale_results_ignored = s->stale_results_ignored;
    st.btn_events = s->btn_events;
    xQueueOverwrite(qSupStatus, &st);
}

void task_supervisor(void *arg)
{
    (void)arg;
    static sup_t sup;                 /* static: keeps the 1024-word stack for call depth only */
    sup_init(&sup, (uint32_t)(time_us_64() / 1000u), g_boot_id);
    sup_cmds_t c;
    uint64_t last_web_id = 0; /* high-water mark: no replay after lost ACK/reconnect */

    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_SUPERVISOR_MS));
        app_wake_probe(TASK_SUPERVISOR, PERIOD_SUPERVISOR_MS);
        app_heartbeat(TASK_SUPERVISOR);

        btn_event_t b;
        bool physical_press = false;
        bool manual_demo = (xEventGroupGetBits(egStatus) &
                            (STATUS_MANUAL_DEMO | STATUS_RESET_TEST_ACTIVE)) != 0;
        while (xQueueReceive(qButtons, &b, 0) == pdPASS) {
            if (b.kind == BTN_EV_PRESS) physical_press = true;
            if (!manual_demo) sup_on_button(&sup, &b); /* bench mode cannot enter normal gameplay */
        }
        web_cmd_t web;
        bool have_web = xQueueReceive(qWebCmd, &web, 0) == pdPASS;
        uint8_t web_reason = WEB_ACK_FSM;
        bool web_injected = false;
        if (have_web) {
            web_reason = web_control_admit(&web, g_boot_id, &last_web_id,
                                           manual_demo || physical_press || uxQueueSpacesAvailable(qWebAck) == 0);
            if (web_reason == WEB_ACK_FSM) {
                btn_event_t ev = { web.button, BTN_EV_PRESS, (uint32_t)xTaskGetTickCount() };
                sup_on_button(&sup, &ev);
                web_injected = true;
            }
        }
        motion_evt_t me;   while (xQueueReceive(qMotionEvt, &me, 0) == pdPASS)  sup_on_motion_evt(&sup, &me);
        act_evt_t ae;      while (xQueueReceive(qActuatorEvt, &ae, 0) == pdPASS) sup_on_act_evt(&sup, &ae);
        cam_result_t cr;
        while (xQueueReceive(qCameraResult, &cr, 0) == pdPASS) {
            bool ok = sup_on_cam_result(&sup, &cr);
            app_log(TASK_SUPERVISOR, LOG_CAM, ok ? cr.result : 0, (int32_t)cr.request_id);
            if (ok) break;                                       /* one accepted result per step */
        }
        diag_cmd_t dc;
        uint8_t diag_tone = TONE_NONE;
        if (xQueueReceive(qDiagCmd, &dc, 0) == pdPASS)
            diag_tone = dc.kind == DCMD_TONE_WIN ? TONE_WIN : dc.kind == DCMD_TONE_LOSE ? TONE_LOSE :
                        dc.kind == DCMD_TONE_TEST ? TONE_TEST : TONE_NONE;

        uint32_t faults = (uint32_t)xEventGroupGetBits(egFaults) & FAULT_ALL_MASK;
        rservo_status_t servo_status;
        if (xQueuePeek(qRservoStatus, &servo_status, 0) == pdPASS) {
            sup.in.drop_servo_ready = servo_status.drop_ready && !servo_status.drop_cal_active;
            sup.in.reset_servo_ready = servo_status.reset_ready && !servo_status.reset_cal_active;
            sup.in.servo_cal_active = servo_status.drop_cal_active || servo_status.reset_cal_active;
        } else {
            sup.in.drop_servo_ready = sup.in.reset_servo_ready = false;
            sup.in.servo_cal_active = false;
        }
        sup_step(&sup, (uint32_t)(time_us_64() / 1000u), faults, &c);
        if (have_web) {
            web_ack_t ack = {0};
            ack.command_id = web.command_id; ack.boot_id = g_boot_id; ack.button = web.button;
            ack.reason = web_reason;
            ack.blocked = web_injected ? (uint8_t)sup.out.blocked : 0;
            ack.accepted = web_injected && ack.blocked == FSM_BLOCK_NONE;
            ack.state = (uint8_t)sup.out.state; ack.selected = (uint8_t)sup.out.selected_column;
            ack.total = sup.out.total;
            for (int i = 0; i < 3; ++i) ack.counts[i] = sup.out.counts[i];
            if (xQueueSend(qWebAck, &ack, 0) != pdPASS) {
                g_stats[TASK_SUPERVISOR].q_drops++;
                app_log(TASK_SUPERVISOR, LOG_QFULL, 4, (int32_t)web.button);
            }
        }
        if (diag_tone != TONE_NONE) sup_request_tone(&c, diag_tone);

        if (c.stop_now) xTaskNotify(g_task[TASK_MOTOR], MOTOR_NOTIFY_FSM_FAULT_STOP, eSetBits);
        if (c.stop_now && sup.out.state == FSM_FAULT && faults == 0)
            xEventGroupSetBits(egFaults, FAULT_SUPERVISOR);   /* FSM-level fault (e.g. gate timeout): latch system-wide */
        if (c.has_motion_cmd && xQueueSend(qMotionCmd, &c.motion_cmd, 0) != pdPASS) {
            g_stats[TASK_SUPERVISOR].q_drops++;
            app_log(TASK_SUPERVISOR, LOG_QFULL, 1, c.motion_cmd.kind);
        }
        if (c.has_cam_req && xQueueSend(qCameraReq, &c.cam_req, 0) != pdPASS) {
            g_stats[TASK_SUPERVISOR].q_drops++;
            app_log(TASK_SUPERVISOR, LOG_QFULL, 2, (int32_t)c.cam_req.request_id);
        }
        for (uint8_t i = 0; i < c.n_act; i++) {
            if (xQueueSend(qActuatorCmd, &c.act[i], 0) == pdPASS) sup_act_sent(&sup, c.act[i].op);
            else { g_stats[TASK_SUPERVISOR].q_drops++; break; }   /* keep order: retry next period */
        }
        if (sup.out.message) app_log(TASK_SUPERVISOR, LOG_FSM_MSG, 0, (int32_t)(uintptr_t)sup.out.message);

        publish(&sup);
        g_stats[TASK_SUPERVISOR].state = sup.out.state;
    }
}
