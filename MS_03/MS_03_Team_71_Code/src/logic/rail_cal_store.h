#ifndef RAIL_CAL_STORE_H
#define RAIL_CAL_STORE_H
#include "auto_rail.h"
#include "store_rec.h"
#define RAIL_CAL_REC_SIZE 100u
size_t rail_cal_store_encode(const auto_rail_t *rail, uint32_t seq, uint8_t *out, size_t cap);
rec_status_t rail_cal_store_decode(const uint8_t *bytes, size_t cap, auto_rail_t *rail, uint32_t *seq);
#endif
