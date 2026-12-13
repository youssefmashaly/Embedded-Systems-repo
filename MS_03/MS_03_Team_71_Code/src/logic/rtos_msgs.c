/* rtos_msgs.c - names for message enums (pure C, used by Diagnostics and host tests). */
#include "rtos_msgs.h"

const char *fault_bit_name(uint32_t bit)
{
    switch (bit) {
    case FAULT_LIMIT_RIGHT:   return "LIMIT_RIGHT";
    case FAULT_LIMIT_LEFT:    return "LIMIT_LEFT";
    case FAULT_WRONG_END:     return "WRONG_END";
    case FAULT_BOTH_LIMITS:   return "BOTH_LIMITS";
    case FAULT_LIMIT_STUCK:   return "LIMIT_STUCK";
    case FAULT_SONAR_STALE:   return "SONAR_STALE";
    case FAULT_SONAR_INVALID: return "SONAR_INVALID";
    case FAULT_SONAR_JUMP:    return "SONAR_JUMP";
    case FAULT_MOVE_TIMEOUT:  return "MOVE_TIMEOUT";
    case FAULT_NOT_ALIGNED:   return "NOT_ALIGNED";
    case FAULT_GATE_OPEN:     return "GATE_OPEN";
    case FAULT_ACTUATOR:      return "ACTUATOR";
    case FAULT_QUEUE_FULL:    return "QUEUE_FULL";
    case FAULT_HOMING:        return "HOMING";
    case FAULT_SUPERVISOR:    return "SUPERVISOR";
    case FAULT_STALL:         return "STALL";
    default:                  return "?";
    }
}

const char *mevt_name(uint8_t kind)
{
    static const char *const k[MEVT_COUNT] = {
        "NONE", "MOVING", "ALIGNED", "STOPPED", "LIMIT_HIT", "ABORTED", "STALE_SONAR", "FAULT",
        "HOMED", "FAULT_CLEARED", "REFUSED", "CALIBRATING", "HOME_ESTIMATED",
        "REFERENCE_CAPTURED", "COLUMN_MARKED"
    };
    return kind < MEVT_COUNT ? k[kind] : "?";
}

const char *us_status_name(uint8_t st)
{
    static const char *const k[US_ST_COUNT] = {
        "WAITING", "OK", "NO_ECHO", "TIMEOUT", "OUT_OF_RANGE", "ECHO_STUCK_HIGH", "JUMP", "TRIGGER_FAIL"
    };
    return st < US_ST_COUNT ? k[st] : "?";
}

const char *cam_result_name(uint8_t r)
{
    static const char *const k[] = { "NONE", "VALID", "INVALID", "ERROR", "TIMEOUT" };
    return r <= CAM_TIMEOUT ? k[r] : "?";
}

const char *wt_stage_name(int s)
{
    static const char *const n[WT_COUNT] = { "config", "radio init", "SSID found", "joined", "got IP",
                                             "TCP connect", "done" };
    return (unsigned)s < WT_COUNT ? n[s] : "?";
}
const char *wt_result_name(int r) { return r == WT_PASS ? "PASS" : r == WT_SKIP ? "SKIP" : "FAIL"; }
