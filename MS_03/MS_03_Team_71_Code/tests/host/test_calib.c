/* Host test: flash record framing (store_rec.c) and calibration record + validation rules (calib.c).
 * The numbers below are SYNTHETIC test fixtures that exercise the rules; they are not calibration values. */
#include "tiny_test.h"
#include "calib.h"
#include "tuning.h"
#include <math.h>

static void good(cal_values_t *v)
{
    cal_values_init(v);
    v->ends_found = 1;
    v->dir_right_level = 1;
    v->sonar_increases_to_right = 1;
    v->rail_min_cm = 10.0f;
    v->rail_max_cm = 60.0f;
    v->right_end_cm = 60.0f;
    v->pos_cm[CAL_MARK_HOME] = 15.0f;
    v->pos_cm[CAL_MARK_C1] = 25.0f;
    v->pos_cm[CAL_MARK_C2] = 35.0f;
    v->pos_cm[CAL_MARK_C3] = 45.0f;
    v->marks = 0x0F;
    v->align_tol_cm = MOTION_ALIGN_TOLERANCE_CM;
    memcpy(v->note, "fixture", 8);
}
static bool ok(const cal_values_t *v) { char why[128]; return cal_validate(v, why, sizeof why); }
static bool rejects(const cal_values_t *v, const char *needle)
{
    char why[128];
    bool r = cal_validate(v, why, sizeof why);
    if (r) return false;
    return needle == NULL || strstr(why, needle) != NULL;
}

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    cal_values_t v, w;
    uint8_t buf[CAL_REC_SIZE + 8];
    uint32_t seq = 0;

    /* ---- CRC32 known vector ---- */
    CHECK(crc32_ieee((const uint8_t *)"123456789", 9) == 0xCBF43926u, "crc32 IEEE check value");

    /* ---- encode / decode round trip ---- */
    good(&v);
    CHECK(ok(&v), "fixture record validates");
    size_t n = cal_encode(&v, 7, buf, sizeof buf);
    CHECK(n == CAL_REC_SIZE, "encode size = CAL_REC_SIZE");
    CHECK(cal_encode(&v, 7, buf, CAL_REC_SIZE - 1) == 0, "encode refuses a too-small buffer");
    memset(&w, 0, sizeof w);
    CHECK(cal_decode(buf, n, &w, &seq) == REC_OK, "decode OK");
    CHECK(seq == 7, "seq round trip");
    CHECK(w.dir_right_level == 1 && w.sonar_increases_to_right == 1 && w.ends_found == 1 && w.marks == 0x0F, "flags round trip");
    CHECK(w.rail_min_cm == 10.0f && w.rail_max_cm == 60.0f && w.right_end_cm == 60.0f, "rail round trip");
    CHECK(w.pos_cm[0] == 15.0f && w.pos_cm[3] == 45.0f && w.align_tol_cm == v.align_tol_cm, "positions round trip");
    CHECK(strcmp(w.note, "fixture") == 0, "note round trip");
    CHECK(ok(&w), "decoded record validates");

    /* ---- v2: MG996R neutral/deadband trim in the record ---- */
    good(&v);
    CHECK(v.servo_neutral_us == SERVO_NEUTRAL_DEFAULT_US && v.servo_deadband_us == SERVO_DEADBAND_DEFAULT_US,
          "init sets the servo trim defaults (ASSUMED)");
    v.servo_neutral_us = SERVO_NEUTRAL_MIN_US + 3u; v.servo_deadband_us = SERVO_DEADBAND_MAX_US - 1u;
    n = cal_encode(&v, 8, buf, sizeof buf);
    CHECK(n == CAL_REC_SIZE && cal_decode(buf, n, &w, &seq) == REC_OK, "v2 record decodes");
    CHECK(w.servo_neutral_us == SERVO_NEUTRAL_MIN_US + 3u && w.servo_deadband_us == SERVO_DEADBAND_MAX_US - 1u,
          "servo trim round trip");
    CHECK(CAL_VERSION == 2u, "record version bumped for the servo trim");
    { uint8_t t[CAL_REC_SIZE]; memcpy(t, buf, n); t[REC_HEADER_SIZE + 60] ^= 0x01;
      CHECK(cal_decode(t, n, &w, &seq) == REC_BAD_CRC, "flipped servo-trim bit = BAD_CRC"); }
    { /* an old v1 record (60-byte payload, version 1) as left by the MD10C firmware */
      uint8_t p1[60]; memset(p1, 0, sizeof p1);
      uint8_t old[CAL_REC_SIZE + 8]; memset(old, 0xFF, sizeof old);
      size_t on = rec_pack(CAL_MAGIC, 1u, 5, p1, sizeof p1, old, sizeof old);
      CHECK(on > 0 && cal_decode(old, sizeof old, &w, &seq) == REC_BAD_VERSION, "old v1 record rejected (version)");
      cal_boot_t ob; cal_boot_select(old, sizeof old, true, true, &ob);
      CHECK(!ob.valid && !ob.ms.valid, "boot with an old v1 record -> INVALID, no fallback (refuse to move)"); }
    good(&v);

    /* ---- erased flash, torn writes, power loss, wrong version/magic/length ---- */
    uint8_t er[CAL_REC_SIZE]; memset(er, 0xFF, sizeof er);
    CHECK(cal_decode(er, sizeof er, &w, &seq) == REC_EMPTY, "erased sector = EMPTY");
    for (size_t cut = REC_HEADER_SIZE; cut < n; cut += 5) {      /* torn: programming stopped at 'cut' */
        uint8_t t[CAL_REC_SIZE]; memcpy(t, buf, n); memset(t + cut, 0xFF, n - cut);
        rec_status_t s = cal_decode(t, n, &w, &seq);
        CHECK(s != REC_OK, "torn write never decodes as OK");
    }
    { uint8_t t[CAL_REC_SIZE]; memcpy(t, buf, n); t[20] ^= 0x01;
      CHECK(cal_decode(t, n, &w, &seq) == REC_BAD_CRC, "one flipped payload bit = BAD_CRC (power loss)"); }
    { uint8_t t[CAL_REC_SIZE]; memcpy(t, buf, n); t[n - 1] ^= 0x80;
      CHECK(cal_decode(t, n, &w, &seq) == REC_BAD_CRC, "corrupt CRC byte = BAD_CRC"); }
    { uint8_t t[CAL_REC_SIZE]; memcpy(t, buf, n); le_put_u16(t + 4, CAL_VERSION + 1);
      CHECK(cal_decode(t, n, &w, &seq) == REC_BAD_VERSION, "newer version rejected"); }
    { uint8_t t[CAL_REC_SIZE]; memcpy(t, buf, n); le_put_u32(t, 0x12345678u);
      CHECK(cal_decode(t, n, &w, &seq) == REC_BAD_MAGIC, "foreign magic rejected"); }
    { uint8_t t[CAL_REC_SIZE]; memcpy(t, buf, n); le_put_u16(t + 6, CAL_PAYLOAD_SIZE - 4);
      CHECK(cal_decode(t, n, &w, &seq) == REC_BAD_LENGTH, "other layout length rejected"); }
    CHECK(cal_decode(buf, n - 1, &w, &seq) != REC_OK, "short buffer rejected");
    CHECK(strcmp(rec_status_name(REC_BAD_CRC), "BAD_CRC") == 0 || rec_status_name(REC_BAD_CRC)[0] != '?', "status names");

    /* ---- every validation rule, good and bad ---- */
    cal_values_init(&v);
    CHECK(rejects(&v, "findends"), "fresh init (nothing measured) is INVALID");
    CHECK(isnan(v.pos_cm[0]), "init leaves positions NaN, never a guessed default");

    good(&v); v.ends_found = 0;            CHECK(rejects(&v, "findends"), "ends not found");
    good(&v); v.dir_right_level = 2;       CHECK(rejects(&v, "corrupt"), "dir level not 0/1");
    good(&v); v.sonar_increases_to_right = 7; CHECK(rejects(&v, "corrupt"), "increases flag not 0/1");
    for (int m = 0; m < CAL_MARK_COUNT; m++) {
        good(&v); v.marks &= (uint8_t)~(1u << m);
        CHECK(rejects(&v, "not marked"), "every position must be marked");
    }
    good(&v); v.rail_min_cm = 1.5f;        CHECK(rejects(&v, "range"), "rail reading < 2 cm");
    good(&v); v.rail_max_cm = 401.0f; v.right_end_cm = 401.0f; CHECK(rejects(&v, "range"), "rail reading > 400 cm");
    good(&v); v.pos_cm[CAL_MARK_C2] = NAN; CHECK(rejects(&v, "range"), "NaN position");
    good(&v); v.pos_cm[CAL_MARK_HOME] = 450.0f; CHECK(rejects(&v, "range"), "position > 400 cm");
    good(&v); v.align_tol_cm = CAL_TOL_MIN_CM * 0.5f; CHECK(rejects(&v, "tolerance"), "tolerance too small");
    good(&v); v.align_tol_cm = CAL_TOL_MAX_CM * 2.0f; CHECK(rejects(&v, "tolerance"), "tolerance too large");
    good(&v); v.servo_neutral_us = SERVO_NEUTRAL_MIN_US - 1u; CHECK(rejects(&v, "neutral"), "servo neutral below window");
    good(&v); v.servo_neutral_us = SERVO_NEUTRAL_MAX_US + 1u; CHECK(rejects(&v, "neutral"), "servo neutral above window");
    good(&v); v.servo_neutral_us = SERVO_NEUTRAL_MIN_US; CHECK(ok(&v), "servo neutral at window edge accepted");
    good(&v); v.servo_deadband_us = SERVO_DEADBAND_MAX_US + 1u; CHECK(rejects(&v, "deadband"), "servo deadband too large");
    good(&v); v.servo_deadband_us = SERVO_DEADBAND_MAX_US; CHECK(ok(&v), "servo deadband at max accepted");
    good(&v); v.rail_min_cm = 60.0f; v.rail_max_cm = 10.0f; CHECK(rejects(&v, "rail_max"), "rail_max <= rail_min");
    good(&v); v.rail_max_cm = v.rail_min_cm + cal_min_rail_cm(v.align_tol_cm) - 0.5f; v.right_end_cm = v.rail_max_cm;
    CHECK(rejects(&v, "rail only"), "rail too short");
    good(&v); v.right_end_cm = 10.0f;      CHECK(rejects(&v, "inconsistent"), "right end vs increases flag inconsistent");
    good(&v); v.sonar_increases_to_right = 0; CHECK(rejects(&v, "inconsistent"), "flag flipped alone = inconsistent");
    good(&v); v.sonar_increases_to_right = 0; v.right_end_cm = 10.0f; CHECK(ok(&v), "decreasing sonar, consistent = OK");
    good(&v); v.pos_cm[CAL_MARK_HOME] = 10.0f + CAL_END_MARGIN_CM - 0.1f; CHECK(rejects(&v, "inside"), "home too close to an end");
    good(&v); v.pos_cm[CAL_MARK_C3] = 60.0f - CAL_END_MARGIN_CM + 0.1f;   CHECK(rejects(&v, "inside"), "c3 too close to an end");
    good(&v); v.pos_cm[CAL_MARK_HOME] = 10.0f + CAL_END_MARGIN_CM;        CHECK(ok(&v), "exactly at the margin = OK");
    good(&v); v.pos_cm[CAL_MARK_C2] = 50.0f; CHECK(rejects(&v, "order"), "c2 not between c1 and c3");
    good(&v); v.pos_cm[CAL_MARK_C1] = 45.0f; v.pos_cm[CAL_MARK_C3] = 25.0f; CHECK(ok(&v), "columns descending = OK");
    good(&v); v.pos_cm[CAL_MARK_C2] = 25.0f + cal_min_spacing_cm(v.align_tol_cm) - 0.1f; CHECK(rejects(&v, "apart"), "c1-c2 spacing too small");
    good(&v); v.pos_cm[CAL_MARK_C2] = 45.0f - cal_min_spacing_cm(v.align_tol_cm) + 0.1f; CHECK(rejects(&v, "apart"), "c2-c3 spacing too small");
    good(&v); v.pos_cm[CAL_MARK_C1] = v.pos_cm[CAL_MARK_C2]; CHECK(rejects(&v, NULL), "equal columns rejected");

    /* ---- conversion to the motion code's x ---- */
    ms_cal_t c;
    good(&v); cal_to_ms(&v, &c);
    CHECK(c.valid && c.home_raw == 15.0f && c.col_x[1] == 20.0f, "cal_to_ms: x = raw - home");
    CHECK(c.x_grows_right && c.dir_right_level == 1, "cal_to_ms: direction");
    CHECK(c.rail_min_x < -5.0f + 0.001f && c.rail_max_x > 45.0f - 0.001f, "cal_to_ms: rail range incl. slack");
    cal_ms_invalid(&c);
    CHECK(!c.valid, "cal_ms_invalid");

    /* ---- boot selection policy ---- */
    cal_boot_t b;
    good(&v); n = cal_encode(&v, 3, buf, sizeof buf);
    cal_boot_select(buf, n, true, false, &b);
    CHECK(b.valid && b.source == CAL_SRC_FLASH && b.ms.valid && strcmp(b.reason, "ok") == 0, "boot: valid record -> FLASH");
    cal_boot_select(buf, n, false, true, &b);
    CHECK(!b.valid && !b.ms.valid && strstr(b.reason, "layout"), "boot: layout overlap -> INVALID, no fallback");
    cal_boot_select(er, sizeof er, true, false, &b);
    CHECK(!b.valid && !b.ms.valid && strstr(b.reason, "no calibration"), "boot: erased, no fallback -> INVALID");
    cal_boot_select(er, sizeof er, true, true, &b);
    CHECK(b.valid && b.source == CAL_SRC_COMPILED && b.ms.valid, "boot: erased + TEAM71_CALIBRATION_MEASURED=1 -> compile-time");
    { uint8_t t[CAL_REC_SIZE]; memcpy(t, buf, n); t[30] ^= 4;
      cal_boot_select(t, n, true, true, &b);
      CHECK(!b.valid && !b.ms.valid && strstr(b.reason, "BAD_CRC"), "boot: corrupt record -> INVALID even with a fallback"); }
    { uint8_t t[CAL_REC_SIZE]; memcpy(t, buf, n); le_put_u16(t + 4, 9);
      cal_boot_select(t, n, true, true, &b);
      CHECK(!b.valid && strstr(b.reason, "VERSION"), "boot: wrong version -> INVALID"); }
    good(&v); v.pos_cm[CAL_MARK_C2] = 50.0f; n = cal_encode(&v, 3, buf, sizeof buf);
    cal_boot_select(buf, n, true, true, &b);
    CHECK(!b.valid && !b.ms.valid && strstr(b.reason, "rejected"), "boot: CRC-good record failing a rule -> INVALID");

    CHECK(cal_mark_parse("home") == CAL_MARK_HOME && cal_mark_parse("c3") == CAL_MARK_C3 && cal_mark_parse("c4") == -1,
          "mark names parse");
    TT_END("test_calib");
}
