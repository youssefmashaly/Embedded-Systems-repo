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
          RESET_SERVO_EXPERIMENTAL_600US_ENABLED == 1u && RESET_SERVO_MIN_SAFE_US == 600u &&
          RESET_SERVO_PROBE_MAX_US == 1150u);
    CHECK(!hal_servo_reset_arm_us(1475) && !hal_servo_reset_pwm_active());
    CHECK(hal_servo_reset_arm_us(1150));
    CHECK(fn[PIN_SERVO_RESET] == GPIO_FUNC_PWM && level[PIN_SERVO_RESET] == 1150);
    CHECK(!hal_servo_reset_arm_us(600) && level[PIN_SERVO_RESET] == 1150);
    CHECK(!hal_servo_reset_arm_us(1500) && level[PIN_SERVO_RESET] == 1150);
    CHECK(!hal_servo_reset_arm_us(1200) && level[PIN_SERVO_RESET] == 1150);
    CHECK(!hal_servo_reset_arm_us(1125) && level[PIN_SERVO_RESET] == 1150);
    for (unsigned i = 0; i < 11; ++i) {
        uint16_t next = (uint16_t)(1150u - 50u * (i + 1u));
        CHECK(hal_servo_reset_arm_us(next) && level[PIN_SERVO_RESET] == next);
    }
    CHECK(level[PIN_SERVO_RESET] == 600u);
    CHECK(!hal_servo_reset_arm_us(550) && level[PIN_SERVO_RESET] == 600u);
    hal_servo_set_us(HAL_GATE_RESET, 550);
    CHECK(level[PIN_SERVO_RESET] == 600u);
    hal_servo_set_us(HAL_GATE_RESET, 650);
    CHECK(level[PIN_SERVO_RESET] == 650u);
    hal_servo_set_us(HAL_GATE_RESET, 1200);
    CHECK(level[PIN_SERVO_RESET] == 650u);
    CHECK(fn[PIN_SERVO_DROP] == GPIO_FUNC_PWM && level[PIN_SERVO_DROP] == DROP_SERVO_CLOSED_US);
    hal_servo_reset_off();
    CHECK(fn[PIN_SERVO_RESET] == GPIO_FUNC_SIO && level[PIN_SERVO_RESET] == 0);
    CHECK(!hal_servo_reset_arm_us(600) && hal_servo_reset_arm_us(1150));
    hal_servo_reset_off();
    CHECK(slice_enabled[7] && fn[PIN_SERVO_DROP] == GPIO_FUNC_PWM);
    printf("reset HAL startup: %s\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
