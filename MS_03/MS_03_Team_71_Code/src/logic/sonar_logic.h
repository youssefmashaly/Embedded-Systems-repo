/*
 * sonar_logic.h - HC-SR04 sample validation (PURE LOGIC, host-tested).
 * Input: what the echo ISR captured for one ping. Output: status + distance.
 * Rules: no rise -> NO_ECHO; rise but no fall / too long -> TIMEOUT; line already high before the
 * trigger -> ECHO_STUCK_HIGH; outside US_MIN_CM..US_MAX_CM -> OUT_OF_RANGE; a change larger than
 * the carriage could physically move since the last good sample (+ margin) -> JUMP (invalid),
 * unless SONAR_REBASE_COUNT consecutive samples agree with each other (then accepted as the new
 * baseline, so one bad baseline cannot lock the sensor out forever).
 */
#ifndef SONAR_LOGIC_H
#define SONAR_LOGIC_H
#include <stdbool.h>
#include <stdint.h>
#include "rtos_msgs.h"

typedef struct {
    bool     has_last;
    float    last_cm;
    uint64_t last_us;
    uint8_t  jump_run;
    float    jump_ref_cm;
} sonar_filter_t;

typedef struct {
    bool     trigger_ok;        /* the trigger pulse was issued */
    bool     line_high_before;  /* echo already high when we wanted to trigger */
    bool     got_rise, got_fall;
    uint64_t rise_us, fall_us;
    uint64_t now_us;
} sonar_capture_t;

void        sonar_filter_init(sonar_filter_t *f);
us_status_t sonar_evaluate(sonar_filter_t *f, const sonar_capture_t *c, float *cm_out);
float       sonar_width_to_cm(uint32_t width_us);

#endif
