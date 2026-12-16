/* hal_io.c - buttons, servos (slice 7), buzzer (gated). */
#include "hal.h"
#include "pins.h"
#include "tuning.h"

#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "hardware/clocks.h"

/* ---------------- Buttons ---------------- */
static const uint8_t k_btn_pins[6] = {
    PIN_BTN_COL1, PIN_BTN_COL2, PIN_BTN_COL3, PIN_BTN_DROP, PIN_BTN_CONFIRM, PIN_BTN_START_OVER
};

void hal_buttons_init(void)
{
    for (unsigned i = 0; i < 6; i++) {
        gpio_init(k_btn_pins[i]);
        gpio_set_dir(k_btn_pins[i], GPIO_IN);
        gpio_pull_up(k_btn_pins[i]);
    }
}

uint8_t hal_buttons_raw_pressed(void)
{
    uint32_t all = gpio_get_all();
    uint8_t m = 0;
    for (unsigned i = 0; i < 6; i++)
        if (!(all & (1u << k_btn_pins[i]))) m |= (uint8_t)(1u << i);   /* active-low */
    return m;
}

/* ---------------- Servos: GP14 (A) + GP15 (B) share slice 7 ---------------- */
static bool     s_servo_ready;
static uint32_t s_servo_inits;
static bool     s_reset_pwm_active;
static uint16_t s_reset_last_us;

void hal_servo_reset_off(void)
{
    /* Load SIO LOW before making GP14 an output. External pull-down is still needed
     * during reset/BOOTSEL and when the Pico is unpowered. */
    gpio_put(PIN_SERVO_RESET, 0);
    gpio_set_dir(PIN_SERVO_RESET, GPIO_OUT);
    gpio_set_function(PIN_SERVO_RESET, GPIO_FUNC_SIO);
    gpio_pull_down(PIN_SERVO_RESET);
    if (s_servo_ready) pwm_set_gpio_level(PIN_SERVO_RESET, 0);
    s_reset_pwm_active = false;
    s_reset_last_us = 0;
}

void hal_servo_init(void)
{
    if (s_servo_ready) return;              /* second call must NOT reset the shared timer */
    uint slice = pwm_gpio_to_slice_num(PIN_SERVO_DROP);
    pwm_config cfg = pwm_get_default_config();
    pwm_config_set_clkdiv(&cfg, (float)clock_get_hz(clk_sys) / 1000000.0f);  /* 1 us per count */
    pwm_config_set_wrap(&cfg, SERVO_PWM_PERIOD_US - 1u);                       /* 20 ms = 50 Hz */
    pwm_init(slice, &cfg, false);
    pwm_set_gpio_level(PIN_SERVO_DROP, DROP_SERVO_CLOSED_US);
    pwm_set_gpio_level(PIN_SERVO_RESET, 0);
    /* Servo signal pads: 12 mA + fast slew instead of the 4 mA/slow default (bench
     * reported a weak SG90 drop signal). Pad settings persist across PWM/SIO. */
    gpio_set_drive_strength(PIN_SERVO_DROP, GPIO_DRIVE_STRENGTH_12MA);
    gpio_set_slew_rate(PIN_SERVO_DROP, GPIO_SLEW_RATE_FAST);
    gpio_set_drive_strength(PIN_SERVO_RESET, GPIO_DRIVE_STRENGTH_12MA);
    gpio_set_slew_rate(PIN_SERVO_RESET, GPIO_SLEW_RATE_FAST);
    gpio_set_function(PIN_SERVO_DROP, GPIO_FUNC_PWM);
    hal_servo_reset_off();       /* GP14 stays SIO LOW while shared slice runs GP15 */
    pwm_set_enabled(slice, true);
    s_servo_ready = true;
    s_servo_inits++;
}

void hal_servo_set_us(hal_gate_t gate, uint16_t pulse_us)
{
    if (!s_servo_ready) return;
    if (gate == HAL_GATE_RESET && !s_reset_pwm_active) return;
    if (gate == HAL_GATE_RESET && RESET_SERVO_EXPERIMENTAL_600US_ENABLED) {
        /* No alternate HAL path may bypass the bench probe's 50 us step rule. */
        (void)hal_servo_reset_arm_us(pulse_us);
        return;
    }
    if (gate == HAL_GATE_DROP) {
        /* Physical SG90 endpoints have been verified only in this window. */
        if (pulse_us < DROP_SERVO_MIN_SAFE_US) pulse_us = DROP_SERVO_MIN_SAFE_US;
        if (pulse_us > DROP_SERVO_MAX_SAFE_US) pulse_us = DROP_SERVO_MAX_SAFE_US;
    } else {
        if (pulse_us < RESET_SERVO_MIN_SAFE_US) pulse_us = RESET_SERVO_MIN_SAFE_US;
        if (pulse_us > RESET_SERVO_MAX_SAFE_US) pulse_us = RESET_SERVO_MAX_SAFE_US;
    }
    pwm_set_gpio_level(gate == HAL_GATE_DROP ? PIN_SERVO_DROP : PIN_SERVO_RESET, pulse_us);
}

bool hal_servo_reset_arm_us(uint16_t pulse_us)
{
    if (!s_servo_ready || pulse_us < RESET_SERVO_MIN_SAFE_US ||
        pulse_us > RESET_SERVO_PROBE_MAX_US || pulse_us == RESET_SERVO_KNOWN_UP_STALL_US)
        return false;
    if (RESET_SERVO_EXPERIMENTAL_600US_ENABLED) {
        if (!s_reset_pwm_active) {
            if (pulse_us != RESET_SERVO_CLOSED_US) return false;
        } else {
            int32_t delta = (int32_t)pulse_us - (int32_t)s_reset_last_us;
            if (delta != (int32_t)RESET_SERVO_EXPERIMENTAL_STEP_US &&
                delta != -(int32_t)RESET_SERVO_EXPERIMENTAL_STEP_US) return false;
        }
    }
    pwm_set_gpio_level(PIN_SERVO_RESET, pulse_us);
    gpio_set_function(PIN_SERVO_RESET, GPIO_FUNC_PWM);
    s_reset_pwm_active = true;
    s_reset_last_us = pulse_us;
    return true;
}

bool hal_servo_reset_test_step_us(uint16_t pulse_us)
{
    if (!s_servo_ready || !s_reset_pwm_active ||
        pulse_us < RESET_SERVO_TEST_OPEN_US || pulse_us > RESET_SERVO_CLOSED_US + RESET_SERVO_SEAT_PUSH_US)
        return false;
    int32_t delta = (int32_t)pulse_us - (int32_t)s_reset_last_us;
    /* OPENING moves down in SMOOTH steps; CLOSING moves up in CLOSE steps. */
    const bool seat = pulse_us == RESET_SERVO_CLOSED_US &&
                      delta == (int32_t)RESET_SERVO_TEST_SEAT_STEP_US; /* only into CLOSED */
    /* Seat push: only CLOSED <-> CLOSED + RESET_SERVO_SEAT_PUSH_US. */
    const bool push = RESET_SERVO_SEAT_PUSH_US != 0u &&
        ((pulse_us == RESET_SERVO_CLOSED_US + RESET_SERVO_SEAT_PUSH_US && s_reset_last_us == RESET_SERVO_CLOSED_US) ||
         (pulse_us == RESET_SERVO_CLOSED_US && s_reset_last_us == RESET_SERVO_CLOSED_US + RESET_SERVO_SEAT_PUSH_US));
    if (!push && pulse_us > RESET_SERVO_CLOSED_US) return false;
    if (!seat && !push && delta != -(int32_t)RESET_SERVO_TEST_SMOOTH_STEP_US &&
        delta != (int32_t)RESET_SERVO_TEST_SMOOTH_STEP_US &&
        delta != (int32_t)RESET_SERVO_TEST_CLOSE_STEP_US) return false;
    pwm_set_gpio_level(PIN_SERVO_RESET, pulse_us);
    s_reset_last_us = pulse_us;
    return true;
}

bool hal_servo_reset_pwm_active(void) { return s_reset_pwm_active; }

bool hal_servo_drop_push_us(uint16_t pulse_us)
{
    if (!s_servo_ready || (uint32_t)pulse_us + DROP_CLOSE_PUSH_US < DROP_SERVO_MIN_SAFE_US ||
        pulse_us > DROP_SERVO_MAX_SAFE_US + DROP_CLOSE_PUSH_US)
        return false;
    pwm_set_gpio_level(PIN_SERVO_DROP, pulse_us);
    return true;
}

uint32_t hal_servo_init_count(void) { return s_servo_inits; }

/* ---------------- Buzzer: GP19 = slice 1 channel B ---------------- */
#if TEAM71_BUZZER_ENABLED
static uint s_bz_slice;
void hal_buzzer_init(void)
{
    s_bz_slice = pwm_gpio_to_slice_num(PIN_BUZZER);
    pwm_set_gpio_level(PIN_BUZZER, 0);
    gpio_set_function(PIN_BUZZER, GPIO_FUNC_PWM);
}

void hal_buzzer_tone(uint32_t freq_hz)
{
    if (freq_hz == 0) { pwm_set_gpio_level(PIN_BUZZER, 0); pwm_set_enabled(s_bz_slice, false); return; }
    uint32_t clk = clock_get_hz(clk_sys);
    uint32_t div = clk / (freq_hz * 65536u) + 1u;          /* integer divider so wrap fits 16 bits */
    if (div > 255u) div = 255u;
    uint32_t wrap = clk / (div * freq_hz) - 1u;
    if (wrap > 65535u) wrap = 65535u;
    pwm_set_clkdiv_int_frac(s_bz_slice, (uint8_t)div, 0);
    pwm_set_wrap(s_bz_slice, (uint16_t)wrap);
    pwm_set_gpio_level(PIN_BUZZER, (uint16_t)(wrap / 2u));  /* 50 % square wave */
    pwm_set_enabled(s_bz_slice, true);
}
bool hal_buzzer_hw_enabled(void) { return true; }
#else
/* Gate OFF: GP19 stays in its reset state (input). Nothing here touches it. */
void hal_buzzer_init(void) {}
void hal_buzzer_tone(uint32_t freq_hz) { (void)freq_hz; }
bool hal_buzzer_hw_enabled(void) { return false; }
#endif
