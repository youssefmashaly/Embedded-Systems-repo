/* Host-side unit test of drivers/counters.c (Phase B6, runs on a PC).
 * Build + run all host tests: bash tests/host/run_all.sh */
#include <stdio.h>
#include "counters.h"

static int fails = 0;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); fails++; } else printf("ok:   %s\n", msg); } while (0)

int main(void)
{
    column_counters_t c;

    /* 1. Reset gives [0,0,0]. Fill memory with junk first to prove it. */
    c.count[0] = 7; c.count[1] = 200; c.count[2] = 3;
    counters_reset(&c);
    CHECK(counters_get(&c, 1) == 0 && counters_get(&c, 2) == 0 && counters_get(&c, 3) == 0,
          "reset -> [0,0,0]");
    CHECK(counters_total(&c) == 0, "reset -> total 0");
    CHECK(!counters_all_full(&c), "[0,0,0] is not complete");

    /* 2. Each column accepts exactly 3, the 4th is refused and changes nothing. */
    for (int col = 1; col <= 3; col++) {
        counters_reset(&c);
        int ok = 0;
        for (int i = 0; i < 3; i++)
            if (counters_add_piece(&c, col) == COUNTERS_OK) ok++;
        CHECK(ok == 3 && counters_get(&c, col) == 3, "column accepts 3 pieces");
        CHECK(!counters_can_add(&c, col), "full column: can_add is false");
        CHECK(counters_add_piece(&c, col) == COUNTERS_ERR_FULL, "4th piece -> ERR_FULL");
        CHECK(counters_get(&c, col) == 3, "4th piece leaves count at 3");
        CHECK(counters_total(&c) == 3, "other columns untouched");
    }

    /* 3. Invalid column numbers are rejected and change nothing. */
    counters_reset(&c);
    counters_add_piece(&c, 2);
    const int bad[] = { 0, 4, -1, 100 };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(counters_add_piece(&c, bad[i]) == COUNTERS_ERR_BAD_COLUMN, "bad column -> ERR_BAD_COLUMN");
        CHECK(!counters_can_add(&c, bad[i]), "bad column: can_add is false");
        CHECK(counters_get(&c, bad[i]) == 0, "bad column: get returns 0");
    }
    CHECK(counters_total(&c) == 1 && counters_get(&c, 2) == 1, "bad columns changed nothing");

    /* 4. [3,3,2] is NOT complete; one more in column 3 makes [3,3,3]. */
    counters_reset(&c);
    for (int i = 0; i < 3; i++) { counters_add_piece(&c, 1); counters_add_piece(&c, 2); }
    counters_add_piece(&c, 3); counters_add_piece(&c, 3);
    CHECK(counters_total(&c) == 8 && !counters_all_full(&c), "[3,3,2] -> total 8, not complete");
    CHECK(counters_add_piece(&c, 3) == COUNTERS_OK, "9th piece accepted");
    CHECK(counters_total(&c) == COUNTERS_TOTAL_MAX && counters_all_full(&c), "[3,3,3] -> total 9, complete");
    int refused = 0;
    for (int col = 1; col <= 3; col++)
        if (counters_add_piece(&c, col) == COUNTERS_ERR_FULL) refused++;
    CHECK(refused == 3 && counters_total(&c) == 9, "at [3,3,3] every column refuses");

    /* 5. Reset after complete goes back to [0,0,0] and accepts again. */
    counters_reset(&c);
    CHECK(counters_total(&c) == 0 && !counters_all_full(&c), "reset after complete -> [0,0,0]");
    CHECK(counters_add_piece(&c, 1) == COUNTERS_OK, "accepts again after reset");

    /* 6. Exhaustive: every reachable state [a,b,c] with 0..3 each (64 states).
     *    all_full only at [3,3,3]; total == a+b+c; can_add iff count < 3. */
    int state_errors = 0;
    for (int a = 0; a <= 3; a++)
    for (int b = 0; b <= 3; b++)
    for (int d = 0; d <= 3; d++) {
        counters_reset(&c);
        for (int i = 0; i < a; i++) counters_add_piece(&c, 1);
        for (int i = 0; i < b; i++) counters_add_piece(&c, 2);
        for (int i = 0; i < d; i++) counters_add_piece(&c, 3);
        if (counters_total(&c) != a + b + d) state_errors++;
        if (counters_all_full(&c) != (a == 3 && b == 3 && d == 3)) state_errors++;
        if (counters_can_add(&c, 1) != (a < 3)) state_errors++;
        if (counters_can_add(&c, 2) != (b < 3)) state_errors++;
        if (counters_can_add(&c, 3) != (d < 3)) state_errors++;
    }
    CHECK(state_errors == 0, "all 64 states: total, complete, can_add correct");

    printf("\n%s (%d failure%s)\n", fails ? "TEST FAILED" : "ALL TESTS PASSED", fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
