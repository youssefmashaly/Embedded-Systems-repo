/* hal_motor_limits.c - MD10C motor outputs (only when TEAM71_MOTOR_DRIVER = MD10C; the MG996R driver is
 * hal_motor_servo_cr.c) and the NC limit inputs (always).
 * MD10C truth table: PWM low -> brake/off; PWM high + DIR -> direction.
 * HARDWARE NOTE (not verified to exist): during reset/boot GP16/GP17 are high-impedance inputs
 * until this code runs. Fit an external pull-down (e.g. 10 kOhm) on the MD10C PWM line so the
 * driver sees "off" while the Pico is in reset. Software cannot replace a physical E-stop. */
#include "hal.h"
#include "pins.h"
#include "tuning.h"

#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"

#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C
static uint     s_slice, s_chan;
static uint16_t s_wrap;
static int8_t   s_level = -1;               /* GP17 level last written (-1 = since init, GP17 low) */
static uint8_t  s_duty;

void hal_motor_init(void)
{
    gpio_init(PIN_MOTOR_DIR);
    gpio_put(PIN_MOTOR_DIR, 0);
    gpio_set_dir(PIN_MOTOR_DIR, GPIO_OUT);

    gpio_init(PIN_MOTOR_PWM);              /* plain output LOW first: no glitch */
    gpio_put(PIN_MOTOR_PWM, 0);
    gpio_set_dir(PIN_MOTOR_PWM, GPIO_OUT);

    s_slice = pwm_gpio_to_slice_num(PIN_MOTOR_PWM);
    s_chan  = pwm_gpio_to_channel(PIN_MOTOR_PWM);
    uint32_t wrap = clock_get_hz(clk_sys) / MOTOR_PWM_FREQ_HZ - 1u;   /* 125 MHz -> 6249 */
    if (wrap > 65535u) wrap = 65535u;
    s_wrap = (uint16_t)wrap;
    pwm_config cfg = pwm_get_default_config();
    pwm_config_set_clkdiv(&cfg, 1.0f);
    pwm_config_set_wrap(&cfg, s_wrap);
    pwm_init(s_slice, &cfg, false);
    pwm_set_chan_level(s_slice, s_chan, 0);  /* 0 % BEFORE the pin is handed to PWM */
    gpio_set_function(PIN_MOTOR_PWM, GPIO_FUNC_PWM);
    pwm_set_enabled(s_slice, true);
    s_level = 0;                           /* GP17 is LOW now */
    s_duty = 0;
}

void hal_motor_off(void)
{
    pwm_set_chan_level(s_slice, s_chan, 0);
    s_duty = 0;
}

bool hal_motor_drive_level(int8_t dir_level, uint8_t duty_pct)
{
    if (duty_pct == 0 || dir_level < 0) { hal_motor_off(); return true; }
    if (dir_level > 1) { hal_motor_off(); return false; }
    if (duty_pct > MOTOR_MAX_DUTY_PCT) duty_pct = MOTOR_MAX_DUTY_PCT;
    if (s_duty != 0 && dir_level != s_level) {   /* reversal requested while powered: refuse */
        hal_motor_off();
        return false;
    }
    if (dir_level != s_level) {              /* PWM is 0 here: GP17 change is safe */
        gpio_put(PIN_MOTOR_DIR, dir_level != 0);
        s_level = dir_level;
    }
    uint32_t level = ((uint32_t)s_wrap + 1u) * duty_pct / 100u;
    pwm_set_chan_level(s_slice, s_chan, (uint16_t)level);
    s_duty = duty_pct;
    return true;
}

uint8_t hal_motor_duty(void) { return s_duty; }
bool hal_motor_set_servo_trim(uint16_t neutral_us, uint16_t deadband_us) { (void)neutral_us; (void)deadband_us; return false; }
uint16_t hal_motor_pulse_us(void) { return 0; }
const char *hal_motor_driver_name(void) { return "MD10C"; }
#endif /* TEAM71_MOTOR_DRIVER == MOTOR_DRV_MD10C */

static volatile uint64_t s_right_edge_us;
static volatile uint64_t s_left_edge_us;

/* Timestamp-only ISR (shared raw handler, coexists with CYW43 and the echo ISR). */
static void __not_in_flash_func(limits_isr)(void)
{
    uint64_t t = time_us_64();
    uint32_t er = gpio_get_irq_event_mask(PIN_LIMIT_RIGHT) & GPIO_IRQ_EDGE_RISE;
    if (er) { gpio_acknowledge_irq(PIN_LIMIT_RIGHT, er); s_right_edge_us = t; }
#if MOTOR_HOME_LIMIT_INSTALLED && RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS
    uint32_t el = gpio_get_irq_event_mask(PIN_LIMIT_LEFT) & GPIO_IRQ_EDGE_RISE;
    if (el) { gpio_acknowledge_irq(PIN_LIMIT_LEFT, el); s_left_edge_us = t; }
#endif
}

uint64_t hal_limit_last_activation_us(char side)
{
    return side == 'R' ? s_right_edge_us : side == 'L' ? s_left_edge_us : 0;
}

void hal_limits_init(void)
{
    gpio_init(PIN_LIMIT_RIGHT);
    gpio_set_dir(PIN_LIMIT_RIGHT, GPIO_IN);
    gpio_pull_up(PIN_LIMIT_RIGHT);
    uint32_t limit_mask = 1u << PIN_LIMIT_RIGHT;
#if MOTOR_HOME_LIMIT_INSTALLED && RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS
    gpio_init(PIN_LIMIT_LEFT);
    gpio_set_dir(PIN_LIMIT_LEFT, GPIO_IN);
    gpio_pull_up(PIN_LIMIT_LEFT);
    limit_mask |= 1u << PIN_LIMIT_LEFT;
    gpio_set_irq_enabled(PIN_LIMIT_LEFT, GPIO_IRQ_EDGE_RISE, true);
#endif
    gpio_add_raw_irq_handler_masked(limit_mask, limits_isr);
    gpio_set_irq_enabled(PIN_LIMIT_RIGHT, GPIO_IRQ_EDGE_RISE, true);
    irq_set_enabled(IO_IRQ_BANK0, true);
}

bool hal_limit_right_raw(void) { return gpio_get(PIN_LIMIT_RIGHT) != 0; }
bool hal_limit_left_raw(void)  {
#if MOTOR_HOME_LIMIT_INSTALLED && RAIL_LIMIT_CONFIGURATION == RAIL_TWO_LIMITS
    return gpio_get(PIN_LIMIT_LEFT) != 0;
#else
    return false; /* SINGLE_FAR_LIMIT: GP20 is neither configured nor sampled */
#endif
}
