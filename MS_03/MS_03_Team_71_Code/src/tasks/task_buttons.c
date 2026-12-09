/*
 * task_buttons.c - Buttons task (priority 3, 10 ms). Sole owner of GP2..GP7 sampling.
 * 50 ms stable debounce (debounce.c, host-tested), one PRESS event per accepted press, one
 * RELEASE per accepted release, holding never repeats. Non-blocking send: on a full qButtons the
 * event is DROPPED and counted (q_drops + log). A dropped button can only mean "nothing happens";
 * it can never cause motion, because motion needs an explicit accepted command from the FSM.
 */
#include "rtos_app.h"
#include "hal.h"
#include "tuning.h"
#include "debounce.h"

void task_buttons(void *arg)
{
    (void)arg;
    debounce_t deb[BTN_COUNT];
    uint32_t now = (uint32_t)(time_us_64() / 1000u);
    uint8_t raw = hal_buttons_raw_pressed();
    for (int i = 0; i < BTN_COUNT; i++) debounce_init(&deb[i], (raw >> i) & 1u, now);   /* held at boot: no event */

    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_BUTTONS_MS));
        app_wake_probe(TASK_BUTTONS, PERIOD_BUTTONS_MS);
        app_heartbeat(TASK_BUTTONS);

        now = (uint32_t)(time_us_64() / 1000u);
        raw = hal_buttons_raw_pressed();
        for (int i = 0; i < BTN_COUNT; i++) {
            debounce_edge_t e = debounce_update(&deb[i], (raw >> i) & 1u, now, BUTTON_DEBOUNCE_MS);
            if (e == DEBOUNCE_NO_EDGE) continue;
            btn_event_t ev = { (uint8_t)i, (uint8_t)(e == DEBOUNCE_PRESSED ? BTN_EV_PRESS : BTN_EV_RELEASE),
                               (uint32_t)xTaskGetTickCount() };
            if (xQueueSend(qButtons, &ev, 0) != pdPASS) {
                g_stats[TASK_BUTTONS].q_drops++;
                app_log(TASK_BUTTONS, LOG_BTN_DROP, (int16_t)i, (int32_t)g_stats[TASK_BUTTONS].q_drops);
            }
        }
        g_stats[TASK_BUTTONS].state = raw;    /* raw pressed mask, for the table */
    }
}
