/* motor_ctl.c - see motor_ctl.h. PURE LOGIC. */
#include "motor_ctl.h"
#include <string.h>

void mc_init(motor_ctl_t *mc, uint32_t now_ms, const ms_cal_t *cal)
{
    memset(mc, 0, sizeof *mc);
    ms_init_cal(&mc->ms, now_ms, cal);
    cc_init(&mc->cc);
}

static void apply_exit(motor_ctl_t *mc, uint32_t now, mc_outputs_t *out)
{
    if (out->cc.exit_cal && mc->ms.st == MS_CALIBRATING) ms_exit_calibrating(&mc->ms, now);
}

void mc_step(motor_ctl_t *mc, const mc_inputs_t *in, mc_outputs_t *out)
{
    const uint32_t now = in->ms.now_ms;
    memset(out, 0, sizeof *out);
    mc->entered_cal = false;

    cc_inputs_t ci;
    memset(&ci, 0, sizeof ci);
    ci.now_ms = now;
    ci.raw_left = in->ms.raw_left;
    ci.raw_right = in->ms.raw_right;
    ci.sonar_present = in->ms.sonar_present;
    ci.sonar_valid = in->ms.sonar_valid;
    ci.sonar_cm = in->ms.sonar_cm;
    ci.sonar_seq = in->ms.sonar_seq;
    ci.sonar_age_ms = in->ms.sonar_age_ms;
    ci.stop_now = in->ms.stop_now || (in->ms.has_cmd && in->ms.cmd.kind == MCMD_STOP);
    ci.ms_ready = ms_can_enter_calibrating(&mc->ms);
    ci.motor_parked = mc->ms.duty == 0 && !ms_is_moving_state(mc->ms.st) && !cc_moving(&mc->cc);
    ci.fsm_idle = in->fsm_idle;
    ci.driver_md10c = in->driver_md10c;
    ci.gates_closed = in->ms.gates_closed;
    ci.faults = in->ms.ext_faults | mc->ms.faults;
    ci.stored = in->stored;
    ci.has_cmd = in->has_cal; /* MD10C: ms_can_enter_calibrating refuses legacy rail calibration */
    if (in->has_cal) ci.cmd = in->cal;

    cc_step(&mc->cc, &ci, &out->cc);
    if (out->cc.enter_cal) {
        if (ms_enter_calibrating(&mc->ms, now)) mc->entered_cal = true;
        else cc_force_off(&mc->cc, now, "motion safety not ready", &out->cc);
    }

    bool cal_during_step = mc->ms.st == MS_CALIBRATING;
    ms_step(&mc->ms, &in->ms, &out->ms);
    if (cc_active(&mc->cc) && mc->ms.st != MS_CALIBRATING)
        cc_force_off(&mc->cc, now, "motion safety latched a fault", &out->cc);
    apply_exit(mc, now, out);

    if (mc->ms.st == MS_CALIBRATING) {
        out->duty = mc->cc.duty;
        out->level = mc->cc.duty ? mc->cc.level : -1;
    } else if (!cal_during_step) {
        out->duty = out->ms.duty;
        out->level = out->ms.duty ? out->ms.dir_level : -1;
    } else {
        out->duty = 0;                      /* left calibration mode this tick */
        out->level = -1;
    }
    out->calibrating = mc->ms.st == MS_CALIBRATING;
}

void mc_store_done(motor_ctl_t *mc, bool was_save, bool ok, const char *why, const ms_cal_t *new_cal,
                   uint32_t now_ms, mc_outputs_t *out)
{
    cc_store_done(&mc->cc, was_save, ok, why, now_ms, &out->cc);
    if (new_cal) ms_set_cal(&mc->ms, now_ms, new_cal);   /* stays CALIBRATING until the exit below */
    apply_exit(mc, now_ms, out);
    if (mc->ms.st != MS_CALIBRATING) { out->duty = 0; out->level = -1; }
    out->calibrating = mc->ms.st == MS_CALIBRATING;
}
