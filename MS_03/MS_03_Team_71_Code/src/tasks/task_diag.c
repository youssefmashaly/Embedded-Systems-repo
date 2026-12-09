/*
 * task_diag.c - Diagnostics task (priority 1, 250 ms). SOLE OWNER OF STDIO.
 *  - Pair C USB protocol (docs/COMMUNICATION_PROTOCOL.md): one `hello` per boot, `state` lines on
 *    change + heartbeat (200 ms while moving, 1 s otherwise). Lines starting with '{' are protocol.
 *  - 250 ms human status line "[S] ..." (Pair C ignores non-'{' lines).
 *  - Console commands (non-blocking getchar): "rtos" -> task/queue/heap/fault table, "b" -> buzzer test.
 *  - Hardware watchdog: fed ONLY when every task's heartbeat bit was seen within its limit.
 * USB writes can stall (host not reading): this task is lowest priority, and the stdout timeout
 * is shortened in CMake (PICO_STDIO_USB_STDOUT_TIMEOUT_US) so a stall cannot starve the watchdog.
 */
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "rtos_app.h"
#include "tuning.h"
#include "safe_halt.h"
#include "hal.h"
#include "motion_safety.h"
#include "actuator_logic.h"
#include "proto.h"

#define DIAG_FW_NAME "team71-ms3-rtos"

static const struct { const char *name; QueueHandle_t *q; } k_queues[] = {
    { "qButtons", &qButtons }, { "qMotionCmd", &qMotionCmd }, { "qMotionEvt", &qMotionEvt },
    { "qSonarLatest", &qSonarLatest }, { "qActuatorCmd", &qActuatorCmd }, { "qActuatorEvt", &qActuatorEvt },
    { "qCameraReq", &qCameraReq }, { "qCameraResult", &qCameraResult }, { "qLog", &qLog },
    { "qDiagCmd", &qDiagCmd },
};

static const char *task_state_name(eTaskState s)
{
    switch (s) {
    case eRunning: return "RUN"; case eReady: return "READY"; case eBlocked: return "BLOCK";
    case eSuspended: return "SUSP"; case eDeleted: return "DEL"; default: return "?";
    }
}

static void print_faults(uint32_t bits)
{
    if (!bits) { printf("none"); return; }
    for (uint32_t b = 1; b && b <= FAULT_ALL_MASK; b <<= 1)
        if (bits & b) printf("%s ", fault_bit_name(b));
}

static void print_rtos_table(const motor_status_t *ms, bool have_ms, const sonar_sample_t *ss, bool have_ss)
{
    printf("\n==== rtos (t=%lu ms, boot_id=%lu) ====\n", (unsigned long)(time_us_64() / 1000u),
           (unsigned long)g_boot_id);
    printf("%-14s %4s %7s %10s %10s %9s %6s %6s %5s\n", "task", "prio", "period", "last_late", "worst_late",
           "stack_hw", "stack", "state", "drops");
    for (int i = 0; i < TASK_COUNT; i++) {
        UBaseType_t hw = uxTaskGetStackHighWaterMark(g_task[i]);   /* words never used */
        char last[12] = "n/a", worst[12] = "n/a";    /* n/a: event-driven task, no periodic wake probe */
        if (g_stats[i].wakes) {
            snprintf(last, sizeof last, "%luus", (unsigned long)g_stats[i].last_late_us);
            snprintf(worst, sizeof worst, "%luus", (unsigned long)g_stats[i].worst_late_us);
        }
        printf("%-14s %4u %5ums %10s %10s %7luw %5uw %6s %5lu\n", g_task_info[i].name,
               (unsigned)g_task_info[i].prio, (unsigned)g_task_info[i].period_ms, last, worst,
               (unsigned long)hw, (unsigned)g_task_info[i].stack_words,
               task_state_name(eTaskGetState(g_task[i])),
               (unsigned long)(g_stats[i].log_drops + g_stats[i].q_drops));
    }
    printf("queues (free/len):");
    for (unsigned i = 0; i < sizeof k_queues / sizeof k_queues[0]; i++) {
        QueueHandle_t q = *k_queues[i].q;
        printf(" %s %u/%u", k_queues[i].name, (unsigned)uxQueueSpacesAvailable(q),
               (unsigned)(uxQueueSpacesAvailable(q) + uxQueueMessagesWaiting(q)));
    }
    printf("\nheap free=%u min_ever_free=%u total=%u\n", (unsigned)xPortGetFreeHeapSize(),
           (unsigned)xPortGetMinimumEverFreeHeapSize(), (unsigned)configTOTAL_HEAP_SIZE);
    printf("faults: "); print_faults((uint32_t)xEventGroupGetBits(egFaults)); printf("\n");
    if (have_ms)
        printf("motor: state=%s duty=%u dir=%d x=%.2f%s target=%.2f homed=%u aligned_col=%u calibrated=%u\n"
               "limits raw R=%u L=%u cond R=%u L=%u raw_trig R=%lu L=%lu stop_latency last=%luus worst=%luus\n",
               ms_state_name((ms_state_t)ms->ms_state), ms->duty, ms->dir, (double)ms->x_cm,
               ms->x_valid ? "" : "(invalid)", (double)ms->target_cm, ms->homed, ms->aligned_column,
               ms->calibrated, ms->raw_right, ms->raw_left, ms->cond_right, ms->cond_left,
               (unsigned long)ms->right_raw_triggers, (unsigned long)ms->left_raw_triggers,
               (unsigned long)ms->stop_latency_last_us, (unsigned long)ms->stop_latency_worst_us);
    if (have_ss) {
        uint64_t age = time_us_64() - ss->timestamp_us;
        printf("sonar: %s cm=%.2f age=%lums seq=%lu isr_count=%lu isr_max=%luus\n", us_status_name(ss->status),
               (double)ss->cm, (unsigned long)(age / 1000u), (unsigned long)ss->sequence,
               (unsigned long)hal_echo_isr_count(), (unsigned long)hal_echo_isr_max_us());
    }
    EventBits_t st = xEventGroupGetBits(egStatus);
    printf("status: gates_closed=%u wifi=%u link=%u buzzer_hw=%s servo_slice7_inits=%lu\n",
           (unsigned)!!(st & STATUS_GATES_CLOSED), (unsigned)!!(st & STATUS_WIFI_UP),
           (unsigned)!!(st & STATUS_LINK_UP), hal_buzzer_hw_enabled() ? "ENABLED" : "GATED_OFF",
           (unsigned long)hal_servo_init_count());
    const camlink_t *cl = camera_link_snapshot();
    printf("camera: link=%s answered=%lu stale=%lu garbage=%lu timeouts=%lu link_errors=%lu result_q_drops=%lu\n",
           camlink_state_name((int)g_stats[TASK_CAMERA].state), (unsigned long)cl->answered, (unsigned long)cl->stale,
           (unsigned long)cl->garbage, (unsigned long)cl->timeouts, (unsigned long)cl->link_errors,
           (unsigned long)g_stats[TASK_CAMERA].q_drops);
    printf("====\n");
}

static void print_state_json(const sup_status_t *s, const motor_status_t *ms, bool have_ms)
{
    char dist[16], targ[16];
    if (have_ms && ms->x_valid) snprintf(dist, sizeof dist, "%.2f", (double)ms->x_cm); else strcpy(dist, "null");
    if (have_ms && ms->target_cm == ms->target_cm && s->selected) snprintf(targ, sizeof targ, "%.2f", (double)ms->target_cm);
    else strcpy(targ, "null");
    printf("{\"type\":\"state\",\"proto\":1,\"boot_id\":%lu,\"t_ms\":%lu,\"phase\":\"%s\",\"selected_column\":%u,"
           "\"counts\":[%u,%u,%u],\"total\":%u,\"col_enabled\":[%s,%s,%s],\"drop_enabled\":%s,"
           "\"confirm_enabled\":%s,\"start_over_enabled\":%s,"
           "\"motion\":{\"moving\":%s,\"aligned\":%s,\"fault\":%s,\"distance_cm\":%s,\"target_cm\":%s},"
           "\"drop_gate_open\":%s,\"reset_gate_open\":%s,",
           (unsigned long)g_boot_id, (unsigned long)(time_us_64() / 1000u), fsm_state_name((fsm_state_t)s->state),
           s->selected, s->counts[0], s->counts[1], s->counts[2], s->total,
           s->col_enabled[0] ? "true" : "false", s->col_enabled[1] ? "true" : "false",
           s->col_enabled[2] ? "true" : "false", s->drop_enabled ? "true" : "false",
           s->confirm_enabled ? "true" : "false", s->start_over_enabled ? "true" : "false",
           s->motion_moving ? "true" : "false", s->motion_aligned ? "true" : "false",
           s->motion_fault ? "true" : "false", dist, targ,
           s->drop_gate_open ? "true" : "false", s->reset_gate_open ? "true" : "false");
    if (s->pending_request_id) printf("\"pending_request_id\":%lu,", (unsigned long)s->pending_request_id);
    else printf("\"pending_request_id\":null,");
    if (s->blocked) printf("\"blocked\":\"%s\",", fsm_block_name((fsm_block_t)s->blocked)); else printf("\"blocked\":null,");
    if (s->message) printf("\"message\":\"%s\",", s->message); else printf("\"message\":null,");
    if (s->error_text) printf("\"error\":\"%s\"}\n", s->error_text); else printf("\"error\":null}\n");
}

static void print_log(const log_msg_t *m)
{
    const char *src = m->src < TASK_COUNT ? g_task_info[m->src].name : "?";
    printf("[%7lu] %s: ", (unsigned long)m->t_ms, src);
    switch (m->code) {
    case LOG_FSM_MSG:     printf("%s\n", (const char *)(uintptr_t)m->b); break;   /* b = string literal */
    case LOG_BTN_DROP:    printf("button event dropped (qButtons full), total %ld\n", (long)m->b); break;
    case LOG_MEVT:        printf("motion event %s col=%d bits=0x%lx\n", mevt_name((uint8_t)m->a), m->a >> 8, (unsigned long)m->b); break;
    case LOG_AEVT:        printf("actuator %s %s\n", m->a ? "FAULT" : "done", act_op_name((act_op_t)m->b)); break;
    case LOG_CAM:         printf("camera result %s for request %ld\n", cam_result_name((uint8_t)m->a), (long)m->b); break;
    case LOG_WIFI:        printf("camera link %s (detail %ld)\n", camlink_state_name(m->a), (long)m->b); break;
    case LOG_SONAR:       printf("sonar %s\n", us_status_name((uint8_t)m->a)); break;
    case LOG_FAULT:       printf("FAULT latched: 0x%lx\n", (unsigned long)m->b); break;
    case LOG_TONE_SIM:    printf("tone %s requested; buzzer GATED OFF -> simulated only, GP19 untouched\n",
                                 tone_kind_name((tone_kind_t)m->a)); break;
    case LOG_CMD_REFUSED: printf("command refused (code %d, detail %ld)\n", m->a, (long)m->b); break;
    case LOG_QFULL:       printf("queue full (id %d), dropped\n", m->a); break;
    default:              printf("code %u a=%d b=%ld\n", m->code, m->a, (long)m->b); break;
    }
}

void task_diag(void *arg)
{
    (void)arg;
    uint32_t prev_code, prev_detail;
    team71_halt_record_take(&prev_code, &prev_detail);
    bool wd_reboot = watchdog_caused_reboot();
    watchdog_enable(WATCHDOG_TIMEOUT_MS, true);   /* pause_on_debug = true */

    printf("{\"type\":\"hello\",\"proto\":1,\"board\":\"pico_w\",\"boot_id\":%lu,\"fw\":\"%s\"}\n",
           (unsigned long)g_boot_id, DIAG_FW_NAME);
    if (wd_reboot || prev_code)
        printf("[BOOT] previous reset: watchdog=%u halt=%s detail=%lu\n", (unsigned)wd_reboot,
               team71_halt_name(prev_code), (unsigned long)prev_detail);

    TickType_t last = xTaskGetTickCount();
    uint32_t hb_last_ms[TASK_COUNT];
    for (int i = 0; i < TASK_COUNT; i++) hb_last_ms[i] = to_ms_since_boot(get_absolute_time());
    char cmd[16]; unsigned cmd_len = 0;
    uint32_t last_change_seq = 0xFFFFFFFFu, last_state_ms = 0;
    uint32_t wd_withheld = 0;

    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_DIAG_MS));
        app_wake_probe(TASK_DIAG, PERIOD_DIAG_MS);
        app_heartbeat(TASK_DIAG);
        uint32_t now = to_ms_since_boot(get_absolute_time());

        /* --- watchdog: every heartbeat fresh? --- */
        EventBits_t hb = xEventGroupClearBits(egHeartbeat, (1u << TASK_COUNT) - 1u);
        bool all_fresh = true;
        for (int i = 0; i < TASK_COUNT; i++) {
            if (hb & (1u << i)) hb_last_ms[i] = now;
            if (now - hb_last_ms[i] > g_task_info[i].hb_max_age_ms) all_fresh = false;
        }
        if (all_fresh) watchdog_update(); else wd_withheld++;
        g_stats[TASK_DIAG].state = wd_withheld;

        /* --- logs (bounded per cycle) --- */
        log_msg_t m;
        for (int n = 0; n < 8 && xQueueReceive(qLog, &m, 0) == pdPASS; n++) print_log(&m);

        /* --- status snapshots --- */
        sup_status_t s; motor_status_t ms; sonar_sample_t ss;
        bool have_s = xQueuePeek(qSupStatus, &s, 0) == pdPASS;
        bool have_ms = xQueuePeek(qMotorStatus, &ms, 0) == pdPASS;
        bool have_ss = xQueuePeek(qSonarLatest, &ss, 0) == pdPASS;
        if (have_s) {
            uint32_t hb_ms = s.motion_moving ? 200u : 1000u;
            if (s.change_seq != last_change_seq || now - last_state_ms >= hb_ms) {
                print_state_json(&s, &ms, have_ms);
                last_change_seq = s.change_seq;
                last_state_ms = now;
            }
            printf("[S] %s cnt=[%u,%u,%u] x=%s%.1f duty=%u sonar=%s faults=0x%lx wd_skip=%lu\n",
                   fsm_state_name((fsm_state_t)s.state), s.counts[0], s.counts[1], s.counts[2],
                   (have_ms && ms.x_valid) ? "" : "?", have_ms ? (double)ms.x_cm : 0.0, have_ms ? ms.duty : 0,
                   have_ss ? us_status_name(ss.status) : "-", (unsigned long)xEventGroupGetBits(egFaults),
                   (unsigned long)wd_withheld);
        }

        /* --- console (non-blocking) --- */
        int c;
        while ((c = getchar_timeout_us(0)) != PICO_ERROR_TIMEOUT) {
            if (c == '\r' || c == '\n') {
                cmd[cmd_len] = 0;
                if (strcmp(cmd, "rtos") == 0) print_rtos_table(&ms, have_ms, &ss, have_ss);
                else if (strcmp(cmd, "b") == 0) {
                    diag_cmd_t d = { DCMD_TONE_TEST };
                    if (xQueueSend(qDiagCmd, &d, 0) != pdPASS) printf("[CMD] busy\n");
                    else printf("[CMD] buzzer test requested (%s)\n",
                                hal_buzzer_hw_enabled() ? "GP19 PWM" : "GATED OFF: simulated, GP19 untouched");
                } else if (cmd_len) printf("[CMD] unknown '%s' (try: rtos, b)\n", cmd);
                cmd_len = 0;
            } else if (cmd_len < sizeof cmd - 1) {
                cmd[cmd_len++] = (char)c;
            }
        }
    }
}
