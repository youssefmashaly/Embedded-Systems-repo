/*
 * main.c - team71_final (FreeRTOS). Safe hardware init, create every RTOS object, start scheduler.
 * Order matters: the motor PWM is 0 and DIR defined BEFORE anything else, and stays so until the
 * MotorSafetyMotion task decides otherwise. GP14 reset PWM remains OFF at startup.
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
#include <string.h>

int main(void)
{
    hal_servo_reset_off();    /* earliest application action: GP14 defined LOW, no PWM */
    hal_motor_init();          /* 1. motor OFF (PWM level 0 before pin mux), DIR low */
    stdio_init_all();          /* 2. start CDC before other peripheral initialization */
    hal_limits_init();         /* 3. NC limit inputs with pull-ups (+ edge timestamps) */
    hal_servo_init();          /* 4. slice 7 ONCE; GP15 PWM, GP14 SIO LOW/PWM OFF */
    hal_buzzer_init();         /* 5. gated: GP19 untouched unless TEAM71_BUZZER_ENABLED=1 */
    hal_buttons_init();        /* 6. GP2..GP7 pull-ups */

    g_boot_id = get_rand_32() & 0x7FFFFFFFu;   /* differs per boot: rejects previous-boot replies */
    if (g_boot_id == 0) g_boot_id = 1;

    /* 7. calibration record: read-only XIP view of the last flash sector; decode + validate + CRC.
     *    Any problem -> INVALID -> the motor refuses every game move (Diagnostics prints the reason). */
    bool layout_ok = hal_store_layout_ok(NULL, NULL);
    cal_boot_select(hal_store_peek(HAL_STORE_CAL), HAL_STORE_SECTOR_BYTES, layout_ok,
                    TEAM71_CALIBRATION_MEASURED != 0, &g_cal_boot);
#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C
    /* A stored two-switch/sonar record has no meaning for the one-switch rail. */
    g_cal_boot.valid = false;
    g_cal_boot.source = CAL_SRC_NONE;
    cal_ms_invalid(&g_cal_boot.ms);
    strcpy(g_cal_boot.reason, "MD10C rail: actual sonar HOME and direction witness required");
#endif

    rtos_app_create();         /* 8. queues, event groups, 7 tasks; any failure -> safe halt */
    vTaskStartScheduler();
    team71_safe_halt(HALT_SCHEDULER_RETURNED, 0);
}
