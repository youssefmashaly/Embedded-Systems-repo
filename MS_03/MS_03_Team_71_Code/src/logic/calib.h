/*
 * calib.h - runtime calibration values, flash record and validation rules (PURE C, host-tested).
 *
 * All positions are RAW HC-SR04 readings in cm, exactly as the sensor reports them. The motion code
 * converts them to its logical x (x = raw - home) through ms_cal_t (cal_to_ms). Nothing here is ever
 * a guessed default: a value that was not measured is NaN / "not marked" and the record is INVALID.
 */
#ifndef CALIB_H
#define CALIB_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "store_rec.h"

#define CAL_MAGIC        0x41433754u   /* "T7CA" */
#define CAL_VERSION      2u   /* v2 (MG996R): + servo neutral/deadband; a v1 record = BAD_VERSION = INVALID */
#define CAL_NOTE_LEN     24u
#define CAL_PAYLOAD_SIZE (4u + 3u * 4u + 4u * 4u + 4u + CAL_NOTE_LEN + 4u)   /* 64 */
#define CAL_REC_SIZE     (REC_OVERHEAD + CAL_PAYLOAD_SIZE)                    /* 80 */

typedef enum { CAL_MARK_HOME = 0, CAL_MARK_C1, CAL_MARK_C2, CAL_MARK_C3, CAL_MARK_COUNT } cal_mark_t;

typedef struct {
    uint8_t ends_found;                  /* "cal findends" completed: the four fields below are measured */
    uint8_t dir_right_level;             /* MD10C: GP17 level / servo: offset sign (1 = +) that moves toward the RIGHT (GP18) limit */
    uint8_t sonar_increases_to_right;    /* 1 = reading grows when moving right */
    uint8_t marks;                       /* bit cal_mark_t = position marked */
    float   rail_min_cm, rail_max_cm;    /* readings at the two limit switches */
    float   right_end_cm;                /* reading at the RIGHT limit (= min or max: consistency check) */
    float   pos_cm[CAL_MARK_COUNT];      /* home, c1, c2, c3 */
    float   align_tol_cm;
    char    note[CAL_NOTE_LEN];          /* optional "measured by / date" text */
    uint16_t servo_neutral_us;           /* MG996R CR stop pulse (default ASSUMED, trimmed on the bench) */
    uint16_t servo_deadband_us;          /* MG996R CR deadband (default ASSUMED) */
} cal_values_t;

/* What the motion code needs (from a valid record, or the compile-time fallback). */
typedef struct {
    bool    valid;
    uint8_t dir_right_level;
    bool    x_grows_right;               /* x increases when moving RIGHT */
    float   sign;                        /* x = sign * (raw - home_raw) */
    float   home_raw;
    float   home_x;                      /* target x of the home move */
    float   col_x[3];
    float   rail_min_x, rail_max_x;      /* plausible x range (outside = sensor fault) */
    float   tol;                         /* alignment tolerance */
} ms_cal_t;

void   cal_values_init(cal_values_t *v);                     /* nothing measured, tol = default */
size_t cal_encode(const cal_values_t *v, uint32_t seq, uint8_t *out, size_t cap);
rec_status_t cal_decode(const uint8_t *buf, size_t cap, cal_values_t *v, uint32_t *seq);

/* Every rule from the hardware-readiness prompt R1.2. Returns true if usable; otherwise writes the
 * first failed rule (with the numbers involved) into why. */
bool cal_validate(const cal_values_t *v, char *why, size_t why_len);
float cal_min_spacing_cm(float tol);
float cal_min_rail_cm(float tol);

void cal_to_ms(const cal_values_t *v, ms_cal_t *c);          /* only call with a validated record */
void cal_from_tuning(ms_cal_t *c);                           /* compile-time fallback (tuning.h) */
void cal_ms_invalid(ms_cal_t *c);

/* Boot-time choice of the active calibration (host-tested). Policy:
 *  - flash layout broken (binary overlaps the record sectors)  -> INVALID, no fallback;
 *  - valid record                                              -> FLASH;
 *  - record present but corrupt / wrong version / rule failure -> INVALID, no fallback (storage error =
 *                                                                 motor off, never "some other values");
 *  - no record (erased sector) and compiled_fallback           -> COMPILED (TEAM71_CALIBRATION_MEASURED=1);
 *  - no record otherwise                                       -> INVALID. */
typedef enum { CAL_SRC_NONE = 0, CAL_SRC_FLASH, CAL_SRC_COMPILED } cal_src_t;
typedef struct {
    uint8_t      source;                 /* cal_src_t */
    uint8_t      rec_status;             /* rec_status_t of the flash record */
    bool         valid;
    char         reason[80];             /* "ok" or why it is INVALID */
    cal_values_t values;                 /* the flash record (only meaningful if source == FLASH) */
    ms_cal_t     ms;                     /* what the motion code uses */
} cal_boot_t;
void cal_boot_select(const uint8_t *sector, size_t len, bool layout_ok, bool compiled_fallback, cal_boot_t *out);
const char *cal_source_name(int s);

const char *cal_mark_name(int m);
int cal_mark_parse(const char *s);                           /* "home"/"c1".."c3" -> cal_mark_t, -1 if unknown */

#endif
