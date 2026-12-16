/* motion_safety.c - see motion_safety.h. PURE LOGIC. */
#include "motion_safety.h"
#include "tuning.h"
#include <math.h>
#include <string.h>

const char *ms_refuse_name(uint8_t code)
{
    switch ((ms_refuse_t)code) {
    case MS_REFUSE_NOT_CALIBRATED: return "manual HOME/columns or physical motor interlocks missing";
    case MS_REFUSE_NOT_HOMED: return "HOME not referenced";
    case MS_REFUSE_FAULT: return "fault latched";
    case MS_REFUSE_BUSY: return "motion/calibration busy or wrong state";
    case MS_REFUSE_GATES_OPEN: return "gate not closed";
    case MS_REFUSE_SONAR: return "sonar invalid or stale";
    case MS_REFUSE_INTO_LIMIT: return "GP18 HIGH (pressed or disconnected)";
    case MS_REFUSE_BAD_COLUMN: return "invalid column or target";
    case MS_REFUSE_CLEAR_UNSAFE: return "fault-clear guards not satisfied";
    case MS_REFUSE_CALIBRATING: return "calibration mode active";
    case MS_REFUSE_WITNESS_REQUIRED: return "run motion observe at HOME first";
    case MS_REFUSE_WITNESS_RANGE: return "manual outward echo change must be 2..6 cm in selected direction";
    case MS_REFUSE_SIGN_REQUIRED: return "sonar direction unset; complete motion observe and motion sign first";
    case MS_REFUSE_NO_NEW_SONAR: return "no fresh echo since witness";
    case MS_REFUSE_REFERENCE_REQUIRED: return "record HOME with motion reference first";
    case MS_REFUSE_MARK_RANGE: return "measured column outside 0.40..18 cm manual survey range";
    case MS_REFUSE_MARK_ORDER: return "column readings must increase outward and stay separated";
    case MS_REFUSE_UNSAFE: return "manual survey requires stopped HOMING/IDLE and GP18 LOW";
    case MS_REFUSE_UNSTABLE: return "three fresh echoes did not stabilize before timeout";
    case MS_REFUSE_UNRELIABLE_TARGET: return "HOME/C1 automatic target disabled: near sensor minimum and unverified stop distance";
    case MS_REFUSE_CONFIG_MISMATCH: return "manual survey differs from configured absolute sonar targets";
    default: return "unknown refusal";
    }
}
#include "sonar_motion.h"

/* ---------------- helpers ---------------- */

float ms_raw_to_x(float raw_cm) { return US_DISTANCE_SIGN * (raw_cm - US_HOME_RAW_CM); }
static float raw_to_x(const motion_safety_t *m, float raw_cm) { return m->cal.sign * (raw_cm - m->cal.home_raw); }

float ms_target_x(const motion_safety_t *m, int column)
{
    if (!m->cal.valid) return NAN;
    if (column == 0) return m->cal.home_x;
    if (column >= 1 && column <= 3) return m->cal.col_x[column - 1];
    return NAN;
}

float ms_column_target_cm(int column)
{
    switch (column) {
    case 1: return COLUMN_1_CM;
    case 2: return COLUMN_2_CM;
    case 3: return COLUMN_3_CM;
    default: return NAN;
    }
}

bool ms_is_moving_state(ms_state_t s)
{
    return s == MS_ACCELERATE || s == MS_CRUISE || s == MS_DECEL_ALIGN || s == MS_BACKOFF;
}

/* +1 = RIGHT, -1 = LEFT, for a positive/negative x error */
static int8_t dir_for_error(const motion_safety_t *m, float err)
{
    bool plus_x = err > 0.0f;
    bool right = m->cal.x_grows_right ? plus_x : !plus_x;
    return right ? 1 : -1;
}
/* +1 if moving in dir increases x */
static float x_sign_of_dir(const motion_safety_t *m, int8_t dir) { return ((dir > 0) == m->cal.x_grows_right) ? 1.0f : -1.0f; }
static char into_side(int8_t dir) { return dir > 0 ? 'R' : 'L'; }
static char away_side(int8_t dir) { return dir > 0 ? 'L' : 'R'; }
static bool raw_side(const ms_inputs_t *in, char s) { return s == 'R' ? in->raw_right : in->raw_left; }
static bool cond_side(const motion_safety_t *m, char s) { return s == 'R' ? m->cond_right : m->cond_left; }

static void emit(ms_outputs_t *out, uint8_t kind, uint8_t col, char side, uint8_t code, uint32_t bits, float x)
{
    if (out->n_evt >= MS_MAX_EVT) return;   /* at most 4 per tick; faults also go via new_faults */
    motion_evt_t *e = &out->evt[out->n_evt++];
    e->kind = kind; e->column = col; e->side = side; e->code = code; e->fault_bits = bits; e->x_cm = x;
}

static void go(motion_safety_t *m, ms_state_t s, uint32_t now) { m->st = s; m->since_ms = now; }

static void motor_off(motion_safety_t *m, uint32_t now)
{
    if (m->duty > 0) { m->stop_ms = now; m->last_dir = m->dir; }
    m->duty = 0;
}

static void latch(motion_safety_t *m, ms_outputs_t *out, uint32_t now, uint32_t bits)
{
    motor_off(m, now);
    uint32_t fresh = bits & ~m->faults;
    m->faults |= bits;
    out->new_faults |= bits;
    m->have_target = false;
    m->moving_home = false;
    m->aligned_col = 0;
    m->departing = 0;
    m->backoff_from = 0;
    if (m->st != MS_FAULT_LATCHED) go(m, MS_FAULT_LATCHED, now);
    if (fresh) emit(out, MEVT_FAULT, 0, 0, 0, fresh, m->x);
}

static void update_limit(bool raw, bool *cond, uint32_t *low_since, bool *prev_raw, uint32_t *count, uint32_t now)
{
    if (raw && !*prev_raw) (*count)++;
    *prev_raw = raw;
    if (raw) { *cond = true; *low_since = now; return; }       /* press: immediate */
    if (*cond && (uint32_t)(now - *low_since) >= LIMIT_RELEASE_STABLE_MS) *cond = false;
}

static void refuse(ms_outputs_t *out, ms_refuse_t why, uint8_t col, float x)
{
    emit(out, MEVT_REFUSED, col, 0, (uint8_t)why, 0, x);
}

/* Start (or restart after an overshoot) motion toward m->target_x. Returns the refuse reason. */
static ms_refuse_t begin_toward_target(motion_safety_t *m, const ms_inputs_t *in, uint32_t now)
{
    (void)in;
    float err = m->target_x - m->x;
    if (fabsf(err) <= m->cal.tol) {                    /* already there: just verify */
        m->align_count = 0;
        go(m, MS_VERIFY, now);
        return MS_REFUSE_NONE;
    }
    int8_t d = dir_for_error(m, err);
    if (cond_side(m, into_side(d))) return MS_REFUSE_INTO_LIMIT;
    if (cond_side(m, away_side(d))) { m->departing = away_side(d); m->depart_start_ms = now; }
    else m->departing = 0;
    if (m->last_dir != 0 && d != m->last_dir && (uint32_t)(now - m->stop_ms) < MOTOR_REVERSE_DEADTIME_MS) {
        m->pending_dir = d;
        go(m, MS_DEADTIME, now);
    } else {
        m->dir = d;
        m->duty = MOTOR_RAMP_PCT_PER_TICK;
        go(m, MS_ACCELERATE, now);
    }
    return MS_REFUSE_NONE;
}

static void start_move(motion_safety_t *m, const ms_inputs_t *in, ms_outputs_t *out, bool fresh, int col)
{
    uint32_t now = in->now_ms;
    float target = ms_target_x(m, col);
    if (col < 0 || col > 3 || isnan(target)) { refuse(out, MS_REFUSE_BAD_COLUMN, (uint8_t)col, m->x); return; }
    if (!in->gates_closed) { refuse(out, MS_REFUSE_GATES_OPEN, (uint8_t)col, m->x); return; }
    if (!fresh)            { refuse(out, MS_REFUSE_SONAR, (uint8_t)col, m->x); return; }
    m->target_x = target;
    m->target_col = (uint8_t)col;
    m->moving_home = (col == 0);
    m->have_target = true;
    m->backoff_from = 0;
    m->corrections = 0;
    m->aligned_col = 0;
    m->move_start_ms = now;
    ms_refuse_t r = begin_toward_target(m, in, now);
    if (r != MS_REFUSE_NONE) { m->have_target = false; refuse(out, r, (uint8_t)col, m->x); return; }
    emit(out, MEVT_MOVING, (uint8_t)col, 0, 0, 0, m->x);
}

static void limit_hit(motion_safety_t *m, ms_outputs_t *out, uint32_t now, char side)
{
    int8_t d = m->dir;
    motor_off(m, now);                                  /* SAME tick: no debounce on this path */
    out->stop_cause = side;
    emit(out, MEVT_LIMIT_HIT, m->target_col, side, 0, 0, m->x);
    if (m->moving_home && m->backoff_from == 0) {       /* guarded home return: back off once */
        m->backoff_from = side;
        m->pending_dir = (int8_t)-d;
        go(m, MS_DEADTIME, now);
        return;
    }
    latch(m, out, now, side == 'R' ? FAULT_LIMIT_RIGHT : FAULT_LIMIT_LEFT);
}

/* ---------------- public ---------------- */

void ms_init_cal(motion_safety_t *m, uint32_t now_ms, const ms_cal_t *cal)
{
    memset(m, 0, sizeof *m);
    m->cal = *cal;
    m->calibrated = cal->valid;
    m->x = NAN;
#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C
    /* MD10C uses an actual HOME echo and verified sensor orientation, never flash sonar placeholders. */
    cal_ms_invalid(&m->cal);
    m->calibrated = false;
    m->cal.sign = 0.0f;
    m->motor_last_ms = now_ms;
    go(m, MS_HOMING, now_ms);
#else
    go(m, cal->valid ? MS_HOMING : MS_CAL_REQUIRED, now_ms);
#endif
}

void ms_init(motion_safety_t *m, uint32_t now_ms, bool calibrated)
{
    ms_cal_t c;
    if (calibrated) cal_from_tuning(&c); else cal_ms_invalid(&c);
    ms_init_cal(m, now_ms, &c);
}

static bool parked(const motion_safety_t *m)
{
    return m->duty == 0 && !ms_is_moving_state(m->st) && !m->have_target &&
           m->st != MS_DEADTIME && m->st != MS_STOPPING && m->st != MS_VERIFY;
}

bool ms_set_cal(motion_safety_t *m, uint32_t now_ms, const ms_cal_t *cal)
{
    if (!parked(m)) return false;
    m->cal = *cal;
    m->calibrated = cal->valid;
    m->homed = false; m->homing_good = 0; m->x_valid = false; m->x = NAN; m->aligned_col = 0;
    if (m->st != MS_FAULT_LATCHED && m->st != MS_CALIBRATING) go(m, cal->valid ? MS_HOMING : MS_CAL_REQUIRED, now_ms);
    return true;
}

bool ms_can_enter_calibrating(const motion_safety_t *m)
{
#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C
    (void)m;
    return false; /* legacy two-end sonar calibration must never drive this rail */
#else
    return m->faults == 0 && parked(m) &&
           (m->st == MS_IDLE || m->st == MS_HOMING || m->st == MS_CAL_REQUIRED);
#endif
}

bool ms_enter_calibrating(motion_safety_t *m, uint32_t now_ms)
{
    if (!ms_can_enter_calibrating(m)) return false;
    m->duty = 0; m->aligned_col = 0; m->homed = false; m->homing_good = 0;
    go(m, MS_CALIBRATING, now_ms);
    return true;
}

void ms_exit_calibrating(motion_safety_t *m, uint32_t now_ms)
{
    if (m->st != MS_CALIBRATING) return;
    m->duty = 0; m->homed = false; m->homing_good = 0; m->x_valid = false;
    m->last_dir = 0;               /* cal_ctl enforced its own dead-time; it ends with PWM 0 */
    m->stop_ms = now_ms;
    go(m, m->cal.valid ? MS_HOMING : MS_CAL_REQUIRED, now_ms);
}

void ms_step(motion_safety_t *m, const ms_inputs_t *in, ms_outputs_t *out)
{
#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C
    sonar_motion_step(m, in, out);
    return;
#endif
    const uint32_t now = in->now_ms;
    memset(out, 0, sizeof *out);

    /* 1. limit conditioning (always) */
    update_limit(in->raw_left, &m->cond_left, &m->left_low_since, &m->prev_raw_left, &m->left_raw_triggers, now);
    update_limit(in->raw_right, &m->cond_right, &m->right_low_since, &m->prev_raw_right, &m->right_raw_triggers, now);

    /* 2. position from the sonar (each sequence number is used once) */
    bool moving = ms_is_moving_state(m->st);
    bool new_sample = in->sonar_present && in->sonar_seq != m->last_seq;
    bool new_valid = false, new_bad = false, jump = false;
    if (new_sample) {
        m->last_seq = in->sonar_seq;
        if (in->sonar_valid) {
            float x = raw_to_x(m, in->sonar_cm);
            if (x >= m->cal.rail_min_x && x <= m->cal.rail_max_x) {
                if (moving && m->x_valid) {
                    float dt_s = (float)(now - m->last_new_ms) / 1000.0f;
                    if (fabsf(x - m->x) > SONAR_MAX_SPEED_CM_S * dt_s + SONAR_JUMP_MARGIN_CM) jump = true;
                }
                m->x = x; m->x_valid = true; m->last_new_ms = now; new_valid = true;
            } else {
                m->x_valid = false; new_bad = true;
            }
        } else {
            m->x_valid = false; new_bad = true;
            if (in->sonar_status == US_ST_JUMP) jump = true;
        }
    }
    bool fresh = m->x_valid && in->sonar_age_ms <= SONAR_STALE_MS &&
                 (uint32_t)(now - m->last_new_ms) <= SONAR_STALE_MS;

    /* 3. global safety */
    if (in->raw_left && in->raw_right) latch(m, out, now, FAULT_BOTH_LIMITS);
    if (in->ext_faults && m->st != MS_FAULT_LATCHED) {   /* someone else latched a fault */
        motor_off(m, now);
        m->have_target = false; m->moving_home = false; m->aligned_col = 0;
        m->faults |= in->ext_faults;
        go(m, MS_FAULT_LATCHED, now);
        emit(out, MEVT_ABORTED, 0, 0, 0, in->ext_faults, m->x);
    }

    if (m->st != MS_FAULT_LATCHED && ms_is_moving_state(m->st)) {
        char into = into_side(m->dir), away = away_side(m->dir);
        if (raw_side(in, into)) {
            limit_hit(m, out, now, into);
        } else if (raw_side(in, away) && m->departing != away) {
            latch(m, out, now, FAULT_WRONG_END);         /* (re)activation behind us */
        } else if (!in->gates_closed) {
            latch(m, out, now, FAULT_GATE_OPEN);
        } else if (jump) {
            latch(m, out, now, FAULT_SONAR_JUMP);
        } else if (new_bad) {
            latch(m, out, now, FAULT_SONAR_INVALID);
        } else if (!fresh) {
            emit(out, MEVT_STALE_SONAR, m->target_col, 0, 0, FAULT_SONAR_STALE, m->x);
            latch(m, out, now, FAULT_SONAR_STALE);
        }
        if (m->st != MS_FAULT_LATCHED && m->departing) {
            if (!m->cond_left && m->departing == 'L') m->departing = 0;
            else if (!m->cond_right && m->departing == 'R') m->departing = 0;
            else if ((uint32_t)(now - m->depart_start_ms) > LIMIT_RELEASE_MAX_MS)
                latch(m, out, now, FAULT_LIMIT_STUCK);
        }
#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_SERVO_CR
        /* SERVO_CR build ONLY (team decision 2026-12-10): the default MD10C build behaves exactly as before the
         * MG996R work (no FAULT_STALL; the move timeout stays the no-progress backstop). docs/MD10C_DEFAULT_AUDIT.md */
        if (m->st != MS_FAULT_LATCHED) {               /* stall / no progress while powered */
            if (!m->stall_armed) {
                m->stall_armed = true; m->stall_ref_x = m->x; m->stall_ref_ms = now;
            } else if (new_valid && fabsf(m->x - m->stall_ref_x) >= STALL_MIN_PROGRESS_CM) {
                m->stall_ref_x = m->x; m->stall_ref_ms = now;
            } else if ((uint32_t)(now - m->stall_ref_ms) > STALL_WINDOW_MS) {
                latch(m, out, now, FAULT_STALL);
            }
        }
#endif
    } else {
        m->stall_armed = false;                         /* re-armed at the next entry into motion */
    }
    if (m->st != MS_FAULT_LATCHED && m->have_target &&
        (uint32_t)(now - m->move_start_ms) > MOTION_MOVE_TIMEOUT_MS)
        latch(m, out, now, FAULT_MOVE_TIMEOUT);

    /* 4. STOP (notification or command): never waits for anything */
    bool stop_cmd = in->has_cmd && in->cmd.kind == MCMD_STOP;
    if ((in->stop_now || stop_cmd) && m->st != MS_FAULT_LATCHED) {
        bool active = m->have_target || ms_is_moving_state(m->st);
        motor_off(m, now);
        if (active) {
            m->have_target = false; m->moving_home = false; m->aligned_col = 0; m->departing = 0;
            go(m, m->homed ? MS_IDLE : (m->cal.valid ? MS_HOMING : MS_CAL_REQUIRED), now);
            emit(out, MEVT_STOPPED, m->target_col, 0, 0, 0, m->x);
        }
    }
    const bool cmd = in->has_cmd && !stop_cmd;

    /* 5. state machine */
    switch (m->st) {
    case MS_CAL_REQUIRED:
        m->duty = 0;
        if (cmd) refuse(out, MS_REFUSE_NOT_CALIBRATED, in->cmd.column, m->x);
        break;

    case MS_HOMING:
        m->duty = 0;
        if (new_valid && fresh && !(in->raw_left && in->raw_right)) m->homing_good++;
        else if (new_bad) m->homing_good = 0;
        if (m->homing_good >= MOTION_ALIGN_SAMPLES) {
            m->homed = true;
            go(m, MS_IDLE, now);
            emit(out, MEVT_HOMED, 0, 0, 0, 0, m->x);
        } else if ((uint32_t)(now - m->since_ms) > HOMING_TIMEOUT_MS) {
            latch(m, out, now, FAULT_HOMING);
        }
        if (cmd) refuse(out, MS_REFUSE_NOT_HOMED, in->cmd.column, m->x);
        break;

    case MS_IDLE:
        m->duty = 0;
        if (cmd) {
            if (in->cmd.kind == MCMD_MOVE_COLUMN) start_move(m, in, out, fresh, in->cmd.column);
            else if (in->cmd.kind == MCMD_HOME) start_move(m, in, out, fresh, 0);
            else if (in->cmd.kind == MCMD_CLEAR_FAULT) emit(out, MEVT_FAULT_CLEARED, 0, 0, 0, 0, m->x);
        }
        break;

    case MS_ACCELERATE:
    case MS_CRUISE:
    case MS_DECEL_ALIGN: {
        if (cmd) refuse(out, MS_REFUSE_BUSY, in->cmd.column, m->x);   /* no re-targeting mid-move */
        float remaining = (m->target_x - m->x) * x_sign_of_dir(m, m->dir);
        if (remaining <= MOTION_STOP_BAND_CM) {           /* in band or overshot: cut PWM */
            motor_off(m, now);
            go(m, MS_STOPPING, now);
        } else if (remaining <= MOTION_APPROACH_CM) {
            if (m->st != MS_DECEL_ALIGN) go(m, MS_DECEL_ALIGN, now);
            m->duty = MOTOR_APPROACH_DUTY_PCT;
        } else if (m->st == MS_ACCELERATE) {
            uint8_t d = (uint8_t)(m->duty + MOTOR_RAMP_PCT_PER_TICK);
            if (d >= MOTOR_CRUISE_DUTY_PCT) { d = MOTOR_CRUISE_DUTY_PCT; go(m, MS_CRUISE, now); }
            m->duty = d;
        } else if (m->st == MS_CRUISE) {
            m->duty = MOTOR_CRUISE_DUTY_PCT;
        }
        break;
    }

    case MS_STOPPING:
        m->duty = 0;
        if (cmd) refuse(out, MS_REFUSE_BUSY, in->cmd.column, m->x);
        if ((uint32_t)(now - m->since_ms) >= MOTION_SETTLE_MS) { m->align_count = 0; go(m, MS_VERIFY, now); }
        break;

    case MS_VERIFY:
        m->duty = 0;
        if (cmd) refuse(out, MS_REFUSE_BUSY, in->cmd.column, m->x);
        if (new_bad) m->align_count = 0;
        if (new_valid && (uint32_t)(now - m->since_ms) > 0) {
            if (fabsf(m->target_x - m->x) <= m->cal.tol) {
                if (++m->align_count >= MOTION_ALIGN_SAMPLES) {
                    m->aligned_col = m->target_col;
                    m->have_target = false;
                    m->moving_home = false;
                    go(m, MS_IDLE, now);
                    emit(out, MEVT_ALIGNED, m->target_col, 0, 0, 0, m->x);
                }
            } else {
                m->align_count = 0;
                if (m->corrections >= MOTION_MAX_CORRECTIONS) {
                    latch(m, out, now, FAULT_NOT_ALIGNED);
                } else {
                    m->corrections++;
                    if (begin_toward_target(m, in, now) != MS_REFUSE_NONE)
                        latch(m, out, now, FAULT_NOT_ALIGNED);
                }
            }
        }
        break;

    case MS_DEADTIME:
        m->duty = 0;
        if (cmd) refuse(out, MS_REFUSE_BUSY, in->cmd.column, m->x);
        if ((uint32_t)(now - m->stop_ms) >= MOTOR_REVERSE_DEADTIME_MS) {
            m->dir = m->pending_dir;
            if (m->backoff_from && cond_side(m, m->backoff_from)) {
                m->departing = m->backoff_from;
                m->depart_start_ms = now;
                m->duty = MOTOR_BACKOFF_DUTY_PCT;
                go(m, MS_BACKOFF, now);
            } else {
                m->duty = MOTOR_RAMP_PCT_PER_TICK;
                go(m, MS_ACCELERATE, now);
            }
        }
        break;

    case MS_BACKOFF:
        if (cmd) refuse(out, MS_REFUSE_BUSY, in->cmd.column, m->x);
        m->duty = MOTOR_BACKOFF_DUTY_PCT;
        if (m->departing == 0) {                         /* released (stable): continue home */
            motor_off(m, now);
            if (begin_toward_target(m, in, now) != MS_REFUSE_NONE) latch(m, out, now, FAULT_LIMIT_STUCK);
        }
        break;

    case MS_FAULT_LATCHED:
        m->duty = 0;
        if (cmd) {
            if (in->cmd.kind == MCMD_CLEAR_FAULT) {
                bool safe = !(in->raw_left && in->raw_right) &&
                            (uint32_t)(now - m->stop_ms) >= MOTOR_REVERSE_DEADTIME_MS &&
                            (uint32_t)(now - m->since_ms) >= MOTOR_REVERSE_DEADTIME_MS;
                if (safe) {
                    m->faults = 0;
                    out->clear_faults = true;
                    m->homed = false;            /* position must be re-established */
                    m->homing_good = 0;
                    m->x_valid = false;
                    m->last_dir = 0;
                    go(m, m->cal.valid ? MS_HOMING : MS_CAL_REQUIRED, now);
                    emit(out, MEVT_FAULT_CLEARED, 0, 0, 0, 0, m->x);
                } else {
                    refuse(out, MS_REFUSE_CLEAR_UNSAFE, 0, m->x);
                }
            } else {
                refuse(out, MS_REFUSE_FAULT, in->cmd.column, m->x);
            }
        }
        break;

    case MS_CALIBRATING:                                 /* cal_ctl drives; game commands refused */
        m->duty = 0;
        if (cmd) refuse(out, MS_REFUSE_CALIBRATING, in->cmd.column, m->x);
        break;

    default:
        motor_off(m, now);
        latch(m, out, now, FAULT_SUPERVISOR);
        break;
    }

    /* 6. outputs: PWM is 0 in every non-moving state, whatever happened above */
    if (!ms_is_moving_state(m->st)) m->duty = 0;
    if (m->duty > MOTOR_MAX_DUTY_PCT) m->duty = MOTOR_MAX_DUTY_PCT;
    out->duty = m->duty;
    out->dir = m->duty ? m->dir : 0;
    uint8_t level_positive_x = m->cal.x_grows_right ? m->cal.dir_right_level : !m->cal.dir_right_level;
    out->dir_level = out->dir == 0 ? -1 : (int8_t)(out->dir > 0 ? level_positive_x : !level_positive_x);
}

const char *ms_state_name(ms_state_t s)
{
    static const char *const k[MS_STATE_COUNT] = {
        "CAL_REQUIRED", "HOMING", "IDLE", "ACCELERATE", "CRUISE", "DECEL_ALIGN", "STOPPING",
        "VERIFY", "DEADTIME", "BACKOFF", "FAULT_LATCHED", "CALIBRATING"
    };
    return (unsigned)s < MS_STATE_COUNT ? k[s] : "?";
}
