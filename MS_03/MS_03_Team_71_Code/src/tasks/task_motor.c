/*
 * task_motor.c - MotorSafetyMotion task (priority 6, 5 ms, vTaskDelayUntil).
 * SOLE OWNER of GP16 (MD10C PWM / MG996R signal) / GP17 (MD10C DIR; unused with the MG996R), of the
 * GP18/GP20 limit reads and of every flash WRITE.
 * Every tick, in this order, with NO printf, NO blocking call, NO network:
 *   1. read STOP notification (non-blocking), raw limits, latest sonar sample (peek), gate status,
 *      latched fault bits, the Supervisor state (peek), at most one game command and at most one
 *      calibration command (non-blocking receives)
 *   2. mc_step(): motion_safety + calibration mode (pure, host-tested: test_motion_safety, test_cal_ctl)
 *   3. write PWM/DIR FIRST, then latch faults in egFaults, then send events / replies (non-blocking)
 *   4. only if calibration mode asked for it AND the motor is off: one flash record write/erase
 *      (blocks the whole CPU for the measured time; see hal.h), read back, CRC check, then report.
 *   5. otherwise, a Wi-Fi/link record write from Diagnostics (qStoreReq), only while the motor is quiet
 *      (PWM 0, no move in progress, no calibration motion); refused with "busy" otherwise.
 * A fault never waits for a queue slot: bits go to egFaults directly; a failed event send itself
 * latches FAULT_QUEUE_FULL. Logs and calibration replies are lossy (counted).
 */
#include <string.h>
#include "rtos_app.h"
#include "hal.h"
#include "tuning.h"
#include "motor_ctl.h"
#include "motor_bench.h"
#include "auto_rail.h"
#include "manual_jog.h"
#include "rail_cal_store.h"

static motor_ctl_t s_mc;              /* task-private (static: keeps the 5 ms stack small) */
static cal_values_t s_active;         /* the saved record when source == flash */
static cal_status_t s_cs;             /* status snapshot being built */
static store_req_t s_sreq;            /* Wi-Fi/link record being written (contains the password: zeroed after) */

static void send_evt(const motion_evt_t *e)
{
    if (xQueueSend(qMotionEvt, e, 0) != pdPASS) {
        xEventGroupSetBits(egFaults, FAULT_QUEUE_FULL);
        g_stats[TASK_MOTOR].q_drops++;
    }
    int32_t detail = e->kind == MEVT_REFUSED ? (int32_t)e->code :
                     (e->kind == MEVT_REFERENCE_CAPTURED || e->kind == MEVT_COLUMN_MARKED) ?
                     (int32_t)(e->x_cm * 1000.0f) : (int32_t)e->fault_bits;
    app_log(TASK_MOTOR, LOG_MEVT, (int16_t)(e->kind | (e->column << 8)), detail);
}

static void flush_replies(const cc_outputs_t *o)
{
    for (uint8_t i = 0; i < o->n_reply; i++)
        if (xQueueSend(qCalReply, &o->reply[i], 0) != pdPASS) s_cs.reply_drops++;
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t n = 0;
    for (; src[n] && n < cap - 1; n++) dst[n] = src[n];
    dst[n] = '\0';
}
static void set_reason(const char *r) { copy_str(s_cs.reason, sizeof s_cs.reason, r); }

static void note_flash(int rc, uint32_t blocked_us, bool ok)
{
    s_cs.flash_ops++;
    if (!ok) s_cs.flash_fails++;
    s_cs.flash_last_us = blocked_us;
    if (blocked_us > s_cs.flash_worst_us) s_cs.flash_worst_us = blocked_us;
    s_cs.last_op_ok = ok;
    app_log(TASK_MOTOR, LOG_FLASH, (int16_t)rc, (int32_t)blocked_us);
}

/* "cal save": write, read back through XIP, byte-compare, decode (CRC), validate. */
static void do_save(uint32_t now_ms, mc_outputs_t *out)
{
    static uint32_t seq;
    uint8_t rec[CAL_REC_SIZE];
    size_t n = cal_encode(&s_mc.cc.draft, ++seq, rec, sizeof rec);
    uint32_t us = 0;
    int rc = n ? hal_store_write(HAL_STORE_CAL, rec, n, &us) : -1;
    const uint8_t *back = hal_store_peek(HAL_STORE_CAL);
    cal_values_t chk;
    uint32_t chk_seq = 0;
    char why[64] = "";
    bool ok = rc == 0 && memcmp(back, rec, n) == 0 && cal_decode(back, n, &chk, &chk_seq) == REC_OK &&
              cal_validate(&chk, why, sizeof why);
    note_flash(rc, us, ok);
    ms_cal_t nc;
    if (ok) {
        s_active = chk;
        cal_to_ms(&s_active, &nc);
        s_cs.source = CAL_SRC_FLASH;
        set_reason("ok");
    } else {
        cal_ms_invalid(&nc);
        s_cs.source = CAL_SRC_NONE;
        set_reason(rc ? "flash write failed (see 'cal status'); record state unknown" : "read-back mismatch / bad CRC");
        if (!why[0]) copy_str(why, sizeof why, rc ? "flash write error" : "read-back mismatch / bad CRC");
    }
    mc_store_done(&s_mc, true, ok, why, &nc, now_ms, out);
}

/* "cal clear": erase, verify the sector reads as erased. */
static void do_clear(uint32_t now_ms, mc_outputs_t *out)
{
    uint32_t us = 0;
    int rc = hal_store_erase(HAL_STORE_CAL, &us);
    cal_values_t chk;
    uint32_t chk_seq;
    bool ok = rc == 0 && cal_decode(hal_store_peek(HAL_STORE_CAL), CAL_REC_SIZE, &chk, &chk_seq) == REC_EMPTY;
    note_flash(rc, us, ok);
    ms_cal_t nc;
    if (ok && TEAM71_CALIBRATION_MEASURED != 0) {
        cal_from_tuning(&nc);
        s_cs.source = CAL_SRC_COMPILED;
        set_reason("ok (record cleared: compile-time values)");
    } else {
        cal_ms_invalid(&nc);
        s_cs.source = CAL_SRC_NONE;
        set_reason(ok ? "no calibration saved (cleared)" : "flash erase failed; record state unknown");
    }
    bool was_cal = s_mc.ms.st == MS_CALIBRATING;
    mc_store_done(&s_mc, false, ok, ok ? NULL : "flash erase error", &nc, now_ms, out);
    if (!was_cal) {                 /* position/calibration changed under the Supervisor: tell it */
        motion_evt_t e = { MEVT_CALIBRATING, 0, 0, 0, 0, 0.0f };
        send_evt(&e);
    }
}

static bool motor_quiet(const mc_outputs_t *out)
{
    const motion_safety_t *m = &s_mc.ms;
    return out->duty == 0 && hal_motor_duty() == 0 && !ms_is_moving_state(m->st) && !m->have_target &&
           !cc_moving(&s_mc.cc);
}

/* Wi-Fi/link record (Diagnostics built and encoded it; we only write, read back and compare). */
static void do_store_req(const mc_outputs_t *out)
{
    store_res_t r;
    memset(&r, 0, sizeof r);
    r.kind = s_sreq.kind;
    uint32_t us = 0;
    int rc;
    if (!motor_quiet(out)) {
        copy_str(r.why, sizeof r.why, "motor busy: retry when the carriage is idle");
    } else if (s_sreq.kind == STORE_NET_SAVE && s_sreq.len == NET_REC_SIZE) {
        rc = hal_store_write(HAL_STORE_NET, s_sreq.rec, s_sreq.len, &us);
        netcfg_t chk;
        r.ok = rc == 0 && memcmp(hal_store_peek(HAL_STORE_NET), s_sreq.rec, s_sreq.len) == 0 &&
               netcfg_decode(hal_store_peek(HAL_STORE_NET), s_sreq.len, &chk) == REC_OK;
        memset(&chk, 0, sizeof chk);
        r.rc = (int16_t)rc;
        note_flash(rc, us, r.ok);
        if (!r.ok) copy_str(r.why, sizeof r.why, rc ? "flash write error" : "read-back mismatch / bad CRC");
    } else if (s_sreq.kind == STORE_NET_CLEAR) {
        rc = hal_store_erase(HAL_STORE_NET, &us);
        netcfg_t chk;
        r.ok = rc == 0 && netcfg_decode(hal_store_peek(HAL_STORE_NET), NET_REC_SIZE, &chk) == REC_EMPTY;
        r.rc = (int16_t)rc;
        note_flash(rc, us, r.ok);
        if (!r.ok) copy_str(r.why, sizeof r.why, rc ? "flash erase error" : "sector not erased");
    } else {
        copy_str(r.why, sizeof r.why, "bad request");
    }
    r.blocked_us = us;
    if (xQueueSend(qStoreRes, &r, 0) != pdPASS) s_cs.reply_drops++;
}

void task_motor(void *arg)
{
    (void)arg;
    hal_motor_off();
    mc_init(&s_mc, (uint32_t)(time_us_64() / 1000u), &g_cal_boot.ms);
    s_active = g_cal_boot.values;
    memset(&s_cs, 0, sizeof s_cs);
    s_cs.source = g_cal_boot.source;
#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C
    s_cs.source = CAL_SRC_NONE; /* legacy two-end flash record cannot authorize this HOME witness */
    s_cs.valid = false;
#endif
    s_cs.flash_layout_ok = hal_store_layout_ok(NULL, NULL);
    set_reason(g_cal_boot.reason);
    motor_status_t st = { 0 };
    motor_bench_t bench = {0}; /* disarmed at every boot; only this task may energize GP16 */
    auto_rail_t rail;
    auto_rail_init(&rail);
    uint32_t rail_cal_flash_seq = 0;
    if (hal_store_layout_ok(NULL, NULL) &&
        rail_cal_store_decode(hal_store_peek(HAL_STORE_RAIL), RAIL_CAL_REC_SIZE,
                              &rail, &rail_cal_flash_seq) == REC_OK)
        rail.calibration_reason = "MEASURED_CALIBRATION_LOADED_FROM_FLASH";
    manual_jog_t jog;
    manual_jog_init(&jog);
    uint8_t jog_source = 0;
    uint8_t rail_source = 0; /* 1 USB, 2 Wi-Fi; loss of the owning link stops this run */
    uint8_t bench_last_result = BENCH_NO_REPLY;
    uint32_t bench_result_seq = 0;
    uint32_t lat_last = 0, lat_worst = 0, tick_n = 0;
    uint32_t last_cal_status_ms = 0;

    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_MOTOR_MS));
        app_wake_probe(TASK_MOTOR, PERIOD_MOTOR_MS);
        app_heartbeat(TASK_MOTOR);

        uint64_t now_us = time_us_64();
        mc_inputs_t mi;
        memset(&mi, 0, sizeof mi);
        ms_inputs_t *in = &mi.ms;
        in->now_ms = (uint32_t)(now_us / 1000u);
        uint32_t nbits = 0;
        (void)xTaskNotifyWait(0, 0xFFFFFFFFu, &nbits, 0);            /* never blocks */
        const bool operator_stop = (nbits & MOTOR_NOTIFY_STOP_NOW) != 0;
        const bool fsm_fault_stop = (nbits & MOTOR_NOTIFY_FSM_FAULT_STOP) != 0;
        in->stop_now = operator_stop || fsm_fault_stop;
        bool jog_release_now = (nbits & MOTOR_NOTIFY_JOG_RELEASE_NOW) != 0;
        in->raw_left = hal_limit_left_raw();
        in->raw_right = hal_limit_right_raw();
        sonar_sample_t s;
        if (xQueuePeek(qSonarLatest, &s, 0) == pdPASS) {
            in->sonar_present = true;
            in->sonar_valid = s.valid != 0;
            in->sonar_status = s.status;
            in->sonar_cm = s.cm;
            in->sonar_raw_cm = s.raw_cm;
            in->sonar_seq = s.sequence;
            in->sonar_age_ms = now_us > s.timestamp_us ? (uint32_t)((now_us - s.timestamp_us) / 1000u) : 0u;
        }
        in->gates_closed = (xEventGroupGetBits(egStatus) & STATUS_GATES_CLOSED) != 0;
        bool manual_demo = (xEventGroupGetBits(egStatus) &
                            (STATUS_MANUAL_DEMO | STATUS_RESET_TEST_ACTIVE)) != 0;
        in->ext_faults = (uint32_t)xEventGroupGetBits(egFaults) & FAULT_ALL_MASK;
        in->has_cmd = xQueueReceive(qMotionCmd, &in->cmd, 0) == pdPASS;
        if (manual_demo && in->has_cmd && in->cmd.kind != MCMD_STOP &&
            in->cmd.kind < MCMD_AUTO_ARM) {
            /* Manual demo owns no motor outputs. Never let a queued game/bench move enter mc_step. */
            in->has_cmd = false;
        }
        bench_cmd_t bench_cmd = BENCH_NONE;
        if (in->has_cmd && in->cmd.kind >= MCMD_BENCH_ARM && in->cmd.kind <= MCMD_BENCH_B) {
            bench_cmd = (bench_cmd_t)(BENCH_ARM + in->cmd.kind - MCMD_BENCH_ARM);
            /* The arm command carries the chosen fixed strength in column. */
            in->has_cmd = false; /* bench never enters the carriage positioning controller */
        }
        ar_cmd_t rail_cmd = AR_CMD_NONE;
        bool rail_save_requested = in->has_cmd && in->cmd.kind == MCMD_AUTO_CAL_SAVE;
        if (in->has_cmd && ((in->cmd.kind >= MCMD_AUTO_ARM && in->cmd.kind <= MCMD_AUTO_RETREAT) ||
                            (in->cmd.kind >= MCMD_SUB_C1 && in->cmd.kind <= MCMD_SUB_FULL) ||
                            in->cmd.kind == MCMD_AUTO_CAL_APPROACH || in->cmd.kind == MCMD_AUTO_CAL_CRUISE ||
                            in->cmd.kind == MCMD_AUTO_CAL_GUIDE ||
                            (in->cmd.kind >= MCMD_AUTO_MANUAL_HOME &&
                             in->cmd.kind <= MCMD_AUTO_MANUAL_C3) ||
                            in->cmd.kind == MCMD_AUTO_REVERSE_C2 || in->cmd.kind == MCMD_AUTO_LIMIT_SEEK ||
                            (in->cmd.kind >= MCMD_GAME_START && in->cmd.kind <= MCMD_GAME_END) ||
                            rail_save_requested)) {
            uint8_t cmd_source = in->cmd.column;
            rail_cmd = in->cmd.kind >= MCMD_GAME_START && in->cmd.kind <= MCMD_GAME_END ?
                (ar_cmd_t)(AR_CMD_GAME_START + in->cmd.kind - MCMD_GAME_START) :
                in->cmd.kind >= MCMD_AUTO_MANUAL_HOME &&
                in->cmd.kind <= MCMD_AUTO_MANUAL_C3 ?
                (ar_cmd_t)(AR_CMD_MANUAL_HOME + in->cmd.kind - MCMD_AUTO_MANUAL_HOME) :
                in->cmd.kind == MCMD_AUTO_REVERSE_C2 ? AR_CMD_REVERSE_C2 :
                in->cmd.kind == MCMD_AUTO_LIMIT_SEEK ? AR_CMD_LIMIT_SEEK :
                in->cmd.kind == MCMD_AUTO_CAL_GUIDE ? AR_CMD_CAL_GUIDE :
                rail_save_requested ? AR_CMD_NONE :
                in->cmd.kind == MCMD_AUTO_CAL_APPROACH ? AR_CMD_CAL_APPROACH :
                in->cmd.kind == MCMD_AUTO_CAL_CRUISE ? AR_CMD_CAL_CRUISE :
                in->cmd.kind >= MCMD_SUB_C1 ?
                (ar_cmd_t)(AR_CMD_SUB_C1 + in->cmd.kind - MCMD_SUB_C1) :
                in->cmd.kind <= MCMD_AUTO_SEQUENCE ?
                (ar_cmd_t)(AR_CMD_ARM + in->cmd.kind - MCMD_AUTO_ARM) :
                in->cmd.kind == MCMD_AUTO_HOME_REF ? AR_CMD_HOME_REF :
                in->cmd.kind == MCMD_AUTO_HOME ? AR_CMD_HOME :
                in->cmd.kind == MCMD_AUTO_FULL_SEQUENCE ? AR_CMD_FULL_SEQUENCE : AR_CMD_RETREAT;
            if (rail_source && (auto_rail_busy(rail.phase) || rail.phase == AR_ARMED ||
                                rail.manual_reference_valid) &&
                cmd_source != rail_source) rail_cmd = AR_CMD_STOP;
            else if (rail_cmd == AR_CMD_ARM ||
                     (rail_cmd >= AR_CMD_MANUAL_HOME && rail_cmd <= AR_CMD_MANUAL_C3))
                rail_source = cmd_source;
            in->has_cmd = false; /* independent mode never enters the game controller */
        }
        jog_cmd_t jog_cmd = JOG_CMD_NONE;
        uint8_t jog_duty = 0;
        if (in->has_cmd && (in->cmd.kind == MCMD_JOG_A || in->cmd.kind == MCMD_JOG_B)) {
            uint8_t source = (in->cmd.column & 0x40u) ? 2u : 1u;
            jog_duty = in->cmd.column & 0x3fu;
            jog_cmd = in->cmd.kind == MCMD_JOG_A ? JOG_CMD_A : JOG_CMD_B;
            if (jog.phase == JOG_MOVING && source != jog_source) jog_cmd = JOG_CMD_STOP;
            else jog_source = source;
            in->has_cmd = false;
        }
        if (auto_rail_stop_applies(operator_stop || (in->has_cmd && in->cmd.kind == MCMD_STOP),
                                   fsm_fault_stop, rail.phase)) rail_cmd = AR_CMD_STOP;
        if (in->stop_now || (in->has_cmd && in->cmd.kind == MCMD_STOP)) jog_cmd = JOG_CMD_STOP;
        if (jog_release_now) jog_cmd = JOG_CMD_STOP;
        bool rail_active = auto_rail_busy(rail.phase);
        if (rail_active && in->has_cmd && in->cmd.kind != MCMD_STOP) {
            in->has_cmd = false; /* game or bench cannot overlap an automatic rail run */
        }
        sup_status_t sup;
        bool have_sup = xQueuePeek(qSupStatus, &sup, 0) == pdPASS;
        mi.fsm_idle = have_sup &&
                      (sup.state == FSM_IDLE || sup.state == FSM_HOMING);
        mi.stored = s_cs.source == CAL_SRC_FLASH ? &s_active : NULL;
        mi.has_cal = xQueueReceive(qCalCmd, &mi.cal, 0) == pdPASS;
        mi.driver_md10c = TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C;

        mc_outputs_t out;
        mc_step(&s_mc, &mi, &out);
        rservo_status_t gate = {0};
        bool have_gate = xQueuePeek(qRservoStatus, &gate, 0) == pdPASS;
        EventBits_t links = xEventGroupGetBits(egStatus);
        ar_input_t ai = {0}; ar_output_t ao;
        ai.now_ms = in->now_ms; ai.sonar_seq = in->sonar_seq;
        ai.sonar_age_ms = in->sonar_age_ms; ai.sonar_cm = in->sonar_cm;
        ai.sonar_valid = in->sonar_present && in->sonar_valid;
        ai.gp18_high = in->raw_right; ai.home_high = in->raw_left;
        ai.home_installed = RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS && MOTOR_HOME_LIMIT_INSTALLED != 0;
        ai.link_up = rail_source == 1 ? (links & STATUS_USB_UP) != 0 :
                     rail_source == 2 ? (links & STATUS_LINK_UP) != 0 : false;
        ai.direction_verified = MOTOR_DIRECTION_VERIFIED != 0;
        ai.end_verified = MOTOR_END_PROTECTION_VERIFIED != 0;
        ai.targets_verified = MOTOR_SONAR_TARGETS_VERIFIED != 0;
        ai.near_verified = MOTOR_SONAR_NEAR_TARGETS_VERIFIED != 0;
        ai.coast_verified = MOTOR_STOPPING_DISTANCE_VERIFIED != 0;
        ai.actuator_safe = have_gate && !manual_demo && gate.gp15_us == DROP_SERVO_CLOSED_US &&
            (!gate.reset_pwm_active || gate.reset_holding_closed) && !gate.demo_active && !gate.demo_running &&
            !(links & (STATUS_RESET_TEST_ACTIVE | STATUS_DROP_ACTIVE));
        ai.other_motor_idle = out.duty == 0 && jog.phase != JOG_MOVING &&
            !bench.running && !bench.armed &&
            !s_mc.ms.have_target && !cc_active(&s_mc.cc);
        ai.external_fault = in->ext_faults || s_mc.ms.faults || out.ms.new_faults;
        ai.recovery_fault_only = ((in->ext_faults | s_mc.ms.faults | out.ms.new_faults) == FAULT_LIMIT_RIGHT);
        ai.drop_seq = have_gate ? gate.auto_drop_seq : 0;
        ai.drop_ok = have_gate && gate.auto_drop_ok;
        ai.jog_phase = (uint8_t)jog.phase;
        ai.jog_reason = jog.reason;
        ai.jog_result_seq = jog.result_seq;
        ai.jog_settle_ms = jog.settle_ms;
        ai.jog_dir_level = jog.dir_level;
        ai.jog_duty_pct = jog.requested_duty;
        ai.jog_max_actual_duty = jog.max_actual_duty;
        ai.jog_motor_on_ms = jog.motor_on_ms;
        ai.jog_start_cm = jog.start_cm;
        ai.jog_end_cm = jog.end_cm;
        ai.jog_pwm_off_cm = jog.pwm_off_cm;
        ai.jog_settle_samples = jog.settle_samples;
        ai.jog_settle_spread_cm = jog.settle_spread_cm;
        if (have_gate) for (int col = 0; col < 3; ++col) ai.bench_counts[col] = gate.demo_counts[col];
        ai.cmd = rail_cmd;
        auto_rail_step(&rail, &ai, &ao);
        rail_active = auto_rail_busy(rail.phase);
        if (ao.drop_cancel) xTaskNotify(g_task[TASK_ACTUATORS], ACT_NOTIFY_AUTO_DROP_STOP, eSetBits);
        if (ao.drop_request) {
            rservo_cmd_t drop = {ao.game_drop ? SERVO_CMD_GAME_DROP : SERVO_CMD_AUTO_DROP,
                                 ao.drop_column, 0, 0};
            if (xQueueSend(qRservoCmd, &drop, 0) != pdPASS) {
                xTaskNotify(g_task[TASK_ACTUATORS], ACT_NOTIFY_AUTO_DROP_STOP, eSetBits);
                auto_rail_abort(&rail, "DROP_QUEUE_FULL");
                out.ms.new_faults |= FAULT_QUEUE_FULL;
            }
        }
        if (ao.fault) out.ms.new_faults |= in->raw_right ? FAULT_LIMIT_RIGHT :
                                            in->raw_left ? FAULT_LIMIT_LEFT : FAULT_SUPERVISOR;
        if (rail_active || ao.duty) { out.duty = ao.duty; out.level = ao.dir_level; }
        jog_input_t ji = {0}; jog_output_t jo;
        ji.now_ms = in->now_ms; ji.sonar_age_ms = in->sonar_age_ms;
        ji.sonar_seq = in->sonar_seq; ji.sonar_cm = in->sonar_cm;
        ji.sonar_valid = in->sonar_present && in->sonar_valid;
        ji.gp18_high = in->raw_right; ji.external_fault = in->ext_faults || s_mc.ms.faults || out.ms.new_faults;
        ji.link_up = jog_source == 1 ? (links & STATUS_USB_UP) != 0 :
                     jog_source == 2 ? (links & STATUS_LINK_UP) != 0 : false;
        ji.actuator_safe = ai.actuator_safe && !manual_demo;
        ji.other_motor_idle = out.duty == 0 && !rail_active && !bench.running && !bench.armed &&
            !s_mc.ms.have_target && !cc_active(&s_mc.cc);
        ji.cmd = jog_cmd; ji.duty = jog_duty;
        manual_jog_step(&jog, &ji, &jo);
        if (jog_cmd != JOG_CMD_NONE || bench_cmd != BENCH_NONE)
            rail.reverse_c2_ready = false; /* any other motor command invalidates C2 provenance */
        if (jo.fault) out.ms.new_faults |= in->raw_right ? FAULT_LIMIT_RIGHT : FAULT_SUPERVISOR;
        if (jog.phase == JOG_MOVING || jog.phase == JOG_SETTLING || jo.duty) {
            out.duty = jo.duty; out.level = jo.dir_level;
        }
        bench_input_t bi = {0};
        bench_output_t bo;
        bi.now_ms = in->now_ms;
        bi.cmd = bench_cmd;
        bi.level = bench_cmd == BENCH_ARM ? in->cmd.column : 0;
        bi.stop_now = in->stop_now;
        uint8_t bench_guards = 0;
        if (!mi.driver_md10c) bench_guards |= BENCH_GUARD_DRIVER;
        if (!mi.fsm_idle || !have_sup || rail_active || jog.phase == JOG_MOVING ||
            (s_mc.ms.st != MS_CAL_REQUIRED && s_mc.ms.st != MS_HOMING && s_mc.ms.st != MS_IDLE)) bench_guards |= BENCH_GUARD_FSM;
        if (have_sup && sup.total != 0) bench_guards |= BENCH_GUARD_PIECES;
        if (in->raw_right || in->raw_left) bench_guards |= BENCH_GUARD_LIMIT;
        if (in->ext_faults || s_mc.ms.faults || out.ms.new_faults) bench_guards |= BENCH_GUARD_FAULT;
        if (out.calibrating || cc_active(&s_mc.cc) || ms_is_moving_state(s_mc.ms.st) ||
            s_mc.ms.have_target || out.duty || out.cc.want_save || out.cc.want_clear)
            bench_guards |= BENCH_GUARD_CONTROLLER;
        bi.safe = bench_guards == 0 && !manual_demo;
        motor_bench_step(&bench, &bi, &bo);
        if (bo.duty) { out.duty = bo.duty; out.level = bo.dir; }
        if (manual_demo) {
            if (out.duty) out.ms.new_faults |= FAULT_SUPERVISOR;
            out.duty = 0;
            bench.running = bench.armed = false;
        }

        /* 1) actuate first */
        if (!hal_motor_drive_level(out.level, out.duty)) {
            /* HAL refused a powered GP17 change (cannot happen if the logic is right):
             * the HAL already forced PWM 0; latch so it is visible and investigated. */
            out.ms.new_faults |= FAULT_SUPERVISOR;
            bench.running = bench.armed = false;
            out.duty = 0;
            bo.result = BENCH_ABORTED_FAULT;
        }
        if (rail_active || ao.duty || rail.move_previous_actual_duty)
            auto_rail_record_output(&rail, in->now_ms, hal_motor_duty());
        if (jog.phase == JOG_MOVING || jog.phase == JOG_SETTLING || jog.previous_output_duty)
            manual_jog_record_output(&jog, in->now_ms, hal_motor_duty());
        if ((bo.result == BENCH_STARTED_A || bo.result == BENCH_STARTED_B) &&
            hal_motor_duty() != bo.requested_duty) {
            hal_motor_off(); bench.running = bench.armed = false;
            out.ms.new_faults |= FAULT_SUPERVISOR;
            bo.result = BENCH_ABORTED_FAULT;
        }
        if (bo.result == BENCH_STOPPED && hal_motor_duty() != 0) {
            hal_motor_off(); out.ms.new_faults |= FAULT_SUPERVISOR;
            bo.result = BENCH_ABORTED_FAULT;
        }
        if (bo.result != BENCH_NO_REPLY) {
            bench_last_result = (uint8_t)bo.result;
            bench_result_seq++;
            bench_report_t reply = {(uint8_t)bo.result, bo.level, bo.requested_duty,
                                    hal_motor_duty(), bo.duration_ms,
                                    (int8_t)((bo.result == BENCH_STARTED_A) ? 0 :
                                             (bo.result == BENCH_STARTED_B) ? 1 : -1), bench_guards};
            if (xQueueSend(qMotorBenchReply, &reply, 0) != pdPASS) g_stats[TASK_MOTOR].q_drops++;
        }
        if (out.duty == 0)   /* servo trim: the HAL takes it only while stopped and valid (MD10C: no-op) */
            (void)hal_motor_set_servo_trim(out.cc.servo_neutral_us, out.cc.servo_deadband_us);
        char cause = out.ms.stop_cause ? out.ms.stop_cause : out.cc.stop_cause;
        if (cause) {   /* measured limit-edge -> PWM-0 latency (edge timestamped by IRQ) */
            uint64_t edge = hal_limit_last_activation_us(cause);
            uint64_t t_off = time_us_64();
            if (edge && t_off >= edge && t_off - edge < 1000000u) {
                lat_last = (uint32_t)(t_off - edge);
                if (lat_last > lat_worst) lat_worst = lat_last;
            }
        }
        /* 2) latch / clear faults (never through a queue) */
        if (out.ms.new_faults) {
            xEventGroupSetBits(egFaults, out.ms.new_faults);
            app_log(TASK_MOTOR, LOG_FAULT, 0, (int32_t)out.ms.new_faults);
        }
        if (out.ms.clear_faults) xEventGroupClearBits(egFaults, FAULT_ALL_MASK);
        /* 3) events + calibration replies */
        if (s_mc.entered_cal) {
            motion_evt_t e = { MEVT_CALIBRATING, 0, 0, 0, 0, 0.0f };
            send_evt(&e);
        }
        for (uint8_t i = 0; i < out.ms.n_evt; i++) send_evt(&out.ms.evt[i]);
        if (in->has_cmd && out.ms.n_evt == 0 && in->cmd.kind != MCMD_STOP)
            app_log(TASK_MOTOR, LOG_CMD_REFUSED, in->cmd.kind, 0);
        flush_replies(&out.cc);

        /* 4) flash (motor is off: cal_ctl only asks from IDLE / parked; checked again here) */
        if (out.cc.want_save || out.cc.want_clear) {
            mc_outputs_t o2;
            memset(&o2, 0, sizeof o2);
            if (out.duty != 0 || hal_motor_duty() != 0) {
                cc_store_done(&s_mc.cc, out.cc.want_save, false, "motor not stopped", in->now_ms, &o2.cc);
            } else if (out.cc.want_save) {
                do_save(in->now_ms, &o2);
            } else {
                do_clear(in->now_ms, &o2);
            }
            hal_motor_drive_level(-1, 0);            /* belt and braces: still off */
            flush_replies(&o2.cc);
            last_cal_status_ms = 0;                  /* publish now */
        } else if (rail_save_requested) {
            bool actuator_motion = !have_gate || gate.demo_running || gate.auto_drop_running ||
                (links & (STATUS_RESET_TEST_ACTIVE | STATUS_DROP_ACTIVE)) != 0;
            const char *blocked = auto_rail_cal_save_block(rail.phase, motor_quiet(&out),
                jog.phase != JOG_MOVING && jog.phase != JOG_SETTLING,
                !bench.running && !bench.armed, in->raw_right,
                in->ext_faults || s_mc.ms.faults || out.ms.new_faults, actuator_motion);
            if (blocked) {
                rail.phase = AR_REFUSED; rail.reason = blocked;
            } else {
                uint8_t rec[RAIL_CAL_REC_SIZE];
                size_t n = rail_cal_store_encode(&rail, rail_cal_flash_seq + 1u, rec, sizeof rec);
                if (!n) {
                    rail.phase = AR_REFUSED; rail.reason = "CAL_SAVE_NO_VALID_MEASUREMENT";
                } else if (!hal_store_layout_ok(NULL, NULL)) {
                    rail.phase = AR_REFUSED; rail.reason = "CAL_SAVE_FLASH_LAYOUT_UNSAFE";
                } else {
                    uint32_t us = 0;
                    int rc = hal_store_write(HAL_STORE_RAIL, rec, n, &us);
                    static auto_rail_t verify;
                    auto_rail_init(&verify);
                    uint32_t read_seq = 0;
                    bool ok = rc == 0 && memcmp(hal_store_peek(HAL_STORE_RAIL), rec, n) == 0 &&
                        rail_cal_store_decode(hal_store_peek(HAL_STORE_RAIL), n,
                                              &verify, &read_seq) == REC_OK &&
                        read_seq == rail_cal_flash_seq + 1u;
                    note_flash(rc, us, ok);
                    rail.phase = ok ? AR_IDLE : AR_REFUSED;
                    rail.reason = ok ? "MEASURED_CALIBRATION_SAVED_FLASH" : "CAL_SAVE_READBACK_FAILED";
                    if (ok) { rail_cal_flash_seq = read_seq; rail.calibration_saved = true; }
                }
            }
            rail.calibration_reason = rail.reason;
            rail.result_seq++;
        } else if (xQueueReceive(qStoreReq, &s_sreq, 0) == pdPASS) {
            do_store_req(&out);                      /* 5) at most one flash operation per tick */
            memset(&s_sreq, 0, sizeof s_sreq);
            last_cal_status_ms = 0;
        }

        /* status snapshot for Supervisor/Diagnostics (single writer, overwrite) */
        const motion_safety_t *ms = &s_mc.ms;
        st.ms_state = (uint8_t)ms->st;
        st.dir = jog.phase == JOG_MOVING && jo.duty ? (jo.dir_level == MOTOR_DIR_LEVEL_RIGHT ? 1 : -1) :
                 rail_active && ao.duty ? (ao.dir_level == MOTOR_DIR_LEVEL_RIGHT ? 1 : -1) :
                 bench.running ? (int8_t)bench.dir : (out.calibrating ? 0 : out.ms.dir);
        st.duty = hal_motor_duty();
        st.raw_left = in->raw_left; st.raw_right = in->raw_right;
        st.cond_left = ms->cond_left; st.cond_right = ms->cond_right;
        st.homed = ms->homed; st.aligned_column = ms->aligned_col;
        st.moving = ms_is_moving_state(ms->st) || cc_moving(&s_mc.cc) || bench.running ||
                    (rail_active && rail.phase != AR_DROP_WAIT) ||
                    jog.phase == JOG_MOVING || jog.phase == JOG_SETTLING;
        st.jog_phase = (uint8_t)jog.phase;
        st.jog_dir_level = jog.dir_level;
        st.jog_requested_duty = jog.requested_duty;
        st.jog_actual_duty = hal_motor_duty();
        st.jog_start_cm = jog.start_cm; st.jog_end_cm = jog.end_cm; st.jog_delta_cm = jog.delta_cm;
        st.jog_pwm_off_cm = jog.pwm_off_cm; st.jog_motor_on_ms = jog.motor_on_ms;
        st.jog_settle_samples = jog.settle_samples;
        st.jog_settle_spread_cm = jog.settle_spread_cm;
        st.jog_reason = jog.reason; st.jog_result_seq = jog.result_seq;
        st.bench_armed = bench.armed; st.bench_running = bench.running; st.bench_dir = bench.dir;
        st.bench_level = bench.level; st.bench_completed_level = bench.completed_level;
        st.bench_last_result = bench_last_result; st.bench_result_seq = bench_result_seq;
        st.bench_guard_bits = bench_guards;
        st.auto_phase = (uint8_t)rail.phase;
        st.auto_subsystem_mode = rail.subsystem_mode;
        st.auto_left_only = rail.left_only;
        st.auto_column = rail.column;
        st.auto_sequence_step = rail.sequence_step;
        st.auto_sequence_kind = rail.sequence_kind;
        st.auto_verify_count = rail.verify_count;
        st.auto_home_witnessed = rail.home_witnessed;
        st.auto_manual_home_confirmed = rail.manual_home_confirmed;
        st.auto_manual_reference_valid = rail.manual_reference_valid;
        st.auto_manual_reference_column = rail.manual_reference_column;
        st.auto_timed_only = rail.timed_only;
        st.auto_home_ref_cm = rail.home_ref_cm;
        st.auto_stop_position_cm = rail.stop_position_cm;
        st.auto_observed_coast_cm = rail.observed_coast_cm;
        st.auto_move_start_cm = rail.move_start_cm;
        st.auto_move_end_cm = rail.move_end_cm;
        st.auto_move_id = rail.move_id;
        st.auto_motor_on_ms = rail.move_motor_on_ms;
        st.auto_last_home_c2_on_ms = rail.last_home_c2_on_ms;
        st.auto_reverse_c2_ready = rail.reverse_c2_ready;
        st.auto_planned_motor_on_ms = rail.planned_motor_on_ms;
        st.auto_planned_duty_pct = rail.planned_duty_pct;
        st.auto_planned_on_limit_ms = rail.planned_on_limit_ms;
        st.auto_position_tracked = rail.position_tracked;
        st.auto_position_label = auto_rail_position_label(&rail);
        for (uint8_t c = 0; c < 4u; ++c) {
            ar_timed_plan_t plan;
            const char *block = auto_rail_timed_plan(&rail, c, &plan);
            st.auto_route_block[c] = block ? block : "READY";
            st.auto_route_plan_ms[c] = block ? 0u : plan.total_ms;
            st.auto_route_adj_ms[c] = block ? 0 : plan.adjustment_ms;
            st.auto_route_dir[c] = block ? (int8_t)-1 : (int8_t)plan.dir_level;
        }
        st.auto_gp18_return_pending = rail.gp18_return_pending;
        st.auto_gp18_returning = rail.gp18_returning;
        st.auto_gp18_trip_label = rail.gp18_trip_label;
        st.auto_gp18_return_state = rail.gp18_return_state;
        st.auto_gp18_trip_tau_ms = rail.gp18_trip_tau_ms;
        st.auto_gp18_return_on_ms = rail.gp18_return_on_ms;
        st.auto_gp18_past_c3_ms = rail.gp18_past_c3_ms;
        st.auto_limit_seeking = rail.limit_seeking;
        st.auto_game_active = rail.game_active;
        for (int col = 0; col < 3; ++col) st.auto_game_counts[col] = rail.game_counts[col];
        st.auto_game_state = rail.game_state;
        st.auto_game_reason = rail.game_reason;
        st.auto_game_seq = rail.game_seq;
        st.auto_game_home_in_ms = rail.game_home_pending &&
            (int32_t)(rail.game_home_at_ms - in->now_ms) > 0 ? rail.game_home_at_ms - in->now_ms : 0u;
        {
            ar_timed_plan_t seek;
            const char *block = auto_rail_limit_seek_plan(&rail, &seek);
            st.auto_seek_block = block ? block : "READY";
            st.auto_seek_plan_ms = block ? 0u : seek.total_ms;
        }
        st.auto_planned_cruise_ms = rail.planned_cruise_ms;
        st.auto_planned_approach_ms = rail.planned_approach_ms;
        st.auto_planned_ramp_ms = rail.planned_ramp_ms;
        st.auto_planned_adjustment_ms = rail.planned_adjustment_ms;
        st.auto_planned_travel_cm = rail.planned_travel_cm;
        st.auto_use_approach_profile = rail.use_approach_profile;
        st.auto_estimated_cm = rail.estimated_cm;
        st.auto_planned_coast_cm = rail.planned_coast_cm;
        for (unsigned level = 0; level < 2; ++level)
            for (unsigned role = 0; role < 2; ++role)
                st.auto_speed_cal[level][role] = rail.speed_cal[level][role];
        st.auto_calibration_armed = rail.calibration_armed;
        st.auto_calibration_saved = rail.calibration_saved;
        st.auto_calibration_reason = rail.calibration_reason;
        st.auto_max_actual_pwm = rail.move_max_actual_duty;
        st.auto_dir_level = rail.planned_dir_level;
        st.auto_terminal_phase = rail.terminal_phase;
        st.auto_terminal_reason = rail.terminal_reason;
        st.auto_home_samples = rail.home_samples;
        st.auto_home_inliers = rail.home_inliers;
        st.auto_home_spread_cm = rail.home_spread_cm;
        st.auto_target_cm = rail.target_cm;
        st.auto_tolerance_cm = rail.tolerance_cm;
        st.auto_error_cm = rail.column && in->sonar_valid ? rail.target_cm - in->sonar_cm : 0.0f;
        st.auto_reason = rail.reason;
        st.auto_result_seq = rail.result_seq;
        st.calibrated = ms->calibrated;
        st.x_cm = ms->x; st.x_valid = ms->x_valid;
        st.position_estimated = ms->estimated;
        st.home_estimated = ms->home_estimated;
        st.target_cm = ms->have_target ? ms->target_x : ms->x;
        st.tolerance_cm = ms->cal.tol;
        st.error_cm = ms->have_target && ms->x_valid ? ms->target_x - ms->x : 0.0f;
        st.sonar_raw_cm = ms->raw_cm;
        st.sonar_filtered_cm = ms->filtered_cm;
        st.home_distance_cm = ms->cal.home_raw;
        for (unsigned i = 0; i < 3; ++i) st.survey_column_cm[i] = ms->cal.col_x[i];
        st.survey_marks_mask = ms->marks_mask;
        st.survey_matches_nominals = ms->survey_matches_nominals;
        st.sonar_age_ms = in->sonar_present ? in->sonar_age_ms : UINT32_MAX;
        st.sonar_seq = in->sonar_present ? in->sonar_seq : 0;
        st.sonar_valid = in->sonar_present && in->sonar_valid && in->sonar_age_ms <= SONAR_STALE_MS;
        st.sonar_status = in->sonar_present ? in->sonar_status : US_ST_WAITING;
        st.sonar_sign_known = ms->cal.sign == 1.0f || ms->cal.sign == -1.0f;
        st.sonar_sign = st.sonar_sign_known ? (int8_t)ms->cal.sign : 0;
        st.selected_column = ms->target_col;
        st.fault_bits = ms->faults;
        st.left_raw_triggers = ms->left_raw_triggers;
        st.right_raw_triggers = ms->right_raw_triggers;
        st.stop_latency_last_us = lat_last;
        st.stop_latency_worst_us = lat_worst;
        st.driver_name = hal_motor_driver_name();
        st.pulse_us = hal_motor_pulse_us();
        st.servo_neutral_us = out.cc.servo_neutral_us;
        st.servo_deadband_us = out.cc.servo_deadband_us;
        xQueueOverwrite(qMotorStatus, &st);
        g_stats[TASK_MOTOR].state = ms->st;

        if (last_cal_status_ms == 0 || in->now_ms - last_cal_status_ms >= 100u || out.cc.n_reply) {
            last_cal_status_ms = in->now_ms ? in->now_ms : 1u;
            s_cs.seq = ++tick_n;
#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C
            s_cs.valid = ms->calibrated;
            set_reason(ms->calibrated ? "sonar HOME ready; operator direction/end interlocks set"
                                      : "HOME witness or operator direction/end interlock missing");
#else
            s_cs.valid = ms->cal.valid;
#endif
            s_cs.mode_active = cc_active(&s_mc.cc);
            s_cs.cc_state = (uint8_t)s_mc.cc.st;
            s_cs.map_known = s_mc.cc.map_known;
            s_cs.map_right_level = s_mc.cc.map_right_level;
            s_cs.active = s_active;
            s_cs.draft = s_mc.cc.draft;
            s_cs.jog_cmds = s_mc.cc.jog_cmds;
            s_cs.aborts = s_mc.cc.aborts;
            s_cs.limit_stops = s_mc.cc.limit_stops;
            s_cs.sonar_stops = s_mc.cc.sonar_stops;
            xQueueOverwrite(qCalStatus, &s_cs);
        }
    }
}
