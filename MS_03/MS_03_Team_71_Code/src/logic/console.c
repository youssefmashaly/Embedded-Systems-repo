/* console.c - see console.h. PURE LOGIC. */
#include "console.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

/* Rest of the line verbatim (case and inner spaces kept), at most cap-1 chars; false if longer. */
static bool rest(const char *p, char *dst, size_t cap)
{
    p = skip_ws(p);
    size_t n = strlen(p);
    if (n >= cap) { dst[0] = '\0'; return false; }
    memcpy(dst, p, n + 1);
    return true;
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
        if (!rest(p, o->text, NET_SSID_MAX + 1) || !netcfg_ssid_ok(o->text)) { bad(o, "ssid: 1..32 printable characters"); return; }
        o->kind = CON_WIFI_SET_SSID;
    } else if (!strcmp(b, "pass") || !strcmp(b, "password")) {
        if (!rest(p, o->text, sizeof o->text) || !netcfg_pass_ok(o->text)) {
            memset(o->text, 0, sizeof o->text);
            bad(o, "password: 8..63 printable characters (WPA2-PSK)");
            return;
        }
        o->kind = CON_WIFI_SET_PASS;
    } else if (!strcmp(b, "host") || !strcmp(b, "ip")) {
        if (!rest(p, o->text, NET_HOST_MAX + 1) || !netcfg_host_ok(o->text)) { bad(o, "host: laptop IPv4 address, e.g. 192.168.43.20"); return; }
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
    if (!strcmp(w, "rtos")) { out->kind = CON_RTOS; return; }
    if (!strcmp(w, "selftest")) { out->kind = CON_SELFTEST; return; }
    if (!strcmp(w, "b")) { out->kind = CON_BUZZER; return; }
    if (!strcmp(w, "buzz")) {
        char t[16], x[16];
        p = next_tok(p, t, sizeof t);
        next_tok(p, x, sizeof x);
        if (strcmp(t, "test") != 0 || x[0]) { bad(out, "usage: buzz test"); return; }
        out->kind = CON_BUZZER;
        return;
    }
    if (!strcmp(w, "rservo")) { parse_rservo(p, out); return; }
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
