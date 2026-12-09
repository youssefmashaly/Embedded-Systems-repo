/*
 * pico_w_pinout.h - fixed fact about the BOARD (not our wiring):
 * which physical header pin each GPIO comes out on, for the Raspberry Pi
 * Pico 2 (same 40-pin positions as Pico W), USB at the top, pin 1 = top-left, pins 1-20 down the left side,
 * pins 21-40 up the right side (official Pico W pinout).
 *
 * Our wiring choices live ONLY in pins.h. Code that wants to print
 * "GP5 (pin 7)" calls pico_w_phys_pin(PIN_BTN_DROP), so moving a button in
 * pins.h automatically updates every printed label.
 *
 * Pure C, no Pico SDK headers: host-tested in tests/host/test_pinout.c.
 */
#ifndef PICO_W_PINOUT_H
#define PICO_W_PINOUT_H

/* Returns the physical header pin (1..40) for GPIO 0..28, or 0 if that GPIO
 * is not on the Pico 2 header (GP23, GP24, GP25 are not exposed on the 40-pin header) or the number is out of range. */
static inline unsigned pico_w_phys_pin(unsigned gpio)
{
    static const unsigned char k_phys[29] = {
        /* GP0  */  1, /* GP1  */  2, /* GP2  */  4, /* GP3  */  5,
        /* GP4  */  6, /* GP5  */  7, /* GP6  */  9, /* GP7  */ 10,
        /* GP8  */ 11, /* GP9  */ 12, /* GP10 */ 14, /* GP11 */ 15,
        /* GP12 */ 16, /* GP13 */ 17, /* GP14 */ 19, /* GP15 */ 20,
        /* GP16 */ 21, /* GP17 */ 22, /* GP18 */ 24, /* GP19 */ 25,
        /* GP20 */ 26, /* GP21 */ 27, /* GP22 */ 29, /* GP23 */  0,
        /* GP24 */  0, /* GP25 */  0, /* GP26 */ 31, /* GP27 */ 32,
        /* GP28 */ 34
    };
    return gpio < 29 ? k_phys[gpio] : 0;
}

#endif /* PICO_W_PINOUT_H */
