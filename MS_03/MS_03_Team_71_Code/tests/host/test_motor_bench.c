#include <stdio.h>
#include "motor_bench.h"
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); return 1; } } while (0)
static bench_output_t tick_level(motor_bench_t *b, uint32_t ms, bool safe, bench_cmd_t cmd, uint8_t level)
{
    bench_input_t in = {ms, safe, false, cmd, level}; bench_output_t out;
    motor_bench_step(b, &in, &out); return out;
}
static bench_output_t tick(motor_bench_t *b, uint32_t ms, bool safe, bench_cmd_t cmd)
{ return tick_level(b, ms, safe, cmd, 1); }
int main(void)
{
    motor_bench_t b = {0}; bench_output_t o;
    CHECK(!b.armed && !b.running); /* startup PWM off */
    CHECK(motor_bench_guard_name(BENCH_GUARD_LIMIT)[0] == 'G');
    o = tick(&b, 1, true, BENCH_A); CHECK(o.result == BENCH_REFUSED_NOT_ARMED && o.duty == 0);
    o = tick(&b, 2, false, BENCH_ARM); CHECK(o.result == BENCH_REFUSED_INTERLOCK);
    o = tick(&b, 3, true, BENCH_ARM); CHECK(o.result == BENCH_ARMED && o.duty == 0);
    o = tick(&b, 4, true, BENCH_A); CHECK(o.result == BENCH_STARTED_A && o.dir == 0 && o.duty == 10);
    o = tick(&b, 5, true, BENCH_B); CHECK(o.result == BENCH_REFUSED_BUSY && o.dir == 0);
    o = tick(&b, 154, true, BENCH_NONE); CHECK(o.result == BENCH_COMPLETED && o.duty == 0);
    o = tick(&b, 155, true, BENCH_ARM); CHECK(o.result == BENCH_ARMED);
    o = tick(&b, 156, true, BENCH_B); CHECK(o.result == BENCH_REFUSED_DEADTIME && o.duty == 0);
    o = tick(&b, 505, true, BENCH_B); CHECK(o.result == BENCH_STARTED_B && o.dir == 1 && o.duty == 10);
    o = tick(&b, 506, false, BENCH_NONE); CHECK(o.result == BENCH_ABORTED_FAULT && o.duty == 0);
    o = tick(&b, 857, true, BENCH_ARM); CHECK(o.result == BENCH_ARMED);
    o = tick(&b, 858, true, BENCH_A); CHECK(o.result == BENCH_STARTED_A);
    bench_input_t stop = {859, true, true, BENCH_NONE, 0};
    motor_bench_step(&b, &stop, &o); CHECK(o.result == BENCH_STOPPED && o.duty == 0 && !b.armed);
    o = tick(&b, 1209, true, BENCH_ARM); CHECK(o.result == BENCH_ARMED);
    o = tick(&b, 1210, false, BENCH_NONE); CHECK(o.result == BENCH_ABORTED_FAULT && !b.armed);
    o = tick(&b, 1211, true, BENCH_B); CHECK(o.result == BENCH_REFUSED_NOT_ARMED);
    o = tick(&b, 1212, true, BENCH_ARM); CHECK(o.result == BENCH_ARMED);
    o = tick(&b, 11212, true, BENCH_NONE); CHECK(o.result == BENCH_ARM_EXPIRED && !b.armed);
    o = tick(&b, 11213, true, BENCH_B); CHECK(o.result == BENCH_REFUSED_NOT_ARMED);
    CHECK(motor_bench_duty(1) == 10 && motor_bench_duration(1) == 150);
    CHECK(motor_bench_duty(2) == 20 && motor_bench_duration(2) == 250);
    CHECK(motor_bench_duty(3) == 30 && motor_bench_duration(3) == 300);
    o = tick_level(&b, 12000, true, BENCH_ARM, 4); CHECK(o.result == BENCH_REFUSED_LEVEL);
    o = tick_level(&b, 12001, true, BENCH_ARM, 3); CHECK(o.result == BENCH_REFUSED_ESCALATION);
    o = tick_level(&b, 12002, true, BENCH_ARM, 2); CHECK(o.result == BENCH_ARMED && o.requested_duty == 20 && o.duration_ms == 250);
    o = tick(&b, 12003, true, BENCH_A); CHECK(o.result == BENCH_STARTED_A && o.duty == 20);
    o = tick(&b, 12253, true, BENCH_NONE); CHECK(o.result == BENCH_COMPLETED && b.completed_level == 2);
    o = tick_level(&b, 12604, true, BENCH_ARM, 3); CHECK(o.result == BENCH_ARMED && o.requested_duty == 30 && o.duration_ms == 300);
    o = tick(&b, 12605, true, BENCH_B); CHECK(o.result == BENCH_STARTED_B && o.dir == 1 && o.duty == 30);
    o = tick(&b, 12905, true, BENCH_NONE); CHECK(o.result == BENCH_COMPLETED && o.duty == 0);
    puts("motor bench PASS: startup off, A/B levels, arm, watchdog, deadtime, stop, fault, expiry");
    return 0;
}
