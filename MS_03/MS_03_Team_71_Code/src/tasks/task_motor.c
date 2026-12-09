/*
 * task_motor.c - MotorSafetyMotion task (priority 6, 5 ms, vTaskDelayUntil).
 * SOLE OWNER of GP16 (PWM) / GP17 (DIR) and of the GP18/GP20 limit reads.
 * Every tick, in this order, with NO printf, NO blocking call, NO network:
 *   1. read STOP notification (non-blocking), raw limits, latest sonar sample (peek), gate status,
 *      latched fault bits, and at most one command (non-blocking receive)
 *   2. ms_step() (pure, host-tested safety state machine)
 *   3. write PWM/DIR FIRST, then latch faults in egFaults, then send events (non-blocking)
 * A fault never waits for a queue slot: bits go to egFaults directly; a failed event send itself
 * latches FAULT_QUEUE_FULL. Logs are lossy (qLog).
 */
#include "rtos_app.h"
#include "hal.h"
#include "tuning.h"
#include "motion_safety.h"

void task_motor(void *arg)
{
    (void)arg;
    motion_safety_t ms;
    ms_init(&ms, (uint32_t)(time_us_64() / 1000u), TEAM71_CALIBRATION_MEASURED != 0);
    hal_motor_off();
    motor_status_t st = { 0 };
    uint32_t lat_last = 0, lat_worst = 0;

    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_MOTOR_MS));
        app_wake_probe(TASK_MOTOR, PERIOD_MOTOR_MS);
        app_heartbeat(TASK_MOTOR);

        uint64_t now_us = time_us_64();
        ms_inputs_t in = { 0 };
        in.now_ms = (uint32_t)(now_us / 1000u);
        uint32_t nbits = 0;
        (void)xTaskNotifyWait(0, 0xFFFFFFFFu, &nbits, 0);            /* never blocks */
        in.stop_now = (nbits & MOTOR_NOTIFY_STOP_NOW) != 0;
        in.raw_left = hal_limit_left_raw();
        in.raw_right = hal_limit_right_raw();
        sonar_sample_t s;
        if (xQueuePeek(qSonarLatest, &s, 0) == pdPASS) {
            in.sonar_present = true;
            in.sonar_valid = s.valid != 0;
            in.sonar_status = s.status;
            in.sonar_cm = s.cm;
            in.sonar_seq = s.sequence;
            in.sonar_age_ms = now_us > s.timestamp_us ? (uint32_t)((now_us - s.timestamp_us) / 1000u) : 0u;
        }
        in.gates_closed = (xEventGroupGetBits(egStatus) & STATUS_GATES_CLOSED) != 0;
        in.ext_faults = (uint32_t)xEventGroupGetBits(egFaults) & FAULT_ALL_MASK;
        in.has_cmd = xQueueReceive(qMotionCmd, &in.cmd, 0) == pdPASS;

        ms_outputs_t out;
        ms_step(&ms, &in, &out);

        /* 1) actuate first */
        if (!hal_motor_drive((hal_dir_t)out.dir, out.duty)) {
            /* HAL refused a powered reversal (cannot happen if the state machine is right):
             * the HAL already forced PWM 0; latch so it is visible and investigated. */
            out.new_faults |= FAULT_SUPERVISOR;
        }
        if (out.stop_cause) {   /* measured limit-edge -> PWM-0 latency (edge timestamped by IRQ) */
            uint64_t edge = hal_limit_last_activation_us(out.stop_cause);
            uint64_t t_off = time_us_64();
            if (edge && t_off >= edge && t_off - edge < 1000000u) {
                lat_last = (uint32_t)(t_off - edge);
                if (lat_last > lat_worst) lat_worst = lat_last;
            }
        }
        /* 2) latch / clear faults (never through a queue) */
        if (out.new_faults) {
            xEventGroupSetBits(egFaults, out.new_faults);
            app_log(TASK_MOTOR, LOG_FAULT, 0, (int32_t)out.new_faults);
        }
        if (out.clear_faults) xEventGroupClearBits(egFaults, FAULT_ALL_MASK);
        /* 3) events */
        for (uint8_t i = 0; i < out.n_evt; i++) {
            if (xQueueSend(qMotionEvt, &out.evt[i], 0) != pdPASS) {
                xEventGroupSetBits(egFaults, FAULT_QUEUE_FULL);
                g_stats[TASK_MOTOR].q_drops++;
            }
            app_log(TASK_MOTOR, LOG_MEVT, (int16_t)(out.evt[i].kind | (out.evt[i].column << 8)),
                    (int32_t)out.evt[i].fault_bits);
        }
        if (in.has_cmd && out.n_evt == 0 && in.cmd.kind != MCMD_STOP)
            app_log(TASK_MOTOR, LOG_CMD_REFUSED, in.cmd.kind, 0);

        /* status snapshot for Supervisor/Diagnostics (single writer, overwrite) */
        st.ms_state = (uint8_t)ms.st;
        st.dir = out.dir;
        st.duty = out.duty;
        st.raw_left = in.raw_left; st.raw_right = in.raw_right;
        st.cond_left = ms.cond_left; st.cond_right = ms.cond_right;
        st.homed = ms.homed; st.aligned_column = ms.aligned_col;
        st.moving = ms_is_moving_state(ms.st);
        st.calibrated = ms.calibrated;
        st.x_cm = ms.x; st.x_valid = ms.x_valid;
        st.target_cm = ms.have_target ? ms.target_x : ms.x;
        st.fault_bits = ms.faults;
        st.left_raw_triggers = ms.left_raw_triggers;
        st.right_raw_triggers = ms.right_raw_triggers;
        st.stop_latency_last_us = lat_last;
        st.stop_latency_worst_us = lat_worst;
        xQueueOverwrite(qMotorStatus, &st);
        g_stats[TASK_MOTOR].state = ms.st;
    }
}
