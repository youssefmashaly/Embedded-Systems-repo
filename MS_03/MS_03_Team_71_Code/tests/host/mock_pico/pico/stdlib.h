#ifndef MOCK_PICO_STDLIB_H
#define MOCK_PICO_STDLIB_H
#include <stdint.h>
#include <stdbool.h>
typedef unsigned int uint;
enum { GPIO_IN = 0, GPIO_OUT = 1, GPIO_FUNC_SIO = 5, GPIO_FUNC_PWM = 4 };
void gpio_init(uint pin);
void gpio_set_dir(uint pin, bool out);
void gpio_pull_up(uint pin);
void gpio_pull_down(uint pin);
void gpio_put(uint pin, bool value);
uint32_t gpio_get_all(void);
void gpio_set_function(uint pin, uint fn);
enum { GPIO_DRIVE_STRENGTH_2MA = 0, GPIO_DRIVE_STRENGTH_4MA = 1, GPIO_DRIVE_STRENGTH_8MA = 2,
       GPIO_DRIVE_STRENGTH_12MA = 3 };
enum { GPIO_SLEW_RATE_SLOW = 0, GPIO_SLEW_RATE_FAST = 1 };
void gpio_set_drive_strength(uint pin, int strength);
void gpio_set_slew_rate(uint pin, int slew);
#endif
