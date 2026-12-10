/* Host test: guided calibration mode (cal_ctl.c) composed with motion_safety exactly as the motor task
 * runs it (motor_ctl.c), on a simulated rail. Rail geometry, speeds and the "true" DIR mapping below are
 * SYNTHETIC fixtures (both mappings and both sonar orientations are exercised); none is a measurement. */
#include "tiny_test.h"
#include "motor_ctl.h"
#include "tuning.h"
#include "servo_cr.h"
#include <math.h>
#include <stdlib.h>

#define TICK 5u

typedef struct {
    motor_ctl_t mc; mc_inputs_t in; mc_outputs_t out;
    float p, left_cm, right_cm, speed, noise;
    uint8_t true_right;              /* GP17 level that really moves right */
    bool dir_dead;                   /* GP17 not wired: always moves right */
    bool sonar_dead, sonar_bad, force_l, force_r;
    uint32_t next_ping, seq, sample_ms, faults;
    uint32_t run_ms, max_run_ms;     /* continuous PWM>0 time */
    uint32_t driven_ticks;
    int n_ok, n_bad, flip;
    char last[CC_REPLY_LEN];
    bool saw_enter, saw_exit, want_save, want_clear;
    bool bad_drive;                  /* PWM > 0 with both limits HIGH or into a HIGH limit */
} S;

static float lo_end(const S *s) { return fminf(s->left_cm, s->right_cm); }
static float hi_end(const S *s) { return fmaxf(s->left_cm, s->right_cm); }

static void tick(S *s)
{
    /* plant: apply last tick's output */
    if (s->out.duty) {
        bool right = s->dir_dead ? true : (uint8_t)s->out.level == s->true_right;
        float to_right = s->right_cm > s->left_cm ? 1.0f : -1.0f;
        s->p += (right ? to_right : -to_right) * s->speed * (float)TICK / 1000.0f;
        if (s->p < lo_end(s)) s->p = lo_end(s);
        if (s->p > hi_end(s)) s->p = hi_end(s);
        s->run_ms += TICK; if (s->run_ms > s->max_run_ms) s->max_run_ms = s->run_ms;
        s->driven_ticks++;
    } else s->run_ms = 0;

    s->in.ms.now_ms += TICK;
    uint32_t now = s->in.ms.now_ms;
    s->in.ms.raw_right = s->force_r || fabsf(s->p - s->right_cm) < 0.05f;
    s->in.ms.raw_left = s->force_l || fabsf(s->p - s->left_cm) < 0.05f;
    if (!s->sonar_dead && (int32_t)(now - s->next_ping) >= 0) {
        s->next_ping = now + US_PING_PERIOD_MS;
        s->in.ms.sonar_present = true;
        s->in.ms.sonar_valid = !s->sonar_bad;
        s->in.ms.sonar_status = s->sonar_bad ? US_ST_NO_ECHO : US_ST_OK;
        s->flip = !s->flip;
        s->in.ms.sonar_cm = s->p + (s->flip ? s->noise : -s->noise);
        s->in.ms.sonar_seq = ++s->seq;
        s->sample_ms = now;
    }
    s->in.ms.sonar_age_ms = now - s->sample_ms;
    s->in.ms.ext_faults = s->faults;

    mc_step(&s->mc, &s->in, &s->out);
    s->faults |= s->out.ms.new_faults;
    if (s->out.ms.clear_faults) s->faults = 0;
    if (s->out.duty && s->in.ms.raw_left && s->in.ms.raw_right) s->bad_drive = true;
    for (int i = 0; i < s->out.cc.n_reply; i++) {
        if (s->out.cc.reply[i].ok) s->n_ok++; else s->n_bad++;
        memcpy(s->last, s->out.cc.reply[i].text, CC_REPLY_LEN);
        if (getenv("CAL_TRACE")) printf("  [%lu] %s %s\n", (unsigned long)now, s->out.cc.reply[i].ok ? "OK " : "ERR", s->last);
    }
    if (s->mc.entered_cal) s->saw_enter = true;
    if (s->out.cc.exit_cal) s->saw_exit = true;
    if (s->out.cc.want_save) s->want_save = true;
    if (s->out.cc.want_clear) s->want_clear = true;
    s->in.has_cal = false;
    s->in.ms.has_cmd = false;
    s->in.ms.stop_now = false;
}
static void run(S *s, uint32_t ms) { for (uint32_t t = 0; t < ms; t += TICK) tick(s); }
static void cal(S *s, uint8_t kind, uint8_t arg)
{
    s->in.has_cal = true; memset(&s->in.cal, 0, sizeof s->in.cal);
    s->in.cal.kind = kind; s->in.cal.arg = arg;
    tick(s);
}
static void calv(S *s, uint8_t kind, float value)
{
    s->in.has_cal = true; memset(&s->in.cal, 0, sizeof s->in.cal);
    s->in.cal.kind = kind; s->in.cal.value = value;
    tick(s);
}
static void game(S *s, uint8_t kind, uint8_t col) { s->in.ms.has_cmd = true; s->in.ms.cmd.kind = kind; s->in.ms.cmd.column = col; tick(s); }

static void setup(S *s, float left, float right, uint8_t true_right, float p0)
{
    memset(s, 0, sizeof *s);
    ms_cal_t c; cal_ms_invalid(&c);
    mc_init(&s->mc, 1000, &c);
    s->in.ms.now_ms = 1000;
    s->in.ms.gates_closed = true;
    s->in.fsm_idle = true;
    s->left_cm = left; s->right_cm = right; s->true_right = true_right; s->p = p0;
    s->speed = 4.0f;
    s->next_ping = 1000;
    run(s, 300);
}
static bool started(S *s) { cal(s, CCMD_START, 0); return s->mc.cc.st == CC_IDLE && s->mc.ms.st == MS_CALIBRATING; }
static bool run_until_state(S *s, cc_state_t st, uint32_t max_ms)
{
    for (uint32_t t = 0; t < max_ms; t += TICK) { if (s->mc.cc.st == st) return true; tick(s); }
    return s->mc.cc.st == st;
}
static void findends(S *s) { cal(s, CCMD_FINDENDS, 0); run_until_state(s, CC_IDLE, 120000); }
static void mark_at(S *s, float p, uint8_t m) { s->p = p; run(s, MOTION_SETTLE_MS + 50); cal(s, CCMD_MARK, m); run(s, 1000); }

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    S s;

    /* ---------------- boot: invalid calibration, no move ---------------- */
    setup(&s, 10, 60, 1, 35);
    CHECK(s.mc.ms.st == MS_CAL_REQUIRED, "no record -> CAL_REQUIRED");
    game(&s, MCMD_MOVE_COLUMN, 2); run(&s, 1000);
    CHECK(s.driven_ticks == 0, "game move with invalid calibration: motor never moves");
    cal(&s, CCMD_JOG_RIGHT, 0); run(&s, 1000);
    CHECK(s.driven_ticks == 0 && s.n_bad == 1, "jog before 'cal start' refused, no motion");

    /* ---------------- cal start preconditions ---------------- */
    setup(&s, 10, 60, 1, 35); s.faults = FAULT_SONAR_STALE; run(&s, 10);
    cal(&s, CCMD_START, 0);
    CHECK(s.mc.cc.st == CC_OFF && strstr(s.last, "fault"), "start refused with a fault latched");
    setup(&s, 10, 60, 1, 35); s.in.fsm_idle = false;
    cal(&s, CCMD_START, 0);
    CHECK(s.mc.cc.st == CC_OFF && strstr(s.last, "game"), "start refused while a game is in progress");
    setup(&s, 10, 60, 1, 35); s.in.ms.gates_closed = false;
    cal(&s, CCMD_START, 0);
    CHECK(s.mc.cc.st == CC_OFF && strstr(s.last, "gate"), "start refused with a gate not closed");
    setup(&s, 10, 60, 1, 35); s.sonar_dead = true; run(&s, SONAR_STALE_MS + 100);
    cal(&s, CCMD_START, 0);
    CHECK(s.mc.cc.st == CC_OFF && strstr(s.last, "sonar"), "start refused without fresh sonar");
    setup(&s, 10, 60, 1, 60);
    cal(&s, CCMD_START, 0);
    CHECK(s.mc.cc.st == CC_OFF && strstr(s.last, "unknown"), "start refused on a HIGH limit with unknown direction");

    /* ---------------- jog: dead-time, pulse length, dead-man ---------------- */
    setup(&s, 10, 60, 1, 35);
    CHECK(started(&s) && s.saw_enter, "cal start -> CALIBRATING");
    cal(&s, CCMD_JOG_RIGHT, 0);
    CHECK(s.out.duty == 0 && s.mc.cc.st == CC_DEADTIME, "first jog waits the reverse dead-time (GP17 unknown)");
    CHECK(strstr(s.last, "UNKNOWN") != NULL, "jog before findends is labelled a guess");
    run(&s, MOTOR_REVERSE_DEADTIME_MS + 600);
    CHECK(s.driven_ticks > 0 && s.out.duty == 0 && s.mc.cc.st == CC_IDLE, "jog ran, then stopped by itself");
    CHECK(s.max_run_ms <= CAL_JOG_PULSE_MS + TICK, "one jog <= CAL_JOG_PULSE_MS");
    CHECK(s.driven_ticks * TICK <= CAL_JOG_PULSE_MS + TICK, "no motion without a new command (dead-man)");

    /* command flood: renewals stop at CAL_JOG_MAX_CONT_MS */
    setup(&s, 10, 200, 1, 35); s.speed = 1.0f; started(&s);
    for (int i = 0; i < 200; i++) { cal(&s, CCMD_JOG_RIGHT, 0); run(&s, 40); }
    run(&s, 500);
    CHECK(s.max_run_ms <= CAL_JOG_MAX_CONT_MS + TICK, "jog flood: continuous PWM capped at CAL_JOG_MAX_CONT_MS");
    CHECK(s.out.duty == 0, "jog flood: motor off at the end");
    /* garbage / unknown kinds in a flood */
    for (int i = 0; i < 300; i++) { cal(&s, (uint8_t)(CCMD_COUNT + (i % 7)), (uint8_t)i); }
    CHECK(s.out.duty == 0 && s.mc.cc.st == CC_IDLE, "flood of unknown commands: no motion, still in mode");

    /* reversal waits the dead-time */
    setup(&s, 10, 200, 1, 100); started(&s);
    cal(&s, CCMD_JOG_RIGHT, 0); run(&s, MOTOR_REVERSE_DEADTIME_MS + 100);
    CHECK(s.out.duty > 0, "jogging right");
    cal(&s, CCMD_JOG_LEFT, 0);
    CHECK(s.out.duty == 0 && s.mc.cc.st == CC_DEADTIME, "opposite jog: PWM 0 at once, dead-time");
    run(&s, MOTOR_REVERSE_DEADTIME_MS - 20);
    CHECK(s.out.duty == 0, "no drive before the dead-time elapsed");
    run(&s, 40);
    CHECK(s.out.duty > 0, "drives the other way after the dead-time");

    /* ---------------- limit during jog ---------------- */
    setup(&s, 10, 200, 1, 100); started(&s);
    cal(&s, CCMD_JOG_RIGHT, 0); run(&s, MOTOR_REVERSE_DEADTIME_MS + 100);
    s.force_r = true; tick(&s);
    CHECK(s.out.duty == 0 && s.out.cc.stop_cause == 'R', "limit HIGH during jog: PWM 0 on the same tick");
    CHECK(s.mc.cc.st == CC_IDLE && s.mc.ms.st == MS_CALIBRATING, "limit during jog: stopped, still in mode");
    s.force_r = false;

    /* ---------------- stale / invalid sonar during jog ---------------- */
    setup(&s, 10, 200, 1, 100); started(&s);
    cal(&s, CCMD_JOG_RIGHT, 0); run(&s, MOTOR_REVERSE_DEADTIME_MS + 50);
    CHECK(s.out.duty > 0, "jogging");
    s.sonar_dead = true; s.run_ms = 0; s.max_run_ms = 0;
    for (int i = 0; i < 20; i++) { cal(&s, CCMD_JOG_RIGHT, 0); run(&s, 40); }
    CHECK(s.out.duty == 0 && strstr(s.last, "sonar"), "sonar silent: jog stops (stale)");
    CHECK(s.max_run_ms <= SONAR_STALE_MS + US_PING_PERIOD_MS, "stale sonar: stop within the staleness window");
    setup(&s, 10, 200, 1, 100); started(&s);
    cal(&s, CCMD_JOG_RIGHT, 0); run(&s, MOTOR_REVERSE_DEADTIME_MS + 50);
    s.sonar_bad = true; run(&s, US_PING_PERIOD_MS + TICK);
    CHECK(s.out.duty == 0, "invalid sonar sample: jog stops at once");

    /* ---------------- both limits ---------------- */
    setup(&s, 10, 200, 1, 100); started(&s);
    cal(&s, CCMD_JOG_RIGHT, 0); run(&s, MOTOR_REVERSE_DEADTIME_MS + 50);
    s.force_l = s.force_r = true; tick(&s);
    CHECK(s.out.duty == 0 && s.mc.cc.st == CC_OFF && s.mc.ms.st == MS_FAULT_LATCHED, "both limits: stop, leave mode, fault");
    CHECK((s.faults & FAULT_BOTH_LIMITS) != 0, "both limits: FAULT_BOTH_LIMITS latched");
    CHECK(!s.bad_drive, "never PWM > 0 with both limits HIGH");

    /* ---------------- external fault / STOP ---------------- */
    setup(&s, 10, 200, 1, 100); started(&s);
    cal(&s, CCMD_JOG_RIGHT, 0); run(&s, MOTOR_REVERSE_DEADTIME_MS + 50);
    s.faults |= FAULT_SUPERVISOR; tick(&s);
    CHECK(s.out.duty == 0 && s.mc.cc.st == CC_OFF, "external fault: stop + leave the mode");
    setup(&s, 10, 200, 1, 100); started(&s);
    cal(&s, CCMD_FINDENDS, 0); run(&s, MOTOR_REVERSE_DEADTIME_MS + 50);
    s.in.ms.stop_now = true; tick(&s);
    CHECK(s.out.duty == 0 && s.mc.cc.st == CC_IDLE && s.mc.ms.st == MS_CALIBRATING, "STOP: motor off, stays in mode");

    /* ---------------- findends: all four mapping/orientation combinations ---------------- */
    for (int k = 0; k < 4; k++) {
        uint8_t tr = (uint8_t)(k & 1);
        bool inc = (k & 2) == 0;
        setup(&s, inc ? 10 : 60, inc ? 60 : 10, tr, 35); s.speed = 6.0f;
        started(&s);
        findends(&s);
        cal_values_t *d = &s.mc.cc.draft;
        char msg[96];
        snprintf(msg, sizeof msg, "findends (right level %u, sonar %s): DONE", tr, inc ? "inc" : "dec");
        CHECK(d->ends_found && strstr(s.last, "DONE"), msg);
        CHECK(d->dir_right_level == tr, "findends discovers the GP17 level for RIGHT");
        { servo_trim_t tt; servo_trim_default(&tt);
          uint16_t right_us = servo_cr_pulse(&tt, (int8_t)d->dir_right_level, MOTOR_CRUISE_DUTY_PCT);
          CHECK(tr ? right_us > tt.neutral_us : right_us < tt.neutral_us,
                "servo: findends level = sign of the offset that moves RIGHT (both orientations)"); }
        CHECK(d->sonar_increases_to_right == (inc ? 1 : 0), "findends discovers the sonar orientation");
        CHECK(fabsf(d->rail_min_cm - 10.0f) < 0.1f && fabsf(d->rail_max_cm - 60.0f) < 0.1f, "rail ends measured");
        CHECK(fabsf(d->right_end_cm - s.right_cm) < 0.1f, "right end reading");
        CHECK(s.out.duty == 0 && !s.in.ms.raw_left && !s.in.ms.raw_right, "backed off: stopped, limits released");
        CHECK(fminf(fabsf(s.p - 10.0f), fabsf(s.p - 60.0f)) >= CAL_END_MARGIN_CM - 0.5f, "backed off >= end margin");
        CHECK(s.max_run_ms <= CAL_FIND_LEG_TIMEOUT_MS, "every drive bounded");
        CHECK(!s.bad_drive, "never drove with both limits HIGH");
    }

    /* findends + marks + save: complete calibration, then the game can move */
    setup(&s, 10, 60, 0, 35); s.speed = 6.0f; started(&s); findends(&s);
    cal(&s, CCMD_SAVE, 0);
    CHECK(!s.want_save && strstr(s.last, "not marked"), "save refused before the marks");
    mark_at(&s, 15, CAL_MARK_HOME); mark_at(&s, 25, CAL_MARK_C1); mark_at(&s, 35, CAL_MARK_C2);
    s.noise = 2.0f; mark_at(&s, 45, CAL_MARK_C3);
    CHECK(strstr(s.last, "REJECTED") && !(s.mc.cc.draft.marks & 8), "noisy mark rejected");
    s.noise = 0.1f; mark_at(&s, 45, CAL_MARK_C3);
    CHECK((s.mc.cc.draft.marks & 0x0F) == 0x0F && fabsf(s.mc.cc.draft.pos_cm[CAL_MARK_C3] - 45.0f) < 0.11f, "all marked (averaged)");
    s.p = 30; run(&s, 50);
    cal(&s, CCMD_JOG_RIGHT, 0); run(&s, MOTOR_REVERSE_DEADTIME_MS + 30);
    cal(&s, CCMD_MARK, CAL_MARK_HOME);
    CHECK(strstr(s.last, "stopped"), "mark refused while moving");
    run(&s, 600);
    cal(&s, CCMD_SAVE, 0);
    CHECK(s.want_save, "save with a valid draft requests the flash write");
    /* flash failure keeps everything as it was */
    { ms_cal_t bad; cal_ms_invalid(&bad);
      mc_store_done(&s.mc, true, false, "readback mismatch", &bad, s.in.ms.now_ms, &s.out); }
    CHECK(s.mc.cc.st == CC_IDLE && s.mc.ms.st == MS_CALIBRATING && !s.mc.ms.cal.valid, "failed write: still in mode, cal invalid");
    CHECK(strstr(s.out.cc.reply[0].text, "INVALID") != NULL, "failed write reply says INVALID");
    /* success */
    char why[96]; cal_values_t saved = s.mc.cc.draft;
    CHECK(cal_validate(&saved, why, sizeof why), "draft validates");
    ms_cal_t nc; cal_to_ms(&saved, &nc);
    s.saw_exit = false;
    mc_store_done(&s.mc, true, true, NULL, &nc, s.in.ms.now_ms, &s.out);
    CHECK(s.mc.cc.st == CC_OFF && s.mc.ms.st == MS_HOMING && s.mc.ms.cal.valid, "saved: mode off, HOMING with the new values");
    CHECK(s.mc.ms.cal.dir_right_level == 0 && fabsf(s.mc.ms.cal.col_x[1] - 20.0f) < 0.2f, "new values active");
    s.in.stored = &saved;
    s.p = 15; run(&s, 600);
    CHECK(s.mc.ms.st == MS_IDLE && s.mc.ms.homed, "re-homed with the runtime calibration");
    s.driven_ticks = 0;
    game(&s, MCMD_MOVE_COLUMN, 2); run(&s, 20000);
    CHECK(s.driven_ticks > 0 && fabsf(s.p - 35.0f) < 1.5f, "game move to column 2 uses the runtime calibration");

    /* clear outside the mode (parked) -> invalid -> no move */
    cal(&s, CCMD_CLEAR, 0);
    CHECK(s.want_clear, "clear (parked, outside the mode) requests the erase");
    ms_cal_t inv; cal_ms_invalid(&inv);
    mc_store_done(&s.mc, false, true, NULL, &inv, s.in.ms.now_ms, &s.out);
    s.in.stored = NULL;
    CHECK(s.mc.ms.st == MS_CAL_REQUIRED && !s.mc.ms.cal.valid, "cleared: CAL_REQUIRED");
    s.driven_ticks = 0;
    game(&s, MCMD_MOVE_COLUMN, 1); run(&s, 3000);
    CHECK(s.driven_ticks == 0, "after clear: game move refused, no motion");

    /* ---------------- findends failure modes ---------------- */
    setup(&s, 10, 60, 1, 35); s.speed = 0.0f; started(&s); findends(&s);
    CHECK(strstr(s.last, "did not move") && s.out.duty == 0 && !s.mc.cc.draft.ends_found, "uncoupled motor: stall abort");
    setup(&s, 10, 60, 1, 35); s.speed = 6.0f; s.dir_dead = true; started(&s); findends(&s);
    CHECK(strstr(s.last, "ABORTED") && s.out.duty == 0 && !s.mc.cc.draft.ends_found, "GP17 not reversing: abort");
    setup(&s, 10, 60, 1, 35); s.speed = 6.0f; started(&s);
    cal(&s, CCMD_FINDENDS, 0); run(&s, 1500); s.sonar_dead = true; run(&s, 2000);
    CHECK(strstr(s.last, "sonar") && s.out.duty == 0, "sonar lost during findends: abort");
    setup(&s, 10, 12, 1, 11); s.speed = 6.0f; started(&s); findends(&s);
    CHECK(strstr(s.last, "apart") && !s.mc.cc.draft.ends_found, "ends too close: abort");

    /* ---------------- abort at every step ---------------- */
    const cc_state_t steps[] = { CC_IDLE, CC_DEADTIME, CC_FIND_DRIVE, CC_FIND_PAUSE, CC_FIND_MEASURE, CC_FIND_BACKOFF };
    for (unsigned i = 0; i < sizeof steps / sizeof steps[0]; i++) {
        setup(&s, 10, 60, 1, 35); s.speed = 6.0f; started(&s);
        if (steps[i] != CC_IDLE) cal(&s, CCMD_FINDENDS, 0);
        bool reached = run_until_state(&s, steps[i], 60000);
        cal(&s, CCMD_ABORT, 0);
        char msg[80]; snprintf(msg, sizeof msg, "abort in %s: PWM 0 same tick, mode OFF", cc_state_name(steps[i]));
        CHECK(reached && s.out.duty == 0 && s.mc.cc.st == CC_OFF && s.mc.ms.st == MS_CAL_REQUIRED, msg);
        run(&s, 2000);
        CHECK(s.out.duty == 0 && s.run_ms == 0, "after abort: stays off");
    }
    setup(&s, 10, 200, 1, 100); started(&s); cal(&s, CCMD_JOG_LEFT, 0);
    run_until_state(&s, CC_JOG, 1000); cal(&s, CCMD_ABORT, 0);
    CHECK(s.out.duty == 0 && s.mc.cc.st == CC_OFF, "abort in JOG");
    setup(&s, 10, 200, 1, 100); started(&s); run(&s, 200); cal(&s, CCMD_MARK, CAL_MARK_C1);
    CHECK(s.mc.cc.st == CC_MARK, "MARK sampling");
    cal(&s, CCMD_ABORT, 0);
    CHECK(s.out.duty == 0 && s.mc.cc.st == CC_OFF, "abort in MARK");

    /* ---------------- MG996R: servo trim (neutral / deadband) ---------------- */
    setup(&s, 10, 60, 1, 35);
    CHECK(s.out.cc.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US && s.out.cc.servo_deadband_us == SERVO_DEADBAND_DEFAULT_US,
          "boot without a record: servo trim = defaults (ASSUMED)");
    calv(&s, CCMD_SERVO_NEUTRAL, (float)(SERVO_NEUTRAL_DEFAULT_US + 7u));
    CHECK(s.out.cc.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US + 7u && s.mc.cc.st == CC_OFF && s.driven_ticks == 0,
          "servo neutral outside a game, stopped: applied at once, no motion, mode unchanged");
    calv(&s, CCMD_SERVO_NEUTRAL, (float)(SERVO_NEUTRAL_MIN_US - 1u));
    CHECK(s.out.cc.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US + 7u && strstr(s.last, "refused"), "servo neutral below window refused");
    calv(&s, CCMD_SERVO_NEUTRAL, (float)(SERVO_NEUTRAL_MAX_US + 1u));
    CHECK(s.out.cc.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US + 7u && strstr(s.last, "refused"), "servo neutral above window refused");
    calv(&s, CCMD_SERVO_NEUTRAL, (float)SERVO_NEUTRAL_MIN_US + 0.5f);
    CHECK(s.out.cc.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US + 7u && strstr(s.last, "refused"), "servo neutral must be whole us");
    calv(&s, CCMD_SERVO_DEADBAND, (float)(SERVO_DEADBAND_MAX_US + 1u));
    CHECK(s.out.cc.servo_deadband_us == SERVO_DEADBAND_DEFAULT_US && strstr(s.last, "refused"), "servo deadband above max refused");
    calv(&s, CCMD_SERVO_DEADBAND, (float)SERVO_DEADBAND_MAX_US);
    CHECK(s.out.cc.servo_deadband_us == SERVO_DEADBAND_MAX_US, "servo deadband at max accepted");
    s.in.fsm_idle = false;
    calv(&s, CCMD_SERVO_NEUTRAL, (float)SERVO_NEUTRAL_DEFAULT_US);
    CHECK(s.out.cc.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US + 7u && strstr(s.last, "game"), "servo neutral refused during a game");
    s.in.fsm_idle = true; s.faults = FAULT_SONAR_STALE; run(&s, 10);
    calv(&s, CCMD_SERVO_NEUTRAL, (float)SERVO_NEUTRAL_DEFAULT_US);
    CHECK(s.out.cc.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US + 7u && strstr(s.last, "fault"), "servo neutral refused with a fault latched");
    s.faults = 0; run(&s, MOTOR_REVERSE_DEADTIME_MS + 10); game(&s, MCMD_CLEAR_FAULT, 0); run(&s, 100);   /* explicit clear */
    s.in.driver_md10c = true;
    calv(&s, CCMD_SERVO_NEUTRAL, (float)SERVO_NEUTRAL_DEFAULT_US);
    CHECK(s.out.cc.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US + 7u && strstr(s.last, "MD10C"), "MD10C build: servo commands refused");
    s.in.driver_md10c = false;
    CHECK(started(&s) && s.mc.cc.draft.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US + 7u &&
          s.mc.cc.draft.servo_deadband_us == SERVO_DEADBAND_MAX_US, "cal start copies the live trim into the draft (saved by cal save)");
    calv(&s, CCMD_SERVO_NEUTRAL, (float)(SERVO_NEUTRAL_DEFAULT_US - 4u));
    CHECK(s.mc.cc.draft.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US - 4u && s.out.cc.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US - 4u,
          "servo neutral in calibration mode: live and draft");
    { cal_values_t rec; cal_values_init(&rec); rec.servo_neutral_us = SERVO_NEUTRAL_MIN_US + 2u; rec.servo_deadband_us = 3u;
      setup(&s, 10, 60, 1, 35); /* setup ran 300 ms without a record; a fresh controller loads the record on its first tick */
      cc_init(&s.mc.cc); s.in.stored = &rec; tick(&s);
      CHECK(s.out.cc.servo_neutral_us == SERVO_NEUTRAL_MIN_US + 2u && s.out.cc.servo_deadband_us == 3u,
            "boot with a valid record: servo trim from flash"); s.in.stored = NULL; }

    /* ---------------- MG996R: servo test (bench variant discovery) ---------------- */
    setup(&s, 10, 60, 1, 35); s.in.fsm_idle = false;
    cal(&s, CCMD_SERVO_TEST, 0); run(&s, 4000);
    CHECK(s.driven_ticks == 0 && strstr(s.last, "game"), "servo test refused during a game");
    setup(&s, 10, 60, 1, 35); s.faults = FAULT_LIMIT_LEFT; run(&s, 10);
    cal(&s, CCMD_SERVO_TEST, 0); run(&s, 4000);
    CHECK(s.driven_ticks == 0 && strstr(s.last, "fault"), "servo test refused with a fault latched");
    setup(&s, 10, 60, 1, 60);
    cal(&s, CCMD_SERVO_TEST, 0); run(&s, 4000);
    CHECK(s.driven_ticks == 0 && strstr(s.last, "limit"), "servo test refused with a limit HIGH");
    setup(&s, 10, 60, 1, 35); s.in.driver_md10c = true;
    cal(&s, CCMD_SERVO_TEST, 0); run(&s, 4000);
    CHECK(s.driven_ticks == 0 && strstr(s.last, "MD10C"), "servo test refused in an MD10C build");
    setup(&s, 10, 60, 1, 35); started(&s); cal(&s, CCMD_JOG_RIGHT, 0);
    cal(&s, CCMD_SERVO_TEST, 0);
    CHECK(s.mc.cc.st != CC_SERVO_TEST && strstr(s.last, "busy"), "servo test refused while calibration motion is busy");

    /* full sequence, uncoupled bench: no sonar needed, no calibration needed */
    setup(&s, 10, 60, 1, 35); s.speed = 0.0f; s.sonar_dead = true; run(&s, SONAR_STALE_MS + 100);
    cal(&s, CCMD_SERVO_TEST, 0);
    CHECK(s.saw_enter && s.mc.cc.st == CC_SERVO_TEST, "servo test (game idle, no fault, no sonar): runs inside the fenced mode");
    {
        uint32_t t = 0, first_drive = 0, plus_ms = 0, minus_ms = 0, gap = 0, max_gap_between = 0;
        int8_t prev = -1; bool bad_rev = false, bad_duty = false;
        uint32_t neutral_run = 0;
        for (; t < 10000 && s.mc.cc.st == CC_SERVO_TEST; t += TICK) {
            tick(&s);
            if (s.out.duty) {
                if (!first_drive) first_drive = t + TICK;
                if (s.out.level == 1) plus_ms += TICK; else if (s.out.level == 0) minus_ms += TICK;
                if (prev >= 0 && prev != s.out.level && gap < MOTOR_REVERSE_DEADTIME_MS) bad_rev = true;
                if (prev >= 0 && prev != s.out.level && gap > max_gap_between) max_gap_between = gap;
                if (s.out.duty != SERVO_TEST_DUTY_PCT) bad_duty = true;
                prev = s.out.level; gap = 0;
            } else { gap += TICK; neutral_run += TICK; }
        }
        CHECK(first_drive >= SERVO_TEST_HOLD_MS, "servo test: neutral for the first hold (creep check) before any offset");
        CHECK(plus_ms >= SERVO_TEST_PULSE_MS - TICK && plus_ms <= SERVO_TEST_PULSE_MS + TICK, "servo test: + offset for one pulse");
        CHECK(minus_ms >= SERVO_TEST_PULSE_MS - TICK && minus_ms <= SERVO_TEST_PULSE_MS + TICK, "servo test: - offset for one pulse");
        CHECK(!bad_rev && max_gap_between >= MOTOR_REVERSE_DEADTIME_MS, "servo test: neutral >= reversal dead-time between + and -");
        CHECK(!bad_duty, "servo test: small fixed offset only (SERVO_TEST_DUTY_PCT)");
        CHECK(s.mc.cc.st == CC_OFF && s.mc.ms.st != MS_CALIBRATING && s.out.duty == 0 && s.saw_exit,
              "servo test done: neutral, mode left (it entered it), motor re-homes");
        CHECK(strstr(s.last, "DONE") != NULL, "servo test reports DONE");
    }
    /* a limit going HIGH during the + pulse stops it on the same tick */
    setup(&s, 10, 60, 1, 35); s.speed = 0.0f;
    cal(&s, CCMD_SERVO_TEST, 0);
    for (uint32_t t = 0; t < 4000 && !s.out.duty; t += TICK) tick(&s);
    CHECK(s.out.duty > 0, "servo test reached the + pulse");
    s.force_r = true; tick(&s);
    CHECK(s.out.duty == 0 && s.mc.cc.st != CC_SERVO_TEST && strstr(s.last, "limit"), "limit HIGH during servo test: neutral, test ends");
    run(&s, 3000);
    CHECK(s.out.duty == 0, "and it stays stopped");
    /* a limit going HIGH during a NEUTRAL phase also ends it (never waits for the next pulse) */
    setup(&s, 10, 60, 1, 35); s.speed = 0.0f;
    cal(&s, CCMD_SERVO_TEST, 0); run(&s, 500);
    CHECK(s.mc.cc.st == CC_SERVO_TEST && s.out.duty == 0, "servo test in its first neutral hold");
    s.force_l = true; tick(&s);
    CHECK(s.mc.cc.st != CC_SERVO_TEST && s.out.duty == 0 && strstr(s.last, "limit"), "limit HIGH during a neutral hold: test ends at once");
    s.force_l = false; run(&s, 3000);
    CHECK(s.driven_ticks == 0, "and no pulse was ever sent");
    /* STOP ends it */
    setup(&s, 10, 60, 1, 35); s.speed = 0.0f;
    cal(&s, CCMD_SERVO_TEST, 0);
    for (uint32_t t = 0; t < 4000 && !s.out.duty; t += TICK) tick(&s);
    s.in.ms.stop_now = true; tick(&s);
    CHECK(s.out.duty == 0 && s.mc.cc.st == CC_OFF && strstr(s.last, "STOP"), "STOP during servo test: neutral, test ends, mode left");
    /* servo test started inside calibration mode returns to calibration IDLE */
    setup(&s, 10, 60, 1, 35); s.speed = 0.0f; started(&s);
    cal(&s, CCMD_SERVO_TEST, 0);
    run_until_state(&s, CC_IDLE, 10000);
    CHECK(s.mc.cc.st == CC_IDLE && s.mc.ms.st == MS_CALIBRATING && s.out.duty == 0, "servo test from calibration mode stays in the mode");
    /* neutral trim refused while the test is running */
    setup(&s, 10, 60, 1, 35); s.speed = 0.0f;
    cal(&s, CCMD_SERVO_TEST, 0); run(&s, 100);
    calv(&s, CCMD_SERVO_NEUTRAL, (float)(SERVO_NEUTRAL_DEFAULT_US + 1u));
    CHECK(s.out.cc.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US && strstr(s.last, "refused"), "servo neutral refused during the servo test");

    /* ---------------- property: invalid calibration never moves outside fenced calibration motion ----- */
    srand(71);
    uint32_t illegal = 0, cal_moves = 0;
    for (int run_i = 0; run_i < 40; run_i++) {
        setup(&s, 10, 60, (uint8_t)(run_i & 1), 20.0f + (float)(rand() % 20)); s.speed = 6.0f;
        for (int t = 0; t < 4000; t++) {
            int r = rand() % 100;
            if (r < 3) game(&s, (uint8_t)(rand() % 5), (uint8_t)(rand() % 5));
            else if (r < 6) {
                uint8_t k = (uint8_t)(rand() % (CCMD_COUNT + 2));
                if (k == CCMD_SAVE || k == CCMD_CLEAR) k = CCMD_JOG_LEFT;   /* no flash in this property */
                cal(&s, k, (uint8_t)(rand() % 5));
            } else if (r < 7) { s.sonar_dead = !s.sonar_dead; tick(&s); }
            else if (r < 8) { s.force_l = (rand() % 4) == 0; s.force_r = (rand() % 4) == 0; tick(&s); }
            else if (r < 9) { s.in.ms.stop_now = true; tick(&s); }
            else if (r < 10) { s.faults = 0; game(&s, MCMD_CLEAR_FAULT, 0); }
            else tick(&s);
            if (s.out.duty) {
                bool fenced = s.mc.ms.st == MS_CALIBRATING &&
                              (s.mc.cc.st == CC_JOG || s.mc.cc.st == CC_FIND_DRIVE || s.mc.cc.st == CC_FIND_BACKOFF ||
                               s.mc.cc.st == CC_SERVO_TEST);
                if (!fenced || s.mc.ms.cal.valid) illegal++;
                else cal_moves++;
                if (s.in.ms.raw_left && s.in.ms.raw_right) illegal++;
            }
            if (s.max_run_ms > CAL_FIND_LEG_TIMEOUT_MS) illegal++;
        }
    }
    CHECK(illegal == 0, "property: with invalid calibration the motor only turns inside fenced calibration motion");
    CHECK(cal_moves > 0, "property run actually exercised calibration motion");
    if (tt_verbose) printf("property: %lu calibration-motion ticks, %lu illegal\n", (unsigned long)cal_moves, (unsigned long)illegal);

    TT_END("test_cal_ctl");
}
