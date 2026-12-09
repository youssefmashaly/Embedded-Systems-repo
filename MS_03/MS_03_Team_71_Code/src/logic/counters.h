/*
 * counters.h - Phase B6: three column piece counters (pure logic).
 *
 * No Pico headers, so it is unit-tested on a PC (tests/host/test_counters.c).
 *
 * Columns are numbered 1, 2, 3 (same as the Column 1/2/3 buttons).
 * Each column holds at most COUNTERS_MAX_PER_COLUMN pieces; the puzzle is
 * complete at [3,3,3] = 9 pieces.
 *
 * LIMITATION (by design, see CLAUDE.md): there is no sensor that confirms a
 * piece actually fell. The caller (the FSM) must call counters_add_piece()
 * only after a COMPLETED drop cycle (trapdoor opened, held, closed). The count
 * is therefore "drops completed", not "pieces seen".
 */
#ifndef COUNTERS_H
#define COUNTERS_H

#include <stdbool.h>
#include <stdint.h>

#define COUNTERS_NUM_COLUMNS     3
#define COUNTERS_MAX_PER_COLUMN  3
#define COUNTERS_TOTAL_MAX       (COUNTERS_NUM_COLUMNS * COUNTERS_MAX_PER_COLUMN)  /* 9 */

typedef struct {
    uint8_t count[COUNTERS_NUM_COLUMNS];   /* index 0 = column 1 */
} column_counters_t;

typedef enum {
    COUNTERS_OK = 0,
    COUNTERS_ERR_FULL,        /* column already at max: nothing changed */
    COUNTERS_ERR_BAD_COLUMN   /* column not 1..3: nothing changed       */
} counters_result_t;

/* Set every column back to 0 (boot, Start Over, INVALID result). */
void counters_reset(column_counters_t *c);

/* Add one piece to column 1..3. On any error the counters are unchanged. */
counters_result_t counters_add_piece(column_counters_t *c, int column);

/* True only if column is 1..3 AND not full. Use this to block a Drop. */
bool counters_can_add(const column_counters_t *c, int column);

/* Pieces in column 1..3; returns 0 for an invalid column number. */
uint8_t counters_get(const column_counters_t *c, int column);

/* Sum of all columns (0..9). */
uint8_t counters_total(const column_counters_t *c);

/* True exactly when the counters are [3,3,3]: Confirm becomes allowed. */
bool counters_all_full(const column_counters_t *c);

#endif /* COUNTERS_H */
