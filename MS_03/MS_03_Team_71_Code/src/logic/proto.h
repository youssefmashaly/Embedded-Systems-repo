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
    uint8_t  result;              /* CAM_VALID / CAM_INVALID / CAM_ERROR                    */
    char     reason[40];          /* truncated copy, "" if absent                           */
    uint8_t  n_wrong_cells;       /* number of entries in wrong_cells[] (informational)     */
} proto_result_t;

proto_status_t proto_parse_validation_result(const char *line, proto_result_t *r);
const char *proto_status_name(proto_status_t s);

/* ---------------- formatter (returns length, or -1 if it does not fit) ---------------- */
int proto_format_hello(char *buf, size_t cap, uint32_t boot_id);
int proto_format_request(char *buf, size_t cap, uint32_t request_id, uint32_t session_id, uint32_t boot_id);

/* ---------------- camlink: request/answer bookkeeping ---------------- */
typedef struct {
    bool     pending;
    uint32_t req_id, session_id, sent_ms;
    uint32_t backoff_ms;
    uint32_t answered, stale, garbage, timeouts, link_errors;
    proto_status_t last_bad;
} camlink_t;

void camlink_init(camlink_t *c);
/* A new request replaces any older pending one (the FSM has already given up on the old one). */
void camlink_on_request(camlink_t *c, const cam_req_t *r, uint32_t now_ms);
/* One received line. Returns true and fills *out only for an answer to the pending request of
 * this session. Debug lines, garbage, other types, stale or foreign answers return false (counted). */
bool camlink_on_line(camlink_t *c, const char *line, uint32_t my_session, cam_result_t *out);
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
    CAMLINK_TCP_CONNECTING, CAMLINK_TCP_FAILED, CAMLINK_UP, CAMLINK_LOST, CAMLINK_STATE_COUNT
} camlink_state_t;
const char *camlink_state_name(int s);

#endif
