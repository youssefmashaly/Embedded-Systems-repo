/*
 * proto.h - Pico <-> laptop camera link: newline-delimited JSON (pure C, no RTOS, host-tested).
 * Wire format: docs/WIFI_CAMERA_PROTOCOL.md (UNCONFIRMED with Pair C; field names reused from their
 * COMMUNICATION_PROTOCOL.md v0.1: "type", "name":"validation_requested", "boot_id", "request_id",
 * "validation_result", "result": valid|invalid|error).
 *
 * Parts:
 *   line accumulator : bytes -> complete lines, oversize lines dropped and counted (max CAMERA_LINE_MAX)
 *   parser           : one line -> proto_result_t (strict object walk, unknown fields ignored)
 *   formatter        : hello / validation_requested lines
 *   camlink          : pending-request bookkeeping, stale filtering, timeout, link loss, reconnect backoff
 * Anything that is not exactly "valid" or "invalid" becomes CAM_ERROR: the link can never produce a false WIN.
 */
#ifndef PROTO_H
#define PROTO_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "rtos_msgs.h"
#include "tuning.h"

#define PROTO_VERSION 1

/* ---------------- line accumulator ---------------- */
typedef struct {
    char     buf[CAMERA_LINE_MAX + 1];
    uint16_t len;
    bool     discarding;          /* inside an oversize line: drop bytes until '\n' */
    uint32_t overflows;
} proto_lineacc_t;

void proto_lineacc_init(proto_lineacc_t *a);
/* Feed one byte. Returns true when a[].buf holds one complete line (NUL-terminated, no "\r\n").
 * The line stays valid until the next push. Empty lines are not reported. */
bool proto_lineacc_push(proto_lineacc_t *a, char c);

/* ---------------- parser ---------------- */
typedef enum {
    PROTO_OK = 0,
    PROTO_NOT_JSON,        /* does not start with '{' : a debug line, ignored                */
    PROTO_BAD_JSON,        /* malformed object                                               */
    PROTO_OTHER_TYPE,      /* well-formed but not a validation_result                         */
    PROTO_NO_REQUEST_ID,   /* missing / zero / negative / non-integer / too big request_id   */
} proto_status_t;

typedef struct {
    uint32_t request_id;
    bool     has_session;
    uint32_t session_id;
    bool     has_boot;            /* optional "boot_id" echo: must equal this boot too         */
    uint32_t boot_id;
    uint8_t  result;              /* CAM_VALID / CAM_INVALID / CAM_ERROR                    */
    char     reason[40];          /* truncated copy, "" if absent                           */
    uint8_t  n_wrong_cells;       /* number of entries in wrong_cells[] (informational)     */
} proto_result_t;

proto_status_t proto_parse_validation_result(const char *line, proto_result_t *r);
const char *proto_status_name(proto_status_t s);

/* ---------------- formatter (returns length, or -1 if it does not fit) ---------------- */
int proto_format_hello(char *buf, size_t cap, uint32_t boot_id);
int proto_format_request(char *buf, size_t cap, uint32_t request_id, uint32_t session_id, uint32_t boot_id);

/* ---------------- camlink: request/answer bookkeeping over one or two channels ----------------
 * R3: a request goes out on USB (Diagnostics prints it), on Wi-Fi (TCP) or on both. The Supervisor sees
 * ONE result stream: the first valid answer for the pending (request_id, session) from a channel the
 * request was sent on wins; later duplicates, stale ids, other-session answers and answers on a channel
 * the request did not use are ignored and counted. TIMEOUT / ERROR never become a WIN. */
#define CH_USB   1u
#define CH_WIFI  2u
#define CH_ALL   (CH_USB | CH_WIFI)
#define CH_COUNT 2
typedef struct {
    bool     pending;
    uint32_t req_id, session_id, sent_ms;
    uint8_t  sent_mask;           /* channels the pending request went out on                  */
    uint8_t  live_mask;           /* ... and that are still up (0 -> CAM_ERROR at once)        */
    uint32_t last_done_req;       /* last request that got an answer (to classify duplicates)  */
    uint32_t backoff_ms;
    uint32_t answered, stale, garbage, timeouts, link_errors;   /* stale = every ignored answer */
    uint32_t duplicates, no_channel;
    uint32_t ch_sent[CH_COUNT], ch_answered[CH_COUNT], ch_ignored[CH_COUNT], ch_garbage[CH_COUNT];
    uint8_t  last_answer_ch;      /* CH_USB / CH_WIFI / 0 */
    proto_status_t last_bad;
} camlink_t;

void camlink_init(camlink_t *c);
/* A new request replaces any older pending one (the FSM has already given up on the old one).
 * Legacy single-channel form: the answer is accepted from any channel. */
void camlink_on_request(camlink_t *c, const cam_req_t *r, uint32_t now_ms);
/* Channels to use for a new request: mode = link_mode_t (netcfg.h), usb_up = a host has the USB
 * serial open, wifi_up = TCP session to the laptop is up. */
uint8_t camlink_route(int mode, bool usb_up, bool wifi_up);
/* Start a request on `mask` channels. mask == 0 (no usable channel) -> returns true with an
 * immediate CAM_ERROR in *err and nothing pending. */
bool camlink_start(camlink_t *c, const cam_req_t *r, uint32_t now_ms, uint8_t mask, cam_result_t *err);
/* One parsed answer from channel ch (st/r from proto_parse_validation_result). */
bool camlink_accept(camlink_t *c, uint8_t ch, proto_status_t st, const proto_result_t *r, uint32_t my_session,
                    cam_result_t *out);
/* One received line (Wi-Fi channel). Returns true and fills *out only for an answer to the pending
 * request of this session. Debug lines, garbage, other types, stale or foreign answers return false (counted). */
bool camlink_on_line(camlink_t *c, const char *line, uint32_t my_session, cam_result_t *out);
/* Channel ch went down. If the pending request has no live channel left: true + CAM_ERROR(why). */
bool camlink_channel_lost(camlink_t *c, uint8_t ch, const char *why, cam_result_t *out);
/* The pending request has waited VALIDATION_TIMEOUT_MS: returns true with a CAM_TIMEOUT result. */
bool camlink_check_timeout(camlink_t *c, uint32_t now_ms, cam_result_t *out);
/* The link failed (reset, send error, Wi-Fi lost, not configured) while a request was pending:
 * returns true with a CAM_ERROR result carrying `why`. */
bool camlink_fail_pending(camlink_t *c, const char *why, cam_result_t *out);
/* Reconnect backoff: returns the delay to wait now and doubles it (WIFI_BACKOFF_MIN..MAX). */
uint32_t camlink_backoff_next(camlink_t *c);
void camlink_backoff_reset(camlink_t *c);

/* CameraWiFi link state (g_stats[TASK_CAMERA].state, LOG_WIFI a-field) */
typedef enum {
    CAMLINK_NOT_CONFIGURED = 0, CAMLINK_INIT_FAILED, CAMLINK_WIFI_CONNECTING, CAMLINK_WIFI_FAILED,
    CAMLINK_TCP_CONNECTING, CAMLINK_TCP_FAILED, CAMLINK_UP, CAMLINK_LOST, CAMLINK_WIFI_OFF, CAMLINK_STATE_COUNT
} camlink_state_t;
const char *camlink_state_name(int s);

/* ---- USB channel messages (Diagnostics owns stdio; CameraWiFi owns camlink) ---- */
#define USB_LINE_MAX 128
typedef struct { char s[USB_LINE_MAX]; } usb_line_t;                  /* qUsbTx: Camera -> Diagnostics */
typedef struct { uint8_t st; proto_result_t r; } usb_rx_t;            /* qUsbRx: Diagnostics -> Camera */

#endif
