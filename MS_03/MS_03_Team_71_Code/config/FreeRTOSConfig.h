/*
 * FreeRTOSConfig.h - Team 71, FreeRTOS-Kernel V11.3.3 (official), RP2040 port, single core.
 * Application task parameters are NOT here: they live in config/rtos_config.h.
 *
 * Decisions (justified in docs/RTOS_ARCHITECTURE.md):
 *  - Preemptive, 1 ms tick, 8 priorities (0 idle .. 7; app uses 1..6, 7 unused/reserved).
 *  - Single core (core 0). configNUMBER_OF_CORES = 1: one owner per resource is simpler and the
 *    RP2040 SMP port's cross-core locking is not needed.
 *  - Allocation: our 7 tasks + queues + event groups are STATIC (visible in the link map/size
 *    report, cannot fail at runtime). Dynamic allocation stays ON for lwIP/cyw43/SDK internals,
 *    served by heap_4 (coalescing, no fragmentation growth from mbox/semaphore churn).
 *  - Stack overflow check method 2 + malloc-failed hook: both force the motor off (main.c hooks).
 */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/* ---------------- scheduler ---------------- */
#define configUSE_PREEMPTION                    1
#define configUSE_TIME_SLICING                  1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 0
#define configUSE_TICKLESS_IDLE                 0
#define configTICK_RATE_HZ                      ( ( TickType_t ) 1000 )
#define configMAX_PRIORITIES                    8
#define configMINIMAL_STACK_SIZE                ( ( configSTACK_DEPTH_TYPE ) 256 )   /* words */
#define configMAX_TASK_NAME_LEN                 16
#define configTICK_TYPE_WIDTH_IN_BITS           TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD                 1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES   1
#define configQUEUE_REGISTRY_SIZE               32   /* 25 static queues, including web command/ack */
#define configENABLE_BACKWARD_COMPATIBILITY     1   /* lwIP contrib FreeRTOS sys_arch.c still uses portTICK_RATE_MS */
#define configNUM_THREAD_LOCAL_STORAGE_POINTERS 5
#define configUSE_MINI_LIST_ITEM                1
#define configSTACK_DEPTH_TYPE                  uint32_t
#define configMESSAGE_BUFFER_LENGTH_TYPE        size_t
#define configUSE_NEWLIB_REENTRANT              0

/* ---------------- memory ---------------- */
#define configSUPPORT_STATIC_ALLOCATION         1
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configKERNEL_PROVIDED_STATIC_MEMORY     1   /* idle + timer task buffers from the kernel */
#define configTOTAL_HEAP_SIZE                   ( 64 * 1024 )   /* heap_4; Wi-Fi/lwIP internals; measure min-ever-free */
#define configAPPLICATION_ALLOCATED_HEAP        0
#define configHEAP_CLEAR_MEMORY_ON_FREE         0

/* ---------------- hooks / checks ---------------- */
#define configUSE_IDLE_HOOK                     0
#define configUSE_TICK_HOOK                     0
#define configCHECK_FOR_STACK_OVERFLOW          2
#define configUSE_MALLOC_FAILED_HOOK            1
#define configUSE_DAEMON_TASK_STARTUP_HOOK      0
#define configRECORD_STACK_HIGH_ADDRESS         1

/* ---------------- stats / trace ---------------- */
#define configGENERATE_RUN_TIME_STATS           0   /* wake latency is measured by our own probes */
#define configUSE_TRACE_FACILITY                1   /* uxTaskGetSystemState for the `rtos` command */
#define configUSE_STATS_FORMATTING_FUNCTIONS    0

/* ---------------- synchronisation ---------------- */
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
#define configUSE_COUNTING_SEMAPHORES           1
#define configUSE_QUEUE_SETS                    0
#define configUSE_TASK_NOTIFICATIONS            1

/* ---------------- software timers ----------------
 * Used by the SDK async_context (cyw43). The daemon must stay BELOW the motor (6) and sonar (5)
 * tasks so radio housekeeping can never delay them. */
#define configUSE_TIMERS                        1
#define configTIMER_TASK_PRIORITY               2
#define configTIMER_QUEUE_LENGTH                10
#define configTIMER_TASK_STACK_DEPTH            512

#define configUSE_CO_ROUTINES                   0
#define configMAX_CO_ROUTINE_PRIORITIES         1

/* ---------------- RP2040 port ---------------- */
#define configNUMBER_OF_CORES                   1
#define configTICK_CORE                         0
#define configRUN_MULTIPLE_PRIORITIES           0
#define configSUPPORT_PICO_SYNC_INTEROP         1
#define configSUPPORT_PICO_TIME_INTEROP         1

/* ---------------- assert: motor off, then halt (see main.c) ---------------- */
#if !defined(__ASSEMBLER__)
void team71_assert_failed(const char *file, int line);
#endif
#define configASSERT( x )    do { if( !( x ) ) team71_assert_failed( __FILE__, __LINE__ ); } while( 0 )

/* ---------------- optional API ---------------- */
#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_xTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#define INCLUDE_eTaskGetState                   1
#define INCLUDE_xTimerPendFunctionCall          1
#define INCLUDE_xTaskAbortDelay                 0
#define INCLUDE_xTaskGetHandle                  1
#define INCLUDE_xTaskResumeFromISR              1
#define INCLUDE_xQueueGetMutexHolder            1
#define INCLUDE_xEventGroupSetBitFromISR        1

#endif /* FREERTOS_CONFIG_H */
