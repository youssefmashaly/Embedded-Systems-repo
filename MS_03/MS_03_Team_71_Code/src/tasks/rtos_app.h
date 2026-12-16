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
#include "motor_bench.h"
#include "auto_rail.h"

extern QueueHandle_t qButtons, qMotionCmd, qMotionEvt, qSonarLatest, qActuatorCmd, qActuatorEvt,
                     qCameraReq, qCameraResult, qLog, qDiagCmd, qSupStatus, qMotorStatus,
                     qCalCmd, qCalReply, qCalStatus, qStoreReq, qStoreRes, qCamCtl, qWifiTest,
                     qUsbTx, qUsbRx, qRservoCmd, qRservoStatus;
extern QueueHandle_t qWifiCmd, qWifiTx;
extern QueueHandle_t qWebCmd, qWebAck, qMotorBenchReply;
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
/* Wi-Fi diagnostics (task_camera.c): Pico address in lwIP network byte order, last TCP connect
 * result (0 ok, -1 no answer/timeout, -2 bad host, -3 no socket, else lwIP errno). */
extern volatile uint32_t g_wifi_ip, g_wifi_mask, g_wifi_gw;
extern volatile int32_t  g_wifi_tcp_err;
/* Wi-Fi session diagnostics (bounded counters, "wifi show"). tx_* written by Diagnostics, the rest
 * by CameraWiFi. Times are ms since boot (0 = never). */
extern volatile uint32_t g_wifi_sessions, g_wifi_session_ms, g_wifi_last_tx_ms, g_wifi_last_rx_ms;
extern volatile uint32_t g_wifi_lines_sent, g_wifi_send_fails;
extern volatile uint32_t g_wifi_tx_oversize, g_wifi_tx_qdrops, g_wifi_tx_max_len;
extern const char *volatile g_wifi_last_end;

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
    float    x_cm, target_cm, tolerance_cm;
    float    sonar_raw_cm, sonar_filtered_cm, home_distance_cm, error_cm;
    float    survey_column_cm[3]; /* measured manual marks, NAN until recorded */
    uint8_t  survey_marks_mask;
    uint8_t  survey_matches_nominals;
    uint32_t sonar_age_ms;
    uint32_t sonar_seq;
    uint8_t  sonar_valid, sonar_status, selected_column, sonar_sign_known;
    int8_t   sonar_sign;
    uint8_t  x_valid;
    uint8_t  position_estimated; /* 1 = sonar measurement with uncalibrated physical uncertainty */
    uint8_t  home_estimated;     /* 1 = sonar HOME; no independent HOME-end switch */
    uint32_t fault_bits;
    uint32_t left_raw_triggers, right_raw_triggers;   /* raw HIGH edges seen (diagnostics) */
    uint32_t stop_latency_last_us, stop_latency_worst_us;
    const char *driver_name;  /* string literal from the HAL ("SERVO_CR (MG996R)" / "MD10C") */
    uint16_t pulse_us;        /* servo: pulse now on GP16 (us); MD10C: 0 */
    uint16_t servo_neutral_us, servo_deadband_us;   /* live servo trim (ASSUMED until trimmed on the bench) */
    uint8_t bench_armed, bench_running, bench_dir, bench_level, bench_completed_level, bench_last_result, bench_guard_bits;
    uint32_t bench_result_seq;
    uint8_t auto_phase, auto_column, auto_sequence_step, auto_sequence_kind, auto_verify_count, auto_home_witnessed, auto_subsystem_mode, auto_left_only;
    uint8_t auto_manual_home_confirmed, auto_manual_reference_valid,
            auto_manual_reference_column, auto_timed_only;
    float auto_target_cm, auto_tolerance_cm, auto_error_cm, auto_home_ref_cm;
    float auto_stop_position_cm, auto_observed_coast_cm;
    float auto_move_start_cm, auto_move_end_cm, auto_home_spread_cm;
    uint32_t auto_move_id, auto_motor_on_ms, auto_last_home_c2_on_ms;
    uint8_t auto_reverse_c2_ready;
    uint32_t auto_planned_motor_on_ms;
    uint8_t auto_planned_duty_pct;
    uint32_t auto_planned_on_limit_ms;
    /* Timed routes from the current position (0 = unavailable, see auto_route_block). */
    uint8_t auto_position_tracked, auto_gp18_return_pending, auto_gp18_returning;
    const char *auto_position_label;
    uint32_t auto_route_plan_ms[4];
    int32_t auto_route_adj_ms[4];       /* signed route corrections */
    int8_t auto_route_dir[4];
    const char *auto_route_block[4];
    const char *auto_gp18_trip_label, *auto_gp18_return_state;
    uint32_t auto_gp18_trip_tau_ms, auto_gp18_return_on_ms, auto_gp18_past_c3_ms;
    /* LEFT RETREAT (limit seek) plan from the current position (0 = see auto_seek_block). */
    uint32_t auto_seek_plan_ms;
    const char *auto_seek_block;
    uint8_t auto_limit_seeking;
    /* Player game (web PLAY tab): Pico-owned per-column drop counts. */
    uint8_t auto_game_active, auto_game_counts[3];
    const char *auto_game_state, *auto_game_reason;
    uint32_t auto_game_seq, auto_game_home_in_ms;
    uint32_t auto_planned_cruise_ms, auto_planned_approach_ms,
             auto_planned_ramp_ms;
    int32_t auto_planned_adjustment_ms;
    float auto_estimated_cm, auto_planned_coast_cm, auto_planned_travel_cm;
    uint8_t auto_use_approach_profile;
    ar_speed_cal_t auto_speed_cal[2][2];
    uint8_t auto_calibration_armed, auto_calibration_saved;
    const char *auto_calibration_reason;
    uint8_t auto_max_actual_pwm, auto_dir_level, auto_terminal_phase, auto_home_samples, auto_home_inliers;
    const char *auto_terminal_reason;
    const char *auto_reason;
    uint32_t auto_result_seq;
    uint8_t jog_phase, jog_requested_duty, jog_actual_duty;
    int8_t jog_dir_level;
    float jog_start_cm, jog_end_cm, jog_delta_cm;
    float jog_pwm_off_cm;
    uint8_t jog_settle_samples;
    float jog_settle_spread_cm;
    uint32_t jog_motor_on_ms;
    const char *jog_reason;
    uint32_t jog_result_seq;
} motor_status_t;

/* Reset-servo snapshot (Actuators -> xQueueOverwrite into qRservoStatus, len 1). RAM trims only, never in flash. */
typedef struct {
    uint32_t seq;                     /* +1 per command answer / test end (Diagnostics prints on change) */
    uint8_t  last_cmd, last_result;   /* rsv_cmd_kind_t / rsv_result_t */
    uint16_t last_us;                 /* argument of the last closed/open command */
    uint16_t closed_us, open_us;      /* live RESET gate trims (start at RESET_SERVO_CLOSED/OPEN_US) */
    uint16_t gp14_us;                 /* 0 when GP14 PWM OFF */
    uint8_t reset_pwm_active;         /* GP14 mux is PWM, versus driven SIO LOW */
    uint8_t reset_holding_closed;     /* GP14 held at exactly CLOSED, no test/calibration running */
    uint8_t  phase, gate_pos;         /* rsv_phase_t / gate_pos_t of the RESET gate (travel estimate) */
    uint8_t  last_gate, drop_cal_active, reset_cal_active, drop_ready, reset_ready;
    uint8_t  drop_marked_closed, drop_marked_open, reset_marked_closed, reset_marked_open;
    uint16_t gp15_us, drop_closed_us, drop_open_us;
    uint16_t drop_draft_closed_us, drop_draft_open_us, reset_draft_closed_us, reset_draft_open_us;
    uint8_t demo_active, demo_column, demo_aligned, demo_stable, demo_running;
    uint8_t demo_counts[3];
    uint8_t demo_last_cmd, demo_last_ok;
    const char *demo_reason;
    uint32_t demo_seq;
    uint8_t reset_test_phase, reset_test_ready, reset_test_verified;
    uint8_t reset_test_last_cmd, reset_test_last_ok;
    const char *reset_test_reason;
    uint32_t reset_test_seq;
    uint8_t demo_witness_status, demo_drop_phase;
    uint32_t auto_drop_seq;
    uint8_t auto_drop_ok, auto_drop_column, auto_drop_running;
    const char *auto_drop_reason;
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
    LOG_FAULT, LOG_TONE_SIM, LOG_CMD_REFUSED, LOG_QFULL, LOG_FLASH, LOG_WIFI_CFG,
    LOG_WIFI_IP, LOG_WIFI_ATTEMPT
};

#endif /* RTOS_APP_H */
