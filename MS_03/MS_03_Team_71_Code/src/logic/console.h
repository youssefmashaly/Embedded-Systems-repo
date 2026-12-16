/*
 * console.h - USB console line parser (PURE LOGIC, host-tested). Diagnostics reads characters,
 * assembles a bounded line and calls console_parse(); it never interprets commands itself.
 * "b" and "buzz test" both send the buzzer TEST pattern (DCMD_TONE_TEST);
 * "buzz win" / "buzz lose" play the puzzle-result patterns (DCMD_TONE_WIN / _LOSE).
 * Keywords are case-insensitive; free-text arguments (note text) keep their case.
 */
#ifndef CONSOLE_H
#define CONSOLE_H
#include <stdbool.h>
#include <stddef.h>
#include "cal_ctl.h"
#include "netcfg.h"
#include "rservo_logic.h"

#define CONSOLE_LINE_MAX 192   /* also carries Pair C validation_result lines on USB */

typedef enum {
    CON_EMPTY = 0, CON_UNKNOWN, CON_BAD_ARGS, CON_TOO_LONG,
    CON_HELP, CON_RTOS, CON_BUZZER,
    CON_CONSOLE_QUIET, CON_CONSOLE_VERBOSE, CON_CONSOLE_STATUS,
    CON_TELEMETRY_ON, CON_TELEMETRY_OFF, CON_TELEMETRY_STATUS,
    CON_CAL_HELP, CON_CAL_STATUS, CON_CAL_CMD,      /* CON_CAL_CMD -> qCalCmd (MotorSafetyMotion) */
    CON_WIFI_HELP, CON_WIFI_SET_SSID, CON_WIFI_SET_PASS, CON_WIFI_SET_HOST, CON_WIFI_SET_PORT,
    CON_WIFI_SAVE, CON_WIFI_SHOW, CON_WIFI_CLEAR, CON_WIFI_TEST,
    CON_LINK_SHOW, CON_LINK_SET,                    /* "link" / "link usb|wifi|both" (num = link_mode_t) */
    CON_PROTO_LINE,                                 /* starts with '{': protocol line from the laptop (USB) */
    CON_SELFTEST,                                   /* "selftest": read-only report, moves nothing (R4) */
    CON_SERVO_HELP, CON_SERVO_STATUS,               /* "servo [help]" / "servo status" (Diagnostics, read-only);
                                                       servo neutral|deadband|test -> CON_CAL_CMD */
    CON_RSERVO_HELP, CON_RSERVO_STATUS,             /* "rservo [help]" / "rservo status" (Diagnostics, read-only) */
    CON_RSERVO_CMD,                                 /* rservo closed|open <us> / test -> qRservoCmd (num = rsv_cmd_kind_t) */
    CON_DSERVO_HELP, CON_DSERVO_STATUS,
    CON_MOTION_CMD,                                /* local operator command -> qMotionCmd; never browser protocol */
    CON_MOTION_STATUS,
    CON_MOTOR_BENCH,                                /* explicit unloaded MD10C direction witness */
    CON_MANUAL_DEMO,                                /* fixed manual C2/C3 sonar + drop demo commands */
    CON_AUTO_RAIL,                                  /* independent guarded rail test */
    CON_JOG,                                        /* leased, sonar-bounded carriage commissioning */
    CON_AUTO_SUB,                                   /* rail arrival -> guarded GP15 bench DROP */
    CON_KIND_COUNT
} con_kind_t;

typedef struct {
    con_kind_t kind;
    cal_cmd_t  cal;
    uint32_t   num;                    /* port / link mode / rsv_cmd_kind_t */
    uint16_t   us;                     /* rservo closed|open <us> (window checked by the Actuators task) */
    uint8_t    gate;                   /* ACT_GATE_RESET or ACT_GATE_DROP for servo calibration */
    int16_t    step;                   /* exactly +/-50 us */
    char       text[NET_PASS_MAX + 2]; /* ssid / password / host, verbatim (case and spaces kept);
                                          one byte longer than allowed so "too long" is detectable */
    char       err[64];
} con_cmd_t;

void console_parse(const char *line, con_cmd_t *out);

/* Bounded line assembler: feed characters; returns true when a complete line is in buf.
 * Lines longer than CONSOLE_LINE_MAX-1 are discarded whole (reported as overflow). */
typedef struct { char buf[CONSOLE_LINE_MAX]; size_t len; bool overflow; } con_line_t;
bool console_feed(con_line_t *l, int c, bool *was_overflow);

#endif
