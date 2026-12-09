/* task_sonar.c - P2 SKELETON: periodic loop + heartbeat + wake-latency probe only. Replaced in a later phase. */
#include "rtos_app.h"
#include "hal.h"
void task_sonar(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_SONAR_MS));
        app_wake_probe(TASK_SONAR, PERIOD_SONAR_MS);
        app_heartbeat(TASK_SONAR);

    }
}
