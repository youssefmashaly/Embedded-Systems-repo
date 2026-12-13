#ifndef MOCK_PICO_PWM_H
#define MOCK_PICO_PWM_H
#include "pico/stdlib.h"
typedef struct { uint16_t wrap; float div; } pwm_config;
pwm_config pwm_get_default_config(void);
void pwm_config_set_clkdiv(pwm_config *c, float div);
void pwm_config_set_wrap(pwm_config *c, uint16_t wrap);
uint pwm_gpio_to_slice_num(uint pin);
void pwm_init(uint slice, const pwm_config *c, bool enabled);
void pwm_set_gpio_level(uint pin, uint16_t level);
void pwm_set_enabled(uint slice, bool enabled);
void pwm_set_clkdiv_int_frac(uint slice, uint8_t div, uint8_t frac);
void pwm_set_wrap(uint slice, uint16_t wrap);
#endif
