#include "manual_jog.h"
#include "tuning.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static jog_input_t ready(void)
{
    jog_input_t i = {0};
    i.sonar_valid = i.link_up = i.actuator_safe = i.other_motor_idle = true;
    i.sonar_cm = 9.90f; i.sonar_seq = 1; i.duty = 20;
    return i;
}
static void tick(manual_jog_t *j, jog_input_t *i, jog_output_t *o, uint32_t ms, float cm)
{ i->now_ms = ms; i->sonar_cm = cm; i->sonar_seq++; manual_jog_step(j, i, o); }
int main(void)
{
    manual_jog_t j; jog_output_t o; jog_input_t i = ready();
    manual_jog_init(&j);
    i.cmd = JOG_CMD_A; manual_jog_step(&j, &i, &o);
    assert(j.phase == JOG_MOVING && j.dir_level == 0 && o.duty == 0);
    i.cmd = JOG_CMD_NONE;
    for (uint32_t t = 5; t <= 100; t += 5) {
        tick(&j, &i, &o, t, 9.90f + 0.002f*t);
        manual_jog_record_output(&j, t, o.duty);
    }
    assert(o.duty == 20 && o.dir_level == 0 && j.delta_cm > 0.19f);
    i.cmd = JOG_CMD_A; tick(&j, &i, &o, 110, 10.11f);
    assert(j.phase == JOG_MOVING && j.lease_ms == 110);
    i.cmd = JOG_CMD_STOP; tick(&j, &i, &o, 115, 10.11f);
    manual_jog_record_output(&j, 115, o.duty);
    assert(j.phase == JOG_SETTLING && o.duty == 0);
    assert(j.motor_on_ms > 80u && j.max_actual_duty == 20u);
    assert(fabsf(j.pwm_off_cm - 10.11f) < .001f);
    i.cmd = JOG_CMD_NONE;
    tick(&j, &i, &o, 185, 10.14f);
    tick(&j, &i, &o, 255, 10.16f);
    tick(&j, &i, &o, 325, 10.15f);
    tick(&j, &i, &o, 430, 10.16f);
    assert(j.phase == JOG_STOPPED && j.delta_cm > 0.25f &&
           j.settle_samples == 3 && j.settle_spread_cm < 0.03f);
    uint32_t completed_seq = j.result_seq, completed_on_ms = j.motor_on_ms;
    i.cmd = JOG_CMD_STOP; tick(&j, &i, &o, 435, 10.16f);
    assert(j.phase == JOG_STOPPED && j.result_seq == completed_seq &&
           j.motor_on_ms == completed_on_ms && j.end_cm == 10.16f);
    i.cmd = JOG_CMD_B; i.duty = 25; tick(&j, &i, &o, 440, 10.16f);
    assert(j.phase == JOG_MOVING && j.dir_level == 1);
    i.cmd = JOG_CMD_NONE; tick(&j, &i, &o, 450, 10.13f);
    assert(o.dir_level == 1 && o.duty > 0);
    tick(&j, &i, &o, 855, 10.08f); /* no browser renewal: firmware lease stops */
    assert(j.phase == JOG_SETTLING && o.duty == 0 && !strcmp(j.reason, "LEASE_EXPIRED_STOP"));
    i.cmd = JOG_CMD_B; tick(&j, &i, &o, 1160, 10.08f);
    assert(j.phase == JOG_STOPPED && o.duty == 0);
    tick(&j, &i, &o, 1165, 10.08f);
    assert(j.phase == JOG_STOPPED && o.duty == 0); /* a late renewal cannot restart */
    manual_jog_init(&j); i = ready(); i.cmd = JOG_CMD_A; manual_jog_step(&j, &i, &o);
    i.cmd = JOG_CMD_NONE; i.gp18_high = true; tick(&j, &i, &o, 5, 9.90f);
    assert(j.phase == JOG_FAULT && o.duty == 0 && o.fault);
    manual_jog_init(&j); i = ready(); i.cmd = JOG_CMD_A; manual_jog_step(&j, &i, &o);
    i.cmd = JOG_CMD_NONE; i.sonar_age_ms = SONAR_STALE_MS + 1u;
    tick(&j, &i, &o, 5, 9.90f);
    assert(j.phase == JOG_FAULT && o.duty == 0);
    manual_jog_init(&j); i = ready(); i.cmd = JOG_CMD_A; manual_jog_step(&j, &i, &o);
    i.cmd = JOG_CMD_NONE; i.actuator_safe = false; tick(&j, &i, &o, 5, 9.90f);
    assert(j.phase == JOG_FAULT && o.duty == 0 && !strcmp(j.reason, "ACTUATOR_INTERLOCK"));
    manual_jog_init(&j); i = ready(); i.cmd = JOG_CMD_A; manual_jog_step(&j, &i, &o);
    i.cmd = JOG_CMD_NONE; tick(&j, &i, &o, 5, 9.50f);
    assert(j.phase == JOG_MOVING && o.duty > 0); /* observed -0.4 cm blip is not proof */
    tick(&j, &i, &o, 75, 9.91f);
    assert(j.phase == JOG_MOVING && j.wrong_way_witnesses == 0);
    tick(&j, &i, &o, 145, 9.10f);
    assert(j.phase == JOG_MOVING && j.wrong_way_witnesses == 1);
    tick(&j, &i, &o, 215, 9.09f);
    assert(j.phase == JOG_MOVING && j.wrong_way_witnesses == 2);
    tick(&j, &i, &o, 285, 9.08f);
    assert(j.phase == JOG_FAULT && o.duty == 0 && o.fault &&
           !strcmp(j.reason, "SUSTAINED_OPPOSITE_SONAR_DIRECTION"));
    manual_jog_init(&j); i = ready(); i.sonar_cm = 3.0f; i.cmd = JOG_CMD_B;
    manual_jog_step(&j, &i, &o);
    assert(j.phase == JOG_REFUSED && !strcmp(j.reason, "START_IN_C2_INTERIOR_7_TO_12_CM_ONLY"));
    manual_jog_init(&j); i = ready(); i.cmd = JOG_CMD_A; manual_jog_step(&j, &i, &o);
    i.cmd = JOG_CMD_NONE; tick(&j, &i, &o, 100, 12.00f);
    assert(j.phase == JOG_SETTLING && !strcmp(j.reason, "SOFTWARE_TRAVEL_BOUND_STOP"));
    manual_jog_init(&j); i = ready(); i.cmd = JOG_CMD_A; i.duty = 60;
    manual_jog_step(&j, &i, &o);
    assert(j.phase == JOG_REFUSED && o.duty == 0);
    /* A held, renewed button keeps real PWM commanded beyond the old short
     * pulse interval; only release, lease, travel or the bounded watchdog stops. */
    manual_jog_init(&j); i = ready(); i.sonar_cm = 8.0f; i.duty = 35;
    i.cmd = JOG_CMD_A; manual_jog_step(&j, &i, &o);
    for (uint32_t t = 5; t <= 1800; t += 5) {
        i.cmd = t % 300u == 0u ? JOG_CMD_A : JOG_CMD_NONE;
        tick(&j, &i, &o, t, 8.0f + (float)t * 0.0005f);
        manual_jog_record_output(&j, t, o.duty);
    }
    assert(j.phase == JOG_MOVING && o.duty == 35u && j.motor_on_ms > 1500u);
    i.cmd = JOG_CMD_STOP; tick(&j, &i, &o, 1805, 8.90f);
    manual_jog_record_output(&j, 1805, o.duty);
    assert(j.phase == JOG_SETTLING && o.duty == 0);
    i.cmd = JOG_CMD_NONE;
    tick(&j, &i, &o, 1875, 8.95f); tick(&j, &i, &o, 1945, 8.96f);
    tick(&j, &i, &o, 2015, 8.95f); tick(&j, &i, &o, 2110, 8.95f);
    assert(j.phase == JOG_STOPPED && j.motor_on_ms > 1500u && j.delta_cm > 0.6f);
    manual_jog_init(&j); i = ready(); i.sonar_cm = 8.0f; i.duty = 35;
    i.cmd = JOG_CMD_A; manual_jog_step(&j, &i, &o);
    for (uint32_t t = 5; t <= JOG_NO_PROGRESS_MS; t += 5) {
        i.cmd = t % 300u == 0u ? JOG_CMD_A : JOG_CMD_NONE;
        tick(&j, &i, &o, t, 8.0f);
    }
    assert(j.phase == JOG_SETTLING && o.duty == 0 &&
           !strcmp(j.reason, "NO_CARRIAGE_PROGRESS"));
    manual_jog_init(&j); i = ready(); i.sonar_cm = 8.0f; i.duty = 35;
    i.cmd = JOG_CMD_A; manual_jog_step(&j, &i, &o);
    for (uint32_t t = 5; t <= JOG_MAX_ON_MS; t += 5) {
        i.cmd = t % 300u == 0u ? JOG_CMD_A : JOG_CMD_NONE;
        tick(&j, &i, &o, t, 8.0f + 0.0001f * (float)t);
    }
    assert(j.phase == JOG_SETTLING && o.duty == 0 &&
           !strcmp(j.reason, "MAX_ON_TIME_STOP"));
    puts("manual jog lease, ramp, release, GP18, sonar, direction and bounds PASS");
    return 0;
}
