/* hal_flash_store.c - three reserved record sectors at the end of flash (see hal.h).
 * Uses flash_safe_execute (pico_flash). With PICO_FLASH_ASSUME_CORE1_SAFE=1 (set in CMake: core 1 is
 * never started in this firmware) it disables interrupts on core 0, runs erase+program from RAM-resident
 * SDK routines (XIP is off meanwhile) and restores interrupts. Nothing else in the system runs then. */
#include "hal.h"
#include <string.h>
#include "pico/flash.h"
#include "pico/time.h"
#include "hardware/flash.h"
#include "hardware/sync.h"

#if PICO_FLASH_SIZE_BYTES < (64u * 1024u)
#error "flash size unknown"
#endif

extern char __flash_binary_end;   /* linker symbol: first byte after the firmware image (XIP address) */

#define STORE_TOP_OFF (PICO_FLASH_SIZE_BYTES)
static uint32_t store_off(hal_store_id_t id) { return STORE_TOP_OFF - (uint32_t)(id + 1) * FLASH_SECTOR_SIZE; }
#define STORE_LOW_OFF (STORE_TOP_OFF - HAL_STORE_COUNT * FLASH_SECTOR_SIZE)

_Static_assert(HAL_STORE_SECTOR_BYTES == FLASH_SECTOR_SIZE, "sector size");

bool hal_store_layout_ok(uint32_t *image_end_offset, uint32_t *store_offset)
{
    uint32_t end = (uint32_t)((uintptr_t)&__flash_binary_end - XIP_BASE);
    if (image_end_offset) *image_end_offset = end;
    if (store_offset) *store_offset = STORE_LOW_OFF;
    return end <= STORE_LOW_OFF;
}

const uint8_t *hal_store_peek(hal_store_id_t id)
{
    return (const uint8_t *)(XIP_BASE + store_off(id));
}

typedef struct { uint32_t off; const uint8_t *page; bool program; } op_t;

static void do_op(void *p)            /* runs with interrupts disabled */
{
    const op_t *o = (const op_t *)p;
    flash_range_erase(o->off, FLASH_SECTOR_SIZE);
    if (o->program) flash_range_program(o->off, o->page, FLASH_PAGE_SIZE);
}

static int run(hal_store_id_t id, const uint8_t *rec, size_t len, bool program, uint32_t *blocked_us)
{
    if (blocked_us) *blocked_us = 0;
    if ((unsigned)id >= HAL_STORE_COUNT) return PICO_ERROR_INVALID_ARG;
    if (program && (rec == NULL || len == 0 || len > FLASH_PAGE_SIZE)) return PICO_ERROR_INVALID_ARG;
    if (!hal_store_layout_ok(NULL, NULL)) return PICO_ERROR_NOT_PERMITTED;
    static uint8_t page[FLASH_PAGE_SIZE];          /* only the motor task calls this */
    memset(page, 0xFF, sizeof page);
    if (program) memcpy(page, rec, len);
    op_t o = { store_off(id), page, program };
    uint64_t t0 = time_us_64();
    int r = flash_safe_execute(do_op, &o, 100u);   /* timeout only matters for multicore lockout */
    uint64_t t1 = time_us_64();
    if (blocked_us) *blocked_us = (uint32_t)(t1 - t0);
    return r;
}

int hal_store_write(hal_store_id_t id, const uint8_t *rec, size_t len, uint32_t *blocked_us)
{
    return run(id, rec, len, true, blocked_us);
}

int hal_store_erase(hal_store_id_t id, uint32_t *blocked_us)
{
    return run(id, NULL, 0, false, blocked_us);
}
