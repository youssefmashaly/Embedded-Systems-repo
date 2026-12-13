/*
 * rtos_config.h - THE ONLY place for task priorities, periods, stack depths and queue lengths.
 * Stack depths are in 32-bit WORDS (StackType_t), never bytes.
 * Values = Ahmed's initial design (master prompt section 4). Status: INITIAL, NOT MEASURED.
 * Tune from the `rtos` diagnostic table on the bench (stack high-water, worst wake latency).
 */
#ifndef RTOS_CONFIG_H
#define RTOS_CONFIG_H

/* ---------------- task ids (also heartbeat bit numbers in egHeartbeat) ---------------- */
typedef enum {
    TASK_MOTOR = 0, TASK_SONAR, TASK_SUPERVISOR, TASK_BUTTONS, TASK_ACTUATORS, TASK_CAMERA, TASK_DIAG,
    TASK_COUNT
} task_id_t;

/* ---------------- priorities (idle = 0, configMAX_PRIORITIES = 8) ----------------
 * Motor safety is the only task whose lateness can cause physical harm -> highest.
 * Sonar feeds the motor and its echo timing degrades if starved -> second.
 * The FSM must react to motion events within one 10 ms period -> above I/O tasks.
 * Buttons/actuators are human/servo time scale (tens of ms) -> 3.
 * Camera/Wi-Fi is slow, bursty and may block on the network -> 2 (with radio internals).
 * Diagnostics prints over USB and must never delay anything -> 1. */
#define PRIO_MOTOR        6
#define PRIO_SONAR        5
#define PRIO_SUPERVISOR   4
#define PRIO_BUTTONS      3
#define PRIO_ACTUATORS    3
#define PRIO_CAMERA       2
#define PRIO_DIAG         1
/* Radio / network internals: explicitly BELOW motor and sonar.
 * CYW43_TASK_PRIORITY (SDK async_context task) is passed from CMake with this value;
 * TCPIP_THREAD_PRIO is set in config/lwipopts.h to this value;
 * configTIMER_TASK_PRIORITY in FreeRTOSConfig.h is also 2. */
#define PRIO_RADIO        2

/* ---------------- periods (ms) ---------------- */
#define PERIOD_MOTOR_MS        5    /* control + safety loop */
#define PERIOD_SONAR_MS       70    /* = US_PING_PERIOD_MS (HC-SR04 re-trigger spacing) */
#define PERIOD_SUPERVISOR_MS  10
#define PERIOD_BUTTONS_MS     10    /* 5 samples inside the 50 ms debounce window */
#define PERIOD_ACTUATORS_MS   10    /* servo timing resolution (travel estimates are 700 ms) */
#define PERIOD_CAMERA_MS      50    /* event-driven: longest single wait slice (queue/select); heartbeat between */
#define PERIOD_DIAG_MS       250

/* ---------------- stacks (WORDS) ---------------- */
#define STACK_MOTOR       1024   /* motion + calibration state machines, snprintf of calibration replies,
                                    flash record encode (R1: raised from 768) */
#define STACK_SONAR        768
#define STACK_SUPERVISOR  1024   /* fsm_step + output mapping */
#define STACK_BUTTONS      512
#define STACK_ACTUATORS    768
#define STACK_CAMERA      2048   /* lwIP sockets + JSON line buffers */
#define STACK_DIAG        2048   /* 8 KiB: GCC measured task frame 1536 B before nested printf/USB calls */
#define STACK_APP_TOTAL_WORDS (STACK_MOTOR + STACK_SONAR + STACK_SUPERVISOR + STACK_BUTTONS + \
                               STACK_ACTUATORS + STACK_CAMERA + STACK_DIAG)   /* 8192 words = 32 768 B */

/* ---------------- queue lengths ---------------- */
#define QLEN_BUTTONS       16
#define QLEN_WEB_CMD        4
#define QLEN_WEB_ACK        4
#define QLEN_MOTION_CMD     4
#define QLEN_MOTION_EVT     8
#define QLEN_SONAR_LATEST   1    /* xQueueOverwrite: latest sample only */
#define QLEN_ACTUATOR_CMD   8
#define QLEN_ACTUATOR_EVT   8
#define QLEN_CAMERA_REQ     2
#define QLEN_CAMERA_RESULT  4
#define QLEN_LOG           16    /* dropping logs is OK, dropping faults is not (faults use egFaults) */
#define QLEN_DIAG_CMD       4
#define QLEN_CAL_CMD        4    /* Diagnostics -> MotorSafetyMotion "cal ..." commands */
#define QLEN_CAL_REPLY      8    /* MotorSafetyMotion -> Diagnostics replies (lossy, counted) */
#define QLEN_STORE_REQ      1    /* Diagnostics -> MotorSafetyMotion: one Wi-Fi/link record write at a time */
#define QLEN_STORE_RES      2
#define QLEN_CAM_CTL        2    /* Diagnostics -> CameraWiFi: reload config / run "wifi test" */
#define QLEN_WIFI_TEST      8    /* CameraWiFi -> Diagnostics: test stage reports */
#define QLEN_USB_TX         2    /* CameraWiFi -> Diagnostics: validation_requested lines to print on USB */
#define QLEN_RSERVO_CMD     2    /* Diagnostics -> Actuators: "rservo closed|open <us> / test" (reset servo GP14) */
#define QLEN_USB_RX         4    /* Diagnostics -> CameraWiFi: parsed validation_result lines from USB */
#define QLEN_WIFI_CMD       4    /* CameraWiFi -> Diagnostics: bounded dashboard lines */
#define QLEN_WIFI_TX        3    /* Diagnostics -> CameraWiFi: complete telemetry/ack lines */

/* ---------------- heartbeat freshness for the watchdog (ms) ----------------
 * Diagnostics feeds the hardware watchdog only if EVERY task set its heartbeat bit within its limit. */
#define HB_MAX_AGE_MOTOR_MS       50
#define HB_MAX_AGE_SONAR_MS      300
#define HB_MAX_AGE_SUPERVISOR_MS 100
#define HB_MAX_AGE_BUTTONS_MS    100
#define HB_MAX_AGE_ACTUATORS_MS  100
#define HB_MAX_AGE_CAMERA_MS    3500    /* longest bounded network step is 3 s (TCP connect) */
#define HB_MAX_AGE_DIAG_MS      1000

#endif /* RTOS_CONFIG_H */
