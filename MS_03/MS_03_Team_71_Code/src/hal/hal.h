/*
 * hal.h - thin Pico SDK hardware layer. No printf, no sleeps, no RTOS calls (except the
 * notify callback the echo ISR invokes). In the RTOS build each group has ONE owner task:
 *   hal_motor_*, hal_limit_*  -> MotorSafetyMotion task
 *   hal_echo_*                -> Ultrasonic task (+ echo ISR)
 *   hal_buttons_*             -> Buttons task
 *   hal_servo_*, hal_buzzer_* -> Actuators task
 * main() may call the *_init functions BEFORE the scheduler starts (motor first).
 */
#ifndef HAL_H
#define HAL_H

#include <stdbool.h>
#include <stdint.h>

/* ---------- Motor (MD10C: PWM GP16 20 kHz, DIR GP17) ---------- */
typedef enum { HAL_DIR_LEFT = -1, HAL_DIR_NONE = 0, HAL_DIR_RIGHT = 1 } hal_dir_t;
void hal_motor_init(void);                       /* DIR low, PWM level 0 BEFORE the pin becomes PWM */
/* Applies duty (0..MOTOR_MAX_DUTY_PCT) in dir. Never changes DIR while PWM != 0: if asked to,
 * it forces PWM 0 and returns false (the safety state machine owns the real dead-time). */
bool hal_motor_drive(hal_dir_t dir, uint8_t duty_pct);
void hal_motor_off(void);                        /* PWM level 0, DIR unchanged */
uint8_t hal_motor_duty(void);                    /* last applied duty % */

/* ---------- Limit switches (NC, pull-up: HIGH = pressed/open/disconnected) ---------- */
void hal_limits_init(void);
bool hal_limit_right_raw(void);                  /* true = HIGH */
bool hal_limit_left_raw(void);
/* time_us_64() of the last LOW->HIGH (activation) edge, captured by a raw GPIO IRQ that ONLY
 * timestamps (it never acts). Used to MEASURE limit-to-PWM-off latency. 0 = none yet. */
uint64_t hal_limit_last_activation_us(char side);   /* 'L' or 'R' */

/* ---------- Buttons (GP2..GP7, active-low) ---------- */
void     hal_buttons_init(void);
uint8_t  hal_buttons_raw_pressed(void);          /* bit i = button i pressed (btn_id_t order) */

/* ---------- Servos (slice 7, 50 Hz, 1 us per count) ---------- */
typedef enum { HAL_GATE_RESET = 0, HAL_GATE_DROP = 1 } hal_gate_t;
void hal_servo_init(void);                       /* configures slice 7 ONCE; later calls do nothing */
void hal_servo_set_us(hal_gate_t gate, uint16_t pulse_us);
uint32_t hal_servo_init_count(void);             /* diagnostics: how many times slice 7 was configured */

/* ---------- Buzzer (GP19, compile-time gated by TEAM71_BUZZER_ENABLED) ---------- */
void hal_buzzer_init(void);                      /* gate off: does NOT touch GP19 */
void hal_buzzer_tone(uint32_t freq_hz);          /* 0 = silent; gate off: no-op */
bool hal_buzzer_hw_enabled(void);

/* ---------- HC-SR04 echo capture (raw shared GPIO IRQ, edge timestamps) ---------- */
typedef void (*hal_echo_notify_fn)(void);        /* called FROM THE ISR after the falling edge */
void hal_echo_init(hal_echo_notify_fn on_echo_done);
bool hal_echo_line_high(void);
bool hal_echo_arm_and_trigger(void);             /* false = trigger alarm could not be scheduled */
void hal_echo_disarm(void);                      /* stop accepting edges (timeout path) */
typedef struct { bool got_rise, got_fall; uint64_t rise_us, fall_us; } hal_echo_capture_t;
void hal_echo_read(hal_echo_capture_t *c);       /* call after disarm or after the notify */
uint32_t hal_echo_isr_count(void);
uint32_t hal_echo_isr_max_us(void);              /* longest ISR body observed (diagnostics) */

#endif /* HAL_H */
