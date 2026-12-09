/* task_motor.c - P2 SKELETON: periodic loop + heartbeat + wake-latency probe only. Replaced in a later phase. */
#include "rtos_app.h"
#include "hal.h"
void task_motor(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(PERIOD_MOTOR_MS));
        app_wake_probe(TASK_MOTOR, PERIOD_MOTOR_MS);
        app_heartbeat(TASK_MOTOR);
        hal_motor_off();   /* skeleton: motor always off */
    }
}
