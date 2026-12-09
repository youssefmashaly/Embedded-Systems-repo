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

void console_parse(const char *line, con_cmd_t *out)
{
    memset(out, 0, sizeof *out);
    char w[16];
    const char *p = next_tok(line, w, sizeof w);
    if (!w[0]) { out->kind = CON_EMPTY; return; }
    if (!strcmp(w, "help") || !strcmp(w, "?")) { out->kind = CON_HELP; return; }
    if (!strcmp(w, "rtos")) { out->kind = CON_RTOS; return; }
    if (!strcmp(w, "b")) { out->kind = CON_BUZZER; return; }
    if (!strcmp(w, "cal")) { parse_cal(p, out); return; }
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
