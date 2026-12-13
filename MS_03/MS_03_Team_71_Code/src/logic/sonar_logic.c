#include "sonar_logic.h"
#include "tuning.h"
#include <math.h>

void sonar_filter_init(sonar_filter_t *f)
{
    f->has_last = false; f->last_cm = 0.0f; f->last_us = 0; f->jump_run = 0; f->jump_ref_cm = 0.0f;
}

float sonar_width_to_cm(uint32_t width_us) { return (float)width_us * US_SOUND_CM_PER_US / 2.0f; }

us_status_t sonar_evaluate(sonar_filter_t *f, const sonar_capture_t *c, float *cm_out)
{
    *cm_out = -1.0f;
    if (c->line_high_before)            return US_ST_ECHO_STUCK_HIGH;
    if (!c->trigger_ok)                 return US_ST_TRIGGER_FAIL;
    if (!c->got_rise)                   return US_ST_NO_ECHO;
    if (!c->got_fall || c->fall_us < c->rise_us) return US_ST_TIMEOUT;
    uint64_t width = c->fall_us - c->rise_us;
    if (width > US_MAX_ECHO_US)         return US_ST_TIMEOUT;
    float cm = sonar_width_to_cm((uint32_t)width);
    if (cm < US_MIN_CM || cm > US_MAX_CM) {
        *cm_out = cm; /* diagnostic raw echo only; caller must keep valid=false */
        return US_ST_OUT_OF_RANGE;
    }

    if (f->has_last) {
        float dt_s = (float)(c->now_us - f->last_us) / 1e6f;
        float allowed = SONAR_MAX_SPEED_CM_S * dt_s + SONAR_JUMP_MARGIN_CM;
        if (fabsf(cm - f->last_cm) > allowed) {
            if (f->jump_run == 0 || fabsf(cm - f->jump_ref_cm) > SONAR_JUMP_MARGIN_CM) {
                f->jump_run = 1;
                f->jump_ref_cm = cm;
            } else {
                f->jump_run++;
            }
            if (f->jump_run < SONAR_REBASE_COUNT) { *cm_out = cm; return US_ST_JUMP; }
            /* SONAR_REBASE_COUNT mutually consistent samples: accept the new baseline */
        }
    }
    f->has_last = true;
    f->last_cm = cm;
    f->last_us = c->now_us;
    f->jump_run = 0;
    *cm_out = cm;
    return US_ST_OK;
}
