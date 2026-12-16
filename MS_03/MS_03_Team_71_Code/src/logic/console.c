/* console.c - see console.h. PURE LOGIC. */
#include "console.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rtos_msgs.h"
#include "tuning.h"

/* Copy the next whitespace-separated token (lower-cased) into tok; returns the rest of the line. */
static const char *next_tok(const char *p, char *tok, size_t cap)
{
    while (*p == ' ' || *p == '\t') p++;
    size_t n = 0;
    while (*p && *p != ' ' && *p != '\t') {
        if (n + 1 < cap) tok[n++] = (char)tolower((unsigned char)*p);
        p++;
    }
    tok[n] = '\0';
    return p;
}
static const char *skip_ws(const char *p) { while (*p == ' ' || *p == '\t') p++; return p; }

static void bad(con_cmd_t *o, const char *msg)
{
    o->kind = CON_BAD_ARGS;
    snprintf(o->err, sizeof o->err, "%s", msg);
}
static void cal(con_cmd_t *o, uint8_t kind) { o->kind = CON_CAL_CMD; o->cal.kind = kind; }

static void parse_cal(const char *p, con_cmd_t *o)
{
    char a[16], b[16], c[16];
    p = next_tok(p, a, sizeof a);
    if (!a[0] || !strcmp(a, "help")) { o->kind = CON_CAL_HELP; return; }
    if (!strcmp(a, "status")) { o->kind = CON_CAL_STATUS; return; }
    if (!strcmp(a, "start"))    { cal(o, CCMD_START); return; }
    if (!strcmp(a, "findends")) { cal(o, CCMD_FINDENDS); return; }
    if (!strcmp(a, "save"))     { cal(o, CCMD_SAVE); return; }
    if (!strcmp(a, "clear"))    { cal(o, CCMD_CLEAR); return; }
    if (!strcmp(a, "abort") || !strcmp(a, "stop")) { cal(o, CCMD_ABORT); return; }
    if (!strcmp(a, "jog")) {
        p = next_tok(p, b, sizeof b);
        if (!strcmp(b, "left") || !strcmp(b, "l")) cal(o, CCMD_JOG_LEFT);
        else if (!strcmp(b, "right") || !strcmp(b, "r")) cal(o, CCMD_JOG_RIGHT);
        else { bad(o, "usage: cal jog left|right"); return; }
        p = next_tok(p, c, sizeof c);
        if (c[0]) bad(o, "usage: cal jog left|right");
        return;
    }
    if (!strcmp(a, "mark")) {
        p = next_tok(p, b, sizeof b);
        int m = cal_mark_parse(b);
        if (m < 0) { bad(o, "usage: cal mark home|c1|c2|c3"); return; }
        cal(o, CCMD_MARK);
        o->cal.arg = (uint8_t)m;
        return;
    }
    if (!strcmp(a, "tol")) {
        p = next_tok(p, b, sizeof b);
        char *end = NULL;
        float v = strtof(b, &end);
        if (!b[0] || end == b || *end || !isfinite(v)) { bad(o, "usage: cal tol <cm>   e.g. cal tol 0.5"); return; }
        cal(o, CCMD_TOL);
        o->cal.value = v;
        return;
    }
    if (!strcmp(a, "note")) {
        p = skip_ws(p);
        cal(o, CCMD_NOTE);
        size_t n = 0;
        for (; p[n] && n < CAL_NOTE_LEN - 1; n++) o->cal.text[n] = (char)(isprint((unsigned char)p[n]) && p[n] != '"' && p[n] != '\\' ? p[n] : '_');
        o->cal.text[n] = '\0';
        return;
    }
    bad(o, "unknown cal command (try: cal help)");
}

static void parse_servo(const char *p, con_cmd_t *o)
{
    char a[16], b[16], c[16];
    p = next_tok(p, a, sizeof a);
    if (!a[0] || !strcmp(a, "help")) { o->kind = CON_SERVO_HELP; return; }
    if (!strcmp(a, "status")) { o->kind = CON_SERVO_STATUS; return; }
    if (!strcmp(a, "test")) {
        next_tok(p, c, sizeof c);
        if (c[0]) { bad(o, "usage: servo test"); return; }
        cal(o, CCMD_SERVO_TEST);
        return;
    }
    bool neutral = !strcmp(a, "neutral");
    if (!neutral && strcmp(a, "deadband") != 0) { bad(o, "unknown servo command (try: servo help)"); return; }
    p = next_tok(p, b, sizeof b);
    next_tok(p, c, sizeof c);
    char *end = NULL;
    long v = strtol(b, &end, 10);
    if (!b[0] || *end || c[0] || b[0] == '-' || b[0] == '+' || v < 0 || v > 5000) {
        bad(o, neutral ? "usage: servo neutral <whole us>" : "usage: servo deadband <whole us>");
        return;
    }
    cal(o, neutral ? CCMD_SERVO_NEUTRAL : CCMD_SERVO_DEADBAND);
    o->cal.value = (float)v;
}

static void parse_rservo(const char *p, con_cmd_t *o)
{
    char a[16], b[16], c[16];
    p = next_tok(p, a, sizeof a);
    if (!a[0] || !strcmp(a, "help")) { o->kind = CON_RSERVO_HELP; return; }
    if (!strcmp(a, "status") || !strcmp(a, "test")) {
        next_tok(p, c, sizeof c);
        if (c[0]) { bad(o, a[0] == 's' ? "usage: rservo status" : "usage: rservo test"); return; }
        if (a[0] == 's') { o->kind = CON_RSERVO_STATUS; return; }
        o->kind = CON_RSERVO_CMD; o->num = RSV_CMD_TEST;
        return;
    }
    bool closed = !strcmp(a, "closed");
    if (!closed && strcmp(a, "open") != 0) { bad(o, "unknown rservo command (try: rservo help)"); return; }
    p = next_tok(p, b, sizeof b);
    next_tok(p, c, sizeof c);
    char *end = NULL;
    long v = strtol(b, &end, 10);
    if (!b[0] || *end || c[0] || b[0] == '-' || b[0] == '+' || v < 0 || v > 5000) {
        bad(o, closed ? "usage: rservo closed <whole us>" : "usage: rservo open <whole us>");
        return;
    }
    o->kind = CON_RSERVO_CMD;
    o->num = closed ? RSV_CMD_CLOSED : RSV_CMD_OPEN;
    o->us = (uint16_t)v;
}

static void parse_gate_servo(const char *p, con_cmd_t *o, bool drop)
{
    const char *start = p;
    char a[16], b[16], extra[16], tail[16];
    p = next_tok(p, a, sizeof a);
    p = next_tok(p, b, sizeof b);
    p = next_tok(p, extra, sizeof extra);
    next_tok(p, tail, sizeof tail);
    o->gate = drop ? ACT_GATE_DROP : ACT_GATE_RESET;
    if (!a[0] || !strcmp(a, "help")) { o->kind = drop ? CON_DSERVO_HELP : CON_RSERVO_HELP; return; }
    if (!drop && !strcmp(a, "off") && !b[0]) {
        o->kind = CON_RSERVO_CMD; o->num = SERVO_CMD_RESET_OFF; return;
    }
    if (!strcmp(a, "status") && !b[0]) { o->kind = drop ? CON_DSERVO_STATUS : CON_RSERVO_STATUS; return; }
    if (!strcmp(a, "test") && !b[0]) { o->kind = CON_RSERVO_CMD; o->num = drop ? SERVO_CMD_DROP_TEST : RSV_CMD_TEST; return; }
    if (!drop && !strcmp(a, "demo") && !extra[0]) {
        if (!strcmp(b, "start")) { o->kind = CON_RSERVO_CMD; o->num = SERVO_CMD_RESET_TEST_START; return; }
        if (!strcmp(b, "stop")) { o->kind = CON_RSERVO_CMD; o->num = SERVO_CMD_RESET_TEST_STOP; return; }
        if (!strcmp(b, "status")) { o->kind = CON_RSERVO_STATUS; return; }
    }
    bool step50 = !strcmp(b, "+50") || !strcmp(b, "-50");
    bool step25 = !strcmp(b, "+25") || !strcmp(b, "-25");
    if (!strcmp(a, "step") && !extra[0] &&
        (drop ? step50 : (step50 || (!RESET_SERVO_EXPERIMENTAL_600US_ENABLED && step25)))) {
        o->kind = CON_RSERVO_CMD; o->num = SERVO_CMD_STEP;
        int16_t magnitude = b[1] == '2' ? 25 : 50;
        o->step = b[0] == '-' ? -magnitude : magnitude; return;
    }
    if (!strcmp(a, "mark") && !extra[0]) {
        if (!strcmp(b, "closed")) o->num = SERVO_CMD_MARK_CLOSED;
        else if (!strcmp(b, "open")) o->num = SERVO_CMD_MARK_OPEN;
        else { bad(o, "usage: dservo|rservo mark closed|open"); return; }
        o->kind = CON_RSERVO_CMD; return;
    }
    if (!strcmp(a, "cal") && !tail[0]) {
        if (!strcmp(b, "start")) {
            if (!drop) {
                char *end = NULL;
                long v = strtol(extra, &end, 10);
                if (!extra[0] || *end || extra[0] == '-' || extra[0] == '+' || v < 0 || v > 5000) {
                    bad(o, "usage: rservo cal start <first_us> (explicit first pulse)"); return;
                }
                o->us = (uint16_t)v;
            } else if (extra[0]) { bad(o, "usage: dservo cal start"); return; }
            o->num = SERVO_CMD_CAL_START;
        }
        else if (!strcmp(b, "finish")) o->num = SERVO_CMD_CAL_FINISH;
        else if (!strcmp(b, "abort")) o->num = SERVO_CMD_CAL_ABORT;
        else { bad(o, "usage: dservo|rservo cal start|finish|abort"); return; }
        if (strcmp(b, "start") && extra[0]) { bad(o, "unexpected calibration argument"); return; }
        o->kind = CON_RSERVO_CMD; return;
    }
    if (!drop) { parse_rservo(start, o); return; }
    bad(o, "dservo: try help (cal/step/mark/test)");
}

/* Rest of the line verbatim (case and inner spaces kept), at most cap-1 chars; false if longer. */
static bool rest(const char *p, char *dst, size_t cap)
{
    p = skip_ws(p);
    size_t n = strlen(p);
    if (n >= cap) { dst[0] = '\0'; return false; }
    memcpy(dst, p, n + 1);
    return true;
}

/* Serial monitors and pasted text often add trailing spaces: drop them (not for passwords). */
static void rtrim_ws(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
}

static void parse_wifi(const char *p, con_cmd_t *o)
{
    char a[16], b[16];
    p = next_tok(p, a, sizeof a);
    if (!a[0] || !strcmp(a, "help")) { o->kind = CON_WIFI_HELP; return; }
    if (!strcmp(a, "save"))  { o->kind = CON_WIFI_SAVE; return; }
    if (!strcmp(a, "show"))  { o->kind = CON_WIFI_SHOW; return; }
    if (!strcmp(a, "clear")) { o->kind = CON_WIFI_CLEAR; return; }
    if (!strcmp(a, "test"))  { o->kind = CON_WIFI_TEST; return; }
    if (strcmp(a, "set") != 0) { bad(o, "unknown wifi command (try: wifi help)"); return; }
    p = next_tok(p, b, sizeof b);
    if (!strcmp(b, "ssid")) {
        bool fits = rest(p, o->text, sizeof o->text);
        if (fits) rtrim_ws(o->text);
        if (!fits || strlen(o->text) > NET_SSID_MAX || !netcfg_ssid_ok(o->text)) { bad(o, "ssid: 1..32 printable characters"); return; }
        o->kind = CON_WIFI_SET_SSID;
    } else if (!strcmp(b, "pass") || !strcmp(b, "password")) {
        if (!rest(p, o->text, sizeof o->text) || !netcfg_pass_ok(o->text)) {
            memset(o->text, 0, sizeof o->text);
            bad(o, "password: 8..63 printable characters (WPA2-PSK)");
            return;
        }
        o->kind = CON_WIFI_SET_PASS;
    } else if (!strcmp(b, "host") || !strcmp(b, "ip")) {
        /* One dotted IPv4 token; spaces around it (e.g. a trailing space) are ignored. */
        char h[24], x[8];
        p = next_tok(p, h, sizeof h);
        next_tok(p, x, sizeof x);
        if (!h[0] || x[0] || strlen(h) > NET_HOST_MAX || !netcfg_host_ok(h)) {
            bad(o, "host: one laptop IPv4, e.g. wifi set host 172.20.10.2"); return;
        }
        memcpy(o->text, h, strlen(h) + 1);
        o->kind = CON_WIFI_SET_HOST;
    } else if (!strcmp(b, "port")) {
        char t[16];
        next_tok(p, t, sizeof t);
        char *end = NULL;
        long v = strtol(t, &end, 10);
        if (!t[0] || *end || v < 1 || v > 65535) { bad(o, "port: 1..65535"); return; }
        o->kind = CON_WIFI_SET_PORT;
        o->num = (uint32_t)v;
    } else {
        bad(o, "usage: wifi set ssid|pass|host|port <value>");
    }
}

void console_parse(const char *line, con_cmd_t *out)
{
    memset(out, 0, sizeof *out);
    {   const char *q = skip_ws(line);
        if (*q == '{') { out->kind = CON_PROTO_LINE; return; }   /* Diagnostics hands it to proto_parse */
    }
    char w[16];
    const char *p = next_tok(line, w, sizeof w);
    if (!w[0]) { out->kind = CON_EMPTY; return; }
    if (!strcmp(w, "help") || !strcmp(w, "?")) { out->kind = CON_HELP; return; }
    if (!strcmp(w, "console") || !strcmp(w, "telemetry")) {
        char action[16], extra[16];
        p = next_tok(p, action, sizeof action);
        next_tok(p, extra, sizeof extra);
        if (extra[0]) { bad(out, !strcmp(w, "console") ?
            "usage: console quiet|verbose|status" : "usage: telemetry on|off|status"); return; }
        if (!strcmp(w, "console")) {
            if (!strcmp(action, "quiet")) out->kind = CON_CONSOLE_QUIET;
            else if (!strcmp(action, "verbose")) out->kind = CON_CONSOLE_VERBOSE;
            else if (!strcmp(action, "status")) out->kind = CON_CONSOLE_STATUS;
            else bad(out, "usage: console quiet|verbose|status");
        } else {
            if (!strcmp(action, "on")) out->kind = CON_TELEMETRY_ON;
            else if (!strcmp(action, "off")) out->kind = CON_TELEMETRY_OFF;
            else if (!strcmp(action, "status")) out->kind = CON_TELEMETRY_STATUS;
            else bad(out, "usage: telemetry on|off|status");
        }
        return;
    }
    if (!strcmp(w, "rtos")) { out->kind = CON_RTOS; return; }
    if (!strcmp(w, "selftest")) { out->kind = CON_SELFTEST; return; }
    if (!strcmp(w, "b")) { out->kind = CON_BUZZER; return; }
    if (!strcmp(w, "buzz")) {
        char t[16], x[16];
        p = next_tok(p, t, sizeof t);
        next_tok(p, x, sizeof x);
        if (x[0] || (strcmp(t, "test") && strcmp(t, "win") && strcmp(t, "lose"))) {
            bad(out, "usage: buzz test|win|lose"); return;
        }
        out->kind = CON_BUZZER;
        out->num = !strcmp(t, "win") ? 1u : !strcmp(t, "lose") ? 2u : 0u;
        return;
    }
    if (!strcmp(w, "rservo")) { parse_gate_servo(p, out, false); return; }
    if (!strcmp(w, "dservo")) { parse_gate_servo(p, out, true); return; }
    if (!strcmp(w, "demo")) {
        char a[16], b[16], extra[16];
        p = next_tok(p, a, sizeof a);
        p = next_tok(p, b, sizeof b);
        next_tok(p, extra, sizeof extra);
        if (extra[0]) { bad(out, "demo on|off|status|column 1|2|3|drop"); return; }
        if (!strcmp(a, "on") && !b[0]) out->num = SERVO_CMD_DEMO_ON;
        else if (!strcmp(a, "off") && !b[0]) out->num = SERVO_CMD_DEMO_OFF;
        else if (!strcmp(a, "status") && !b[0]) out->num = SERVO_CMD_DEMO_STATUS;
        else if (!strcmp(a, "drop") && !b[0]) out->num = SERVO_CMD_DEMO_DROP;
        else if (!strcmp(a, "column") && (!strcmp(b, "1") || !strcmp(b, "2") || !strcmp(b, "3"))) {
            out->num = SERVO_CMD_DEMO_SELECT; out->us = (uint16_t)(b[0] - '0');
        } else { bad(out, "demo on|off|status|column 1|2|3|drop"); return; }
        out->kind = CON_MANUAL_DEMO; return;
    }
    if (!strcmp(w, "rail")) {
        char action[16], extra[16];
        p = next_tok(p, action, sizeof action);
        next_tok(p, extra, sizeof extra);
        if (extra[0] && (strcmp(action, "reversec2") || strcmp(extra, "confirmed"))) {
            bad(out, "rail: one action only; reversec2 requires confirmed"); return;
        }
        if (!strcmp(action, "reversec2") && strcmp(extra, "confirmed")) {
            bad(out, "rail reversec2 confirmed required"); return;
        }
        if (!strcmp(action, "arm")) out->num = MCMD_AUTO_ARM;
        else if (!strcmp(action, "c1")) out->num = MCMD_AUTO_C1;
        else if (!strcmp(action, "c2")) out->num = MCMD_AUTO_C2;
        else if (!strcmp(action, "c3")) out->num = MCMD_AUTO_C3;
        else if (!strcmp(action, "sequence")) out->num = MCMD_AUTO_SEQUENCE;
        else if (!strcmp(action, "reference")) out->num = MCMD_AUTO_HOME_REF;
        else if (!strcmp(action, "manualhome")) out->num = MCMD_AUTO_MANUAL_HOME;
        else if (!strcmp(action, "manualc1")) out->num = MCMD_AUTO_MANUAL_C1;
        else if (!strcmp(action, "manualc2")) out->num = MCMD_AUTO_MANUAL_C2;
        else if (!strcmp(action, "manualc3")) out->num = MCMD_AUTO_MANUAL_C3;
        else if (!strcmp(action, "home")) out->num = MCMD_AUTO_HOME;
        else if (!strcmp(action, "reversec2")) out->num = MCMD_AUTO_REVERSE_C2;
        else if (!strcmp(action, "full")) out->num = MCMD_AUTO_FULL_SEQUENCE;
        else if (!strcmp(action, "retreat")) out->num = MCMD_AUTO_RETREAT;
        else if (!strcmp(action, "seek")) out->num = MCMD_AUTO_LIMIT_SEEK;
        else if (!strcmp(action, "gamestart")) out->num = MCMD_GAME_START;
        else if (!strcmp(action, "gamedrop")) out->num = MCMD_GAME_DROP;
        else if (!strcmp(action, "gameend")) out->num = MCMD_GAME_END;
        else if (!strcmp(action, "calapproach")) out->num = MCMD_AUTO_CAL_APPROACH;
        else if (!strcmp(action, "calcruise")) out->num = MCMD_AUTO_CAL_CRUISE;
          else if (!strcmp(action, "calibrate")) out->num = MCMD_AUTO_CAL_GUIDE;
          else if (!strcmp(action, "calsave")) out->num = MCMD_AUTO_CAL_SAVE;
        else if (!strcmp(action, "stop")) out->num = MCMD_STOP;
        else if (!strcmp(action, "status")) out->num = 0;
          else { bad(out, "rail: manual*|arm|c1..3|home|seek|game*|stop"); return; }
        out->kind = CON_AUTO_RAIL; return;
    }
    if (!strcmp(w, "sub")) {
        char action[16], extra[16];
        p = next_tok(p, action, sizeof action);
        next_tok(p, extra, sizeof extra);
        if (extra[0]) { bad(out, "sub arm|c1|c2|c3|sequence|full|stop|status"); return; }
        if (!strcmp(action, "arm")) out->num = MCMD_AUTO_ARM;
        else if (!strcmp(action, "c1")) out->num = MCMD_SUB_C1;
        else if (!strcmp(action, "c2")) out->num = MCMD_SUB_C2;
        else if (!strcmp(action, "c3")) out->num = MCMD_SUB_C3;
        else if (!strcmp(action, "sequence")) out->num = MCMD_SUB_SEQUENCE;
        else if (!strcmp(action, "full")) out->num = MCMD_SUB_FULL;
        else if (!strcmp(action, "stop")) out->num = MCMD_STOP;
        else if (!strcmp(action, "status")) out->num = 0;
        else { bad(out, "sub arm|c1|c2|c3|sequence|full|stop|status"); return; }
        out->kind = CON_AUTO_SUB; return;
    }
    if (!strcmp(w, "jog")) {
        char action[16], duty[16], extra[16];
        p = next_tok(p, action, sizeof action);
        p = next_tok(p, duty, sizeof duty);
        next_tok(p, extra, sizeof extra);
        if (extra[0]) { bad(out, "jog a|b 20..40; jog stop|status"); return; }
        if (!strcmp(action, "stop") && !duty[0]) out->num = MCMD_STOP;
        else if (!strcmp(action, "release") && !duty[0]) out->num = MCMD_JOG_RELEASE;
        else if (!strcmp(action, "status") && !duty[0]) out->num = 0;
        else if ((!strcmp(action, "a") || !strcmp(action, "b")) && duty[0]) {
            char *end = NULL;
            long value = strtol(duty, &end, 10);
            if (*end || value < (long)JOG_DUTY_MIN_PCT || value > (long)JOG_DUTY_MAX_PCT ||
                value % (long)JOG_DUTY_STEP_PCT != 0) {
                bad(out, "jog a|b duty 20,25,30,35,40"); return;
            }
            out->num = !strcmp(action, "a") ? MCMD_JOG_A : MCMD_JOG_B;
            out->us = (uint16_t)value;
        } else { bad(out, "jog a|b 20..40; jog stop|status"); return; }
        out->kind = CON_JOG; return;
    }
    if (!strcmp(w, "motion")) {
        char action[16], extra[16];
        p = next_tok(p, action, sizeof action);
        next_tok(p, extra, sizeof extra);
        if (!strcmp(action, "sign") && (!strcmp(extra, "+") || !strcmp(extra, "-"))) {
            out->num = MCMD_SET_SONAR_SIGN;
            out->us = !strcmp(extra, "+") ? 1 : 2;
        } else if (!strcmp(action, "mark") && strlen(extra) == 1 && extra[0] >= '1' && extra[0] <= '3') {
            out->num = MCMD_MARK_COLUMN;
            out->us = (uint16_t)(extra[0] - '0');
        } else if (extra[0]) { bad(out, "motion: status|observe|sign +/-|reference|mark 1..3|return|stop"); return; }
        else if (!strcmp(action, "status")) { out->kind = CON_MOTION_STATUS; return; }
        else if (!strcmp(action, "observe")) out->num = MCMD_SENSOR_OBSERVE;
        else if (!strcmp(action, "reference")) out->num = MCMD_REFERENCE;
        else if (!strcmp(action, "return")) out->num = MCMD_HOME;
        else if (!strcmp(action, "stop")) out->num = MCMD_STOP;
        else { bad(out, "motion: status|observe|sign +/-|reference|mark 1..3|return|stop"); return; }
        out->kind = CON_MOTION_CMD;
        return;
    }
    if (!strcmp(w, "motor")) {
        char a[16], b[16], extra[16], level[16], tail[16];
        p = next_tok(p, a, sizeof a);
        p = next_tok(p, b, sizeof b);
        p = next_tok(p, extra, sizeof extra);
        p = next_tok(p, level, sizeof level);
        next_tok(p, tail, sizeof tail);
        if (strcmp(a, "bench")) { bad(out, "motor bench status|arm unloaded|a|b|stop"); return; }
        if (!strcmp(b, "arm") && !strcmp(extra, "unloaded") && !tail[0] &&
            (!level[0] || (level[1] == '\0' && level[0] >= '1' && level[0] <= '3'))) {
            out->num = 1; out->us = level[0] ? (uint16_t)(level[0] - '0') : 1u;
        } else if (!extra[0] && !level[0] && !tail[0] && !strcmp(b, "a")) out->num = 2;
        else if (!extra[0] && !level[0] && !tail[0] && !strcmp(b, "b")) out->num = 3;
        else if (!extra[0] && !level[0] && !tail[0] && !strcmp(b, "stop")) out->num = 4;
        else if (!extra[0] && !level[0] && !tail[0] && !strcmp(b, "status")) out->num = 5;
        else { bad(out, "motor bench status|arm unloaded [1|2|3]|a|b|stop"); return; }
        out->kind = CON_MOTOR_BENCH;
        return;
    }
    if (!strcmp(w, "cal")) { parse_cal(p, out); return; }
    if (!strcmp(w, "wifi")) { parse_wifi(p, out); return; }
    if (!strcmp(w, "servo")) { parse_servo(p, out); return; }
    if (!strcmp(w, "link")) {
        char m[16];
        p = next_tok(p, m, sizeof m);
        if (!m[0]) { out->kind = CON_LINK_SHOW; return; }
        int v = link_mode_parse(m);
        if (v < 0) { bad(out, "usage: link usb|wifi|both"); return; }
        out->kind = CON_LINK_SET;
        out->num = (uint32_t)v;
        return;
    }
    out->kind = CON_UNKNOWN;
    snprintf(out->err, sizeof out->err, "unknown command '%.20s' (try: help)", w);
}

bool console_feed(con_line_t *l, int c, bool *was_overflow)
{
    *was_overflow = false;
    if (c == '\r' || c == '\n') {
        bool had = l->len > 0 || l->overflow;
        l->buf[l->len] = '\0';
        *was_overflow = l->overflow;
        bool complete = had && !l->overflow;
        if (!complete) { l->len = 0; l->overflow = false; return false; }
        l->len = 0;
        return true;     /* caller uses buf before the next feed */
    }
    if (c == 0x08 || c == 0x7F) { if (l->len) l->len--; return false; }
    if (c < 0x20 || c > 0x7E) return false;        /* ignore control / non-ASCII bytes */
    if (l->overflow) return false;
    if (l->len >= CONSOLE_LINE_MAX - 1) { l->overflow = true; l->len = 0; return false; }
    l->buf[l->len++] = (char)c;
    return false;
}
