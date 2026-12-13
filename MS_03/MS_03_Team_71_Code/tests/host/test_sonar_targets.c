#include "motion_safety.h"
#include "tuning.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void ready(motion_safety_t *m, ms_inputs_t *in, float home_echo, float current_echo)
{
    ms_init(m, 0, false);
    m->st = MS_IDLE;
    m->homed = true;
    m->cal.valid = true;
    m->calibrated = true; /* host fixture: exercise target guards without enabling production flags */
    m->cal.sign = 1.0f;
    m->cal.home_raw = home_echo;
    m->cal.tol = MOTOR_SONAR_ALIGN_TOLERANCE_CM;
    m->marks_mask = 7u;
    m->survey_matches_nominals = true;
    memset(in, 0, sizeof *in);
    in->now_ms = 100u;
    in->sonar_present = in->sonar_valid = in->gates_closed = true;
    in->sonar_seq = 1u;
    in->sonar_cm = in->sonar_raw_cm = current_echo;
    in->has_cmd = true;
}

int main(void)
{
    assert(fabsf(HOME_SONAR_CM - 2.30f) < 0.001f);
    assert(fabsf(COLUMN1_SONAR_CM - 2.90f) < 0.001f);
    assert(fabsf(COLUMN2_SONAR_CM - 9.90f) < 0.001f);
    assert(fabsf(COLUMN3_SONAR_CM - 16.20f) < 0.001f);
    assert(2.0f * MOTOR_SONAR_ALIGN_TOLERANCE_CM < COLUMN1_SONAR_CM - HOME_SONAR_CM);
    assert(MOTOR_SONAR_STOP_BAND_CM <= MOTOR_SONAR_ALIGN_TOLERANCE_CM);
    assert(MOTOR_SONAR_NEAR_TARGETS_VERIFIED == 0u);
    assert(MOTOR_SONAR_TARGETS_VERIFIED == 0u);

    motion_safety_t m; ms_inputs_t in; ms_outputs_t out;
    ready(&m, &in, 2.10f, 2.90f);
    in.cmd = (motion_cmd_t){ MCMD_MOVE_COLUMN, 2 };
    ms_step(&m, &in, &out);
    assert(m.duty > 0 && m.dir == 1);
    assert(fabsf(m.target_x - 7.80f) < 0.001f); /* absolute 9.90 minus captured HOME 2.10 */
    assert(fabsf((m.target_x - m.x) - 7.00f) < 0.001f); /* 9.90 minus current echo 2.90 */

    ready(&m, &in, 2.10f, 16.20f);
    in.cmd = (motion_cmd_t){ MCMD_MOVE_COLUMN, 2 };
    ms_step(&m, &in, &out);
    assert(m.duty > 0 && m.dir == -1 && fabsf(m.target_x - 7.80f) < 0.001f);

    ready(&m, &in, 2.10f, 9.90f);
    in.cmd = (motion_cmd_t){ MCMD_MOVE_COLUMN, 2 };
    ms_step(&m, &in, &out);
    assert(m.duty == 0 && m.st == MS_STOPPING); /* no unnecessary motion at target */

    ready(&m, &in, 2.30f, 9.90f);
    in.cmd = (motion_cmd_t){ MCMD_MOVE_COLUMN, 1 };
    ms_step(&m, &in, &out);
    assert(m.duty == 0 && out.n_evt && out.evt[0].code == MS_REFUSE_UNRELIABLE_TARGET);
    ready(&m, &in, 2.30f, 9.90f);
    in.cmd = (motion_cmd_t){ MCMD_HOME, 0 };
    ms_step(&m, &in, &out);
    assert(m.duty == 0 && out.n_evt && out.evt[0].code == MS_REFUSE_UNRELIABLE_TARGET);

    ready(&m, &in, 2.30f, 9.90f);
    m.survey_matches_nominals = false;
    in.cmd = (motion_cmd_t){ MCMD_MOVE_COLUMN, 2 };
    ms_step(&m, &in, &out);
    assert(m.duty == 0 && out.n_evt && out.evt[0].code == MS_REFUSE_CONFIG_MISMATCH);
    puts("test_sonar_targets PASS");
    return 0;
}
