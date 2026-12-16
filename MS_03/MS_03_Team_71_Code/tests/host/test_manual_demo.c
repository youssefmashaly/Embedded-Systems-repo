#include "manual_demo.h"
#include "tuning.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

static void feed(manual_demo_t *d, uint32_t seq, float cm)
{ manual_demo_sample(d, seq, cm, cm, true, true, true, true); }

int main(void)
{
    manual_demo_t d;
    manual_demo_init(&d);
    assert(fabsf(manual_demo_target(1) - COLUMN1_SONAR_CM) < 0.001f);
    assert(fabsf(manual_demo_target(2) - COLUMN2_SONAR_CM) < 0.001f);
    assert(fabsf(manual_demo_target(3) - COLUMN3_SONAR_CM) < 0.001f);
    manual_demo_t jitter;
    manual_demo_init(&jitter); jitter.active = true; manual_demo_select(&jitter, 2);
    feed(&jitter, 1, 9.45f); feed(&jitter, 2, 9.48f); feed(&jitter, 3, 9.47f);
    assert(jitter.aligned && manual_demo_drop_allowed(&jitter)); /* widened C2 +/-0.5 */
    feed(&jitter, 4, 10.42f);
    assert(!jitter.aligned && jitter.stable == 3 && !manual_demo_drop_allowed(&jitter));
    feed(&jitter, 5, 9.48f);
    assert(jitter.aligned); /* hysteresis preserves progress, never enables outside the band */
    assert(!manual_demo_drop_allowed(&d));
    d.active = true;
    manual_demo_select(&d, 1);
    feed(&d, 1, 2.30f); assert(d.witness_status == DEMO_WAITING && !d.aligned);
    feed(&d, 2, 2.90f); feed(&d, 3, 2.94f); feed(&d, 4, 2.91f);
    assert(d.aligned && d.witness_status == DEMO_READY && manual_demo_drop_allowed(&d));
    d.drop_running = true; d.drop_phase = DEMO_DROP_CLOSING;
    manual_demo_drop_complete(&d, true);
    assert(d.counts[0] == 1 && d.drop_phase == DEMO_DROP_COMPLETE);
    manual_demo_select(&d, 1);
    manual_demo_sample(&d, 5, 2.90f, 3.20f, true, true, true, true);
    assert(!d.aligned && d.witness_status == DEMO_SENSOR_UNSTABLE);
    manual_demo_select(&d, 2);
    feed(&d, 1, 9.88f); feed(&d, 1, 9.88f); /* repeated task tick is not a new echo */
    assert(d.stable == 1 && !d.aligned);
    feed(&d, 2, 9.92f); feed(&d, 3, 9.90f);
    assert(d.aligned && manual_demo_drop_allowed(&d));
    manual_demo_sample(&d, 4, 9.90f, 9.90f, false, true, true, true);
    assert(!d.aligned); /* lost echo immediately revokes Drop */
    feed(&d, 5, 9.88f); feed(&d, 6, 9.91f); feed(&d, 7, 9.90f);
    assert(d.aligned);
    manual_demo_sample(&d, 8, 9.90f, 9.90f, true, false, true, true);
    assert(!d.aligned); /* movement revokes alignment */
    feed(&d, 9, 9.88f); feed(&d, 10, 9.91f); feed(&d, 11, 9.90f);
    manual_demo_sample(&d, 12, 9.90f, 12.0f, true, true, true, true);
    assert(!d.aligned); /* filtered echo alone cannot hide a new raw echo away from target */
    feed(&d, 13, 9.88f); feed(&d, 14, 9.91f); feed(&d, 15, 9.90f);
    d.drop_running = true;
    manual_demo_drop_complete(&d, false);
    assert(d.counts[1] == 0 && !d.aligned); /* aborted gate never counts */
    feed(&d, 16, 9.88f); feed(&d, 17, 9.91f); feed(&d, 18, 9.90f);
    d.drop_running = true;
    manual_demo_drop_complete(&d, true);
    manual_demo_drop_complete(&d, true); /* duplicate closure cannot count twice */
    assert(d.counts[1] == 1 && d.counts[2] == 0);
    manual_demo_select(&d, 3);
    feed(&d, 19, 9.90f); assert(!d.aligned);
    feed(&d, 20, 16.20f); feed(&d, 21, 16.26f); feed(&d, 22, 16.23f);
    assert(d.aligned);
    d.drop_running = true; manual_demo_drop_complete(&d, true);
    assert(d.counts[1] == 1 && d.counts[2] == 1);
    /* The inclusive 16.00..16.30 cm band is only a manual witness, never a motor stop zone. */
    feed(&d, 23, 16.00f); feed(&d, 24, 16.04f); feed(&d, 25, 16.02f);
    assert(d.aligned && manual_demo_drop_allowed(&d));
    manual_demo_sample(&d, 26, 16.26f, 16.26f, true, true, false, true); /* GP18 HIGH */
    assert(!d.aligned && !manual_demo_drop_allowed(&d));
    feed(&d, 27, 16.30f); feed(&d, 28, 16.28f); feed(&d, 29, 16.27f);
    assert(d.aligned);
    manual_demo_sample(&d, 30, 16.26f, 16.31f, true, true, true, true);
    assert(!d.aligned && d.witness_status == DEMO_SENSOR_UNSTABLE);
    feed(&d, 31, 16.31f); assert(d.witness_status == DEMO_WAITING && !d.aligned);
    feed(&d, 32, 16.24f); feed(&d, 33, 16.26f); feed(&d, 34, 16.25f);
    assert(d.aligned);
    d.drop_running = true; manual_demo_drop_complete(&d, true);
    feed(&d, 35, 16.24f); feed(&d, 36, 16.26f); feed(&d, 37, 16.25f);
    d.drop_running = true; manual_demo_drop_complete(&d, true);
    assert(d.counts[2] == 3 && !manual_demo_drop_allowed(&d));
    feed(&d, 38, 16.24f); feed(&d, 39, 16.26f); feed(&d, 40, 16.25f);
    assert(!manual_demo_drop_allowed(&d));
    manual_demo_select(&d, 2); assert(!d.aligned && !manual_demo_drop_allowed(&d));
    feed(&d, 41, 9.90f); feed(&d, 42, 9.91f); feed(&d, 43, 9.89f);
    assert(d.aligned && manual_demo_drop_allowed(&d));
    /* Integrated auto subsystem reuses the BENCH counter with manual mode off.
     * The actuator calls this only after its closed-gate completion event. */
    d.active = false; d.column = 2; d.drop_running = true;
    manual_demo_drop_complete(&d, true);
    assert(d.counts[1] == 2 && d.counts[0] == 1);
    d.drop_running = true; manual_demo_drop_complete(&d, true);
    assert(d.counts[1] == 3);
    d.drop_running = true; manual_demo_drop_complete(&d, true);
    assert(d.counts[1] == 3); /* never a fourth BENCH piece */
    puts("manual sonar C1/C2/C3 selection, GP18, C3 band, three-drop cap and bench counts PASS");
    return 0;
}
