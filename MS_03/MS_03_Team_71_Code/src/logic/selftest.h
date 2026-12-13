/* selftest.h - R4 hardware-day self-test: pure verdict logic (host-testable, no Pico/FreeRTOS headers).
 *
 * Diagnostics fills st_input_t from snapshots it already reads (heartbeat times, stack marks, heap, motor and
 * sonar status, button levels, calibration, network, event-group bits) and prints the rows. Nothing here, and
 * nothing in the `selftest` command, sends a motor, servo, buzzer, calibration or flash command: it only READS.
 *
 * Verdicts: PASS, FAIL, NOT VERIFIED (cannot be decided by looking at the board without a person / the network).
 * Budgets come from existing documents, not new numbers:
 *   stack high-water >= 25 % of each stack, heap min-ever-free >= 25 %      (BENCH_CHECKLIST test I)
 *   heartbeat age <= HB_MAX_AGE_*_MS per task                              (config/rtos_config.h)
 *   sonar sample age <= SONAR_STALE_MS                                     (config/tuning.h)
 */
#ifndef TEAM71_SELFTEST_H
#define TEAM71_SELFTEST_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ST_TASKS    7
#define ST_BUTTONS  6
#define ST_MAX_ROWS 40
#define ST_BUDGET_PERCENT 25u   /* BENCH_CHECKLIST test I: stack and heap headroom */

typedef enum { ST_PASS = 0, ST_FAIL, ST_NOT_VERIFIED } st_verdict_t;

typedef struct {
    /* tasks */
    const char *task_name[ST_TASKS];
    bool     task_exists[ST_TASKS];       /* handle created and not deleted */
    uint32_t hb_age_ms[ST_TASKS];         /* now - last heartbeat seen by Diagnostics */
    uint32_t hb_max_age_ms[ST_TASKS];
    uint32_t stack_free_words[ST_TASKS];  /* uxTaskGetStackHighWaterMark */
    uint32_t stack_words[ST_TASKS];
    /* heap */
    bool heap_initialized;             /* heap_4 is lazy: zero counters before first pvPortMalloc */
    uint32_t heap_free, heap_min_ever_free, heap_total;
    /* limits (from the motor task's status snapshot) */
    bool have_motor;
    bool limit_right_high, limit_left_high;   /* GP18 only; left field retained for old host fixtures */
    /* sonar */
    bool have_sonar;
    uint32_t sonar_age_ms, sonar_stale_ms;
    bool sonar_valid;
    const char *sonar_status;                 /* us_status_name() */
    float sonar_cm;
    /* buttons: raw pressed bits in btn_id_t order (active-low with pull-ups) */
    const char *button_name[ST_BUTTONS];
    uint8_t buttons_pressed;
    /* calibration */
    bool have_cal, cal_valid, cal_mode_active;
    const char *cal_reason;
    /* network */
    const char *link_mode;                    /* link_mode_name() */
    bool wifi_used;                           /* link mode is wifi or both */
    bool usb_used;                            /* link mode is usb or both */
    bool wifi_configured;
    const char *wifi_reason;
    bool wifi_joined, tcp_up;
    const char *camlink_state;                /* camlink_state_name() */
    bool usb_open;
    /* watchdog, actuators, faults */
    bool watchdog_fed_last_cycle;
    uint32_t watchdog_withheld;
    bool gates_closed;
    bool buzzer_hw_enabled;
    uint32_t fault_bits;
    const char *fault_text;                   /* names of the set bits, built by the caller */
} st_input_t;

typedef struct {
    char item[24];
    uint8_t verdict;                          /* st_verdict_t */
    char detail[88];
} st_row_t;

typedef struct {
    st_row_t row[ST_MAX_ROWS];
    unsigned n, pass, fail, not_verified;
} st_report_t;

void st_evaluate(const st_input_t *in, st_report_t *out);
const char *st_verdict_name(int v);
bool st_heap_initialized(size_t free_bytes, size_t successful_allocations);

#endif
