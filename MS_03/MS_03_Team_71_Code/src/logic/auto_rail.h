#ifndef AUTO_RAIL_H
#define AUTO_RAIL_H
#include <stdbool.h>
#include <stdint.h>

typedef enum { AR_IDLE, AR_ARMED, AR_DEADTIME, AR_MOVING, AR_APPROACHING, AR_STOPPING,
               AR_VERIFY, AR_ARRIVED, AR_SENSOR_PAUSE, AR_PAUSE, AR_REFUSED, AR_FAULT, AR_STOPPED,
               AR_HOME_CHECK, AR_DROP_WAIT, AR_TIMED_DEADTIME, AR_TIMED_MOVING,
               AR_TIMED_DONE } ar_phase_t;
typedef enum { AR_CMD_NONE, AR_CMD_ARM, AR_CMD_C1, AR_CMD_C2, AR_CMD_C3,
               AR_CMD_SEQUENCE, AR_CMD_STOP, AR_CMD_HOME_REF, AR_CMD_HOME,
               AR_CMD_FULL_SEQUENCE, AR_CMD_RETREAT, AR_CMD_SUB_C1, AR_CMD_SUB_C2,
               AR_CMD_SUB_C3, AR_CMD_SUB_SEQUENCE, AR_CMD_SUB_FULL,
               AR_CMD_CAL_APPROACH, AR_CMD_CAL_CRUISE, AR_CMD_CAL_GUIDE,
               AR_CMD_MANUAL_HOME, AR_CMD_MANUAL_C1, AR_CMD_MANUAL_C2,
               AR_CMD_MANUAL_C3, AR_CMD_REVERSE_C2, AR_CMD_LIMIT_SEEK,
               AR_CMD_GAME_START, AR_CMD_GAME_DROP, AR_CMD_GAME_END } ar_cmd_t;
typedef struct { bool valid; uint8_t duty_pct; float cm_per_s, coast_cm; uint32_t source_jog_seq; } ar_speed_cal_t;
typedef struct {
    uint32_t now_ms, sonar_seq, sonar_age_ms;
    float sonar_cm;
    bool sonar_valid, gp18_high, home_high, home_installed, link_up;
    bool direction_verified, end_verified, targets_verified, near_verified, coast_verified;
    bool actuator_safe, other_motor_idle, external_fault, recovery_fault_only;
    uint32_t drop_seq;
    bool drop_ok;
    uint8_t bench_counts[3];
    uint32_t jog_result_seq, jog_motor_on_ms, jog_settle_ms;
    uint8_t jog_phase, jog_duty_pct, jog_max_actual_duty;
    const char *jog_reason;
    int8_t jog_dir_level;
    float jog_start_cm, jog_end_cm, jog_pwm_off_cm;
    uint8_t jog_settle_samples;
    float jog_settle_spread_cm;
    ar_cmd_t cmd;
} ar_input_t;
typedef struct { uint8_t duty; int8_t dir_level; bool fault, drop_request, drop_cancel, game_drop; uint8_t drop_column; } ar_output_t;
#define AR_POS_BETWEEN 4u /* manual_reference_column: tracked position lies between columns */
/* One timed route from the current (operator-confirmed or tracked) position. */
typedef struct { uint32_t total_ms; int32_t adjustment_ms; uint32_t on_limit_ms, wall_ms; uint8_t dir_level, duty_pct; } ar_timed_plan_t;
typedef struct {
    ar_phase_t phase;
    uint8_t column, sequence_step, sequence_kind, verify_count, corrections, home_samples, home_inliers, sensor_recovery_count, wrong_way_count;
    bool home_witnessed, manual_home_confirmed, manual_reference_valid, timed_only,
         retreating, subsystem_mode, drop_pending, left_only;
    uint8_t manual_reference_column;   /* 0..3, or AR_POS_BETWEEN with pos_tau_ms */
    bool position_tracked;             /* position came from a completed timed run, not the operator */
    uint32_t pos_tau_ms;               /* LEFT-time coordinate (ms from HOME) when between columns */
    bool move_tracked, prev_gp18_high;
    uint32_t move_start_tau_ms, move_start_rho_ms;
    /* GP18 automatic return (see tuning.h AUTO_RAIL_GP18_*) */
    bool gp18_return_pending, gp18_need_release, gp18_released, gp18_returning, gp18_seen_low,
         limit_seeking;                /* LEFT RETREAT: LEFT run that must end on GP18 */
    uint8_t seek_from_column;          /* LEFT RETREAT start: 0..3, or AR_POS_BETWEEN */
    uint32_t gp18_past_c3_ms;          /* estimated motor-on time past C3 at the last trip */
    uint32_t gp18_trip_ms, gp18_release_ms, gp18_trip_tau_ms, gp18_return_on_ms;
    /* Player game (web PLAY tab): the Pico owns the per-column drop counts. */
    bool game_active, game_drop, game_home_pending, game_homing;
    uint8_t game_counts[3];
    uint32_t game_home_at_ms;
    const char *game_state, *game_reason;
    uint32_t game_seq;                 /* +1 on every game command answer / drop result */
    const char *gp18_trip_label, *gp18_return_state;
    float home_ref_cm, target_cm, tolerance_cm, start_cm, progress_cm, verify_min_cm, verify_max_cm;
    float move_start_cm, home_spread_cm;
    float stop_position_cm, observed_coast_cm, move_end_cm;
    uint32_t last_seq, last_valid_ms, started_ms, phase_ms, stop_ms, progress_ms,
             arm_ms, manual_reference_ms, drop_baseline_seq;
    uint8_t last_dir_level;
    uint8_t planned_dir_level;
    uint8_t commanded_duty;
    uint8_t move_max_actual_duty, move_previous_actual_duty, terminal_phase;
    uint32_t move_id, move_motor_on_ms, move_last_pwm_tick_ms;
    uint32_t last_home_c2_on_ms;
    bool reverse_c2_ready;
    uint32_t planned_motor_on_ms;
    uint8_t planned_duty_pct;          /* timed runs: duty commanded for this plan */
    uint32_t planned_on_limit_ms, planned_wall_ms; /* timed runs: route watchdogs */
    uint32_t planned_cruise_ms, planned_approach_ms, planned_ramp_ms;
    int32_t planned_adjustment_ms;     /* signed: a route correction may shorten */
    float estimated_cm, planned_coast_cm, planned_travel_cm;
    bool use_approach_profile;
    ar_speed_cal_t speed_cal[2][2]; /* [GP17 level][0 approach, 1 cruise] */
    bool calibration_armed, calibration_saved;
    uint32_t calibration_seen_jog_seq, calibration_source_seq;
    const char *calibration_reason;
    const char *terminal_reason;
    uint32_t result_seq;
    const char *reason;
} auto_rail_t;
void auto_rail_init(auto_rail_t *r);
void auto_rail_step(auto_rail_t *r, const ar_input_t *in, ar_output_t *out);
void auto_rail_abort(auto_rail_t *r, const char *reason);
const char *auto_rail_phase_name(ar_phase_t phase);
float auto_rail_tolerance(uint8_t column);
bool auto_rail_busy(ar_phase_t phase);
/* Operator STOP always applies. A game-FSM fault stop applies only while the rail is
 * driving; it must not cancel a GP18 automatic return that waits with PWM off. */
bool auto_rail_stop_applies(bool operator_stop, bool fsm_fault_stop, ar_phase_t phase);
const char *auto_rail_cal_save_block(ar_phase_t phase, bool motor_quiet,
                                    bool jog_settled, bool bench_quiet,
                                    bool gp18_high, bool fault, bool actuator_motion);
void auto_rail_record_output(auto_rail_t *r, uint32_t now_ms, uint8_t actual_pwm);
/* NULL when target c (0 HOME..3) can be run from the current position; else the refusal. */
const char *auto_rail_timed_plan(const auto_rail_t *r, uint8_t c, ar_timed_plan_t *p);
const char *auto_rail_position_label(const auto_rail_t *r);
/* LEFT RETREAT plan (LEFT to C3 + search allowance); NULL when it can run. */
const char *auto_rail_limit_seek_plan(const auto_rail_t *r, ar_timed_plan_t *p);
#endif
