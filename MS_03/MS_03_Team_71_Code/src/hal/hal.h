/*
 * hal.h - thin Pico SDK hardware layer. No printf, no sleeps, no RTOS calls (except the
 * notify callback the echo ISR invokes). In the RTOS build each group has ONE owner task:
 *   hal_motor_*, hal_limit_*  -> MotorSafetyMotion task
 *   hal_store_write/erase     -> MotorSafetyMotion task ONLY, and only with PWM 0 (blocks the CPU)
 *   hal_store_peek/layout     -> anyone (read-only XIP view)
 *   hal_echo_*                -> Ultrasonic task (+ echo ISR)
 *   hal_buttons_*             -> Buttons task
 *   hal_servo_*, hal_buzzer_* -> Actuators task
 * main() may call the *_init functions BEFORE the scheduler starts (motor first).
 */
#ifndef HAL_H
#define HAL_H

#include <stdbool.h>
#include <stdint.h>

/* ---------- Motor: one driver per build, TEAM71_MOTOR_DRIVER (tuning.h) ----------
 *   MD10C (default, the confirmed hardware): PWM GP16 20 kHz, DIR GP17 (hal_motor_limits.c). off = PWM level 0.
 *   SERVO_CR (optional, not the team hardware): MG996R continuous-rotation servo, 50 Hz pulse on GP16 (hal_motor_servo_cr.c).
 *                       dir_level = SIGN of the offset from neutral (1 = +); off = neutral pulse, still
 *                       running. GP17 unused (input, pull-down). */
void hal_motor_init(void);                       /* safe output BEFORE the pin becomes PWM */
/* Applies duty (0..MOTOR_MAX_DUTY_PCT) in direction dir_level (0/1; -1 or duty 0 = motor off).
 * Which level means "right" is a CALIBRATION value (runtime record), not known to the HAL.
 * Never reverses while powered: if asked to, it forces "off" and returns false (the safety
 * logic owns the real dead-time). */
bool hal_motor_drive_level(int8_t dir_level, uint8_t duty_pct);
void hal_motor_off(void);                        /* MD10C: PWM 0, DIR unchanged; servo: neutral pulse */
uint8_t hal_motor_duty(void);                    /* last applied duty % */
/* Servo trim (neutral / deadband, us). Applied only while stopped and only if valid; returns false
 * otherwise and in an MD10C build. MotorSafetyMotion task only. */
bool hal_motor_set_servo_trim(uint16_t neutral_us, uint16_t deadband_us);
uint16_t hal_motor_pulse_us(void);               /* servo: pulse now being output (us); MD10C: 0 */
const char *hal_motor_driver_name(void);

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
void hal_servo_reset_off(void);                  /* GP14 SIO output LOW; slice 7 B/GP15 remains active */
bool hal_servo_reset_arm_us(uint16_t pulse_us); /* explicit first pulse; never called during startup */
bool hal_servo_reset_test_step_us(uint16_t pulse_us); /* bounded 5 us step (+50 seat / seat push), test cycle only */
bool hal_servo_drop_push_us(uint16_t pulse_us);      /* GP15 within the verified window +/- DROP_CLOSE_PUSH_US */
bool hal_servo_reset_pwm_active(void);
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

/* ---------- Flash record store: the LAST two 4 KiB sectors of the 2 MiB flash ----------
 * HAL_STORE_CAL = last sector (calibration), HAL_STORE_NET = the one before (Wi-Fi/link record).
 * The firmware image must end below the lowest record sector (hal_store_layout_ok, checked at boot
 * and by tools/build_and_test.sh). A write = erase + program of one sector inside flash_safe_execute():
 * on this single-core FreeRTOS build that disables interrupts on core 0 for the whole operation, so
 * EVERY task (and the tick) is frozen for its duration; the time is measured and returned. */
#include <stddef.h>
typedef enum { HAL_STORE_CAL = 0, HAL_STORE_NET = 1, HAL_STORE_RAIL = 2, HAL_STORE_COUNT } hal_store_id_t;
#define HAL_STORE_SECTOR_BYTES 4096u
bool hal_store_layout_ok(uint32_t *image_end_offset, uint32_t *store_offset);
const uint8_t *hal_store_peek(hal_store_id_t id);                       /* XIP view, HAL_STORE_SECTOR_BYTES */
/* 0 = OK, else a PICO_ERROR_* code (<0). *blocked_us = interrupts-off time. len <= 256 (one page). */
int hal_store_write(hal_store_id_t id, const uint8_t *rec, size_t len, uint32_t *blocked_us);
int hal_store_erase(hal_store_id_t id, uint32_t *blocked_us);

#endif /* HAL_H */
