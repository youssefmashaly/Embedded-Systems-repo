/*
 * fsm.h - Team 71 game state machine (PURE LOGIC, host-tested, no Pico/FreeRTOS headers).
 *
 * Ported from the MS2 drivers/fsm.c (tested guards and output rules kept) with these MS3 changes:
 *  - FSM_HOMING: boot state; leaves only when the motor task reports a valid absolute position.
 *  - Drop and column moves also require BOTH gates reported closed.
 *  - tone output (WIN / LOSE / FAULT) instead of a single buzzer flag.
 *  - request_fault_clear: Start Over in FAULT asks the motor task to clear its latched fault
 *    (the motor task decides whether it is safe); a second Start Over then runs the reset sequence.
 *  - Move timeout is FSM_MOVE_TIMEOUT_MS (a backstop after the motor task's own timeout).
 *  - Column/Drop guards and motion_allowed also require motion_homed in every state (not only HOMING), so a
 *    position lost mid-game (calibration cleared while parked) refuses moves cleanly as NOT_HOMED.
 *
 * The caller (SupervisorFSM task) fills fsm_inputs_t from queue events, calls fsm_step(), and turns
 * fsm_outputs_t into queue commands. Ordered stages are states + transitions, never sleeps.
 */
#ifndef FSM_H
#define FSM_H

#include <stdbool.h>
#include <stdint.h>
#include "counters.h"

typedef enum {
    FSM_IDLE = 0,       /* no column selected yet                         */
    FSM_MOVING,         /* move to selected column requested, waiting     */
    FSM_READY,          /* at selected column (Drop allowed if guards OK) */
    FSM_DROP_OPENING,   /* drop gate commanded open, waiting "opened"     */
    FSM_DROP_HOLDING,   /* drop gate open, waiting DROP_HOLD_MS           */
    FSM_DROP_CLOSING,   /* drop gate commanded closed, waiting "closed"   */
    FSM_FULL,           /* counters [3,3,3], waiting for Confirm          */
    FSM_VALIDATING,     /* request sent to the laptop, waiting for result */
    FSM_WIN,            /* camera said VALID                              */
    FSM_CAMERA_ERROR,   /* camera ERROR / timeout: safe, Confirm retries  */
    FSM_RESET_OPENING,  /* reset gate commanded open, waiting "opened"    */
    FSM_RESET_HOLDING,  /* reset gate open, waiting RESET_HOLD_MS         */
    FSM_RESET_CLOSING,  /* reset gate commanded closed, waiting "closed"  */
    FSM_FAULT,          /* fault latched: motor stopped, gates closed     */
    FSM_HOMING,         /* boot / after fault: waiting for valid absolute position (CALIBRATION_REQUIRED) */
    FSM_STATE_COUNT
} fsm_state_t;

typedef enum {
    FSM_VAL_NONE = 0,
    FSM_VAL_VALID,
    FSM_VAL_INVALID,
    FSM_VAL_ERROR      /* also used for TIMEOUT: never a win */
} fsm_validation_t;

typedef enum {
    FSM_TONE_NONE = 0,
    FSM_TONE_WIN,
    FSM_TONE_LOSE,
    FSM_TONE_FAULT,
    FSM_TONE_CAMERA
} fsm_tone_t;

/* Why the last button / result in this step was refused. */
typedef enum {
    FSM_BLOCK_NONE = 0,
    FSM_BLOCK_NO_COLUMN,
    FSM_BLOCK_COLUMN_FULL,
    FSM_BLOCK_MOVING,
    FSM_BLOCK_NOT_ALIGNED,
    FSM_BLOCK_DROP_ACTIVE,
    FSM_BLOCK_BUSY,
    FSM_BLOCK_FAULT,
    FSM_BLOCK_NOT_COMPLETE,
    FSM_BLOCK_STALE_RESULT,
    FSM_BLOCK_NOT_HOMED,        /* position not established yet */
    FSM_BLOCK_GATE_OPEN,        /* a gate is not reported closed */
    FSM_BLOCK_SERVO_UNCALIBRATED,
    FSM_BLOCK_COUNT
} fsm_block_t;

typedef struct {
    uint32_t now_ms;

    /* Button EVENTS (one per real press). */
    bool col_pressed[COUNTERS_NUM_COLUMNS];
    bool drop_pressed;
    bool confirm_pressed;
    bool start_over_pressed;

    /* Motion status (levels, kept by the supervisor from motor events). */
    bool motion_moving;
    int  aligned_column;        /* 1..3 only after the motor task verified alignment; else 0 */
    bool motion_fault;          /* any latched fault bit (egFaults) */
    bool motion_homed;          /* motor task has a valid absolute position */

    /* Gate status from the Actuators task ("reached" = travel-time estimate). */
    bool drop_gate_opened,  drop_gate_closed;
    bool reset_gate_opened, reset_gate_closed;
    bool drop_servo_ready, reset_servo_ready; /* operator-marked endpoints, not position feedback */
    bool servo_cal_active;                    /* no game motion while an uncoupled horn is being stepped */

    /* Camera result (has_result true for ONE step per message; session already checked). */
    bool             val_has_result;
    uint32_t         val_request_id;
    fsm_validation_t val_result;
} fsm_inputs_t;

typedef struct {
    /* One-shot COMMANDS for this step. */
    int        move_to_column;          /* 1..3 */
    bool       stop_motor;
    uint32_t   validation_request_id;   /* nonzero: send a request with this id */
    fsm_tone_t tone;
    bool       request_fault_clear;     /* ask the motor task to clear its latch (it decides) */

    /* LEVELS (valid every step). */
    bool drop_gate_open;
    bool reset_gate_open;
    bool motion_allowed;
    bool col_enabled[COUNTERS_NUM_COLUMNS];
    bool drop_enabled;
    bool confirm_enabled;
    bool start_over_enabled;
    uint8_t counts[COUNTERS_NUM_COLUMNS];
    uint8_t total;
    fsm_state_t state;
    int         selected_column;
    uint32_t    pending_request_id;

    /* Diagnostics. */
    fsm_block_t blocked;
    const char *message;
    const char *error_text;
} fsm_outputs_t;

typedef struct {
    fsm_state_t       state;
    uint32_t          state_since_ms;
    int               selected;
    column_counters_t counters;
    uint32_t          next_request_id; /* never 0 */
    uint32_t          pending_request_id;
    const char       *error_text;
} fsm_t;

void fsm_init(fsm_t *f, uint32_t now_ms);
void fsm_step(fsm_t *f, const fsm_inputs_t *in, fsm_outputs_t *out);

const char *fsm_state_name(fsm_state_t s);
const char *fsm_block_name(fsm_block_t b);

#endif /* FSM_H */
