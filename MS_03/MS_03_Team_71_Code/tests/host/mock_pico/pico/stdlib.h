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
#endif
