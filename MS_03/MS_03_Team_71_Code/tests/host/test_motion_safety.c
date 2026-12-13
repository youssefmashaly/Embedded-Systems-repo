/* Host test of the MotorSafetyMotion state machine (motion_safety.c).
 * Legacy two-limit/sonar controller regression, built only for optional SERVO_CR. */
#include "tiny_test.h"
#include "motion_safety.h"
#include "tuning.h"
#include <math.h>
#include <string.h>

#define PERIOD_MS_FOR_TEST 5u   /* = PERIOD_MOTOR_MS */

typedef struct {
    motion_safety_t m; ms_inputs_t in; ms_outputs_t out;
    uint32_t seq; uint32_t sample_ms;
    uint32_t all_faults; int ev_count[MEVT_COUNT]; uint8_t last_aligned_col; uint8_t last_refuse;
} H;

static void tick(H *h)
{
    h->in.now_ms += PERIOD_MS_FOR_TEST;
    h->in.sonar_age_ms = h->in.now_ms - h->sample_ms;
    ms_step(&h->m, &h->in, &h->out);
    h->in.has_cmd = false;
    h->in.stop_now = false;
    h->all_faults |= h->out.new_faults;
    if (h->out.clear_faults) h->all_faults = 0;
    h->in.ext_faults = h->all_faults;            /* the task mirrors egFaults like this */
    for (int i = 0; i < h->out.n_evt; i++) {
        h->ev_count[h->out.evt[i].kind]++;
        if (h->out.evt[i].kind == MEVT_ALIGNED) h->last_aligned_col = h->out.evt[i].column;
        if (h->out.evt[i].kind == MEVT_REFUSED) h->last_refuse = h->out.evt[i].code;
    }
}
static void sample(H *h, float x, bool valid)
{
    h->in.sonar_present = true;
    h->in.sonar_valid = valid;
    h->in.sonar_status = valid ? US_ST_OK : US_ST_NO_ECHO;
    h->in.sonar_cm = x + US_HOME_RAW_CM;
    h->in.sonar_seq = ++h->seq;
    h->sample_ms = h->in.now_ms;
}
static void run_ms(H *h, uint32_t ms) { for (uint32_t t = 0; t < ms; t += PERIOD_MS_FOR_TEST) tick(h); }
static void cmd(H *h, uint8_t kind, uint8_t col) { h->in.has_cmd = true; h->in.cmd.kind = kind; h->in.cmd.column = col; tick(h); }

static void init(H *h, bool calibrated, float x0)
{
    memset(h, 0, sizeof *h);
    h->in.now_ms = 1000;
    h->in.gates_closed = true;
    ms_init(&h->m, 1000, calibrated);
    if (!calibrated) return;
    for (int i = 0; i < 3; i++) { sample(h, x0, true); run_ms(h, 70); }
}

/* Feed samples at 70 ms while letting the carriage "move" at v cm/s in the commanded direction. */
static void drive(H *h, float *x, float v_cm_s, uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 70) {
        float dx = (float)h->out.duty > 0 ? v_cm_s * 0.07f * (h->out.dir > 0 ? 1.0f : -1.0f) : 0.0f;
        *x += dx;
        sample(h, *x, true);
        run_ms(h, 70);
        if (h->m.st == MS_FAULT_LATCHED) return;
    }
}

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    H h; float x;

    /* ---- calibration gate ---- */
    init(&h, false, 0);
    run_ms(&h, 20);
    CHECK(h.m.st == MS_CAL_REQUIRED, "uncalibrated build -> CAL_REQUIRED");
    cmd(&h, MCMD_MOVE_COLUMN, 2);
    CHECK(h.out.duty == 0 && h.last_refuse == MS_REFUSE_NOT_CALIBRATED, "move refused: NOT_CALIBRATED, PWM 0");

    /* ---- homing ---- */
    init(&h, true, 0.0f);
    CHECK(h.m.st == MS_IDLE && h.m.homed && h.ev_count[MEVT_HOMED] == 1, "3 fresh plausible samples -> HOMED, IDLE");
    memset(&h, 0, sizeof h); h.in.now_ms = 1000; h.in.gates_closed = true; ms_init(&h.m, 1000, true);
    run_ms(&h, HOMING_TIMEOUT_MS + 10);
    CHECK(h.m.st == MS_FAULT_LATCHED && (h.all_faults & FAULT_HOMING), "no sonar -> FAULT_HOMING after timeout");
    init(&h, true, 0.0f);
    sample(&h, 0.0f, true);
    run_ms(&h, 5);
    CHECK(h.out.duty == 0, "homed and idle: PWM 0");

    /* ---- queue full / no command never moves ---- */
    init(&h, true, 0.0f);
    for (int i = 0; i < 100; i++) { sample(&h, 0.0f, true); run_ms(&h, 70); }
    CHECK(h.out.duty == 0 && h.m.st == MS_IDLE, "7 s without a command (e.g. dropped by a full queue): never moves");

    /* ---- normal move, approach, verify, aligned ---- */
    init(&h, true, 0.0f); x = 0.0f;
    cmd(&h, MCMD_MOVE_COLUMN, 2);
    CHECK(h.ev_count[MEVT_MOVING] == 1 && h.m.st == MS_ACCELERATE && h.out.dir == 1 && h.out.duty > 0,
          "column 2 from x=0 -> MOVING, RIGHT, ramp starts");
    uint8_t d0 = h.out.duty; run_ms(&h, 20);
    CHECK(h.out.duty > d0 && h.out.duty <= MOTOR_CRUISE_DUTY_PCT, "duty ramps up, capped at cruise");
    drive(&h, &x, 10.0f, 3000);
    CHECK(h.ev_count[MEVT_ALIGNED] == 1 && h.last_aligned_col == 2 && h.m.st == MS_IDLE && h.out.duty == 0,
          "approach -> stop -> verify 3 fresh samples -> ALIGNED(2), PWM 0");
    CHECK(fabsf(x - COLUMN_2_CM) <= MOTION_ALIGN_TOLERANCE_CM + 1.0f, "simulated carriage ended near column 2");

    /* same sequence number must not count twice in VERIFY */
    init(&h, true, COLUMN_2_CM);
    cmd(&h, MCMD_MOVE_COLUMN, 2);        /* already there: straight to VERIFY */
    CHECK(h.m.st == MS_VERIFY, "already at target -> VERIFY (no motion)");
    run_ms(&h, 1000);                    /* no new samples for 1 s */
    CHECK(h.ev_count[MEVT_ALIGNED] == 0, "stale (repeated) sample never confirms alignment");
    for (int i = 0; i < 3; i++) { sample(&h, COLUMN_2_CM + 0.1f, true); run_ms(&h, 70); }
    CHECK(h.ev_count[MEVT_ALIGNED] == 1, "3 NEW in-tolerance samples -> ALIGNED");

    /* ---- limit INTO travel direction stops on the same tick ---- */
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 3);
    run_ms(&h, 40);
    CHECK(h.out.duty > 0 && h.out.dir == 1, "moving right");
    h.in.raw_right = true; tick(&h);
    CHECK(h.out.duty == 0 && h.out.stop_cause == 'R' && (h.all_faults & FAULT_LIMIT_RIGHT) &&
          h.m.st == MS_FAULT_LATCHED, "right limit while moving right: PWM 0 SAME tick, fault latched");

    /* ---- wrong end ---- */
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 3); run_ms(&h, 40);
    h.in.raw_left = true; tick(&h);
    CHECK(h.out.duty == 0 && (h.all_faults & FAULT_WRONG_END), "left limit while moving right -> WRONG_END fault");

    /* ---- both limits, even idle ---- */
    init(&h, true, 0.0f);
    h.in.raw_left = h.in.raw_right = true; tick(&h);
    CHECK((h.all_faults & FAULT_BOTH_LIMITS) && h.out.duty == 0, "both limits HIGH (e.g. harness unplugged) -> fault");

    /* ---- stale sonar while moving ---- */
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 3);
    uint32_t t0 = h.in.now_ms;
    while (h.m.st != MS_FAULT_LATCHED && h.in.now_ms - t0 < 2000) tick(&h);
    CHECK((h.all_faults & FAULT_SONAR_STALE) && h.out.duty == 0, "no new sample while moving -> SONAR_STALE, PWM 0");
    CHECK(h.in.now_ms - h.sample_ms <= SONAR_STALE_MS + 2 * PERIOD_MS_FOR_TEST, "stale detected within threshold + 1 tick");

    /* ---- invalid / jump while moving ---- */
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 3); run_ms(&h, 30);
    sample(&h, 0.0f, false); tick(&h);
    CHECK((h.all_faults & FAULT_SONAR_INVALID) && h.out.duty == 0, "invalid sample while moving -> SONAR_INVALID");
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 3); run_ms(&h, 70);
    sample(&h, 15.0f, true); tick(&h);
    CHECK((h.all_faults & FAULT_SONAR_JUMP) && h.out.duty == 0, "0 -> 15 cm in 70 ms while moving -> SONAR_JUMP");
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 3); run_ms(&h, 30);
    sample(&h, 0.5f, true); h.in.sonar_valid = false; h.in.sonar_status = US_ST_JUMP; tick(&h);
    CHECK((h.all_faults & FAULT_SONAR_JUMP), "sonar task's JUMP status while moving -> SONAR_JUMP");
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 3); run_ms(&h, 30);
    sample(&h, RAIL_MAX_X_CM + 5.0f, true); tick(&h);
    CHECK((h.all_faults & FAULT_SONAR_INVALID), "position outside the rail range while moving -> SONAR_INVALID");

    /* ---- reversal dead-time (overshoot correction) ---- */
    init(&h, true, 0.0f); x = 0.0f;
    cmd(&h, MCMD_MOVE_COLUMN, 1);                         /* target 10 cm */
    for (int i = 0; i < 40 && h.m.st != MS_STOPPING; i++) { x += 1.0f; sample(&h, x, true); run_ms(&h, 70); }
    CHECK(h.m.st == MS_STOPPING || h.m.st == MS_VERIFY, "reached stop band");
    run_ms(&h, MOTION_SETTLE_MS);
    sample(&h, 12.0f, true); tick(&h);                    /* overshoot by 2 cm, seen in VERIFY */
    CHECK(h.m.st == MS_DEADTIME && h.out.duty == 0, "overshoot needs LEFT: enter DEADTIME first, PWM 0");
    uint32_t stop_at = h.m.stop_ms, first_drive = 0;
    for (int i = 0; i < 200; i++) {
        if ((i % 14) == 0) sample(&h, 12.0f, true);
        tick(&h);
        if (h.out.duty > 0) { first_drive = h.in.now_ms; break; }
    }
    CHECK(first_drive && h.out.dir == -1, "after dead-time it drives LEFT");
    CHECK(first_drive - stop_at >= MOTOR_REVERSE_DEADTIME_MS,
          "no reversal before MOTOR_REVERSE_DEADTIME_MS of genuine PWM 0");

    /* ---- moving AWAY from a pressed switch: bounded release + bounce tolerance ---- */
    init(&h, true, 0.0f);
    h.in.raw_left = true; tick(&h);                       /* resting on the left switch */
    cmd(&h, MCMD_MOVE_COLUMN, 2);
    CHECK(h.out.duty > 0 && h.out.dir == 1 && h.m.departing == 'L', "may depart RIGHT from the pressed LEFT switch");
    h.in.raw_left = false; run_ms(&h, 20); h.in.raw_left = true; run_ms(&h, 10);  /* bounce < 50 ms */
    CHECK(h.m.st != MS_FAULT_LATCHED, "bounce of the departing switch is not a wrong-end fault");
    h.in.raw_left = false; sample(&h, 1.0f, true); run_ms(&h, LIMIT_RELEASE_STABLE_MS + 10);
    CHECK(h.m.departing == 0 && h.m.st != MS_FAULT_LATCHED, "stable release -> departure complete");
    h.in.raw_left = true; tick(&h);
    CHECK((h.all_faults & FAULT_WRONG_END) && h.out.duty == 0, "re-trigger at the wrong end after release -> fault");

    init(&h, true, 0.0f);
    h.in.raw_left = true; tick(&h);
    cmd(&h, MCMD_MOVE_COLUMN, 2);
    for (uint32_t t = 0; t < LIMIT_RELEASE_MAX_MS + 100 && h.m.st != MS_FAULT_LATCHED; t += 70) {
        sample(&h, 0.2f, true); run_ms(&h, 70);
    }
    CHECK((h.all_faults & FAULT_LIMIT_STUCK) && h.out.duty == 0, "switch never releases while departing -> LIMIT_STUCK");

    /* ---- into a pressed switch is refused ---- */
    init(&h, true, 0.0f);
    h.in.raw_right = true; tick(&h);
    cmd(&h, MCMD_MOVE_COLUMN, 2);
    CHECK(h.out.duty == 0 && h.last_refuse == MS_REFUSE_INTO_LIMIT, "move INTO a pressed limit refused");

    /* ---- gates ---- */
    init(&h, true, 0.0f);
    h.in.gates_closed = false;
    cmd(&h, MCMD_MOVE_COLUMN, 2);
    CHECK(h.out.duty == 0 && h.last_refuse == MS_REFUSE_GATES_OPEN, "move refused while a gate is not closed");
    h.in.gates_closed = true;
    cmd(&h, MCMD_MOVE_COLUMN, 2); run_ms(&h, 20);
    h.in.gates_closed = false; tick(&h);
    CHECK((h.all_faults & FAULT_GATE_OPEN) && h.out.duty == 0, "gate opens while moving -> fault, PWM 0");

    /* ---- STOP notification ---- */
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 2); run_ms(&h, 30);
    h.in.stop_now = true; tick(&h);
    CHECK(h.out.duty == 0 && h.ev_count[MEVT_STOPPED] == 1 && h.all_faults == 0 && h.m.st == MS_IDLE,
          "STOP notification: PWM 0 same tick, STOPPED, no fault");

    /* ---- no retargeting mid-move ---- */
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 2); run_ms(&h, 20);
    cmd(&h, MCMD_MOVE_COLUMN, 1);
    CHECK(h.last_refuse == MS_REFUSE_BUSY && h.m.target_col == 2, "second move while moving refused");

    /* ---- external fault ---- */
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 2); run_ms(&h, 20);
    h.all_faults |= FAULT_ACTUATOR; h.in.ext_faults = h.all_faults; tick(&h);
    CHECK(h.out.duty == 0 && h.m.st == MS_FAULT_LATCHED, "fault latched by another task stops the motor");

    /* ---- latched fault: no motion; explicit clear only when safe ---- */
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 3); run_ms(&h, 40);
    h.in.raw_right = true; tick(&h); h.in.raw_right = false;
    cmd(&h, MCMD_MOVE_COLUMN, 1);
    CHECK(h.out.duty == 0 && h.last_refuse == MS_REFUSE_FAULT, "move refused while latched");
    cmd(&h, MCMD_CLEAR_FAULT, 0);
    CHECK(h.m.st == MS_FAULT_LATCHED && h.last_refuse == MS_REFUSE_CLEAR_UNSAFE, "clear refused before dead-time");
    run_ms(&h, MOTOR_REVERSE_DEADTIME_MS);
    h.in.raw_left = h.in.raw_right = true; tick(&h);
    cmd(&h, MCMD_CLEAR_FAULT, 0);
    CHECK(h.m.st == MS_FAULT_LATCHED, "clear refused while both limits active");
    h.in.raw_left = h.in.raw_right = false; run_ms(&h, MOTOR_REVERSE_DEADTIME_MS);
    cmd(&h, MCMD_CLEAR_FAULT, 0);
    CHECK(h.out.clear_faults && h.m.st == MS_HOMING && !h.m.homed && h.ev_count[MEVT_FAULT_CLEARED] == 1,
          "safe explicit clear -> faults cleared, position must be re-established (HOMING)");

    /* ---- move timeout ---- */
    init(&h, true, 0.0f); x = 0.0f;
    cmd(&h, MCMD_MOVE_COLUMN, 3);
    for (uint32_t t = 0; t < MOTION_MOVE_TIMEOUT_MS + 200 && h.m.st != MS_FAULT_LATCHED; t += 70) {
        x += 0.08f; sample(&h, x, true); run_ms(&h, 70);   /* slow (1.1 cm/s) but always progressing */
    }
    CHECK((h.all_faults & FAULT_MOVE_TIMEOUT) && h.out.duty == 0, "slow move -> MOVE_TIMEOUT (11 s FSM backstop kept)");
    CHECK(!(h.all_faults & FAULT_STALL), "stall false-positive guard: slow but progressing move never latches STALL");

    /* ---- stall / no-progress fault (MG996R: a stalled servo must not sit powered until the 10 s timeout) ---- */
    CHECK(FAULT_STALL == (1u << 15) && (FAULT_STALL & FAULT_ALL_MASK) && !(FAULT_STALL & 0x7FFFu),
          "FAULT_STALL is its own distinct bit inside FAULT_ALL_MASK");
    CHECK(strcmp(fault_bit_name(FAULT_STALL), "STALL") == 0, "FAULT_STALL has a name");
#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_SERVO_CR
    init(&h, true, 0.0f); x = 0.0f;
    cmd(&h, MCMD_MOVE_COLUMN, 3);
    uint32_t t_stall = 0;
    for (; t_stall < MOTION_MOVE_TIMEOUT_MS && h.m.st != MS_FAULT_LATCHED; t_stall += 70) {
        sample(&h, x + ((t_stall / 70u) % 2u ? 0.4f : -0.4f), true); run_ms(&h, 70);   /* powered, sonar noise only */
    }
    CHECK((h.all_faults & FAULT_STALL) && !(h.all_faults & FAULT_MOVE_TIMEOUT) && h.out.duty == 0,
          "no progress while powered -> FAULT_STALL, PWM 0 (noise < STALL_MIN_PROGRESS_CM does not count)");
    CHECK(t_stall <= STALL_WINDOW_MS + 140u, "stall latched within the window (+2 sonar periods)");
    CHECK(t_stall >= STALL_WINDOW_MS - 70u, "stall not latched before the window");
    init(&h, true, 0.0f); x = 0.0f;
    run_ms(&h, STALL_WINDOW_MS * 2u);                   /* long idle must not pre-age the stall window */
    sample(&h, 0.0f, true);
    cmd(&h, MCMD_MOVE_COLUMN, 2);
    drive(&h, &x, 10.0f, 3000);
    CHECK(h.ev_count[MEVT_ALIGNED] == 1 && !(h.all_faults & FAULT_STALL), "normal move after a long idle: no STALL");
#else
    /* MD10C (default) build: FAULT_STALL is never raised (team decision 2026-12-10). A powered move with NO progress
     * at all runs until the pre-MG996R backstop MOVE_TIMEOUT, exactly as before; the stall window passes silently. */
    init(&h, true, 0.0f); x = 0.0f;
    cmd(&h, MCMD_MOVE_COLUMN, 3);
    bool powered_past_window = false;
    uint32_t t_nop = 0;
    for (; t_nop < MOTION_MOVE_TIMEOUT_MS + 200u && h.m.st != MS_FAULT_LATCHED; t_nop += 70) {
        sample(&h, x + ((t_nop / 70u) % 2u ? 0.4f : -0.4f), true); run_ms(&h, 70);   /* powered, sonar noise only */
        if (t_nop > 2u * STALL_WINDOW_MS && h.out.duty > 0) powered_past_window = true;
    }
    CHECK(powered_past_window && !(h.all_faults & FAULT_STALL), "MD10C: no progress past the stall window -> no FAULT_STALL");
    CHECK((h.all_faults & FAULT_MOVE_TIMEOUT) && h.out.duty == 0 && t_nop >= MOTION_MOVE_TIMEOUT_MS - 140u,
          "MD10C: no-progress move ends on MOVE_TIMEOUT (pre-MG996R behaviour), PWM 0");
    /* slow approach/back-off style motion (well under 0.67 cm/s) also never latches STALL */
    init(&h, true, 0.0f); x = 0.0f;
    cmd(&h, MCMD_MOVE_COLUMN, 3);
    for (uint32_t t = 0; t < 4u * STALL_WINDOW_MS && h.m.st != MS_FAULT_LATCHED; t += 70) {
        x += 0.02f; sample(&h, x, true); run_ms(&h, 70);   /* 0.29 cm/s */
    }
    CHECK(!(h.all_faults & FAULT_STALL), "MD10C: very slow progress never latches FAULT_STALL");
#endif

    /* ---- guarded home return with one back-off from the limit ---- */
    init(&h, true, 5.0f);
    cmd(&h, MCMD_HOME, 0);
    CHECK(h.out.dir == -1 && h.out.duty > 0, "home move drives LEFT (x decreasing)");
    run_ms(&h, 20);
    h.in.raw_left = true; tick(&h);
    CHECK(h.out.duty == 0 && h.m.st == MS_DEADTIME && h.all_faults == 0, "home move hits LEFT: stop, dead-time, no fault yet");
    for (int i = 0; i < 6; i++) { sample(&h, 3.0f, true); run_ms(&h, 70); }   /* 420 ms > dead-time */
    CHECK(h.m.st == MS_BACKOFF && h.out.dir == 1 && h.out.duty == MOTOR_BACKOFF_DUTY_PCT, "backs off RIGHT slowly");
    h.in.raw_left = false; sample(&h, 3.2f, true); run_ms(&h, LIMIT_RELEASE_STABLE_MS + 10);
    CHECK(h.m.st != MS_BACKOFF && h.m.st != MS_FAULT_LATCHED, "released -> continues toward home");
    for (int i = 0; i < 8 && h.out.duty == 0; i++) { sample(&h, 3.1f, true); run_ms(&h, 70); }
    CHECK(h.out.duty > 0 && h.out.dir == -1, "drives LEFT toward home again after the dead-time");
    h.in.raw_left = true; tick(&h);
    CHECK(h.out.duty == 0 && (h.all_faults & FAULT_LIMIT_LEFT), "second LEFT hit on the same home return -> fault, PWM 0");
    TT_END("test_motion_safety");
}
