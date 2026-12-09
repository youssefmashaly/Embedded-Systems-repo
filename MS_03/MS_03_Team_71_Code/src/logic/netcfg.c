/* netcfg.c - see netcfg.h. PURE C. */
#include "netcfg.h"
#include <stdio.h>
#include <string.h>

void netcfg_init(netcfg_t *c)
{
    memset(c, 0, sizeof *c);
    c->port = NET_DEFAULT_PORT;
    c->link_mode = LINK_MODE_BOTH;
}

static void put_str(uint8_t *p, const char *s, size_t field)
{
    memset(p, 0, field);
    size_t n = strnlen(s, field - 1);
    memcpy(p, s, n);
}
static void get_str(const uint8_t *p, char *s, size_t field)
{
    memcpy(s, p, field);
    s[field - 1] = '\0';
}

size_t netcfg_encode(const netcfg_t *c, uint32_t seq, uint8_t *out, size_t cap)
{
    uint8_t pl[NET_PAYLOAD_SIZE];
    uint8_t *p = pl;
    *p++ = c->wifi_set ? 1u : 0u;
    *p++ = c->link_mode;
    le_put_u16(p, c->port); p += 2;
    put_str(p, c->ssid, NET_SSID_MAX + 1); p += NET_SSID_MAX + 1;
    put_str(p, c->pass, NET_PASS_MAX + 1); p += NET_PASS_MAX + 1;
    put_str(p, c->host, NET_HOST_MAX + 1);
    size_t n = rec_pack(NET_MAGIC, NET_VERSION, seq, pl, (uint16_t)NET_PAYLOAD_SIZE, out, cap);
    memset(pl, 0, sizeof pl);                  /* do not leave a password copy on the stack */
    return n;
}

rec_status_t netcfg_decode(const uint8_t *buf, size_t cap, netcfg_t *c)
{
    const uint8_t *p;
    uint32_t seq;
    rec_status_t st = rec_unpack(buf, cap, NET_MAGIC, NET_VERSION, NET_PAYLOAD_SIZE, &p, &seq);
    netcfg_init(c);
    if (st != REC_OK) return st;
    c->wifi_set = p[0] != 0;
    c->link_mode = p[1] < LINK_MODE_COUNT ? p[1] : LINK_MODE_BOTH;
    c->port = le_get_u16(p + 2);
    p += 4;
    get_str(p, c->ssid, NET_SSID_MAX + 1); p += NET_SSID_MAX + 1;
    get_str(p, c->pass, NET_PASS_MAX + 1); p += NET_PASS_MAX + 1;
    get_str(p, c->host, NET_HOST_MAX + 1);
    return REC_OK;
}

static bool printable(const char *s, size_t min, size_t max)
{
    size_t n = 0;
    for (; s[n]; n++) {
        if (n >= max) return false;
        if ((unsigned char)s[n] < 0x20 || (unsigned char)s[n] > 0x7E) return false;
    }
    return n >= min;
}
bool netcfg_ssid_ok(const char *s) { return printable(s, 1, NET_SSID_MAX); }
bool netcfg_pass_ok(const char *s) { return printable(s, NET_PASS_MIN, NET_PASS_MAX); }

bool netcfg_host_ok(const char *s)
{
    unsigned part = 0, val = 0, digits = 0;
    uint32_t ip = 0;
    for (const char *p = s;; p++) {
        if (*p >= '0' && *p <= '9') {
            val = val * 10u + (unsigned)(*p - '0');
            if (++digits > 3 || val > 255u) return false;
        } else if (*p == '.' || *p == '\0') {
            if (digits == 0 || (digits > 1 && val < (digits == 2 ? 10u : 100u))) return false;   /* no leading zeros */
            ip = (ip << 8) | val;
            part++;
            if (*p == '\0') break;
            if (part > 3) return false;
            val = 0; digits = 0;
        } else {
            return false;
        }
    }
    return part == 4 && ip != 0u && ip != 0xFFFFFFFFu;
}

bool netcfg_wifi_valid(const netcfg_t *c, char *why, size_t why_len)
{
#define WHY(...) do { if (why && why_len) snprintf(why, why_len, __VA_ARGS__); return false; } while (0)
    if (why && why_len) why[0] = '\0';
    if (!c->wifi_set) WHY("wifi not set");
    if (!netcfg_ssid_ok(c->ssid)) WHY("ssid missing or invalid (1..%u printable chars)", NET_SSID_MAX);
    if (!netcfg_pass_ok(c->pass)) WHY("password must be %u..%u printable chars (WPA2-PSK)", NET_PASS_MIN, NET_PASS_MAX);
    if (!netcfg_host_ok(c->host)) WHY("laptop host must be a dotted IPv4 address");
    if (c->port == 0) WHY("port must be 1..65535");
    return true;
#undef WHY
}

void netcfg_select(const uint8_t *sector, size_t len, const netcfg_t *compiled, bool have_compiled,
                   netcfg_sel_t *out)
{
    memset(out, 0, sizeof *out);
    netcfg_init(&out->cfg);
    out->link_mode = LINK_MODE_BOTH;
    netcfg_t rec;
    rec_status_t st = netcfg_decode(sector, len, &rec);
    out->rec_status = (uint8_t)st;
    char why[48] = "";
    if (st == REC_OK) {
        out->link_mode = rec.link_mode;
        if (netcfg_wifi_valid(&rec, why, sizeof why)) {
            out->cfg = rec;
            out->wifi_source = NET_SRC_RUNTIME;
            out->wifi_ok = true;
            snprintf(out->reason, sizeof out->reason, "ok");
            memset(&rec, 0, sizeof rec);
            return;
        }
    }
    memset(&rec, 0, sizeof rec);
    if (have_compiled && compiled && netcfg_wifi_valid(compiled, NULL, 0)) {
        out->cfg = *compiled;
        out->cfg.link_mode = out->link_mode;
        out->wifi_source = NET_SRC_COMPILED;
        out->wifi_ok = true;
        snprintf(out->reason, sizeof out->reason, "ok (config/wifi_secrets.h)");
        return;
    }
    out->cfg.link_mode = out->link_mode;
    out->wifi_source = NET_SRC_NONE;
    if (st != REC_OK && st != REC_EMPTY)
        snprintf(out->reason, sizeof out->reason, "record %.24s ignored; not configured", rec_status_name(st));
    else if (st == REC_OK)
        snprintf(out->reason, sizeof out->reason, "record: %.40s", why);
    else
        snprintf(out->reason, sizeof out->reason, "not configured (wifi set ... / wifi save)");
}

int netcfg_format_show(const netcfg_t *c, const char *source, char *out, size_t cap)
{
    size_t pl = strnlen(c->pass, NET_PASS_MAX + 1);
    return snprintf(out, cap, "ssid=\"%s\" host=%s port=%u password=%s (len %u) link=%s source=%s",
                    c->ssid[0] ? c->ssid : "", c->host[0] ? c->host : "-", (unsigned)c->port,
                    pl ? "********" : "(none)", (unsigned)pl, link_mode_name(c->link_mode), source);
}

const char *netcfg_source_name(int s)
{
    return s == NET_SRC_RUNTIME ? "flash record" : s == NET_SRC_COMPILED ? "wifi_secrets.h" : "none";
}
const char *link_mode_name(int m)
{
    return m == LINK_MODE_USB ? "usb" : m == LINK_MODE_WIFI ? "wifi" : m == LINK_MODE_BOTH ? "both" : "?";
}
int link_mode_parse(const char *s)
{
    if (!strcmp(s, "usb")) return LINK_MODE_USB;
    if (!strcmp(s, "wifi")) return LINK_MODE_WIFI;
    if (!strcmp(s, "both")) return LINK_MODE_BOTH;
    return -1;
}
