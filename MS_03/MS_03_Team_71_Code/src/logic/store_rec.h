/*
 * store_rec.h - versioned flash record framing (PURE C, host-tested). Used by the calibration record
 * (calib.c) and the Wi-Fi/link record (netcfg.c). One record per 4 KiB flash sector (hal_flash_store.c).
 *
 * Byte layout (little-endian, explicit; never a raw struct copy):
 *   0  u32 magic        per record kind
 *   4  u16 version      per record kind; any other version is rejected
 *   6  u16 length       payload length in bytes
 *   8  u32 seq          write counter (informational)
 *  12  payload[length]
 *  12+length u32 crc32  IEEE CRC-32 over bytes 0 .. 12+length-1
 * An erased sector reads 0xFF..: magic mismatch -> "empty". A torn write (power loss between erase
 * and the end of programming) leaves either 0xFF bytes or a CRC mismatch -> rejected, never used.
 */
#ifndef STORE_REC_H
#define STORE_REC_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define REC_HEADER_SIZE 12u
#define REC_CRC_SIZE     4u
#define REC_OVERHEAD    (REC_HEADER_SIZE + REC_CRC_SIZE)

typedef enum {
    REC_OK = 0,
    REC_EMPTY,          /* erased flash (all 0xFF) or zero-length buffer */
    REC_BAD_MAGIC,
    REC_BAD_VERSION,
    REC_BAD_LENGTH,     /* length field does not match what this firmware expects / buffer too small */
    REC_BAD_CRC,        /* partially written or corrupted */
} rec_status_t;

uint32_t crc32_ieee(const uint8_t *p, size_t n);

/* Builds header + payload + CRC into out (cap bytes). Returns total size, or 0 if it does not fit. */
size_t rec_pack(uint32_t magic, uint16_t version, uint32_t seq, const uint8_t *payload, uint16_t len,
                uint8_t *out, size_t cap);
/* Checks buf (cap bytes available) and returns a pointer to the payload via *payload.
 * expected_len must match the stored length exactly (a different layout = rejected). */
rec_status_t rec_unpack(const uint8_t *buf, size_t cap, uint32_t magic, uint16_t version, uint16_t expected_len,
                        const uint8_t **payload, uint32_t *seq);
const char *rec_status_name(rec_status_t s);

/* little-endian field helpers for payload encoders */
void     le_put_u32(uint8_t *p, uint32_t v);
uint32_t le_get_u32(const uint8_t *p);
void     le_put_u16(uint8_t *p, uint16_t v);
uint16_t le_get_u16(const uint8_t *p);
void     le_put_f32(uint8_t *p, float v);
float    le_get_f32(const uint8_t *p);

#endif
