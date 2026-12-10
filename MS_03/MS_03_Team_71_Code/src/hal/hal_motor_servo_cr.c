/* hal_motor_servo_cr.c - MG996R CONTINUOUS-ROTATION servo on GP16 (TEAM71_MOTOR_DRIVER = SERVO_CR).
 * Same hal_motor_* contract as the MD10C driver; the pure mapping is src/logic/servo_cr.c (host-tested).
 *   - 50 Hz frame, 1 us per PWM count (clkdiv = clk_sys / 1 MHz, wrap = SERVO_CR_PERIOD_US - 1).
 *   - "Off" = the NEUTRAL pulse, and the pulse train KEEPS RUNNING (a CR servo with no pulses may do
 *     anything: behaviour unknown, see docs/BENCH_CHECKLIST.md).
 *   - Every pulse is clamped to [SERVO_PULSE_MIN_SAFE_US, SERVO_PULSE_MAX_SAFE_US] (servo_cr.c).
 *   - GP17 is UNUSED in this build: SIO input with pull-down, never driven. It shares PWM slice 0
 *     (channel B), whose level is kept at 0 and whose pin is never muxed to PWM.
 * ASSUMED numbers (no datasheet): neutral 1500 us, deadband, safe window, max span (tuning.h).
 * HARDWARE NOTE: during reset/boot GP16 is a floating input until this code runs; what the MG996R does
 * with no pulses is unknown -> bench checklist. Software cannot replace a physical power switch. */
#include "tuning.h"
#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_SERVO_CR
#include "hal.h"
#include "pins.h"
#include "servo_cr.h"

#include "pico/stdlib.h"
#include "hardware/pwm.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"

static uint       s_slice, s_chan;
static servo_cr_t s_servo;
static bool       s_ready;

static void apply(void)
{
    pwm_set_chan_level(s_slice, s_chan, servo_clamp_us(s_servo.pulse_us));
}

void hal_motor_init(void)
{
    gpio_init(PIN_MOTOR_DIR);              /* GP17 unused: input + pull-down, never an output */
    gpio_set_dir(PIN_MOTOR_DIR, GPIO_IN);
    gpio_pull_down(PIN_MOTOR_DIR);

    gpio_init(PIN_MOTOR_PWM);              /* hold LOW (no pulse) until the PWM runs at neutral */
    gpio_put(PIN_MOTOR_PWM, 0);
    gpio_set_dir(PIN_MOTOR_PWM, GPIO_OUT);

    servo_cr_init(&s_servo, NULL);         /* default (ASSUMED) trim; the motor task applies the saved one */
    s_slice = pwm_gpio_to_slice_num(PIN_MOTOR_PWM);
    s_chan  = pwm_gpio_to_channel(PIN_MOTOR_PWM);
    uint32_t div = clock_get_hz(clk_sys) / 1000000u;   /* 125 MHz -> 125: 1 count = 1 us */
    if (div < 1u) div = 1u;
    if (div > 255u) div = 255u;
    pwm_config cfg = pwm_get_default_config();
    pwm_config_set_clkdiv_int(&cfg, div);
    pwm_config_set_wrap(&cfg, (uint16_t)(SERVO_CR_PERIOD_US - 1u));
    pwm_init(s_slice, &cfg, false);
    pwm_set_chan_level(s_slice, s_chan == PWM_CHAN_A ? PWM_CHAN_B : PWM_CHAN_A, 0);   /* GP17's channel: 0 */
    apply();                               /* neutral BEFORE the pin is handed to PWM */
    gpio_set_function(PIN_MOTOR_PWM, GPIO_FUNC_PWM);
    pwm_set_enabled(s_slice, true);
    s_ready = true;
}

void hal_motor_off(void)
{
    servo_cr_off(&s_servo);
    if (s_ready) apply();                  /* before init the pin is not PWM yet: nothing to write */
}

bool hal_motor_drive_level(int8_t dir_level, uint8_t duty_pct)
{
    bool ok = servo_cr_drive_level(&s_servo, dir_level, duty_pct);   /* reversal while powered -> neutral, false */
    apply();
    return ok;
}

uint8_t hal_motor_duty(void) { return s_servo.duty; }

bool hal_motor_set_servo_trim(uint16_t neutral_us, uint16_t deadband_us)
{
    if (s_servo.trim.neutral_us == neutral_us && s_servo.trim.deadband_us == deadband_us) return true;
    servo_trim_t t = { .neutral_us = neutral_us, .deadband_us = deadband_us };
    bool ok = servo_cr_set_trim(&s_servo, &t);    /* only while stopped, only a valid trim */
    if (ok) apply();
    return ok;
}

uint16_t hal_motor_pulse_us(void) { return s_servo.pulse_us; }
const char *hal_motor_driver_name(void) { return "SERVO_CR (MG996R)"; }

#endif /* TEAM71_MOTOR_DRIVER == MOTOR_DRV_SERVO_CR */
