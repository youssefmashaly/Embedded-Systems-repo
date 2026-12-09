#include "counters.h"

static bool valid_column(int column)
{
    return column >= 1 && column <= COUNTERS_NUM_COLUMNS;
}

void counters_reset(column_counters_t *c)
{
    for (int i = 0; i < COUNTERS_NUM_COLUMNS; i++)
        c->count[i] = 0;
}

counters_result_t counters_add_piece(column_counters_t *c, int column)
{
    if (!valid_column(column))
        return COUNTERS_ERR_BAD_COLUMN;
    if (c->count[column - 1] >= COUNTERS_MAX_PER_COLUMN)
        return COUNTERS_ERR_FULL;
    c->count[column - 1]++;
    return COUNTERS_OK;
}

bool counters_can_add(const column_counters_t *c, int column)
{
    return valid_column(column) && c->count[column - 1] < COUNTERS_MAX_PER_COLUMN;
}

uint8_t counters_get(const column_counters_t *c, int column)
{
    return valid_column(column) ? c->count[column - 1] : 0;
}

uint8_t counters_total(const column_counters_t *c)
{
    uint8_t sum = 0;
    for (int i = 0; i < COUNTERS_NUM_COLUMNS; i++)
        sum += c->count[i];
    return sum;
}

bool counters_all_full(const column_counters_t *c)
{
    for (int i = 0; i < COUNTERS_NUM_COLUMNS; i++)
        if (c->count[i] != COUNTERS_MAX_PER_COLUMN)
            return false;
    return true;
}
