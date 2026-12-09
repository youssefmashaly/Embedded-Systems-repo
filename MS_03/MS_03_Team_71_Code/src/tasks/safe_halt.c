#include "safe_halt.h"
#include "hal.h"

#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "hardware/sync.h"
#include "FreeRTOS.h"
#include "task.h"

#define HALT_MAGIC 0x7E71A17Bu

void team71_safe_halt(halt_code_t code, uint32_t detail)
{
    hal_motor_off();                                   /* first, unconditionally */
    watchdog_hw->scratch[4] = HALT_MAGIC;
    watchdog_hw->scratch[5] = (uint32_t)code;
    watchdog_hw->scratch[6] = detail;
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) {
        for (;;) {                                     /* scheduler never ran: USB still works */
            hal_motor_off();
            printf("{\"type\":\"halt\",\"code\":%u,\"name\":\"%s\",\"detail\":%lu}\n",
                   (unsigned)code, team71_halt_name(code), (unsigned long)detail);
            sleep_ms(1000);
        }
    }
    (void)save_and_disable_interrupts();
    for (;;) {
        hal_motor_off();                               /* watchdog (if enabled) will reboot us */
        __asm volatile ("nop");
    }
}

void team71_halt_record_take(uint32_t *code, uint32_t *detail)
{
    if (watchdog_hw->scratch[4] == HALT_MAGIC) {
        *code = watchdog_hw->scratch[5];
        *detail = watchdog_hw->scratch[6];
    } else {
        *code = 0; *detail = 0;
    }
    watchdog_hw->scratch[4] = 0;
}

const char *team71_halt_name(uint32_t code)
{
    switch (code) {
    case HALT_NONE: return "NONE";
    case HALT_OBJECT_CREATE: return "OBJECT_CREATE_FAILED";
    case HALT_STACK_OVERFLOW: return "STACK_OVERFLOW";
    case HALT_MALLOC_FAILED: return "MALLOC_FAILED";
    case HALT_ASSERT: return "ASSERT";
    case HALT_SCHEDULER_RETURNED: return "SCHEDULER_RETURNED";
    default: return "?";
    }
}

/* ---------------- FreeRTOS hooks ---------------- */
void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    uint32_t tag = 0;   /* first 4 chars of the task name, for the post-reboot report */
    for (int i = 0; i < 4 && name && name[i]; i++) tag |= (uint32_t)(uint8_t)name[i] << (8 * i);
    team71_safe_halt(HALT_STACK_OVERFLOW, tag);
}

void vApplicationMallocFailedHook(void)
{
    team71_safe_halt(HALT_MALLOC_FAILED, xPortGetFreeHeapSize());
}

void team71_assert_failed(const char *file, int line)
{
    (void)file;
    team71_safe_halt(HALT_ASSERT, (uint32_t)line);
}
