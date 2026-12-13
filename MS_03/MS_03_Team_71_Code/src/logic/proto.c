/* proto.c - see proto.h. Pure C: no RTOS, no sockets, no heap. */
#include "proto.h"
#include <stdio.h>
#include <string.h>

/* ======================= line accumulator ======================= */
void proto_lineacc_init(proto_lineacc_t *a) { memset(a, 0, sizeof *a); }

bool proto_lineacc_push(proto_lineacc_t *a, char c)
{
    if (c == '\n') {
        bool had = !a->discarding && a->len > 0;
        a->discarding = false;
        if (had && a->buf[a->len - 1] == '\r') a->len--;          /* accept CRLF */
        a->buf[a->len] = '\0';
        uint16_t n = a->len;
        a->len = 0;
        return had && n > 0;
    }
    if (a->discarding) return false;
    if (a->len >= CAMERA_LINE_MAX) {                               /* oversize: drop the whole line */
        a->discarding = true;
        a->len = 0;
        a->overflows++;
        return false;
    }
    if (c == '\0') c = '?';                                        /* keep the buffer a C string */
    a->buf[a->len++] = c;
    return false;
}

/* ======================= minimal strict JSON object walker ======================= */
#define JSON_MAX_DEPTH 8

static void ws(const char **p) { while (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n') (*p)++; }

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Parses a JSON string at *p (must be '"'). Copies up to cap-1 chars into out (if out != NULL),
 * always NUL-terminates; longer strings are truncated, not rejected. */
static bool parse_string(const char **p, char *out, size_t cap)
{
    if (**p != '"') return false;
    (*p)++;
    size_t n = 0;
    for (;;) {
        char c = **p;
        if (c == '\0') return false;
        (*p)++;
        if (c == '"') break;
        if ((unsigned char)c < 0x20) return false;                /* raw control char: invalid */
        if (c == '\\') {
            char e = **p;
            if (e == '\0') return false;
            (*p)++;
            switch (e) {
            case '"': case '\\': case '/': c = e; break;
            case 'b': c = '\b'; break;
            case 'f': c = '\f'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case 'u':
                for (int i = 0; i < 4; i++) { if (hexval(**p) < 0) return false; (*p)++; }
                c = '?';                                           /* non-ASCII not needed here */
                break;
            default: return false;
            }
        }
        if (out && n + 1 < cap) out[n++] = c;
    }
    if (out && cap) out[n] = '\0';
    return true;
}

/* JSON number at *p. *ok_u32 = true only for a plain non-negative integer that fits in uint32_t. */
static bool parse_number(const char **p, uint32_t *v, bool *ok_u32)
{
    const char *s = *p;
    bool neg = false, frac = false, big = false;
    uint64_t acc = 0;
    if (*s == '-') { neg = true; s++; }
    if (*s < '0' || *s > '9') return false;
    if (*s == '0' && s[1] >= '0' && s[1] <= '9') return false;    /* leading zeros invalid */
    while (*s >= '0' && *s <= '9') {
        acc = acc * 10u + (uint64_t)(*s - '0');
        if (acc > 0xFFFFFFFFull) { big = true; acc = 0xFFFFFFFFull + 1; }
        s++;
    }
    if (*s == '.') {
        frac = true; s++;
        if (*s < '0' || *s > '9') return false;
        while (*s >= '0' && *s <= '9') s++;
    }
    if (*s == 'e' || *s == 'E') {
        frac = true; s++;
        if (*s == '+' || *s == '-') s++;
        if (*s < '0' || *s > '9') return false;
        while (*s >= '0' && *s <= '9') s++;
    }
    *p = s;
    *ok_u32 = !neg && !frac && !big;
    *v = *ok_u32 ? (uint32_t)acc : 0;
    return true;
}

static bool match_lit(const char **p, const char *lit)
{
    size_t n = strlen(lit);
    if (strncmp(*p, lit, n) != 0) return false;
    *p += n;
    return true;
}

static bool skip_value(const char **p, int depth, int *n_elems);

static bool skip_container(const char **p, int depth, char open, char close, int *n_elems)
{
    if (depth >= JSON_MAX_DEPTH) return false;
    (*p)++;                                                       /* past open */
    (void)open;
    ws(p);
    if (**p == close) { (*p)++; return true; }
    for (;;) {
        ws(p);
        if (close == '}') {
            if (!parse_string(p, NULL, 0)) return false;
            ws(p);
            if (**p != ':') return false;
            (*p)++;
            ws(p);
        }
        if (!skip_value(p, depth + 1, NULL)) return false;
        if (n_elems) (*n_elems)++;
        ws(p);
        if (**p == ',') { (*p)++; continue; }
        if (**p == close) { (*p)++; return true; }
        return false;
    }
}

static bool skip_value(const char **p, int depth, int *n_elems)
{
    uint32_t v; bool ok;
    switch (**p) {
    case '"': return parse_string(p, NULL, 0);
    case '{': return skip_container(p, depth, '{', '}', NULL);
    case '[': return skip_container(p, depth, '[', ']', n_elems);
    case 't': return match_lit(p, "true");
    case 'f': return match_lit(p, "false");
    case 'n': return match_lit(p, "null");
    default:  return parse_number(p, &v, &ok);
    }
}

proto_status_t proto_parse_validation_result(const char *line, proto_result_t *r)
{
    memset(r, 0, sizeof *r);
    r->result = CAM_ERROR;
    const char *p = line;
    ws(&p);
    if (*p != '{') return PROTO_NOT_JSON;
    p++;

    char type[32] = "", result[16] = "";
    bool have_type = false, have_rid = false, rid_ok = false, have_result = false;

    ws(&p);
    if (*p == '}') { p++; goto done; }
    for (;;) {
        char key[24];
        ws(&p);
        if (!parse_string(&p, key, sizeof key)) return PROTO_BAD_JSON;
        ws(&p);
        if (*p != ':') return PROTO_BAD_JSON;
        p++;
        ws(&p);
        if (strcmp(key, "type") == 0) {
            if (!parse_string(&p, type, sizeof type)) return PROTO_BAD_JSON;
            have_type = true;
        } else if (strcmp(key, "request_id") == 0 || strcmp(key, "session_id") == 0 || strcmp(key, "boot_id") == 0) {
            uint32_t v = 0; bool ok = false;
            if (*p == '"' || *p == '{' || *p == '[' || *p == 't' || *p == 'f' || *p == 'n') {
                if (!skip_value(&p, 1, NULL)) return PROTO_BAD_JSON;   /* wrong JSON type: not a usable id */
            } else if (!parse_number(&p, &v, &ok)) {
                return PROTO_BAD_JSON;
            }
            if (key[0] == 'r')      { have_rid = true; rid_ok = ok && v != 0; r->request_id = rid_ok ? v : 0; }
            else if (key[0] == 's') { r->has_session = ok; r->session_id = ok ? v : 0; }
            else                    { r->has_boot = ok; r->boot_id = ok ? v : 0; }
        } else if (strcmp(key, "result") == 0) {
            if (*p == '"') {
                if (!parse_string(&p, result, sizeof result)) return PROTO_BAD_JSON;
                have_result = true;
            } else if (!skip_value(&p, 1, NULL)) {
                return PROTO_BAD_JSON;
            }
        } else if (strcmp(key, "reason") == 0) {
            if (*p == '"') { if (!parse_string(&p, r->reason, sizeof r->reason)) return PROTO_BAD_JSON; }
            else if (!skip_value(&p, 1, NULL)) return PROTO_BAD_JSON;
        } else if (strcmp(key, "wrong_cells") == 0) {
            int n = 0;
            if (!skip_value(&p, 1, &n)) return PROTO_BAD_JSON;
            r->n_wrong_cells = (uint8_t)(n > 255 ? 255 : n);
        } else {
            if (!skip_value(&p, 1, NULL)) return PROTO_BAD_JSON;  /* unknown fields are ignored */
        }
        ws(&p);
        if (*p == ',') { p++; continue; }
        if (*p == '}') { p++; break; }
        return PROTO_BAD_JSON;
    }
done:
    ws(&p);
    if (*p != '\0') return PROTO_BAD_JSON;                        /* trailing junk after the object */
    if (!have_type || strcmp(type, "validation_result") != 0) return PROTO_OTHER_TYPE;
    if (!have_rid || !rid_ok) return PROTO_NO_REQUEST_ID;
    if (have_result && strcmp(result, "valid") == 0)        r->result = CAM_VALID;
    else if (have_result && strcmp(result, "invalid") == 0) r->result = CAM_INVALID;
    else                                                     r->result = CAM_ERROR;   /* missing/unknown */
    return PROTO_OK;
}

const char *proto_status_name(proto_status_t s)
{
    switch (s) {
    case PROTO_OK:            return "OK";
    case PROTO_NOT_JSON:      return "NOT_JSON";
    case PROTO_BAD_JSON:      return "BAD_JSON";
    case PROTO_OTHER_TYPE:    return "OTHER_TYPE";
    case PROTO_NO_REQUEST_ID: return "NO_REQUEST_ID";
    }
    return "?";
}

/* ======================= formatter ======================= */
static int fit(int n, size_t cap) { return (n < 0 || (size_t)n >= cap) ? -1 : n; }

int proto_format_hello(char *buf, size_t cap, uint32_t boot_id)
{
    int n = snprintf(buf, cap,
                     "{\"type\":\"hello\",\"proto\":%d,\"board\":\"pico_w\",\"boot_id\":%lu,"
                     "\"fw\":\"team71-ms3-rtos\",\"bench_proto\":2,\"link\":\"wifi\"}\n",
                     PROTO_VERSION, (unsigned long)boot_id);
    return fit(n, cap);
}

int proto_format_request(char *buf, size_t cap, uint32_t request_id, uint32_t session_id, uint32_t boot_id)
{
    int n = snprintf(buf, cap,
                     "{\"type\":\"event\",\"name\":\"validation_requested\",\"boot_id\":%lu,"
                     "\"session_id\":%lu,\"request_id\":%lu}\n",
                     (unsigned long)boot_id, (unsigned long)session_id, (unsigned long)request_id);
    return fit(n, cap);
}

/* ======================= camlink ======================= */
void camlink_init(camlink_t *c)
{
    memset(c, 0, sizeof *c);
    c->backoff_ms = WIFI_BACKOFF_MIN_MS;
}

void camlink_on_request(camlink_t *c, const cam_req_t *r, uint32_t now_ms)
{
    c->pending = true;
    c->req_id = r->request_id;
    c->session_id = r->session_id;
    c->sent_ms = now_ms;
    c->sent_mask = c->live_mask = CH_ALL;
}

uint8_t camlink_route(int mode, bool usb_up, bool wifi_up)
{
    uint8_t m = 0;
    if ((mode == LINK_MODE_BOTH || mode == LINK_MODE_USB) && usb_up) m |= CH_USB;
    if ((mode == LINK_MODE_BOTH || mode == LINK_MODE_WIFI) && wifi_up) m |= CH_WIFI;
    return m;
}

static int ch_index(uint8_t ch) { return ch == CH_WIFI ? 1 : 0; }

static void make_result(cam_result_t *out, uint32_t req, uint32_t session, uint8_t kind, const char *why)
{
    memset(out, 0, sizeof *out);
    out->request_id = req;
    out->session_id = session;
    out->result = kind;
    size_t i = 0;
    if (why) for (; why[i] && i + 1 < sizeof out->reason; i++) out->reason[i] = why[i];
    out->reason[i] = '\0';
}

bool camlink_start(camlink_t *c, const cam_req_t *r, uint32_t now_ms, uint8_t mask, cam_result_t *err)
{
    camlink_on_request(c, r, now_ms);
    c->sent_mask = c->live_mask = (uint8_t)(mask & CH_ALL);
    if (c->sent_mask == 0) {
        c->pending = false;
        c->no_channel++;
        c->link_errors++;
        make_result(err, r->request_id, r->session_id, CAM_ERROR, "no camera link (USB closed, Wi-Fi down)");
        return true;
    }
    for (int i = 0; i < CH_COUNT; i++) if (c->sent_mask & (1u << i)) c->ch_sent[i]++;
    return false;
}

bool camlink_accept(camlink_t *c, uint8_t ch, proto_status_t st, const proto_result_t *r, uint32_t my_session,
                    cam_result_t *out)
{
    int k = ch_index(ch);
    if (st == PROTO_NOT_JSON || st == PROTO_OTHER_TYPE) return false;     /* debug / other messages */
    if (st != PROTO_OK) { c->garbage++; c->ch_garbage[k]++; c->last_bad = st; return false; }
    bool same_session = (!r->has_session || r->session_id == my_session) && (!r->has_boot || r->boot_id == my_session);
    if (c->pending && r->request_id == c->req_id && same_session && (c->sent_mask & ch)) {
        c->pending = false;
        c->answered++;
        c->ch_answered[k]++;
        c->last_done_req = r->request_id;
        c->last_answer_ch = ch;
        make_result(out, r->request_id, my_session, r->result, r->reason);
        return true;
    }
    c->stale++;                                                           /* old, duplicate or foreign */
    c->ch_ignored[k]++;
    if (same_session && r->request_id == c->last_done_req && c->last_done_req != 0) c->duplicates++;
    return false;
}

bool camlink_on_line(camlink_t *c, const char *line, uint32_t my_session, cam_result_t *out)
{
    proto_result_t r;
    proto_status_t st = proto_parse_validation_result(line, &r);
    return camlink_accept(c, CH_WIFI, st, &r, my_session, out);
}

bool camlink_channel_lost(camlink_t *c, uint8_t ch, const char *why, cam_result_t *out)
{
    if (!c->pending || !(c->live_mask & ch)) return false;
    c->live_mask &= (uint8_t)~ch;
    if (c->live_mask != 0) return false;           /* the other channel can still answer */
    return camlink_fail_pending(c, why, out);
}

bool camlink_check_timeout(camlink_t *c, uint32_t now_ms, cam_result_t *out)
{
    if (!c->pending || (uint32_t)(now_ms - c->sent_ms) < VALIDATION_TIMEOUT_MS) return false;
    c->pending = false;
    c->timeouts++;
    make_result(out, c->req_id, c->session_id, CAM_TIMEOUT, "no answer from laptop");
    return true;
}

bool camlink_fail_pending(camlink_t *c, const char *why, cam_result_t *out)
{
    if (!c->pending) return false;
    c->pending = false;
    c->link_errors++;
    make_result(out, c->req_id, c->session_id, CAM_ERROR, why);
    return true;
}

uint32_t camlink_backoff_next(camlink_t *c)
{
    uint32_t d = c->backoff_ms;
    c->backoff_ms = (c->backoff_ms >= WIFI_BACKOFF_MAX_MS / 2) ? WIFI_BACKOFF_MAX_MS : c->backoff_ms * 2u;
    return d;
}

void camlink_backoff_reset(camlink_t *c) { c->backoff_ms = WIFI_BACKOFF_MIN_MS; }

const char *camlink_state_name(int s)
{
    static const char *const n[CAMLINK_STATE_COUNT] = {
        "NOT_CONFIGURED", "INIT_FAILED", "WIFI_CONNECTING", "WIFI_FAILED",
        "TCP_CONNECTING", "TCP_FAILED", "UP", "LOST", "WIFI_OFF(link usb)"
    };
    return (s >= 0 && s < CAMLINK_STATE_COUNT) ? n[s] : "?";
}
