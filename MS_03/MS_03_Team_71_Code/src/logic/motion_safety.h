/*
 * motion_safety.h - MotorSafetyMotion state machine (PURE LOGIC, host-tested).
 * Called every 5 ms by the motor task with raw limit levels, the latest sonar sample, gate status,
 * the STOP notification and at most one command. Returns the motor output (dir + duty), fault bits
 * to latch and events for the Supervisor. No hardware, no RTOS, no printf.
 *
 * States (docs/RTOS_ARCHITECTURE.md, "Motor safety state machine"):
 *   CAL_REQUIRED  calibration constants not measured (TEAM71_CALIBRATION_MEASURED=0): every move refused
 *   HOMING        waiting for N fresh plausible sonar samples = absolute position established
 *   IDLE          homed, PWM 0
 *   ACCELERATE    ramping duty toward cruise
 *   CRUISE        constant cruise duty
 *   DECEL_ALIGN   approach duty near the target; PWM cut inside the stop band or on overshoot
 *   STOPPING      PWM 0, settle time
 *   VERIFY        PWM 0, needs MOTION_ALIGN_SAMPLES consecutive FRESH in-tolerance samples
 *   DEADTIME      PWM 0 for MOTOR_REVERSE_DEADTIME_MS before any direction change
 *   BACKOFF       (home-return only) moving away from a just-pressed limit, bounded release time
 *   FAULT_LATCHED PWM 0 until an explicit, safety-checked CLEAR_FAULT command
 *   CALIBRATING   PWM 0 here; the motor task runs cal_ctl (calibration mode, cal_ctl.h) instead. Game
 *                 commands are refused; both-limits and external faults still latch FAULT_LATCHED.
 * Calibration values come from ms_cal_t (calib.h): a validated flash record, or the compile-time
 * fallback in tuning.h when TEAM71_CALIBRATION_MEASURED=1. Without either: CAL_REQUIRED.
 *
 * Limit rules: activation INTO the travel direction stops on the SAME tick (raw level, no debounce).
 * Release is conditioned (LIMIT_RELEASE_STABLE_MS continuously LOW) and only matters when moving
 * AWAY from a pressed switch, with an independent bound LIMIT_RELEASE_MAX_MS. Both limits active,
 * a wrong-end activation, or a switch that does not release in time -> latched fault.
 * Stall: while in a moving state the fresh sonar position must change by >= STALL_MIN_PROGRESS_CM within
 * every STALL_WINDOW_MS, else FAULT_STALL latches (independent of, and earlier than, the move timeout).
 * Compiled ONLY in the SERVO_CR build: the default MD10C build never raises FAULT_STALL (test_motion_safety).
 */
#ifndef MOTION_SAFETY_H
#define MOTION_SAFETY_H

#include <stdbool.h>
#include <stdint.h>
#include "rtos_msgs.h"
#include "calib.h"

typedef enum {
    MS_CAL_REQUIRED = 0, MS_HOMING, MS_IDLE, MS_ACCELERATE, MS_CRUISE, MS_DECEL_ALIGN,
    MS_STOPPING, MS_VERIFY, MS_DEADTIME, MS_BACKOFF, MS_FAULT_LATCHED, MS_CALIBRATING, MS_STATE_COUNT
} ms_state_t;

typedef enum {
    MS_REFUSE_NONE = 0, MS_REFUSE_NOT_CALIBRATED, MS_REFUSE_NOT_HOMED, MS_REFUSE_FAULT,
    MS_REFUSE_BUSY, MS_REFUSE_GATES_OPEN, MS_REFUSE_SONAR, MS_REFUSE_INTO_LIMIT,
    MS_REFUSE_BAD_COLUMN, MS_REFUSE_CLEAR_UNSAFE, MS_REFUSE_CALIBRATING,
    MS_REFUSE_WITNESS_REQUIRED, MS_REFUSE_WITNESS_RANGE, MS_REFUSE_SIGN_REQUIRED,
    MS_REFUSE_NO_NEW_SONAR, MS_REFUSE_REFERENCE_REQUIRED, MS_REFUSE_MARK_RANGE,
    MS_REFUSE_MARK_ORDER, MS_REFUSE_UNSAFE, MS_REFUSE_UNSTABLE,
    MS_REFUSE_UNRELIABLE_TARGET, MS_REFUSE_CONFIG_MISMATCH
} ms_refuse_t;
const char *ms_refuse_name(uint8_t code);

typedef struct {
    uint32_t now_ms;
    bool     raw_left, raw_right;      /* true = HIGH = pressed / open / disconnected */
    bool     sonar_present;            /* at least one sample was published */
    bool     sonar_valid;
    uint8_t  sonar_status;             /* us_status_t */
    float    sonar_cm;                 /* filtered HC-SR04 distance */
    float    sonar_raw_cm;             /* latest unfiltered echo-derived distance */
    uint32_t sonar_seq;
    uint32_t sonar_age_ms;
    bool     gates_closed;             /* STATUS_GATES_CLOSED from the Actuators task */
    bool     stop_now;                 /* STOP notification (bypasses the command queue) */
    uint32_t ext_faults;               /* bits currently set in egFaults (any source) */
    bool     has_cmd;
    motion_cmd_t cmd;
} ms_inputs_t;

#define MS_MAX_EVT 4
typedef struct {
    int8_t   dir;                      /* -1 LEFT, 0 none, +1 RIGHT */
    int8_t   dir_level;                /* GP17 level for dir (from calibration), -1 = motor off */
    uint8_t  duty;                     /* percent, 0 = off */
    uint32_t new_faults;               /* bits to SET in egFaults now */
    bool     clear_faults;             /* explicit recovery approved: clear egFaults */
    char     stop_cause;               /* 'L'/'R' if this tick stopped because of a limit, else 0 */
    uint8_t  n_evt;
    motion_evt_t evt[MS_MAX_EVT];
} ms_outputs_t;

typedef struct {
    ms_state_t st;
    uint32_t   since_ms;
    bool       calibrated;             /* == cal.valid (kept for status) */
    ms_cal_t   cal;
    /* position */
    float      x;
    bool       x_valid;
    uint32_t   last_seq;
    uint32_t   last_new_ms;            /* time of the last new VALID sample */
    uint8_t    homing_good;
    bool       homed;                  /* absolute position established since last (re)boot/clear */
    /* move */
    uint8_t    target_col;             /* 0 = home move */
    float      target_x;
    bool       moving_home;
    bool       have_target;
    int8_t     dir, pending_dir;
    uint8_t    duty;
    uint32_t   move_start_ms;
    uint32_t   stop_ms;                /* when PWM last went to 0 after motion */
    int8_t     last_dir;               /* direction of the last motion (for dead-time) */
    uint8_t    align_count, corrections;
    uint8_t    aligned_col;            /* 0 = not aligned */
    /* limits */
    bool       cond_left, cond_right;
    uint32_t   left_low_since, right_low_since;
    bool       prev_raw_left, prev_raw_right;
    uint32_t   left_raw_triggers, right_raw_triggers;
    char       departing;              /* 'L'/'R': moving away from this pressed switch */
    uint32_t   depart_start_ms;
    char       backoff_from;           /* home-return: the switch we hit */
    /* stall / no-progress (FAULT_STALL): reference re-armed on every entry into a moving state */
    bool       stall_armed;
    float      stall_ref_x;
    uint32_t   stall_ref_ms;
    /* faults */
    uint32_t   faults;
    uint32_t   motor_on_ms;           /* safety watchdog only, never used as position */
    uint32_t   motor_last_ms;
    uint32_t   verify_last_seq;
    float      raw_cm, filtered_cm;
    float      witness_cm;
    uint32_t   witness_seq;
    bool       witness_valid;
    bool       reference_requested;
    uint8_t    marks_mask;             /* manually surveyed C1/C2/C3 in this boot */
    bool       survey_matches_nominals; /* marks agree with persisted ABSOLUTE targets; not proof of accuracy */
    uint8_t    mark_requested;         /* 0=none, otherwise column being measured */
    float      home_sum_cm, home_min_cm, home_max_cm;
    bool       estimated;             /* sonar-based position has measurement uncertainty */
    bool       home_estimated;        /* HOME from sonar; no HOME-end switch */
} motion_safety_t;

void ms_init(motion_safety_t *m, uint32_t now_ms, bool calibrated);   /* calibrated = compile-time fallback */
void ms_init_cal(motion_safety_t *m, uint32_t now_ms, const ms_cal_t *cal);
/* New calibration (after 'cal save' / 'cal clear'). Only when not moving; position must be re-homed. */
bool ms_set_cal(motion_safety_t *m, uint32_t now_ms, const ms_cal_t *cal);
/* Calibration mode entry/exit. Entry only from IDLE / HOMING / CAL_REQUIRED with no fault. */
bool ms_enter_calibrating(motion_safety_t *m, uint32_t now_ms);
void ms_exit_calibrating(motion_safety_t *m, uint32_t now_ms);
bool ms_can_enter_calibrating(const motion_safety_t *m);
void ms_step(motion_safety_t *m, const ms_inputs_t *in, ms_outputs_t *out);

float ms_column_target_cm(int column);          /* COMPILE-TIME fallback x of column 1..3, NaN otherwise */
float ms_raw_to_x(float raw_cm);                /* compile-time fallback conversion */
float ms_target_x(const motion_safety_t *m, int column);   /* 0 = home, 1..3 from m->cal; NaN if invalid */
bool  ms_is_moving_state(ms_state_t s);
const char *ms_state_name(ms_state_t s);

#endif /* MOTION_SAFETY_H */
