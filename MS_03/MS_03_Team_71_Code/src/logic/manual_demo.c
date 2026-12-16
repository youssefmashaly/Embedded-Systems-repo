#include "manual_demo.h"
#include "tuning.h"
#include <math.h>
#include <string.h>

float manual_demo_target(uint8_t column)
{
    return column == 1 ? COLUMN1_SONAR_CM : column == 2 ? COLUMN2_SONAR_CM :
           column == 3 ? COLUMN3_SONAR_CM : NAN;
}

void manual_demo_init(manual_demo_t *d) { memset(d, 0, sizeof *d); }

void manual_demo_select(manual_demo_t *d, uint8_t column)
{
    d->column = column >= 1 && column <= 3 ? column : 0;
    d->aligned = false; d->stable = 0; d->last_sonar_seq = 0;
    d->witness_status = DEMO_WAITING; d->drop_phase = DEMO_DROP_IDLE;
}

static bool in_target_band(uint8_t column, float cm, float tolerance)
{
    if (column == 3) return cm >= MANUAL_DEMO_C3_MIN_CM && cm <= MANUAL_DEMO_C3_MAX_CM;
    return fabsf(cm - manual_demo_target(column)) <= tolerance;
}

void manual_demo_sample(manual_demo_t *d, uint32_t seq, float cm, float raw_cm, bool valid,
                        bool stopped, bool limit_low, bool no_fault)
{
    if (!d->active || !d->column || d->drop_running) return;
    float tolerance = d->column == 1 ? MANUAL_DEMO_C1_TOLERANCE_CM : MANUAL_DEMO_TOLERANCE_CM;
    float spread = d->column == 1 ? MANUAL_DEMO_C1_SPREAD_CM : MANUAL_DEMO_SPREAD_CM;
    if (!valid || !isfinite(cm) || !isfinite(raw_cm) || !stopped || !limit_low || !no_fault) {
        d->aligned = false; d->stable = 0; d->witness_status = DEMO_SENSOR_UNSTABLE; return;
    }
    if (!in_target_band(d->column, cm, tolerance)) {
        /* A near-edge jitter sample may preserve progress, but never DROP permission. */
        bool near = d->column != 3 &&
                    fabsf(cm - manual_demo_target(d->column)) <= tolerance + MANUAL_DEMO_HYSTERESIS_CM;
        d->aligned = false;
        if (!near) d->stable = 0;
        d->witness_status = near ? DEMO_ALIGNING : DEMO_WAITING;
        return;
    }
    if (!in_target_band(d->column, raw_cm, tolerance)) {
        d->aligned = false; d->stable = 0; d->witness_status = DEMO_SENSOR_UNSTABLE; return;
    }
    if (!seq || seq == d->last_sonar_seq) return;
    d->last_sonar_seq = seq;
    if (!d->stable || fabsf(cm - d->first_cm) > spread) {
        d->first_cm = cm; d->stable = 1; d->aligned = false;
    } else if (d->stable < MANUAL_DEMO_FRESH_ECHOES) {
        d->stable++;
        d->aligned = d->stable >= MANUAL_DEMO_FRESH_ECHOES;
    } else {
        d->aligned = true;
    }
    d->last_cm = cm;
    d->witness_status = d->aligned ? DEMO_READY : DEMO_ALIGNING;
}

bool manual_demo_drop_allowed(const manual_demo_t *d)
{
    return d->active && d->aligned && !d->drop_running && d->column >= 1 && d->column <= 3 &&
           d->counts[d->column - 1] < 3;
}

void manual_demo_drop_complete(manual_demo_t *d, bool closed_without_abort)
{
    if (d->drop_running && closed_without_abort && d->column >= 1 && d->column <= 3 &&
        d->counts[d->column - 1] < 3) d->counts[d->column - 1]++;
    d->drop_running = false; d->aligned = false; d->stable = 0; d->last_sonar_seq = 0;
    d->witness_status = DEMO_WAITING;
    d->drop_phase = closed_without_abort ? DEMO_DROP_COMPLETE : DEMO_DROP_ABORTED;
}

const char *manual_demo_witness_name(uint8_t status)
{
    switch (status) {
    case DEMO_ALIGNING: return "ALIGNING";
    case DEMO_READY: return "DROP_READY";
    case DEMO_SENSOR_UNSTABLE: return "SENSOR_UNSTABLE";
    default: return "WAITING_FOR_POSITION";
    }
}

const char *manual_demo_drop_name(uint8_t phase)
{
    switch (phase) {
    case DEMO_DROP_OPENING: return "OPENING";
    case DEMO_DROP_HOLDING: return "HOLDING";
    case DEMO_DROP_CLOSING: return "CLOSING";
    case DEMO_DROP_COMPLETE: return "COMPLETE";
    case DEMO_DROP_ABORTED: return "ABORTED";
    default: return "IDLE";
    }
}
