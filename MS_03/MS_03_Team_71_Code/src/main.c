/*
 * main.c - team71_final (FreeRTOS). Safe hardware init, create every RTOS object, start scheduler.
 * Order matters: the motor PWM is 0 and DIR defined BEFORE anything else, and stays so until the
 * MotorSafetyMotion task decides otherwise. Gates are commanded closed before the scheduler.
 */
#include "pico/stdlib.h"
#include "pico/rand.h"
#include "FreeRTOS.h"
#include "task.h"

#include "hal.h"
#include "rtos_app.h"
#include "safe_halt.h"
#include "tuning.h"
#include "calib.h"

int main(void)
{
    hal_motor_init();          /* 1. motor OFF (PWM level 0 before pin mux), DIR low */
    hal_limits_init();         /* 2. NC limit inputs with pull-ups (+ edge timestamps) */
    hal_servo_init();          /* 3. slice 7 configured ONCE, both gates CLOSED */
    hal_buzzer_init();         /* 4. gated: GP19 untouched unless TEAM71_BUZZER_ENABLED=1 */
    hal_buttons_init();        /* 5. GP2..GP7 pull-ups */
    stdio_init_all();          /* 6. USB CDC (only Diagnostics prints) */

    g_boot_id = get_rand_32() & 0x7FFFFFFFu;   /* differs per boot: rejects previous-boot replies */
    if (g_boot_id == 0) g_boot_id = 1;

    /* 7. calibration record: read-only XIP view of the last flash sector; decode + validate + CRC.
     *    Any problem -> INVALID -> the motor refuses every game move (Diagnostics prints the reason). */
    bool layout_ok = hal_store_layout_ok(NULL, NULL);
    cal_boot_select(hal_store_peek(HAL_STORE_CAL), HAL_STORE_SECTOR_BYTES, layout_ok,
                    TEAM71_CALIBRATION_MEASURED != 0, &g_cal_boot);

    rtos_app_create();         /* 8. queues, event groups, 7 tasks; any failure -> safe halt */
    vTaskStartScheduler();
    team71_safe_halt(HALT_SCHEDULER_RETURNED, 0);
}
