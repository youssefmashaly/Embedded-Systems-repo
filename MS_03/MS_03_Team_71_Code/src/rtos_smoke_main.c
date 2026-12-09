/* rtos_smoke_main.c - P1 smoke test: FreeRTOS starts on the Pico W, one printing task at
 * priority 1 and one 5 ms periodic task at priority 6 that records its wake latency.
 * Motor is initialised OFF before the scheduler and never driven. Not the game firmware. */
#include <stdio.h>
#include "pico/stdlib.h"
#include "FreeRTOS.h"
#include "task.h"
#include "hal.h"
#include "safe_halt.h"

static volatile uint32_t s_worst_late_us, s_wakes;

static void fast_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    uint64_t expect = time_us_64() + 5000;
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(5));
        uint64_t now = time_us_64();
        uint32_t late = now > expect ? (uint32_t)(now - expect) : 0;
        if (late > s_worst_late_us) s_worst_late_us = late;
        expect += 5000;
        s_wakes++;
    }
}

static void print_task(void *arg)
{
    (void)arg;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(1000));
        printf("[SMOKE] tick=%lu wakes=%lu worst_late_us=%lu free_heap=%u min_free=%u\n",
               (unsigned long)xTaskGetTickCount(), (unsigned long)s_wakes,
               (unsigned long)s_worst_late_us, (unsigned)xPortGetFreeHeapSize(),
               (unsigned)xPortGetMinimumEverFreeHeapSize());
    }
}

int main(void)
{
    hal_motor_init();
    stdio_init_all();
    if (xTaskCreate(fast_task, "fast", 256, NULL, 6, NULL) != pdPASS)
        team71_safe_halt(HALT_OBJECT_CREATE, 1);
    if (xTaskCreate(print_task, "print", 512, NULL, 1, NULL) != pdPASS)
        team71_safe_halt(HALT_OBJECT_CREATE, 2);
    vTaskStartScheduler();
    team71_safe_halt(HALT_SCHEDULER_RETURNED, 0);
}
