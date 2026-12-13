#ifndef MANUAL_DEMO_H
#define MANUAL_DEMO_H
#include <stdbool.h>
#include <stdint.h>

/* Bench-only position witness. Counts are deliberately separate from the game FSM. */
typedef struct {
    bool active, aligned, drop_running;
    uint8_t column, stable, witness_status, drop_phase;
    uint8_t counts[3];
    uint32_t last_sonar_seq;
    float first_cm, last_cm;
} manual_demo_t;

enum { DEMO_WAITING = 0, DEMO_ALIGNING = 1, DEMO_READY = 2, DEMO_SENSOR_UNSTABLE = 3 };
enum { DEMO_DROP_IDLE = 0, DEMO_DROP_OPENING = 1, DEMO_DROP_HOLDING = 2,
       DEMO_DROP_CLOSING = 3, DEMO_DROP_COMPLETE = 4, DEMO_DROP_ABORTED = 5 };
const char *manual_demo_witness_name(uint8_t status);
const char *manual_demo_drop_name(uint8_t phase);

void manual_demo_init(manual_demo_t *d);
void manual_demo_select(manual_demo_t *d, uint8_t column);
void manual_demo_sample(manual_demo_t *d, uint32_t seq, float filtered_cm, float raw_cm, bool valid,
                        bool stopped, bool limit_low, bool no_fault);
bool manual_demo_drop_allowed(const manual_demo_t *d);
void manual_demo_drop_complete(manual_demo_t *d, bool closed_without_abort);
float manual_demo_target(uint8_t column);
#endif
