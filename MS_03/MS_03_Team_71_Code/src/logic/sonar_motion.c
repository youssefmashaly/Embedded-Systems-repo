#include "sonar_motion.h"
#include "tuning.h"
#include <float.h>
#include <math.h>
#include <string.h>

static void emit(ms_outputs_t *o, uint8_t kind, uint8_t col, uint8_t code, uint32_t bits, float x)
{
    if (o->n_evt < MS_MAX_EVT)
        o->evt[o->n_evt++] = (motion_evt_t){ kind, col, 0, code, bits, x };
}

static void off(motion_safety_t *m, uint32_t now)
{
    if (m->duty) { m->last_dir = m->dir; m->stop_ms = now; }
    m->duty = 0;
}

static void fault(motion_safety_t *m, ms_outputs_t *o, uint32_t now, uint32_t bits)
{
    off(m, now);
    if (!(m->faults & bits)) emit(o, MEVT_FAULT, 0, 0, bits, m->x);
    m->faults |= bits;
    o->new_faults |= bits;
    m->have_target = false;
    m->aligned_col = 0;
    m->homed = false;
    m->reference_requested = false;
    m->mark_requested = 0;
    m->marks_mask = 0;
    m->survey_matches_nominals = false;
    m->st = MS_FAULT_LATCHED;
    m->since_ms = now;
}

static void refuse(motion_safety_t *m, ms_outputs_t *o, uint8_t code, uint8_t col)
{
    emit(o, MEVT_REFUSED, col, code, 0, m->x);
}

static bool fresh(const motion_safety_t *m, const ms_inputs_t *in)
{
    return m->x_valid && in->sonar_present && in->sonar_valid &&
           in->sonar_age_ms <= SONAR_STALE_MS && in->now_ms - m->last_new_ms <= SONAR_STALE_MS;
}

static bool sensor_ready(const motion_safety_t *m, const ms_inputs_t *in)
{
    return in->sonar_present && in->sonar_valid &&
           in->sonar_age_ms <= SONAR_STALE_MS &&
           in->now_ms - m->last_new_ms <= SONAR_STALE_MS &&
           isfinite(m->filtered_cm) && m->filtered_cm >= US_MIN_CM && m->filtered_cm <= US_MAX_CM;
}

static float configured_column_echo(uint8_t col)
{
    static const float echo[3] = { COLUMN1_SONAR_CM, COLUMN2_SONAR_CM, COLUMN3_SONAR_CM };
    return col >= 1 && col <= 3 ? echo[col - 1u] : NAN;
}
static float configured_tolerance(uint8_t col)
{
    return col == 1 ? MOTOR_SONAR_C1_TOLERANCE_CM :
           col == 2 ? MOTOR_SONAR_C2_TOLERANCE_CM :
           col == 3 ? MOTOR_SONAR_C3_TOLERANCE_CM : MOTOR_SONAR_HOME_TOLERANCE_CM;
}

static bool survey_matches_nominals(const motion_safety_t *m)
{
    if (m->marks_mask != 7u || fabsf(m->cal.home_raw - HOME_SONAR_CM) > MOTOR_SONAR_CONFIG_MATCH_CM)
        return false;
    for (uint8_t col = 1; col <= 3; ++col) {
        float measured_echo = m->cal.home_raw + m->cal.sign * m->cal.col_x[col - 1u];
        if (!isfinite(measured_echo) ||
            fabsf(measured_echo - configured_column_echo(col)) > MOTOR_SONAR_CONFIG_MATCH_CM)
            return false;
    }
    return true;
}

static void start_drive(motion_safety_t *m, uint32_t now)
{
    float err = m->target_x - m->x;
    int8_t d = err > 0.0f ? 1 : -1;
    m->pending_dir = d;
    if (m->last_dir && d != m->last_dir && now - m->stop_ms < MOTOR_REVERSE_DEADTIME_MS) {
        m->st = MS_DEADTIME;
        m->duty = 0;
    } else {
        m->dir = d;
        m->duty = MOTOR_RAMP_PCT_PER_TICK;
        m->st = MS_ACCELERATE;
    }
    m->since_ms = now;
    m->stall_ref_x = m->x;
    m->stall_ref_ms = now;
}

static void start_move(motion_safety_t *m, const ms_inputs_t *in, ms_outputs_t *o, uint8_t col)
{
    if (col > 3) { refuse(m, o, MS_REFUSE_BAD_COLUMN, col); return; }
    if (!m->homed || !m->cal.valid || m->marks_mask != 7u) {
        refuse(m, o, MS_REFUSE_NOT_CALIBRATED, col); return;
    }
    if (!m->survey_matches_nominals) { refuse(m, o, MS_REFUSE_CONFIG_MISMATCH, col); return; }
    if (!m->calibrated) { refuse(m, o, MS_REFUSE_NOT_CALIBRATED, col); return; }
    if ((col == 0 || col == 1) && !MOTOR_SONAR_NEAR_TARGETS_VERIFIED) {
        refuse(m, o, MS_REFUSE_UNRELIABLE_TARGET, col); return;
    }
    if (!fresh(m, in)) { refuse(m, o, MS_REFUSE_SONAR, col); return; }
    if (!in->gates_closed) { refuse(m, o, MS_REFUSE_GATES_OPEN, col); return; }
    if (in->raw_right || in->raw_left) { refuse(m, o, MS_REFUSE_INTO_LIMIT, col); return; }
    /* cal.x is relative to the captured HOME; columns are persisted ABSOLUTE echoes.
     * target-current == sign * (configured_echo-current_filtered_echo): no double HOME offset. */
    float target = col == 0 ? 0.0f : m->cal.sign * (configured_column_echo(col) - m->cal.home_raw);
    if (!isfinite(target) || target < 0.0f || target > MOTOR_SOFTWARE_MAX_CM) {
        refuse(m, o, MS_REFUSE_BAD_COLUMN, col); return;
    }
    m->target_x = target;
    m->cal.tol = configured_tolerance(col);
    m->target_col = col;
    m->moving_home = col == 0;
    m->have_target = true;
    m->aligned_col = 0;
    m->home_estimated = false;
    m->move_start_ms = in->now_ms;
    m->motor_on_ms = 0;
    m->corrections = 0;
    m->align_count = 0;
    emit(o, MEVT_MOVING, col, 0, 0, m->x);
    if (fabsf(target - m->x) <= m->cal.tol) {
        m->st = MS_STOPPING; m->since_ms = in->now_ms; /* no unnecessary PWM */
    } else start_drive(m, in->now_ms);
}

static void home_capture(motion_safety_t *m, const ms_inputs_t *in, ms_outputs_t *o,
                         bool new_sample, bool new_valid)
{
    if (!m->reference_requested || m->st != MS_HOMING) return;
    if (in->now_ms - m->since_ms > HOMING_TIMEOUT_MS) {
        m->reference_requested = false;
        fault(m, o, in->now_ms, FAULT_HOMING);
        return;
    }
    if (new_sample && !new_valid) m->homing_good = 0;
    if (!new_valid) return;
    float d = m->filtered_cm;
    if (m->homing_good == 0) { m->home_min_cm = d; m->home_max_cm = d; m->home_sum_cm = 0.0f; }
    if (d < m->home_min_cm) m->home_min_cm = d;
    if (d > m->home_max_cm) m->home_max_cm = d;
    if (m->home_max_cm - m->home_min_cm > HOME_CAL_SPREAD_CM) {
        m->homing_good = 0;
        m->home_min_cm = m->home_max_cm = d;
        m->home_sum_cm = 0.0f;
    }
    m->home_sum_cm += d;
    if (++m->homing_good < MOTION_ALIGN_SAMPLES) return;
    m->cal.home_raw = m->home_sum_cm / (float)MOTION_ALIGN_SAMPLES;
    m->cal.home_x = 0.0f;
    /* Manual survey is required; the persisted absolute echoes remain motion targets. */
    for (unsigned i = 0; i < 3; ++i) m->cal.col_x[i] = NAN;
    m->marks_mask = 0;
    m->cal.tol = MOTOR_SONAR_ALIGN_TOLERANCE_CM;
    m->cal.dir_right_level = MOTOR_DIR_LEVEL_RIGHT;
    m->cal.x_grows_right = false; /* installed MD10C: absolute echo grows toward physical LEFT */
    m->cal.rail_min_x = -MOTOR_TRAVEL_MARGIN_CM;
    m->cal.rail_max_x = MOTOR_SOFTWARE_MAX_CM + MOTOR_TRAVEL_MARGIN_CM;
    m->cal.valid = true;
    m->survey_matches_nominals = false;
    m->calibrated = false; /* all three physical column marks AND motor interlocks still required */
    m->x = m->cal.sign * (d - m->cal.home_raw);
    m->x_valid = true;
    m->homed = true;
    m->estimated = true; /* an echo measurement is not an independent HOME switch */
    m->home_estimated = true;
    m->reference_requested = false;
    m->st = MS_IDLE;
    emit(o, MEVT_REFERENCE_CAPTURED, 0, 0, 0, m->cal.home_raw);
}

static void mark_capture(motion_safety_t *m, const ms_inputs_t *in, ms_outputs_t *o,
                         bool new_sample, bool new_valid)
{
    if (!m->mark_requested || m->st != MS_IDLE) return;
    if (in->now_ms - m->since_ms > HOMING_TIMEOUT_MS) {
        uint8_t col = m->mark_requested; m->mark_requested = 0;
        refuse(m, o, MS_REFUSE_UNSTABLE, col);
        return;
    }
    if (new_sample && !new_valid) m->homing_good = 0;
    if (!new_valid) return;
    float d = m->filtered_cm;
    if (m->homing_good == 0) { m->home_min_cm = m->home_max_cm = d; m->home_sum_cm = 0.0f; }
    if (d < m->home_min_cm) m->home_min_cm = d;
    if (d > m->home_max_cm) m->home_max_cm = d;
    if (m->home_max_cm - m->home_min_cm > HOME_CAL_SPREAD_CM) {
        m->homing_good = 0; m->home_min_cm = m->home_max_cm = d; m->home_sum_cm = 0.0f;
    }
    m->home_sum_cm += d;
    if (++m->homing_good < MOTION_ALIGN_SAMPLES) return;
    uint8_t col = m->mark_requested;
    m->mark_requested = 0;
    float x = m->cal.sign * (m->home_sum_cm / (float)MOTION_ALIGN_SAMPLES - m->cal.home_raw);
    if (!isfinite(x) || x < MOTOR_SONAR_MARK_MIN_X_CM || x > MOTOR_SOFTWARE_MAX_CM) {
        refuse(m, o, MS_REFUSE_MARK_RANGE, col); return;
    }
    /* Column marks must remain separated by twice the current alignment tolerance. */
    for (unsigned i = 0; i < 3; ++i) {
        if (!(m->marks_mask & (1u << i)) || i == col - 1u) continue;
        if ((i < col - 1u && x - m->cal.col_x[i] < 2.0f * MOTOR_SONAR_ALIGN_TOLERANCE_CM) ||
            (i > col - 1u && m->cal.col_x[i] - x < 2.0f * MOTOR_SONAR_ALIGN_TOLERANCE_CM)) {
            refuse(m, o, MS_REFUSE_MARK_ORDER, col); return;
        }
    }
    m->cal.col_x[col - 1u] = x;
    m->marks_mask |= (uint8_t)(1u << (col - 1u));
    m->survey_matches_nominals = survey_matches_nominals(m);
    m->calibrated = m->survey_matches_nominals && MOTOR_DIRECTION_VERIFIED != 0 &&
                    MOTOR_END_PROTECTION_VERIFIED != 0 && MOTOR_SONAR_TARGETS_VERIFIED != 0;
    emit(o, MEVT_COLUMN_MARKED, col, 0, 0, x);
    if (m->calibrated) emit(o, MEVT_HOMED, 0, 0, 0, m->x);
}

void sonar_motion_step(motion_safety_t *m, const ms_inputs_t *in, ms_outputs_t *o)
{
    const uint32_t now = in->now_ms;
    memset(o, 0, sizeof *o);
    uint32_t dt = now - m->motor_last_ms;
    m->motor_last_ms = now;
    if (m->duty) m->motor_on_ms += dt; /* watchdog statistic only; x comes solely from sonar */

    bool new_sample = in->sonar_present && in->sonar_seq != m->last_seq;
    bool new_valid = new_sample && in->sonar_valid && in->sonar_age_ms <= SONAR_STALE_MS &&
                     isfinite(in->sonar_cm) && in->sonar_cm >= US_MIN_CM && in->sonar_cm <= US_MAX_CM;
    if (new_sample) {
        m->last_seq = in->sonar_seq;
        m->raw_cm = in->sonar_raw_cm;
        if (new_valid) {
            m->filtered_cm = in->sonar_cm;
            m->last_new_ms = now;
            if (m->cal.valid) {
                m->x = m->cal.sign * (m->filtered_cm - m->cal.home_raw);
                m->x_valid = isfinite(m->x);
            }
        }
    }
    if (in->raw_right && !m->prev_raw_right) m->right_raw_triggers++;
    if (in->raw_left && !m->prev_raw_left) m->left_raw_triggers++;
    m->prev_raw_right = in->raw_right;
    m->prev_raw_left = in->raw_left;
    m->cond_left = in->raw_left;
    m->cond_right = in->raw_right;
    if (in->raw_right && m->st != MS_FAULT_LATCHED) {
        if (m->duty) { o->stop_cause = 'R'; emit(o, MEVT_LIMIT_HIT, m->target_col, 0, 0, m->x); }
        fault(m, o, now, FAULT_LIMIT_RIGHT); /* physical press and open NC wire are indistinguishable */
    }
    if (in->raw_left && m->st != MS_FAULT_LATCHED)
        fault(m, o, now, FAULT_LIMIT_LEFT); /* GP20 NC open wire is a fault, never an arrival */
    if (in->ext_faults && m->st != MS_FAULT_LATCHED) fault(m, o, now, in->ext_faults);
    if (m->st != MS_FAULT_LATCHED && m->cal.valid && m->x_valid &&
        (m->x < -MOTOR_TRAVEL_MARGIN_CM || m->x > MOTOR_SOFTWARE_MAX_CM + MOTOR_TRAVEL_MARGIN_CM))
        fault(m, o, now, FAULT_SONAR_INVALID);
    if (m->st != MS_FAULT_LATCHED && (ms_is_moving_state(m->st) || m->st == MS_DEADTIME || m->st == MS_STOPPING || m->st == MS_VERIFY)) {
        if (new_sample && !new_valid) fault(m, o, now, FAULT_SONAR_INVALID);
        else if (!fresh(m, in)) fault(m, o, now, FAULT_SONAR_STALE);
        else if (!in->gates_closed) fault(m, o, now, FAULT_GATE_OPEN);
    }
    if (m->st != MS_FAULT_LATCHED && m->have_target &&
        (m->motor_on_ms >= MOTOR_MAX_ON_MS || now - m->move_start_ms >= MOTION_MOVE_TIMEOUT_MS))
        fault(m, o, now, FAULT_MOVE_TIMEOUT);

    bool stop = in->stop_now || (in->has_cmd && in->cmd.kind == MCMD_STOP);
    if (stop && m->st != MS_FAULT_LATCHED) {
        bool active = m->have_target || m->reference_requested || m->mark_requested;
        off(m, now); m->have_target = false; m->aligned_col = 0;
        m->reference_requested = false; m->mark_requested = 0;
        if (active) { m->st = MS_IDLE; emit(o, MEVT_STOPPED, m->target_col, 0, 0, m->x); }
    }
    home_capture(m, in, o, new_sample, new_valid);
    mark_capture(m, in, o, new_sample, new_valid);

    if (m->st == MS_ACCELERATE || m->st == MS_CRUISE || m->st == MS_DECEL_ALIGN) {
        float err = m->target_x - m->x;
        float forward = err * (float)m->dir;
        float cut = MOTOR_SONAR_STOP_BAND_CM + MOTOR_COAST_CM;
        if (forward <= cut) {
            off(m, now); m->st = MS_STOPPING; m->since_ms = now;
        } else if (forward <= MOTION_APPROACH_CM) {
            m->duty = MOTOR_APPROACH_DUTY_PCT; m->st = MS_DECEL_ALIGN;
        } else if (m->st == MS_ACCELERATE) {
            unsigned d = (unsigned)m->duty + MOTOR_RAMP_PCT_PER_TICK;
            m->duty = d >= MOTOR_CRUISE_DUTY_PCT ? MOTOR_CRUISE_DUTY_PCT : (uint8_t)d;
            if (m->duty == MOTOR_CRUISE_DUTY_PCT) m->st = MS_CRUISE;
        }
        if (new_valid) {
            float progress = (m->x - m->stall_ref_x) * (float)m->dir;
            if (progress >= STALL_MIN_PROGRESS_CM) { m->stall_ref_x = m->x; m->stall_ref_ms = now; }
            else if (progress < -SONAR_JUMP_MARGIN_CM) fault(m, o, now, FAULT_SONAR_JUMP);
        }
        if (m->st != MS_FAULT_LATCHED && ms_is_moving_state(m->st) && now - m->stall_ref_ms > STALL_WINDOW_MS)
            fault(m, o, now, FAULT_STALL);
    }
    if (m->st == MS_DEADTIME && now - m->stop_ms >= MOTOR_REVERSE_DEADTIME_MS) {
        m->dir = m->pending_dir; m->duty = MOTOR_RAMP_PCT_PER_TICK;
        m->st = MS_ACCELERATE; m->stall_ref_x = m->x; m->stall_ref_ms = now;
    }
    if (m->st == MS_STOPPING && now - m->since_ms >= MOTION_SETTLE_MS) {
        m->st = MS_VERIFY; m->align_count = 0; m->verify_last_seq = m->last_seq;
    }
    if (m->st == MS_VERIFY && new_valid && m->last_seq != m->verify_last_seq) {
        m->verify_last_seq = m->last_seq;
        if (fabsf(m->target_x - m->x) <= m->cal.tol) {
            if (++m->align_count >= MOTION_ALIGN_SAMPLES) {
                uint8_t col = m->target_col;
                m->have_target = false; m->moving_home = false; m->st = MS_IDLE;
                if (col == 0) {
                    m->home_estimated = true; m->aligned_col = 0;
                    emit(o, MEVT_HOME_ESTIMATED, 0, 0, 0, m->x);
                } else {
                    m->aligned_col = col; emit(o, MEVT_ALIGNED, col, 0, 0, m->x);
                }
            }
        } else if (fabsf(m->target_x - m->x) <= m->cal.tol + MOTOR_SONAR_HYSTERESIS_CM) {
            /* Edge jitter preserves verification progress but never declares arrival. */
        } else if (m->corrections++ >= MOTION_MAX_CORRECTIONS) {
            fault(m, o, now, FAULT_NOT_ALIGNED);
        } else {
            m->align_count = 0; start_drive(m, now);
        }
    }

    if (in->has_cmd && !stop) {
        uint8_t kind = in->cmd.kind;
        if (m->st == MS_FAULT_LATCHED) {
            if (kind == MCMD_CLEAR_FAULT && !in->raw_right && in->gates_closed &&
                !(in->ext_faults & ~m->faults) && now - m->stop_ms >= MOTOR_REVERSE_DEADTIME_MS &&
                now - m->since_ms >= MOTOR_REVERSE_DEADTIME_MS) {
                m->faults = 0; o->clear_faults = true; m->homed = false; m->x_valid = false;
                m->cal.valid = false; m->cal.sign = 0.0f; m->calibrated = false;
                m->witness_valid = false; m->mark_requested = 0; m->marks_mask = 0;
                m->survey_matches_nominals = false; m->st = MS_HOMING;
                emit(o, MEVT_FAULT_CLEARED, 0, 0, 0, m->x);
            } else refuse(m, o, MS_REFUSE_CLEAR_UNSAFE, 0);
        } else if (kind == MCMD_SENSOR_OBSERVE) {
            if (m->st != MS_HOMING || m->duty || m->have_target || in->raw_right)
                refuse(m, o, MS_REFUSE_UNSAFE, 0);
            else if (!sensor_ready(m, in)) refuse(m, o, MS_REFUSE_SONAR, 0);
            else {
                m->witness_cm = m->filtered_cm; m->witness_seq = m->last_seq;
                m->witness_valid = true; m->cal.sign = 0.0f;
                emit(o, MEVT_STOPPED, 0, 0, 0, m->witness_cm);
            }
        } else if (kind == MCMD_SET_SONAR_SIGN) {
            if (m->st != MS_HOMING || m->duty || m->have_target || in->raw_right)
                refuse(m, o, MS_REFUSE_UNSAFE, 0);
            else if (!m->witness_valid) refuse(m, o, MS_REFUSE_WITNESS_REQUIRED, 0);
            else if (!sensor_ready(m, in)) refuse(m, o, MS_REFUSE_SONAR, 0);
            else if (m->last_seq == m->witness_seq) refuse(m, o, MS_REFUSE_NO_NEW_SONAR, 0);
            else if (in->cmd.column != 1 && in->cmd.column != 2) refuse(m, o, MS_REFUSE_SONAR, 0);
            else {
                float delta = m->filtered_cm - m->witness_cm;
                float sign = in->cmd.column == 1 ? 1.0f : -1.0f;
                if (delta * sign >= SONAR_WITNESS_MIN_CM && delta * sign <= SONAR_WITNESS_MAX_CM) {
                    m->cal.sign = sign; m->witness_valid = false;
                    emit(o, MEVT_STOPPED, 0, 0, 0, delta);
                } else refuse(m, o, MS_REFUSE_WITNESS_RANGE, 0);
            }
        } else if (kind == MCMD_REFERENCE) {
            if (m->st != MS_HOMING || m->duty || m->have_target || in->raw_right)
                refuse(m, o, MS_REFUSE_UNSAFE, 0);
            else if (m->cal.sign == 0.0f) refuse(m, o, MS_REFUSE_SIGN_REQUIRED, 0);
            else if (!sensor_ready(m, in)) refuse(m, o, MS_REFUSE_SONAR, 0);
            else { m->reference_requested = true; m->homing_good = 0; m->since_ms = now; }
        } else if (kind == MCMD_MARK_COLUMN) {
            if (!m->homed || !m->cal.valid) refuse(m, o, MS_REFUSE_REFERENCE_REQUIRED, in->cmd.column);
            else if (m->st != MS_IDLE || m->duty || m->have_target || m->mark_requested || m->calibrated ||
                     in->raw_right) refuse(m, o, MS_REFUSE_UNSAFE, in->cmd.column);
            else if (!fresh(m, in)) refuse(m, o, MS_REFUSE_SONAR, in->cmd.column);
            else if (in->cmd.column < 1 || in->cmd.column > 3) refuse(m, o, MS_REFUSE_BAD_COLUMN, in->cmd.column);
            else { m->mark_requested = in->cmd.column; m->homing_good = 0; m->since_ms = now; }
        } else if ((kind == MCMD_MOVE_COLUMN || kind == MCMD_HOME) && m->st == MS_IDLE) {
            start_move(m, in, o, kind == MCMD_HOME ? 0 : in->cmd.column);
        } else if (kind != MCMD_CLEAR_FAULT) refuse(m, o, MS_REFUSE_BUSY, in->cmd.column);
    }
    if (!ms_is_moving_state(m->st)) m->duty = 0;
    if (m->duty > MOTOR_MAX_DUTY_PCT) m->duty = MOTOR_MAX_DUTY_PCT;
    o->duty = m->duty;
    o->dir = m->duty ? m->dir : 0;
    o->dir_level = m->duty ? (int8_t)(m->dir > 0 ? MOTOR_DIR_LEVEL_SONAR_INCREASE : !MOTOR_DIR_LEVEL_SONAR_INCREASE) : -1;
}
