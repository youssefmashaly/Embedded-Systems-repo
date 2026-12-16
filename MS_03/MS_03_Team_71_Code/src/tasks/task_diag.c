/*
 * task_diag.c - Diagnostics task (priority 1, 250 ms). SOLE OWNER OF STDIO.
 *  - Pair C USB protocol: hello on connect; state on change + heartbeat only while
 *    a laptop telemetry lease is active (renewed with `telemetry on`).
 *  - Human 250 ms "[S] ..." line only in console verbose mode; boot is quiet.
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
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include "pico/stdlib.h"
#include "web_control.h"
#include "servo_cal.h"
#include "reset_test.h"
#include "manual_demo.h"
#include "hardware/watchdog.h"
#include "motor_bench.h"
#include "rtos_app.h"
#include "tuning.h"
#include "safe_halt.h"
#include "hal.h"
#include "motion_safety.h"
#include "auto_rail.h"
#include "manual_jog.h"
#include "actuator_logic.h"
#include "proto.h"
#include "console.h"
#include "diag_output.h"
#include "calib.h"
#include "cal_ctl.h"
#include "selftest.h"
#include "rservo_logic.h"

/* Diagnostics remains the only formatter. Complete public status/ack lines are copied to
 * the existing CameraWiFi task's TCP socket. Never copy Wi-Fi provisioning text/secrets. */
static wifi_tx_line_t s_wifi_line;
static size_t s_wifi_len;
static bool s_wifi_overflow;
static bool wifi_public_line(const char *s)
{
    return s[0] == '{' || strncmp(s, "[DEMO]", 6) == 0 ||
           strncmp(s, "[RESET-TEST]", 12) == 0 ||
           strncmp(s, "[DSERVO]", 8) == 0 || strncmp(s, "[RSERVO]", 8) == 0 ||
           strncmp(s, "[MOTOR-BENCH]", 13) == 0 ||
           strncmp(s, "[RAIL]", 6) == 0 ||
           strncmp(s, "[CMD] buzzer", 12) == 0 ||
           strncmp(s, "[BUZZ]", 6) == 0 ||
           strncmp(s, " marks=", 7) == 0 ||
           strncmp(s, "configured ABSOLUTE", 19) == 0 ||
           strncmp(s, "status: gates_closed=", 21) == 0 ||
           strncmp(s, "[WIFI] IP=", 10) == 0 ||
           strncmp(s, "[WIFI] laptop TCP attempt", 25) == 0;
}
static int wifi_diag_printf(const char *fmt, ...)
{
    static char chunk[2048];
    va_list args, copy;
    va_start(args, fmt);
    if (!(xEventGroupGetBits(egStatus) & STATUS_WIFI_DASHBOARD)) {
        int result = stdio_usb_connected() ? vprintf(fmt, args) : 0;
        va_end(args);
        s_wifi_len = 0;
        return result;
    }
    va_copy(copy, args);
    int result = stdio_usb_connected() ? vprintf(fmt, args) : 0;
    int n = vsnprintf(chunk, sizeof chunk, fmt, copy);
    va_end(copy);
    va_end(args);
    if (n < 0 || (size_t)n >= sizeof chunk) { s_wifi_overflow = true; return result; }
    for (int i = 0; i < n; ++i) {
        if (chunk[i] == '\n') {
            if (s_wifi_overflow) {
                g_wifi_tx_oversize++;                       /* dropped whole, never truncated */
            } else if (s_wifi_len < sizeof s_wifi_line.s - 1) {
                s_wifi_line.s[s_wifi_len++] = '\n';
                s_wifi_line.s[s_wifi_len] = '\0';
                if (wifi_public_line(s_wifi_line.s)) {
                    if (s_wifi_len > g_wifi_tx_max_len) g_wifi_tx_max_len = (uint32_t)s_wifi_len;
                    if (xQueueSend(qWifiTx, &s_wifi_line, 0) != pdPASS) {
                        g_wifi_tx_qdrops++;
                        static wifi_tx_line_t dropped;
                        (void)xQueueReceive(qWifiTx, &dropped, 0);
                        (void)xQueueSend(qWifiTx, &s_wifi_line, 0);
                    }
                }
            }
            s_wifi_len = 0; s_wifi_overflow = false;
        } else if (!s_wifi_overflow) {
            if (s_wifi_len < sizeof s_wifi_line.s - 2) s_wifi_line.s[s_wifi_len++] = chunk[i];
            else s_wifi_overflow = true;
        }
    }
    return result;
}
#define printf wifi_diag_printf

static bool wifi_console_allowed(const con_cmd_t *c, const char *line)
{
    switch (c->kind) {
    case CON_TELEMETRY_ON: case CON_MOTION_STATUS: case CON_BUZZER:
    case CON_RSERVO_STATUS: case CON_DSERVO_STATUS:
    case CON_MOTOR_BENCH: case CON_MANUAL_DEMO: case CON_AUTO_RAIL:
    case CON_AUTO_SUB: return true;
    case CON_PROTO_LINE: return strncmp(line, "{\"type\":\"control\"", 17) == 0;
    case CON_RSERVO_CMD:
        return c->num == SERVO_CMD_DROP_TEST || c->num == SERVO_CMD_RESET_TEST_START ||
               c->num == SERVO_CMD_RESET_TEST_STOP ||
               (c->num == SERVO_CMD_CAL_START && c->gate == ACT_GATE_RESET && c->us == 1150u) ||
               (c->num == SERVO_CMD_STEP && c->gate == ACT_GATE_RESET &&
                (c->step == -50 || c->step == 50));
    default: return false;
    }
}

static bool usb_mutation_blocked(const con_cmd_t *c, const char *line)
{
    if (c->kind == CON_PROTO_LINE) return strncmp(line, "{\"type\":\"control\"", 17) == 0;
    if (c->kind == CON_RSERVO_CMD)
        return c->num != SERVO_CMD_RESET_TEST_STOP && c->num != SERVO_CMD_RESET_OFF &&
               c->num != SERVO_CMD_CAL_ABORT;
    if (c->kind == CON_MOTOR_BENCH) return c->num != 4 && c->num != 5; /* STOP/status */
    if (c->kind == CON_MOTION_CMD || c->kind == CON_AUTO_RAIL || c->kind == CON_AUTO_SUB)
        return c->num != MCMD_STOP && c->num != 0;
    if (c->kind == CON_MANUAL_DEMO) return c->num != SERVO_CMD_DEMO_OFF && c->num != SERVO_CMD_DEMO_STATUS;
    return c->kind == CON_BUZZER || c->kind == CON_CAL_CMD || c->kind == CON_WIFI_SAVE ||
           c->kind == CON_WIFI_CLEAR || c->kind == CON_WIFI_TEST || c->kind == CON_LINK_SET;
}

_Static_assert(ST_TASKS == TASK_COUNT, "selftest task table size");
_Static_assert(ST_BUTTONS == BTN_COUNT, "selftest button table size");

#define DIAG_FW_NAME "team71-ms3-rtos"

static const struct { const char *name; QueueHandle_t *q; } k_queues[] = {
    { "qButtons", &qButtons }, { "qMotionCmd", &qMotionCmd }, { "qMotionEvt", &qMotionEvt },
    { "qSonarLatest", &qSonarLatest }, { "qActuatorCmd", &qActuatorCmd }, { "qActuatorEvt", &qActuatorEvt },
    { "qCameraReq", &qCameraReq }, { "qCameraResult", &qCameraResult }, { "qLog", &qLog },
    { "qDiagCmd", &qDiagCmd }, { "qCalCmd", &qCalCmd }, { "qCalReply", &qCalReply },
    { "qMotorBenchReply", &qMotorBenchReply },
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

static void print_wifi_ip(uint32_t a)   /* lwIP stores IPv4 in network byte order */
{
    printf("%u.%u.%u.%u", (unsigned)(a & 0xFF), (unsigned)((a >> 8) & 0xFF), (unsigned)((a >> 16) & 0xFF),
           (unsigned)(a >> 24));
}

static const char *tcp_err_text(int32_t e)
{
    switch (e) {
    case 0:   return "ok / not tried";
    case -1:  return "no answer within the connect timeout (firewall drop, client isolation or wrong host)";
    case -2:  return "host is not an IPv4 address";
    case -3:  return "no socket";
    case 104: return "refused/reset (nothing listening on that port, or firewall reject)";
    case 113: return "no route to host";
    default:  return "lwIP errno";
    }
}

/* Pico address, target and the last TCP connect result: "same subnet?" at a glance. */
static void print_wifi_net(void)
{
    printf("[WIFI] pico ip="); print_wifi_ip(g_wifi_ip);
    printf(" mask="); print_wifi_ip(g_wifi_mask);
    printf(" gw="); print_wifi_ip(g_wifi_gw);
    printf(" -> laptop %s:%u\n", s_net_sel.cfg.host, (unsigned)s_net_sel.cfg.port);
    printf("[WIFI] last tcp=%ld (%s) radio_power_save=off\n", (long)g_wifi_tcp_err, tcp_err_text(g_wifi_tcp_err));
    uint32_t now = to_ms_since_boot(get_absolute_time());
    printf("[WIFI] sessions=%lu up_for_ms=%lu lines_sent=%lu last_tx_ago_ms=%ld last_rx_ago_ms=%ld send_fails=%lu\n",
           (unsigned long)g_wifi_sessions,
           (unsigned long)(g_wifi_session_ms && (xEventGroupGetBits(egStatus) & STATUS_LINK_UP) ? now - g_wifi_session_ms : 0),
           (unsigned long)g_wifi_lines_sent,
           g_wifi_last_tx_ms ? (long)(now - g_wifi_last_tx_ms) : -1L,
           g_wifi_last_rx_ms ? (long)(now - g_wifi_last_rx_ms) : -1L,
           (unsigned long)g_wifi_send_fails);
    printf("[WIFI] longest_line=%lu/%u oversize_dropped=%lu queue_dropped=%lu last_session_end=%s\n",
           (unsigned long)g_wifi_tx_max_len, (unsigned)(WIFI_TX_LINE_MAX - 1),
           (unsigned long)g_wifi_tx_oversize, (unsigned long)g_wifi_tx_qdrops, g_wifi_last_end);
}

static void print_wifi_show(void)
{
    net_select_now(&s_net_sel);
    netcfg_format_show(&s_net_sel.cfg, netcfg_source_name(s_net_sel.wifi_source), s_show, sizeof s_show);
    printf("[WIFI] active: %s %s\n", s_net_sel.wifi_ok ? "CONFIGURED" : "NOT CONFIGURED", s_net_sel.reason);
    printf("[WIFI]   %s\n", s_show);
    netcfg_format_show(&s_net_draft, "draft", s_show, sizeof s_show);
    printf("[WIFI] draft: %s\n", s_show);
    print_wifi_net();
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
    printf("[RSERVO] MG996R RESET GP14 is attached: boot PWM OFF, output LOW. CLOSED=1150 us observed; first powered pulse can still jump.\n"
           "  rservo off             force GP14 PWM OFF / output LOW (also aborts calibration)\n"
           "  rservo cal start %s  EXPLICIT first pulse; never sent on startup\n"
           "  1500 us is REFUSED: this attached mechanism was observed stalling UP at that pulse.\n"
           "  rservo step -50|+50    %s\n"
           "  rservo step -25|+25    %s\n"
           "  rservo mark closed|open  record the observed endpoint without moving\n"
           "  rservo cal finish      accept marks only at CLOSED; automatic Reset stays disabled\n"
           "  rservo cal abort       PWM OFF and leave calibration unarmed\n"
           "  rservo status          GP14 PWM OFF/ACTIVE, RAM marks, type/auto interlocks\n"
           "  rservo closed|open <us>  legacy direct writes REFUSED; use bounded steps\n"
           "  rservo test            REFUSED while automatic Reset is disabled\n"
           "  rservo demo start      supervised 500 us bench cycle (smooth down, slow 5 us lift to 1100, 50 us seat to 1150, 2 s CLOSED hold); explicitly starts at 1150 us CLOSED, never on boot\n"
           "  rservo demo stop       immediately disarm GP14 PWM and abort the bench cycle\n"
           "  Build flags: attached probe=%u, automatic reset=%u, EXPERIMENTAL_600US=%u.\n"
           "  %s\n"
           "  If the gate stalls or strains, CUT SERVO 5 V POWER IMMEDIATELY.\n"
           "  First pulse can move a powered attached servo abruptly. See servo runbook.\n"
           "  The drop servo (GP15) is never moved by these commands.\n",
           RESET_SERVO_EXPERIMENTAL_600US_ENABLED ? "1150" : "<us>",
           RESET_SERVO_EXPERIMENTAL_600US_ENABLED ? "one manual DOWN/UP step" : "legacy coarse step",
           RESET_SERVO_EXPERIMENTAL_600US_ENABLED ? "REFUSED in experimental build" : "standard fine step",
           RESET_SERVO_ATTACHED_PROBE_ENABLED, RESET_SERVO_AUTOMATIC_ENABLED,
           RESET_SERVO_EXPERIMENTAL_600US_ENABLED,
           RESET_SERVO_EXPERIMENTAL_600US_ENABLED ?
           "500..999 us EXPERIMENTAL / OUTSIDE VERIFIED SERVO SPECIFICATIONS; below 500 and above 1150 us REFUSED" :
           "Below 1000 us REFUSED; experimental bench flag is OFF");
}

static void print_dservo_help(void)
{
    printf("[DSERVO] SG90 DROP GP15: physically observed CLOSED=2000 us, OPEN=1000 us LEFT; motor supply OFF for test.\n"
           "  dservo status | cal start | step -50|+50 | mark closed|open | cal finish | cal abort | test\n"
           "  Optional recalibration starts at 2000 us CLOSED; only use with clear travel.\n"
           "  Mark OPEN only after the LEFT position is clear of the mechanical stop.\n"
           "  Test needs both gates closed, no fault, no motor motion, and completed calibration.\n");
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
    printf("[RSERVO] GP14 PWM=%s SIO=%s | logic gate=%s (physical position unmeasured) test=%s last pulse=%uus | RAM placeholders/trims: closed=%uus open=%uus | tuning.h defaults "
           "closed=%uus open=%uus | probe window %u..%uus, EXPERIMENTAL_600US=%u\n",
           r->reset_pwm_active ? "ACTIVE" : "OFF", r->reset_pwm_active ? "PWM" : "LOW",
           gate_pos_name((gate_pos_t)r->gate_pos), rsv_phase_name((rsv_phase_t)r->phase), (unsigned)r->gp14_us,
           (unsigned)r->closed_us, (unsigned)r->open_us, RESET_SERVO_CLOSED_US, RESET_SERVO_OPEN_US,
           RESET_SERVO_MIN_SAFE_US, RESET_SERVO_PROBE_MAX_US,
           RESET_SERVO_EXPERIMENTAL_600US_ENABLED);
    if (RESET_SERVO_EXPERIMENTAL_600US_ENABLED)
        printf("[RSERVO] 500..999 us EXPERIMENTAL / OUTSIDE VERIFIED SERVO SPECIFICATIONS; 500 us %s; first pulse 1150 us ONLY; manual 50 us steps with >=%u ms between accepted pulses; cut servo 5 V for strain or stall\n",
               RESET_SERVO_TEST_CYCLE_VERIFIED ? "bench-verified on this mechanism" : "UNVERIFIED",
               RESET_SERVO_EXPERIMENTAL_STEP_DWELL_MS);
    printf("[RSERVO] CLOSED reference=0 degrees physically observed at %u us; other angles UNKNOWN, actual commanded pulse shown above\n",
           RESET_SERVO_CLOSED_US);
    printf("[RSERVO] travel estimate %u ms, gate timeout %u ms, reset hold %u ms; variant (positional/CR) NOT KNOWN\n",
           RESET_SERVO_TRAVEL_MS, SERVO_MOVE_TIMEOUT_MS, RESET_HOLD_MS);
    print_rservo_paste(r);
    printf("[RSERVO] calibration=%s active=%u marks closed=%u open=%u; motor supply must remain OFF for horn tests\n",
           r->reset_ready ? "ARMED" : "UNARMED", r->reset_cal_active,
           r->reset_marked_closed, r->reset_marked_open);
    printf("[RSERVO] draft closed=%uus open=%uus; current GP14=%uus\n",
           r->reset_draft_closed_us, r->reset_draft_open_us, r->gp14_us);
    printf("[RSERVO] observed UP-stall pulse %uus is refused in calibration; no pulse is sent while PWM OFF\n",
           RESET_SERVO_KNOWN_UP_STALL_US);
    printf("[RSERVO] attached probe=%u automatic reset=%u; positional type verified=%u DOWN travel verified=%u\n",
           RESET_SERVO_ATTACHED_PROBE_ENABLED, RESET_SERVO_AUTOMATIC_ENABLED,
           RESET_SERVO_POSITIONAL_VERIFIED, RESET_SERVO_DOWN_TRAVEL_VERIFIED);
    printf("[RESET-TEST] ready=%u full_cycle_physically_verified=%u requested_open=%uus hold=%ums phase=%s; first commanded pulse is %uus CLOSED when GP14 is OFF; 500 us remains outside documented servo specifications\n",
           r->reset_test_ready, r->reset_test_verified, RESET_SERVO_TEST_OPEN_US,
           RESET_SERVO_TEST_HOLD_MS,
           reset_test_phase_name((reset_test_phase_t)r->reset_test_phase), RESET_SERVO_CLOSED_US);
}

static void print_dservo_status(const rservo_status_t *r, bool have)
{
    if (!have) { printf("[DSERVO] no status yet\n"); return; }
    printf("[DSERVO] GP15 now=%uus | RAM closed=%uus open=%uus | calibration=%s active=%u marks closed=%u open=%u | window %u..%uus step=%uus\n",
           r->gp15_us, r->drop_closed_us, r->drop_open_us,
           r->drop_ready ? "ARMED" : "UNARMED", r->drop_cal_active,
           r->drop_marked_closed, r->drop_marked_open,
           DROP_SERVO_MIN_SAFE_US, DROP_SERVO_MAX_SAFE_US, SERVO_CAL_STEP_US);
    printf("[DSERVO] draft closed=%uus open=%uus; current GP15=%uus\n",
           r->drop_draft_closed_us, r->drop_draft_open_us, r->gp15_us);
}

static void print_servo_safety(void)
{
    sup_status_t s = {0}; motor_status_t m = {0};
    bool hs = xQueuePeek(qSupStatus, &s, 0) == pdPASS;
    bool hm = xQueuePeek(qMotorStatus, &m, 0) == pdPASS;
    printf("[SERVO] safety FSM=%s pieces=%u motor=%s duty=%u faults=0x%lx; calibration needs IDLE/HOMING, no pieces, motor stopped, no fault; support the attached reset gate and keep servo 5 V cutoff ready\n",
           hs ? fsm_state_name((fsm_state_t)s.state) : "UNKNOWN", hs ? s.total : 0,
           hm ? (m.moving ? "MOVING" : "STOPPED") : "UNKNOWN", hm ? m.duty : 0,
           (unsigned long)((uint32_t)xEventGroupGetBits(egFaults) & FAULT_ALL_MASK));
}

static void print_rservo_result(const rservo_status_t *r)
{
    if (r->last_cmd == SERVO_CMD_RESET_OFF) {
        printf("[RSERVO] off: %s; GP14 PWM=%s\n",
               rsv_result_text((rsv_result_t)r->last_result),
               r->reset_pwm_active ? "ACTIVE" : "OFF");
        return;
    }
    if (r->last_cmd >= SERVO_CMD_CAL_START && r->last_cmd <= SERVO_CMD_CAL_ABORT) {
        printf("[%s] calibration seq=%lu cmd=%u %s, pulse now=%uus; gate %s\n",
               r->last_gate == ACT_GATE_DROP ? "DSERVO" : "RSERVO",
               (unsigned long)r->seq, r->last_cmd,
               servo_cal_result_name((servo_cal_result_t)r->last_result),
               r->last_gate == ACT_GATE_DROP ? r->gp15_us : r->gp14_us,
               r->last_gate == ACT_GATE_DROP ? (r->drop_ready ? "ARMED" : "UNARMED") :
                                                (r->reset_ready ? "ARMED" : "UNARMED"));
        return;
    }
    if (r->last_cmd == SERVO_CMD_DROP_TEST) {
        printf("[DSERVO] SG90 GP15 test: %s | GP15=%uus | %s\n",
               rsv_result_text((rsv_result_t)r->last_result), r->gp15_us,
               r->drop_ready ? "ARMED" : "UNARMED");
        return;
    }
    printf("[RSERVO] %s", rsv_cmd_name(r->last_cmd));
    if (r->last_cmd == RSV_CMD_CLOSED || r->last_cmd == RSV_CMD_OPEN) printf(" %u", (unsigned)r->last_us);
    printf(": %s", rsv_result_text((rsv_result_t)r->last_result));
    if (r->last_result == RSV_R_OK && r->last_cmd == RSV_CMD_CLOSED) printf(" (GP14 now %uus)", (unsigned)r->gp14_us);
    printf("\n");
    if (r->last_result == RSV_R_TEST_DONE) print_rservo_paste(r);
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

/* heap_4 initializes its counters only on the first pvPortMalloc. Reading zero before
 * that is not evidence of exhaustion. HeapStats exposes the allocation count without
 * allocating memory; a truly exhausted initialized heap remains distinguishable. */
static bool heap_snapshot(HeapStats_t *h)
{
    memset(h, 0, sizeof *h);
    vPortGetHeapStats(h);
    return st_heap_initialized(h->xAvailableHeapSpaceInBytes, h->xNumberOfSuccessfulAllocations);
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
    HeapStats_t heap;
    if (heap_snapshot(&heap))
        printf("\nheap_4 free=%lu min_ever_free=%lu reserved=%u largest_block=%lu allocs=%lu frees=%lu\n",
               (unsigned long)heap.xAvailableHeapSpaceInBytes,
               (unsigned long)heap.xMinimumEverFreeBytesRemaining,
               (unsigned)configTOTAL_HEAP_SIZE, (unsigned long)heap.xSizeOfLargestFreeBlockInBytes,
               (unsigned long)heap.xNumberOfSuccessfulAllocations,
               (unsigned long)heap.xNumberOfSuccessfulFrees);
    else
        printf("\nheap_4 UNINITIALIZED (no dynamic allocation yet); reserved=%u B, free/min unavailable\n",
               (unsigned)configTOTAL_HEAP_SIZE);
    printf("faults: "); print_faults((uint32_t)xEventGroupGetBits(egFaults)); printf("\n");
    if (have_ms) {
        printf("motor: state=%s duty=%u dir=%d x=%.2f%s%s target=%.2f reference=%u HOME_ESTIMATED=%u aligned_col=%u calibrated=%u\n",
               ms_state_name((ms_state_t)ms->ms_state), ms->duty, ms->dir, (double)ms->x_cm,
               ms->x_valid ? "" : "(invalid)", ms->position_estimated ? "(estimate)" : "",
               (double)ms->target_cm, ms->homed, ms->home_estimated, ms->aligned_column, ms->calibrated);
        printf("motion feedback: raw=%.2fcm filtered=%.2fcm HOME=%.2fcm x=%.2fcm target=%.2fcm error=%+.2fcm col=%u sensor_valid=%u age=%lums sign=%+d GP18=%u aligned=%u fault=0x%lx\n",
               (double)ms->sonar_raw_cm, (double)ms->sonar_filtered_cm,
               (double)ms->home_distance_cm, (double)ms->x_cm, (double)ms->target_cm,
               (double)ms->error_cm, ms->selected_column, ms->sonar_valid,
               (unsigned long)ms->sonar_age_ms, ms->sonar_sign, ms->raw_right,
               ms->aligned_column, (unsigned long)ms->fault_bits);
        if (TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C) {
            printf("manual survey (RAM, relative to HOME):");
            for (unsigned i = 0; i < 3; ++i) {
                printf(" C%u=", i + 1u);
                if (ms->survey_marks_mask & (1u << i)) printf("%.2fcm", (double)ms->survey_column_cm[i]);
                else printf("UNMARKED");
            }
            printf(" marks=0x%x/0x7 nominal_match=%u; motor interlocks direction=%u end_protection=%u sonar_targets=%u\n",
                   ms->survey_marks_mask, ms->survey_matches_nominals,
                   MOTOR_DIRECTION_VERIFIED, MOTOR_END_PROTECTION_VERIFIED, MOTOR_SONAR_TARGETS_VERIFIED);
            printf("configured ABSOLUTE echoes (persisted tuning): HOME=%.2f C1=%.2f C2=%.2f C3=%.2f cm; HOME/C1 auto=%s; sonar stop/align bands=%.2f/%.2f cm (unverified)\n",
                   (double)HOME_SONAR_CM, (double)COLUMN1_SONAR_CM,
                   (double)COLUMN2_SONAR_CM, (double)COLUMN3_SONAR_CM,
                   MOTOR_SONAR_NEAR_TARGETS_VERIFIED ? "ALLOWED_BY_SENSOR_FLAG" : "BLOCKED",
                   (double)MOTOR_SONAR_STOP_BAND_CM, (double)MOTOR_SONAR_ALIGN_TOLERANCE_CM);
            printf("[MOTION] acceptance +/- cm: HOME=%.2f C1=%.2f C2=%.2f C3=%.2f; hysteresis=%.2f; C3 requires GP18 LOW and verified coast\n",
                   (double)MOTOR_SONAR_HOME_TOLERANCE_CM, (double)MOTOR_SONAR_C1_TOLERANCE_CM,
                   (double)MOTOR_SONAR_C2_TOLERANCE_CM, (double)MOTOR_SONAR_C3_TOLERANCE_CM,
                   (double)MOTOR_SONAR_HYSTERESIS_CM);
        }
        if (TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C)
            printf("FAR GP18 raw=%u (HIGH=pressed OR disconnected) rises=%lu stop_latency last=%luus worst=%luus\n",
                   ms->raw_right, (unsigned long)ms->right_raw_triggers,
                   (unsigned long)ms->stop_latency_last_us, (unsigned long)ms->stop_latency_worst_us);
        else
            printf("limits raw R=%u L=%u cond R=%u L=%u raw_trig R=%lu L=%lu stop_latency last=%luus worst=%luus\n",
                   ms->raw_right, ms->raw_left, ms->cond_right, ms->cond_left,
                   (unsigned long)ms->right_raw_triggers, (unsigned long)ms->left_raw_triggers,
                   (unsigned long)ms->stop_latency_last_us, (unsigned long)ms->stop_latency_worst_us);
    }
    if (have_ms)
        printf("motor driver: %s pulse=%uus neutral=%uus deadband=%uus max_span=+-%uus calibration=%s\n",
               ms->driver_name ? ms->driver_name : "?", (unsigned)ms->pulse_us, (unsigned)ms->servo_neutral_us,
               (unsigned)ms->servo_deadband_us, TEAM71_MOTOR_DRIVER == MOTOR_DRV_SERVO_CR ? SERVO_MAX_SPAN_US : 0u,
               !s_have_cal ? "?" : s_cal.valid ? "VALID" : "INVALID");
    if (have_ss) {
        uint64_t age = time_us_64() - ss->timestamp_us;
        printf("sonar: %s raw=%.2fcm ", us_status_name(ss->status), (double)ss->raw_cm);
        if (ss->valid) printf("filtered=%.2fcm ", (double)ss->cm);
        else printf("filtered=INVALID ");
        printf("age=%lums seq=%lu isr_count=%lu isr_max=%luus\n",
               (unsigned long)(age / 1000u), (unsigned long)ss->sequence,
               (unsigned long)hal_echo_isr_count(), (unsigned long)hal_echo_isr_max_us());
    }
    EventBits_t st = xEventGroupGetBits(egStatus);
    printf("status: gates_closed=%u wifi=%u link=%u buzzer_hw=%s servo_slice7_inits=%lu\n",
           (unsigned)!!(st & STATUS_GATES_CLOSED), (unsigned)!!(st & STATUS_WIFI_UP),
           (unsigned)!!(st & STATUS_LINK_UP), hal_buzzer_hw_enabled() ? "ENABLED" : "GATED_OFF",
           (unsigned long)hal_servo_init_count());
    if (TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C)
        printf("gate movement interlock: requires both logic gates CLOSED, both servos calibrated, no servo calibration active, automatic RESET enabled=%u; not a physical gate sensor; manual sonar survey may proceed while motor stopped\n",
               RESET_SERVO_AUTOMATIC_ENABLED);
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
    HeapStats_t heap;
    in.heap_initialized = heap_snapshot(&heap);
    in.heap_free = (uint32_t)heap.xAvailableHeapSpaceInBytes;
    in.heap_min_ever_free = (uint32_t)heap.xMinimumEverFreeBytesRemaining;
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
    char dist[16], targ[16], raw[16], filtered[16], home[16], auto_home[16], err[16];
    if (have_ms && ms->x_valid && ms->sonar_valid) snprintf(dist, sizeof dist, "%.2f", (double)ms->x_cm); else strcpy(dist, "null");
    if (have_ms && ms->target_cm == ms->target_cm && s->selected) snprintf(targ, sizeof targ, "%.2f", (double)ms->target_cm);
    else strcpy(targ, "null");
    if (have_ms && isfinite(ms->sonar_raw_cm) && ms->sonar_raw_cm >= 0.0f)
        snprintf(raw, sizeof raw, "%.2f", (double)ms->sonar_raw_cm);
    else strcpy(raw, "null");
    if (have_ms && ms->sonar_valid && isfinite(ms->sonar_filtered_cm))
        snprintf(filtered, sizeof filtered, "%.2f", (double)ms->sonar_filtered_cm);
    else strcpy(filtered, "null");
    if (have_ms && ms->homed) snprintf(home, sizeof home, "%.2f", (double)ms->home_distance_cm); else strcpy(home, "null");
    if (have_ms && ms->auto_home_witnessed)
        snprintf(auto_home, sizeof auto_home, "%.2f", (double)ms->auto_home_ref_cm);
    else strcpy(auto_home, "null");
    if (have_ms && ms->x_valid && ms->sonar_valid) snprintf(err, sizeof err, "%.2f", (double)ms->error_cm); else strcpy(err, "null");
    printf("{\"type\":\"state\",\"proto\":1,\"boot_id\":%lu,\"t_ms\":%lu,\"phase\":\"%s\",\"selected_column\":%u,"
           "\"counts\":[%u,%u,%u],\"total\":%u,\"col_enabled\":[%s,%s,%s],\"drop_enabled\":%s,"
           "\"confirm_enabled\":%s,\"start_over_enabled\":%s,"
           "\"motion\":{\"moving\":%s,\"aligned\":%s,\"fault\":%s,\"fault_bits\":%lu,\"distance_cm\":%s,\"target_cm\":%s,\"tolerance_cm\":%.2f,\"position_estimated\":%s,\"home_estimated\":%s,\"sonar_raw_cm\":%s,\"sonar_filtered_cm\":%s,\"home_distance_cm\":%s,\"error_cm\":%s,\"sonar_age_ms\":%lu,\"sonar_valid\":%s,\"sonar_sign\":%d,\"selected_column\":%u,\"gp18_high\":%s,\"direction\":%d,\"pwm_pct\":%u,\"bench_armed\":%s,\"bench_running\":%s,\"bench_dir\":%u,\"bench_level\":%u,\"bench_completed_level\":%u,\"bench_last_result\":%u,\"bench_result_seq\":%lu,\"bench_guard_bits\":%u},"
           "\"drop_gate_open\":%s,\"reset_gate_open\":%s,",
           (unsigned long)g_boot_id, (unsigned long)(time_us_64() / 1000u), fsm_state_name((fsm_state_t)s->state),
           s->selected, s->counts[0], s->counts[1], s->counts[2], s->total,
           s->col_enabled[0] ? "true" : "false", s->col_enabled[1] ? "true" : "false",
           s->col_enabled[2] ? "true" : "false", s->drop_enabled ? "true" : "false",
           s->confirm_enabled ? "true" : "false", s->start_over_enabled ? "true" : "false",
           have_ms && ms->moving ? "true" : "false", s->motion_aligned ? "true" : "false",
           s->motion_fault ? "true" : "false",
           (unsigned long)((uint32_t)xEventGroupGetBits(egFaults) & FAULT_ALL_MASK), dist, targ,
           (double)(have_ms ? ms->tolerance_cm : 0),
           (have_ms && ms->position_estimated) ? "true" : "false",
           (have_ms && ms->home_estimated) ? "true" : "false",
           raw, filtered, home, err, (unsigned long)(have_ms ? ms->sonar_age_ms : 0),
           (have_ms && ms->sonar_valid) ? "true" : "false", have_ms ? ms->sonar_sign : 0,
           have_ms ? ms->selected_column : 0,
           (have_ms && ms->raw_right) ? "true" : "false", have_ms ? ms->dir : 0,
           have_ms ? ms->duty : 0,
           (have_ms && ms->bench_armed) ? "true" : "false",
           (have_ms && ms->bench_running) ? "true" : "false", have_ms ? ms->bench_dir : 0,
           have_ms ? ms->bench_level : 0, have_ms ? ms->bench_completed_level : 0,
           have_ms ? ms->bench_last_result : 0,
           (unsigned long)(have_ms ? ms->bench_result_seq : 0),
           have_ms ? ms->bench_guard_bits : 0,
           s->drop_gate_open ? "true" : "false", s->reset_gate_open ? "true" : "false");
    printf("\"auto_rail\":{\"phase\":\"%s\",\"column\":%u,\"sequence_step\":%u,\"sequence_kind\":%u,\"subsystem_mode\":%s,\"left_only\":%s,\"target_cm\":%.2f,\"tolerance_cm\":%.2f,\"error_cm\":%.2f,\"stable\":%u,\"result_seq\":%lu,\"reason\":\"%s\",\"limit_mode\":\"%s\",\"home_witnessed\":%s,\"home_ref_cm\":%.2f,\"stop_echo_cm\":%.2f,\"post_stop_change_cm\":%.2f,\"home_limit_installed\":%s,\"gp20_high\":%s,\"direction_verified\":%s,\"end_verified\":%s,\"targets_verified\":%s,\"near_verified\":%s,\"coast_verified\":%s,",
           auto_rail_phase_name((ar_phase_t)(have_ms ? ms->auto_phase : 0)),
           have_ms ? ms->auto_column : 0, have_ms ? ms->auto_sequence_step : 0,
           have_ms ? ms->auto_sequence_kind : 0,
           have_ms && ms->auto_subsystem_mode ? "true" : "false",
           have_ms && ms->auto_left_only ? "true" : "false",
           (double)(have_ms ? ms->auto_target_cm : 0), (double)(have_ms ? ms->auto_tolerance_cm : 0),
           (double)(have_ms ? ms->auto_error_cm : 0), have_ms ? ms->auto_verify_count : 0,
           (unsigned long)(have_ms ? ms->auto_result_seq : 0),
           have_ms && ms->auto_reason ? ms->auto_reason : "IDLE",
           RAIL_LIMIT_CONFIGURATION == RAIL_SINGLE_FAR_LIMIT ? "SINGLE_FAR_LIMIT" : "TWO_LIMITS",
           have_ms && ms->auto_home_witnessed ? "true" : "false",
           (double)(have_ms ? ms->auto_home_ref_cm : 0),
           (double)(have_ms ? ms->auto_stop_position_cm : 0),
           (double)(have_ms ? ms->auto_observed_coast_cm : 0),
           RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS && MOTOR_HOME_LIMIT_INSTALLED ? "true" : "false",
           RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS && MOTOR_HOME_LIMIT_INSTALLED ?
               (have_ms && ms->raw_left ? "true" : "false") : "null",
           MOTOR_DIRECTION_VERIFIED ? "true" : "false",
           MOTOR_END_PROTECTION_VERIFIED ? "true" : "false",
           MOTOR_SONAR_TARGETS_VERIFIED ? "true" : "false",
           MOTOR_SONAR_NEAR_TARGETS_VERIFIED ? "true" : "false",
           MOTOR_STOPPING_DISTANCE_VERIFIED ? "true" : "false");
    printf("\"manual_home_confirmed\":%s,\"manual_ref_valid\":%s,\"manual_ref_column\":%u,\"timed_only\":%s,\"reverse_c2_ready\":%s,\"last_home_c2_on_ms\":%lu,\"calibration_armed\":%s,\"calibration_saved\":%s,\"calibration_reason\":\"%s\",",
           have_ms && ms->auto_manual_home_confirmed ? "true" : "false",
           have_ms && ms->auto_manual_reference_valid ? "true" : "false",
           have_ms ? ms->auto_manual_reference_column : 0,
           have_ms && ms->auto_timed_only ? "true" : "false",
           have_ms && ms->auto_reverse_c2_ready ? "true" : "false",
           (unsigned long)(have_ms ? ms->auto_last_home_c2_on_ms : 0),
           have_ms && ms->auto_calibration_armed ? "true" : "false",
           have_ms && ms->auto_calibration_saved ? "true" : "false",
           have_ms && ms->auto_calibration_reason ? ms->auto_calibration_reason : "NO_MEASURED_JOG");
    printf("\"position\":\"%s\",\"position_tracked\":%s,\"route_ms\":[%lu,%lu,%lu,%lu],"
           "\"route_adj_ms\":[%ld,%ld,%ld,%ld],\"route_dir\":[%d,%d,%d,%d],"
           "\"route_block\":[\"%s\",\"%s\",\"%s\",\"%s\"],"
           "\"gp18_return\":{\"state\":\"%s\",\"trip_at\":\"%s\",\"trip_est_ms\":%lu,"
           "\"return_ms\":%lu,\"past_c3_ms\":%lu,\"pending\":%s,\"running\":%s},"
           "\"seek_ms\":%lu,\"seek_block\":\"%s\",\"seeking\":%s,",
           have_ms && ms->auto_position_label ? ms->auto_position_label : "UNKNOWN",
           have_ms && ms->auto_position_tracked ? "true" : "false",
           (unsigned long)(have_ms ? ms->auto_route_plan_ms[0] : 0), (unsigned long)(have_ms ? ms->auto_route_plan_ms[1] : 0),
           (unsigned long)(have_ms ? ms->auto_route_plan_ms[2] : 0), (unsigned long)(have_ms ? ms->auto_route_plan_ms[3] : 0),
           (long)(have_ms ? ms->auto_route_adj_ms[0] : 0), (long)(have_ms ? ms->auto_route_adj_ms[1] : 0),
           (long)(have_ms ? ms->auto_route_adj_ms[2] : 0), (long)(have_ms ? ms->auto_route_adj_ms[3] : 0),
           have_ms ? ms->auto_route_dir[0] : -1, have_ms ? ms->auto_route_dir[1] : -1,
           have_ms ? ms->auto_route_dir[2] : -1, have_ms ? ms->auto_route_dir[3] : -1,
           have_ms && ms->auto_route_block[0] ? ms->auto_route_block[0] : "NO_STATUS",
           have_ms && ms->auto_route_block[1] ? ms->auto_route_block[1] : "NO_STATUS",
           have_ms && ms->auto_route_block[2] ? ms->auto_route_block[2] : "NO_STATUS",
           have_ms && ms->auto_route_block[3] ? ms->auto_route_block[3] : "NO_STATUS",
           have_ms && ms->auto_gp18_return_state ? ms->auto_gp18_return_state : "NONE",
           have_ms && ms->auto_gp18_trip_label ? ms->auto_gp18_trip_label : "NONE",
           (unsigned long)(have_ms ? ms->auto_gp18_trip_tau_ms : 0),
           (unsigned long)(have_ms ? ms->auto_gp18_return_on_ms : 0),
           (unsigned long)(have_ms ? ms->auto_gp18_past_c3_ms : 0),
           have_ms && ms->auto_gp18_return_pending ? "true" : "false",
           have_ms && ms->auto_gp18_returning ? "true" : "false",
           (unsigned long)(have_ms ? ms->auto_seek_plan_ms : 0),
           have_ms && ms->auto_seek_block ? ms->auto_seek_block : "NO_STATUS",
           have_ms && ms->auto_limit_seeking ? "true" : "false");
    printf("\"game\":{\"active\":%s,\"counts\":[%u,%u,%u],\"total\":%u,\"state\":\"%s\","
           "\"reason\":\"%s\",\"seq\":%lu,\"home_in_ms\":%lu,\"per_column\":%u},",
           have_ms && ms->auto_game_active ? "true" : "false",
           have_ms ? ms->auto_game_counts[0] : 0u, have_ms ? ms->auto_game_counts[1] : 0u,
           have_ms ? ms->auto_game_counts[2] : 0u,
           have_ms ? (unsigned)(ms->auto_game_counts[0] + ms->auto_game_counts[1] + ms->auto_game_counts[2]) : 0u,
           have_ms && ms->auto_game_state ? ms->auto_game_state : "NONE",
           have_ms && ms->auto_game_reason ? ms->auto_game_reason : "NONE",
           (unsigned long)(have_ms ? ms->auto_game_seq : 0),
           (unsigned long)(have_ms ? ms->auto_game_home_in_ms : 0),
           (unsigned)AUTO_RAIL_GAME_DROPS_PER_COLUMN);
    printf("\"home_samples\":%u,\"home_inliers\":%u,\"home_spread_cm\":%.2f,\"move_id\":%lu,"
           "\"move_start_cm\":%.2f,\"move_end_cm\":%.2f,\"move_delta_cm\":%.2f,\"move_dir_gp17\":%u,"
           "\"cruise_pwm_pct\":%u,\"approach_pwm_pct\":%u,\"max_actual_pwm_pct\":%u,\"motor_on_ms\":%lu,"
           "\"last_phase\":\"%s\",\"last_reason\":\"%s\","
           "\"planned_motor_on_ms\":%lu,\"planned_travel_cm\":%.2f,"
           "\"planned_cruise_ms\":%lu,\"planned_approach_ms\":%lu,\"planned_ramp_ms\":%lu,\"planned_adjustment_ms\":%ld,"
           "\"watchdog_ms\":%u,\"approach_profile_used\":%s,"
           "\"estimated_time_position_cm\":%.2f,\"planned_coast_cm\":%.2f,"
           "\"calibration\":[",
           have_ms ? ms->auto_home_samples : 0, have_ms ? ms->auto_home_inliers : 0,
           (double)(have_ms ? ms->auto_home_spread_cm : 0), (unsigned long)(have_ms ? ms->auto_move_id : 0),
           (double)(have_ms ? ms->auto_move_start_cm : 0), (double)(have_ms ? ms->auto_move_end_cm : 0),
           (double)(have_ms ? ms->auto_move_end_cm - ms->auto_move_start_cm : 0),
           have_ms && ms->auto_dir_level <= 1 ? ms->auto_dir_level : 2,
           have_ms && ms->auto_planned_duty_pct ? ms->auto_planned_duty_pct :
           have_ms && ms->auto_dir_level <= 1 ? ms->auto_speed_cal[ms->auto_dir_level][1].duty_pct : 0,
           have_ms && ms->auto_dir_level <= 1 ?
               ms->auto_speed_cal[ms->auto_dir_level][ms->auto_use_approach_profile ? 0 : 1].duty_pct : 0,
           have_ms ? ms->auto_max_actual_pwm : 0,
           (unsigned long)(have_ms ? ms->auto_motor_on_ms : 0),
           auto_rail_phase_name((ar_phase_t)(have_ms ? ms->auto_terminal_phase : AR_IDLE)),
           have_ms && ms->auto_terminal_reason ? ms->auto_terminal_reason : "NONE",
           (unsigned long)(have_ms ? ms->auto_planned_motor_on_ms : 0),
           (double)(have_ms ? ms->auto_planned_travel_cm : 0),
           (unsigned long)(have_ms ? ms->auto_planned_cruise_ms : 0),
           (unsigned long)(have_ms ? ms->auto_planned_approach_ms : 0),
           (unsigned long)(have_ms ? ms->auto_planned_ramp_ms : 0),
           (long)(have_ms ? ms->auto_planned_adjustment_ms : 0),
           have_ms && ms->auto_planned_on_limit_ms ? (unsigned)ms->auto_planned_on_limit_ms :
           have_ms && ms->auto_dir_level == MOTOR_DIR_LEVEL_SONAR_INCREASE &&
           ms->auto_column == 2u && ms->auto_manual_reference_column == 0u &&
           ms->auto_planned_adjustment_ms == (int32_t)AUTO_RAIL_TIMED_HOME_C2_EXTRA_ON_MS ?
               AUTO_RAIL_TIMED_HOME_C2_MAX_ON_MS :
           have_ms && ms->auto_dir_level == MOTOR_DIR_LEVEL_SONAR_INCREASE ?
               AUTO_RAIL_SUPERVISED_LEFT_MAX_ON_MS : MOTOR_MAX_ON_MS,
           have_ms && ms->auto_use_approach_profile ? "true" : "false",
           (double)(have_ms ? ms->auto_estimated_cm : 0),
           (double)(have_ms ? ms->auto_planned_coast_cm : 0));
    for (unsigned level = 0; level < 2; ++level) {
        for (unsigned role = 0; role < 2; ++role) {
            const ar_speed_cal_t *cal = have_ms ? &ms->auto_speed_cal[level][role] : NULL;
            printf("%s[%u,%.3f,%.2f,%u]", level || role ? "," : "",
                   cal ? cal->duty_pct : 0, (double)(cal ? cal->cm_per_s : 0),
                   (double)(cal ? cal->coast_cm : 0), cal && cal->valid ? 1u : 0u);
        }
    }
    printf("]},");
    printf("\"sonar_detail\":{\"status\":\"%s\",\"raw_cm\":%s,\"filtered_cm\":%s,\"age_ms\":%lu,"
           "\"home_baseline_cm\":%s,\"home_spread_cm\":%.2f},",
           have_ms ? us_status_name(ms->sonar_status) : "WAITING", raw, filtered,
           (unsigned long)(have_ms ? ms->sonar_age_ms : 0),
           auto_home,
           (double)(have_ms ? ms->auto_home_spread_cm : 0));
    printf("\"manual_jog\":{\"phase\":\"%s\",\"dir_level\":%d,\"requested_pwm_pct\":%u,\"actual_pwm_pct\":%u,\"start_cm\":%.2f,\"end_cm\":%.2f,\"delta_cm\":%.2f,\"motor_on_ms\":%lu,\"pwm_off_cm\":%.2f,\"settle_echoes\":%u,\"settle_spread_cm\":%.2f,\"result_seq\":%lu,\"reason\":\"%s\"},",
           manual_jog_phase_name((jog_phase_t)(have_ms ? ms->jog_phase : 0)),
           have_ms ? ms->jog_dir_level : -1, have_ms ? ms->jog_requested_duty : 0,
           have_ms ? ms->jog_actual_duty : 0, (double)(have_ms ? ms->jog_start_cm : 0),
           (double)(have_ms ? ms->jog_end_cm : 0), (double)(have_ms ? ms->jog_delta_cm : 0),
           (unsigned long)(have_ms ? ms->jog_motor_on_ms : 0),
           (double)(have_ms ? ms->jog_pwm_off_cm : 0),
           have_ms ? ms->jog_settle_samples : 0,
           (double)(have_ms ? ms->jog_settle_spread_cm : 0),
           (unsigned long)(have_ms ? ms->jog_result_seq : 0),
           have_ms && ms->jog_reason ? ms->jog_reason : "IDLE");
    rservo_status_t ds = {0};
    bool have_ds = xQueuePeek(qRservoStatus, &ds, 0) == pdPASS;
    printf("\"auto_drop\":{\"running\":%s,\"column\":%u,\"phase\":\"%s\",\"seq\":%lu,\"ok\":%s,\"reason\":\"%s\"},",
           have_ds && ds.auto_drop_running ? "true" : "false", have_ds ? ds.auto_drop_column : 0,
           manual_demo_drop_name(have_ds ? ds.demo_drop_phase : DEMO_DROP_IDLE),
           (unsigned long)(have_ds ? ds.auto_drop_seq : 0),
           have_ds && ds.auto_drop_ok ? "true" : "false",
           have_ds && ds.auto_drop_reason ? ds.auto_drop_reason : "NONE");
    printf("\"manual_demo\":{\"active\":%s,\"selected_column\":%u,\"aligned\":%s,\"stable\":%u,\"drop_running\":%s,\"counts\":[%u,%u,%u],\"seq\":%lu,\"last_ok\":%s,\"last_reason\":\"%s\"},",
           have_ds && ds.demo_active ? "true" : "false", have_ds ? ds.demo_column : 0,
           have_ds && ds.demo_aligned ? "true" : "false", have_ds ? ds.demo_stable : 0,
           have_ds && ds.demo_running ? "true" : "false",
           have_ds ? ds.demo_counts[0] : 0, have_ds ? ds.demo_counts[1] : 0,
           have_ds ? ds.demo_counts[2] : 0, (unsigned long)(have_ds ? ds.demo_seq : 0),
           have_ds && ds.demo_last_ok ? "true" : "false",
           have_ds && ds.demo_reason ? ds.demo_reason : "NONE");
    printf("\"manual_demo_detail\":{\"witness\":\"%s\",\"drop_phase\":\"%s\",\"target_cm\":",
           manual_demo_witness_name(have_ds ? ds.demo_witness_status : DEMO_WAITING),
           manual_demo_drop_name(have_ds ? ds.demo_drop_phase : DEMO_DROP_IDLE));
    if (have_ds && ds.demo_column >= 1 && ds.demo_column <= 3) {
        float target = manual_demo_target(ds.demo_column);
        float band_min = ds.demo_column == 3 ? MANUAL_DEMO_C3_MIN_CM :
                         target - (ds.demo_column == 1 ? MANUAL_DEMO_C1_TOLERANCE_CM : MANUAL_DEMO_TOLERANCE_CM);
        float band_max = ds.demo_column == 3 ? MANUAL_DEMO_C3_MAX_CM :
                         target + (ds.demo_column == 1 ? MANUAL_DEMO_C1_TOLERANCE_CM : MANUAL_DEMO_TOLERANCE_CM);
        printf("%.2f,\"band_min_cm\":%.2f,\"band_max_cm\":%.2f,\"error_cm\":",
               (double)target, (double)band_min, (double)band_max);
        if (have_ms && ms->sonar_valid && ms->sonar_age_ms <= SONAR_STALE_MS)
            printf("%.2f", (double)(target - ms->sonar_filtered_cm));
        else printf("null");
    } else printf("null,\"band_min_cm\":null,\"band_max_cm\":null,\"error_cm\":null");
    printf("},");
    printf("\"reset_test\":{\"ready\":%s,\"verified\":%s,\"positional_verified\":%s,\"down_travel_verified\":%s,\"calibration_active\":%s,\"calibration_seq\":%lu,\"phase\":\"%s\",\"pwm_active\":%s,\"holding_closed\":%s,\"pulse_us\":%u,\"closed_us\":%u,\"requested_open_us\":%u,\"hold_ms\":%u,\"seq\":%lu,\"last_ok\":%s,\"last_reason\":\"%s\"},",
           have_ds && ds.reset_test_ready ? "true" : "false",
           have_ds && ds.reset_test_verified ? "true" : "false",
           RESET_SERVO_POSITIONAL_VERIFIED ? "true" : "false",
           RESET_SERVO_DOWN_TRAVEL_VERIFIED ? "true" : "false",
           have_ds && ds.reset_cal_active ? "true" : "false",
           (unsigned long)(have_ds ? ds.seq : 0),
           reset_test_phase_name((reset_test_phase_t)(have_ds ? ds.reset_test_phase : 0)),
           have_ds && ds.reset_pwm_active ? "true" : "false",
           have_ds && ds.reset_holding_closed ? "true" : "false", have_ds ? ds.gp14_us : 0,
           RESET_SERVO_CLOSED_US, RESET_SERVO_TEST_OPEN_US, RESET_SERVO_TEST_HOLD_MS,
           (unsigned long)(have_ds ? ds.reset_test_seq : 0),
           have_ds && ds.reset_test_last_ok ? "true" : "false",
           have_ds && ds.reset_test_reason ? ds.reset_test_reason : "NONE");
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
    case LOG_MEVT: {
        uint8_t kind = (uint8_t)m->a;
        if (kind == MEVT_REFUSED)
            printf("[MOTION] REFUSED col=%d: %s (code=%ld)\n", m->a >> 8,
                   ms_refuse_name((uint8_t)m->b), (long)m->b);
        else if (kind == MEVT_REFERENCE_CAPTURED || kind == MEVT_COLUMN_MARKED)
            printf("[MOTION] %s col=%d measured=%.3fcm; motor remains gated until all marks and physical interlocks pass\n",
                   mevt_name(kind), m->a >> 8, (double)m->b / 1000.0);
        else printf("motion event %s col=%d bits=0x%lx\n", mevt_name(kind), m->a >> 8, (unsigned long)m->b);
        break;
    }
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
    case LOG_WIFI_IP:     printf("[WIFI] IP="); print_wifi_ip((uint32_t)m->b); printf(" (DHCP)\n"); break;
    case LOG_WIFI_ATTEMPT: printf("[WIFI] laptop TCP attempt %ld\n", (long)m->b); break;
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
    diag_output_t output;
    diag_output_init(&output);  /* quiet human text and no periodic JSON at boot */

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
    static con_line_t line, net_line; /* independent assemblers prevent USB/network interleaving */
    static wifi_cmd_line_t net_cmd;
    static con_cmd_t cmd;
    uint32_t last_change_seq = 0xFFFFFFFFu, last_state_ms = 0;
    bool usb_was_connected = false;
    uint32_t wd_withheld = 0;
    bool wd_fed = false;

    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_DIAG_MS));
        app_wake_probe(TASK_DIAG, PERIOD_DIAG_MS);
        app_heartbeat(TASK_DIAG);
        uint32_t now = to_ms_since_boot(get_absolute_time());
        diag_output_tick(&output, now);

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
        static uint32_t reset_test_seq_seen;
        if (have_rst && rst.reset_test_seq != reset_test_seq_seen) {
            reset_test_seq_seen = rst.reset_test_seq;
            printf("[RESET-TEST] seq=%lu cmd=%u %s phase=%s reason=%s GP14_PWM=%s pulse=%uus ready=%u verified=%u; physical gate position UNMEASURED\n",
                   (unsigned long)rst.reset_test_seq, rst.reset_test_last_cmd,
                   rst.reset_test_last_ok ? "ACCEPTED" : "REFUSED",
                   reset_test_phase_name((reset_test_phase_t)rst.reset_test_phase),
                   rst.reset_test_reason ? rst.reset_test_reason : "NONE",
                   rst.reset_pwm_active ? "ACTIVE" : "OFF", rst.gp14_us,
                   rst.reset_test_ready, rst.reset_test_verified);
            last_change_seq = 0xFFFFFFFFu;
        }
        static uint32_t demo_seq_seen;
        if (have_rst && rst.demo_seq != demo_seq_seen) {
            demo_seq_seen = rst.demo_seq;
            printf("[DEMO] seq=%lu cmd=%u %s reason=%s col=%u aligned=%u stable=%u running=%u bench_counts=[%u,%u,%u]; MANUAL SONAR ONLY; motor PWM locked OFF\n",
                   (unsigned long)rst.demo_seq, rst.demo_last_cmd, rst.demo_last_ok ? "ACCEPTED" : "REFUSED",
                   rst.demo_reason ? rst.demo_reason : "NONE", rst.demo_column,
                   rst.demo_aligned, rst.demo_stable, rst.demo_running,
                   rst.demo_counts[0], rst.demo_counts[1], rst.demo_counts[2]);
            last_change_seq = 0xFFFFFFFFu;
        }
        cc_reply_t rep;
        for (int n = 0; n < QLEN_CAL_REPLY && xQueueReceive(qCalReply, &rep, 0) == pdPASS; n++)
            printf("[CAL] %s %s\n", rep.ok ? "OK " : "ERR", rep.text);
        bench_report_t bench_reply;
        for (int n = 0; n < 8 && xQueueReceive(qMotorBenchReply, &bench_reply, 0) == pdPASS; ++n) {
            printf("[MOTOR-BENCH] %s level=%u GP17=%d requested=%u%% duration=%ums actual_pwm=%u%% guard=%s bits=0x%x; shaft response unmeasured\n",
                   motor_bench_result_name((bench_result_t)bench_reply.result), bench_reply.level,
                   bench_reply.dir, bench_reply.requested_duty, bench_reply.duration_ms, bench_reply.actual_duty,
                   motor_bench_guard_name(bench_reply.guard_bits), bench_reply.guard_bits);
            last_change_seq = 0xFFFFFFFFu; /* publish fresh motor status to LIVE USB after each result */
        }
        web_ack_t wa;
        for (int n = 0; n < QLEN_WEB_ACK && xQueueReceive(qWebAck, &wa, 0) == pdPASS; ++n) {
            printf("{\"type\":\"control_ack\",\"proto\":1,\"boot_id\":%lu,\"command_id\":%llu,\"action\":\"%s\",\"accepted\":%s,\"reason\":\"%s\",\"phase\":\"%s\",\"selected_column\":%u,\"counts\":[%u,%u,%u],\"total\":%u}\n",
                   (unsigned long)wa.boot_id, (unsigned long long)wa.command_id,
                   web_action_name(wa.button), wa.accepted ? "true" : "false",
                   wa.reason == WEB_ACK_FSM ? fsm_block_name((fsm_block_t)wa.blocked) : web_ack_reason(wa.reason),
                   fsm_state_name((fsm_state_t)wa.state), wa.selected,
                   wa.counts[0], wa.counts[1], wa.counts[2], wa.total);
            last_change_seq = 0xFFFFFFFFu; /* publish the authoritative full state after ACK */
        }
        /* --- USB camera channel: publish "port open", print queued request lines --- */
        bool usb_connected = stdio_usb_connected();
        if (usb_connected) xEventGroupSetBits(egStatus, STATUS_USB_UP);
        else               xEventGroupClearBits(egStatus, STATUS_USB_UP);
        if (usb_connected && !usb_was_connected) {
            diag_output_telemetry_off(&output); /* a new COM session must subscribe again */
            printf("{\"type\":\"hello\",\"proto\":1,\"board\":\"pico_w\",\"boot_id\":%lu,\"fw\":\"%s\",\"bench_proto\":2}\n",
                   (unsigned long)g_boot_id, DIAG_FW_NAME);
            last_change_seq = 0xFFFFFFFFu;
        }
        if (!usb_connected && usb_was_connected) diag_output_telemetry_off(&output);
        usb_was_connected = usb_connected;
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
            if (output.telemetry && (s.change_seq != last_change_seq || now - last_state_ms >= hb_ms)) {
                print_state_json(&s, &ms, have_ms);
                last_change_seq = s.change_seq;
                last_state_ms = now;
            }
            if (output.verbose) printf("[S] %s cnt=[%u,%u,%u] x=%s%.1f%s duty=%u sonar=%s faults=0x%lx wd_skip=%lu%s\n",
                   fsm_state_name((fsm_state_t)s.state), s.counts[0], s.counts[1], s.counts[2],
                   (have_ms && ms.x_valid) ? "" : "?", have_ms ? (double)ms.x_cm : 0.0,
                   (have_ms && ms.position_estimated) ? "(est)" : "", have_ms ? ms.duty : 0,
                   have_ss ? us_status_name(ss.status) : "-", (unsigned long)xEventGroupGetBits(egFaults),
                   (unsigned long)wd_withheld,
                   !s_have_cal ? "" : s_cal.mode_active ? " CAL-MODE" : s_cal.valid ? "" : " CAL-INVALID");
        }

        /* --- console (non-blocking) --- */
        int c, budget = 256;              /* bounded work per cycle */
        while (budget-- > 0) {
            bool from_wifi = xQueueReceive(qWifiCmd, &net_cmd, 0) == pdPASS;
            con_line_t *active_line = from_wifi ? &net_line : &line;
            if (from_wifi) {
                memcpy(net_line.buf, net_cmd.s, sizeof net_line.buf);
                net_line.buf[sizeof net_line.buf - 1] = '\0';
            } else {
                c = getchar_timeout_us(0);
                if (c == PICO_ERROR_TIMEOUT) break;
                bool overflow;
                if (!console_feed(&line, c, &overflow)) {
                    if (overflow) printf("[CMD] line too long (max %u chars), ignored\n", CONSOLE_LINE_MAX - 1);
                    continue;
                }
            }
            console_parse(active_line->buf, &cmd);
            if (!from_wifi && (xEventGroupGetBits(egStatus) & STATUS_WIFI_DASHBOARD) &&
                usb_mutation_blocked(&cmd, active_line->buf)) {
                printf("[CMD] USB actuation refused while Wi-Fi dashboard owns the link; STOP remains available\n");
                memset(&cmd, 0, sizeof cmd);
                memset(active_line->buf, 0, sizeof active_line->buf);
                continue;
            }
            if (from_wifi && !wifi_console_allowed(&cmd, active_line->buf)) {
                printf("[CMD] Wi-Fi command refused: not on dashboard allowlist\n");
                memset(&cmd, 0, sizeof cmd);
                memset(active_line->buf, 0, sizeof active_line->buf);
                continue;
            }
            switch (cmd.kind) {
            case CON_EMPTY: break;
            case CON_HELP:
                printf("[CMD] commands: console quiet|verbose|status | telemetry on|off|status | rtos | selftest | buzz test | motion ... | dservo help|status|cal|step|mark|test | rservo help|status|cal|step|mark|test | cal help|status|... | wifi help|show|... |"
                       " link [usb|wifi|both] | servo help | servo status\n");
                break;
            case CON_CONSOLE_QUIET:
                diag_output_set_verbose(&output, false);
                printf("[CONSOLE] QUIET; periodic human status OFF, telemetry %s\n",
                       output.telemetry ? "ON" : "OFF");
                break;
            case CON_CONSOLE_VERBOSE:
                diag_output_set_verbose(&output, true);
                printf("[CONSOLE] VERBOSE; periodic human status ON, telemetry %s\n",
                       output.telemetry ? "ON" : "OFF");
                break;
            case CON_CONSOLE_STATUS:
                printf("[CONSOLE] %s; periodic human status %s; USB JSON state telemetry %s\n",
                       output.verbose ? "VERBOSE" : "QUIET", output.verbose ? "ON" : "OFF",
                       output.telemetry ? "ON (leased)" : "OFF");
                break;
            case CON_TELEMETRY_ON:
                if (diag_output_telemetry_on(&output, now)) {
                    last_change_seq = 0xFFFFFFFFu; /* publish one fresh authoritative state */
                    printf("[TELEMETRY] ON; lease %u ms (renew with telemetry on)\n",
                           DIAG_TELEMETRY_LEASE_MS);
                }
                break;
            case CON_TELEMETRY_OFF:
                diag_output_telemetry_off(&output);
                printf("[TELEMETRY] OFF\n");
                break;
            case CON_TELEMETRY_STATUS:
                printf("[TELEMETRY] %s; lease %u ms\n",
                       output.telemetry ? "ON" : "OFF", DIAG_TELEMETRY_LEASE_MS);
                break;
            case CON_RTOS: print_rtos_table(&ms, have_ms, &ss, have_ss); break;
            case CON_MOTION_STATUS: print_rtos_table(&ms, have_ms, &ss, have_ss); break;
            case CON_SELFTEST: run_selftest(hb_last_ms, now, wd_fed, wd_withheld, &ms, have_ms, &ss, have_ss); break;
            case CON_BUZZER: {
                diag_cmd_t d = { cmd.num == 1u ? DCMD_TONE_WIN : cmd.num == 2u ? DCMD_TONE_LOSE : DCMD_TONE_TEST };
                if (xQueueSend(qDiagCmd, &d, 0) != pdPASS) printf("[CMD] busy\n");
                else printf("[CMD] buzzer %s requested (%s)\n",
                            cmd.num == 1u ? "win" : cmd.num == 2u ? "lose" : "test",
                            hal_buzzer_hw_enabled() ? "GP19 PWM" : "GATED OFF: simulated, GP19 untouched");
                break;
            }
            case CON_CAL_HELP: print_cal_help(); break;
            case CON_CAL_STATUS: print_cal_status(); break;
            case CON_SERVO_HELP: print_servo_help(); break;
            case CON_SERVO_STATUS: print_servo_status(&ms, have_ms); break;
            case CON_RSERVO_HELP: print_rservo_help(); break;
            case CON_RSERVO_STATUS: print_rservo_status(&rst, have_rst); print_servo_safety(); break;
            case CON_DSERVO_HELP: print_dservo_help(); break;
            case CON_DSERVO_STATUS: print_dservo_status(&rst, have_rst); print_servo_safety(); break;
            case CON_RSERVO_CMD: {
                if (from_wifi && cmd.num == SERVO_CMD_RESET_TEST_START)
                    xEventGroupSetBits(egStatus, STATUS_WIFI_RESET_OWNER);
                if (cmd.num == SERVO_CMD_RESET_TEST_STOP) {
                    xTaskNotify(g_task[TASK_ACTUATORS], ACT_NOTIFY_RESET_TEST_STOP, eSetBits);
                    printf("[RESET-TEST] STOP notified directly; awaiting GP14 OFF confirmation\n");
                    break;
                }
                rservo_cmd_t rc = { (uint8_t)cmd.num, cmd.us, cmd.gate, cmd.step };
                const char *tag = cmd.num == SERVO_CMD_RESET_TEST_START || cmd.num == SERVO_CMD_RESET_TEST_STOP ?
                                  "RESET-TEST" : cmd.gate == ACT_GATE_DROP ? "DSERVO" : "RSERVO";
                if (xQueueSend(qRservoCmd, &rc, 0) != pdPASS) printf("[%s] ERR busy (command queue full), not sent\n", tag);
                else printf("[%s] command queued; waiting for actuator result\n", tag);
                break;
            }
            case CON_MANUAL_DEMO: {
                rservo_cmd_t rc = {(uint8_t)cmd.num, cmd.us, ACT_GATE_DROP, 0};
                if (xQueueSend(qRservoCmd, &rc, 0) != pdPASS) printf("[DEMO] REFUSED reason=QUEUE_FULL\n");
                else printf("[DEMO] QUEUED; awaiting actuator result\n");
                break;
            }
            case CON_MOTION_CMD: {
                motion_cmd_t mc = { (uint8_t)cmd.num, (uint8_t)cmd.us };
                if (TEAM71_MOTOR_DRIVER != MOTOR_DRV_MD10C) printf("[MOTION] unavailable for this driver\n");
                else if (mc.kind == MCMD_HOME &&
                         (!have_s || (s.state != FSM_IDLE && s.state != FSM_READY) ||
                          !s.homed || s.motion_moving))
                    printf("[MOTION] return refused: wait for an idle, referenced and safe game state\n");
                else if (xQueueSend(qMotionCmd, &mc, 0) != pdPASS) printf("[MOTION] command queue full\n");
                else if (mc.kind == MCMD_SENSOR_OBSERVE || mc.kind == MCMD_SET_SONAR_SIGN ||
                         mc.kind == MCMD_REFERENCE || mc.kind == MCMD_MARK_COLUMN)
                    printf("[MOTION] manual sonar command queued; PWM is not requested; await result, then use motion status\n");
                else printf("[MOTION] operator command queued; inspect motor status and physical rail\n");
                break;
            }
            case CON_AUTO_RAIL: {
                if (cmd.num == 0) {
                    printf("[RAIL] mode=%s phase=%s col=%u target=%.2f tol=%.2f error=%+.2f PWM=%u%% reason=%s GP18=%u HOME_witness=%u MANUAL_HOME=%u TIMED_ONLY=%u HOME_ref=%.2f GP20_installed=%u dir_verified=%u end_verified=%u targets_verified=%u coast_verified=%u\n",
                           RAIL_LIMIT_CONFIGURATION == RAIL_SINGLE_FAR_LIMIT ? "SINGLE_FAR_LIMIT" : "TWO_LIMITS",
                           auto_rail_phase_name((ar_phase_t)(have_ms ? ms.auto_phase : 0)),
                           have_ms ? ms.auto_column : 0, (double)(have_ms ? ms.auto_target_cm : 0),
                           (double)(have_ms ? ms.auto_tolerance_cm : 0), (double)(have_ms ? ms.auto_error_cm : 0),
                           have_ms ? ms.duty : 0, have_ms && ms.auto_reason ? ms.auto_reason : "IDLE",
                           have_ms ? ms.raw_right : 1, have_ms ? ms.auto_home_witnessed : 0,
                           have_ms ? ms.auto_manual_home_confirmed : 0,
                           have_ms ? ms.auto_timed_only : 0,
                           (double)(have_ms ? ms.auto_home_ref_cm : 0),
                           RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS && MOTOR_HOME_LIMIT_INSTALLED,
                           MOTOR_DIRECTION_VERIFIED,
                           MOTOR_END_PROTECTION_VERIFIED, MOTOR_SONAR_TARGETS_VERIFIED,
                           MOTOR_STOPPING_DISTANCE_VERIFIED);
                    if (have_ms) printf("[RAIL] move_id=%lu start=%.2f end=%.2f delta=%+.2f GP17=%u max_actual=%u%% motor_on=%lums last=%s/%s sonar=%s age=%lums HOME_window=%u/%u spread=%.2fcm\n",
                        (unsigned long)ms.auto_move_id, (double)ms.auto_move_start_cm,
                        (double)ms.auto_move_end_cm, (double)(ms.auto_move_end_cm - ms.auto_move_start_cm),
                        ms.auto_dir_level, ms.auto_max_actual_pwm, (unsigned long)ms.auto_motor_on_ms,
                        auto_rail_phase_name((ar_phase_t)ms.auto_terminal_phase),
                        ms.auto_terminal_reason ? ms.auto_terminal_reason : "NONE",
                        us_status_name(ms.sonar_status), (unsigned long)ms.sonar_age_ms,
                        ms.auto_home_inliers, ms.auto_home_samples, (double)ms.auto_home_spread_cm);
                    if (have_ms) printf("[RAIL] position=%s tracked=%u routes_ms HOME=%lu C1=%lu C2=%lu C3=%lu seek=%lu(%s) GP18_return=%s trip_at=%s past_C3=%lums return=%lums\n",
                        ms.auto_position_label ? ms.auto_position_label : "UNKNOWN", ms.auto_position_tracked,
                        (unsigned long)ms.auto_route_plan_ms[0], (unsigned long)ms.auto_route_plan_ms[1],
                        (unsigned long)ms.auto_route_plan_ms[2], (unsigned long)ms.auto_route_plan_ms[3],
                        (unsigned long)ms.auto_seek_plan_ms, ms.auto_seek_block ? ms.auto_seek_block : "NO_STATUS",
                        ms.auto_gp18_return_state ? ms.auto_gp18_return_state : "NONE",
                        ms.auto_gp18_trip_label ? ms.auto_gp18_trip_label : "NONE",
                        (unsigned long)ms.auto_gp18_past_c3_ms,
                        (unsigned long)ms.auto_gp18_return_on_ms);
                    if (have_ms) {
                        printf("[RAIL] time_assist travel=%.2fcm base=%lums approach=%lums ramp_reserve=%lums adjustment=%ldms total=%lums watchdog=%ums approach_used=%u actual_on=%lums estimated=%.2fcm REAL_SONAR=%.2fcm coast_allowance=%.2fcm %s\n",
                               (double)ms.auto_planned_travel_cm,
                               (unsigned long)ms.auto_planned_cruise_ms,
                               (unsigned long)ms.auto_planned_approach_ms,
                               (unsigned long)ms.auto_planned_ramp_ms,
                               (long)ms.auto_planned_adjustment_ms,
                               (unsigned long)ms.auto_planned_motor_on_ms,
                               ms.auto_planned_on_limit_ms ? (unsigned)ms.auto_planned_on_limit_ms :
                               ms.auto_dir_level == MOTOR_DIR_LEVEL_SONAR_INCREASE &&
                               ms.auto_column == 2u && ms.auto_manual_reference_column == 0u &&
                               ms.auto_planned_adjustment_ms == (int32_t)AUTO_RAIL_TIMED_HOME_C2_EXTRA_ON_MS ?
                                   AUTO_RAIL_TIMED_HOME_C2_MAX_ON_MS :
                               ms.auto_dir_level == MOTOR_DIR_LEVEL_SONAR_INCREASE ?
                                   AUTO_RAIL_SUPERVISED_LEFT_MAX_ON_MS : MOTOR_MAX_ON_MS,
                               ms.auto_use_approach_profile,
                               (unsigned long)ms.auto_motor_on_ms,
                               (double)ms.auto_estimated_cm, (double)ms.sonar_filtered_cm,
                               (double)ms.auto_planned_coast_cm,
                               ms.auto_timed_only || ms.auto_phase == AR_TIMED_DONE ?
                                   "TIME_ONLY_POSITION_UNVERIFIED" : "FINAL_ECHO_REQUIRED");
                        printf("[RAIL] guided_capture=%u saved_flash=%u decision=%s\n",
                               ms.auto_calibration_armed, ms.auto_calibration_saved,
                               ms.auto_calibration_reason ? ms.auto_calibration_reason : "NO_MEASURED_JOG");
                        for (unsigned level = 0; level < 2; ++level)
                            for (unsigned role = 0; role < 2; ++role) {
                                const ar_speed_cal_t *cal = &ms.auto_speed_cal[level][role];
                                printf("[RAIL] cal GP17=%u %s=%s duty=%u%% speed=%.3fcm/s coast=%.2fcm\n",
                                       level, role ? "cruise" : "approach",
                                       cal->valid ? (ms.auto_calibration_saved ? "MEASURED_SAVED_FLASH" : "MEASURED_UNSAVED") : "MISSING",
                                       cal->duty_pct, (double)cal->cm_per_s, (double)cal->coast_cm);
                            }
                    }
                } else if (cmd.num == MCMD_STOP) {
                    xTaskNotify(g_task[TASK_MOTOR], MOTOR_NOTIFY_STOP_NOW, eSetBits);
                    printf("[RAIL] STOP_REQUESTED; confirm PWM=0; physical 12V cutoff is emergency stop\n");
                } else {
                    motion_cmd_t mc = {(uint8_t)cmd.num, (uint8_t)(from_wifi ? 2 : 1)};
                    if (xQueueSend(qMotionCmd, &mc, 0) != pdPASS) printf("[RAIL] REFUSED_QUEUE_FULL\n");
                    else printf("[RAIL] QUEUED; await auto_rail phase/reason from Pico\n");
                }
                break;
            }
            case CON_AUTO_SUB: {
                if (cmd.num == 0) {
                    printf("[SUB] phase=%s col=%u step=%u mode=%u motor_pwm=%u GP18=%u drop_seq=%lu drop_ok=%u bench=[%u,%u,%u] reason=%s\n",
                           auto_rail_phase_name((ar_phase_t)(have_ms ? ms.auto_phase : 0)),
                           have_ms ? ms.auto_column : 0, have_ms ? ms.auto_sequence_step : 0,
                           have_ms ? ms.auto_subsystem_mode : 0, have_ms ? ms.duty : 0,
                           have_ms ? ms.raw_right : 1, (unsigned long)(have_rst ? rst.auto_drop_seq : 0),
                           have_rst ? rst.auto_drop_ok : 0, have_rst ? rst.demo_counts[0] : 0,
                           have_rst ? rst.demo_counts[1] : 0, have_rst ? rst.demo_counts[2] : 0,
                           have_ms && ms.auto_reason ? ms.auto_reason : "IDLE");
                } else if (cmd.num == MCMD_STOP) {
                    xTaskNotify(g_task[TASK_MOTOR], MOTOR_NOTIFY_STOP_NOW, eSetBits);
                    xTaskNotify(g_task[TASK_ACTUATORS], ACT_NOTIFY_AUTO_DROP_STOP, eSetBits);
                    printf("[SUB] STOP_REQUESTED motor PWM=0 and GP15 close requested; physical 12V cutoff remains emergency stop\n");
                } else {
                    motion_cmd_t mc = {(uint8_t)cmd.num, (uint8_t)(from_wifi ? 2 : 1)};
                    if (xQueueSend(qMotionCmd, &mc, 0) != pdPASS) printf("[SUB] REFUSED_QUEUE_FULL\n");
                    else printf("[SUB] QUEUED; await Pico auto_rail and auto_drop state\n");
                }
                break;
            }
            case CON_JOG: {
                if (cmd.num == 0) {
                    printf("[JOG] phase=%s GP17=%d requested=%u%% actual=%u%% start=%.2f end=%.2f delta=%+.2f GP18=%u reason=%s\n",
                           manual_jog_phase_name((jog_phase_t)(have_ms ? ms.jog_phase : 0)),
                           have_ms ? ms.jog_dir_level : -1, have_ms ? ms.jog_requested_duty : 0,
                           have_ms ? ms.jog_actual_duty : 0, (double)(have_ms ? ms.jog_start_cm : 0),
                           (double)(have_ms ? ms.jog_end_cm : 0), (double)(have_ms ? ms.jog_delta_cm : 0),
                           have_ms ? ms.raw_right : 1, have_ms && ms.jog_reason ? ms.jog_reason : "IDLE");
                } else if (cmd.num == MCMD_JOG_RELEASE) {
                    xTaskNotify(g_task[TASK_MOTOR], MOTOR_NOTIFY_JOG_RELEASE_NOW, eSetBits);
                    printf("[JOG] RELEASE_REQUESTED; await actual PWM=0 and settled echo\n");
                } else if (cmd.num == MCMD_STOP) {
                    xTaskNotify(g_task[TASK_MOTOR], MOTOR_NOTIFY_STOP_NOW, eSetBits);
                    printf("[JOG] STOP_REQUESTED; confirm PWM=0; use physical 12V cutoff for emergencies\n");
                } else {
                    motion_cmd_t mc = {(uint8_t)cmd.num,
                                       (uint8_t)((cmd.us & 0x3fu) | (from_wifi ? 0x40u : 0u))};
                    if (xQueueSend(qMotionCmd, &mc, 0) != pdPASS) printf("[JOG] REFUSED_QUEUE_FULL\n");
                    /* Renewals arrive about every 80 ms. Telemetry carries the actual
                     * result; printing every queued renewal would flood USB QUIET mode. */
                }
                break;
            }
            case CON_MOTOR_BENCH: {
                if (TEAM71_MOTOR_DRIVER != MOTOR_DRV_MD10C) { printf("[MOTOR-BENCH] REFUSED_DRIVER\n"); break; }
                if (cmd.num == 5) {
                    printf("[MOTOR-BENCH] STATUS armed=%u running=%u level=%u completed_level=%u last_result=%u seq=%lu guard=%s bits=0x%x GP17=%u PWM=%u%% GP18=%u faults=0x%lx; unloaded motor only\n",
                           have_ms ? ms.bench_armed : 0, have_ms ? ms.bench_running : 0,
                           have_ms ? ms.bench_level : 0, have_ms ? ms.bench_completed_level : 0,
                           have_ms ? ms.bench_last_result : 0,
                           (unsigned long)(have_ms ? ms.bench_result_seq : 0),
                           motor_bench_guard_name(have_ms ? ms.bench_guard_bits : 0),
                           have_ms ? ms.bench_guard_bits : 0,
                           have_ms ? ms.bench_dir : 0, have_ms ? ms.duty : 0,
                           have_ms ? ms.raw_right : 1u,
                           (unsigned long)xEventGroupGetBits(egFaults) & FAULT_ALL_MASK);
                } else if (cmd.num == 4) {
                    xTaskNotify(g_task[TASK_MOTOR], MOTOR_NOTIFY_STOP_NOW, eSetBits);
                    printf("[MOTOR-BENCH] STOP_REQUESTED; await STOPPED and PWM=0; use physical 12V cutoff if needed\n");
                } else {
                    motion_cmd_t mc = { (uint8_t)(MCMD_BENCH_ARM + cmd.num - 1u),
                                        (uint8_t)(cmd.num == 1 ? cmd.us : 0) };
                    if (xQueueSend(qMotionCmd, &mc, 0) != pdPASS) printf("[MOTOR-BENCH] REFUSED_QUEUE_FULL\n");
                    else printf("[MOTOR-BENCH] QUEUED; await motor-task acceptance/refusal\n");
                }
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
                if (strncmp(active_line->buf, "{\"type\":\"control\"", 17) == 0) {
                    web_cmd_t wc;
                    if (!web_control_parse(active_line->buf, &wc)) printf("[CONTROL] malformed command ignored\n");
                    else if (xQueueSend(qWebCmd, &wc, 0) != pdPASS)
                        printf("{\"type\":\"control_ack\",\"proto\":1,\"boot_id\":%lu,\"command_id\":%llu,\"action\":\"%s\",\"accepted\":false,\"reason\":\"QUEUE_FULL\"}\n",
                               (unsigned long)g_boot_id, (unsigned long long)wc.command_id, web_action_name(wc.button));
                    break;
                }
                static usb_rx_t ur;
                ur.st = (uint8_t)proto_parse_validation_result(active_line->buf, &ur.r);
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
                if (TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C) printf("[CAL] old sonar/two-end calibration disabled for this rail\n");
                else if (xQueueSend(qCalCmd, &cmd.cal, 0) != pdPASS) printf("[CAL] ERR busy (command queue full), not sent\n");
                break;
            default: printf("[CMD] %s\n", cmd.err[0] ? cmd.err : "?"); break;
            }
            memset(&cmd, 0, sizeof cmd);      /* may hold a password */
            memset(active_line->buf, 0, sizeof active_line->buf);
        }
    }
}
