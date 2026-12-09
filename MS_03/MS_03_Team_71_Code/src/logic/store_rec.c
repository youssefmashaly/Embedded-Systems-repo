/* store_rec.c - see store_rec.h. Pure C, no heap. */
#include "store_rec.h"
#include <string.h>

uint32_t crc32_ieee(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

void le_put_u32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
uint32_t le_get_u32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
void le_put_u16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
uint16_t le_get_u16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
void le_put_f32(uint8_t *p, float v) { uint32_t u; memcpy(&u, &v, 4); le_put_u32(p, u); }
float le_get_f32(const uint8_t *p) { uint32_t u = le_get_u32(p); float v; memcpy(&v, &u, 4); return v; }

size_t rec_pack(uint32_t magic, uint16_t version, uint32_t seq, const uint8_t *payload, uint16_t len,
                uint8_t *out, size_t cap)
{
    size_t total = REC_OVERHEAD + len;
    if (total > cap) return 0;
    le_put_u32(out, magic);
    le_put_u16(out + 4, version);
    le_put_u16(out + 6, len);
    le_put_u32(out + 8, seq);
    memcpy(out + REC_HEADER_SIZE, payload, len);
    le_put_u32(out + REC_HEADER_SIZE + len, crc32_ieee(out, REC_HEADER_SIZE + len));
    return total;
}

rec_status_t rec_unpack(const uint8_t *buf, size_t cap, uint32_t magic, uint16_t version, uint16_t expected_len,
                        const uint8_t **payload, uint32_t *seq)
{
    if (cap < REC_OVERHEAD) return REC_EMPTY;
    bool erased = true;
    for (size_t i = 0; i < REC_HEADER_SIZE; i++) if (buf[i] != 0xFF) { erased = false; break; }
    if (erased) return REC_EMPTY;
    if (le_get_u32(buf) != magic) return REC_BAD_MAGIC;
    if (le_get_u16(buf + 4) != version) return REC_BAD_VERSION;
    uint16_t len = le_get_u16(buf + 6);
    if (len != expected_len || REC_OVERHEAD + (size_t)len > cap) return REC_BAD_LENGTH;
    if (le_get_u32(buf + REC_HEADER_SIZE + len) != crc32_ieee(buf, REC_HEADER_SIZE + len)) return REC_BAD_CRC;
    if (payload) *payload = buf + REC_HEADER_SIZE;
    if (seq) *seq = le_get_u32(buf + 8);
    return REC_OK;
}

const char *rec_status_name(rec_status_t s)
{
    switch (s) {
    case REC_OK:          return "OK";
    case REC_EMPTY:       return "EMPTY (never saved or cleared)";
    case REC_BAD_MAGIC:   return "BAD_MAGIC (not a Team71 record)";
    case REC_BAD_VERSION: return "BAD_VERSION (saved by another firmware version)";
    case REC_BAD_LENGTH:  return "BAD_LENGTH";
    case REC_BAD_CRC:     return "BAD_CRC (partial write / corrupted)";
    }
    return "?";
}
