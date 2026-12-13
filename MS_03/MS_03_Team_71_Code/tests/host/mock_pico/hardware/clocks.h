#ifndef MOCK_PICO_CLOCKS_H
#define MOCK_PICO_CLOCKS_H
#include <stdint.h>
enum { clk_sys = 0 };
uint32_t clock_get_hz(int clock);
#endif
