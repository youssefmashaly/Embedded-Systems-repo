#include "rail_cal_store.h"
#include "tuning.h"
#include <math.h>
#include <string.h>

#define RAIL_CAL_MAGIC 0x37314c52u /* RL17 */
#define RAIL_CAL_VERSION 1u
#define RAIL_CAL_PAYLOAD 84u
static void identity(uint8_t *p)
{
    le_put_f32(p, HOME_SONAR_CM); le_put_f32(p + 4, COLUMN1_SONAR_CM);
    le_put_f32(p + 8, COLUMN2_SONAR_CM); le_put_f32(p + 12, COLUMN3_SONAR_CM);
    le_put_u32(p + 16, MOTOR_DIR_LEVEL_SONAR_INCREASE);
}
static bool valid(const ar_speed_cal_t *c)
{
    return c->duty_pct >= JOG_DUTY_MIN_PCT && c->duty_pct <= JOG_DUTY_MAX_PCT &&
           c->duty_pct % JOG_DUTY_STEP_PCT == 0 &&
           isfinite(c->cm_per_s) && c->cm_per_s >= AUTO_RAIL_CAL_MIN_SPEED_CM_S &&
           c->cm_per_s <= AUTO_RAIL_CAL_MAX_SPEED_CM_S &&
           isfinite(c->coast_cm) && c->coast_cm >= 0 && c->coast_cm <= AUTO_RAIL_CAL_MAX_COAST_CM;
}
size_t rail_cal_store_encode(const auto_rail_t *rail, uint32_t seq, uint8_t *out, size_t cap)
{
    uint8_t p[RAIL_CAL_PAYLOAD] = {0}; identity(p);
    bool any = false;
    for (unsigned level = 0; level < 2; ++level) for (unsigned role = 0; role < 2; ++role) {
        const ar_speed_cal_t *c = &rail->speed_cal[level][role];
        if (c->valid && !valid(c)) return 0;
        if (c->valid) any = true;
        unsigned off = 20u + 16u * (2u * level + role);
        le_put_u32(p + off, c->valid ? c->duty_pct : 0);
        le_put_f32(p + off + 4, c->valid ? c->cm_per_s : 0);
        le_put_f32(p + off + 8, c->valid ? c->coast_cm : 0);
        le_put_u32(p + off + 12, c->valid ? 1u : 0u);
    }
    if (!any) return 0;
    return rec_pack(RAIL_CAL_MAGIC, RAIL_CAL_VERSION, seq, p, sizeof p, out, cap);
}
rec_status_t rail_cal_store_decode(const uint8_t *bytes, size_t cap, auto_rail_t *rail, uint32_t *seq)
{
    const uint8_t *p;
    uint32_t saved_seq = 0;
    rec_status_t s = rec_unpack(bytes, cap, RAIL_CAL_MAGIC, RAIL_CAL_VERSION,
                                RAIL_CAL_PAYLOAD, &p, &saved_seq);
    if (s != REC_OK) return s;
    uint8_t expected[20]; identity(expected);
    if (memcmp(expected, p, sizeof expected)) return REC_BAD_VERSION;
    ar_speed_cal_t decoded[2][2] = {0}; bool any = false;
    for (unsigned level = 0; level < 2; ++level) for (unsigned role = 0; role < 2; ++role) {
        unsigned off = 20u + 16u * (2u * level + role);
        uint32_t is_valid = le_get_u32(p + off + 12), duty = le_get_u32(p + off);
        if (is_valid > 1u || duty > 100u) return REC_BAD_LENGTH;
        if (!is_valid) continue;
        decoded[level][role] = (ar_speed_cal_t){true, (uint8_t)duty,
            le_get_f32(p + off + 4), le_get_f32(p + off + 8), 0};
        if (!valid(&decoded[level][role])) return REC_BAD_LENGTH;
        any = true;
    }
    if (!any) return REC_BAD_LENGTH;
    for (unsigned level = 0; level < 2; ++level) {
        if (decoded[level][0].valid && !decoded[level][1].valid) return REC_BAD_LENGTH;
        if (decoded[level][0].valid && decoded[level][0].duty_pct >= decoded[level][1].duty_pct)
            return REC_BAD_LENGTH;
    }
    memcpy(rail->speed_cal, decoded, sizeof decoded);
    rail->calibration_saved = true;
    if (seq) *seq = saved_seq;
    return REC_OK;
}
