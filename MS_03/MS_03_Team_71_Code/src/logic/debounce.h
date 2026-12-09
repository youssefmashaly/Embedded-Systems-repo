/*
 * debounce.h - hardware-independent button debouncer (pure logic).
 *
 * Kept free of Pico headers so it can be unit-tested on a PC
 * (see tests/host/test_debounce.c).
 *
 * Method: "stable for N ms". A new raw level is accepted only after it has
 * stayed unchanged for debounce_ms. Any flicker restarts the timer, so
 * contact bounce is ignored. Each accepted change yields exactly ONE edge
 * event, so a held button reports one PRESSED and nothing more; the button is
 * re-armed automatically when a stable RELEASED is accepted.
 */
#ifndef DEBOUNCE_H
#define DEBOUNCE_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    DEBOUNCE_NO_EDGE = 0,
    DEBOUNCE_PRESSED,
    DEBOUNCE_RELEASED
} debounce_edge_t;

typedef struct {
    bool     stable_pressed;   /* last accepted (debounced) state            */
    bool     last_raw;         /* raw level seen on the previous update      */
    uint32_t last_change_ms;   /* time the raw level last changed            */
} debounce_t;

/* Start from the current raw level so a button held at boot gives no event. */
void debounce_init(debounce_t *d, bool raw_pressed, uint32_t now_ms);

/* Call often (every ~1 ms). Returns at most one edge per call. */
debounce_edge_t debounce_update(debounce_t *d, bool raw_pressed,
                                uint32_t now_ms, uint32_t debounce_ms);

#endif /* DEBOUNCE_H */
