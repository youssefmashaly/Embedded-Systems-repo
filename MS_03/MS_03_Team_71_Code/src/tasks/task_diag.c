/*
 * task_diag.c - Diagnostics task (priority 1, 250 ms). SOLE OWNER OF STDIO.
 *  - Pair C USB protocol (docs/COMMUNICATION_PROTOCOL.md): one `hello` per boot, `state` lines on
 *    change + heartbeat (200 ms while moving, 1 s otherwise). Lines starting with '{' are protocol.
 *  - 250 ms human status line "[S] ..." (Pair C ignores non-'{' lines).
 *  - Console (non-blocking getchar, parsed by logic/console.c): "help", "rtos", "b" (buzzer test),
 *    "cal ..." (calibration: forwarded to MotorSafetyMotion through qCalCmd; this task only prints),
 *    "wifi ..." (Wi-Fi provisioning: this task keeps the draft; MotorSafetyMotion writes the flash record;
 *    CameraWiFi reloads it). The Wi-Fi password is NEVER printed and never sent to qLog.
 *  - USB camera channel (R3): prints the validation_requested lines CameraWiFi queues (qUsbTx), parses
 *    incoming '{' lines (bounded, never blocking) and forwards validation_result to CameraWiFi (qUsbRx);
 *    publishes STATUS_USB_UP (a host has the serial port open). "link usb|wifi|both" selects channels.
 *  - "servo help|status" (MG996R, read-only, from the motor/calibration snapshots); "servo neutral|deadband|
 *    test" go to MotorSafetyMotion through qCalCmd like "cal ..." (it alone writes GP16).
 *  - "selftest" (R4): one PASS/FAIL/NOT VERIFIED report from snapshots this task already reads. It sends
 *    NO command to any other task (no motor, servo, buzzer, calibration or flash request).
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
#include "console.h"
#include "calib.h"
#include "cal_ctl.h"
#include "selftest.h"
#include "rservo_logic.h"

_Static_assert(ST_TASKS == TASK_COUNT, "selftest task table size");
_Static_assert(ST_BUTTONS == BTN_COUNT, "selftest button table size");

#define DIAG_FW_NAME "team71-ms3-rtos"

static const struct { const char *name; QueueHandle_t *q; } k_queues[] = {
    { "qButtons", &qButtons }, { "qMotionCmd", &qMotionCmd }, { "qMotionEvt", &qMotionEvt },
    { "qSonarLatest", &qSonarLatest }, { "qActuatorCmd", &qActuatorCmd }, { "qActuatorEvt", &qActuatorEvt },
    { "qCameraReq", &qCameraReq }, { "qCameraResult", &qCameraResult }, { "qLog", &qLog },
    { "qDiagCmd", &qDiagCmd }, { "qCalCmd", &qCalCmd }, { "qCalReply", &qCalReply },
    { "qRservoCmd", &qRservoCmd },
};

static netcfg_t s_net_draft;        /* "wifi set ..." draft (contains the password: never printed) */
static netcfg_sel_t s_net_sel;      /* scratch for "wifi show" */
static store_req_t s_store;         /* scratch for qStoreReq (zeroed after the send) */
static char s_show[200];
static cal_status_t s_cal;          /* last calibration snapshot (static: keeps this task's stack small) */
static bool s_have_cal;

static void print_cal_values(const char *what, const cal_values_t *v)
{
    printf("  %s: ends=%s", what, v->ends_found ? "measured" : "NOT measured");
    if (v->ends_found)
        printf(" right=" MOTOR_DIR_LABEL " %u sonar %s-to-right rail %.2f..%.2f cm (right end %.2f)", v->dir_right_level,
               v->sonar_increases_to_right ? "increases" : "decreases", (double)v->rail_min_cm,
               (double)v->rail_max_cm, (double)v->right_end_cm);
    printf("\n   ");
    for (int i = 0; i < CAL_MARK_COUNT; i++) {
        if (v->marks & (1u << i)) printf(" %s=%.2f", cal_mark_name(i), (double)v->pos_cm[i]);
        else printf(" %s=--", cal_mark_name(i));
    }
    printf(" tol=%.2f note=\"%.*s\"\n", (double)v->align_tol_cm, (int)CAL_NOTE_LEN, v->note);
}

static void print_cal_status(void)
{
    if (!s_have_cal) { printf("[CAL] no status yet\n"); return; }
    const cal_status_t *c = &s_cal;
    printf("[CAL] calibration: %s (%s) source=%s\n", c->valid ? "VALID" : "INVALID", c->reason, cal_source_name(c->source));
    printf("  mode=%s step=%s direction_map=%s", c->mode_active ? "ON" : "off", cc_state_name((cc_state_t)c->cc_state),
           c->map_known ? "known" : "unknown");
    if (c->map_known) printf(" (right = " MOTOR_DIR_LABEL " %u)", c->map_right_level);
    printf("\n");
    if (c->source == CAL_SRC_FLASH) print_cal_values("saved", &c->active);
    if (c->mode_active) {
        char why[96];
        print_cal_values("draft", &c->draft);
        printf("  draft check: %s\n", cal_validate(&c->draft, why, sizeof why) ? "would save OK" : why);
    }
    printf("  flash: layout=%s ops=%lu fails=%lu last_block=%luus worst_block=%luus | jogs=%lu aborts=%lu "
           "limit_stops=%lu sonar_stops=%lu reply_drops=%lu\n", c->flash_layout_ok ? "ok" : "OVERLAP",
           (unsigned long)c->flash_ops, (unsigned long)c->flash_fails, (unsigned long)c->flash_last_us,
           (unsigned long)c->flash_worst_us, (unsigned long)c->jog_cmds, (unsigned long)c->aborts,
           (unsigned long)c->limit_stops, (unsigned long)c->sonar_stops, (unsigned long)c->reply_drops);
}

static void print_wifi_help(void)
{
    printf("[WIFI] provisioning (docs/WIFI_SETUP.md; 2.4 GHz WPA2-PSK only, a phone hotspot is easiest):\n"
           "  wifi set ssid <name>    network name (spaces allowed)\n"
           "  wifi set pass <pw>      8..63 characters; never shown again (wifi show prints only its length)\n"
           "  wifi set host <ip>      laptop IPv4 address running the camera service\n"
           "  wifi set port <n>       laptop TCP port (default %u)\n"
           "  wifi save               validate + write flash (motor must be idle), then reconnect\n"
           "  wifi show               active and draft settings (password masked)\n"
           "  wifi clear              erase the record (falls back to wifi_secrets.h if built in, else not configured)\n"
           "  wifi test               radio init, SSID found, joined, got IP, TCP connect: one line each\n",
           NET_DEFAULT_PORT);
}

static void print_wifi_show(void)
{
    net_select_now(&s_net_sel);
    netcfg_format_show(&s_net_sel.cfg, netcfg_source_name(s_net_sel.wifi_source), s_show, sizeof s_show);
    printf("[WIFI] active: %s %s\n", s_net_sel.wifi_ok ? "CONFIGURED" : "NOT CONFIGURED", s_net_sel.reason);
    printf("[WIFI]   %s\n", s_show);
    netcfg_format_show(&s_net_draft, "draft", s_show, sizeof s_show);
    printf("[WIFI] draft: %s\n", s_show);
    memset(&s_net_sel, 0, sizeof s_net_sel);
    EventBits_t st = xEventGroupGetBits(egStatus);
    printf("[WIFI] link=%s wifi_up=%u tcp_up=%u compile-time header=%s\n",
           camlink_state_name((int)g_stats[TASK_CAMERA].state), (unsigned)!!(st & STATUS_WIFI_UP),
           (unsigned)!!(st & STATUS_LINK_UP), net_compiled_cfg() ? "present" : "absent (WIFI_CONFIGURED=0)");
}

static uint32_t s_usb_rx_drops, s_usb_rx_lines;

static void send_store(uint8_t kind, bool check_wifi)
{
    memset(&s_store, 0, sizeof s_store);
    s_store.kind = kind;
    if (kind == STORE_NET_SAVE && !check_wifi) {
        s_store.len = (uint8_t)netcfg_encode(&s_net_draft, 1, s_store.rec, sizeof s_store.rec);
    } else if (kind == STORE_NET_SAVE) {
        char why[64];
        if (!netcfg_wifi_valid(&s_net_draft, why, sizeof why)) { printf("[WIFI] ERR save refused: %s\n", why); return; }
        s_store.len = (uint8_t)netcfg_encode(&s_net_draft, 1, s_store.rec, sizeof s_store.rec);
    }
    if (xQueueSend(qStoreReq, &s_store, 0) != pdPASS) printf("[WIFI] ERR busy (a flash write is pending)\n");
    else printf("[WIFI] %s requested (written by the motor task while the motor is idle)\n",
                kind == STORE_NET_SAVE ? "save" : "clear");
    memset(&s_store, 0, sizeof s_store);
}

static void print_wifi_ip(uint32_t a)   /* lwIP stores IPv4 in network byte order */
{
    printf("%u.%u.%u.%u", (unsigned)(a & 0xFF), (unsigned)((a >> 8) & 0xFF), (unsigned)((a >> 16) & 0xFF),
           (unsigned)(a >> 24));
}

static void print_cal_help(void)
{
    printf("[CAL] calibration commands (docs/CALIBRATION_RUNBOOK.md; motor UNCOUPLED first time):\n"
           "  cal status              show the active / draft calibration\n"
           "  cal start               enter calibration mode (game idle, no fault, gates closed, sonar fresh)\n"
           "  cal jog left|right      one short low-duty pulse (<= %u ms); repeat the command to keep moving\n"
           "  cal findends            find both limits step by step (discovers " MOTOR_DIR_LABEL " direction + rail ends)\n"
           "  cal mark home|c1|c2|c3  average %u fresh sonar readings at the current position\n"
           "  cal tol <cm>            alignment tolerance (%.2f..%.2f)   cal note <text>  who/when\n"
           "  cal save                validate, write flash, read back, CRC -> active; leaves the mode\n"
           "  cal clear               erase the saved record (motor then refuses every game move)\n"
           "  cal abort               stop the motor and leave the mode, nothing saved\n",
           CAL_JOG_PULSE_MS, CAL_MARK_SAMPLES, (double)CAL_TOL_MIN_CM, (double)CAL_TOL_MAX_CM);
}

static void print_servo_help(void)
{
    printf("[SERVO] MG996R continuous-rotation driver (docs/MOTOR_MG996R.md). Numbers are ASSUMED until measured.\n"
           "  servo status            driver, pulse now, neutral/deadband (live, saved, draft), limits of the clamp\n"
           "  servo neutral <us>      stop pulse, %u..%u us, whole us; only stopped + (cal mode or no game), no fault\n"
           "  servo deadband <us>     0..%u us; same rules. Both are live at once, persisted only by cal start/cal save\n"
           "  servo test              BENCH ONLY, servo UNCOUPLED, hand on the power switch: neutral %u ms, +%u%% %u ms,\n"
           "                          neutral, -%u%% %u ms, neutral. Refused in a game, with a fault or a limit HIGH.\n"
           "                          CR servo = short spin each way; POSITIONAL = moves to an angle: STOP, report it.\n",
           SERVO_NEUTRAL_MIN_US, SERVO_NEUTRAL_MAX_US, SERVO_DEADBAND_MAX_US, SERVO_TEST_HOLD_MS, SERVO_TEST_DUTY_PCT,
           SERVO_TEST_PULSE_MS, SERVO_TEST_DUTY_PCT, SERVO_TEST_PULSE_MS);
}

static void print_servo_status(const motor_status_t *ms, bool have_ms)
{
    if (!have_ms) { printf("[SERVO] no motor status yet\n"); return; }
    printf("[SERVO] driver=%s pulse_now=%uus duty=%u%% state=%s\n", ms->driver_name ? ms->driver_name : "?",
           (unsigned)ms->pulse_us, (unsigned)ms->duty, ms_state_name((ms_state_t)ms->ms_state));
    if (TEAM71_MOTOR_DRIVER != MOTOR_DRV_SERVO_CR) { printf("[SERVO] this build drives the MD10C: no servo\n"); return; }
    printf("[SERVO] live neutral=%uus deadband=%uus | clamp %u..%uus max_span=+-%uus period=%uus (ASSUMED/POLICY)\n",
           (unsigned)ms->servo_neutral_us, (unsigned)ms->servo_deadband_us, SERVO_PULSE_MIN_SAFE_US,
           SERVO_PULSE_MAX_SAFE_US, SERVO_MAX_SPAN_US, SERVO_CR_PERIOD_US);
    if (s_have_cal) {
        printf("[SERVO] calibration %s (%s) source=%s mode=%s step=%s", s_cal.valid ? "VALID" : "INVALID", s_cal.reason,
               cal_source_name(s_cal.source), s_cal.mode_active ? "ON" : "off", cc_state_name((cc_state_t)s_cal.cc_state));
        if (s_cal.source == CAL_SRC_FLASH)
            printf(" saved neutral=%uus deadband=%uus", (unsigned)s_cal.active.servo_neutral_us,
                   (unsigned)s_cal.active.servo_deadband_us);
        if (s_cal.mode_active)
            printf(" draft neutral=%uus deadband=%uus", (unsigned)s_cal.draft.servo_neutral_us,
                   (unsigned)s_cal.draft.servo_deadband_us);
        printf("\n");
    }
    printf("[SERVO] variant (CR or positional): NOT KNOWN from software - run 'servo test' uncoupled and watch the horn\n");
}

static void print_rservo_help(void)
{
    printf("[RSERVO] MG996R RESET servo on GP14 (docs/RESET_SERVO_MG996R.md). Variant UNKNOWN: identify it UNCOUPLED first.\n"
           "  rservo status          live trims (RAM), pulse now on GP14, test phase, safe window\n"
           "  rservo closed <us>     CLOSED pulse, %u..%u us (ASSUMED window): stored in RAM and sent to GP14 at once\n"
           "  rservo open <us>       OPEN pulse, same window: stored in RAM only, used by the next 'rservo test'\n"
           "  rservo test            OPEN -> hold %u ms -> CLOSED (travel estimate %u ms each way, not measured)\n"
           "  Refused in a game (FSM not IDLE/HOMING or a piece placed), with any fault, motor moving / cal mode, during a test.\n"
           "  RAM only: lost at reboot. Paste the printed #define lines into config/tuning.h to keep them.\n"
           "  The drop servo (GP15) is never moved by these commands.\n",
           RESET_SERVO_MIN_SAFE_US, RESET_SERVO_MAX_SAFE_US, RSERVO_TEST_HOLD_MS, RESET_SERVO_TRAVEL_MS);
}

static void print_rservo_paste(const rservo_status_t *r)
{
    printf("[RSERVO] paste into config/tuning.h to keep (only after the gate was checked by eye, NOT VERIFIED until then):\n"
           "#define RESET_SERVO_CLOSED_US   %uu\n#define RESET_SERVO_OPEN_US     %uu\n",
           (unsigned)r->closed_us, (unsigned)r->open_us);
}

static void print_rservo_status(const rservo_status_t *r, bool have)
{
    if (!have) { printf("[RSERVO] no status yet\n"); return; }
    printf("[RSERVO] gate=%s test=%s GP14 now=%uus | trims (RAM): closed=%uus open=%uus | tuning.h defaults "
           "closed=%uus open=%uus | window %u..%uus (ASSUMED)\n",
           gate_pos_name((gate_pos_t)r->gate_pos), rsv_phase_name((rsv_phase_t)r->phase), (unsigned)r->gp14_us,
           (unsigned)r->closed_us, (unsigned)r->open_us, RESET_SERVO_CLOSED_US, RESET_SERVO_OPEN_US,
           RESET_SERVO_MIN_SAFE_US, RESET_SERVO_MAX_SAFE_US);
    printf("[RSERVO] travel estimate %u ms, gate timeout %u ms, reset hold %u ms; variant (positional/CR) NOT KNOWN\n",
           RESET_SERVO_TRAVEL_MS, SERVO_MOVE_TIMEOUT_MS, RESET_HOLD_MS);
    print_rservo_paste(r);
}

static void print_rservo_result(const rservo_status_t *r)
{
    printf("[RSERVO] %s", rsv_cmd_name(r->last_cmd));
    if (r->last_cmd == RSV_CMD_CLOSED || r->last_cmd == RSV_CMD_OPEN) printf(" %u", (unsigned)r->last_us);
    printf(": %s", rsv_result_text((rsv_result_t)r->last_result));
    if (r->last_result == RSV_R_OK && r->last_cmd == RSV_CMD_CLOSED) printf(" (GP14 now %uus)", (unsigned)r->gp14_us);
    printf("\n");
    if (r->last_result == RSV_R_OK || r->last_result == RSV_R_TEST_DONE) print_rservo_paste(r);
}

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
    if (have_ms)
        printf("motor driver: %s pulse=%uus neutral=%uus deadband=%uus max_span=+-%uus calibration=%s\n",
               ms->driver_name ? ms->driver_name : "?", (unsigned)ms->pulse_us, (unsigned)ms->servo_neutral_us,
               (unsigned)ms->servo_deadband_us, TEAM71_MOTOR_DRIVER == MOTOR_DRV_SERVO_CR ? SERVO_MAX_SPAN_US : 0u,
               !s_have_cal ? "?" : s_cal.valid ? "VALID" : "INVALID");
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
    if (s_have_cal)
        printf("calibration: %s (%s) source=%s mode=%s flash_worst_block=%luus\n", s_cal.valid ? "VALID" : "INVALID",
               s_cal.reason, cal_source_name(s_cal.source), s_cal.mode_active ? "ON" : "off",
               (unsigned long)s_cal.flash_worst_us);
    printf("camera: wifi=%s usb_open=%u answered=%lu (usb %lu, wifi %lu) ignored=%lu duplicates=%lu garbage=%lu "
           "timeouts=%lu link_errors=%lu no_channel=%lu q_drops=%lu usb_rx=%lu/%lu dropped\n",
           camlink_state_name((int)g_stats[TASK_CAMERA].state), (unsigned)!!(st & STATUS_USB_UP),
           (unsigned long)cl->answered, (unsigned long)cl->ch_answered[0], (unsigned long)cl->ch_answered[1],
           (unsigned long)cl->stale, (unsigned long)cl->duplicates, (unsigned long)cl->garbage, (unsigned long)cl->timeouts,
           (unsigned long)cl->link_errors, (unsigned long)cl->no_channel, (unsigned long)g_stats[TASK_CAMERA].q_drops,
           (unsigned long)s_usb_rx_drops, (unsigned long)s_usb_rx_lines);
    printf("====\n");
}

/* R4 selftest: READ-ONLY. Fills the snapshot and prints; sends nothing to any task. */
static void run_selftest(const uint32_t *hb_last_ms, uint32_t now, bool fed, uint32_t withheld,
                         const motor_status_t *ms, bool have_ms, const sonar_sample_t *ss, bool have_ss)
{
    static st_input_t in;
    static st_report_t rep;
    static char faults[160];
    static const char *const k_btn[BTN_COUNT] = { "COL1", "COL2", "COL3", "DROP", "CONFIRM", "START_OVER" };
    memset(&in, 0, sizeof in);
    for (int i = 0; i < TASK_COUNT; i++) {
        in.task_name[i] = g_task_info[i].name;
        in.task_exists[i] = g_task[i] != NULL && eTaskGetState(g_task[i]) != eDeleted && eTaskGetState(g_task[i]) != eInvalid;
        in.hb_age_ms[i] = now - hb_last_ms[i];
        in.hb_max_age_ms[i] = g_task_info[i].hb_max_age_ms;
        in.stack_free_words[i] = g_task[i] ? (uint32_t)uxTaskGetStackHighWaterMark(g_task[i]) : 0u;
        in.stack_words[i] = g_task_info[i].stack_words;
    }
    in.heap_free = (uint32_t)xPortGetFreeHeapSize();
    in.heap_min_ever_free = (uint32_t)xPortGetMinimumEverFreeHeapSize();
    in.heap_total = (uint32_t)configTOTAL_HEAP_SIZE;
    in.have_motor = have_ms;
    if (have_ms) { in.limit_right_high = ms->raw_right != 0; in.limit_left_high = ms->raw_left != 0; }
    in.have_sonar = have_ss;
    if (have_ss) {
        in.sonar_age_ms = (uint32_t)((time_us_64() - ss->timestamp_us) / 1000u);
        in.sonar_stale_ms = SONAR_STALE_MS;
        in.sonar_valid = ss->valid != 0;
        in.sonar_status = us_status_name(ss->status);
        in.sonar_cm = ss->cm;
    }
    for (int i = 0; i < BTN_COUNT; i++) in.button_name[i] = k_btn[i];
    in.buttons_pressed = hal_buttons_raw_pressed();        /* read-only GPIO level read */
    in.have_cal = s_have_cal;
    in.cal_valid = s_cal.valid != 0;
    in.cal_mode_active = s_cal.mode_active != 0;
    in.cal_reason = s_cal.reason;
    net_select_now(&s_net_sel);
    in.link_mode = link_mode_name(s_net_sel.link_mode);
    in.wifi_used = s_net_sel.link_mode != LINK_MODE_USB;
    in.usb_used = s_net_sel.link_mode != LINK_MODE_WIFI;
    in.wifi_configured = s_net_sel.wifi_ok;
    in.wifi_reason = s_net_sel.reason;
    EventBits_t st = xEventGroupGetBits(egStatus);
    in.wifi_joined = (st & STATUS_WIFI_UP) != 0;
    in.tcp_up = (st & STATUS_LINK_UP) != 0;
    in.camlink_state = camlink_state_name((int)g_stats[TASK_CAMERA].state);
    in.usb_open = (st & STATUS_USB_UP) != 0;
    in.watchdog_fed_last_cycle = fed;
    in.watchdog_withheld = withheld;
    in.gates_closed = (st & STATUS_GATES_CLOSED) != 0;
    in.buzzer_hw_enabled = hal_buzzer_hw_enabled();
    in.fault_bits = (uint32_t)xEventGroupGetBits(egFaults);
    faults[0] = '\0';
    for (uint32_t b = 1; b && b <= FAULT_ALL_MASK; b <<= 1)
        if (in.fault_bits & b) {
            size_t n = strlen(faults);
            snprintf(faults + n, sizeof faults - n, "%s ", fault_bit_name(b));
        }
    in.fault_text = faults;
    st_evaluate(&in, &rep);
    memset(&s_net_sel, 0, sizeof s_net_sel);              /* held the Wi-Fi password: wipe */

    printf("==== SELFTEST boot_id=%lu (read-only: no motor, servo, buzzer or flash command is sent) ====\n",
           (unsigned long)g_boot_id);
    for (unsigned i = 0; i < rep.n; i++)
        printf("%-12s %-22s %s\n", st_verdict_name(rep.row[i].verdict), rep.row[i].item, rep.row[i].detail);
    if (have_ms)
        printf("%-12s %-22s %s pulse=%uus neutral=%uus max_span=+-%uus calibration=%s (variant: run 'servo test')\n",
               "INFO", "motor driver", ms->driver_name ? ms->driver_name : "?", (unsigned)ms->pulse_us,
               (unsigned)ms->servo_neutral_us, TEAM71_MOTOR_DRIVER == MOTOR_DRV_SERVO_CR ? SERVO_MAX_SPAN_US : 0u,
               !s_have_cal ? "?" : s_cal.valid ? "VALID" : "INVALID");
    printf("==== SELFTEST %u PASS, %u FAIL, %u NOT VERIFIED (a PASS here is not HARDWARE VERIFIED) ====\n",
           rep.pass, rep.fail, rep.not_verified);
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
    case LOG_FLASH:       printf("flash record op rc=%d, CPU blocked %ld us\n", m->a, (long)m->b); break;
    case LOG_WIFI_CFG:    printf("wifi config loaded: source=%s configured=%ld\n", netcfg_source_name(m->a), (long)m->b); break;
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
    printf("[BOOT] calibration: %s(%s) source=%s\n", g_cal_boot.valid ? "VALID" : "INVALID", g_cal_boot.reason,
           cal_source_name(g_cal_boot.source));

    TickType_t last = xTaskGetTickCount();
    uint32_t hb_last_ms[TASK_COUNT];
    for (int i = 0; i < TASK_COUNT; i++) hb_last_ms[i] = to_ms_since_boot(get_absolute_time());
    {   /* "wifi set" draft starts from the saved record (if any) */
        const uint8_t *rec = hal_store_peek(HAL_STORE_NET);
        if (netcfg_decode(rec, HAL_STORE_SECTOR_BYTES, &s_net_draft) != REC_OK) netcfg_init(&s_net_draft);
        net_select_now(&s_net_sel);
        printf("[BOOT] wifi: %s (%s) link_mode=%s compile-time header=%s\n", s_net_sel.wifi_ok ? "CONFIGURED" : "NOT CONFIGURED",
               s_net_sel.reason, link_mode_name(s_net_sel.link_mode), net_compiled_cfg() ? "present" : "absent");
        memset(&s_net_sel, 0, sizeof s_net_sel);
    }
    static con_line_t line;           /* static: 128-byte line buffer off the stack */
    static con_cmd_t cmd;
    uint32_t last_change_seq = 0xFFFFFFFFu, last_state_ms = 0;
    uint32_t wd_withheld = 0;
    bool wd_fed = false;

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
        wd_fed = all_fresh;
        g_stats[TASK_DIAG].state = wd_withheld;

        /* --- logs (bounded per cycle) --- */
        log_msg_t m;
        for (int n = 0; n < 8 && xQueueReceive(qLog, &m, 0) == pdPASS; n++) print_log(&m);

        /* --- status snapshots --- */
        if (xQueuePeek(qCalStatus, &s_cal, 0) == pdPASS) s_have_cal = true;
        static rservo_status_t rst;
        static uint32_t rst_seq_seen;
        bool have_rst = xQueuePeek(qRservoStatus, &rst, 0) == pdPASS;
        if (have_rst && rst.seq != rst_seq_seen) { rst_seq_seen = rst.seq; print_rservo_result(&rst); }
        cc_reply_t rep;
        for (int n = 0; n < QLEN_CAL_REPLY && xQueueReceive(qCalReply, &rep, 0) == pdPASS; n++)
            printf("[CAL] %s %s\n", rep.ok ? "OK " : "ERR", rep.text);
        /* --- USB camera channel: publish "port open", print queued request lines --- */
        if (stdio_usb_connected()) xEventGroupSetBits(egStatus, STATUS_USB_UP);
        else                       xEventGroupClearBits(egStatus, STATUS_USB_UP);
        {
            static usb_line_t ul;
            for (int n = 0; n < QLEN_USB_TX && xQueueReceive(qUsbTx, &ul, 0) == pdPASS; n++) {
                ul.s[USB_LINE_MAX - 1] = '\0';
                fputs(ul.s, stdout);             /* already ends with '\n' (proto_format_request) */
            }
        }
        store_res_t sr;
        while (xQueueReceive(qStoreRes, &sr, 0) == pdPASS) {
            if (sr.ok) {
                printf("[WIFI] OK %s done (CPU blocked %lu us); camera link reloads the configuration\n",
                       sr.kind == STORE_NET_SAVE ? "save" : "clear", (unsigned long)sr.blocked_us);
                cam_ctl_t cc = { CAMCTL_RELOAD };
                if (xQueueSend(qCamCtl, &cc, 0) != pdPASS) printf("[WIFI] ERR camera busy: reload not sent, reboot to apply\n");
                if (sr.kind == STORE_NET_CLEAR) netcfg_init(&s_net_draft);
            } else {
                printf("[WIFI] ERR %s failed: %s (rc=%d)\n", sr.kind == STORE_NET_SAVE ? "save" : "clear", sr.why, sr.rc);
            }
        }
        wifi_test_step_t wt;
        for (int n = 0; n < QLEN_WIFI_TEST && xQueueReceive(qWifiTest, &wt, 0) == pdPASS; n++) {
            printf("[WIFI-TEST] %-11s %s", wt_stage_name(wt.stage), wt_result_name(wt.result));
            if (wt.stage == WT_CONFIG) printf(" (source=%s)", netcfg_source_name((int)wt.detail));
            else if (wt.stage == WT_GOT_IP && wt.result == WT_PASS) { printf(" ip="); print_wifi_ip((uint32_t)wt.detail); }
            else if (wt.stage == WT_SSID_FOUND && wt.result == WT_PASS) printf(" (rssi %ld dBm)", (long)wt.detail);
            else if (wt.stage == WT_TCP_CONNECT && wt.result == WT_PASS) printf(" (port %ld)", (long)wt.detail);
            else if (wt.result == WT_FAIL && wt.stage != WT_DONE) printf(" (code %ld)", (long)wt.detail);
            printf("\n");
        }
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
            printf("[S] %s cnt=[%u,%u,%u] x=%s%.1f duty=%u sonar=%s faults=0x%lx wd_skip=%lu%s\n",
                   fsm_state_name((fsm_state_t)s.state), s.counts[0], s.counts[1], s.counts[2],
                   (have_ms && ms.x_valid) ? "" : "?", have_ms ? (double)ms.x_cm : 0.0, have_ms ? ms.duty : 0,
                   have_ss ? us_status_name(ss.status) : "-", (unsigned long)xEventGroupGetBits(egFaults),
                   (unsigned long)wd_withheld,
                   !s_have_cal ? "" : s_cal.mode_active ? " CAL-MODE" : s_cal.valid ? "" : " CAL-INVALID");
        }

        /* --- console (non-blocking) --- */
        int c, budget = 256;              /* bounded work per cycle */
        while (budget-- > 0 && (c = getchar_timeout_us(0)) != PICO_ERROR_TIMEOUT) {
            bool overflow;
            if (!console_feed(&line, c, &overflow)) {
                if (overflow) printf("[CMD] line too long (max %u chars), ignored\n", CONSOLE_LINE_MAX - 1);
                continue;
            }
            console_parse(line.buf, &cmd);
            switch (cmd.kind) {
            case CON_EMPTY: break;
            case CON_HELP:
                printf("[CMD] commands: rtos | selftest | b or buzz test (buzzer test) | rservo help | rservo status | cal help | cal status | cal ... | wifi help | wifi show | wifi ... |"
                       " link [usb|wifi|both] | servo help | servo status\n");
                break;
            case CON_RTOS: print_rtos_table(&ms, have_ms, &ss, have_ss); break;
            case CON_SELFTEST: run_selftest(hb_last_ms, now, wd_fed, wd_withheld, &ms, have_ms, &ss, have_ss); break;
            case CON_BUZZER: {
                diag_cmd_t d = { DCMD_TONE_TEST };
                if (xQueueSend(qDiagCmd, &d, 0) != pdPASS) printf("[CMD] busy\n");
                else printf("[CMD] buzzer test requested (%s)\n",
                            hal_buzzer_hw_enabled() ? "GP19 PWM" : "GATED OFF: simulated, GP19 untouched");
                break;
            }
            case CON_CAL_HELP: print_cal_help(); break;
            case CON_CAL_STATUS: print_cal_status(); break;
            case CON_SERVO_HELP: print_servo_help(); break;
            case CON_SERVO_STATUS: print_servo_status(&ms, have_ms); break;
            case CON_RSERVO_HELP: print_rservo_help(); break;
            case CON_RSERVO_STATUS: print_rservo_status(&rst, have_rst); break;
            case CON_RSERVO_CMD: {
                rservo_cmd_t rc = { (uint8_t)cmd.num, cmd.us };
                if (xQueueSend(qRservoCmd, &rc, 0) != pdPASS) printf("[RSERVO] ERR busy (command queue full), not sent\n");
                break;
            }
            case CON_WIFI_HELP: print_wifi_help(); break;
            case CON_WIFI_SET_SSID:
                memcpy(s_net_draft.ssid, cmd.text, sizeof s_net_draft.ssid);
                s_net_draft.ssid[NET_SSID_MAX] = '\0';
                s_net_draft.wifi_set = true;
                printf("[WIFI] OK ssid set to \"%s\" (draft; 'wifi save' to store)\n", s_net_draft.ssid);
                break;
            case CON_WIFI_SET_PASS:
                memcpy(s_net_draft.pass, cmd.text, sizeof s_net_draft.pass);
                s_net_draft.pass[NET_PASS_MAX] = '\0';
                s_net_draft.wifi_set = true;
                printf("[WIFI] OK password set (len %u, not shown; draft)\n", (unsigned)strlen(s_net_draft.pass));
                break;
            case CON_WIFI_SET_HOST:
                memcpy(s_net_draft.host, cmd.text, sizeof s_net_draft.host);
                s_net_draft.host[NET_HOST_MAX] = '\0';
                s_net_draft.wifi_set = true;
                printf("[WIFI] OK laptop host %s (draft)\n", s_net_draft.host);
                break;
            case CON_WIFI_SET_PORT:
                s_net_draft.port = (uint16_t)cmd.num;
                printf("[WIFI] OK laptop port %u (draft)\n", (unsigned)s_net_draft.port);
                break;
            case CON_WIFI_SAVE: send_store(STORE_NET_SAVE, true); break;
            case CON_WIFI_CLEAR: send_store(STORE_NET_CLEAR, true); break;
            case CON_LINK_SHOW:
                net_select_now(&s_net_sel);
                printf("[LINK] camera channels: %s (saved), draft %s. usb_open=%u wifi=%s\n", link_mode_name(s_net_sel.link_mode),
                       link_mode_name(s_net_draft.link_mode), (unsigned)!!(xEventGroupGetBits(egStatus) & STATUS_USB_UP),
                       camlink_state_name((int)g_stats[TASK_CAMERA].state));
                memset(&s_net_sel, 0, sizeof s_net_sel);
                break;
            case CON_LINK_SET:
                s_net_draft.link_mode = (uint8_t)cmd.num;
                printf("[LINK] mode %s: saving (stored with the Wi-Fi record)\n", link_mode_name((int)cmd.num));
                send_store(STORE_NET_SAVE, false);
                break;
            case CON_PROTO_LINE: {
                static usb_rx_t ur;
                ur.st = (uint8_t)proto_parse_validation_result(line.buf, &ur.r);
                s_usb_rx_lines++;
                if (ur.st != PROTO_OTHER_TYPE && xQueueSend(qUsbRx, &ur, 0) != pdPASS) s_usb_rx_drops++;
                break;
            }
            case CON_WIFI_SHOW: print_wifi_show(); break;
            case CON_WIFI_TEST: {
                cam_ctl_t cc = { CAMCTL_TEST };
                if (xQueueSend(qCamCtl, &cc, 0) != pdPASS) printf("[WIFI] ERR camera task busy\n");
                else printf("[WIFI] test started (up to ~%u s); results follow as [WIFI-TEST] lines\n",
                            (unsigned)((WIFI_SCAN_TIMEOUT_MS + WIFI_CONNECT_TIMEOUT_MS + CAMERA_TCP_CONNECT_TIMEOUT_MS) / 1000u));
                break;
            }
            case CON_CAL_CMD:
                if (xQueueSend(qCalCmd, &cmd.cal, 0) != pdPASS) printf("[CAL] ERR busy (command queue full), not sent\n");
                break;
            default: printf("[CMD] %s\n", cmd.err[0] ? cmd.err : "?"); break;
            }
            memset(&cmd, 0, sizeof cmd);      /* may hold a password */
            memset(line.buf, 0, sizeof line.buf);
        }
    }
}
