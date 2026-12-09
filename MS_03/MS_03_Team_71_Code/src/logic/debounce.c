#include "debounce.h"

void debounce_init(debounce_t *d, bool raw_pressed, uint32_t now_ms)
{
    d->stable_pressed = raw_pressed;
    d->last_raw       = raw_pressed;
    d->last_change_ms = now_ms;
}

debounce_edge_t debounce_update(debounce_t *d, bool raw_pressed,
                                uint32_t now_ms, uint32_t debounce_ms)
{
    if (raw_pressed != d->last_raw) {
        /* Level changed (maybe bounce): restart the stability timer. */
        d->last_raw       = raw_pressed;
        d->last_change_ms = now_ms;
        return DEBOUNCE_NO_EDGE;
    }

    /* Unsigned subtraction stays correct when the 32-bit ms counter wraps. */
    if (raw_pressed != d->stable_pressed &&
        (uint32_t)(now_ms - d->last_change_ms) >= debounce_ms) {
        d->stable_pressed = raw_pressed;
        return raw_pressed ? DEBOUNCE_PRESSED : DEBOUNCE_RELEASED;
    }

    return DEBOUNCE_NO_EDGE;
}
