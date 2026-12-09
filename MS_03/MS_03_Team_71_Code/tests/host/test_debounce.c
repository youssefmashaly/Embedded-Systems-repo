/* Host-side unit test of drivers/debounce.c (runs on a PC, no Pico needed).
 * Build: gcc -Wall -Wextra -I../../drivers test_debounce.c ../../drivers/debounce.c -o test_debounce */
#include <stdio.h>
#include "debounce.h"

#define MS 30u
static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else printf("ok:   %s\n", msg); } while (0)

/* Feed 'raw' every 1 ms from t0 to t1 (inclusive); count edges. */
static void run(debounce_t *d, bool raw, uint32_t t0, uint32_t t1, int *p, int *r)
{
    for (uint32_t t = t0; t <= t1; t++) {
        debounce_edge_t e = debounce_update(d, raw, t, MS);
        if (e == DEBOUNCE_PRESSED) (*p)++;
        if (e == DEBOUNCE_RELEASED) (*r)++;
    }
}

int main(void)
{
    debounce_t d; int p, r;

    /* 1. Clean press and hold for 2 s: exactly one PRESSED, no repeats. */
    debounce_init(&d, false, 0); p = r = 0;
    run(&d, true, 1, 2000, &p, &r);
    CHECK(p == 1 && r == 0, "held button gives exactly one press");

    /* 2. Release: exactly one RELEASED, and re-arm gives a second press. */
    run(&d, false, 2001, 2100, &p, &r);
    CHECK(r == 1, "release gives exactly one release");
    run(&d, true, 2101, 2200, &p, &r);
    CHECK(p == 2, "button re-arms after release");

    /* 3. Bouncing contact: chatter for 8 ms then settles -> one press. */
    debounce_init(&d, false, 0); p = r = 0;
    for (uint32_t t = 1; t <= 8; t++)
        if (debounce_update(&d, (t % 2) == 0, t, MS) == DEBOUNCE_PRESSED) p++;
    run(&d, true, 9, 200, &p, &r);
    CHECK(p == 1, "bounce on press -> one press");

    /* 4. Short glitch (10 ms) is rejected. */
    debounce_init(&d, false, 0); p = r = 0;
    run(&d, true, 1, 10, &p, &r);
    run(&d, false, 11, 200, &p, &r);
    CHECK(p == 0 && r == 0, "10 ms glitch ignored");

    /* 5. Pressed at boot: no event, state reads pressed. */
    debounce_init(&d, true, 0); p = r = 0;
    run(&d, true, 1, 200, &p, &r);
    CHECK(p == 0 && d.stable_pressed, "held at boot -> no press event");

    /* 6. 32-bit millisecond wrap-around. */
    debounce_init(&d, false, 0xFFFFFFF0u); p = r = 0;
    uint32_t t = 0xFFFFFFF1u;
    for (int i = 0; i < 100; i++, t++)
        if (debounce_update(&d, true, t, MS) == DEBOUNCE_PRESSED) p++;
    CHECK(p == 1, "press detected across millisecond-counter wrap");

    printf(fails ? "\n%d TEST(S) FAILED\n" : "\nALL HOST TESTS PASSED\n", fails);
    return fails ? 1 : 0;
}
