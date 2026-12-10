/* calib.c - see calib.h. Pure C. */
#include "calib.h"
#include "tuning.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

void cal_values_init(cal_values_t *v)
{
    memset(v, 0, sizeof *v);
    v->rail_min_cm = v->rail_max_cm = v->right_end_cm = NAN;
    for (int i = 0; i < CAL_MARK_COUNT; i++) v->pos_cm[i] = NAN;
    v->align_tol_cm = MOTION_ALIGN_TOLERANCE_CM;
    v->servo_neutral_us = SERVO_NEUTRAL_DEFAULT_US;
    v->servo_deadband_us = SERVO_DEADBAND_DEFAULT_US;
}

size_t cal_encode(const cal_values_t *v, uint32_t seq, uint8_t *out, size_t cap)
{
    uint8_t p[CAL_PAYLOAD_SIZE];
    memset(p, 0, sizeof p);
    p[0] = v->ends_found; p[1] = v->dir_right_level; p[2] = v->sonar_increases_to_right; p[3] = v->marks;
    le_put_f32(p + 4, v->rail_min_cm);
    le_put_f32(p + 8, v->rail_max_cm);
    le_put_f32(p + 12, v->right_end_cm);
    for (int i = 0; i < CAL_MARK_COUNT; i++) le_put_f32(p + 16 + 4 * i, v->pos_cm[i]);
    le_put_f32(p + 32, v->align_tol_cm);
    memcpy(p + 36, v->note, CAL_NOTE_LEN);
    p[36 + CAL_NOTE_LEN - 1] = '\0';
    le_put_u16(p + 36 + CAL_NOTE_LEN, v->servo_neutral_us);
    le_put_u16(p + 38 + CAL_NOTE_LEN, v->servo_deadband_us);
    return rec_pack(CAL_MAGIC, CAL_VERSION, seq, p, CAL_PAYLOAD_SIZE, out, cap);
}

rec_status_t cal_decode(const uint8_t *buf, size_t cap, cal_values_t *v, uint32_t *seq)
{
    const uint8_t *p;
    cal_values_init(v);
    rec_status_t st = rec_unpack(buf, cap, CAL_MAGIC, CAL_VERSION, CAL_PAYLOAD_SIZE, &p, seq);
    if (st != REC_OK) return st;
    v->ends_found = p[0]; v->dir_right_level = p[1]; v->sonar_increases_to_right = p[2]; v->marks = p[3];
    v->rail_min_cm = le_get_f32(p + 4);
    v->rail_max_cm = le_get_f32(p + 8);
    v->right_end_cm = le_get_f32(p + 12);
    for (int i = 0; i < CAL_MARK_COUNT; i++) v->pos_cm[i] = le_get_f32(p + 16 + 4 * i);
    v->align_tol_cm = le_get_f32(p + 32);
    memcpy(v->note, p + 36, CAL_NOTE_LEN);
    v->note[CAL_NOTE_LEN - 1] = '\0';
    v->servo_neutral_us = le_get_u16(p + 36 + CAL_NOTE_LEN);
    v->servo_deadband_us = le_get_u16(p + 38 + CAL_NOTE_LEN);
    return REC_OK;
}

float cal_min_spacing_cm(float tol) { return CAL_MIN_SPACING_FACTOR * tol; }
float cal_min_rail_cm(float tol) { return 2.0f * CAL_END_MARGIN_CM + 2.0f * cal_min_spacing_cm(tol); }

static bool plausible(float cm) { return isfinite(cm) && cm >= US_MIN_CM && cm <= US_MAX_CM; }

#define FAIL(...) do { if (why && why_len) snprintf(why, why_len, __VA_ARGS__); return false; } while (0)

bool cal_validate(const cal_values_t *v, char *why, size_t why_len)
{
    if (why && why_len) why[0] = '\0';
    if (!v->ends_found) FAIL("rail ends not measured: run 'cal findends'");
    if (v->dir_right_level > 1u || v->sonar_increases_to_right > 1u) FAIL("direction flags corrupt (not 0/1)");
    for (int i = 0; i < CAL_MARK_COUNT; i++)
        if (!(v->marks & (1u << i))) FAIL("%s not marked: run 'cal mark %s'", cal_mark_name(i), cal_mark_name(i));
    if (!plausible(v->rail_min_cm) || !plausible(v->rail_max_cm) || !plausible(v->right_end_cm))
        FAIL("rail end reading outside HC-SR04 range %.0f..%.0f cm", (double)US_MIN_CM, (double)US_MAX_CM);
    for (int i = 0; i < CAL_MARK_COUNT; i++)
        if (!plausible(v->pos_cm[i]))
            FAIL("%s reading %.2f cm outside HC-SR04 range %.0f..%.0f cm", cal_mark_name(i), (double)v->pos_cm[i],
                 (double)US_MIN_CM, (double)US_MAX_CM);
    if (v->servo_neutral_us < SERVO_NEUTRAL_MIN_US || v->servo_neutral_us > SERVO_NEUTRAL_MAX_US)
        FAIL("servo neutral %u us outside %u..%u us", (unsigned)v->servo_neutral_us, (unsigned)SERVO_NEUTRAL_MIN_US,
             (unsigned)SERVO_NEUTRAL_MAX_US);
    if (v->servo_deadband_us > SERVO_DEADBAND_MAX_US)
        FAIL("servo deadband %u us above %u us", (unsigned)v->servo_deadband_us, (unsigned)SERVO_DEADBAND_MAX_US);
    float tol = v->align_tol_cm;
    if (!isfinite(tol) || tol < CAL_TOL_MIN_CM || tol > CAL_TOL_MAX_CM)
        FAIL("tolerance %.2f cm outside %.2f..%.2f cm", (double)tol, (double)CAL_TOL_MIN_CM, (double)CAL_TOL_MAX_CM);
    if (v->rail_max_cm <= v->rail_min_cm) FAIL("rail_max %.2f <= rail_min %.2f", (double)v->rail_max_cm, (double)v->rail_min_cm);
    float rail = v->rail_max_cm - v->rail_min_cm;
    if (rail < cal_min_rail_cm(tol))
        FAIL("rail only %.2f cm between the limits; need >= %.2f cm (did the carriage move?)", (double)rail,
             (double)cal_min_rail_cm(tol));
    float expect_right = v->sonar_increases_to_right ? v->rail_max_cm : v->rail_min_cm;
    if (fabsf(v->right_end_cm - expect_right) > 1e-3f)
        FAIL("direction flags inconsistent: right-limit reading %.2f but sonar_increases_to_right=%u",
             (double)v->right_end_cm, v->sonar_increases_to_right);
    float lo = v->rail_min_cm + CAL_END_MARGIN_CM, hi = v->rail_max_cm - CAL_END_MARGIN_CM;
    for (int i = 0; i < CAL_MARK_COUNT; i++)
        if (v->pos_cm[i] < lo || v->pos_cm[i] > hi)
            FAIL("%s %.2f cm not inside %.2f..%.2f (>= %.1f cm from each limit)", cal_mark_name(i),
                 (double)v->pos_cm[i], (double)lo, (double)hi, (double)CAL_END_MARGIN_CM);
    const float *c = &v->pos_cm[CAL_MARK_C1];
    bool up = c[1] > c[0] && c[2] > c[1], down = c[1] < c[0] && c[2] < c[1];
    if (!up && !down)
        FAIL("columns not in order along the rail: c1 %.2f, c2 %.2f, c3 %.2f (c2 must lie between c1 and c3)",
             (double)c[0], (double)c[1], (double)c[2]);
    float sp = cal_min_spacing_cm(tol);
    if (fabsf(c[1] - c[0]) < sp) FAIL("c1-c2 only %.2f cm apart; need >= %.2f cm", (double)fabsf(c[1] - c[0]), (double)sp);
    if (fabsf(c[2] - c[1]) < sp) FAIL("c2-c3 only %.2f cm apart; need >= %.2f cm", (double)fabsf(c[2] - c[1]), (double)sp);
    return true;
}

void cal_to_ms(const cal_values_t *v, ms_cal_t *c)
{
    memset(c, 0, sizeof *c);
    c->valid = true;
    c->dir_right_level = v->dir_right_level;
    c->x_grows_right = v->sonar_increases_to_right != 0;
    c->sign = 1.0f;
    c->home_raw = v->pos_cm[CAL_MARK_HOME];
    c->home_x = 0.0f;
    for (int i = 0; i < 3; i++) c->col_x[i] = v->pos_cm[CAL_MARK_C1 + i] - c->home_raw;
    c->rail_min_x = v->rail_min_cm - c->home_raw - CAL_RAIL_SLACK_CM;
    c->rail_max_x = v->rail_max_cm - c->home_raw + CAL_RAIL_SLACK_CM;
    c->tol = v->align_tol_cm;
}

void cal_from_tuning(ms_cal_t *c)
{
    memset(c, 0, sizeof *c);
    c->valid = true;
    c->dir_right_level = MOTOR_DIR_LEVEL_RIGHT ? 1u : 0u;
    c->x_grows_right = X_GROWS_TO_RIGHT != 0;
    c->sign = US_DISTANCE_SIGN;
    c->home_raw = US_HOME_RAW_CM;
    c->home_x = HOME_CM;
    c->col_x[0] = COLUMN_1_CM; c->col_x[1] = COLUMN_2_CM; c->col_x[2] = COLUMN_3_CM;
    c->rail_min_x = RAIL_MIN_X_CM;
    c->rail_max_x = RAIL_MAX_X_CM;
    c->tol = MOTION_ALIGN_TOLERANCE_CM;
}

void cal_ms_invalid(ms_cal_t *c) { memset(c, 0, sizeof *c); c->valid = false; c->tol = MOTION_ALIGN_TOLERANCE_CM; }

const char *cal_mark_name(int m)
{
    static const char *const n[CAL_MARK_COUNT] = { "home", "c1", "c2", "c3" };
    return (m >= 0 && m < CAL_MARK_COUNT) ? n[m] : "?";
}

int cal_mark_parse(const char *s)
{
    for (int i = 0; i < CAL_MARK_COUNT; i++) if (strcmp(s, cal_mark_name(i)) == 0) return i;
    return -1;
}

void cal_boot_select(const uint8_t *sector, size_t len, bool layout_ok, bool compiled_fallback, cal_boot_t *out)
{
    memset(out, 0, sizeof *out);
    cal_values_init(&out->values);
    cal_ms_invalid(&out->ms);
    out->source = CAL_SRC_NONE;
    if (!layout_ok) {
        out->rec_status = REC_EMPTY;
        snprintf(out->reason, sizeof out->reason, "flash layout: firmware overlaps the record sectors");
        return;
    }
    uint32_t seq = 0;
    rec_status_t st = cal_decode(sector, len, &out->values, &seq);
    out->rec_status = (uint8_t)st;
    if (st == REC_OK) {
        char why[sizeof out->reason - 20];
        if (cal_validate(&out->values, why, sizeof why)) {
            cal_to_ms(&out->values, &out->ms);
            out->source = CAL_SRC_FLASH;
            out->valid = true;
            snprintf(out->reason, sizeof out->reason, "ok");
        } else {
            snprintf(out->reason, sizeof out->reason, "record rejected: %s", why);
        }
        return;
    }
    if (st == REC_EMPTY && compiled_fallback) {
        cal_from_tuning(&out->ms);
        out->source = CAL_SRC_COMPILED;
        out->valid = true;
        snprintf(out->reason, sizeof out->reason, "ok (no flash record: compile-time values)");
        return;
    }
    if (st == REC_EMPTY) snprintf(out->reason, sizeof out->reason, "no calibration saved (run 'cal start')");
    else snprintf(out->reason, sizeof out->reason, "flash record %s: not used",
                  rec_status_name(st));
}

const char *cal_source_name(int s)
{
    return s == CAL_SRC_FLASH ? "flash" : s == CAL_SRC_COMPILED ? "compile-time" : "none";
}
