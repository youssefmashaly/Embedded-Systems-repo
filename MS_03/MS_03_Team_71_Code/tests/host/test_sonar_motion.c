#include "motion_safety.h"
#include "tuning.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef TEST_SONAR_SIGN
#define TEST_SONAR_SIGN 1
#endif

static float configured_echo(int col)
{
    static const float a[] = { HOME_SONAR_CM, COLUMN1_SONAR_CM, COLUMN2_SONAR_CM, COLUMN3_SONAR_CM };
    return a[col];
}
static float configured_x(int col) { return (float)TEST_SONAR_SIGN * (configured_echo(col) - HOME_SONAR_CM); }

typedef struct {
    motion_safety_t m;
    ms_inputs_t in;
    ms_outputs_t out;
    float physical_x;
    float home_echo;
    int sign;
} sim_t;

static void tick(sim_t *s, int echo, int cmd, int column)
{
    s->in.now_ms += 70;
    s->in.has_cmd = cmd != 0;
    s->in.cmd.kind = (uint8_t)cmd;
    s->in.cmd.column = (uint8_t)column;
    if (echo) {
        s->in.sonar_seq++;
        s->in.sonar_present = true;
        s->in.sonar_valid = true;
        s->in.sonar_age_ms = 0;
        s->in.sonar_cm = s->home_echo + (float)s->sign * s->physical_x;
        s->in.sonar_raw_cm = s->in.sonar_cm;
    } else s->in.sonar_age_ms += 70;
    ms_step(&s->m, &s->in, &s->out);
}

static void init(sim_t *s, int sign)
{
    memset(s, 0, sizeof *s);
    s->sign = sign;
    s->home_echo = HOME_SONAR_CM;
    s->in.gates_closed = true;
    ms_init(&s->m, 0, false);
    assert(s->m.duty == 0 && !s->m.cal.valid);
    tick(s, 1, 0, 0);
    tick(s, 0, MCMD_SENSOR_OBSERVE, 0);
    assert(s->m.witness_valid);
    s->physical_x = 4.0f; /* hand move with motor disconnected */
    tick(s, 1, 0, 0);
    tick(s, 0, MCMD_SET_SONAR_SIGN, sign > 0 ? 1 : 2);
    assert(s->m.cal.sign == (float)sign);
    s->physical_x = 0.0f; /* hand return to marked HOME */
    tick(s, 1, MCMD_REFERENCE, 0);
    for (int k = 0; k < 3; ++k) tick(s, 1, 0, 0);
    assert(s->m.homed && s->m.cal.valid);
    assert(fabsf(s->m.cal.home_raw - s->home_echo) < 0.01f);
    assert(s->m.marks_mask == 0 && !s->m.calibrated);
    tick(s, 0, MCMD_MOVE_COLUMN, 1);
    assert(s->m.duty == 0 && s->out.evt[0].code == MS_REFUSE_NOT_CALIBRATED);
    for (int col = 1; col <= 3; ++col) {
        s->physical_x = configured_x(col);
        tick(s, 1, 0, 0);
        tick(s, 0, MCMD_MARK_COLUMN, col);
        assert(s->m.duty == 0 && s->m.mark_requested == col);
        for (int k = 0; k < 3; ++k) tick(s, 1, 0, 0);
        assert((s->m.marks_mask & (1u << (col - 1))) != 0);
        assert(fabsf(s->m.cal.col_x[col - 1] - configured_x(col)) < 0.01f);
    }
    s->physical_x = 0.0f;
    tick(s, 1, 0, 0);
    assert(s->m.marks_mask == 7);
    assert(s->m.survey_matches_nominals);
}

#if MOTOR_DIRECTION_VERIFIED && MOTOR_END_PROTECTION_VERIFIED && MOTOR_SONAR_TARGETS_VERIFIED
static float target(int col)
{
    return configured_x(col);
}

static void drive(sim_t *s, int col)
{
    float before = s->physical_x;
    float goal = target(col);
    tick(s, 0, col ? MCMD_MOVE_COLUMN : MCMD_HOME, col);
    assert(s->m.target_x == goal);
    assert(fabsf((goal - before) - (s->m.target_x - s->m.x)) < 0.01f);
    if (s->m.duty)
        assert(s->out.dir_level == (int8_t)(s->m.dir > 0 ? MOTOR_DIR_LEVEL_SONAR_INCREASE : !MOTOR_DIR_LEVEL_SONAR_INCREASE));
    if (fabsf(goal - before) <= MOTOR_SONAR_ALIGN_TOLERANCE_CM) assert(s->m.duty == 0);
    for (int k = 0; k < 180 && s->m.have_target && s->m.st != MS_FAULT_LATCHED; ++k) {
        if (s->m.duty) {
            float step = s->m.dir > 0 ? 0.5f : -0.5f;
            s->physical_x += step; /* supplied echo, never derived from elapsed time */
            if ((step > 0 && s->physical_x > goal) || (step < 0 && s->physical_x < goal))
                s->physical_x = goal;
        }
        tick(s, 1, 0, 0);
        if (s->m.duty)
            assert(s->out.dir_level == (int8_t)(s->m.dir > 0 ? MOTOR_DIR_LEVEL_SONAR_INCREASE : !MOTOR_DIR_LEVEL_SONAR_INCREASE));
    }
    assert(s->m.st == MS_IDLE && !s->m.have_target && s->m.duty == 0);
    assert(fabsf(s->m.x - goal) <= MOTOR_SONAR_ALIGN_TOLERANCE_CM);
    if (col) assert(s->m.aligned_col == col);
    else assert(s->m.home_estimated && s->m.homed);
}

static void matrix(void)
{
    for (int sign = TEST_SONAR_SIGN; sign == TEST_SONAR_SIGN; ++sign) {
        for (int from = 0; from <= 3; ++from) {
            for (int to = 1; to <= 3; ++to) {
                sim_t s;
                init(&s, sign);
                if (from) drive(&s, from);
                float displacement = target(to) - target(from);
                drive(&s, to);
                assert(fabsf((s.m.x - target(from)) - displacement) < MOTOR_SONAR_ALIGN_TOLERANCE_CM + 0.01f);
                printf("PASS sign=%+d %d->%d delta=%+.2f cm\n", sign, from, to, displacement);
            }
        }
        for (int from = 1; from <= 3; ++from) {
            sim_t s;
            init(&s, sign); drive(&s, from); drive(&s, 0);
            printf("PASS sign=%+d %d->HOME delta=-%.2f cm\n", sign, from, target(from));
        }
    }
}
#endif

static void faults_and_edges(void)
{
    sim_t s;
    memset(&s, 0, sizeof s); s.sign = 1; s.home_echo = 30.0f;
    s.in.gates_closed = true; ms_init(&s.m, 0, false);
    tick(&s, 1, MCMD_MOVE_COLUMN, 1);
    assert(s.m.duty == 0 && !s.m.homed); /* invalid HOME calibration */
    tick(&s, 0, MCMD_REFERENCE, 0);
    assert(!s.m.homed); /* no witnessed sensor orientation */
    assert(s.out.n_evt && s.out.evt[0].code == MS_REFUSE_SIGN_REQUIRED);
    tick(&s, 0, MCMD_MARK_COLUMN, 1);
    assert(s.out.evt[0].code == MS_REFUSE_REFERENCE_REQUIRED);

    /* Actual reported 2.33 -> 2.66 cm is only 0.33 cm: reject as a direction witness. */
    memset(&s, 0, sizeof s); s.sign = 1; s.home_echo = 2.33f;
    s.in.gates_closed = true; ms_init(&s.m, 0, false);
    tick(&s, 1, 0, 0);
    tick(&s, 0, MCMD_SET_SONAR_SIGN, 1);
    assert(s.out.evt[0].code == MS_REFUSE_WITNESS_REQUIRED && s.m.duty == 0);
    tick(&s, 0, MCMD_SENSOR_OBSERVE, 0);
    tick(&s, 0, MCMD_SET_SONAR_SIGN, 1);
    assert(s.out.evt[0].code == MS_REFUSE_NO_NEW_SONAR);
    s.physical_x = 0.33f; tick(&s, 1, 0, 0);
    tick(&s, 0, MCMD_SET_SONAR_SIGN, 1);
    assert(s.out.evt[0].code == MS_REFUSE_WITNESS_RANGE && s.m.cal.sign == 0.0f);
    tick(&s, 0, MCMD_REFERENCE, 0);
    assert(s.out.evt[0].code == MS_REFUSE_SIGN_REQUIRED && !s.m.homed && s.m.duty == 0);

    init(&s, TEST_SONAR_SIGN);
    s.in.raw_right = true; tick(&s, 0, 0, 0);
    assert(s.m.st == MS_FAULT_LATCHED && s.m.duty == 0); /* stuck HIGH/open NC */
    uint32_t rises = s.m.right_raw_triggers;
    tick(&s, 0, 0, 0);
    assert(s.m.right_raw_triggers == rises); /* held switch is not a second trigger */

    init(&s, TEST_SONAR_SIGN);
#if MOTOR_DIRECTION_VERIFIED && MOTOR_END_PROTECTION_VERIFIED && MOTOR_SONAR_TARGETS_VERIFIED
    drive(&s, 3);
    drive(&s, 1); /* nonsequential reverse */
    s.physical_x = 5.5f; tick(&s, 1, 0, 0); /* partial position comes from echo */
    drive(&s, 2);
    tick(&s, 0, MCMD_MOVE_COLUMN, 3);
    assert(s.m.duty > 0);
    s.in.sonar_valid = false; s.in.sonar_seq++; tick(&s, 0, 0, 0);
    assert(s.m.st == MS_FAULT_LATCHED && s.m.duty == 0);

    init(&s, TEST_SONAR_SIGN); tick(&s, 0, MCMD_MOVE_COLUMN, 3);
    s.in.sonar_age_ms = SONAR_STALE_MS + 1; tick(&s, 0, 0, 0);
    assert(s.m.st == MS_FAULT_LATCHED && s.m.duty == 0);

    init(&s, TEST_SONAR_SIGN); tick(&s, 0, MCMD_MOVE_COLUMN, 3);
    s.in.raw_right = true; tick(&s, 0, 0, 0);
    assert(s.m.st == MS_FAULT_LATCHED && s.m.duty == 0);
    tick(&s, 0, MCMD_HOME, 0); assert(s.m.duty == 0); /* no reverse through unresolved NC fault */

    init(&s, TEST_SONAR_SIGN); tick(&s, 0, MCMD_MOVE_COLUMN, 3);
    s.physical_x = 2.0f; tick(&s, 1, 0, 0);
    tick(&s, 0, MCMD_STOP, 0);
    tick(&s, 0, MCMD_HOME, 0);
    assert(s.m.st == MS_DEADTIME && s.m.duty == 0);
    for (int k = 0; k < 3; ++k) { tick(&s, 1, 0, 0); assert(s.m.duty == 0); }
    for (int k = 0; k < 30 && s.m.have_target; ++k) {
        if (s.m.duty) s.physical_x = fmaxf(0.0f, s.physical_x - 0.5f);
        tick(&s, 1, 0, 0);
    }
    assert(s.m.st == MS_IDLE && s.m.home_estimated);

    init(&s, TEST_SONAR_SIGN); tick(&s, 0, MCMD_MOVE_COLUMN, 3);
    for (int k = 0; k < 170 && s.m.st != MS_FAULT_LATCHED; ++k) tick(&s, 1, 0, 0);
    assert(s.m.st == MS_FAULT_LATCHED && s.m.duty == 0); /* no progress or timeout */

    init(&s, TEST_SONAR_SIGN); tick(&s, 0, MCMD_MOVE_COLUMN, 3);
    for (int k = 0; k < 170 && s.m.st != MS_FAULT_LATCHED; ++k) {
        if (s.m.duty) s.physical_x += 0.09f; /* slow echo progress; cannot reach target by watchdog */
        tick(&s, 1, 0, 0);
    }
    assert(s.m.st == MS_FAULT_LATCHED && s.m.duty == 0);
    assert(s.m.faults & FAULT_MOVE_TIMEOUT);

    init(&s, TEST_SONAR_SIGN); tick(&s, 0, MCMD_MOVE_COLUMN, 3);
    s.physical_x = 2.0f; tick(&s, 1, 0, 0);
    tick(&s, 0, MCMD_STOP, 0);
    assert(s.m.st == MS_IDLE && s.m.duty == 0 && fabsf(s.m.x - 2.0f) < 0.01f);
    tick(&s, 0, MCMD_HOME, 0);
    assert(fabsf(s.m.target_x) < 0.01f && fabsf(s.m.x - 2.0f) < 0.01f); /* measured partial position */

    init(&s, TEST_SONAR_SIGN); tick(&s, 0, MCMD_MOVE_COLUMN, 1);
    s.physical_x = 5.0f; tick(&s, 1, 0, 0); /* overshoot -> PWM off/correction */
    assert(s.m.duty == 0 || s.m.st == MS_FAULT_LATCHED);
    for (int k = 0; k < 30 && s.m.have_target && s.m.st != MS_FAULT_LATCHED; ++k) {
        if (s.m.duty && s.m.dir < 0) s.physical_x = fmaxf(target(1), s.physical_x - 0.5f);
        tick(&s, 1, 0, 0);
    }
    assert(s.m.st == MS_IDLE && s.m.aligned_col == 1 && s.m.duty == 0);
#else
    assert(!s.m.calibrated); /* HOME echo exists, but the game must not receive MEVT_HOMED */
    assert(s.m.marks_mask == 7 && !s.m.calibrated);
    tick(&s, 0, MCMD_MOVE_COLUMN, 1);
    assert(s.m.duty == 0 && s.out.n_evt && s.out.evt[0].kind == MEVT_REFUSED);
#endif
    printf("PASS safety cases\n");
}

static void manual_survey(void)
{
    sim_t s;
    memset(&s, 0, sizeof s); s.sign = 1; s.home_echo = 9.0f;
    s.in.gates_closed = true; ms_init(&s.m, 0, false);
    tick(&s, 1, 0, 0);
    tick(&s, 0, MCMD_SENSOR_OBSERVE, 0);
    s.physical_x = 4.0f; tick(&s, 1, 0, 0);
    tick(&s, 0, MCMD_SET_SONAR_SIGN, 1);
    s.physical_x = 0.0f; tick(&s, 1, MCMD_REFERENCE, 0);
    for (int k = 0; k < 3; ++k) tick(&s, 1, 0, 0);
    assert(s.m.homed && s.m.marks_mask == 0 && s.m.duty == 0);
    /* A column reading only 0.33 cm beyond HOME cannot become a target. */
    s.physical_x = 0.33f; tick(&s, 1, 0, 0);
    tick(&s, 0, MCMD_MARK_COLUMN, 1);
    for (int k = 0; k < 3; ++k) tick(&s, 1, 0, 0);
    assert(s.out.evt[0].code == MS_REFUSE_MARK_RANGE && s.m.marks_mask == 0);
    s.physical_x = 3.5f; tick(&s, 1, 0, 0);
    tick(&s, 0, MCMD_MARK_COLUMN, 1);
    tick(&s, 0, MCMD_STOP, 0);
    assert(s.m.mark_requested == 0 && s.m.marks_mask == 0 && s.m.duty == 0);
    /* Non-nominal real positions, recorded in arbitrary column order. */
    const int cols[] = {3, 1, 2};
    const float x[] = {17.5f, 3.5f, 10.8f};
    for (int c = 0; c < 3; ++c) {
        s.physical_x = x[c]; tick(&s, 1, 0, 0);
        tick(&s, 0, MCMD_MARK_COLUMN, cols[c]);
        for (int k = 0; k < 3; ++k) tick(&s, 1, 0, 0);
        assert(fabsf(s.m.cal.col_x[cols[c] - 1] - x[c]) < 0.01f && s.m.duty == 0);
    }
    assert(s.m.marks_mask == 7);
    assert(!s.m.survey_matches_nominals && !s.m.calibrated);
    tick(&s, 0, MCMD_MOVE_COLUMN, 1);
    assert(s.m.duty == 0 && s.out.evt[0].code == MS_REFUSE_CONFIG_MISMATCH);
    printf("PASS manual survey measured targets and motor interlock\n");
}

static void survey_with_gate_interlock_open(void)
{
    sim_t s;
    memset(&s, 0, sizeof s); s.sign = TEST_SONAR_SIGN; s.home_echo = HOME_SONAR_CM;
    s.in.gates_closed = false; /* RESET automatic disabled: movement interlock is deliberately open */
    ms_init(&s.m, 0, false);
    tick(&s, 1, 0, 0);
    tick(&s, 0, MCMD_SENSOR_OBSERVE, 0);
    assert(s.m.witness_valid && s.m.duty == 0);
    s.physical_x = 4.0f; tick(&s, 1, 0, 0);
    tick(&s, 0, MCMD_SET_SONAR_SIGN, TEST_SONAR_SIGN > 0 ? 1 : 2);
    assert(s.m.cal.sign == (float)TEST_SONAR_SIGN && s.m.duty == 0);
    s.physical_x = 0.0f; tick(&s, 1, 0, 0);
    tick(&s, 0, MCMD_REFERENCE, 0);
    tick(&s, 1, 0, 0);
    s.in.sonar_valid = false; s.in.sonar_seq++;
    tick(&s, 0, 0, 0);
    assert(s.m.homing_good == 0 && s.m.reference_requested && s.m.duty == 0);
    for (int k = 0; k < 3; ++k) tick(&s, 1, 0, 0);
    assert(s.m.homed && s.m.duty == 0);
    for (int col = 1; col <= 3; ++col) {
        s.physical_x = configured_x(col); tick(&s, 1, 0, 0);
        tick(&s, 0, MCMD_MARK_COLUMN, col);
        if (col == 1) {
            tick(&s, 1, 0, 0); /* first good echo */
            s.in.sonar_valid = false; s.in.sonar_seq++;
            tick(&s, 0, 0, 0); /* intermittent invalid echo must restart stability count */
            assert(s.m.homing_good == 0 && s.m.mark_requested == 1 && s.m.duty == 0);
        }
        for (int k = 0; k < 3; ++k) tick(&s, 1, 0, 0);
        assert((s.m.marks_mask & (1u << (col - 1))) && s.m.duty == 0);
    }
    assert(s.m.marks_mask == 7);
    assert(s.m.survey_matches_nominals);
    tick(&s, 0, MCMD_MOVE_COLUMN, 2);
    assert(s.out.n_evt && s.out.evt[0].kind == MEVT_REFUSED && s.m.duty == 0);
#if MOTOR_DIRECTION_VERIFIED && MOTOR_END_PROTECTION_VERIFIED && MOTOR_SONAR_TARGETS_VERIFIED
    assert(s.out.evt[0].code == MS_REFUSE_GATES_OPEN);
#else
    assert(s.out.evt[0].code == MS_REFUSE_NOT_CALIBRATED);
#endif
    s.in.raw_right = true; tick(&s, 0, 0, 0);
    assert(s.m.st == MS_FAULT_LATCHED && s.m.duty == 0);
    puts("PASS manual survey with gate movement interlock open; powered movement refused");
}

int main(void)
{
#if MOTOR_DIRECTION_VERIFIED && MOTOR_END_PROTECTION_VERIFIED && MOTOR_SONAR_TARGETS_VERIFIED
    matrix();
#endif
    faults_and_edges();
    manual_survey();
    survey_with_gate_interlock_open();
    puts("test_sonar_motion PASS");
    return 0;
}
