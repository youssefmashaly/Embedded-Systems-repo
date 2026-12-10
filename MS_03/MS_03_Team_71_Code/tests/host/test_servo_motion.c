/* Host test: the MotorSafetyMotion output (motion_safety.c) fed tick by tick into the MG996R CR mapping
 * (servo_cr.c), exactly as task_motor.c -> hal_motor_drive_level() does in a SERVO_CR build. Checks the
 * PULSE, not only the duty: neutral at boot, on invalid calibration, on every fault (limit, stale sonar,
 * stall) on the same tick; ramp; dead-time at neutral between opposite signs; always inside the safe window.
 * Positions and speeds are SYNTHETIC fixtures; pulse widths are the ASSUMED defaults from tuning.h. */
#include "tiny_test.h"
#include "motion_safety.h"
#include "servo_cr.h"
#include "tuning.h"
#include <math.h>
#include <stdlib.h>

#define T 5u

typedef struct {
    motion_safety_t m; ms_inputs_t in; ms_outputs_t out; servo_cr_t sv;
    uint32_t seq, sample_ms, faults;
    bool hal_refused, out_of_window;
    int8_t last_sign, prev_nonzero; uint32_t neutral_since, min_gap_between_signs;
} H;

static uint16_t neutral(void) { return SERVO_NEUTRAL_DEFAULT_US; }
static int8_t sign_of(const H *h) { return h->sv.pulse_us > neutral() ? 1 : h->sv.pulse_us < neutral() ? -1 : 0; }

static void tick(H *h)
{
    h->in.now_ms += T;
    h->in.sonar_age_ms = h->in.now_ms - h->sample_ms;
    h->in.ext_faults = h->faults;
    ms_step(&h->m, &h->in, &h->out);
    h->faults |= h->out.new_faults;
    if (h->out.clear_faults) h->faults = 0;
    if (!servo_cr_drive_level(&h->sv, h->out.dir_level, h->out.duty)) h->hal_refused = true;   /* task -> HAL */
    if (h->sv.pulse_us < SERVO_PULSE_MIN_SAFE_US || h->sv.pulse_us > SERVO_PULSE_MAX_SAFE_US) h->out_of_window = true;
    int8_t sg = sign_of(h);
    if (sg == 0) { if (h->last_sign != 0) h->neutral_since = h->in.now_ms; }
    else if (h->last_sign == 0 && h->neutral_since) {
        if (h->prev_nonzero && h->prev_nonzero != sg) {
            uint32_t gap = h->in.now_ms - h->neutral_since;
            if (gap < h->min_gap_between_signs) h->min_gap_between_signs = gap;
        }
    }
    if (sg != 0) h->prev_nonzero = sg;
    h->last_sign = sg;
    h->in.has_cmd = false; h->in.stop_now = false;
}
static void sample(H *h, float x)
{
    h->in.sonar_present = true; h->in.sonar_valid = true; h->in.sonar_status = US_ST_OK;
    h->in.sonar_cm = x + US_HOME_RAW_CM; h->in.sonar_seq = ++h->seq; h->sample_ms = h->in.now_ms;
}
static void run(H *h, uint32_t ms) { for (uint32_t t = 0; t < ms; t += T) tick(h); }
static void cmd(H *h, uint8_t k, uint8_t col) { h->in.has_cmd = true; h->in.cmd.kind = k; h->in.cmd.column = col; tick(h); }
static void init(H *h, bool calibrated, float x0)
{
    memset(h, 0, sizeof *h);
    h->min_gap_between_signs = UINT32_MAX;
    h->in.now_ms = 1000; h->in.gates_closed = true;
    servo_cr_init(&h->sv, NULL);                         /* hal_motor_init() at boot */
    ms_init(&h->m, 1000, calibrated);
    if (!calibrated) return;
    for (int i = 0; i < 3; i++) { sample(h, x0); run(h, 70); }
}

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    H h;

    /* boot */
    memset(&h, 0, sizeof h); servo_cr_init(&h.sv, NULL);
    CHECK(h.sv.pulse_us == neutral() && h.sv.duty == 0, "boot (before the scheduler): neutral pulse");

    /* invalid calibration: random commands never leave neutral */
    init(&h, false, 0.0f);
    srand(16);
    bool moved = false;
    for (int i = 0; i < 20000; i++) {
        if (rand() % 20 == 0) cmd(&h, (uint8_t)(rand() % (MCMD_CLEAR_FAULT + 1)), (uint8_t)(rand() % 4));
        if (rand() % 14 == 0) sample(&h, (float)(rand() % 40));
        tick(&h);
        if (h.sv.pulse_us != neutral()) moved = true;
    }
    CHECK(!moved && h.m.st == MS_CAL_REQUIRED, "invalid calibration: 20000 random ticks, pulse always neutral");

    /* ramp: the offset grows tick by tick, capped by the cruise duty and the span */
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 3);
    int prev = abs((int)h.sv.pulse_us - (int)neutral()); bool mono = true; int steps = 0;
    for (int i = 0; i < 40 && h.m.st == MS_ACCELERATE; i++) {
        tick(&h);
        int off = abs((int)h.sv.pulse_us - (int)neutral());   /* sign = calibration, size = speed */
        if (off < prev) mono = false;
        if (off > prev) steps++;
        prev = off;
    }
    CHECK(mono && steps >= 5, "ramp: pulse offset grows monotonically over several ticks (no step to full speed)");
    CHECK(h.sv.pulse_us == servo_cr_pulse(&h.sv.trim, h.out.dir_level, MOTOR_CRUISE_DUTY_PCT) &&
          (uint32_t)abs((int)h.sv.pulse_us - (int)neutral()) <= SERVO_MAX_SPAN_US, "cruise pulse = mapping of the cruise duty, within the span");

    /* stop into a limit: neutral on the SAME tick */
    h.in.raw_right = true; tick(&h);
    CHECK(h.sv.pulse_us == neutral() && (h.faults & FAULT_LIMIT_RIGHT), "limit into travel: neutral on the same tick + fault");
    run(&h, 2000);
    CHECK(h.sv.pulse_us == neutral(), "fault latched: stays neutral");

    /* stale sonar while moving: fault + neutral on the same tick */
    init(&h, true, 0.0f); float x = 0.0f;
    cmd(&h, MCMD_MOVE_COLUMN, 3);
    for (int i = 0; i < 4; i++) { x += 0.5f; sample(&h, x); run(&h, 70); }
    CHECK(h.sv.pulse_us != neutral(), "moving");
    uint32_t t0 = h.in.now_ms;
    while (!(h.faults & FAULT_SONAR_STALE) && h.in.now_ms - t0 < 2000) tick(&h);
    CHECK((h.faults & FAULT_SONAR_STALE) && h.sv.pulse_us == neutral(), "stale sonar while moving: fault and neutral on the same tick");

    /* stall: powered, no progress -> FAULT_STALL and neutral (FAULT_STALL exists only in the SERVO_CR build;
     * test_servo_motion_servocr runs this; in the MD10C build the move timeout backstop applies instead) */
    init(&h, true, 0.0f);
    cmd(&h, MCMD_MOVE_COLUMN, 3);
    t0 = h.in.now_ms;
    while (!h.faults && h.in.now_ms - t0 < MOTION_MOVE_TIMEOUT_MS + 200u) { sample(&h, 0.0f); run(&h, 70); }
#if TEAM71_MOTOR_DRIVER == MOTOR_DRV_SERVO_CR
    CHECK((h.faults & FAULT_STALL) && h.sv.pulse_us == neutral(), "stall (no progress): FAULT_STALL, neutral");
#else
    CHECK(!(h.faults & FAULT_STALL) && (h.faults & FAULT_MOVE_TIMEOUT) && h.sv.pulse_us == neutral(),
          "MD10C build: no progress -> MOVE_TIMEOUT (no FAULT_STALL), neutral");
#endif

    /* external fault (e.g. Supervisor latched one): neutral */
    init(&h, true, 0.0f); x = 0.0f;
    cmd(&h, MCMD_MOVE_COLUMN, 3);
    for (int i = 0; i < 3; i++) { x += 0.5f; sample(&h, x); run(&h, 70); }
    h.faults |= FAULT_SUPERVISOR; tick(&h);
    CHECK(h.sv.pulse_us == neutral(), "external fault bit: neutral on the next motor tick");

    /* reversal (guarded home return backs off a limit): neutral for >= dead-time between signs */
    init(&h, true, 5.0f);
    cmd(&h, MCMD_HOME, 0);
    run(&h, 20);
    int8_t s1 = sign_of(&h);
    h.in.raw_left = true; tick(&h);
    CHECK(h.sv.pulse_us == neutral(), "home move hits the left limit: neutral");
    for (int i = 0; i < 8; i++) { sample(&h, 3.0f); run(&h, 70); }
    int8_t s2 = sign_of(&h);
    CHECK(s1 != 0 && s2 != 0 && s1 == -s2, "back-off drives with the opposite sign");
    CHECK(h.min_gap_between_signs >= MOTOR_REVERSE_DEADTIME_MS && h.min_gap_between_signs != UINT32_MAX,
          "reversal: neutral held >= MOTOR_REVERSE_DEADTIME_MS between opposite signs");
    CHECK(!h.hal_refused, "the HAL never had to refuse a powered reversal");

    /* random property over valid-calibration games: pulse always inside the safe window */
    srand(1600);
    bool oow = false, refused = false;
    for (int r = 0; r < 30; r++) {
        init(&h, true, 10.0f); x = 10.0f;
        for (int i = 0; i < 3000; i++) {
            int k = rand() % 100;
            if (k < 2) cmd(&h, (uint8_t)(rand() % (MCMD_CLEAR_FAULT + 1)), (uint8_t)(rand() % 4));
            else if (k < 3) { h.in.raw_left = rand() % 8 == 0; h.in.raw_right = rand() % 8 == 0; tick(&h); }
            else if (k < 17) { x += h.out.duty ? (h.out.dir > 0 ? 0.4f : -0.4f) : 0.0f; sample(&h, x); tick(&h); }
            else tick(&h);
            if (h.faults && rand() % 50 == 0) { h.in.raw_left = h.in.raw_right = false; run(&h, 400); cmd(&h, MCMD_CLEAR_FAULT, 0); }
        }
        oow |= h.out_of_window; refused |= h.hal_refused;
    }
    CHECK(!oow, "property: 30 x 3000 random ticks, every pulse inside [MIN_SAFE, MAX_SAFE]");
    CHECK(!refused, "property: motion_safety never asked the servo for a powered reversal");
    TT_END("test_servo_motion");
}
