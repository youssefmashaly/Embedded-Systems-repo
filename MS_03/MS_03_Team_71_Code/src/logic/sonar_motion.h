#ifndef SONAR_MOTION_H
#define SONAR_MOTION_H
#include "motion_safety.h"

/* Single-far-limit MD10C motion using fresh, validated HC-SR04 position samples. */
void sonar_motion_step(motion_safety_t *m, const ms_inputs_t *in, ms_outputs_t *out);
#endif
