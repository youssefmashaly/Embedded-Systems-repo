#ifndef MANUAL_JOG_H
#define MANUAL_JOG_H
#include <stdbool.h>
#include <stdint.h>

typedef enum { JOG_IDLE, JOG_MOVING, JOG_SETTLING, JOG_STOPPED, JOG_REFUSED, JOG_FAULT } jog_phase_t;
typedef enum { JOG_CMD_NONE, JOG_CMD_A, JOG_CMD_B, JOG_CMD_STOP } jog_cmd_t;
typedef struct {
    uint32_t now_ms, sonar_age_ms, sonar_seq;
    float sonar_cm;
    bool sonar_valid, gp18_high, link_up, actuator_safe, other_motor_idle, external_fault;
    jog_cmd_t cmd;
    uint8_t duty;
} jog_input_t;
typedef struct { uint8_t duty; int8_t dir_level; bool fault; } jog_output_t;
typedef struct {
    jog_phase_t phase;
    uint8_t requested_duty, actual_duty;
    int8_t dir_level;
    float start_cm, end_cm, delta_cm, pwm_off_cm;
    uint32_t start_ms, lease_ms, settle_ms, last_seq, result_seq, cooldown_until_ms;
    uint32_t motor_on_ms, last_output_ms;
    uint8_t previous_output_duty, max_actual_duty;
    uint8_t wrong_way_witnesses;
    uint8_t settle_samples;
    float settle_echo[3], settle_spread_cm;
    bool require_release;
    const char *reason;
} manual_jog_t;
void manual_jog_init(manual_jog_t *j);
void manual_jog_step(manual_jog_t *j, const jog_input_t *in, jog_output_t *out);
void manual_jog_record_output(manual_jog_t *j, uint32_t now_ms, uint8_t actual_duty);
const char *manual_jog_phase_name(jog_phase_t phase);
#endif
