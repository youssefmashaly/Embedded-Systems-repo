/*
 * rtos_app.h - shared RTOS objects and per-task instrumentation.
 *
 * Shared-data rules (no unprotected shared writable globals):
 *  - Queue / event-group / task HANDLES are written once in rtos_app_create() BEFORE the scheduler
 *    starts and are read-only afterwards.
 *  - g_stats[i] is written ONLY by task i and read by Diagnostics. Every field is a naturally
 *    aligned 32-bit word: on the Cortex-M0+ a 32-bit aligned load/store is a single, indivisible
 *    bus access, so Diagnostics never sees half-written values; it may see fields from two
 *    consecutive updates, which is acceptable for display only (no decision is taken on them).
 *  - Everything that drives a decision travels through a queue, an event group or a notification.
 */
#ifndef RTOS_APP_H
#define RTOS_APP_H

#include <stdint.h>
#include <stdbool.h>
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "event_groups.h"
#include "pico/time.h"

#include "rtos_config.h"
#include "rtos_msgs.h"
#include "proto.h"
#include "fsm.h"
#include "calib.h"
#include "cal_ctl.h"

extern QueueHandle_t qButtons, qMotionCmd, qMotionEvt, qSonarLatest, qActuatorCmd, qActuatorEvt,
                     qCameraReq, qCameraResult, qLog, qDiagCmd, qSupStatus, qMotorStatus,
                     qCalCmd, qCalReply, qCalStatus, qStoreReq, qStoreRes, qCamCtl, qWifiTest,
                     qUsbTx, qUsbRx, qRservoCmd, qRservoStatus;
extern EventGroupHandle_t egFaults, egStatus, egHeartbeat;
extern TaskHandle_t g_task[TASK_COUNT];
extern uint32_t g_boot_id;   /* written once before the scheduler */
/* Calibration chosen at boot from the flash record (main.c, before the scheduler; read-only after).
 * Only the MotorSafetyMotion task uses it to initialise; the live state is in qCalStatus. */
extern cal_boot_t g_cal_boot;

/* Per-task instrumentation (single writer = the task itself). */
typedef struct {
    volatile uint32_t wakes;
    volatile uint32_t last_late_us;     /* lateness of the last periodic wake vs. ideal time */
    volatile uint32_t worst_late_us;
    volatile uint32_t state;            /* task-specific state code for the table */
    volatile uint32_t log_drops;        /* qLog full -> message dropped (allowed) */
    volatile uint32_t q_drops;          /* task-specific dropped queue sends */
    uint64_t next_expected_us;          /* private to the task */
} task_stats_t;
extern task_stats_t g_stats[TASK_COUNT];

typedef struct {
    const char *name; uint8_t prio; uint16_t period_ms; uint16_t stack_words; uint16_t hb_max_age_ms;
} task_info_t;
extern const task_info_t g_task_info[TASK_COUNT];

/* Snapshot published by the Supervisor (xQueueOverwrite into qSupStatus, len 1). */
typedef struct {
    uint32_t change_seq;
    uint8_t  state, selected, total, blocked;
    uint8_t  counts[3];
    uint8_t  col_enabled[3], drop_enabled, confirm_enabled, start_over_enabled;
    uint8_t  drop_gate_open, reset_gate_open, motion_moving, motion_aligned, motion_fault, homed;
    uint32_t pending_request_id;
    const char *message;      /* points to a string literal (immutable) or NULL */
    const char *error_text;
    uint8_t  last_cam_result; /* cam_result_kind_t */
    uint32_t stale_results_ignored;
    uint32_t btn_events;
} sup_status_t;

/* Snapshot published by the Motor task (xQueueOverwrite into qMotorStatus, len 1). */
typedef struct {
    uint8_t  ms_state;        /* ms_state_t (motion_safety.h) */
    int8_t   dir;
    uint8_t  duty;
    uint8_t  raw_left, raw_right, cond_left, cond_right;
    uint8_t  homed, aligned_column, moving, calibrated;
    float    x_cm, target_cm;
    uint8_t  x_valid;
    uint32_t fault_bits;
    uint32_t left_raw_triggers, right_raw_triggers;   /* raw HIGH edges seen (diagnostics) */
    uint32_t stop_latency_last_us, stop_latency_worst_us;
    const char *driver_name;  /* string literal from the HAL ("SERVO_CR (MG996R)" / "MD10C") */
    uint16_t pulse_us;        /* servo: pulse now on GP16 (us); MD10C: 0 */
    uint16_t servo_neutral_us, servo_deadband_us;   /* live servo trim (ASSUMED until trimmed on the bench) */
} motor_status_t;

/* Reset-servo snapshot (Actuators -> xQueueOverwrite into qRservoStatus, len 1). RAM trims only, never in flash. */
typedef struct {
    uint32_t seq;                     /* +1 per command answer / test end (Diagnostics prints on change) */
    uint8_t  last_cmd, last_result;   /* rsv_cmd_kind_t / rsv_result_t */
    uint16_t last_us;                 /* argument of the last closed/open command */
    uint16_t closed_us, open_us;      /* live RESET gate trims (start at RESET_SERVO_CLOSED/OPEN_US) */
    uint16_t gp14_us;                 /* last pulse written to GP14 */
    uint8_t  phase, gate_pos;         /* rsv_phase_t / gate_pos_t of the RESET gate (travel estimate) */
} rservo_status_t;

/* Calibration status (MotorSafetyMotion -> xQueueOverwrite into qCalStatus, len 1). */
typedef struct {
    uint32_t     seq;
    uint8_t      valid;               /* active calibration usable for game moves */
    uint8_t      source;              /* cal_src_t */
    uint8_t      mode_active;         /* "cal start" mode on */
    uint8_t      cc_state;            /* cc_state_t */
    uint8_t      map_known, map_right_level, flash_layout_ok, last_op_ok;
    char         reason[80];          /* "ok" or why INVALID */
    cal_values_t active;              /* the saved record (source == flash) */
    cal_values_t draft;               /* what "cal save" would write */
    uint32_t     flash_ops, flash_fails, flash_last_us, flash_worst_us;
    uint32_t     jog_cmds, aborts, limit_stops, sonar_stops, reply_drops;
} cal_status_t;

/* Create every queue / event group / task (all static). On any failure it never returns:
 * motor stays off and team71_safe_halt() prints the failing object index. */
void rtos_app_create(void);

/* Instrumentation helpers. */
static inline void app_heartbeat(task_id_t id) { xEventGroupSetBits(egHeartbeat, (EventBits_t)(1u << id)); }

static inline void app_wake_probe(task_id_t id, uint32_t period_ms)
{
    task_stats_t *s = &g_stats[id];
    uint64_t now = time_us_64();
    if (s->next_expected_us == 0) {
        s->next_expected_us = now;                     /* first wake = baseline */
    } else {
        uint32_t late = now > s->next_expected_us ? (uint32_t)(now - s->next_expected_us) : 0u;
        s->last_late_us = late;
        if (late > s->worst_late_us) s->worst_late_us = late;
    }
    s->next_expected_us += (uint64_t)period_ms * 1000u;
    s->wakes++;
}

/* Lossy log to Diagnostics: never blocks. Safety faults never go ONLY through here. */
void app_log(task_id_t src, uint8_t code, int16_t a, int32_t b);

/* Task entry points. */
void task_motor(void *arg);
void task_sonar(void *arg);
void task_supervisor(void *arg);
void task_buttons(void *arg);
void task_actuators(void *arg);
void task_camera(void *arg);
void task_diag(void *arg);

/* Read-only view of the CameraWiFi link counters (single writer: task_camera; 32-bit reads are atomic). */
const camlink_t *camera_link_snapshot(void);

/* Compile-time Wi-Fi defaults from config/wifi_secrets.h (net_defaults.c, the ONLY file that includes it).
 * NULL when the header was absent at build time (TEAM71_HAVE_WIFI_SECRETS=0). */
const netcfg_t *net_compiled_cfg(void);
/* Current effective Wi-Fi/link selection (flash record > header > none); reads flash via XIP. */
void net_select_now(netcfg_sel_t *out);

/* Log codes (src, code) -> text in task_diag.c */
enum {
    LOG_BOOT = 1, LOG_FSM_MSG, LOG_BTN_DROP, LOG_MEVT, LOG_AEVT, LOG_CAM, LOG_WIFI, LOG_SONAR,
    LOG_FAULT, LOG_TONE_SIM, LOG_CMD_REFUSED, LOG_QFULL, LOG_FLASH, LOG_WIFI_CFG
};

#endif /* RTOS_APP_H */
