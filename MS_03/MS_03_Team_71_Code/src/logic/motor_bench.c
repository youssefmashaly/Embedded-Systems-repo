#include "motor_bench.h"
#include "tuning.h"
#include <string.h>
_Static_assert(MOTOR_BENCH_MAX_DUTY_PCT <= MOTOR_MAX_DUTY_PCT,
               "unloaded bench output must stay under the MD10C hard duty cap");

uint8_t motor_bench_duty(uint8_t level)
{
    static const uint8_t duty[] = {0, 10, 20, 30};
    return level <= MOTOR_BENCH_LEVEL_COUNT ? duty[level] : 0;
}
uint16_t motor_bench_duration(uint8_t level)
{
    static const uint16_t ms[] = {0, 150, 250, 300};
    return level <= MOTOR_BENCH_LEVEL_COUNT ? ms[level] : 0;
}

void motor_bench_step(motor_bench_t *b, const bench_input_t *in, bench_output_t *out)
{
    memset(out, 0, sizeof *out);
    out->dir = -1;
    const uint32_t now = in->now_ms;
    out->level = b->level;
    out->requested_duty = b->requested_duty;
    out->duration_ms = b->duration_ms;
    if (in->stop_now || in->cmd == BENCH_STOP) {
        b->running = b->armed = false;
        b->last_stop = now; b->has_stopped = true;
        out->result = BENCH_STOPPED;
        return;
    }
    if ((b->running || b->armed) && !in->safe) {
        b->running = b->armed = false;
        b->last_stop = now; b->has_stopped = true;
        out->result = BENCH_ABORTED_FAULT;
        return;
    }
    if (b->running && (int32_t)(now - b->run_until) >= 0) {
        b->running = false; b->last_stop = now; b->has_stopped = true;
        if (b->level > b->completed_level) b->completed_level = b->level;
        out->result = BENCH_COMPLETED;
    }
    if (b->armed && (int32_t)(now - b->arm_until) >= 0) {
        b->armed = false;
        if (out->result == BENCH_NO_REPLY) out->result = BENCH_ARM_EXPIRED;
    }
    if (in->cmd == BENCH_ARM) {
        if (!in->safe || b->running) out->result = BENCH_REFUSED_INTERLOCK;
        else if (in->level < 1 || in->level > MOTOR_BENCH_LEVEL_COUNT) out->result = BENCH_REFUSED_LEVEL;
        else if (in->level > 1 && b->completed_level < in->level - 1) out->result = BENCH_REFUSED_ESCALATION;
        else {
            b->armed = true; b->level = in->level;
            b->requested_duty = motor_bench_duty(b->level);
            b->duration_ms = motor_bench_duration(b->level);
            b->arm_until = now + MOTOR_BENCH_ARM_MS;
            out->level = b->level; out->requested_duty = b->requested_duty;
            out->duration_ms = b->duration_ms;
            out->result = BENCH_ARMED;
        }
    } else if (in->cmd == BENCH_A || in->cmd == BENCH_B) {
        if (!in->safe) out->result = BENCH_REFUSED_INTERLOCK;
        else if (b->running) out->result = BENCH_REFUSED_BUSY;
        else if (!b->armed) out->result = BENCH_REFUSED_NOT_ARMED;
        else if (b->has_stopped && now - b->last_stop < MOTOR_BENCH_DEADTIME_MS)
            out->result = BENCH_REFUSED_DEADTIME;
        else {
            b->armed = false; b->running = true; b->dir = in->cmd == BENCH_A ? 0u : 1u;
            b->run_until = now + b->duration_ms;
            out->result = in->cmd == BENCH_A ? BENCH_STARTED_A : BENCH_STARTED_B;
        }
    }
    if (b->running) { out->duty = b->requested_duty; out->dir = (int8_t)b->dir; }
}

const char *motor_bench_result_name(bench_result_t r)
{
    switch (r) {
    case BENCH_ARMED: return "ARMED";
    case BENCH_STARTED_A: return "STARTED_A";
    case BENCH_STARTED_B: return "STARTED_B";
    case BENCH_COMPLETED: return "COMPLETED";
    case BENCH_STOPPED: return "STOPPED";
    case BENCH_REFUSED_INTERLOCK: return "REFUSED_INTERLOCK";
    case BENCH_REFUSED_NOT_ARMED: return "REFUSED_NOT_ARMED";
    case BENCH_REFUSED_BUSY: return "REFUSED_BUSY";
    case BENCH_REFUSED_DEADTIME: return "REFUSED_DEADTIME";
    case BENCH_REFUSED_LEVEL: return "REFUSED_LEVEL";
    case BENCH_REFUSED_ESCALATION: return "REFUSED_ESCALATION";
    case BENCH_ABORTED_FAULT: return "ABORTED_FAULT";
    case BENCH_ARM_EXPIRED: return "ARM_EXPIRED";
    default: return "NONE";
    }
}

const char *motor_bench_guard_name(uint8_t bits)
{
    if (bits & BENCH_GUARD_DRIVER) return "not_MD10C";
    if (bits & BENCH_GUARD_FSM) return "FSM_not_HOMING_or_IDLE";
    if (bits & BENCH_GUARD_PIECES) return "pieces_present";
    if (bits & BENCH_GUARD_LIMIT) return "GP18_HIGH_or_limit_open";
    if (bits & BENCH_GUARD_FAULT) return "fault_latched";
    if (bits & BENCH_GUARD_CONTROLLER) return "motor_or_calibration_busy";
    return "none";
}
