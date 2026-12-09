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

void hal_servo_init(void)
{
    if (s_servo_ready) return;              /* second call must NOT reset the shared timer */
    uint slice = pwm_gpio_to_slice_num(PIN_SERVO_DROP);
    pwm_config cfg = pwm_get_default_config();
    pwm_config_set_clkdiv(&cfg, (float)clock_get_hz(clk_sys) / 1000000.0f);  /* 1 us per count */
    pwm_config_set_wrap(&cfg, SERVO_PWM_PERIOD_US - 1u);                       /* 20 ms = 50 Hz */
    pwm_init(slice, &cfg, false);
    pwm_set_gpio_level(PIN_SERVO_DROP, DROP_SERVO_CLOSED_US);    /* both CLOSED before output */
    pwm_set_gpio_level(PIN_SERVO_RESET, RESET_SERVO_CLOSED_US);
    gpio_set_function(PIN_SERVO_DROP, GPIO_FUNC_PWM);
    gpio_set_function(PIN_SERVO_RESET, GPIO_FUNC_PWM);
    pwm_set_enabled(slice, true);
    s_servo_ready = true;
    s_servo_inits++;
}

void hal_servo_set_us(hal_gate_t gate, uint16_t pulse_us)
{
    if (!s_servo_ready) return;
    if (pulse_us < 500u)  pulse_us = 500u;
    if (pulse_us > 2500u) pulse_us = 2500u;
    pwm_set_gpio_level(gate == HAL_GATE_DROP ? PIN_SERVO_DROP : PIN_SERVO_RESET, pulse_us);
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
