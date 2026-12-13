/* Host test of sonar validation: no-echo, timeout, stuck-high, out-of-range, impossible jump, rebase. */
#include "tiny_test.h"
#include "sonar_logic.h"
#include "tuning.h"
#include <math.h>

static sonar_capture_t ping(uint64_t now_us, uint32_t width_us)
{
    sonar_capture_t c = { true, false, true, true, now_us - 1000 - width_us, now_us - 1000, now_us };
    return c;
}
static uint32_t width_for_cm(float cm) { return (uint32_t)(cm * 2.0f / US_SOUND_CM_PER_US + 0.5f); }

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    sonar_filter_t f; float cm;
    sonar_filter_init(&f);

    sonar_capture_t c = ping(1000000, width_for_cm(10.0f));
    CHECK(sonar_evaluate(&f, &c, &cm) == US_ST_OK && fabsf(cm - 10.0f) < 0.05f, "583 us echo -> 10.0 cm OK");
    CHECK(fabsf(sonar_width_to_cm(width_for_cm(7.0f)) - 7.0f) < 0.05f, "near 7 cm computes correctly");

    sonar_capture_t n = c; n.got_rise = false; n.got_fall = false;
    CHECK(sonar_evaluate(&f, &n, &cm) == US_ST_NO_ECHO && cm < 0, "no rising edge -> NO_ECHO, invalid");
    sonar_capture_t t = c; t.got_fall = false;
    CHECK(sonar_evaluate(&f, &t, &cm) == US_ST_TIMEOUT, "rise without fall -> TIMEOUT");
    sonar_capture_t w = ping(1100000, US_MAX_ECHO_US + 1);
    CHECK(sonar_evaluate(&f, &w, &cm) == US_ST_TIMEOUT, "echo longer than max -> TIMEOUT");
    sonar_capture_t s = c; s.line_high_before = true;
    CHECK(sonar_evaluate(&f, &s, &cm) == US_ST_ECHO_STUCK_HIGH, "echo high before trigger -> STUCK_HIGH");
    sonar_capture_t tf = c; tf.trigger_ok = false;
    CHECK(sonar_evaluate(&f, &tf, &cm) == US_ST_TRIGGER_FAIL, "trigger not issued -> TRIGGER_FAIL");
    sonar_capture_t near = ping(1200000, width_for_cm(1.0f));
    CHECK(sonar_evaluate(&f, &near, &cm) == US_ST_OUT_OF_RANGE && cm > 0.9f && cm < 1.1f,
          "1 cm -> OUT_OF_RANGE with diagnostic raw echo retained");
    sonar_capture_t far = ping(1300000, 24000);   /* 411 cm */
    CHECK(sonar_evaluate(&f, &far, &cm) == US_ST_OUT_OF_RANGE && cm > US_MAX_CM,
          "411 cm -> OUT_OF_RANGE with diagnostic raw echo retained");

    /* jump: baseline 10 cm at t=1.0 s; 70 ms later a 30 cm reading is impossible */
    sonar_filter_init(&f);
    c = ping(1000000, width_for_cm(10.0f)); (void)sonar_evaluate(&f, &c, &cm);
    sonar_capture_t j = ping(1070000, width_for_cm(30.0f));
    CHECK(sonar_evaluate(&f, &j, &cm) == US_ST_JUMP, "10 -> 30 cm in 70 ms -> JUMP (invalid)");
    sonar_capture_t ok = ping(1140000, width_for_cm(10.5f));
    CHECK(sonar_evaluate(&f, &ok, &cm) == US_ST_OK, "plausible sample after a spike is accepted");
    sonar_capture_t small = ping(1210000, width_for_cm(12.0f));
    CHECK(sonar_evaluate(&f, &small, &cm) == US_ST_OK, "1.5 cm in 70 ms (within speed+margin) OK");

    /* rebase: 3 consistent samples at a new place are accepted as the new baseline */
    sonar_filter_init(&f);
    c = ping(1000000, width_for_cm(10.0f)); (void)sonar_evaluate(&f, &c, &cm);
    us_status_t r1, r2, r3;
    sonar_capture_t a1 = ping(1070000, width_for_cm(35.0f)); r1 = sonar_evaluate(&f, &a1, &cm);
    sonar_capture_t a2 = ping(1140000, width_for_cm(35.2f)); r2 = sonar_evaluate(&f, &a2, &cm);
    sonar_capture_t a3 = ping(1210000, width_for_cm(35.1f)); r3 = sonar_evaluate(&f, &a3, &cm);
    CHECK(r1 == US_ST_JUMP && r2 == US_ST_JUMP && r3 == US_ST_OK, "3 consistent samples -> rebase accepted");
    sonar_capture_t inc1 = ping(1280000, width_for_cm(60.0f));
    sonar_capture_t inc2 = ping(1350000, width_for_cm(80.0f));
    sonar_capture_t inc3 = ping(1420000, width_for_cm(100.0f));
    r1 = sonar_evaluate(&f, &inc1, &cm); r2 = sonar_evaluate(&f, &inc2, &cm); r3 = sonar_evaluate(&f, &inc3, &cm);
    CHECK(r1 == US_ST_JUMP && r2 == US_ST_JUMP && r3 == US_ST_JUMP, "INconsistent jumps never rebase");

    /* after a long gap the allowed change grows with time */
    sonar_capture_t later = ping(5000000, width_for_cm(60.0f));
    CHECK(sonar_evaluate(&f, &later, &cm) == US_ST_OK, "large change after 3.8 s is plausible");
    TT_END("test_sonar");
}
