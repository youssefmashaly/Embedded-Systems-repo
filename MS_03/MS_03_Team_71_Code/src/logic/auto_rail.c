#include "auto_rail.h"
#include "tuning.h"
#include "rtos_config.h"
#include <math.h>
#include <string.h>

_Static_assert(AUTO_RAIL_GP18_RETURN_DELAY_MS > MOTOR_REVERSE_DEADTIME_MS,
               "GP18 return pause must exceed the reversal dead time");

float auto_rail_tolerance(uint8_t c)
{
    return c == 1 ? MOTOR_SONAR_C1_TOLERANCE_CM :
           c == 2 ? MOTOR_SONAR_C2_TOLERANCE_CM :
           c == 3 ? MOTOR_SONAR_C3_TOLERANCE_CM : MOTOR_SONAR_HOME_TOLERANCE_CM;
}
static float target(uint8_t c)
{ return c == 0 ? HOME_SONAR_CM : c == 1 ? COLUMN1_SONAR_CM : c == 2 ? COLUMN2_SONAR_CM : COLUMN3_SONAR_CM; }
bool auto_rail_busy(ar_phase_t p)
{ return p == AR_DEADTIME || p == AR_MOVING || p == AR_APPROACHING ||
         p == AR_STOPPING || p == AR_VERIFY || p == AR_SENSOR_PAUSE ||
         p == AR_PAUSE || p == AR_DROP_WAIT || p == AR_TIMED_DEADTIME ||
         p == AR_TIMED_MOVING; }
bool auto_rail_stop_applies(bool operator_stop, bool fsm_fault_stop, ar_phase_t phase)
{ return operator_stop || (fsm_fault_stop && auto_rail_busy(phase)); }
const char *auto_rail_cal_save_block(ar_phase_t phase, bool motor_quiet,
                                    bool jog_settled, bool bench_quiet,
                                    bool gp18_high, bool fault, bool actuator_motion)
{
    if (auto_rail_busy(phase) || phase == AR_ARMED || phase == AR_HOME_CHECK)
        return "CAL_SAVE_RAIL_SESSION_ACTIVE";
    if (phase == AR_FAULT || fault) return "CAL_SAVE_FAULT_LATCHED";
    if (!motor_quiet) return "CAL_SAVE_MOTOR_OUTPUT_NOT_OFF";
    if (!jog_settled) return "CAL_SAVE_WAIT_FOR_JOG_SETTLE";
    if (!bench_quiet) return "CAL_SAVE_BENCH_ARMED_OR_RUNNING";
    if (gp18_high) return "CAL_SAVE_GP18_HIGH_OR_DISCONNECTED";
    if (actuator_motion) return "CAL_SAVE_ACTUATOR_CYCLE_ACTIVE";
    return NULL; /* AR_IDLE/STOPPED/REFUSED/ARRIVED may hold a valid record. */
}
static bool echo_ok(const ar_input_t *in)
{ return in->sonar_valid && in->sonar_age_ms <= SONAR_STALE_MS &&
         isfinite(in->sonar_cm) && in->sonar_cm >= US_MIN_CM &&
         in->sonar_cm <= MANUAL_DEMO_C3_MAX_CM; }
static bool home_candidate_ok(const ar_input_t *in)
{ return in->sonar_valid && in->sonar_age_ms <= SONAR_STALE_MS &&
         isfinite(in->sonar_cm) && in->sonar_cm >= AUTO_RAIL_HOME_WITNESS_MIN_CM &&
         in->sonar_cm <= AUTO_RAIL_HOME_WITNESS_MAX_CM; }
static uint32_t move_on_limit_ms(const auto_rail_t *r)
{ return r->left_only ? AUTO_RAIL_SUPERVISED_LEFT_MAX_ON_MS : MOTOR_MAX_ON_MS; }
static uint32_t move_wall_limit_ms(const auto_rail_t *r)
{ return r->left_only ? AUTO_RAIL_SUPERVISED_LEFT_MOVE_TIMEOUT_MS : MOTION_MOVE_TIMEOUT_MS; }
static void result(auto_rail_t *r, ar_phase_t phase, const char *why)
{
    if (r->move_id && auto_rail_busy(r->phase) &&
        (phase == AR_FAULT || phase == AR_STOPPED || phase == AR_ARRIVED ||
         phase == AR_REFUSED || phase == AR_TIMED_DONE)) {
        r->terminal_phase = (uint8_t)phase;
        r->terminal_reason = why;
    }
    if ((phase == AR_FAULT || phase == AR_STOPPED) && auto_rail_busy(r->phase)) {
        /* An interrupted run leaves the carriage somewhere unknown: never reuse
         * the old reference (GP18 trips are estimated before this point). */
        r->manual_reference_valid = r->manual_home_confirmed = false;
        r->move_tracked = r->gp18_returning = r->limit_seeking = false;
    }
    if (phase == AR_FAULT || phase == AR_STOPPED) {
        r->game_drop = false;
        if (r->game_active || r->game_home_pending) {
            r->game_active = r->game_home_pending = r->game_homing = false;
            r->game_state = phase == AR_FAULT ? "ABORTED_FAULT" : "ABORTED_STOPPED";
        }
    }
    r->phase = phase; r->reason = why; r->result_seq++;
}
/* The tracked position never expires during a player game (only the game moves). */
static bool lease_ok(const auto_rail_t *r, const ar_input_t *in)
{ return r->game_active || in->now_ms - r->manual_reference_ms <= AUTO_RAIL_MANUAL_REFERENCE_LEASE_MS; }
static void game_note(auto_rail_t *r, const char *why) { r->game_reason = why; r->game_seq++; }
static unsigned game_total(const auto_rail_t *r)
{ return (unsigned)r->game_counts[0] + r->game_counts[1] + r->game_counts[2]; }
static void halt(auto_rail_t *r, const ar_input_t *in, ar_phase_t phase, const char *why)
{
    if (r->phase == AR_MOVING || r->phase == AR_APPROACHING ||
        r->phase == AR_TIMED_MOVING) r->stop_ms = in->now_ms;
    if (r->move_id && echo_ok(in)) r->move_end_cm = in->sonar_cm;
    result(r, phase, why);
}
/* A release is the normal end of a hold-to-jog run. Only the settled, measured
 * record is eligible; a short/opposite/noisy displacement never becomes speed. */
static const char *capture_jog(auto_rail_t *r, const ar_input_t *in, int requested_role)
{
    if (auto_rail_busy(r->phase) || !in->other_motor_idle || !in->actuator_safe ||
        in->gp18_high || in->external_fault || !echo_ok(in)) return "CAL_SAFETY_OR_SONAR_NOT_READY";
    if (in->jog_phase != 3u || in->jog_result_seq == 0u) return "CAL_WAIT_FOR_SETTLED_JOG";
    if (in->jog_result_seq == r->calibration_source_seq) return "CAL_JOG_ALREADY_CAPTURED";
    if (in->jog_dir_level < 0 || in->jog_dir_level > 1) return "CAL_JOG_DIRECTION_UNKNOWN";
    if (in->jog_motor_on_ms < AUTO_RAIL_CAL_MIN_ON_MS) return "CAL_MOTOR_ON_TOO_SHORT";
    if (in->jog_motor_on_ms > JOG_MAX_ON_MS) return "CAL_JOG_EXCEEDED_ON_LIMIT";
    if (in->jog_settle_samples < 3u) return "CAL_NEEDS_THREE_FRESH_SETTLED_ECHOES";
    if (!isfinite(in->jog_settle_spread_cm) ||
        in->jog_settle_spread_cm > AUTO_RAIL_CAL_SETTLE_SPREAD_CM)
        return "CAL_SETTLED_SONAR_UNSTABLE";
    if (in->now_ms - in->jog_settle_ms > AUTO_RAIL_CAL_CAPTURE_WINDOW_MS)
        return "CAL_SETTLED_RECORD_EXPIRED";
    if (!isfinite(in->jog_start_cm) || !isfinite(in->jog_end_cm) ||
        !isfinite(in->jog_pwm_off_cm) ||
        in->jog_start_cm < JOG_TRAVEL_MIN_CM || in->jog_start_cm > JOG_TRAVEL_MAX_CM ||
        in->jog_end_cm < JOG_TRAVEL_MIN_CM || in->jog_end_cm > JOG_TRAVEL_MAX_CM)
        return "CAL_ECHO_OUTSIDE_PROTECTED_INTERIOR";
    if (in->jog_duty_pct < JOG_DUTY_MIN_PCT || in->jog_duty_pct > JOG_DUTY_MAX_PCT ||
        in->jog_max_actual_duty != in->jog_duty_pct)
        return "CAL_REQUESTED_DUTY_NOT_REACHED";
    int sign = in->jog_dir_level == MOTOR_DIR_LEVEL_SONAR_INCREASE ? 1 : -1;
    float driven = (in->jog_pwm_off_cm - in->jog_start_cm) * sign;
    float total = (in->jog_end_cm - in->jog_start_cm) * sign;
    if (driven <= -AUTO_RAIL_CAL_MIN_TRAVEL_CM || total <= -AUTO_RAIL_CAL_MIN_TRAVEL_CM)
        return "CAL_OPPOSITE_SONAR_DIRECTION";
    if (driven + 0.0001f < AUTO_RAIL_CAL_MIN_TRAVEL_CM ||
        total + 0.0001f < AUTO_RAIL_CAL_MIN_TRAVEL_CM)
        return "CAL_TRAVEL_BELOW_SONAR_NOISE_FLOOR";
    float speed = driven * 1000.0f / (float)in->jog_motor_on_ms;
    float coast = (in->jog_end_cm - in->jog_pwm_off_cm) * sign;
    if (speed < AUTO_RAIL_CAL_MIN_SPEED_CM_S || speed > AUTO_RAIL_CAL_MAX_SPEED_CM_S)
        return "CAL_EFFECTIVE_SPEED_OUT_OF_BOUNDS";
    if (coast < -AUTO_RAIL_CAL_MAX_COAST_CM || coast > AUTO_RAIL_CAL_MAX_COAST_CM)
        return "CAL_COAST_OR_SETTLED_ECHO_INCONSISTENT";
    unsigned level = (unsigned)in->jog_dir_level;
    ar_speed_cal_t *slow = &r->speed_cal[level][0], *fast = &r->speed_cal[level][1];
    unsigned role = requested_role < 0 ? (!fast->valid || in->jog_duty_pct >= fast->duty_pct ? 1u : 0u) :
                    (unsigned)requested_role;
    if (role == 0u && fast->valid && in->jog_duty_pct >= fast->duty_pct)
        return "CAL_APPROACH_DUTY_MUST_BE_BELOW_CRUISE";
    if (role == 1u && slow->valid && in->jog_duty_pct <= slow->duty_pct)
        return "CAL_CRUISE_DUTY_MUST_EXCEED_APPROACH";
    ar_speed_cal_t *record = &r->speed_cal[level][role];
    *record = (ar_speed_cal_t){true, in->jog_duty_pct, speed, fmaxf(0.0f, coast), in->jog_result_seq};
    r->calibration_source_seq = in->jog_result_seq;
    r->calibration_saved = false;
    return role ? "CRUISE_SPEED_CAPTURED_FROM_SETTLED_JOG" :
                  "APPROACH_SPEED_CAPTURED_FROM_SETTLED_JOG";
}
void auto_rail_record_output(auto_rail_t *r, uint32_t now_ms, uint8_t actual_pwm)
{
    if (!r->move_id) return;
    if (r->move_previous_actual_duty && now_ms >= r->move_last_pwm_tick_ms) {
        uint32_t dt = now_ms - r->move_last_pwm_tick_ms;
        r->move_motor_on_ms += now_ms - r->move_last_pwm_tick_ms;
        uint8_t level = r->last_dir_level;
        if (level <= 1u) {
            const ar_speed_cal_t *slow = &r->speed_cal[level][0];
            const ar_speed_cal_t *fast = &r->speed_cal[level][1];
            float speed = r->move_previous_actual_duty >= fast->duty_pct ||
                          !r->use_approach_profile ?
                          fast->cm_per_s : slow->cm_per_s;
            r->estimated_cm += (level == MOTOR_DIR_LEVEL_SONAR_INCREASE ? 1.0f : -1.0f) *
                               speed * ((float)dt / 1000.0f);
        }
    }
    if (actual_pwm > r->move_max_actual_duty) r->move_max_actual_duty = actual_pwm;
    r->move_previous_actual_duty = actual_pwm;
    r->move_last_pwm_tick_ms = now_ms;
    if (r->reverse_c2_ready && r->phase == AR_TIMED_DONE)
        r->last_home_c2_on_ms = r->move_motor_on_ms;
}
static void begin(auto_rail_t *r, const ar_input_t *in, uint8_t c)
{
    r->column = c; r->target_cm = c == 0 ? r->home_ref_cm : target(c);
    r->tolerance_cm = auto_rail_tolerance(c);
    r->start_cm = in->sonar_cm; r->progress_cm = in->sonar_cm;
    r->move_start_cm = r->move_end_cm = in->sonar_cm;
    r->estimated_cm = in->sonar_cm;
    r->move_id++; r->move_motor_on_ms = 0; r->move_last_pwm_tick_ms = in->now_ms;
    r->move_previous_actual_duty = r->move_max_actual_duty = 0;
    r->terminal_reason = NULL; r->terminal_phase = (uint8_t)AR_IDLE;
    r->progress_ms = r->started_ms = r->phase_ms = in->now_ms;
    r->verify_count = 0; r->corrections = 0; r->wrong_way_count = 0;
    r->last_seq = in->sonar_seq;
    r->commanded_duty = 0;
    r->observed_coast_cm = 0.0f;
    r->planned_travel_cm = fabsf(r->target_cm - in->sonar_cm);
    r->planned_dir_level = r->target_cm >= in->sonar_cm ?
        MOTOR_DIR_LEVEL_SONAR_INCREASE : !MOTOR_DIR_LEVEL_SONAR_INCREASE;
    r->planned_cruise_ms = r->planned_approach_ms = r->planned_ramp_ms =
        r->planned_adjustment_ms = 0;
    r->planned_motor_on_ms = 0;
    r->planned_duty_pct = 0; /* sonar mode selects duty per phase */
    r->planned_on_limit_ms = move_on_limit_ms(r);
    r->planned_wall_ms = move_wall_limit_ms(r);
    r->use_approach_profile = false;
    if (fabsf(r->target_cm - in->sonar_cm) <= r->tolerance_cm) {
        r->phase = AR_STOPPING; r->stop_position_cm = in->sonar_cm;
    }
    else {
        uint8_t desired = r->target_cm > in->sonar_cm ? MOTOR_DIR_LEVEL_SONAR_INCREASE : !MOTOR_DIR_LEVEL_SONAR_INCREASE;
        r->phase = r->last_dir_level <= 1 && desired != r->last_dir_level &&
                   in->now_ms - r->stop_ms < MOTOR_REVERSE_DEADTIME_MS ? AR_DEADTIME : AR_MOVING;
    }
    if (r->phase != AR_STOPPING) {
        uint8_t level = r->target_cm > in->sonar_cm ? MOTOR_DIR_LEVEL_SONAR_INCREASE : !MOTOR_DIR_LEVEL_SONAR_INCREASE;
        const ar_speed_cal_t *slow = &r->speed_cal[level][0];
        const ar_speed_cal_t *fast = &r->speed_cal[level][1];
        if (!fast->valid || fast->cm_per_s <= 0.0f ||
            (slow->valid && (slow->duty_pct >= fast->duty_pct || slow->cm_per_s <= 0.0f))) {
            r->sequence_kind = r->sequence_step = 0;
            result(r, AR_REFUSED, "MEASURED_DIRECTION_SPEED_CALIBRATION_REQUIRED"); return;
        }
        float travel = r->planned_travel_cm;
        float approach = fminf(travel, MOTION_APPROACH_CM);
        const ar_speed_cal_t *near = slow->valid ? slow : fast;
        r->use_approach_profile = slow->valid;
        r->planned_coast_cm = near->coast_cm;
        r->planned_cruise_ms = (uint32_t)ceilf(1000.0f *
            (slow->valid ? travel - approach : fmaxf(0.0f, travel - near->coast_cm)) / fast->cm_per_s);
        r->planned_approach_ms = slow->valid ? (uint32_t)ceilf(1000.0f *
            fmaxf(0.0f, approach - near->coast_cm) / near->cm_per_s) : 0u;
        /* The output ramps one PWM percentage point per motor-task tick. Count
         * the entire ramp as reserve; actual sonar may stop the move earlier. */
        uint32_t duty_down = slow->valid ?
            (uint32_t)fast->duty_pct - (uint32_t)slow->duty_pct : 0u;
        r->planned_ramp_ms = PERIOD_MOTOR_MS * ((uint32_t)fast->duty_pct + duty_down);
        r->planned_motor_on_ms = r->planned_cruise_ms + r->planned_approach_ms + r->planned_ramp_ms;
        if (r->left_only && slow->valid && r->planned_motor_on_ms > move_on_limit_ms(r)) {
            /* A very slow saved approach profile cannot force an otherwise
             * feasible supervised C1/C2 move to fail. Use the physically
             * measured cruise duty throughout, with its own measured coast. */
            r->use_approach_profile = false;
            r->planned_coast_cm = fast->coast_cm;
            r->planned_cruise_ms = (uint32_t)ceilf(1000.0f *
                fmaxf(0.0f, travel - fast->coast_cm) / fast->cm_per_s);
            r->planned_approach_ms = 0;
            r->planned_ramp_ms = PERIOD_MOTOR_MS * fast->duty_pct;
            r->planned_motor_on_ms = r->planned_cruise_ms + r->planned_ramp_ms;
        }
        if (r->planned_motor_on_ms == 0u || r->planned_motor_on_ms > move_on_limit_ms(r)) {
            r->sequence_kind = r->sequence_step = 0;
            result(r, AR_REFUSED, "CALIBRATED_PLAN_EXCEEDS_MOTOR_WATCHDOG"); return;
        }
    } else {
        r->planned_motor_on_ms = 0;
        r->planned_coast_cm = 0.0f;
    }
    r->reason = "STARTED_TIME_ASSISTED_SONAR_VERIFIED"; r->result_seq++;
}
/* ---- Timing model shared by every timed route --------------------------------
 * t[k]: LEFT PWM-on time HOME->Ck (confirmed totals). r[k]: RIGHT time Ck->HOME.
 * C3 base = straight line through the C1 and C2 totals, extended to C3. */
typedef struct { uint32_t t[4], r[4], b[4]; uint8_t duty; } ar_model_t;
static uint32_t home_base_ms(const ar_speed_cal_t *p, uint8_t col)
{
    return (uint32_t)ceilf(1000.0f * fmaxf(0.0f, target(col) - HOME_SONAR_CM - p->coast_cm) /
                           p->cm_per_s);
}
static const char *time_model(const auto_rail_t *r, ar_model_t *m)
{
    const ar_speed_cal_t *p = &r->speed_cal[MOTOR_DIR_LEVEL_SONAR_INCREASE][1];
    if (!p->valid || p->duty_pct < JOG_DUTY_MIN_PCT || p->duty_pct > JOG_DUTY_MAX_PCT ||
        !isfinite(p->cm_per_s) || p->cm_per_s < AUTO_RAIL_CAL_MIN_SPEED_CM_S ||
        p->cm_per_s > AUTO_RAIL_CAL_MAX_SPEED_CM_S || !isfinite(p->coast_cm) ||
        p->coast_cm < 0.0f || p->coast_cm > AUTO_RAIL_CAL_MAX_COAST_CM)
        return "MEASURED_LEFT_CRUISE_CALIBRATION_REQUIRED";
    m->duty = p->duty_pct;
    m->b[0] = 0u; m->b[1] = home_base_ms(p, 1u); m->b[2] = home_base_ms(p, 2u);
    const uint32_t t1 = m->b[1] + AUTO_RAIL_TIMED_HOME_C1_EXTRA_ON_MS;
    const uint32_t t2 = m->b[2] + AUTO_RAIL_TIMED_HOME_C2_EXTRA_ON_MS;
    if (t2 <= t1) return "C3_EXTRAPOLATION_NEEDS_C2_LONGER_THAN_C1";
    m->b[3] = t2 + (uint32_t)ceilf((float)(t2 - t1) *
        (COLUMN3_SONAR_CM - COLUMN2_SONAR_CM) / (COLUMN2_SONAR_CM - COLUMN1_SONAR_CM));
    m->t[0] = 0u; m->t[1] = t1; m->t[2] = t2;
    m->t[3] = m->b[3] + AUTO_RAIL_TIMED_HOME_C3_EXTRA_ON_MS;
    m->r[0] = 0u; m->r[1] = m->b[1] + AUTO_RAIL_TIMED_C1_HOME_EXTRA_ON_MS;
    m->r[2] = m->b[2] + AUTO_RAIL_TIMED_C2_HOME_EXTRA_ON_MS;
    m->r[3] = m->b[3] + AUTO_RAIL_TIMED_C3_HOME_EXTRA_ON_MS;
    if (!(m->t[1] < m->t[2] && m->t[2] < m->t[3] && m->r[1] > 0u &&
          m->r[1] < m->r[2] && m->r[2] < m->r[3]))
        return "TIMED_MODEL_NOT_MONOTONIC";
    return NULL;
}
static uint32_t lerp_ms(uint32_t x, uint32_t x0, uint32_t x1, uint32_t y0, uint32_t y1)
{ return y0 + (uint32_t)(((uint64_t)(x - x0) * (y1 - y0) + (x1 - x0) / 2u) / (x1 - x0)); }
/* LEFT-time coordinate -> RIGHT time needed to reach HOME from there. */
static uint32_t rho_of_tau(const ar_model_t *m, uint32_t tau)
{
    for (unsigned k = 1u; k <= 3u; ++k)
        if (tau <= m->t[k]) return lerp_ms(tau, m->t[k - 1u], m->t[k], m->r[k - 1u], m->r[k]);
    return m->r[3] + (tau - m->t[3]);
}
static uint32_t tau_of_rho(const ar_model_t *m, uint32_t rho)
{
    for (unsigned k = 1u; k <= 3u; ++k)
        if (rho <= m->r[k]) return lerp_ms(rho, m->r[k - 1u], m->r[k], m->t[k - 1u], m->t[k]);
    return m->t[3] + (rho - m->r[3]);
}
static float cm_of_tau(const ar_model_t *m, uint32_t tau)
{
    for (unsigned k = 1u; k <= 3u; ++k)
        if (tau <= m->t[k])
            return target((uint8_t)(k - 1u)) + (target((uint8_t)k) - target((uint8_t)(k - 1u))) *
                   (float)(tau - m->t[k - 1u]) / (float)(m->t[k] - m->t[k - 1u]);
    return COLUMN3_SONAR_CM;
}
static uint32_t position_tau(const auto_rail_t *r, const ar_model_t *m)
{ return r->manual_reference_column <= 3u ? m->t[r->manual_reference_column] : r->pos_tau_ms; }
static const char *label_of_tau(const ar_model_t *m, uint32_t tau)
{
    static const char *const names[] = {"HOME", "C1", "C2", "C3"};
    if (tau > m->t[3] + 500u) return "PAST_C3";
    unsigned best = 0u; uint32_t best_d = UINT32_MAX;
    for (unsigned k = 0u; k <= 3u; ++k) {
        uint32_t d = tau > m->t[k] ? tau - m->t[k] : m->t[k] - tau;
        if (d < best_d) { best_d = d; best = k; }
    }
    return names[best];
}
const char *auto_rail_position_label(const auto_rail_t *r)
{
    static const char *const names[] = {"HOME", "C1", "C2", "C3"};
    if (!r->manual_reference_valid) return "UNKNOWN";
    if (r->manual_reference_column <= 3u) return names[r->manual_reference_column];
    ar_model_t m;
    return time_model(r, &m) ? "BETWEEN_COLUMNS" : label_of_tau(&m, r->pos_tau_ms);
}
static int32_t route_extra_ms(uint8_t from, uint8_t to)
{
    static const int32_t extra[4][4] = {
        {0, 0, 0, AUTO_RAIL_TIMED_HOME_C3_ROUTE_EXTRA_ON_MS},
        {0, 0, AUTO_RAIL_TIMED_C1_C2_EXTRA_ON_MS, AUTO_RAIL_TIMED_C1_C3_EXTRA_ON_MS},
        {0, AUTO_RAIL_TIMED_C2_C1_EXTRA_ON_MS, 0, AUTO_RAIL_TIMED_C2_C3_EXTRA_ON_MS},
        {0, AUTO_RAIL_TIMED_C3_C1_EXTRA_ON_MS, AUTO_RAIL_TIMED_C3_C2_EXTRA_ON_MS, 0}};
    return from <= 3u && to <= 3u ? extra[from][to] : 0;
}
const char *auto_rail_timed_plan(const auto_rail_t *r, uint8_t c, ar_timed_plan_t *p)
{
    static const uint32_t out_extra[4] = {0u, AUTO_RAIL_TIMED_HOME_C1_EXTRA_ON_MS,
        AUTO_RAIL_TIMED_HOME_C2_EXTRA_ON_MS, AUTO_RAIL_TIMED_HOME_C3_EXTRA_ON_MS};
    static const uint32_t back_extra[4] = {0u, AUTO_RAIL_TIMED_C1_HOME_EXTRA_ON_MS,
        AUTO_RAIL_TIMED_C2_HOME_EXTRA_ON_MS, AUTO_RAIL_TIMED_C3_HOME_EXTRA_ON_MS};
    memset(p, 0, sizeof *p);
    if (!r->manual_reference_valid) return "POSITION_REFERENCE_REQUIRED";
    if (c > 3u) return "INVALID_TARGET";
    ar_model_t m;
    const char *why = time_model(r, &m);
    if (why) return why;
    const uint8_t from = r->manual_reference_column;
    const uint32_t tau0 = position_tau(r, &m);
    if (from == c || tau0 == m.t[c]) return "TIMED_TARGET_EQUALS_MANUAL_REFERENCE";
    const int32_t extra = route_extra_ms(from, c);
    int64_t total;
    if (m.t[c] > tau0) {
        p->dir_level = MOTOR_DIR_LEVEL_SONAR_INCREASE;
        total = (int64_t)(m.t[c] - tau0) + extra;
        p->adjustment_ms = from == 0u ? (int32_t)out_extra[c] + extra : extra;
    } else {
        p->dir_level = MOTOR_DIR_LEVEL_RIGHT;
        total = (int64_t)(rho_of_tau(&m, tau0) - m.r[c]) + extra;
        p->adjustment_ms = c == 0u && from >= 1u && from <= 3u ? (int32_t)back_extra[from] : extra;
    }
    if (total <= 0) { p->adjustment_ms = 0; return "ROUTE_CORRECTION_LEAVES_NO_MOTOR_TIME"; }
    p->total_ms = (uint32_t)total;
    p->duty_pct = m.duty;
    const bool far = c == 3u || from == 3u || tau0 > m.t[2];
    p->on_limit_ms = far ? AUTO_RAIL_TIMED_C3_MAX_ON_MS :
        p->total_ms > AUTO_RAIL_SUPERVISED_LEFT_MAX_ON_MS ? AUTO_RAIL_TIMED_HOME_C2_MAX_ON_MS :
        AUTO_RAIL_SUPERVISED_LEFT_MAX_ON_MS;
    p->wall_ms = far ? AUTO_RAIL_TIMED_C3_MOVE_TIMEOUT_MS : AUTO_RAIL_SUPERVISED_LEFT_MOVE_TIMEOUT_MS;
    if (p->total_ms > p->on_limit_ms)
        return far ? "C3_ROUTE_PLAN_EXCEEDS_WATCHDOG" : "TIMED_PLAN_EXCEEDS_ROUTE_WATCHDOG";
    return NULL;
}
const char *auto_rail_limit_seek_plan(const auto_rail_t *r, ar_timed_plan_t *p)
{
    memset(p, 0, sizeof *p);
    if (!r->manual_reference_valid) return "POSITION_REFERENCE_REQUIRED";
    ar_model_t m;
    const char *why = time_model(r, &m);
    if (why) return why;
    const uint32_t tau0 = position_tau(r, &m);
    if (tau0 > m.t[3]) return "LIMIT_SEEK_START_PAST_C3";
    p->dir_level = MOTOR_DIR_LEVEL_SONAR_INCREASE;
    p->duty_pct = m.duty;
    p->total_ms = m.t[3] - tau0 + AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS;
    p->adjustment_ms = (int32_t)AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS; /* search allowance */
    p->on_limit_ms = AUTO_RAIL_LIMIT_SEEK_MAX_ON_MS;
    p->wall_ms = AUTO_RAIL_LIMIT_SEEK_MOVE_TIMEOUT_MS;
    if (p->total_ms > p->on_limit_ms) return "LIMIT_SEEK_PLAN_EXCEEDS_WATCHDOG";
    /* The return from the furthest accepted trip must itself fit its watchdog. */
    if (rho_of_tau(&m, m.t[3] + AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS) > AUTO_RAIL_GP18_RETURN_MAX_ON_MS)
        return "LIMIT_SEEK_RETURN_EXCEEDS_WATCHDOG";
    return NULL;
}
static void start_timed_run(auto_rail_t *r, const ar_input_t *in, uint8_t c, float origin_cm,
                            uint32_t total_ms, int32_t adjustment_ms, uint8_t dir_level,
                            uint8_t duty, uint32_t on_limit, uint32_t wall, const char *why)
{
    r->planned_duty_pct = duty;
    r->planned_on_limit_ms = on_limit;
    r->planned_wall_ms = wall;
    r->column = c; r->target_cm = target(c);
    r->reverse_c2_ready = false;
    r->tolerance_cm = auto_rail_tolerance(c);
    r->start_cm = origin_cm; /* reference or time estimate, never a sensor sample */
    r->move_start_cm = r->move_end_cm = echo_ok(in) ? in->sonar_cm : 0.0f;
    r->estimated_cm = origin_cm;
    r->planned_travel_cm = fabsf(target(c) - origin_cm);
    r->planned_coast_cm = r->speed_cal[MOTOR_DIR_LEVEL_SONAR_INCREASE][1].coast_cm;
    r->planned_cruise_ms = (uint32_t)((int64_t)total_ms - adjustment_ms); r->planned_approach_ms = 0;
    r->planned_ramp_ms = 0; r->planned_adjustment_ms = adjustment_ms;
    r->planned_motor_on_ms = total_ms;
    r->planned_dir_level = dir_level;
    r->use_approach_profile = false; r->commanded_duty = 0;
    r->move_id++; r->move_motor_on_ms = 0;
    r->move_previous_actual_duty = r->move_max_actual_duty = 0;
    r->move_last_pwm_tick_ms = in->now_ms;
    r->terminal_phase = (uint8_t)AR_IDLE; r->terminal_reason = NULL;
    r->started_ms = r->phase_ms = r->stop_ms = in->now_ms;
    result(r, AR_TIMED_DEADTIME, why);
}
/* One supervised run from the operator-confirmed or tracked position. Sonar is
 * display data only: it neither plans nor certifies a timed movement. */
static void begin_timed(auto_rail_t *r, const ar_input_t *in, uint8_t c)
{
    ar_timed_plan_t p;
    const char *why = auto_rail_timed_plan(r, c, &p);
    if (why) { result(r, AR_REFUSED, why); return; }
    ar_model_t m;
    (void)time_model(r, &m);
    const uint8_t from = r->manual_reference_column;
    const uint32_t tau0 = position_tau(r, &m);
    r->move_tracked = true;
    r->move_start_tau_ms = tau0;
    r->move_start_rho_ms = rho_of_tau(&m, tau0);
    start_timed_run(r, in, c, from <= 3u ? target(from) : cm_of_tau(&m, tau0),
                    p.total_ms, p.adjustment_ms, p.dir_level, p.duty_pct,
                    p.on_limit_ms, p.wall_ms,
                    from == 2u && c == 0u ? "C2_HOME_MIRROR_TIMED_MOVE_STARTED_POSITION_UNVERIFIED" :
                    from == 1u && c == 0u ? "C1_HOME_MIRROR_TIMED_MOVE_STARTED_POSITION_UNVERIFIED" :
                    from == 3u && c == 0u ? "C3_HOME_TIMED_MOVE_STARTED_POSITION_UNVERIFIED" :
                    from == 0u && c == 3u ? "HOME_C3_TIMED_MOVE_STARTED_POSITION_UNVERIFIED" :
                    "TIMED_MOVE_STARTED_POSITION_UNVERIFIED");
}
/* LEFT RETREAT: LEFT from the known position until GP18 trips (bounded at C3 + the
 * search allowance). The trip itself is handled by the GP18 safety stop, which then
 * schedules the automatic return (C3->HOME time + measured time past C3). */
static void begin_limit_seek(auto_rail_t *r, const ar_input_t *in)
{
    ar_timed_plan_t p;
    const char *why = auto_rail_limit_seek_plan(r, &p);
    if (why) { result(r, AR_REFUSED, why); return; }
    ar_model_t m;
    (void)time_model(r, &m);
    const uint8_t from = r->manual_reference_column;
    const uint32_t tau0 = position_tau(r, &m);
    r->sequence_step = r->sequence_kind = 0;
    r->timed_only = true;
    r->move_tracked = r->limit_seeking = true;
    r->seek_from_column = from;
    r->move_start_tau_ms = tau0;
    r->move_start_rho_ms = rho_of_tau(&m, tau0);
    r->gp18_return_state = "SEEKING_GP18";
    r->gp18_trip_label = "NONE";
    r->gp18_past_c3_ms = 0u;
    start_timed_run(r, in, 3u, from <= 3u ? target(from) : cm_of_tau(&m, tau0),
                    p.total_ms, p.adjustment_ms, p.dir_level, p.duty_pct,
                    p.on_limit_ms, p.wall_ms, "LIMIT_SEEK_LEFT_TO_GP18_STARTED_POSITION_UNVERIFIED");
}
/* After the 9th game drop and the warning delay: one timed RIGHT run HOME with the
 * same interlocks as an operator timed move. Refused -> the operator uses Admin. */
static void game_auto_home(auto_rail_t *r, const ar_input_t *in)
{
    if (RAIL_LIMIT_CONFIGURATION != RAIL_SINGLE_FAR_LIMIT || !in->direction_verified ||
        !in->other_motor_idle || !in->actuator_safe || in->external_fault ||
        !in->link_up || in->gp18_high) {
        r->game_active = false; r->game_state = "AUTO_HOME_REFUSED_USE_ADMIN";
        game_note(r, "GAME_AUTO_HOME_SAFETY_INTERLOCK");
        result(r, AR_REFUSED, "GAME_AUTO_HOME_SAFETY_INTERLOCK"); return;
    }
    r->sequence_step = r->sequence_kind = 0;
    r->timed_only = true;
    r->left_only = !in->end_verified || !in->targets_verified || !in->coast_verified;
    begin_timed(r, in, 0u);
    if (r->phase != AR_TIMED_DEADTIME) {
        r->game_active = false; r->game_state = "AUTO_HOME_REFUSED_USE_ADMIN";
        game_note(r, r->reason); return;
    }
    r->game_homing = true; r->game_state = "RETURNING_HOME";
    game_note(r, "GAME_AUTO_HOME_STARTED");
}
/* GP18 tripped (moving: during a tracked timed run; else at the idle tracked position).
 * Decide where the carriage was and schedule one timed RIGHT return to HOME. */
static void schedule_gp18_return(auto_rail_t *r, const ar_input_t *in, bool moving)
{
    ar_model_t m;
    r->gp18_return_pending = r->gp18_released = false;
    r->gp18_trip_ms = in->now_ms;
    if (time_model(r, &m)) {
        r->gp18_trip_label = "UNKNOWN"; r->gp18_return_on_ms = 0u;
        r->gp18_return_state = "NOT_SCHEDULED_NO_TIME_MODEL"; return;
    }
    bool left = false;
    uint32_t tau;
    if (moving) {
        left = r->planned_dir_level == MOTOR_DIR_LEVEL_SONAR_INCREASE;
        const uint32_t on = r->move_motor_on_ms;
        tau = left ? r->move_start_tau_ms + on :
              tau_of_rho(&m, r->move_start_rho_ms > on ? r->move_start_rho_ms - on : 0u);
    } else tau = position_tau(r, &m);
    if (tau > m.t[3] + AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS) tau = m.t[3] + AUTO_RAIL_LIMIT_SEEK_PAST_C3_MAX_MS;
    r->gp18_trip_tau_ms = tau;
    r->gp18_past_c3_ms = tau > m.t[3] ? tau - m.t[3] : 0u;
    r->gp18_trip_label = label_of_tau(&m, tau);
    r->gp18_return_on_ms = rho_of_tau(&m, tau); /* past C3: C3->HOME + (tau - C3) */
    /* Carriage on the switch (no release wait): a LEFT trip near/after C3, or any
     * LEFT RETREAT trip beyond C2 (the switch is the expected end of that run). */
    r->gp18_need_release = !(moving && left &&
                             (tau + AUTO_RAIL_GP18_AT_LIMIT_MARGIN_MS >= m.t[3] ||
                              (r->limit_seeking && tau > m.t[2])));
    if (moving && r->limit_seeking && !r->gp18_need_release && r->seek_from_column <= 3u) {
        /* LEFT RETREAT reached GP18: bench correction for where the seek started. */
        static const int32_t seek_back[4] = {AUTO_RAIL_SEEK_RETURN_FROM_HOME_EXTRA_ON_MS,
            AUTO_RAIL_SEEK_RETURN_FROM_C1_EXTRA_ON_MS, AUTO_RAIL_SEEK_RETURN_FROM_C2_EXTRA_ON_MS,
            AUTO_RAIL_SEEK_RETURN_FROM_C3_EXTRA_ON_MS};
        const int64_t corrected = (int64_t)r->gp18_return_on_ms + seek_back[r->seek_from_column];
        r->gp18_return_on_ms = corrected > 0 ? (uint32_t)corrected : 0u;
    }
    if (!r->gp18_return_on_ms) { r->gp18_return_state = "NOT_NEEDED_AT_HOME"; return; }
    if (r->gp18_return_on_ms > AUTO_RAIL_GP18_RETURN_MAX_ON_MS) {
        r->gp18_return_state = "NOT_SCHEDULED_PLAN_EXCEEDS_WATCHDOG"; return;
    }
    r->gp18_return_pending = true;
    r->gp18_return_state = r->gp18_need_release ? "WAITING_FOR_GP18_RELEASE" : "PENDING";
}
static void gp18_return_tick(auto_rail_t *r, const ar_input_t *in)
{
    if (!in->link_up || !in->actuator_safe || !in->other_motor_idle ||
        (in->external_fault && !in->recovery_fault_only)) {
        r->gp18_return_pending = false;
        r->gp18_return_state = "CANCELLED_SAFETY_INTERLOCK"; return;
    }
    uint32_t since = r->gp18_trip_ms;
    if (r->gp18_need_release) {
        if (in->gp18_high) {
            r->gp18_released = false;
            if (in->now_ms - r->gp18_trip_ms >= AUTO_RAIL_GP18_RELEASE_WAIT_MS) {
                r->gp18_return_pending = false;
                r->gp18_return_state = "CANCELLED_GP18_NOT_RELEASED";
            }
            return;
        }
        if (!r->gp18_released) {
            r->gp18_released = true; r->gp18_release_ms = in->now_ms;
            r->gp18_return_state = "PENDING";
        }
        since = r->gp18_release_ms;
    }
    if (in->now_ms - since < AUTO_RAIL_GP18_RETURN_DELAY_MS) return;
    ar_model_t m;
    if (time_model(r, &m)) {
        r->gp18_return_pending = false;
        r->gp18_return_state = "CANCELLED_NO_TIME_MODEL"; return;
    }
    r->gp18_return_pending = false;
    r->gp18_returning = true;
    r->gp18_seen_low = !in->gp18_high;
    r->gp18_return_state = "RUNNING";
    r->move_tracked = true;
    r->move_start_tau_ms = r->gp18_trip_tau_ms;
    r->move_start_rho_ms = r->gp18_return_on_ms;
    r->timed_only = true;
    start_timed_run(r, in, 0u, cm_of_tau(&m, r->gp18_trip_tau_ms), r->gp18_return_on_ms, 0u,
                    MOTOR_DIR_LEVEL_RIGHT, m.duty, AUTO_RAIL_GP18_RETURN_MAX_ON_MS,
                    AUTO_RAIL_GP18_RETURN_MOVE_TIMEOUT_MS,
                    "GP18_AUTO_RETURN_HOME_STARTED_POSITION_ESTIMATED");
}
/* Explicit operator-confirmed return after a completed HOME->C2 timed run.
 * Equal PWM-on time is a request, not evidence that RIGHT speed matches LEFT. */
static void begin_reverse_c2(auto_rail_t *r, const ar_input_t *in)
{
    if (auto_rail_busy(r->phase) || !in->other_motor_idle || !in->actuator_safe ||
        in->external_fault || !in->link_up || in->gp18_high) {
        result(r, AR_REFUSED, "REVERSE_C2_MOTOR_OR_SAFETY_INTERLOCK"); return;
    }
    if (!r->reverse_c2_ready || r->terminal_phase != AR_TIMED_DONE || r->column != 2u) {
        result(r, AR_REFUSED, "REVERSE_C2_REQUIRES_COMPLETED_HOME_C2_RUN"); return;
    }
    if (!in->end_verified) {
        result(r, AR_REFUSED, "RIGHT_ROUTE_REQUIRES_INDEPENDENT_HOME_END_CUTOFF"); return;
    }
    const ar_speed_cal_t *right = &r->speed_cal[MOTOR_DIR_LEVEL_RIGHT][1];
    if (!right->valid || right->duty_pct < JOG_DUTY_MIN_PCT ||
        right->duty_pct > JOG_DUTY_MAX_PCT || !isfinite(right->cm_per_s) ||
        right->cm_per_s < AUTO_RAIL_CAL_MIN_SPEED_CM_S ||
        right->cm_per_s > AUTO_RAIL_CAL_MAX_SPEED_CM_S ||
        !isfinite(right->coast_cm) || right->coast_cm < 0.0f ||
        right->coast_cm > AUTO_RAIL_CAL_MAX_COAST_CM)
    {
        result(r, AR_REFUSED, "MEASURED_RIGHT_CRUISE_CALIBRATION_REQUIRED"); return;
    }
    if (!r->last_home_c2_on_ms || r->last_home_c2_on_ms > MOTOR_MAX_ON_MS) {
        result(r, AR_REFUSED, "REVERSE_C2_EQUAL_TIME_EXCEEDS_RIGHT_WATCHDOG"); return;
    }
    const float predicted_right_cm = right->cm_per_s *
        ((float)r->last_home_c2_on_ms / 1000.0f) + right->coast_cm;
    if (fabsf(predicted_right_cm - (COLUMN2_SONAR_CM - HOME_SONAR_CM)) >
        MOTOR_SONAR_HOME_TOLERANCE_CM) {
        result(r, AR_REFUSED, "REVERSE_C2_EQUAL_TIME_RIGHT_PROFILE_MISMATCH"); return;
    }
    r->reverse_c2_ready = false; /* one use; faults cannot retrigger a return */
    r->column = 0u; r->target_cm = HOME_SONAR_CM;
    r->tolerance_cm = auto_rail_tolerance(0);
    r->start_cm = COLUMN2_SONAR_CM; /* operator checked C2; position unverified */
    r->move_start_cm = r->move_end_cm = echo_ok(in) ? in->sonar_cm : 0.0f;
    r->estimated_cm = COLUMN2_SONAR_CM;
    r->planned_travel_cm = COLUMN2_SONAR_CM - HOME_SONAR_CM;
    r->planned_coast_cm = 0.0f;
    r->planned_cruise_ms = r->planned_motor_on_ms = r->last_home_c2_on_ms;
    r->planned_approach_ms = r->planned_ramp_ms = r->planned_adjustment_ms = 0u;
    r->planned_dir_level = MOTOR_DIR_LEVEL_RIGHT;
    r->planned_duty_pct = right->duty_pct;
    r->planned_on_limit_ms = MOTOR_MAX_ON_MS;
    r->planned_wall_ms = MOTION_MOVE_TIMEOUT_MS;
    r->use_approach_profile = false; r->commanded_duty = 0u;
    r->move_id++; r->move_motor_on_ms = 0u;
    r->move_previous_actual_duty = r->move_max_actual_duty = 0u;
    r->move_last_pwm_tick_ms = in->now_ms;
    r->terminal_phase = (uint8_t)AR_IDLE; r->terminal_reason = NULL;
    r->started_ms = r->phase_ms = r->stop_ms = in->now_ms;
    r->timed_only = true;
    result(r, AR_TIMED_DEADTIME, "REVERSE_C2_EQUAL_TIME_STARTED_POSITION_UNVERIFIED");
}
void auto_rail_init(auto_rail_t *r)
{ memset(r, 0, sizeof *r); r->last_dir_level = r->planned_dir_level = 2;
  r->reason = "IDLE"; r->calibration_reason = "NO_MEASURED_JOG";
  r->gp18_trip_label = "NONE"; r->gp18_return_state = "NONE";
  r->game_state = "NONE"; r->game_reason = "NONE"; }
void auto_rail_abort(auto_rail_t *r, const char *reason)
{ r->sequence_step = r->sequence_kind = 0; r->left_only = false;
  r->reverse_c2_ready = false;
  r->manual_home_confirmed = r->manual_reference_valid = r->timed_only = false;
  r->move_tracked = r->gp18_return_pending = r->gp18_returning = r->limit_seeking = false;
  result(r, AR_FAULT, reason); }

void auto_rail_step(auto_rail_t *r, const ar_input_t *in, ar_output_t *out)
{
    memset(out, 0, sizeof *out); out->dir_level = -1;
    const bool gp18_rise = in->gp18_high && !r->prev_gp18_high;
    r->prev_gp18_high = in->gp18_high;
    if (in->cmd == AR_CMD_CAL_GUIDE) {
        if (auto_rail_busy(r->phase) || !in->other_motor_idle || !in->actuator_safe ||
            in->gp18_high || in->external_fault || !echo_ok(in))
            result(r, AR_REFUSED, "CAL_GUIDE_REQUIRES_MOTOR_OFF_SAFE_SONAR");
        else {
            r->calibration_armed = true;
            r->calibration_seen_jog_seq = in->jog_result_seq;
            r->calibration_reason = "WAITING_FOR_PROTECTED_CENTRAL_JOG";
            result(r, AR_IDLE, "GUIDED_CALIBRATION_ARMED_NO_MOTOR_COMMAND");
        }
        return;
    }
    if (in->cmd == AR_CMD_CAL_APPROACH || in->cmd == AR_CMD_CAL_CRUISE) {
        const char *why = capture_jog(r, in, in->cmd == AR_CMD_CAL_CRUISE ? 1 : 0);
        r->calibration_reason = why;
        result(r, !strncmp(why, "CAL_", 4) ? AR_REFUSED : AR_IDLE, why);
        return;
    }
    if (in->cmd == AR_CMD_STOP) {
        r->reverse_c2_ready = false;
        r->calibration_armed = false;
        out->drop_cancel = r->phase == AR_DROP_WAIT;
        halt(r, in, AR_STOPPED, "STOP_COMMAND_FROM_LINK");
        r->sequence_step = r->sequence_kind = 0; r->retreating = false;
        r->subsystem_mode = r->drop_pending = r->left_only = false;
        r->manual_home_confirmed = r->manual_reference_valid = r->timed_only = false;
        if (r->gp18_return_pending || r->gp18_returning) r->gp18_return_state = "CANCELLED_BY_STOP";
        r->move_tracked = r->gp18_return_pending = r->gp18_returning = r->limit_seeking = false;
        return;
    }
    if (r->gp18_return_pending) {
        if (in->cmd == AR_CMD_NONE) { gp18_return_tick(r, in); return; }
        r->gp18_return_pending = false; /* any operator command takes over */
        r->gp18_return_state = "CANCELLED_BY_OPERATOR_COMMAND";
    }
    /* GP18 pressed while idle at a known position (e.g. by hand at C1): latch the
     * same fault and return HOME from that position once GP18 is released. */
    if (gp18_rise && !auto_rail_busy(r->phase) && r->manual_reference_valid && lease_ok(r, in)) {
        schedule_gp18_return(r, in, false);
        r->manual_home_confirmed = r->manual_reference_valid = r->timed_only = false;
        r->sequence_step = r->sequence_kind = 0;
        result(r, AR_FAULT, "FAR_LIMIT_TRIGGERED");
        out->fault = true; return;
    }
    /* 9/9 drops: an on-screen warning for AUTO_RAIL_GAME_HOME_DELAY_MS, then one timed
     * RIGHT run HOME. Only STOP (above) or GAME END cancel it; other commands wait. */
    if (r->game_home_pending && in->cmd != AR_CMD_GAME_END) {
        if (in->cmd != AR_CMD_NONE) {
            game_note(r, "GAME_AUTO_HOME_COUNTDOWN_WAIT");
            result(r, AR_REFUSED, "GAME_AUTO_HOME_COUNTDOWN_WAIT"); return;
        }
        if ((int32_t)(in->now_ms - r->game_home_at_ms) < 0) return;
        r->game_home_pending = false;
        game_auto_home(r, in); return;
    }
    if (in->cmd == AR_CMD_GAME_END) {
        if (r->game_active || r->game_home_pending) r->game_state = "ENDED_BY_OPERATOR";
        r->game_active = r->game_home_pending = r->game_homing = false;
        game_note(r, "GAME_ENDED"); return;
    }
    if (in->cmd == AR_CMD_GAME_START) {
        const char *why =
            r->game_active ? "GAME_ALREADY_ACTIVE" :
            auto_rail_busy(r->phase) ? "RAIL_BUSY_WAIT" :
            !r->manual_reference_valid || r->manual_reference_column > 3u || !lease_ok(r, in) ?
                "GAME_START_REQUIRES_CONFIRMED_POSITION_USE_ADMIN" :
            RAIL_LIMIT_CONFIGURATION != RAIL_SINGLE_FAR_LIMIT || !in->direction_verified ?
                "TIMED_MODE_DIRECTION_OR_LIMIT_CONFIGURATION_UNVERIFIED" :
            !in->other_motor_idle || !in->actuator_safe || in->external_fault ||
            !in->link_up || in->gp18_high ? "GAME_START_SAFETY_INTERLOCK" : NULL;
        if (why) { game_note(r, why); return; }
        memset(r->game_counts, 0, sizeof r->game_counts);
        r->game_active = true;
        r->game_drop = r->game_home_pending = r->game_homing = false;
        r->game_state = "PLAYING";
        game_note(r, "GAME_STARTED"); return;
    }
    if (in->cmd == AR_CMD_GAME_DROP) {
        /* The player decides when to drop; the carriage must rest at a tracked column. */
        const uint8_t col = r->manual_reference_column;
        const char *why =
            !r->game_active ? "GAME_NOT_ACTIVE" :
            r->game_homing ? "GAME_COMPLETE_RAIL_RETURNING" :
            auto_rail_busy(r->phase) ? "RAIL_BUSY_WAIT" :
            !r->manual_reference_valid || col < 1u || col > 3u ? "GAME_DROP_REQUIRES_CARRIAGE_AT_A_COLUMN" :
            r->game_counts[col - 1u] >= AUTO_RAIL_GAME_DROPS_PER_COLUMN ? "GAME_COLUMN_FULL_CHOOSE_ANOTHER" :
            !in->other_motor_idle || !in->actuator_safe || in->external_fault ||
            !in->link_up || in->gp18_high ? "GAME_DROP_SAFETY_INTERLOCK" : NULL;
        if (why) { game_note(r, why); return; }
        r->column = col; r->game_drop = true;
        r->drop_baseline_seq = in->drop_seq;
        result(r, AR_DROP_WAIT, "GAME_DROP_GP15_REQUESTED");
        r->phase_ms = in->now_ms;
        out->drop_request = out->game_drop = true; out->drop_column = col;
        game_note(r, "GAME_DROP_STARTED"); return;
    }
    if (r->calibration_armed && in->cmd == AR_CMD_NONE &&
        (in->jog_phase == 3u || in->jog_phase == 4u || in->jog_phase == 5u) &&
        in->jog_result_seq &&
        in->jog_result_seq != r->calibration_seen_jog_seq) {
        r->calibration_seen_jog_seq = in->jog_result_seq;
        const char *why = in->jog_phase == 3u ? capture_jog(r, in, -1) :
            (in->jog_reason ? in->jog_reason : "CAL_JOG_REFUSED_OR_FAULTED");
        r->calibration_reason = why;
        result(r, AR_IDLE, in->jog_phase == 3u ? why : "CAL_JOG_REFUSED_OR_FAULTED");
        return;
    }
    if (in->cmd >= AR_CMD_MANUAL_HOME && in->cmd <= AR_CMD_MANUAL_C3) {
        if (auto_rail_busy(r->phase) || !in->other_motor_idle || !in->actuator_safe ||
            in->external_fault || in->gp18_high ||
            (RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS && in->home_high)) {
            result(r, AR_REFUSED, "MANUAL_HOME_REQUIRES_MOTOR_OFF_GATES_SAFE_GP18_LOW_NO_FAULT");
            return;
        }
        r->manual_reference_column = (uint8_t)(in->cmd - AR_CMD_MANUAL_HOME);
        r->reverse_c2_ready = false;
        r->manual_reference_valid = true;
        r->position_tracked = false;
        r->manual_reference_ms = in->now_ms;
        r->manual_home_confirmed = r->manual_reference_column == 0u;
        r->timed_only = false; r->home_witnessed = false;
        r->home_ref_cm = HOME_SONAR_CM; /* nominal HOME, not an ultrasonic witness */
        result(r, AR_IDLE, r->manual_home_confirmed ?
               "MANUAL_HOME_OPERATOR_CONFIRMED_POSITION_UNVERIFIED" :
               "MANUAL_COLUMN_OPERATOR_CONFIRMED_POSITION_UNVERIFIED");
        return;
    }
    if (in->cmd == AR_CMD_REVERSE_C2) {
        begin_reverse_c2(r, in);
        return;
    }
    if (in->cmd == AR_CMD_HOME_REF) {
        if (auto_rail_busy(r->phase) || !in->other_motor_idle || !in->actuator_safe ||
            in->external_fault || in->gp18_high ||
            (RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS && in->home_high) || !home_candidate_ok(in)) {
            result(r, AR_REFUSED, "HOME_REFERENCE_INTERLOCK"); return;
        }
        r->home_witnessed = false; r->manual_home_confirmed = false;
        r->manual_reference_valid = false;
        r->home_ref_cm = 0.0f;
        r->verify_count = r->home_samples = r->home_inliers = 0;
        r->home_spread_cm = 0.0f; r->last_seq = in->sonar_seq;
        r->phase_ms = in->now_ms;
        result(r, AR_HOME_CHECK, "HOME_CHECK_ROBUST_STATIONARY_WINDOW");
        return;
    }
    if (r->phase == AR_HOME_CHECK) {
        if (in->external_fault || in->gp18_high || !in->other_motor_idle) {
            result(r, AR_REFUSED, "HOME_WITNESS_SAFETY_INTERLOCK"); return;
        }
        if (in->now_ms - r->phase_ms > 2000u) {
            result(r, AR_REFUSED, "HOME_WITNESS_TIMEOUT_NO_FRESH_WINDOW"); return;
        }
        if (in->sonar_seq && in->sonar_seq != r->last_seq) {
            r->last_seq = in->sonar_seq;
            if (r->home_samples < AUTO_RAIL_HOME_WINDOW_SAMPLES) r->home_samples++;
            if (home_candidate_ok(in)) {
                if (!r->verify_count) r->verify_min_cm = r->verify_max_cm = in->sonar_cm;
                if (in->sonar_cm < r->verify_min_cm) r->verify_min_cm = in->sonar_cm;
                if (in->sonar_cm > r->verify_max_cm) r->verify_max_cm = in->sonar_cm;
                r->verify_count++;
                r->home_inliers = r->verify_count;
                r->home_spread_cm = r->verify_max_cm - r->verify_min_cm;
            }
            if (r->home_samples >= AUTO_RAIL_HOME_WINDOW_SAMPLES &&
                r->verify_count >= AUTO_RAIL_HOME_MIN_INLIERS &&
                r->verify_max_cm - r->verify_min_cm <= AUTO_RAIL_HOME_SPREAD_CM) {
                r->home_ref_cm = (r->verify_min_cm + r->verify_max_cm) * 0.5f;
                r->home_witnessed = true;
                result(r, AR_IDLE, "HOME_WITNESSED_SONAR_ONLY");
            } else if (r->home_samples >= AUTO_RAIL_HOME_WINDOW_SAMPLES) {
                result(r, AR_REFUSED, r->verify_count < AUTO_RAIL_HOME_MIN_INLIERS ?
                       "HOME_TOO_FEW_STABLE_ECHOES" : "HOME_INLIER_SPREAD_TOO_LARGE");
            }
        }
        return;
    }
    if (in->cmd == AR_CMD_RETREAT) {
        if (r->phase != AR_FAULT || !r->home_witnessed || !r->reason ||
            strcmp(r->reason, "FAR_LIMIT_TRIGGERED") || !in->recovery_fault_only ||
            !in->end_verified || !in->actuator_safe || !in->link_up || !echo_ok(in) ||
            !in->other_motor_idle || in->sonar_cm <= r->home_ref_cm + auto_rail_tolerance(0)) {
            result(r, AR_REFUSED, "RETREAT_REQUIRES_INSPECTED_FAR_LIMIT_AND_CUTOFF"); return;
        }
        r->retreating = true; r->sequence_step = r->sequence_kind = 0;
        begin(r, in, 0); return;
    }
    /* The automatic return starts ON the switch: GP18 may stay HIGH only until it first
     * clears and only for AUTO_RAIL_GP18_RELEASE_MAX_ON_MS of RIGHT motor-on time. */
    const bool return_gp18_ok = r->gp18_returning && !r->gp18_seen_low &&
                                r->move_motor_on_ms <= AUTO_RAIL_GP18_RELEASE_MAX_ON_MS;
    if (auto_rail_busy(r->phase) && ((in->gp18_high && !r->retreating && !return_gp18_ok) ||
                             (in->home_high && RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS) ||
                             (in->external_fault && !((r->retreating || r->gp18_returning) &&
                                                      in->recovery_fault_only)) ||
                             (r->phase != AR_DROP_WAIT && !in->actuator_safe) ||
                             !in->link_up)) {
        out->drop_cancel = r->phase == AR_DROP_WAIT;
        const bool was_returning = r->gp18_returning;
        const bool seek_hit = r->limit_seeking && in->gp18_high;
        if (in->gp18_high && !was_returning && r->move_tracked &&
            (r->phase == AR_TIMED_DEADTIME || r->phase == AR_TIMED_MOVING))
            schedule_gp18_return(r, in, true);
        else if (was_returning) r->gp18_return_state = "FAULT_DURING_RETURN_PWM_OFF";
        else if (r->limit_seeking) r->gp18_return_state = "SEEK_INTERRUPTED_NO_RETURN";
        halt(r, in, AR_FAULT, in->gp18_high ?
               (was_returning ? (r->gp18_seen_low ? "GP18_RETRIGGERED_DURING_AUTO_RETURN" :
                                 "GP18_NOT_RELEASED_DURING_AUTO_RETURN") :
                seek_hit && r->gp18_return_pending && !r->gp18_need_release ?
                    "LIMIT_SEEK_GP18_REACHED_RETURN_PENDING" :
                "FAR_LIMIT_TRIGGERED") :
               in->home_high ? "HOME_GP20_HIGH" :
               in->external_fault ? "LATCHED_FAULT" : !in->actuator_safe ? "ACTUATOR_BUSY" :
               !in->link_up ? "LINK_LOST" : "SAFETY_INTERLOCK");
        r->move_tracked = r->gp18_returning = false;
        r->sequence_step = r->sequence_kind = 0;
        if (!in->gp18_high) { r->home_witnessed = false; r->home_ref_cm = 0.0f; }
        r->retreating = false;
        r->manual_home_confirmed = r->manual_reference_valid = r->timed_only = false;
        out->fault = true; return;
    }
    if (in->cmd == AR_CMD_LIMIT_SEEK) {
        if (auto_rail_busy(r->phase)) {
            out->drop_cancel = r->phase == AR_DROP_WAIT;
            halt(r, in, AR_STOPPED, "BUSY_COMMAND_INTERRUPTED"); return;
        }
        if (!r->manual_reference_valid ||
            !(r->phase == AR_IDLE || r->phase == AR_ARMED || r->phase == AR_TIMED_DONE ||
              r->phase == AR_REFUSED)) {
            result(r, AR_REFUSED, "LIMIT_SEEK_REQUIRES_KNOWN_POSITION"); return;
        }
        if (!lease_ok(r, in)) {
            r->manual_reference_valid = r->manual_home_confirmed = false;
            result(r, AR_REFUSED, "MANUAL_REFERENCE_EXPIRED_RECONFIRM"); return;
        }
        if (RAIL_LIMIT_CONFIGURATION != RAIL_SINGLE_FAR_LIMIT || !in->direction_verified) {
            result(r, AR_REFUSED, "TIMED_MODE_DIRECTION_OR_LIMIT_CONFIGURATION_UNVERIFIED"); return;
        }
        if (!in->other_motor_idle || !in->actuator_safe || in->external_fault ||
            !in->link_up || in->gp18_high) {
            result(r, AR_REFUSED, "LIMIT_SEEK_SAFETY_INTERLOCK"); return;
        }
        begin_limit_seek(r, in);
        return;
    }
    if (in->cmd == AR_CMD_ARM) {
        r->calibration_armed = false;
        if (auto_rail_busy(r->phase)) {
            out->drop_cancel = r->phase == AR_DROP_WAIT;
            halt(r, in, AR_STOPPED, "MOTOR_BUSY_INTERRUPTED");
        }
        else if (!in->other_motor_idle || !in->actuator_safe || in->external_fault)
            result(r, AR_REFUSED, "CONTROLLER_OR_ACTUATOR_BUSY_OR_FAULT");
        else if (!in->link_up) result(r, AR_REFUSED, "LINK_DISCONNECTED");
        else if (RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS && !in->home_installed)
            result(r, AR_REFUSED, "GP20_REQUIRED_IN_TWO_LIMIT_MODE");
        else if ((RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS && in->home_high) || in->gp18_high)
            result(r, AR_REFUSED, "NC_LIMIT_HIGH_OR_DISCONNECTED");
        else if (!r->home_witnessed && !r->manual_reference_valid)
            result(r, AR_REFUSED, "HOME_WITNESS_OR_MANUAL_CONFIRMATION_REQUIRED");
        else if (!in->direction_verified) result(r, AR_REFUSED, "RAIL_DIRECTION_UNVERIFIED");
        else if (!r->manual_reference_valid && !echo_ok(in))
            result(r, AR_REFUSED, "SONAR_INVALID_OR_STALE");
        else {
            r->timed_only = r->manual_reference_valid;
            r->left_only = !in->end_verified || !in->targets_verified || !in->coast_verified;
            if (r->timed_only && RAIL_LIMIT_CONFIGURATION != RAIL_SINGLE_FAR_LIMIT) {
                result(r, AR_REFUSED, "TIMED_MODE_REQUIRES_SINGLE_FAR_LIMIT_MODE"); return;
            }
            if (!r->timed_only && r->left_only &&
                (RAIL_LIMIT_CONFIGURATION != RAIL_SINGLE_FAR_LIMIT ||
                                  in->sonar_cm < AUTO_RAIL_HOME_WITNESS_MIN_CM ||
                                  in->sonar_cm > COLUMN2_SONAR_CM + auto_rail_tolerance(2))) {
                result(r, AR_REFUSED, "LEFT_ONLY_START_OUTSIDE_HOME_TO_C2_ENVELOPE");
                return;
            }
            r->arm_ms = in->now_ms;
            result(r, AR_ARMED, r->timed_only ? "ARMED_MANUAL_REFERENCE_TIMED_MODE" :
                   r->left_only ? "ARMED_SUPERVISED_LEFT_ONLY_C1_C2" : "ARMED_ONE_MOVE_10S");
        }
        return;
    }
    if (r->phase == AR_ARMED && in->now_ms - r->arm_ms >= AUTO_RAIL_ARM_LEASE_MS) {
        result(r, AR_IDLE, "ARM_EXPIRED");
    }
    if ((in->cmd >= AR_CMD_C1 && in->cmd <= AR_CMD_SEQUENCE) ||
        in->cmd == AR_CMD_HOME || in->cmd == AR_CMD_FULL_SEQUENCE ||
        (in->cmd >= AR_CMD_SUB_C1 && in->cmd <= AR_CMD_SUB_FULL)) {
        bool sub = in->cmd >= AR_CMD_SUB_C1 && in->cmd <= AR_CMD_SUB_FULL;
        uint8_t c = in->cmd == AR_CMD_SEQUENCE || in->cmd == AR_CMD_SUB_SEQUENCE ? 2u :
                    in->cmd == AR_CMD_SUB_FULL ? 1u :
                    in->cmd == AR_CMD_FULL_SEQUENCE ? 1u :
                    in->cmd == AR_CMD_HOME ? 0u : (uint8_t)(in->cmd - AR_CMD_C1 + 1u);
        if (sub && in->cmd <= AR_CMD_SUB_C3) c = (uint8_t)(in->cmd - AR_CMD_SUB_C1 + 1u);
        if (r->game_active && !auto_rail_busy(r->phase) && c >= 1u && c <= 3u && !sub &&
            in->cmd != AR_CMD_SEQUENCE && in->cmd != AR_CMD_FULL_SEQUENCE &&
            r->game_counts[c - 1u] >= AUTO_RAIL_GAME_DROPS_PER_COLUMN) {
            game_note(r, "GAME_COLUMN_FULL_CHOOSE_ANOTHER");
            result(r, AR_REFUSED, "GAME_COLUMN_FULL_CHOOSE_ANOTHER"); return;
        }
        /* A tracked position may chain the next timed run after the previous one. */
        bool direct_timed = r->manual_reference_valid &&
                            (r->phase == AR_IDLE || r->phase == AR_TIMED_DONE ||
                             r->phase == AR_REFUSED) &&
                            !sub && in->cmd != AR_CMD_SEQUENCE &&
                            in->cmd != AR_CMD_FULL_SEQUENCE;
        if (r->phase != AR_ARMED && !(r->left_only && r->phase == AR_ARRIVED) &&
            !direct_timed) {
            if (auto_rail_busy(r->phase)) {
                out->drop_cancel = r->phase == AR_DROP_WAIT;
                halt(r, in, AR_STOPPED, "BUSY_COMMAND_INTERRUPTED");
            }
            else result(r, AR_REFUSED, "ARM_REQUIRED_OR_BUSY");
            return;
        }
        if (direct_timed) {
            if (!lease_ok(r, in)) {
                r->manual_reference_valid = r->manual_home_confirmed = false;
                result(r, AR_REFUSED, "MANUAL_REFERENCE_EXPIRED_RECONFIRM"); return;
            }
            if (RAIL_LIMIT_CONFIGURATION != RAIL_SINGLE_FAR_LIMIT || !in->direction_verified) {
                result(r, AR_REFUSED, "TIMED_MODE_DIRECTION_OR_LIMIT_CONFIGURATION_UNVERIFIED"); return;
            }
            r->timed_only = true;
            r->left_only = !in->end_verified || !in->targets_verified || !in->coast_verified;
        }
        if (r->timed_only) {
            if (!lease_ok(r, in)) {
                r->manual_reference_valid = r->manual_home_confirmed = false;
                result(r, AR_REFUSED, "MANUAL_REFERENCE_EXPIRED_RECONFIRM"); return;
            }
            if (sub || in->cmd == AR_CMD_SEQUENCE || in->cmd == AR_CMD_FULL_SEQUENCE) {
                result(r, AR_REFUSED, "TIMED_MODE_SINGLE_MOVE_ONLY_NO_DROP_OR_SEQUENCE"); return;
            }
            if (!in->other_motor_idle || !in->actuator_safe || in->external_fault ||
                !in->link_up || in->gp18_high) {
                result(r, AR_REFUSED, "TIMED_MOVE_SAFETY_INTERLOCK"); return;
            }
            begin_timed(r, in, c);
            return;
        }
        if (r->left_only) {
            if (in->cmd != AR_CMD_C1 && in->cmd != AR_CMD_C2) {
                result(r, AR_REFUSED, "LEFT_ONLY_C1_C2_NO_DROP_OR_RETURN"); return;
            }
            if (target(c) < in->sonar_cm - auto_rail_tolerance(c)) {
                result(r, AR_REFUSED, "LEFT_ONLY_REVERSE_FORBIDDEN"); return;
            }
            if (in->sonar_cm > COLUMN2_SONAR_CM + auto_rail_tolerance(2)) {
                result(r, AR_REFUSED, "LEFT_ONLY_ENVELOPE_EXCEEDED"); return;
            }
        }
        if (sub && (in->bench_counts[c - 1] >= 3 ||
                    (in->cmd == AR_CMD_SUB_SEQUENCE &&
                     (in->bench_counts[1] > 1 || in->bench_counts[2] >= 3)) ||
                    (in->cmd == AR_CMD_SUB_FULL &&
                     (in->bench_counts[0] >= 3 || in->bench_counts[1] > 1 ||
                      in->bench_counts[2] >= 3)))) {
            result(r, AR_REFUSED, "BENCH_COLUMN_FULL_FOR_ROUTE"); return;
        }
        if (!in->other_motor_idle || !in->actuator_safe || in->external_fault || !in->link_up ||
            in->gp18_high || (RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS && in->home_high) || !echo_ok(in)) {
            result(r, AR_REFUSED, "SAFETY_OR_SONAR_CHANGED_AFTER_ARM"); return;
        }
        if (!r->left_only && (c <= 1 || in->cmd == AR_CMD_FULL_SEQUENCE || in->cmd == AR_CMD_SUB_FULL) && !in->near_verified) {
            result(r, AR_REFUSED, "HOME_C1_NEAR_RANGE_UNVERIFIED"); return;
        }
        if ((in->cmd == AR_CMD_FULL_SEQUENCE || in->cmd == AR_CMD_SUB_FULL) &&
            fabsf(in->sonar_cm - r->home_ref_cm) > auto_rail_tolerance(0)) {
            result(r, AR_REFUSED, "FULL_SEQUENCE_MUST_START_AT_WITNESSED_HOME"); return;
        }
        r->subsystem_mode = sub;
        r->drop_pending = sub;
        r->sequence_kind = in->cmd == AR_CMD_SUB_FULL ? 4u :
                           in->cmd == AR_CMD_SUB_SEQUENCE ? 3u :
                           in->cmd == AR_CMD_FULL_SEQUENCE ? 2u :
                           in->cmd == AR_CMD_SEQUENCE ? 1u : 0u;
        r->sequence_step = r->sequence_kind ? 1u : 0u;
        begin(r, in, c);
        return;
    }
    if (!auto_rail_busy(r->phase)) return;
    if (r->phase == AR_TIMED_DEADTIME || r->phase == AR_TIMED_MOVING) {
        if (r->gp18_returning && !in->gp18_high) r->gp18_seen_low = true;
        /* Limits were fixed when the plan was accepted (begin_timed / begin_reverse_c2). */
        const uint32_t on_limit = r->planned_on_limit_ms ? r->planned_on_limit_ms : MOTOR_MAX_ON_MS;
        const uint32_t wall_limit = r->planned_wall_ms ? r->planned_wall_ms : MOTION_MOVE_TIMEOUT_MS;
        if (in->now_ms - r->started_ms >= wall_limit || r->move_motor_on_ms > on_limit) {
            halt(r, in, AR_FAULT, "TIMED_MOVE_WATCHDOG_STOP"); out->fault = true; return;
        }
        if (r->phase == AR_TIMED_DEADTIME) {
            if (in->now_ms - r->phase_ms < MOTOR_REVERSE_DEADTIME_MS) return;
            r->phase = AR_TIMED_MOVING;
            r->reason = "TIMED_MOTOR_ON_POSITION_UNVERIFIED"; r->result_seq++;
        }
        if (r->move_motor_on_ms >= r->planned_motor_on_ms) {
            if (r->limit_seeking) {
                /* GP18 never tripped within C3 + allowance: stop, no automatic return. */
                r->gp18_return_state = "SEEK_GP18_NOT_FOUND_NO_RETURN";
                halt(r, in, AR_FAULT, "LIMIT_SEEK_GP18_NOT_FOUND_PWM_OFF");
                out->fault = true; return;
            }
            if (r->column == 2u && r->planned_dir_level == MOTOR_DIR_LEVEL_SONAR_INCREASE &&
                r->manual_reference_column == 0u && r->manual_home_confirmed) {
                r->last_home_c2_on_ms = r->move_motor_on_ms;
                r->reverse_c2_ready = true;
            }
            const bool was_return = r->gp18_returning;
            halt(r, in, AR_TIMED_DONE, was_return ?
                 "GP18_AUTO_RETURN_HOME_DONE_FAULT_STILL_LATCHED" :
                 "TIMED_RUN_COMPLETE_POSITION_UNVERIFIED");
            r->manual_home_confirmed = r->timed_only = false;
            /* Keep the tracked (time-estimated, never sensor-verified) position so the
             * next route can start from it; STOP, faults and the lease still clear it. */
            r->manual_reference_valid = r->move_tracked;
            if (r->move_tracked) {
                r->manual_reference_column = r->column;
                r->manual_reference_ms = in->now_ms;
                r->position_tracked = true;
            }
            if (was_return) r->gp18_return_state = "DONE_HOME_ESTIMATED_FAULT_LATCHED";
            r->move_tracked = r->gp18_returning = false;
            if (r->game_homing) {
                r->game_homing = r->game_active = false;
                r->game_state = "COMPLETE_HOME_ESTIMATED";
                game_note(r, "GAME_COMPLETE_HOME_RUN_DONE");
            }
            return;
        }
        if (r->commanded_duty < r->planned_duty_pct) r->commanded_duty++;
        out->duty = r->commanded_duty;
        out->dir_level = r->planned_dir_level;
        r->last_dir_level = r->planned_dir_level;
        if (echo_ok(in)) r->move_end_cm = in->sonar_cm; /* telemetry only */
        return;
    }
    if (r->phase != AR_DROP_WAIT && !echo_ok(in)) {
        if (r->phase != AR_SENSOR_PAUSE) {
            r->phase = AR_SENSOR_PAUSE; r->phase_ms = r->stop_ms = in->now_ms;
            r->sensor_recovery_count = 0;
            r->reason = "SONAR_TRANSIENT_PWM_OFF"; r->result_seq++;
        } else if (in->now_ms - r->phase_ms >= AUTO_RAIL_SENSOR_PAUSE_MS) {
            halt(r, in, AR_FAULT, "SONAR_LOST_OR_STALE"); out->fault = true;
        }
        return;
    }
    if (r->phase == AR_SENSOR_PAUSE) {
        if (in->now_ms - r->phase_ms >= AUTO_RAIL_SENSOR_PAUSE_MS) {
            halt(r, in, AR_FAULT, "SONAR_LOST_OR_STALE"); out->fault = true; return;
        }
        if (in->sonar_seq && in->sonar_seq != r->last_seq) {
            r->last_seq = in->sonar_seq;
            if (++r->sensor_recovery_count >= 2u) {
                if (r->left_only && in->sonar_cm > r->target_cm + r->tolerance_cm) {
                    halt(r, in, AR_FAULT, "LEFT_ONLY_SENSOR_RECOVERY_OVERSHOOT"); out->fault = true;
                } else if (fabsf(r->target_cm - in->sonar_cm) <= r->tolerance_cm) {
                    r->phase = AR_STOPPING; r->phase_ms = in->now_ms;
                    r->stop_position_cm = in->sonar_cm;
                } else {
                    r->phase = AR_DEADTIME; r->stop_ms = in->now_ms;
                    r->start_cm = r->progress_cm = in->sonar_cm;
                    r->progress_ms = in->now_ms;
                    r->reason = "SONAR_RECOVERED_WAITING_DIRECTION_PAUSE"; r->result_seq++;
                }
            }
        }
        return;
    }
    if (r->phase == AR_DROP_WAIT) {
        if (in->now_ms - r->phase_ms > DROP_HOLD_MS + 2u * SERVO_MOVE_TIMEOUT_MS + 2000u) {
            out->drop_cancel = true; halt(r, in, AR_FAULT, "DROP_COMPLETION_TIMEOUT"); out->fault = true; return;
        }
        if (in->drop_seq != r->drop_baseline_seq && r->game_drop) {
            r->game_drop = false;
            if (!in->drop_ok) {
                /* GP15 never moved the carriage: keep the tracked position. */
                game_note(r, "GAME_DROP_REFUSED_OR_ABORTED");
                result(r, AR_REFUSED, "GAME_DROP_REFUSED_OR_ABORTED"); return;
            }
            const uint8_t col = r->column;
            if (col >= 1u && col <= 3u && r->game_counts[col - 1u] < AUTO_RAIL_GAME_DROPS_PER_COLUMN)
                r->game_counts[col - 1u]++;
            r->manual_reference_ms = in->now_ms;
            result(r, AR_IDLE, "GAME_DROP_DONE_GATE_CLOSED");
            if (r->game_active && game_total(r) >= 3u * AUTO_RAIL_GAME_DROPS_PER_COLUMN) {
                r->game_home_pending = true;
                r->game_home_at_ms = in->now_ms + AUTO_RAIL_GAME_HOME_DELAY_MS;
                r->game_state = "HOMING_COUNTDOWN";
                game_note(r, "GAME_COMPLETE_RAIL_HOMING_SOON");
            } else game_note(r, "GAME_DROP_DONE");
            return;
        }
        if (in->drop_seq != r->drop_baseline_seq) {
            if (!in->drop_ok) { halt(r, in, AR_FAULT, "DROP_REFUSED_OR_ABORTED"); out->fault = true; return; }
            if (r->sequence_step) { r->phase = AR_PAUSE; r->phase_ms = in->now_ms; }
            else result(r, AR_ARRIVED, "ARRIVED_AND_DROP_CLOSED_BENCH_COUNTED");
        }
        return;
    }
    if (in->now_ms - r->started_ms >= move_wall_limit_ms(r)) {
        halt(r, in, AR_FAULT, "MOVE_TIMEOUT"); r->sequence_step = 0; out->fault = true; return;
    }
    bool new_echo = in->sonar_seq && in->sonar_seq != r->last_seq;
    if (new_echo) r->last_seq = in->sonar_seq;
    if (new_echo && echo_ok(in)) r->move_end_cm = in->sonar_cm;
    float error = r->target_cm - in->sonar_cm;
    uint8_t desired = error > 0.0f ? MOTOR_DIR_LEVEL_SONAR_INCREASE : !MOTOR_DIR_LEVEL_SONAR_INCREASE;
    if (r->phase == AR_DEADTIME) {
        if (in->now_ms - r->stop_ms >= MOTOR_REVERSE_DEADTIME_MS) {
            r->phase = AR_MOVING; r->start_cm = r->progress_cm = in->sonar_cm;
            r->progress_ms = in->now_ms;
        } else return;
    }
    if (r->phase == AR_MOVING || r->phase == AR_APPROACHING) {
        int sign = r->last_dir_level == 2 ? (desired == MOTOR_DIR_LEVEL_SONAR_INCREASE ? 1 : -1) :
                   (r->target_cm >= r->start_cm ? 1 : -1);
        if (new_echo) {
            float travel = (in->sonar_cm - r->start_cm) * sign;
            float progress = (in->sonar_cm - r->progress_cm) * sign;
            if (r->left_only) {
                if (travel < -AUTO_RAIL_SUPERVISED_WRONG_WAY_CM) {
                    if (++r->wrong_way_count >= AUTO_RAIL_SUPERVISED_WRONG_WAY_SAMPLES) {
                        halt(r, in, AR_FAULT, "WRONG_DIRECTION");
                        r->sequence_step = 0; out->fault = true; return;
                    }
                } else r->wrong_way_count = 0;
            } else if (travel < -AUTO_RAIL_WRONG_WAY_CM) {
                halt(r, in, AR_FAULT, "WRONG_DIRECTION"); r->sequence_step = 0; out->fault = true; return;
            }
            if (progress >= AUTO_RAIL_STALL_PROGRESS_CM) {
                r->progress_cm = in->sonar_cm; r->progress_ms = in->now_ms;
            }
        }
        uint8_t motion_level = sign > 0 ? MOTOR_DIR_LEVEL_SONAR_INCREASE : !MOTOR_DIR_LEVEL_SONAR_INCREASE;
        const ar_speed_cal_t *active_cal = &r->speed_cal[motion_level]
            [r->phase == AR_APPROACHING && r->use_approach_profile ? 0 : 1];
        uint32_t progress_window = (uint32_t)ceilf(1500.0f * AUTO_RAIL_STALL_PROGRESS_CM /
                                                   active_cal->cm_per_s);
        if (progress_window < AUTO_RAIL_STALL_WINDOW_MS) progress_window = AUTO_RAIL_STALL_WINDOW_MS;
        if (progress_window > AUTO_RAIL_STALL_MAX_WINDOW_MS) progress_window = AUTO_RAIL_STALL_MAX_WINDOW_MS;
        if (in->now_ms - r->progress_ms >= progress_window) {
            halt(r, in, AR_FAULT, "NO_SONAR_PROGRESS"); r->sequence_step = 0; out->fault = true; return;
        }
        float forward = error * sign;
        if (r->retreating && sign > 0) {
            halt(r, in, AR_FAULT, "RETREAT_DIRECTION_INVALID"); out->fault = true; return;
        }
        if (r->left_only && in->sonar_cm > COLUMN2_SONAR_CM + auto_rail_tolerance(2)) {
            halt(r, in, AR_FAULT, "LEFT_ONLY_ENVELOPE_EXCEEDED"); out->fault = true; return;
        }
        if (r->move_motor_on_ms >= r->planned_motor_on_ms && r->planned_motor_on_ms) {
            r->phase = AR_STOPPING; r->phase_ms = r->stop_ms = in->now_ms;
            r->stop_position_cm = in->sonar_cm;
            r->reason = "CALIBRATED_TIME_REACHED_PWM_OFF_VERIFY_PENDING"; r->result_seq++;
            return;
        }
        if (new_echo && forward <= MOTOR_SONAR_STOP_BAND_CM + r->planned_coast_cm) {
            r->phase = AR_STOPPING; r->phase_ms = r->stop_ms = in->now_ms;
            r->stop_position_cm = in->sonar_cm;
            return;
        }
        if (forward <= MOTION_APPROACH_CM && r->phase != AR_APPROACHING) {
            r->phase = AR_APPROACHING;
            r->progress_cm = in->sonar_cm;
            r->progress_ms = in->now_ms;
        }
        uint8_t level = sign > 0 ? MOTOR_DIR_LEVEL_SONAR_INCREASE : !MOTOR_DIR_LEVEL_SONAR_INCREASE;
        uint8_t requested = r->speed_cal[level]
            [r->phase == AR_APPROACHING && r->use_approach_profile ? 0 : 1].duty_pct;
        if (r->commanded_duty < requested) r->commanded_duty++;
        else if (r->commanded_duty > requested) r->commanded_duty--;
        out->duty = r->commanded_duty;
        out->dir_level = sign > 0 ? MOTOR_DIR_LEVEL_SONAR_INCREASE : !MOTOR_DIR_LEVEL_SONAR_INCREASE;
        r->last_dir_level = (uint8_t)out->dir_level;
        return;
    }
    if (r->phase == AR_STOPPING) {
        if (in->now_ms - r->phase_ms >= MOTION_SETTLE_MS) {
            r->phase = AR_VERIFY; r->verify_count = 0; r->phase_ms = in->now_ms;
        }
        return;
    }
    if (r->phase == AR_VERIFY && new_echo) {
        r->observed_coast_cm = fabsf(in->sonar_cm - r->stop_position_cm);
        if (fabsf(error) <= r->tolerance_cm && !in->gp18_high &&
            (RAIL_LIMIT_CONFIGURATION != RAIL_TWO_LIMITS || !in->home_high)) {
            if (!r->verify_count) r->verify_min_cm = r->verify_max_cm = in->sonar_cm;
            if (in->sonar_cm < r->verify_min_cm) r->verify_min_cm = in->sonar_cm;
            if (in->sonar_cm > r->verify_max_cm) r->verify_max_cm = in->sonar_cm;
            if (r->verify_max_cm - r->verify_min_cm > AUTO_RAIL_VERIFY_SPREAD_CM) {
                r->verify_count = 1;
                r->verify_min_cm = r->verify_max_cm = in->sonar_cm;
                return;
            }
            if (++r->verify_count >= MOTION_ALIGN_SAMPLES) {
                r->move_end_cm = in->sonar_cm;
                result(r, AR_ARRIVED, r->retreating ? "RETREATED_HOME_SONAR_ONLY_FAULT_LATCHED" :
                       r->left_only ? "ARRIVED_SUPERVISED_LEFT_ONLY_3_ECHOES" :
                       "ARRIVED_3_FRESH_ECHOES_MOTOR_OFF");
                r->retreating = false;
                if (r->drop_pending && r->column) {
                    r->phase = AR_DROP_WAIT; r->phase_ms = in->now_ms;
                    r->drop_baseline_seq = in->drop_seq;
                    out->drop_request = true; out->drop_column = r->column;
                    r->reason = "ARRIVED_MOTOR_OFF_REQUESTING_DROP"; r->result_seq++;
                } else if (r->sequence_step) { r->phase = AR_PAUSE; r->phase_ms = in->now_ms; }
            }
        } else {
            r->verify_count = 0;
            /* A time plan that misses cannot certify arrival or silently run a
             * second powered correction with the original spent plan. */
            result(r, AR_FAULT, r->left_only ? "POSITION_UNVERIFIED_LEFT_ONLY_NO_REVERSE" :
                   "POSITION_UNVERIFIED_AFTER_SETTLE");
            r->sequence_step = r->sequence_kind = 0;
            out->fault = true;
            return;
        }
    }
    if (r->phase == AR_PAUSE && in->now_ms - r->phase_ms >= AUTO_RAIL_SEQUENCE_PAUSE_MS) {
        if (r->sequence_step >= ((r->sequence_kind == 2 || r->sequence_kind == 4) ? 5u : 3u)) {
            r->sequence_step = r->sequence_kind = 0;
            result(r, AR_ARRIVED, r->subsystem_mode ? "SUBSYSTEM_SEQUENCE_COMPLETED" : "SEQUENCE_COMPLETED");
        } else {
            static const uint8_t full_next[] = {0, 2, 3, 2, 0};
            uint8_t next = (r->sequence_kind == 2 || r->sequence_kind == 4) ? full_next[r->sequence_step] :
                           r->sequence_step == 1 ? 3u : 2u;
            r->sequence_step++; r->drop_pending = r->subsystem_mode && next != 0; begin(r, in, next);
        }
    }
}
const char *auto_rail_phase_name(ar_phase_t p)
{
    static const char *const n[] = {"IDLE", "ARMED", "DEADTIME", "MOVING", "APPROACHING",
        "STOPPING", "VERIFY", "ARRIVED", "SENSOR_PAUSE", "PAUSE", "REFUSED", "FAULT", "STOPPED", "HOME_CHECK", "DROP_WAIT",
        "TIMED_DEADTIME", "TIMED_MOVING", "TIMED_DONE"};
    return (unsigned)p < sizeof n / sizeof n[0] ? n[p] : "INVALID";
}
