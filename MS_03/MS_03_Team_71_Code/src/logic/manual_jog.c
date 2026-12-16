#include "manual_jog.h"
#include "tuning.h"
#include <math.h>
#include <string.h>

static bool fresh(const jog_input_t *in)
{ return in->sonar_valid && in->sonar_age_ms <= SONAR_STALE_MS && isfinite(in->sonar_cm); }
static void state(manual_jog_t *j, jog_phase_t phase, const char *reason)
{ j->phase = phase; j->reason = reason; j->result_seq++; }
static void settle(manual_jog_t *j, const jog_input_t *in, const char *reason)
{
    j->pwm_off_cm = fresh(in) ? in->sonar_cm : j->end_cm;
    j->actual_duty = 0; j->settle_ms = in->now_ms;
    j->cooldown_until_ms = in->now_ms + JOG_SETTLE_MS;
    j->settle_samples = 0; j->settle_spread_cm = 0;
    j->require_release = true;
    state(j, JOG_SETTLING, reason);
}
void manual_jog_init(manual_jog_t *j)
{ memset(j, 0, sizeof *j); j->dir_level = -1; j->reason = "IDLE"; }
void manual_jog_step(manual_jog_t *j, const jog_input_t *in, jog_output_t *out)
{
    memset(out, 0, sizeof *out); out->dir_level = -1;
    if (in->cmd == JOG_CMD_STOP) {
        if (j->phase == JOG_MOVING) {
            settle(j, in, "BUTTON_RELEASE_OR_STOP");
            j->require_release = false;
        }
        /* STOP is idempotent: never erase a completed measurement on a late
         * browser release, STOP EVERYTHING, or duplicate USB command. */
        if (j->phase != JOG_SETTLING) return;
    }
    if (j->phase == JOG_SETTLING) {
        if (fresh(in) && in->sonar_seq && in->sonar_seq != j->last_seq) {
            j->last_seq = in->sonar_seq;
            if (j->settle_samples < 3u) j->settle_echo[j->settle_samples++] = in->sonar_cm;
            else { j->settle_echo[0] = j->settle_echo[1];
                   j->settle_echo[1] = j->settle_echo[2]; j->settle_echo[2] = in->sonar_cm; }
            if (j->settle_samples == 3u) {
                float a = j->settle_echo[0], b = j->settle_echo[1], c = j->settle_echo[2];
                float lo = fminf(a, fminf(b, c)), hi = fmaxf(a, fmaxf(b, c));
                j->settle_spread_cm = hi - lo;
                j->end_cm = a + b + c - lo - hi; /* robust three-echo median */
            } else j->end_cm = in->sonar_cm;
            j->delta_cm = j->end_cm - j->start_cm;
        }
        if (in->now_ms - j->settle_ms >= JOG_SETTLE_MS)
            state(j, JOG_STOPPED, j->reason);
        return;
    }
    if (j->phase == JOG_MOVING) {
        if (in->gp18_high || in->external_fault || !in->link_up || !in->actuator_safe || !fresh(in)) {
            j->actual_duty = 0; out->fault = in->gp18_high || in->external_fault || !fresh(in);
            state(j, JOG_FAULT, in->gp18_high ? "FAR_LIMIT_TRIGGERED" :
                  in->external_fault ? "LATCHED_FAULT" : !in->link_up ? "LINK_LOST" :
                  !in->actuator_safe ? "ACTUATOR_INTERLOCK" : "SONAR_INVALID_OR_STALE");
            return;
        }
        if (in->cmd == JOG_CMD_A || in->cmd == JOG_CMD_B) {
            int8_t requested_dir = in->cmd == JOG_CMD_A ? 0 : 1;
            if (requested_dir != j->dir_level || in->duty != j->requested_duty) {
                settle(j, in, "DIRECTION_OR_DUTY_CHANGE_REQUIRES_RELEASE"); return;
            }
            j->lease_ms = in->now_ms;
        }
        if (in->now_ms - j->lease_ms >= JOG_LEASE_MS) {
            settle(j, in, "LEASE_EXPIRED_STOP"); return;
        }
        if (in->sonar_seq && in->sonar_seq != j->last_seq) {
            j->last_seq = in->sonar_seq; j->end_cm = in->sonar_cm;
            j->delta_cm = j->end_cm - j->start_cm;
            if (in->sonar_cm < JOG_TRAVEL_MIN_CM || in->sonar_cm > JOG_TRAVEL_MAX_CM ||
                fabsf(j->delta_cm) >= JOG_MAX_DELTA_CM) {
                settle(j, in, "SOFTWARE_TRAVEL_BOUND_STOP"); return;
            }
            float expected_travel = j->delta_cm *
                (j->dir_level == MOTOR_DIR_LEVEL_SONAR_INCREASE ? 1.0f : -1.0f);
            if (expected_travel <= -JOG_WRONG_WAY_CM) {
                if (j->wrong_way_witnesses < JOG_WRONG_WAY_WITNESSES)
                    j->wrong_way_witnesses++;
                if (j->wrong_way_witnesses >= JOG_WRONG_WAY_WITNESSES) {
                    j->actual_duty = 0; out->fault = true;
                    state(j, JOG_FAULT, "SUSTAINED_OPPOSITE_SONAR_DIRECTION"); return;
                }
            } else j->wrong_way_witnesses = 0;
        }
        if (in->now_ms - j->start_ms >= JOG_MAX_ON_MS) {
            settle(j, in, "MAX_ON_TIME_STOP"); return;
        }
        if (in->now_ms - j->start_ms >= JOG_NO_PROGRESS_MS &&
            fabsf(j->delta_cm) < JOG_NO_PROGRESS_CM) {
            settle(j, in, "NO_CARRIAGE_PROGRESS"); return;
        }
        if (j->actual_duty < j->requested_duty) j->actual_duty++;
        out->duty = j->actual_duty; out->dir_level = j->dir_level;
        return;
    }
    if (in->cmd != JOG_CMD_A && in->cmd != JOG_CMD_B) return;
    if (j->require_release || j->phase == JOG_REFUSED || j->phase == JOG_FAULT) return;
    if (in->now_ms < j->cooldown_until_ms) {
        state(j, JOG_REFUSED, "RELEASE_SETTLE_REQUIRED"); return;
    }
    if (in->duty < JOG_DUTY_MIN_PCT || in->duty > JOG_DUTY_MAX_PCT ||
        in->duty % JOG_DUTY_STEP_PCT != 0) {
        state(j, JOG_REFUSED, "PWM_DUTY_OUT_OF_BOUNDS"); return;
    }
    if (!in->other_motor_idle || !in->actuator_safe || in->external_fault ||
        !in->link_up || in->gp18_high || !fresh(in)) {
        state(j, JOG_REFUSED, in->gp18_high ? "GP18_HIGH_OR_DISCONNECTED" :
              !fresh(in) ? "SONAR_INVALID_OR_STALE" : !in->link_up ? "LINK_DISCONNECTED" :
              in->external_fault ? "LATCHED_FAULT" : "MOTOR_OR_ACTUATOR_BUSY"); return;
    }
    if (in->sonar_cm < JOG_START_MIN_CM || in->sonar_cm > JOG_START_MAX_CM) {
        state(j, JOG_REFUSED, "START_IN_C2_INTERIOR_7_TO_12_CM_ONLY"); return;
    }
    j->dir_level = in->cmd == JOG_CMD_A ? 0 : 1;
    j->requested_duty = in->duty; j->actual_duty = 0;
    j->start_cm = j->end_cm = in->sonar_cm; j->delta_cm = 0.0f;
    j->start_ms = j->lease_ms = in->now_ms; j->last_seq = in->sonar_seq;
    j->motor_on_ms = 0; j->last_output_ms = in->now_ms;
    j->previous_output_duty = j->max_actual_duty = 0;
    j->wrong_way_witnesses = 0;
    state(j, JOG_MOVING, "STARTED_PWM_RAMP_SONAR_FEEDBACK");
}
void manual_jog_record_output(manual_jog_t *j, uint32_t now_ms, uint8_t actual_duty)
{
    if (!j->result_seq) return;
    if (j->previous_output_duty && now_ms >= j->last_output_ms)
        j->motor_on_ms += now_ms - j->last_output_ms;
    if (actual_duty > j->max_actual_duty) j->max_actual_duty = actual_duty;
    j->previous_output_duty = actual_duty;
    j->last_output_ms = now_ms;
}
const char *manual_jog_phase_name(jog_phase_t phase)
{
    static const char *const names[] = {"IDLE", "MOVING", "SETTLING", "STOPPED", "REFUSED", "FAULT"};
    return (unsigned)phase < sizeof names / sizeof names[0] ? names[phase] : "INVALID";
}
