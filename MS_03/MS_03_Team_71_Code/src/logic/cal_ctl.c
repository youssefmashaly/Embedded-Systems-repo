/* cal_ctl.c - see cal_ctl.h. PURE LOGIC: no hardware, no RTOS, no printf (replies are built with
 * vsnprintf into the output struct; Diagnostics prints them). */
#include "cal_ctl.h"
#include "tuning.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void reply(cc_outputs_t *o, bool ok, const char *fmt, ...)
{
    if (o->n_reply >= CC_MAX_REPLY) return;
    cc_reply_t *r = &o->reply[o->n_reply++];
    r->ok = ok;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->text, sizeof r->text, fmt, ap);
    va_end(ap);
}

static void go(cc_t *c, cc_state_t s, uint32_t now) { c->st = s; c->since = now; }
bool cc_active(const cc_t *c) { return c->st != CC_OFF; }
bool cc_moving(const cc_t *c) { return c->duty != 0; }

void cc_init(cc_t *c)
{
    memset(c, 0, sizeof *c);
    c->level = c->pending_level = -1;
    c->last_level = -2;
    cal_values_init(&c->draft);
    c->neutral_us = SERVO_NEUTRAL_DEFAULT_US;
    c->deadband_us = SERVO_DEADBAND_DEFAULT_US;
}

static void motor_off(cc_t *c, uint32_t now)
{
    if (c->duty) { c->stop_ms = now; c->last_level = c->level; }
    c->duty = 0;
    c->level = -1;
}

static int8_t level_for(const cc_t *c, bool right)
{
    uint8_t rl = c->map_known ? c->map_right_level : (CAL_UNMAPPED_RIGHT_LEVEL ? 1u : 0u);
    return (int8_t)(right ? rl : !rl);
}
static char side_for_level(const cc_t *c, int8_t level)
{
    if (!c->map_known) return 0;
    return (uint8_t)level == c->map_right_level ? 'R' : 'L';
}
static bool raw_side(const cc_inputs_t *in, char s) { return s == 'R' ? in->raw_right : in->raw_left; }

/* A HIGH limit that is not the side we are (still) departing. */
static char blocking_limit(const cc_t *c, const cc_inputs_t *in)
{
    if (in->raw_right && !(c->depart == 'R' && !c->depart_released)) return 'R';
    if (in->raw_left && !(c->depart == 'L' && !c->depart_released)) return 'L';
    return 0;
}

static void begin_drive(cc_t *c, uint32_t now)
{
    c->level = c->pending_level;
    c->duty = CAL_JOG_DUTY_PCT;
    go(c, c->after_deadtime, now);
    switch (c->st) {
    case CC_JOG:         c->drive_end = now + CAL_JOG_PULSE_MS; c->cont_start = now; break;
    case CC_FIND_DRIVE:  c->drive_end = now + CAL_FIND_STEP_MS; break;
    case CC_FIND_BACKOFF: c->drive_end = now + CAL_FIND_LEG_TIMEOUT_MS; break;
    default: break;
    }
}

/* Drive `level` (after the real dead-time when GP17 changes or is unknown), leaving side `depart`. */
static void drive(cc_t *c, uint32_t now, int8_t level, cc_state_t next, char depart)
{
    c->pending_level = level;
    c->after_deadtime = next;
    c->depart = depart;
    c->depart_released = (depart == 0);
    c->drive_ms_departing = 0;
    bool wait = c->last_level != level && (uint32_t)(now - c->stop_ms) < MOTOR_REVERSE_DEADTIME_MS;
    if (wait) go(c, CC_DEADTIME, now); else begin_drive(c, now);
}

static void samp_reset(cc_t *c, uint32_t now) { c->n_samp = 0; c->s_sum = 0; c->s_min = INFINITY; c->s_max = -INFINITY; c->samp_start = now; }
static void samp_add(cc_t *c, float v)
{
    c->n_samp++; c->s_sum += v;
    if (v < c->s_min) c->s_min = v;
    if (v > c->s_max) c->s_max = v;
}

static void abort_find(cc_t *c, uint32_t now, cc_outputs_t *out, const char *why)
{
    motor_off(c, now);
    c->aborts++;
    go(c, CC_IDLE, now);
    reply(out, false, "findends ABORTED: %s (motor stopped; nothing changed)", why);
}

void cc_force_off(cc_t *c, uint32_t now, const char *why, cc_outputs_t *out)
{
    motor_off(c, now);
    if (c->st != CC_OFF) {
        go(c, CC_OFF, now);
        out->exit_cal = true;
        reply(out, false, "calibration mode OFF: %s", why);
    }
}

static void start_mode(cc_t *c, const cc_inputs_t *in, bool fresh, cc_outputs_t *out)
{
    uint32_t now = in->now_ms;
    if (in->faults)        { reply(out, false, "cal start refused: fault latched (0x%lx) - clear it first", (unsigned long)in->faults); return; }
    if (!in->ms_ready)     { reply(out, false, "cal start refused: motor not idle/parked"); return; }
    if (!in->fsm_idle)     { reply(out, false, "cal start refused: game in progress (finish or Start Over first)"); return; }
    if (!in->gates_closed) { reply(out, false, "cal start refused: a gate is not reported closed"); return; }
    if (!fresh)            { reply(out, false, "cal start refused: no fresh valid sonar reading (check HC-SR04 wiring, 'rtos')"); return; }
    if (in->raw_left && in->raw_right) { reply(out, false, "cal start refused: BOTH limits read HIGH (disconnected?)"); return; }
    if ((in->raw_left || in->raw_right) && in->stored == NULL) {
        reply(out, false, "cal start refused: %s limit HIGH and the motor direction is unknown - move the carriage off "
              "the switch by hand", in->raw_left ? "left (GP20)" : "right (GP18)");
        return;
    }
    if (in->stored) { c->draft = *in->stored; c->map_known = true; c->map_right_level = in->stored->dir_right_level; }
    else            { cal_values_init(&c->draft); c->map_known = false; }
    c->draft.servo_neutral_us = c->neutral_us;     /* the live trim is what 'cal save' persists */
    c->draft.servo_deadband_us = c->deadband_us;
    c->stop_ms = now;            /* dead-time counts from here: the last game move may have just ended */
    c->last_level = -2;
    c->duty = 0; c->level = -1;
    go(c, CC_IDLE, now);
    out->enter_cal = true;
    reply(out, true, "calibration mode ON (%s). Motor only moves on cal jog/findends. 'cal abort' = stop + leave.",
          c->map_known ? "starting from the saved record" : "no saved record: direction unknown");
}

static void jog(cc_t *c, const cc_inputs_t *in, bool right, cc_outputs_t *out)
{
    uint32_t now = in->now_ms;
    c->jog_cmds++;
    if (c->st != CC_IDLE && c->st != CC_JOG && c->st != CC_DEADTIME) {
        reply(out, false, "jog refused: busy (%s) - 'cal abort' to stop", cc_state_name(c->st));
        return;
    }
    if (c->st == CC_DEADTIME && c->after_deadtime != CC_JOG) {
        reply(out, false, "jog refused: busy (%s)", cc_state_name(c->after_deadtime));
        return;
    }
    int8_t level = level_for(c, right);
    char depart = 0;
    if (c->map_known) {
        char into = side_for_level(c, level), away = into == 'R' ? 'L' : 'R';
        if (raw_side(in, into)) { reply(out, false, "jog refused: already at the %s limit", into == 'R' ? "right" : "left"); return; }
        if (raw_side(in, away)) depart = away;
    } else if (in->raw_left || in->raw_right) {
        reply(out, false, "jog refused: a limit is HIGH and the direction is unknown");
        return;
    }
    if (c->st == CC_DEADTIME && c->pending_level == level) return;  /* already queued behind the dead-time */
    if (c->st == CC_JOG && c->level == level) {                    /* dead-man: renew the pulse */
        if ((uint32_t)(now - c->cont_start) < CAL_JOG_MAX_CONT_MS) c->drive_end = now + CAL_JOG_PULSE_MS;
        return;
    }
    if (c->st == CC_JOG) motor_off(c, now);                         /* reversal: stop, then dead-time */
    drive(c, now, level, CC_JOG, depart);
    reply(out, true, "jog %s: " MOTOR_DIR_LABEL "=%d, %u%% duty, <= %u ms%s", right ? "right" : "left", level, CAL_JOG_DUTY_PCT,
          CAL_JOG_PULSE_MS, c->map_known ? "" : " (DIRECTION UNKNOWN: 'right' is a guess until findends)");
}

/* ---- MG996R servo trim and bench test ---- */
_Static_assert(SERVO_TEST_HOLD_MS >= MOTOR_REVERSE_DEADTIME_MS, "servo test neutral hold must cover the dead-time");
static const struct { int8_t level; uint32_t ms; } k_test[] = {
    { -1, SERVO_TEST_HOLD_MS }, { 1, SERVO_TEST_PULSE_MS }, { -1, SERVO_TEST_HOLD_MS },
    { 0, SERVO_TEST_PULSE_MS }, { -1, SERVO_TEST_HOLD_MS },
};
#define K_TEST_N (sizeof k_test / sizeof k_test[0])

static bool servo_build_ok(const cc_inputs_t *in, cc_outputs_t *out, const char *what)
{
    if (!in->driver_md10c) return true;
    reply(out, false, "%s refused: this build drives the MD10C (TEAM71_MOTOR_DRIVER=MD10C)", what);
    return false;
}

static void servo_trim_cmd(cc_t *c, const cc_inputs_t *in, cc_outputs_t *out, bool neutral)
{
    const char *what = neutral ? "servo neutral" : "servo deadband";
    if (!servo_build_ok(in, out, what)) return;
    float v = in->cmd.value;
    if (in->faults) { reply(out, false, "%s refused: fault latched (0x%lx)", what, (unsigned long)in->faults); return; }
    if (c->st == CC_OFF) {
        if (!in->fsm_idle)     { reply(out, false, "%s refused: game in progress", what); return; }
        if (!in->motor_parked) { reply(out, false, "%s refused: motor not stopped", what); return; }
    } else if (c->st != CC_IDLE || c->duty) {
        reply(out, false, "%s refused: busy (%s)", what, cc_state_name(c->st)); return;
    }
    uint32_t lo = neutral ? SERVO_NEUTRAL_MIN_US : 0u, hi = neutral ? SERVO_NEUTRAL_MAX_US : SERVO_DEADBAND_MAX_US;
    if (!(v >= (float)lo && v <= (float)hi) || v != floorf(v)) {
        reply(out, false, "%s refused: %.1f us not a whole number in %lu..%lu us", what, (double)v, (unsigned long)lo,
              (unsigned long)hi);
        return;
    }
    uint16_t us = (uint16_t)v;
    if (neutral) { c->neutral_us = us; if (c->st != CC_OFF) c->draft.servo_neutral_us = us; }
    else         { c->deadband_us = us; if (c->st != CC_OFF) c->draft.servo_deadband_us = us; }
    reply(out, true, "%s = %u us (live). Persist: cal start ... cal save", what, us);
}

static void servo_test_end(cc_t *c, uint32_t now, cc_outputs_t *out, bool ok, const char *why)
{
    motor_off(c, now);
    c->test_phase = 0;
    if (c->test_entered) { go(c, CC_OFF, now); out->exit_cal = true; } else go(c, CC_IDLE, now);
    c->test_entered = false;
    if (ok) reply(out, true, "servo test DONE: neutral. CR = spun briefly each way; positional = moved to an angle");
    else    reply(out, false, "servo test stopped: %s (neutral)", why);
}

static void servo_test_start(cc_t *c, const cc_inputs_t *in, cc_outputs_t *out)
{
    uint32_t now = in->now_ms;
    if (!servo_build_ok(in, out, "servo test")) return;
    if (in->faults)    { reply(out, false, "servo test refused: fault latched (0x%lx)", (unsigned long)in->faults); return; }
    if (!in->fsm_idle) { reply(out, false, "servo test refused: game in progress (bench only)"); return; }
    if (c->st != CC_OFF && (c->st != CC_IDLE || c->duty)) {
        reply(out, false, "servo test refused: busy (%s)", cc_state_name(c->st)); return;
    }
    if (c->st == CC_OFF && !in->ms_ready) { reply(out, false, "servo test refused: motor not idle/parked"); return; }
    if (!in->gates_closed) { reply(out, false, "servo test refused: a gate is not reported closed"); return; }
    if (in->raw_left || in->raw_right) {
        reply(out, false, "servo test refused: %s limit HIGH - free it by hand first", in->raw_left ? "left" : "right");
        return;
    }
    c->test_entered = (c->st == CC_OFF);
    if (c->test_entered) out->enter_cal = true;
    c->stop_ms = now; c->last_level = -2; c->duty = 0; c->level = -1;
    c->test_phase = 0;
    go(c, CC_SERVO_TEST, now);
    reply(out, true, "servo test: neutral %u ms, +%u%% %u ms, neutral, -%u%% %u ms, neutral. STOP ends it",
          SERVO_TEST_HOLD_MS, SERVO_TEST_DUTY_PCT, SERVO_TEST_PULSE_MS, SERVO_TEST_DUTY_PCT, SERVO_TEST_PULSE_MS);
}

static void servo_test_step(cc_t *c, const cc_inputs_t *in, cc_outputs_t *out)
{
    uint32_t now = in->now_ms;
    if (in->raw_left || in->raw_right) {          /* any phase, powered or not (powered: already stopped above) */
        servo_test_end(c, now, out, false, in->raw_right ? "RIGHT limit (GP18) HIGH" : "LEFT limit (GP20) HIGH");
        return;
    }
    if ((uint32_t)(now - c->since) < k_test[c->test_phase].ms) return;
    if (++c->test_phase >= K_TEST_N) { servo_test_end(c, now, out, true, NULL); return; }
    int8_t lv = k_test[c->test_phase].level;
    if (lv < 0) motor_off(c, now);
    else { c->level = lv; c->duty = SERVO_TEST_DUTY_PCT; }
    c->since = now;
}

static void handle_cmd(cc_t *c, const cc_inputs_t *in, bool fresh, cc_outputs_t *out)
{
    uint32_t now = in->now_ms;
    const cal_cmd_t *k = &in->cmd;
    char why[CC_REPLY_LEN];
    switch (k->kind) {
    case CCMD_START: reply(out, false, "already in calibration mode"); break;
    case CCMD_ABORT:
        motor_off(c, now);
        go(c, CC_OFF, now);
        out->exit_cal = true;
        reply(out, true, "calibration mode OFF (aborted): nothing saved");
        break;
    case CCMD_JOG_LEFT:  jog(c, in, false, out); break;
    case CCMD_JOG_RIGHT: jog(c, in, true, out); break;
    case CCMD_MARK:
        if (k->arg >= CAL_MARK_COUNT) { reply(out, false, "mark: use home, c1, c2 or c3"); break; }
        if (c->st != CC_IDLE || c->duty || (uint32_t)(now - c->stop_ms) < MOTION_SETTLE_MS) {
            reply(out, false, "mark refused: motor must be stopped and settled (%u ms)", MOTION_SETTLE_MS);
            break;
        }
        c->mark_target = k->arg;
        samp_reset(c, now);
        go(c, CC_MARK, now);
        break;
    case CCMD_FINDENDS:
        if (c->st != CC_IDLE) { reply(out, false, "findends refused: busy (%s)", cc_state_name(c->st)); break; }
        if (in->raw_left || in->raw_right) { reply(out, false, "findends refused: a limit is HIGH - jog off it first"); break; }
        if (!fresh) { reply(out, false, "findends refused: sonar not fresh"); break; }
        c->leg = 0; c->level_a = 0; c->side_a = c->side_b = 0;
        c->start_cm = c->step_ref = c->last_cm;
        c->stall = 0;
        c->leg_start = now;
        drive(c, now, 0, CC_FIND_DRIVE, 0);
        reply(out, true, "findends: leg A drives with " MOTOR_DIR_LABEL "=0 in %u ms steps until a limit triggers", CAL_FIND_STEP_MS);
        break;
    case CCMD_SAVE:
        if (c->st != CC_IDLE) { reply(out, false, "save refused: busy (%s)", cc_state_name(c->st)); break; }
        if (!cal_validate(&c->draft, why, sizeof why)) { reply(out, false, "save refused: %s", why); break; }
        out->want_save = true;
        break;
    case CCMD_CLEAR:
        if (c->st != CC_IDLE) { reply(out, false, "clear refused: busy (%s)", cc_state_name(c->st)); break; }
        out->want_clear = true;
        break;
    case CCMD_NOTE:
        memcpy(c->draft.note, k->text, CAL_NOTE_LEN);
        c->draft.note[CAL_NOTE_LEN - 1] = '\0';
        reply(out, true, "note set: \"%s\"", c->draft.note);
        break;
    case CCMD_TOL:
        if (!(k->value >= CAL_TOL_MIN_CM && k->value <= CAL_TOL_MAX_CM)) {
            reply(out, false, "tol refused: %.2f cm outside %.2f..%.2f", (double)k->value, (double)CAL_TOL_MIN_CM,
                  (double)CAL_TOL_MAX_CM);
            break;
        }
        c->draft.align_tol_cm = k->value;
        reply(out, true, "alignment tolerance set to %.2f cm (min column spacing %.2f cm)", (double)k->value,
              (double)cal_min_spacing_cm(k->value));
        break;
    case CCMD_SERVO_NEUTRAL:  servo_trim_cmd(c, in, out, true); break;
    case CCMD_SERVO_DEADBAND: servo_trim_cmd(c, in, out, false); break;
    case CCMD_SERVO_TEST:     servo_test_start(c, in, out); break;
    default: reply(out, false, "unknown calibration command"); break;
    }
}

static void finish_end(cc_t *c, uint32_t now, cc_outputs_t *out, char side, float avg)
{
    if (c->leg == 0) {
        c->side_a = side; c->end_a = avg; c->leg = 1;
        c->stall = 0; c->step_ref = c->last_cm; c->leg_start = now;
        int8_t level_b = (int8_t)!c->level_a;
        drive(c, now, level_b, CC_FIND_DRIVE, side);
        reply(out, true, "end A: %s limit at %.2f cm with " MOTOR_DIR_LABEL "=%d. Leg B: " MOTOR_DIR_LABEL "=%d", side == 'R' ? "RIGHT" : "LEFT",
              (double)avg, c->level_a, level_b);
        return;
    }
    c->side_b = side; c->end_b = avg;
    if (c->side_b == c->side_a) { abort_find(c, now, out, "the same limit was reached twice: " MOTOR_DIR_LABEL " does not reverse the motor?"); return; }
    int8_t level_b = (int8_t)!c->level_a;
    uint8_t right_level = (uint8_t)(c->side_a == 'R' ? c->level_a : level_b);
    float right_cm = c->side_a == 'R' ? c->end_a : c->end_b;
    float left_cm  = c->side_a == 'R' ? c->end_b : c->end_a;
    float lo = fminf(right_cm, left_cm), hi = fmaxf(right_cm, left_cm);
    char why[CC_REPLY_LEN];
    if (hi - lo < cal_min_rail_cm(c->draft.align_tol_cm)) {
        snprintf(why, sizeof why, "ends only %.2f cm apart (need >= %.2f): sonar not seeing the carriage?",
                 (double)(hi - lo), (double)cal_min_rail_cm(c->draft.align_tol_cm));
        abort_find(c, now, out, why);
        return;
    }
    if (c->start_cm < lo - c->draft.align_tol_cm || c->start_cm > hi + c->draft.align_tol_cm) {
        snprintf(why, sizeof why, "start reading %.2f cm outside the ends %.2f..%.2f: inconsistent sonar",
                 (double)c->start_cm, (double)lo, (double)hi);
        abort_find(c, now, out, why);
        return;
    }
    c->draft.ends_found = 1;
    c->draft.dir_right_level = right_level;
    c->draft.sonar_increases_to_right = right_cm > left_cm ? 1u : 0u;
    c->draft.rail_min_cm = lo;
    c->draft.rail_max_cm = hi;
    c->draft.right_end_cm = right_cm;
    c->map_known = true;
    c->map_right_level = right_level;
    c->leg_start = now;
    drive(c, now, (int8_t)!level_b, CC_FIND_BACKOFF, side);
}

void cc_step(cc_t *c, const cc_inputs_t *in, cc_outputs_t *out)
{
    memset(out, 0, sizeof *out);
    out->level = -1;
    const uint32_t now = in->now_ms;
    uint32_t dt = c->last_tick ? (uint32_t)(now - c->last_tick) : 0u;
    c->last_tick = now;

    /* sonar: every sequence number used once */
    bool new_valid = false, new_bad = false;
    if (in->sonar_present && in->sonar_seq != c->last_seq) {
        c->last_seq = in->sonar_seq;
        c->latest_valid = in->sonar_valid;
        if (in->sonar_valid) { c->last_cm = in->sonar_cm; c->last_valid_ms = now; c->have_cm = true; new_valid = true; }
        else new_bad = true;
    }
    bool fresh = c->have_cm && c->latest_valid && in->sonar_age_ms <= SONAR_STALE_MS &&
                 (uint32_t)(now - c->last_valid_ms) <= SONAR_STALE_MS;

    if (!c->trim_loaded) {                       /* first tick: the saved trim, else the defaults */
        c->trim_loaded = true;
        if (in->stored) { c->neutral_us = in->stored->servo_neutral_us; c->deadband_us = in->stored->servo_deadband_us; }
    }
    out->servo_neutral_us = c->neutral_us;
    out->servo_deadband_us = c->deadband_us;

    if (c->st == CC_OFF) {
        if (in->has_cmd) {
            uint8_t k = in->cmd.kind;
            if (k == CCMD_START) start_mode(c, in, fresh, out);
            else if (k == CCMD_CLEAR && in->motor_parked) out->want_clear = true;
            else if (k == CCMD_SERVO_NEUTRAL || k == CCMD_SERVO_DEADBAND) servo_trim_cmd(c, in, out, k == CCMD_SERVO_NEUTRAL);
            else if (k == CCMD_SERVO_TEST) servo_test_start(c, in, out);
            else reply(out, false, "not in calibration mode: send 'cal start' first");
        }
        out->servo_neutral_us = c->neutral_us;
        out->servo_deadband_us = c->deadband_us;
        return;   /* duty 0 */
    }

    /* ---- 1. hard stops ---- */
    if (in->faults) { cc_force_off(c, now, "fault latched - motor stopped", out); return; }
    if (in->raw_left && in->raw_right) { cc_force_off(c, now, "BOTH limits HIGH - motor stopped", out); return; }
    if (in->stop_now && c->st == CC_SERVO_TEST) servo_test_end(c, now, out, false, "STOP");
    else if (in->stop_now && c->st != CC_IDLE) {
        bool find = c->st >= CC_FIND_DRIVE && c->st <= CC_FIND_BACKOFF;
        motor_off(c, now);
        go(c, CC_IDLE, now);
        reply(out, false, "%s stopped by STOP", find ? "findends" : "calibration motion");
    }

    /* ---- 2. guards while the motor is powered ---- */
    if (c->duty) {
        if (c->depart && !c->depart_released) {
            if (raw_side(in, c->depart)) {
                c->drive_ms_departing += dt;
                if (c->drive_ms_departing > LIMIT_RELEASE_MAX_MS) {
                    char why[CC_REPLY_LEN];
                    snprintf(why, sizeof why, "%s limit did not release within %u ms of driving away",
                             c->depart == 'R' ? "right" : "left", LIMIT_RELEASE_MAX_MS);
                    if (c->st == CC_JOG) { motor_off(c, now); go(c, CC_IDLE, now); reply(out, false, "jog stopped: %s", why); }
                    else abort_find(c, now, out, why);
                }
            } else {
                c->depart_released = true;
            }
        }
    }
    if (c->duty) {
        char hit = blocking_limit(c, in);
        if (hit) {
            motor_off(c, now);                    /* SAME tick */
            out->stop_cause = hit;
            c->limit_stops++;
            if (c->st == CC_FIND_DRIVE) {
                c->side_b = hit;                  /* remembered for FIND_MEASURE (side_a set in finish_end) */
                samp_reset(c, now);
                go(c, CC_FIND_MEASURE, now);
            } else if (c->st == CC_FIND_BACKOFF) {
                abort_find(c, now, out, "unexpected limit during the back-off");
            } else if (c->st == CC_SERVO_TEST) {
                servo_test_end(c, now, out, false, hit == 'R' ? "RIGHT limit (GP18) pressed" : "LEFT limit (GP20) pressed");
            } else {
                go(c, CC_IDLE, now);
                reply(out, false, "jog stopped: %s limit pressed", hit == 'R' ? "RIGHT (GP18)" : "LEFT (GP20)");
            }
        } else if (c->st != CC_SERVO_TEST && (new_bad || !fresh)) {   /* bench test: no sonar needed */
            c->sonar_stops++;
            if (c->st == CC_JOG) { motor_off(c, now); go(c, CC_IDLE, now); reply(out, false, "jog stopped: sonar stale/invalid"); }
            else abort_find(c, now, out, "sonar stale/invalid while driving");
        }
    }

    /* ---- 3. one command ---- */
    if (in->has_cmd) handle_cmd(c, in, fresh, out);
    if (c->st == CC_OFF) { out->duty = 0; out->level = -1; return; }

    /* ---- 4. state machine ---- */
    switch (c->st) {
    case CC_DEADTIME:
        if ((uint32_t)(now - c->stop_ms) >= MOTOR_REVERSE_DEADTIME_MS) {
            /* re-check right before powering: the world may have changed during the dead-time */
            char hit = blocking_limit(c, in);
            if (hit) { go(c, CC_IDLE, now); reply(out, false, "motion cancelled: %s limit HIGH at start", hit == 'R' ? "right" : "left"); }
            else if (!fresh) { go(c, CC_IDLE, now); reply(out, false, "motion cancelled: sonar not fresh at start"); }
            else begin_drive(c, now);
        }
        break;
    case CC_JOG:
        if ((uint32_t)(now - c->cont_start) >= CAL_JOG_MAX_CONT_MS) {
            motor_off(c, now); go(c, CC_IDLE, now);
            reply(out, false, "jog stopped: %u ms continuous limit (policy) - send jog again", CAL_JOG_MAX_CONT_MS);
        } else if ((int32_t)(now - c->drive_end) >= 0) {
            motor_off(c, now); go(c, CC_IDLE, now);      /* dead-man: no new command -> stop */
        }
        break;
    case CC_FIND_DRIVE:
        if ((uint32_t)(now - c->leg_start) > CAL_FIND_LEG_TIMEOUT_MS) abort_find(c, now, out, "no limit reached within the leg timeout");
        else if ((int32_t)(now - c->drive_end) >= 0) { motor_off(c, now); go(c, CC_FIND_PAUSE, now); }
        break;
    case CC_FIND_PAUSE:
        if ((uint32_t)(now - c->since) >= CAL_FIND_PAUSE_MS) {
            if (!fresh) { abort_find(c, now, out, "sonar not fresh during a pause"); break; }
            if ((uint32_t)(now - c->leg_start) > CAL_FIND_LEG_TIMEOUT_MS) { abort_find(c, now, out, "no limit reached within the leg timeout"); break; }
            if (fabsf(c->last_cm - c->step_ref) < c->draft.align_tol_cm) c->stall++; else c->stall = 0;
            c->step_ref = c->last_cm;
            if (c->stall >= CAL_FIND_STALL_STEPS) {
                abort_find(c, now, out, "carriage did not move (motor uncoupled/stalled, or sonar not on the carriage)");
                break;
            }
            char hit = blocking_limit(c, in);
            if (hit) { c->side_b = hit; samp_reset(c, now); go(c, CC_FIND_MEASURE, now); break; }   /* coasted onto it */
            c->level = c->last_level;             /* same GP17 level: no dead-time needed */
            c->duty = CAL_JOG_DUTY_PCT;
            go(c, CC_FIND_DRIVE, now);
            c->drive_end = now + CAL_FIND_STEP_MS;
        }
        break;
    case CC_FIND_MEASURE:
        if ((uint32_t)(now - c->since) < MOTION_SETTLE_MS) { samp_reset(c, now); break; }
        if (new_valid) samp_add(c, c->last_cm);
        if (c->n_samp >= CAL_MARK_SAMPLES) {
            float spread = c->s_max - c->s_min;
            if (spread > c->draft.align_tol_cm) {
                char why[CC_REPLY_LEN];
                snprintf(why, sizeof why, "readings at the limit too noisy (spread %.2f > %.2f cm)", (double)spread,
                         (double)c->draft.align_tol_cm);
                abort_find(c, now, out, why);
            } else {
                finish_end(c, now, out, c->side_b, c->s_sum / (float)c->n_samp);
            }
        } else if ((uint32_t)(now - c->samp_start) > CAL_MARK_TIMEOUT_MS) {
            abort_find(c, now, out, "not enough fresh readings at the limit");
        }
        break;
    case CC_FIND_BACKOFF:
        if (c->depart_released && fabsf(c->last_cm - c->end_b) >= CAL_END_MARGIN_CM) {
            motor_off(c, now);
            go(c, CC_IDLE, now);
            reply(out, true, "findends DONE: right = " MOTOR_DIR_LABEL " %u, sonar %s to the right, rail %.2f..%.2f cm. Now mark home/c1/c2/c3.",
                  c->draft.dir_right_level, c->draft.sonar_increases_to_right ? "INCREASES" : "DECREASES",
                  (double)c->draft.rail_min_cm, (double)c->draft.rail_max_cm);
        } else if ((int32_t)(now - c->drive_end) >= 0) {
            abort_find(c, now, out, "back-off did not reach a safe distance in time");
        }
        break;
    case CC_SERVO_TEST:
        servo_test_step(c, in, out);
        break;
    case CC_MARK:
        if (new_valid) samp_add(c, c->last_cm);
        if (c->n_samp >= CAL_MARK_SAMPLES) {
            float spread = c->s_max - c->s_min, avg = c->s_sum / (float)c->n_samp;
            if (spread > c->draft.align_tol_cm) {
                reply(out, false, "mark %s REJECTED: readings too noisy (spread %.2f > %.2f cm)", cal_mark_name(c->mark_target),
                      (double)spread, (double)c->draft.align_tol_cm);
            } else {
                c->draft.pos_cm[c->mark_target] = avg;
                c->draft.marks |= (uint8_t)(1u << c->mark_target);
                reply(out, true, "%s marked at %.2f cm (spread %.2f cm over %u readings)", cal_mark_name(c->mark_target),
                      (double)avg, (double)spread, CAL_MARK_SAMPLES);
            }
            go(c, CC_IDLE, now);
        } else if ((uint32_t)(now - c->samp_start) > CAL_MARK_TIMEOUT_MS) {
            reply(out, false, "mark %s failed: only %u fresh readings", cal_mark_name(c->mark_target), c->n_samp);
            go(c, CC_IDLE, now);
        }
        break;
    default: break;
    }

    out->duty = c->duty;
    out->level = c->duty ? c->level : -1;
    out->servo_neutral_us = c->neutral_us;
    out->servo_deadband_us = c->deadband_us;
}

void cc_store_done(cc_t *c, bool was_save, bool ok, const char *why, uint32_t now_ms, cc_outputs_t *out)
{
    if (was_save) {
        if (ok) {
            motor_off(c, now_ms);
            go(c, CC_OFF, now_ms);
            out->exit_cal = true;
            reply(out, true, "calibration SAVED and read back OK. Mode OFF: the motor re-homes with the new values.");
        } else {
            reply(out, false, "save FAILED: %s. Calibration INVALID now; still in mode, retry 'cal save'.", why ? why : "?");
        }
        return;
    }
    if (ok) {
        c->map_known = c->draft.ends_found != 0;
        bool was_active = c->st != CC_OFF;
        motor_off(c, now_ms);
        if (was_active) { go(c, CC_OFF, now_ms); out->exit_cal = true; }
        reply(out, true, "calibration CLEARED: the motor refuses every move until a new calibration is saved.");
    } else {
        reply(out, false, "clear FAILED: %s. Calibration INVALID now.", why ? why : "?");
    }
}

const char *cc_state_name(cc_state_t s)
{
    static const char *const n[CC_STATE_COUNT] = {
        "OFF", "IDLE", "DEADTIME", "JOG", "FIND_DRIVE", "FIND_PAUSE", "FIND_MEASURE", "FIND_BACKOFF", "MARK", "SERVO_TEST"
    };
    return (unsigned)s < CC_STATE_COUNT ? n[s] : "?";
}
