#ifndef MOTOR_BENCH_H
#define MOTOR_BENCH_H
#include <stdbool.h>
#include <stdint.h>

/* Unloaded, one-shot MD10C direction witness. Does not establish rail direction. */
#define MOTOR_BENCH_LEVEL_COUNT 3u
#define MOTOR_BENCH_MAX_DUTY_PCT 30u
#define MOTOR_BENCH_ARM_MS 10000u
#define MOTOR_BENCH_DEADTIME_MS 350u
enum { BENCH_GUARD_DRIVER = 1u, BENCH_GUARD_FSM = 2u, BENCH_GUARD_PIECES = 4u,
       BENCH_GUARD_LIMIT = 8u, BENCH_GUARD_FAULT = 16u, BENCH_GUARD_CONTROLLER = 32u };
typedef enum { BENCH_NONE, BENCH_ARM, BENCH_A, BENCH_B, BENCH_STOP } bench_cmd_t;
typedef enum { BENCH_NO_REPLY, BENCH_ARMED, BENCH_STARTED_A, BENCH_STARTED_B,
               BENCH_COMPLETED, BENCH_STOPPED, BENCH_REFUSED_INTERLOCK,
               BENCH_REFUSED_NOT_ARMED, BENCH_REFUSED_BUSY, BENCH_REFUSED_DEADTIME,
               BENCH_REFUSED_LEVEL, BENCH_REFUSED_ESCALATION,
               BENCH_ABORTED_FAULT, BENCH_ARM_EXPIRED } bench_result_t;
typedef struct {
    bool armed, running;
    uint8_t dir, level, completed_level;
    uint8_t requested_duty;
    uint16_t duration_ms;
    uint32_t arm_until, run_until, last_stop;
    bool has_stopped;
} motor_bench_t;
typedef struct {
    uint32_t now_ms;
    bool safe;       /* task checked FSM, faults, GP18, and idle outputs */
    bool stop_now;
    bench_cmd_t cmd;
    uint8_t level;   /* arm selects one of three fixed settings; A/B consume that arm */
} bench_input_t;
typedef struct {
    uint8_t duty, level, requested_duty;
    uint16_t duration_ms;
    int8_t dir;
    bench_result_t result;
} bench_output_t;
typedef struct {
    uint8_t result, level, requested_duty, actual_duty;
    uint16_t duration_ms;
    int8_t dir;
    uint8_t guard_bits;
} bench_report_t;
uint8_t motor_bench_duty(uint8_t level);
uint16_t motor_bench_duration(uint8_t level);
void motor_bench_step(motor_bench_t *b, const bench_input_t *in, bench_output_t *out);
const char *motor_bench_result_name(bench_result_t r);
const char *motor_bench_guard_name(uint8_t bits);
#endif
