/*
 * fsm.c - Team 71 game state machine. PURE LOGIC (host-tested).
 * Ported from MS2 drivers/fsm.c; MS3 changes listed in fsm.h. Diagram: docs/RTOS_ARCHITECTURE.md.
 */
#include "fsm.h"
#include "tuning.h"

#include <stddef.h>

static uint32_t elapsed(const fsm_t *f, const fsm_inputs_t *in)
{
    return in->now_ms - f->state_since_ms;   /* unsigned: safe across wrap */
}

static void go(fsm_t *f, const fsm_inputs_t *in, fsm_state_t s)
{
    f->state = s;
    f->state_since_ms = in->now_ms;
}

static bool in_drop(fsm_state_t s)
{
    return s == FSM_DROP_OPENING || s == FSM_DROP_HOLDING || s == FSM_DROP_CLOSING;
}

static bool in_reset(fsm_state_t s)
{
    return s == FSM_RESET_OPENING || s == FSM_RESET_HOLDING || s == FSM_RESET_CLOSING;
}

static bool in_complete(fsm_state_t s)
{
    return s == FSM_FULL || s == FSM_WIN || s == FSM_CAMERA_ERROR;
}

static bool gates_closed(const fsm_inputs_t *in)
{
    return in->drop_gate_closed && in->reset_gate_closed;
}

static void enter_fault(fsm_t *f, const fsm_inputs_t *in, fsm_outputs_t *out, const char *why)
{
    go(f, in, FSM_FAULT);
    f->pending_request_id = 0;   /* any late camera result will be ignored */
    f->error_text = why;
    out->stop_motor = true;
    out->tone = FSM_TONE_FAULT;
    out->message = why;
}

static void start_reset(fsm_t *f, const fsm_inputs_t *in, fsm_outputs_t *out)
{
    go(f, in, FSM_RESET_OPENING);
    f->pending_request_id = 0;
    f->error_text = NULL;
    out->message = "reset sequence: opening reset gate";
}

/* ---- guards (shared by event handling and *_enabled flags, so they cannot disagree) ---- */

static fsm_block_t busy_reason(fsm_state_t s)
{
    if (s == FSM_FAULT)           return FSM_BLOCK_FAULT;
    if (s == FSM_HOMING)          return FSM_BLOCK_NOT_HOMED;
    if (in_drop(s))               return FSM_BLOCK_DROP_ACTIVE;
    if (in_reset(s) || s == FSM_VALIDATING) return FSM_BLOCK_BUSY;
    return FSM_BLOCK_NONE;
}

static fsm_block_t column_guard(const fsm_t *f, const fsm_inputs_t *in, int col)
{
    if (in->servo_cal_active) return FSM_BLOCK_BUSY;
    if (!in->drop_servo_ready || !in->reset_servo_ready) return FSM_BLOCK_SERVO_UNCALIBRATED;
    fsm_block_t b = busy_reason(f->state);
    if (b != FSM_BLOCK_NONE)          return b;
    if (in->motion_fault)             return FSM_BLOCK_FAULT;
    if (!in->motion_homed)            return FSM_BLOCK_NOT_HOMED;   /* position lost (e.g. calibration cleared) */
    if (f->state == FSM_MOVING)       return FSM_BLOCK_MOVING;
    if (in_complete(f->state))        return FSM_BLOCK_COLUMN_FULL;
    if (!counters_can_add(&f->counters, col)) return FSM_BLOCK_COLUMN_FULL;
    if (!gates_closed(in))            return FSM_BLOCK_GATE_OPEN;   /* never move with a gate open */
    return FSM_BLOCK_NONE;
}

/* Drop: column chosen, space left, motor stopped, operator-approved alignment at that column,
 * no drop running, no fault, both gates closed. The MD10C position remains an estimate. */
static fsm_block_t drop_guard(const fsm_t *f, const fsm_inputs_t *in)
{
    if (in->servo_cal_active) return FSM_BLOCK_BUSY;
    fsm_block_t b = busy_reason(f->state);
    if (b != FSM_BLOCK_NONE)          return b;
    if (in->motion_fault)             return FSM_BLOCK_FAULT;
    if (!in->drop_servo_ready)         return FSM_BLOCK_SERVO_UNCALIBRATED;
    if (in_complete(f->state))        return FSM_BLOCK_COLUMN_FULL;
    if (!in->motion_homed)            return FSM_BLOCK_NOT_HOMED;
    if (f->selected == 0)             return FSM_BLOCK_NO_COLUMN;
    if (f->state == FSM_MOVING || in->motion_moving) return FSM_BLOCK_MOVING;
    if (in->aligned_column != f->selected)           return FSM_BLOCK_NOT_ALIGNED;
    if (!counters_can_add(&f->counters, f->selected)) return FSM_BLOCK_COLUMN_FULL;
    if (!gates_closed(in))            return FSM_BLOCK_GATE_OPEN;
    return FSM_BLOCK_NONE;
}

/* Confirm only at [3,3,3]: from FULL, or from CAMERA_ERROR as a retry. */
static fsm_block_t confirm_guard(const fsm_t *f, const fsm_inputs_t *in)
{
    if (in->servo_cal_active) return FSM_BLOCK_BUSY;
    fsm_block_t b = busy_reason(f->state);
    if (b != FSM_BLOCK_NONE)          return b;
    if (in->motion_fault)             return FSM_BLOCK_FAULT;
    if (!in->reset_servo_ready)        return FSM_BLOCK_SERVO_UNCALIBRATED;
    if ((f->state == FSM_FULL || f->state == FSM_CAMERA_ERROR) && counters_all_full(&f->counters))
        return FSM_BLOCK_NONE;
    return FSM_BLOCK_NOT_COMPLETE;
}

/* Start Over at [3,3,3] (FULL, WIN, CAMERA_ERROR); see FSM_START_OVER_ONLY_WHEN_FULL.
 * In FAULT it is the acknowledge button: accepted once the latched fault is cleared and both
 * gates report closed. CHECK AGAINST PROJECT 4 PDF, NOT YET PROVIDED. */
static fsm_block_t start_over_guard(const fsm_t *f, const fsm_inputs_t *in)
{
    if (in->servo_cal_active) return FSM_BLOCK_BUSY;
    if (f->state == FSM_FAULT) {
        if (in->motion_fault || !gates_closed(in)) return FSM_BLOCK_FAULT;
        if (!in->reset_servo_ready && counters_total(&f->counters) != 0)
            return FSM_BLOCK_SERVO_UNCALIBRATED;
        return FSM_BLOCK_NONE;
    }
    if (!in->reset_servo_ready) return FSM_BLOCK_SERVO_UNCALIBRATED;
    fsm_block_t b = busy_reason(f->state);
    if (b != FSM_BLOCK_NONE)          return b;
    if (in->motion_fault)             return FSM_BLOCK_FAULT;
    if (in_complete(f->state))        return FSM_BLOCK_NONE;
#if FSM_START_OVER_ONLY_WHEN_FULL
    return FSM_BLOCK_NOT_COMPLETE;
#else
    if (f->state == FSM_MOVING)       return FSM_BLOCK_MOVING;
    return FSM_BLOCK_NONE;
#endif
}

/* ---- progress: time / status driven ---- */

static void handle_validation_result(fsm_t *f, const fsm_inputs_t *in, fsm_outputs_t *out)
{
    if (!in->val_has_result) return;

    if (f->state != FSM_VALIDATING || f->pending_request_id == 0 ||
        in->val_request_id != f->pending_request_id) {
        out->blocked = FSM_BLOCK_STALE_RESULT;
        out->message = "ignored validation result: stale or unknown request id";
        return;
    }

    f->pending_request_id = 0;
    switch (in->val_result) {
    case FSM_VAL_VALID:
        go(f, in, FSM_WIN);
        out->tone = FSM_TONE_WIN;
        out->message = "camera: VALID - You Win";
        break;
    case FSM_VAL_INVALID:
        /* Current game rule (MS2, brief section 8): failure sound + reset sequence.
         * CHECK AGAINST PROJECT 4 PDF, NOT YET PROVIDED. */
        start_reset(f, in, out);
        out->tone = FSM_TONE_LOSE;
        out->message = "camera: INVALID - running reset sequence";
        break;
    default:   /* ERROR, TIMEOUT or garbage: never a win, never an invalid */
        go(f, in, FSM_CAMERA_ERROR);
        f->error_text = "camera ERROR - press Confirm to retry";
        out->tone = FSM_TONE_CAMERA;
        out->message = f->error_text;
        break;
    }
}

static void progress(fsm_t *f, const fsm_inputs_t *in, fsm_outputs_t *out)
{
    switch (f->state) {
    case FSM_HOMING:
        if (in->motion_homed && !in->motion_fault) {
            go(f, in, FSM_IDLE);
            out->message = "position established: ready";
        }
        break;

    case FSM_IDLE:
        if (!in->motion_homed) {               /* motor entered calibration mode / lost its position */
            go(f, in, FSM_HOMING);
            out->message = "position not established (calibration mode or re-homing)";
        }
        break;

    case FSM_MOVING:
        if (!in->motion_moving && in->aligned_column == f->selected) {
            go(f, in, FSM_READY);
            out->message = "sonar-confirmed column alignment";
        } else if (elapsed(f, in) >= FSM_MOVE_TIMEOUT_MS) {
            enter_fault(f, in, out, "FAULT: move timeout (not aligned in time)");
        }
        break;

    case FSM_DROP_OPENING:
        if (in->drop_gate_opened) {
            go(f, in, FSM_DROP_HOLDING);
            out->message = "drop gate open, holding";
        } else if (elapsed(f, in) >= SERVO_MOVE_TIMEOUT_MS) {
            enter_fault(f, in, out, "FAULT: drop gate did not report open");
        }
        break;

    case FSM_DROP_HOLDING:
        if (elapsed(f, in) >= DROP_HOLD_MS) {
            go(f, in, FSM_DROP_CLOSING);
            out->message = "drop hold over, closing drop gate";
        }
        break;

    case FSM_DROP_CLOSING:
        if (in->drop_gate_closed) {
            /* The ONLY place a piece is counted: after a completed cycle. */
            counters_add_piece(&f->counters, f->selected);
            if (counters_all_full(&f->counters)) {
                go(f, in, FSM_FULL);
                out->message = "drop complete: [3,3,3] - press Confirm";
            } else {
                go(f, in, FSM_READY);
                out->message = "drop complete, piece counted";
            }
        } else if (elapsed(f, in) >= SERVO_MOVE_TIMEOUT_MS) {
            enter_fault(f, in, out, "FAULT: drop gate did not report closed");
        }
        break;

    case FSM_VALIDATING:
        if (elapsed(f, in) >= VALIDATION_TIMEOUT_MS) {
            f->pending_request_id = 0;   /* a late answer will be rejected */
            go(f, in, FSM_CAMERA_ERROR);
            f->error_text = "camera timeout - press Confirm to retry";
            out->tone = FSM_TONE_CAMERA;
            out->message = f->error_text;
        }
        break;

    case FSM_RESET_OPENING:
        if (in->reset_gate_opened) {
            go(f, in, FSM_RESET_HOLDING);
            out->message = "reset gate open, holding";
        } else if (elapsed(f, in) >= SERVO_MOVE_TIMEOUT_MS) {
            enter_fault(f, in, out, "FAULT: reset gate did not report open");
        }
        break;

    case FSM_RESET_HOLDING:
        if (elapsed(f, in) >= RESET_HOLD_MS) {
            go(f, in, FSM_RESET_CLOSING);
            out->message = "reset hold over, closing reset gate";
        }
        break;

    case FSM_RESET_CLOSING:
        if (in->reset_gate_closed) {
            counters_reset(&f->counters);
            f->selected = 0;
            go(f, in, in->motion_homed ? FSM_IDLE : FSM_HOMING);
            out->message = "reset complete: counters [0,0,0]";
        } else if (elapsed(f, in) >= SERVO_MOVE_TIMEOUT_MS) {
            enter_fault(f, in, out, "FAULT: reset gate did not report closed");
        }
        break;

    default:
        break;
    }
}

/* ---- button events ---- */

static void refuse(fsm_outputs_t *out, fsm_block_t b, const char *msg)
{
    out->blocked = b;
    out->message = msg;
}

static void on_start_over(fsm_t *f, const fsm_inputs_t *in, fsm_outputs_t *out)
{
    fsm_block_t b = start_over_guard(f, in);
    if (b != FSM_BLOCK_NONE) {
        if (f->state == FSM_FAULT && in->motion_fault) {
            out->request_fault_clear = true;   /* motor task checks safe conditions itself */
            refuse(out, b, "Start Over: fault clear requested, press again when cleared");
            return;
        }
        refuse(out, b, "Start Over refused");
        return;
    }
    if (f->state == FSM_FAULT && !in->reset_servo_ready && counters_total(&f->counters) == 0) {
        f->selected = 0;
        go(f, in, FSM_HOMING);
        out->message = "empty game: fault cleared, calibrate servos before play";
    } else start_reset(f, in, out);
}

static void on_confirm(fsm_t *f, const fsm_inputs_t *in, fsm_outputs_t *out)
{
    fsm_block_t b = confirm_guard(f, in);
    if (b != FSM_BLOCK_NONE) { refuse(out, b, "Confirm refused"); return; }
    uint32_t id = f->next_request_id++;
    if (f->next_request_id == 0) f->next_request_id = 1;
    f->pending_request_id = id;
    f->error_text = NULL;
    out->validation_request_id = id;
    go(f, in, FSM_VALIDATING);
    out->message = "validation requested";
}

static void on_drop(fsm_t *f, const fsm_inputs_t *in, fsm_outputs_t *out)
{
    fsm_block_t b = drop_guard(f, in);
    if (b != FSM_BLOCK_NONE) { refuse(out, b, "Drop refused"); return; }
    go(f, in, FSM_DROP_OPENING);
    out->message = "drop: opening drop gate";
}

static void on_column(fsm_t *f, const fsm_inputs_t *in, fsm_outputs_t *out, int col)
{
    fsm_block_t b = column_guard(f, in, col);
    if (b != FSM_BLOCK_NONE) { refuse(out, b, "column refused"); return; }
    if (f->state == FSM_READY && f->selected == col &&
        !in->motion_moving && in->aligned_column == col) {
        out->message = "already at that column";
        return;
    }
    f->selected = col;
    out->move_to_column = col;
    go(f, in, FSM_MOVING);
    out->message = "moving to column";
}

/* ---- public ---- */

void fsm_init(fsm_t *f, uint32_t now_ms)
{
    f->state = FSM_HOMING;
    f->state_since_ms = now_ms;
    f->selected = 0;
    counters_reset(&f->counters);
    f->next_request_id = 1;
    f->pending_request_id = 0;
    f->error_text = NULL;
}

void fsm_step(fsm_t *f, const fsm_inputs_t *in, fsm_outputs_t *out)
{
    out->move_to_column = 0;
    out->stop_motor = false;
    out->validation_request_id = 0;
    out->tone = FSM_TONE_NONE;
    out->request_fault_clear = false;
    out->blocked = FSM_BLOCK_NONE;
    out->message = NULL;

    /* 1. Safety first: a latched fault wins over everything. */
    if (in->motion_fault && f->state != FSM_FAULT)
        enter_fault(f, in, out, "FAULT: safety fault latched");

    /* 2. The box must not move while a gate is open or about to open. */
    if ((in_drop(f->state) || in_reset(f->state)) && in->motion_moving)
        enter_fault(f, in, out, "FAULT: box moved during a gate cycle");

    /* 3. Camera result, then time/status driven progress. */
    handle_validation_result(f, in, out);
    progress(f, in, out);

    /* 4. Buttons, fixed order (two at once is deterministic). */
    if (in->start_over_pressed) on_start_over(f, in, out);
    if (in->confirm_pressed)    on_confirm(f, in, out);
    if (in->drop_pressed)       on_drop(f, in, out);
    for (int c = 1; c <= COUNTERS_NUM_COLUMNS; c++)
        if (in->col_pressed[c - 1]) on_column(f, in, out, c);

    /* 5. Levels. Gate positions are derived from the state only. */
    out->drop_gate_open  = f->state == FSM_DROP_OPENING  || f->state == FSM_DROP_HOLDING;
    out->reset_gate_open = f->state == FSM_RESET_OPENING || f->state == FSM_RESET_HOLDING;
    /* Motion only with an established position: the motor task reported HOMED and has not lost it since
     * (calibration cleared / calibration mode / fault clear all drop it). Stateflow contract point c. */
    out->motion_allowed  = in->motion_homed &&
                           in->drop_servo_ready && in->reset_servo_ready &&
                           !in->servo_cal_active &&
                           (f->state == FSM_IDLE || f->state == FSM_MOVING || f->state == FSM_READY);
    for (int c = 1; c <= COUNTERS_NUM_COLUMNS; c++) {
        out->col_enabled[c - 1] = column_guard(f, in, c) == FSM_BLOCK_NONE;
        out->counts[c - 1] = counters_get(&f->counters, c);
    }
    out->drop_enabled       = drop_guard(f, in) == FSM_BLOCK_NONE;
    out->confirm_enabled    = confirm_guard(f, in) == FSM_BLOCK_NONE;
    out->start_over_enabled = start_over_guard(f, in) == FSM_BLOCK_NONE;
    out->total              = counters_total(&f->counters);
    out->state              = f->state;
    out->selected_column    = f->selected;
    out->pending_request_id = f->pending_request_id;
    out->error_text         = (f->state == FSM_FAULT || f->state == FSM_CAMERA_ERROR)
                              ? f->error_text : NULL;
}

const char *fsm_state_name(fsm_state_t s)
{
    static const char *const k[FSM_STATE_COUNT] = {
        "IDLE", "MOVING", "READY", "DROP_OPENING", "DROP_HOLDING", "DROP_CLOSING",
        "FULL", "VALIDATING", "WIN", "CAMERA_ERROR",
        "RESET_OPENING", "RESET_HOLDING", "RESET_CLOSING", "FAULT", "HOMING"
    };
    return ((unsigned)s < FSM_STATE_COUNT) ? k[s] : "?";
}

const char *fsm_block_name(fsm_block_t b)
{
    static const char *const k[FSM_BLOCK_COUNT] = {
        "NONE", "NO_COLUMN", "COLUMN_FULL", "MOVING", "NOT_ALIGNED",
        "DROP_ACTIVE", "BUSY", "FAULT", "NOT_COMPLETE", "STALE_RESULT",
        "NOT_HOMED", "GATE_OPEN", "SERVO_UNCALIBRATED"
    };
    return ((unsigned)b < FSM_BLOCK_COUNT) ? k[b] : "?";
}
