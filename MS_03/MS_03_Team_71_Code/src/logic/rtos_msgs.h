/*
 * rtos_msgs.h - typed messages carried by the queues (pure C, also used by the host tests).
 * Every queue carries ONE of these types; see docs/RTOS_ARCHITECTURE.md for producer/consumer.
 */
#ifndef RTOS_MSGS_H
#define RTOS_MSGS_H
#include <stdbool.h>
#include <stdint.h>
#include "netcfg.h"

/* ---- qButtons: Buttons -> Supervisor ---- */
typedef enum { BTN_COL1 = 0, BTN_COL2, BTN_COL3, BTN_DROP, BTN_CONFIRM, BTN_START_OVER, BTN_COUNT } btn_id_t;
typedef enum { BTN_EV_PRESS = 1, BTN_EV_RELEASE = 2 } btn_ev_kind_t;
typedef struct { uint8_t id; uint8_t kind; uint32_t tick; } btn_event_t;

/* USB web control is translated to the same button event by SupervisorFSM. */
typedef struct { uint64_t command_id; uint32_t boot_id; uint8_t button; } web_cmd_t;
typedef struct {
    uint64_t command_id; uint32_t boot_id; uint8_t button, accepted, state, selected, total;
    uint8_t counts[3]; uint8_t blocked; uint8_t reason;
} web_ack_t;
enum { WEB_ACK_FSM = 0, WEB_ACK_STALE_BOOT, WEB_ACK_DUPLICATE, WEB_ACK_BUSY,
       WEB_ACK_INVALID, WEB_ACK_QUEUE_FULL };

/* ---- qMotionCmd: Supervisor -> Motor (STOP also goes as a direct task notification) ---- */
typedef enum { MCMD_NONE = 0, MCMD_MOVE_COLUMN, MCMD_HOME, MCMD_STOP, MCMD_CLEAR_FAULT,
               MCMD_REFERENCE, MCMD_ACK_ALIGN, MCMD_SENSOR_OBSERVE, MCMD_SET_SONAR_SIGN,
               MCMD_MARK_COLUMN, MCMD_BENCH_ARM, MCMD_BENCH_A, MCMD_BENCH_B,
               MCMD_AUTO_ARM, MCMD_AUTO_C1, MCMD_AUTO_C2, MCMD_AUTO_C3,
                MCMD_AUTO_SEQUENCE, MCMD_AUTO_HOME_REF, MCMD_AUTO_HOME,
                MCMD_AUTO_FULL_SEQUENCE, MCMD_AUTO_RETREAT,
                MCMD_JOG_A, MCMD_JOG_B, MCMD_SUB_C1, MCMD_SUB_C2,
                MCMD_SUB_C3, MCMD_SUB_SEQUENCE, MCMD_SUB_FULL,
                MCMD_AUTO_CAL_APPROACH, MCMD_AUTO_CAL_CRUISE,
                MCMD_AUTO_CAL_GUIDE, MCMD_AUTO_CAL_SAVE, MCMD_JOG_RELEASE,
                MCMD_AUTO_MANUAL_HOME, MCMD_AUTO_MANUAL_C1,
                MCMD_AUTO_MANUAL_C2, MCMD_AUTO_MANUAL_C3,
                MCMD_AUTO_REVERSE_C2, MCMD_AUTO_LIMIT_SEEK,
                MCMD_GAME_START, MCMD_GAME_DROP, MCMD_GAME_END } mcmd_kind_t;
typedef struct { uint8_t kind; uint8_t column; } motion_cmd_t;
#define MOTOR_NOTIFY_STOP_NOW  (1u << 0)   /* xTaskNotify(..., eSetBits) bypasses qMotionCmd */
#define MOTOR_NOTIFY_JOG_RELEASE_NOW (1u << 1) /* release stops only jog; explicit STOP stays global */
/* The game FSM entered FAULT: stops motion like STOP, but is not an operator STOP, so
 * it must not cancel a GP18 automatic return that is waiting with the motor off. */
#define MOTOR_NOTIFY_FSM_FAULT_STOP (1u << 2)
#define ACT_NOTIFY_RESET_TEST_STOP (1u << 0) /* direct GP14 disarm; bypasses qRservoCmd */
#define ACT_NOTIFY_AUTO_DROP_STOP (1u << 1) /* cancel auto subsystem GP15 cycle; no bench count */

/* ---- qMotionEvt: Motor -> Supervisor ---- */
typedef enum {
    MEVT_NONE = 0,
    MEVT_MOVING,        /* motor started toward target            */
    MEVT_ALIGNED,       /* stopped + N fresh in-tolerance samples */
    MEVT_STOPPED,       /* stopped on command                      */
    MEVT_LIMIT_HIT,     /* side = 'L' / 'R'                        */
    MEVT_ABORTED,       /* move refused or aborted (reason in fault_bits or refuse code) */
    MEVT_STALE_SONAR,
    MEVT_FAULT,         /* fault latched; fault_bits = new bits    */
    MEVT_HOMED,         /* absolute position established          */
    MEVT_FAULT_CLEARED,
    MEVT_REFUSED,       /* command refused (e.g. clear-fault not safe yet, not calibrated) */
    MEVT_CALIBRATING,   /* motor entered calibration mode: position no longer established */
    MEVT_HOME_ESTIMATED, /* sonar return reached HOME; no HOME-end switch confirmation */
    MEVT_REFERENCE_CAPTURED, /* manual HOME echo saved in RAM; motion still separately gated */
    MEVT_COLUMN_MARKED, /* manual measured column echo saved in RAM */
    MEVT_COUNT
} mevt_kind_t;
typedef struct { uint8_t kind; uint8_t column; char side; uint8_t code; uint32_t fault_bits; float x_cm; } motion_evt_t;

/* ---- qSonarLatest: Ultrasonic -> Motor (+ Diagnostics peeks) ---- */
typedef enum {
    US_ST_WAITING = 0, US_ST_OK, US_ST_NO_ECHO, US_ST_TIMEOUT, US_ST_OUT_OF_RANGE,
    US_ST_ECHO_STUCK_HIGH, US_ST_JUMP, US_ST_TRIGGER_FAIL, US_ST_COUNT
} us_status_t;
typedef struct {
    float    cm;            /* filtered accepted distance (valid only if valid) */
    float    raw_cm;        /* latest unfiltered echo-derived distance; diagnostic only */
    uint64_t timestamp_us;  /* time_us_64() when the sample completed */
    uint32_t sequence;      /* +1 per completed ping (valid or not) */
    uint8_t  valid;
    uint8_t  status;        /* us_status_t */
} sonar_sample_t;

/* ---- qActuatorCmd / qActuatorEvt ---- */
/* op values = act_op_t (actuator_logic.h); tone = tone_kind_t when op == ACT_OP_TONE */
typedef struct { uint8_t op; uint8_t tone; } act_cmd_t;
typedef enum { AEVT_DONE = 1, AEVT_FAULT = 2 } aevt_kind_t;
typedef struct { uint8_t kind; uint8_t op; uint8_t reason; } act_evt_t;

/* ---- qRservoCmd: Diagnostics -> Actuators ("rservo closed|open <us>" / "rservo test"; RESET gate GP14 only) ---- */
enum { SERVO_CMD_DROP_TEST = 100, SERVO_CMD_CAL_START, SERVO_CMD_STEP,
       SERVO_CMD_MARK_CLOSED, SERVO_CMD_MARK_OPEN, SERVO_CMD_CAL_FINISH, SERVO_CMD_CAL_ABORT,
       SERVO_CMD_RESET_OFF, SERVO_CMD_DEMO_ON = 108, SERVO_CMD_DEMO_OFF,
       SERVO_CMD_DEMO_SELECT, SERVO_CMD_DEMO_DROP, SERVO_CMD_DEMO_STATUS,
       SERVO_CMD_RESET_TEST_START = 113, SERVO_CMD_RESET_TEST_STOP,
       SERVO_CMD_AUTO_DROP, SERVO_CMD_AUTO_DROP_STOP, SERVO_CMD_GAME_DROP };
typedef struct { uint8_t kind; uint16_t us; uint8_t gate; int16_t step; } rservo_cmd_t;

/* ---- qCameraReq / qCameraResult ---- */
typedef enum { CAM_NONE = 0, CAM_VALID, CAM_INVALID, CAM_ERROR, CAM_TIMEOUT } cam_result_kind_t;
typedef struct { uint32_t request_id; uint32_t session_id; } cam_req_t;
typedef struct { uint32_t request_id; uint32_t session_id; uint8_t result; char reason[40]; } cam_result_t;

/* ---- qDiagCmd: Diagnostics (USB console) -> Supervisor ---- */
typedef enum { DCMD_TONE_TEST = 1, DCMD_TONE_WIN, DCMD_TONE_LOSE } dcmd_kind_t;
typedef struct { uint8_t kind; } diag_cmd_t;

/* ---- qStoreReq / qStoreResult: Diagnostics <-> MotorSafetyMotion (the only flash writer).
 *      Carries the encoded Wi-Fi/link record (it contains the password: never logged, zeroed after use). */
typedef enum { STORE_NET_SAVE = 1, STORE_NET_CLEAR } store_kind_t;
typedef struct { uint8_t kind; uint8_t len; uint8_t rec[NET_REC_SIZE]; } store_req_t;
typedef struct { uint8_t kind; uint8_t ok; int16_t rc; uint32_t blocked_us; char why[40]; } store_res_t;

/* ---- qCamCtl: Diagnostics -> CameraWiFi ---- */
typedef enum { CAMCTL_RELOAD = 1, CAMCTL_TEST } camctl_kind_t;
typedef struct { uint8_t kind; } cam_ctl_t;

/* ---- qWifiTest: CameraWiFi -> Diagnostics ("wifi test" stage reports) ---- */
typedef enum { WT_CONFIG = 0, WT_RADIO_INIT, WT_SSID_FOUND, WT_JOINED, WT_GOT_IP, WT_TCP_CONNECT, WT_DONE, WT_COUNT } wt_stage_t;
typedef enum { WT_FAIL = 0, WT_PASS, WT_SKIP } wt_result_t;
typedef struct { uint8_t stage; uint8_t result; int32_t detail; } wifi_test_step_t;
const char *wt_stage_name(int s);
const char *wt_result_name(int r);

/* ---- qLog: any task -> Diagnostics (lossy) ---- */
typedef struct { uint8_t src; uint8_t code; int16_t a; int32_t b; uint32_t t_ms; } log_msg_t;

/* ---- egFaults: latched fault bits (cleared ONLY by the explicit recovery path) ---- */
#define FAULT_LIMIT_RIGHT      (1u << 0)   /* right limit hit during a column move           */
#define FAULT_LIMIT_LEFT       (1u << 1)
#define FAULT_WRONG_END        (1u << 2)   /* limit opposite to travel direction activated   */
#define FAULT_BOTH_LIMITS      (1u << 3)
#define FAULT_LIMIT_STUCK      (1u << 4)   /* did not release in time / stuck while idle      */
#define FAULT_SONAR_STALE      (1u << 5)
#define FAULT_SONAR_INVALID    (1u << 6)   /* invalid / out of rail range while moving       */
#define FAULT_SONAR_JUMP       (1u << 7)
#define FAULT_MOVE_TIMEOUT     (1u << 8)
#define FAULT_NOT_ALIGNED      (1u << 9)   /* overshoot corrections exhausted                 */
#define FAULT_GATE_OPEN        (1u << 10)  /* motion with a gate not closed                   */
#define FAULT_ACTUATOR         (1u << 11)  /* interlock refusal / servo fault                 */
#define FAULT_QUEUE_FULL       (1u << 12)  /* a safety-relevant event could not be queued     */
#define FAULT_HOMING           (1u << 13)  /* no plausible absolute position within timeout   */
#define FAULT_SUPERVISOR       (1u << 14)  /* FSM-level fault (move timeout, gate timeout...)  */
#define FAULT_STALL            (1u << 15)  /* powered move made no sonar progress (STALL_*)    */
#define FAULT_ALL_MASK         0xFFFFu      /* 16 bits used; event groups give 24 on RP2040    */

/* ---- egStatus: non-latched status levels ---- */
#define STATUS_GATES_CLOSED    (1u << 0)   /* set by Actuators when both gates CLOSED (estimate) */
#define STATUS_WIFI_UP         (1u << 1)
#define STATUS_LINK_UP         (1u << 2)   /* TCP to laptop connected */
#define STATUS_USB_UP          (1u << 3)   /* a host has the USB serial port open (Diagnostics) */
#define STATUS_MANUAL_DEMO     (1u << 4)   /* motor task hard-locks GP16 to zero in manual demo */
#define STATUS_RESET_TEST_ACTIVE (1u << 5) /* motor task hard-locks GP16 during GP14 bench cycle */
#define STATUS_WIFI_RESET_OWNER (1u << 6) /* a Wi-Fi reset cycle aborts if its TCP session is lost */
#define STATUS_WIFI_DASHBOARD (1u << 7) /* Wi-Fi TCP peer subscribed to dashboard telemetry */
#define STATUS_DROP_ACTIVE    (1u << 8) /* GP15 gate moving/open/calibrating: motor PWM must stay zero */

/* Complete newline-delimited Wi-Fi dashboard lines, handed off through static queues. */
typedef struct { char s[192]; } wifi_cmd_line_t;
/* One complete Wi-Fi line. The full state JSON is ~4.0-4.3 KB (auto-rail + game + demo + reset): at 4096 it
 * sometimes did not fit, every state line was then dropped on Wi-Fi only and the laptop timed the link out
 * (no Wi-Fi telemetry for 6 s) while USB still printed it. Overflow is still dropped (never truncated)
 * but counted: "wifi show" prints the longest line and the drops. */
#define WIFI_TX_LINE_MAX 6144
typedef struct { char s[WIFI_TX_LINE_MAX]; } wifi_tx_line_t;

const char *fault_bit_name(uint32_t bit);   /* rtos_msgs.c */
const char *mevt_name(uint8_t kind);
const char *us_status_name(uint8_t st);
const char *cam_result_name(uint8_t r);

#endif /* RTOS_MSGS_H */
