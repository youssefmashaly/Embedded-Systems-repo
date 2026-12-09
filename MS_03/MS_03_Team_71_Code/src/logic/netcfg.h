/*
 * netcfg.h - Wi-Fi / camera-link configuration record (PURE C, host-tested).
 *
 * Credentials never live in source control: they come from (priority order)
 *   1. the runtime record in flash (console: wifi set ... / wifi save), else
 *   2. config/wifi_secrets.h (gitignored; CMake defines TEAM71_HAVE_WIFI_SECRETS when present), else
 *   3. "not configured": the Wi-Fi path answers every validation with CAM_ERROR, never a WIN.
 * Only 2.4 GHz WPA2-PSK networks are supported (cyw43, CYW43_AUTH_WPA2_AES_PSK): password 8..63
 * printable ASCII characters. The laptop address is a dotted IPv4 address (no DNS on the Pico).
 *
 * The password is NEVER formatted by any function here except netcfg_encode(): netcfg_format_show()
 * prints only its length and a fixed mask.
 */
#ifndef NETCFG_H
#define NETCFG_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "store_rec.h"

#define NET_MAGIC        0x544E3754u   /* "T7NT" */
#define NET_VERSION      1u
#define NET_SSID_MAX     32u
#define NET_PASS_MIN      8u
#define NET_PASS_MAX     63u
#define NET_HOST_MAX     15u           /* "255.255.255.255" */
#define NET_DEFAULT_PORT 5005u         /* docs/WIFI_CAMERA_PROTOCOL.md (protocol constant, not a secret) */
#define NET_PAYLOAD_SIZE (1u + 1u + 2u + (NET_SSID_MAX + 1u) + (NET_PASS_MAX + 1u) + (NET_HOST_MAX + 1u))  /* 117 */
#define NET_REC_SIZE     (REC_OVERHEAD + NET_PAYLOAD_SIZE)                                                  /* 133 */

typedef enum { LINK_MODE_BOTH = 0, LINK_MODE_USB, LINK_MODE_WIFI, LINK_MODE_COUNT } link_mode_t;
typedef enum { NET_SRC_NONE = 0, NET_SRC_RUNTIME, NET_SRC_COMPILED } net_src_t;

typedef struct {
    bool     wifi_set;                    /* the four Wi-Fi fields below are meant to be used */
    uint8_t  link_mode;                   /* link_mode_t (R3) */
    uint16_t port;
    char     ssid[NET_SSID_MAX + 1];
    char     pass[NET_PASS_MAX + 1];
    char     host[NET_HOST_MAX + 1];
} netcfg_t;

typedef struct {
    uint8_t  wifi_source;                 /* net_src_t for the Wi-Fi credentials */
    uint8_t  rec_status;                  /* rec_status_t of the flash record */
    bool     wifi_ok;                     /* usable credentials */
    uint8_t  link_mode;                   /* from the record, default BOTH */
    netcfg_t cfg;
    char     reason[64];                  /* why Wi-Fi is not configured / record rejected */
} netcfg_sel_t;

void   netcfg_init(netcfg_t *c);          /* empty: nothing set, port = NET_DEFAULT_PORT, link BOTH */
size_t netcfg_encode(const netcfg_t *c, uint32_t seq, uint8_t *out, size_t cap);
rec_status_t netcfg_decode(const uint8_t *buf, size_t cap, netcfg_t *c);

bool netcfg_ssid_ok(const char *s);
bool netcfg_pass_ok(const char *s);
bool netcfg_host_ok(const char *s);       /* dotted IPv4, each part 0..255, not 0.0.0.0 / 255.255.255.255 */
bool netcfg_wifi_valid(const netcfg_t *c, char *why, size_t why_len);   /* complete + well-formed */

/* Priority: runtime record (valid Wi-Fi fields) > compiled (if have_compiled and valid) > none.
 * A record that is present but corrupt is reported in reason and ignored for Wi-Fi. */
void netcfg_select(const uint8_t *sector, size_t len, const netcfg_t *compiled, bool have_compiled,
                   netcfg_sel_t *out);

/* "wifi show" text WITHOUT the password: ssid, host:port, password length + mask, source. */
int  netcfg_format_show(const netcfg_t *c, const char *source, char *out, size_t cap);
const char *netcfg_source_name(int s);
const char *link_mode_name(int m);
int  link_mode_parse(const char *s);      /* "usb"/"wifi"/"both" -> link_mode_t, -1 if unknown */

#endif
