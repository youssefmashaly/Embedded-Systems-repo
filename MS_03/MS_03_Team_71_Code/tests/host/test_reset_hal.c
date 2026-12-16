#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "hal.h"
#include "pins.h"
#include "tuning.h"
#include "pico/stdlib.h"
#include "hardware/pwm.h"

static uint fn[30], level[30], dir[30], init_count[8];
static bool slice_enabled[8];
static int failures;
#define CHECK(x) do { if (!(x)) { printf("FAIL: %s\n", #x); failures++; } } while (0)

void gpio_init(uint p) { fn[p] = GPIO_FUNC_SIO; }
void gpio_set_dir(uint p, bool out) { dir[p] = out; }
void gpio_pull_up(uint p) { (void)p; }
void gpio_pull_down(uint p) { (void)p; }
void gpio_put(uint p, bool value) { level[p] = value; }
uint32_t gpio_get_all(void) { return 0; }
void gpio_set_function(uint p, uint f) { fn[p] = f; }
static int drive[30], slew[30];
void gpio_set_drive_strength(uint p, int s) { drive[p] = s; }
void gpio_set_slew_rate(uint p, int s) { slew[p] = s; }
pwm_config pwm_get_default_config(void) { return (pwm_config){0}; }
void pwm_config_set_clkdiv(pwm_config *c, float div) { c->div = div; }
void pwm_config_set_wrap(pwm_config *c, uint16_t wrap) { c->wrap = wrap; }
uint pwm_gpio_to_slice_num(uint p) { return (p >> 1) & 7u; }
void pwm_init(uint s, const pwm_config *c, bool enabled)
{ (void)c; init_count[s]++; slice_enabled[s] = enabled; }
void pwm_set_gpio_level(uint p, uint16_t v) { level[p] = v; }
void pwm_set_enabled(uint s, bool en) { slice_enabled[s] = en; }
void pwm_set_clkdiv_int_frac(uint s, uint8_t d, uint8_t f)
{ (void)s; (void)d; (void)f; }
void pwm_set_wrap(uint s, uint16_t w) { (void)s; (void)w; }
uint32_t clock_get_hz(int c) { (void)c; return 125000000u; }

int main(void)
{
    hal_servo_reset_off();
    CHECK(!hal_servo_reset_pwm_active() && fn[PIN_SERVO_RESET] == GPIO_FUNC_SIO);
    CHECK(dir[PIN_SERVO_RESET] == GPIO_OUT && level[PIN_SERVO_RESET] == 0);
    hal_servo_init();
    CHECK(init_count[7] == 1 && slice_enabled[7]);
    CHECK(drive[PIN_SERVO_DROP] == GPIO_DRIVE_STRENGTH_12MA && slew[PIN_SERVO_DROP] == GPIO_SLEW_RATE_FAST &&
          drive[PIN_SERVO_RESET] == GPIO_DRIVE_STRENGTH_12MA && slew[PIN_SERVO_RESET] == GPIO_SLEW_RATE_FAST);
    CHECK(fn[PIN_SERVO_DROP] == GPIO_FUNC_PWM && level[PIN_SERVO_DROP] == 2000u &&
          DROP_SERVO_CLOSED_US == 2000u && DROP_SERVO_OPEN_US == 1000u);
    CHECK(fn[PIN_SERVO_RESET] == GPIO_FUNC_SIO && level[PIN_SERVO_RESET] == 0);
    CHECK(!hal_servo_reset_pwm_active());
    hal_servo_set_us(HAL_GATE_DROP, 2500);
    CHECK(level[PIN_SERVO_DROP] == 2000u && level[PIN_SERVO_RESET] == 0);
    hal_servo_set_us(HAL_GATE_DROP, 500);
    CHECK(level[PIN_SERVO_DROP] == 1000u && level[PIN_SERVO_RESET] == 0);
    hal_servo_set_us(HAL_GATE_DROP, DROP_SERVO_CLOSED_US);
    hal_servo_init();
    CHECK(init_count[7] == 1);
    hal_servo_set_us(HAL_GATE_RESET, 1600);
    CHECK(level[PIN_SERVO_RESET] == 0 && !hal_servo_reset_pwm_active());
    CHECK(!hal_servo_reset_arm_us(600) && !hal_servo_reset_pwm_active());
    CHECK(!hal_servo_reset_arm_us(1500) && !hal_servo_reset_pwm_active());
    CHECK(RESET_SERVO_CLOSED_US == 1150u && RESET_SERVO_OPEN_US == 1150u &&
          RESET_SERVO_ENDPOINTS_VERIFIED == 0u && RESET_SERVO_AUTOMATIC_ENABLED == 0u &&
          RESET_SERVO_EXPERIMENTAL_600US_ENABLED == 1u && RESET_SERVO_MIN_SAFE_US == 500u &&
          RESET_SERVO_PROBE_MAX_US == 1150u);
    CHECK(!hal_servo_reset_arm_us(1475) && !hal_servo_reset_pwm_active());
    CHECK(hal_servo_reset_arm_us(1150));
    CHECK(fn[PIN_SERVO_RESET] == GPIO_FUNC_PWM && level[PIN_SERVO_RESET] == 1150);
    CHECK(!hal_servo_reset_arm_us(600) && level[PIN_SERVO_RESET] == 1150);
    CHECK(!hal_servo_reset_arm_us(1500) && level[PIN_SERVO_RESET] == 1150);
    CHECK(!hal_servo_reset_arm_us(1200) && level[PIN_SERVO_RESET] == 1150);
    CHECK(!hal_servo_reset_arm_us(1125) && level[PIN_SERVO_RESET] == 1150);
    for (unsigned i = 0; i < 13; ++i) {
        uint16_t next = (uint16_t)(1150u - 50u * (i + 1u));
        CHECK(hal_servo_reset_arm_us(next) && level[PIN_SERVO_RESET] == next);
    }
    CHECK(level[PIN_SERVO_RESET] == 500u);
    CHECK(!hal_servo_reset_arm_us(450) && level[PIN_SERVO_RESET] == 500u);
    hal_servo_set_us(HAL_GATE_RESET, 450);
    CHECK(level[PIN_SERVO_RESET] == 500u);
    hal_servo_set_us(HAL_GATE_RESET, 550);
    CHECK(level[PIN_SERVO_RESET] == 550u);
    hal_servo_set_us(HAL_GATE_RESET, 1200);
    CHECK(level[PIN_SERVO_RESET] == 550u);
    CHECK(!hal_servo_reset_test_step_us(500) && level[PIN_SERVO_RESET] == 550u);
    CHECK(hal_servo_reset_test_step_us(545) && level[PIN_SERVO_RESET] == 545u);
    CHECK(!hal_servo_reset_test_step_us(540 - 50) && level[PIN_SERVO_RESET] == 545u);
    CHECK(hal_servo_reset_test_step_us(550) && level[PIN_SERVO_RESET] == 550u);   /* +5 lift step */
    CHECK(!hal_servo_reset_test_step_us(560) && level[PIN_SERVO_RESET] == 550u);  /* +10 refused */
    CHECK(!hal_servo_reset_test_step_us(540) && level[PIN_SERVO_RESET] == 550u);  /* -10 refused */
    CHECK(!hal_servo_reset_test_step_us(600) && level[PIN_SERVO_RESET] == 550u);  /* +50 only into CLOSED */
    for (uint16_t us = 600u; us <= 1100u; us = (uint16_t)(us + 50u)) {
        hal_servo_set_us(HAL_GATE_RESET, us);
        CHECK(level[PIN_SERVO_RESET] == us);
    }
    CHECK(hal_servo_reset_test_step_us(1150) && level[PIN_SERVO_RESET] == 1150u); /* +50 seat */
    CHECK(!hal_servo_reset_test_step_us(1155) && level[PIN_SERVO_RESET] == 1150u); /* no small step above */
    CHECK(hal_servo_reset_test_step_us(1150 + RESET_SERVO_SEAT_PUSH_US) &&
          level[PIN_SERVO_RESET] == 1150u + RESET_SERVO_SEAT_PUSH_US);                /* seat push */
    CHECK(!hal_servo_reset_test_step_us(1150 + 2 * RESET_SERVO_SEAT_PUSH_US));         /* never further */
    CHECK(hal_servo_reset_test_step_us(1150) && level[PIN_SERVO_RESET] == 1150u);     /* back to CLOSED */
    CHECK(hal_servo_drop_push_us(DROP_SERVO_MAX_SAFE_US + DROP_CLOSE_PUSH_US) &&
          !hal_servo_drop_push_us(DROP_SERVO_MAX_SAFE_US + DROP_CLOSE_PUSH_US + 1u));
    CHECK(hal_servo_drop_push_us(DROP_SERVO_CLOSED_US) && level[PIN_SERVO_DROP] == DROP_SERVO_CLOSED_US);
    CHECK(fn[PIN_SERVO_DROP] == GPIO_FUNC_PWM && level[PIN_SERVO_DROP] == DROP_SERVO_CLOSED_US);
    hal_servo_reset_off();
    CHECK(fn[PIN_SERVO_RESET] == GPIO_FUNC_SIO && level[PIN_SERVO_RESET] == 0);
    CHECK(!hal_servo_reset_arm_us(600) && hal_servo_reset_arm_us(1150));
    hal_servo_reset_off();
    CHECK(slice_enabled[7] && fn[PIN_SERVO_DROP] == GPIO_FUNC_PWM);
    printf("reset HAL startup: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
