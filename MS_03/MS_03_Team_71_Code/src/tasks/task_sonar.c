/*
 * task_sonar.c - Ultrasonic task (priority 5, 70 ms). Sole owner of GP27 trigger + GP26 echo.
 * Each period: refuse to trigger if Echo is already high (stuck), else trigger (alarm-timed
 * 12 us pulse, no busy-wait) and wait for the ISR notification with a BOUNDED timeout
 * (US_ECHO_WAIT_MS, never portMAX_DELAY). Validate (sonar_logic.c) and publish ONE latest sample
 * with xQueueOverwrite (sequence + timestamp + validity). No printf; status changes go to qLog.
 *
 * ISR -> task: vTaskNotifyGiveFromISR + portYIELD_FROM_ISR. On the Cortex-M0+ there is no
 * BASEPRI: FreeRTOS critical sections mask ALL interrupts, so an echo edge can be timestamped late
 * by at most the longest critical section (+ IRQ entry). Measured ISR body: hal_echo_isr_max_us().
 */
#include "rtos_app.h"
#include "hal.h"
#include "tuning.h"
#include "sonar_logic.h"

static void on_echo_isr(void)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(g_task[TASK_SONAR], &woken);
    portYIELD_FROM_ISR(woken);
}

void task_sonar(void *arg)
{
    (void)arg;
    hal_echo_init(on_echo_isr);
    sonar_filter_t filt;
    sonar_filter_init(&filt);
    uint32_t seq = 0;
    uint8_t prev_status = 0xFF;
    float accepted[3] = {0};
    uint8_t accepted_count = 0, accepted_next = 0;
    uint64_t last_accepted_us = 0;

    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_SONAR_MS));
        app_wake_probe(TASK_SONAR, PERIOD_SONAR_MS);
        app_heartbeat(TASK_SONAR);

        sonar_capture_t cap = { 0 };
        cap.line_high_before = hal_echo_line_high();
        (void)ulTaskNotifyTake(pdTRUE, 0);                       /* drop any stale notification */
        if (!cap.line_high_before) {
            cap.trigger_ok = hal_echo_arm_and_trigger();
            if (!cap.trigger_ok && hal_echo_line_high()) cap.line_high_before = true;
            if (cap.trigger_ok &&
                ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(US_ECHO_WAIT_MS)) == 0)
                hal_echo_disarm();                               /* timeout: stop accepting edges */
        }
        hal_echo_capture_t hc;
        hal_echo_read(&hc);
        cap.got_rise = hc.got_rise; cap.got_fall = hc.got_fall;
        cap.rise_us = hc.rise_us;   cap.fall_us = hc.fall_us;
        cap.now_us = time_us_64();

        sonar_sample_t s;
        us_status_t st = sonar_evaluate(&filt, &cap, &s.cm);
        s.status = (uint8_t)st;
        s.valid = (st == US_ST_OK);
        s.raw_cm = s.cm;
        if (s.valid) {
            /* An isolated missed echo does not poison the median. After a stale
             * gap, discard old-position echoes before admitting a new one. */
            if (last_accepted_us && cap.now_us - last_accepted_us > (uint64_t)SONAR_STALE_MS * 1000u)
                accepted_count = accepted_next = 0;
            accepted[accepted_next] = s.raw_cm;
            accepted_next = (uint8_t)((accepted_next + 1u) % 3u);
            if (accepted_count < 3) accepted_count++;
            float sorted[3] = { accepted[0], accepted[1], accepted[2] };
            for (uint8_t a = 0; a < accepted_count; a++)
                for (uint8_t b = a + 1; b < accepted_count; b++)
                    if (sorted[b] < sorted[a]) { float t = sorted[a]; sorted[a] = sorted[b]; sorted[b] = t; }
            s.cm = accepted_count == 1 ? sorted[0] : accepted_count == 2 ?
                   0.5f * (sorted[0] + sorted[1]) : sorted[1];
            last_accepted_us = cap.now_us;
        }
        s.sequence = ++seq;
        s.timestamp_us = cap.now_us;
        xQueueOverwrite(qSonarLatest, &s);                       /* never blocks, never fails */

        if (s.status != prev_status) app_log(TASK_SONAR, LOG_SONAR, s.status, 0);
        prev_status = s.status;
        g_stats[TASK_SONAR].state = s.status;
    }
}
