/*
 * motor_ctl.h - the per-tick composition run by the MotorSafetyMotion task (PURE LOGIC, host-tested):
 * motion_safety (game moves) + cal_ctl (calibration mode). The task only does I/O around mc_step():
 * it gathers inputs, applies (duty, GP17 level) to the HAL, performs flash writes requested by
 * cal_ctl and reports them back with mc_store_done().
 *
 * Who drives the motor:
 *   - motion_safety is CALIBRATING  -> cal_ctl's output (fenced, see cal_ctl.h);
 *   - any other state               -> motion_safety's output, which is PWM 0 unless the calibration is
 *                                      valid, the carriage is homed and a game move is in progress.
 *   - the tick a mode switch happens -> PWM 0.
 */
#ifndef MOTOR_CTL_H
#define MOTOR_CTL_H
#include "cal_ctl.h"
#include "motion_safety.h"

typedef struct {
    motion_safety_t ms;
    cc_t            cc;
    bool            entered_cal;        /* MS_CALIBRATING entered this tick (task emits MEVT_CALIBRATING) */
} motor_ctl_t;

typedef struct {
    ms_inputs_t ms;                     /* includes the game command, if any */
    bool        fsm_idle;
    bool        driver_md10c;           /* MD10C build (servo commands refused) */
    const cal_values_t *stored;         /* active VALID record (NULL if none) */
    bool        has_cal;
    cal_cmd_t   cal;
} mc_inputs_t;

typedef struct {
    ms_outputs_t ms;
    cc_outputs_t cc;
    uint8_t      duty;                  /* what the task applies */
    int8_t       level;                 /* GP17, -1 = motor off */
    bool         calibrating;           /* after this tick */
} mc_outputs_t;

void mc_init(motor_ctl_t *mc, uint32_t now_ms, const ms_cal_t *cal);
void mc_step(motor_ctl_t *mc, const mc_inputs_t *in, mc_outputs_t *out);
/* Result of the flash write requested by out->cc.want_save / want_clear. new_cal = the calibration
 * that is active AFTER the operation: on a successful save the validated record (cal_to_ms); on a
 * successful clear the fallback (invalid unless TEAM71_CALIBRATION_MEASURED=1); on ANY flash failure
 * an INVALID calibration (the flash content is unknown -> motor refuses game moves). NULL = unchanged.
 * Appends replies to out->cc. */
void mc_store_done(motor_ctl_t *mc, bool was_save, bool ok, const char *why, const ms_cal_t *new_cal,
                   uint32_t now_ms, mc_outputs_t *out);

#endif
