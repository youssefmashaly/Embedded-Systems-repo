/* task_supervisor.c - P2 SKELETON: periodic loop + heartbeat + wake-latency probe only. Replaced in a later phase. */
#include "rtos_app.h"
#include "hal.h"
void task_supervisor(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_SUPERVISOR_MS));
        app_wake_probe(TASK_SUPERVISOR, PERIOD_SUPERVISOR_MS);
        app_heartbeat(TASK_SUPERVISOR);
        sup_status_t s = {0}; s.state = FSM_HOMING; xQueueOverwrite(qSupStatus, &s);
    }
}
