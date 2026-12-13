/* Host unit test of drivers/fsm.c (Phase B7). Inputs are set by hand here;
 * no motion module at all (see test_fsm_mock.c for the MOCK integration).
 * Transition ids T1..T26 match docs/FSM.md.
 * MS3 port: run with ctest (tests/host/CMakeLists.txt) */
#include <stdio.h>
#include <string.h>
#include "fsm.h"
#include "tuning.h"

static int fails = 0, passes = 0;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s  (line %d)\n", msg, __LINE__); fails++; } \
                           else { passes++; if (verbose) printf("ok:   %s\n", msg); } } while (0)
static int verbose = 0;

typedef struct { fsm_t f; fsm_inputs_t in; fsm_outputs_t out; } H;

static void clear_events(fsm_inputs_t *in)
{
    memset(in->col_pressed, 0, sizeof in->col_pressed);
    in->drop_pressed = in->confirm_pressed = in->start_over_pressed = false;
    in->val_has_result = false;
}

/* ---- enable-flag consistency: every *_enabled flag must match what a press does ---- */
static int consistency_errors = 0;
static bool press_accepted(const H *h, int which)   /* 0..2 col, 3 drop, 4 confirm, 5 start */
{
    H c = *h;
    clear_events(&c.in);
    if (which < 3) c.in.col_pressed[which] = true;
    else if (which == 3) c.in.drop_pressed = true;
    else if (which == 4) c.in.confirm_pressed = true;
    else c.in.start_over_pressed = true;
    fsm_step(&c.f, &c.in, &c.out);
    return c.out.blocked == FSM_BLOCK_NONE;
}
static void check_consistency(const H *h)
{
    bool en[6] = { h->out.col_enabled[0], h->out.col_enabled[1], h->out.col_enabled[2],
                   h->out.drop_enabled, h->out.confirm_enabled, h->out.start_over_enabled };
    for (int i = 0; i < 6; i++)
        if (en[i] != press_accepted(h, i)) {
            consistency_errors++;
            printf("  consistency mismatch in %s, button %d\n", fsm_state_name(h->f.state), i);
        }
    /* gate levels and motion_allowed must also be safe in every state */
    if (h->out.drop_gate_open && h->out.reset_gate_open) consistency_errors++;
    if ((h->out.drop_gate_open || h->out.reset_gate_open) && h->out.motion_allowed) consistency_errors++;
}

static void step(H *h)
{
    fsm_step(&h->f, &h->in, &h->out);
    clear_events(&h->in);
    check_consistency(h);
}
static void advance(H *h, uint32_t ms) { h->in.now_ms += ms; step(h); }
static void press_col(H *h, int c)     { h->in.col_pressed[c - 1] = true; step(h); }
static void press_drop(H *h)           { h->in.drop_pressed = true; step(h); }
static void press_confirm(H *h)        { h->in.confirm_pressed = true; step(h); }
static void press_start(H *h)          { h->in.start_over_pressed = true; step(h); }
static void result(H *h, uint32_t id, fsm_validation_t r)
{
    h->in.val_has_result = true; h->in.val_request_id = id; h->in.val_result = r; step(h);
}
static void set_drop_gate(H *h, bool open)  { h->in.drop_gate_opened = open;  h->in.drop_gate_closed = !open; }
static void set_reset_gate(H *h, bool open) { h->in.reset_gate_opened = open; h->in.reset_gate_closed = !open; }

static void h_init(H *h, uint32_t t0)
{
    memset(h, 0, sizeof *h);
    h->in.now_ms = t0;
    h->in.drop_gate_closed = h->in.reset_gate_closed = true;
    h->in.drop_servo_ready = h->in.reset_servo_ready = true;
    h->in.motion_homed = true;   /* MS3: boot state is HOMING; homed -> IDLE on first step */
    fsm_init(&h->f, t0);
    step(h);
}

/* Move to column c and arrive (motor runs one step, then stops aligned). */
static void go_to(H *h, int c)
{
    press_col(h, c);
    h->in.motion_moving = true; h->in.aligned_column = 0; advance(h, 10);
    h->in.motion_moving = false; h->in.aligned_column = c; advance(h, 10);
}

/* One complete, normal drop cycle at the current column. */
static void drop_cycle(H *h)
{
    press_drop(h);
    set_drop_gate(h, true);  advance(h, 300);          /* -> HOLDING */
    advance(h, DROP_HOLD_MS);                          /* -> CLOSING */
    set_drop_gate(h, false); advance(h, 300);          /* -> READY / FULL */
}

static void fill_all(H *h)
{
    for (int c = 1; c <= 3; c++) { go_to(h, c); for (int i = 0; i < 3; i++) drop_cycle(h); }
}

static void reset_cycle(H *h)   /* from RESET_OPENING to IDLE */
{
    set_reset_gate(h, true);  advance(h, 300);
    advance(h, RESET_HOLD_MS);
    set_reset_gate(h, false); advance(h, 300);
}

/* Drive a fresh harness into state s (for "from every state" tests). */
static bool reach(H *h, fsm_state_t s)
{
    h_init(h, 1000);
    switch (s) {
    case FSM_IDLE: break;
    case FSM_MOVING: press_col(h, 1); h->in.motion_moving = true; advance(h, 10); break;
    case FSM_READY: go_to(h, 1); break;
    case FSM_DROP_OPENING: go_to(h, 1); press_drop(h); break;
    case FSM_DROP_HOLDING: go_to(h, 1); press_drop(h); set_drop_gate(h, true); advance(h, 300); break;
    case FSM_DROP_CLOSING: go_to(h, 1); press_drop(h); set_drop_gate(h, true); advance(h, 300);
                           advance(h, DROP_HOLD_MS); break;
    case FSM_FULL: fill_all(h); break;
    case FSM_VALIDATING: fill_all(h); press_confirm(h); break;
    case FSM_WIN: fill_all(h); press_confirm(h); result(h, h->f.pending_request_id, FSM_VAL_VALID); break;
    case FSM_CAMERA_ERROR: fill_all(h); press_confirm(h); result(h, h->f.pending_request_id, FSM_VAL_ERROR); break;
    case FSM_RESET_OPENING: fill_all(h); press_confirm(h); result(h, h->f.pending_request_id, FSM_VAL_INVALID); break;
    case FSM_RESET_HOLDING: reach(h, FSM_RESET_OPENING); set_reset_gate(h, true); advance(h, 300); break;
    case FSM_RESET_CLOSING: reach(h, FSM_RESET_HOLDING); advance(h, RESET_HOLD_MS); break;
    case FSM_FAULT: go_to(h, 1); h->in.motion_fault = true; advance(h, 10); break;
    case FSM_HOMING: memset(h, 0, sizeof *h); h->in.now_ms = 1000;   /* MS3: boot without position */
                     h->in.drop_gate_closed = h->in.reset_gate_closed = true;
                     fsm_init(&h->f, 1000); step(h); break;
    default: return false;
    }
    return h->f.state == s;
}

int main(int argc, char **argv)
{
    verbose = (argc > 1 && strcmp(argv[1], "-v") == 0);
    H h;

    /* ---------- boot ---------- */
    h_init(&h, 1000);
    CHECK(h.out.state == FSM_IDLE && h.out.total == 0, "boot: IDLE, counters [0,0,0]");
    CHECK(!h.out.drop_gate_open && !h.out.reset_gate_open, "boot: both gates closed");
    CHECK(h.out.col_enabled[0] && h.out.col_enabled[1] && h.out.col_enabled[2], "boot: columns enabled");
    CHECK(!h.out.drop_enabled && !h.out.confirm_enabled, "boot: Drop + Confirm disabled");
#if FSM_START_OVER_ONLY_WHEN_FULL
    CHECK(!h.out.start_over_enabled, "boot: Start Over disabled (only at [3,3,3])");
#else
    CHECK(h.out.start_over_enabled, "boot: Start Over enabled (option = anytime)");
#endif

    /* ---------- Drop with no column ---------- */
    h.in.aligned_column = 1;   /* even if the box happens to be at column 1 */
    press_drop(&h);
    CHECK(h.out.blocked == FSM_BLOCK_NO_COLUMN && h.out.state == FSM_IDLE, "Drop with no column selected -> refused");
    h.in.aligned_column = 0;

    /* ---------- T1, movement rules ---------- */
    press_col(&h, 1);
    CHECK(h.out.state == FSM_MOVING && h.out.move_to_column == 1 && h.out.selected_column == 1,
          "T1 IDLE -column 1-> MOVING, move command issued");
    h.in.motion_moving = true; advance(&h, 10);
    CHECK(h.out.move_to_column == 0, "move command is one-shot");
    press_col(&h, 2);
    CHECK(h.out.blocked == FSM_BLOCK_MOVING && h.out.move_to_column == 0 && h.out.selected_column == 1,
          "column press while moving -> refused, no re-target");
    press_drop(&h);
    CHECK(h.out.blocked == FSM_BLOCK_MOVING, "Drop while moving -> refused");
    h.in.motion_moving = false; h.in.aligned_column = 2; advance(&h, 10);
    CHECK(h.out.state == FSM_MOVING, "stopped at WRONG column -> stays MOVING");
    press_drop(&h);
    CHECK(h.out.blocked == FSM_BLOCK_MOVING, "Drop while not yet READY -> refused");

    /* ---------- T3 ---------- */
    h.in.aligned_column = 1; advance(&h, 10);
    CHECK(h.out.state == FSM_READY && h.out.drop_enabled, "T3 MOVING -aligned at selected-> READY, Drop enabled");

    /* ---------- Drop guards in READY ---------- */
    h.in.motion_moving = true;  press_drop(&h);
    CHECK(h.out.blocked == FSM_BLOCK_MOVING && h.out.state == FSM_READY, "READY but motor moving -> Drop refused");
    h.in.motion_moving = false; h.in.aligned_column = 0; press_drop(&h);
    CHECK(h.out.blocked == FSM_BLOCK_NOT_ALIGNED, "READY but alignment lost -> Drop refused");
    h.in.aligned_column = 3; press_drop(&h);
    CHECK(h.out.blocked == FSM_BLOCK_NOT_ALIGNED, "READY but aligned at another column -> Drop refused");
    h.in.aligned_column = 1;
    press_col(&h, 1);
    CHECK(h.out.state == FSM_READY && h.out.move_to_column == 0 && h.out.blocked == FSM_BLOCK_NONE,
          "same column while already aligned -> no move, no error");

    /* ---------- T5..T9, counter only after full cycle ---------- */
    press_drop(&h);
    CHECK(h.out.state == FSM_DROP_OPENING && h.out.drop_gate_open && !h.out.motion_allowed,
          "T5 READY -Drop-> DROP_OPENING, gate open, motion not allowed");
    CHECK(h.out.counts[0] == 0, "counter NOT incremented when gate opens");
    for (int i = 0; i < 10; i++) press_drop(&h);   /* held / repeated Drop events */
    CHECK(h.out.blocked == FSM_BLOCK_DROP_ACTIVE && h.out.state == FSM_DROP_OPENING,
          "repeated Drop during cycle -> refused (DROP_ACTIVE)");
    press_col(&h, 2);
    CHECK(h.out.blocked == FSM_BLOCK_DROP_ACTIVE && h.out.move_to_column == 0, "column during drop -> no movement");
    press_confirm(&h);
    CHECK(h.out.blocked == FSM_BLOCK_DROP_ACTIVE, "Confirm during drop -> refused");
    press_start(&h);
    CHECK(h.out.blocked == FSM_BLOCK_DROP_ACTIVE, "Start Over during drop -> refused");
    set_drop_gate(&h, true); advance(&h, 300);
    CHECK(h.out.state == FSM_DROP_HOLDING && h.out.drop_gate_open, "T6 DROP_OPENING -gate opened-> DROP_HOLDING");
    uint32_t hold_start = h.in.now_ms;
    h.in.now_ms = hold_start + DROP_HOLD_MS - 1; press_drop(&h);
    CHECK(h.out.state == FSM_DROP_HOLDING && h.out.drop_gate_open, "gate still open at DROP_HOLD_MS - 1");
    h.in.now_ms = hold_start + DROP_HOLD_MS; step(&h);
    CHECK(h.out.state == FSM_DROP_CLOSING && !h.out.drop_gate_open, "T8 DROP_HOLDING -5000 ms-> DROP_CLOSING");
    CHECK(h.out.counts[0] == 0, "counter NOT incremented while gate closing");
    advance(&h, 100);
    CHECK(h.out.state == FSM_DROP_CLOSING, "waits for gate to report closed");
    set_drop_gate(&h, false); advance(&h, 100);
    CHECK(h.out.state == FSM_READY && h.out.counts[0] == 1 && h.out.total == 1,
          "T9 DROP_CLOSING -closed-> READY, column 1 = 1 (exactly one, despite 10 repeated Drops)");

    /* ---------- full column ---------- */
    drop_cycle(&h); drop_cycle(&h);
    CHECK(h.out.counts[0] == 3 && h.out.state == FSM_READY, "column 1 reaches 3");
    press_drop(&h);
    CHECK(h.out.blocked == FSM_BLOCK_COLUMN_FULL && h.out.state == FSM_READY, "4th Drop on full column -> refused");
    CHECK(!h.out.col_enabled[0] && h.out.col_enabled[1] && h.out.col_enabled[2], "full column 1 disabled, 2 and 3 enabled");
    h.in.aligned_column = 0;
    press_col(&h, 1);
    CHECK(h.out.blocked == FSM_BLOCK_COLUMN_FULL && h.out.move_to_column == 0, "full column cannot be selected");
    h.in.aligned_column = 1;
    press_confirm(&h);
    CHECK(h.out.blocked == FSM_BLOCK_NOT_COMPLETE, "Confirm before [3,3,3] -> refused");
#if FSM_START_OVER_ONLY_WHEN_FULL
    press_start(&h);
    CHECK(h.out.blocked == FSM_BLOCK_NOT_COMPLETE && h.out.state == FSM_READY, "Start Over before [3,3,3] -> refused");
#endif

    /* ---------- T2, T10 ---------- */
    press_col(&h, 2);
    CHECK(h.out.state == FSM_MOVING && h.out.move_to_column == 2, "T2 READY -other column-> MOVING");
    h.in.motion_moving = false; h.in.aligned_column = 2; advance(&h, 10);
    for (int i = 0; i < 3; i++) drop_cycle(&h);
    go_to(&h, 3); drop_cycle(&h); drop_cycle(&h);
    CHECK(h.out.total == 8 && h.out.state == FSM_READY && !h.out.confirm_enabled, "[3,3,2]: READY, Confirm disabled");
    drop_cycle(&h);
    CHECK(h.out.state == FSM_FULL && h.out.total == 9, "T10 DROP_CLOSING -closed, now [3,3,3]-> FULL");
    CHECK(h.out.confirm_enabled && h.out.start_over_enabled && !h.out.drop_enabled &&
          !h.out.col_enabled[0] && !h.out.col_enabled[1] && !h.out.col_enabled[2],
          "FULL: only Confirm and Start Over enabled");

    /* ---------- T12, T13, request ids ---------- */
    press_confirm(&h);
    uint32_t id1 = h.out.validation_request_id;
    CHECK(h.out.state == FSM_VALIDATING && id1 != 0 && h.out.pending_request_id == id1,
          "T12 FULL -Confirm-> VALIDATING, request id sent");
    press_confirm(&h);
    CHECK(h.out.blocked == FSM_BLOCK_BUSY && h.out.validation_request_id == 0, "repeated Confirm -> refused, no 2nd request");
    press_start(&h);
    CHECK(h.out.blocked == FSM_BLOCK_BUSY, "Start Over while validating -> refused");
    result(&h, id1 + 99, FSM_VAL_VALID);
    CHECK(h.out.blocked == FSM_BLOCK_STALE_RESULT && h.out.state == FSM_VALIDATING, "result with unknown id -> ignored");
    result(&h, 0, FSM_VAL_VALID);
    CHECK(h.out.blocked == FSM_BLOCK_STALE_RESULT && h.out.state == FSM_VALIDATING, "result with id 0 -> ignored");
    result(&h, id1, FSM_VAL_VALID);
    CHECK(h.out.state == FSM_WIN && (h.out.tone == FSM_TONE_WIN), "T13 VALIDATING -VALID(id)-> WIN, buzzer");
    advance(&h, 10);
    CHECK(!(h.out.tone == FSM_TONE_WIN), "buzzer command is one-shot");
    result(&h, id1, FSM_VAL_INVALID);
    CHECK(h.out.blocked == FSM_BLOCK_STALE_RESULT && h.out.state == FSM_WIN, "repeated id after WIN -> ignored");
    press_confirm(&h);
    CHECK(h.out.blocked == FSM_BLOCK_NOT_COMPLETE && h.out.state == FSM_WIN, "Confirm in WIN -> refused");

    /* ---------- T18 from WIN, T19, T21, T22 ---------- */
    press_start(&h);
    CHECK(h.out.state == FSM_RESET_OPENING && h.out.reset_gate_open && !h.out.drop_gate_open,
          "T18 WIN -Start Over-> RESET_OPENING, reset gate open");
    set_reset_gate(&h, true); advance(&h, 300);
    CHECK(h.out.state == FSM_RESET_HOLDING, "T19 RESET_OPENING -opened-> RESET_HOLDING");
    uint32_t r0 = h.in.now_ms;
    h.in.now_ms = r0 + RESET_HOLD_MS - 1; step(&h);
    CHECK(h.out.state == FSM_RESET_HOLDING && h.out.reset_gate_open, "reset gate still open at RESET_HOLD_MS - 1");
    h.in.now_ms = r0 + RESET_HOLD_MS; step(&h);
    CHECK(h.out.state == FSM_RESET_CLOSING && !h.out.reset_gate_open, "T21 RESET_HOLDING -hold time-> RESET_CLOSING");
    CHECK(h.out.total == 9, "counters unchanged until reset gate reports closed");
    set_reset_gate(&h, false); advance(&h, 300);
    CHECK(h.out.state == FSM_IDLE && h.out.total == 0 && h.out.selected_column == 0,
          "T22 RESET_CLOSING -closed-> IDLE, counters [0,0,0]");

    /* ---------- T14 INVALID ---------- */
    h_init(&h, 1000); fill_all(&h); press_confirm(&h);
    result(&h, h.out.pending_request_id, FSM_VAL_INVALID);
    CHECK(h.out.state == FSM_RESET_OPENING && !(h.out.tone == FSM_TONE_WIN) && h.out.reset_gate_open,
          "T14 VALIDATING -INVALID-> RESET_OPENING (no buzzer)");
    reset_cycle(&h);
    CHECK(h.out.state == FSM_IDLE && h.out.total == 0, "INVALID -> after reset sequence counters [0,0,0]");

    /* ---------- T15, T17, ERROR handling ---------- */
    h_init(&h, 1000); fill_all(&h); press_confirm(&h);
    uint32_t e1 = h.out.validation_request_id;
    result(&h, e1, FSM_VAL_ERROR);
    CHECK(h.out.state == FSM_CAMERA_ERROR && h.out.error_text != NULL, "T15 VALIDATING -ERROR-> CAMERA_ERROR, error text");
    CHECK(!(h.out.tone == FSM_TONE_WIN) && !h.out.reset_gate_open && h.out.total == 9,
          "ERROR is NOT success and NOT invalid: no buzzer, no reset, counters kept");
    CHECK(h.out.confirm_enabled && h.out.start_over_enabled, "CAMERA_ERROR: Confirm (retry) and Start Over enabled");
    result(&h, e1, FSM_VAL_VALID);
    CHECK(h.out.blocked == FSM_BLOCK_STALE_RESULT && h.out.state == FSM_CAMERA_ERROR, "late VALID for errored id -> ignored");
    press_confirm(&h);
    uint32_t e2 = h.out.validation_request_id;
    CHECK(h.out.state == FSM_VALIDATING && e2 != 0 && e2 != e1, "T17 CAMERA_ERROR -Confirm-> VALIDATING with NEW id");
    result(&h, e1, FSM_VAL_VALID);
    CHECK(h.out.blocked == FSM_BLOCK_STALE_RESULT && h.out.state == FSM_VALIDATING, "old id during retry -> ignored");
    result(&h, e2, FSM_VAL_VALID);
    CHECK(h.out.state == FSM_WIN, "retry id VALID -> WIN");
    h_init(&h, 1000); fill_all(&h); press_confirm(&h);
    result(&h, h.out.pending_request_id, (fsm_validation_t)42);
    CHECK(h.out.state == FSM_CAMERA_ERROR, "garbage result value -> treated as ERROR");

    /* ---------- T16 timeout, T18 from CAMERA_ERROR and FULL ---------- */
    h_init(&h, 1000); fill_all(&h); press_confirm(&h);
    uint32_t t1 = h.out.validation_request_id, v0 = h.in.now_ms;
    h.in.now_ms = v0 + VALIDATION_TIMEOUT_MS - 1; step(&h);
    CHECK(h.out.state == FSM_VALIDATING, "still validating at timeout - 1");
    h.in.now_ms = v0 + VALIDATION_TIMEOUT_MS; step(&h);
    CHECK(h.out.state == FSM_CAMERA_ERROR && h.out.pending_request_id == 0, "T16 VALIDATING -timeout-> CAMERA_ERROR");
    result(&h, t1, FSM_VAL_VALID);
    CHECK(h.out.blocked == FSM_BLOCK_STALE_RESULT && h.out.state == FSM_CAMERA_ERROR, "answer after timeout -> ignored");
    press_start(&h);
    CHECK(h.out.state == FSM_RESET_OPENING, "T18 CAMERA_ERROR -Start Over-> RESET_OPENING");
    reach(&h, FSM_FULL); press_start(&h);
    CHECK(h.out.state == FSM_RESET_OPENING, "T18 FULL -Start Over-> RESET_OPENING");

    /* ---------- T24: motion fault from every other state ---------- */
    int t24_ok = 0, t24_tried = 0;
    for (int s = 0; s < FSM_STATE_COUNT; s++) {
        if (s == FSM_FAULT) continue;
        t24_tried++;
        if (!reach(&h, (fsm_state_t)s)) { printf("  could not reach %s\n", fsm_state_name((fsm_state_t)s)); continue; }
        uint8_t before = h.out.total;
        h.in.motion_fault = true; advance(&h, 10);
        if (h.out.state == FSM_FAULT && h.out.stop_motor && !h.out.drop_gate_open &&
            !h.out.reset_gate_open && h.out.error_text && h.out.total == before &&
            !h.out.drop_enabled && !h.out.confirm_enabled && !h.out.start_over_enabled &&
            !h.out.col_enabled[0] && !h.out.col_enabled[1] && !h.out.col_enabled[2])
            t24_ok++;
        else printf("  T24 failed from %s\n", fsm_state_name((fsm_state_t)s));
    }
    CHECK(t24_ok == t24_tried, "T24 every state -motion fault-> FAULT: motor stop, gates closed, all buttons off, counters kept");

    /* ---------- fault during a drop does not count the piece ---------- */
    reach(&h, FSM_DROP_HOLDING);
    h.in.motion_fault = true; advance(&h, 10);
    CHECK(h.out.state == FSM_FAULT && h.out.counts[0] == 0 && !h.out.drop_gate_open,
          "fault mid-drop: gate commanded closed, piece NOT counted");

    /* ---------- T26 recovery ---------- */
    press_start(&h);
    CHECK(h.out.blocked == FSM_BLOCK_FAULT && h.out.state == FSM_FAULT, "Start Over while fault still present -> refused");
    h.in.motion_fault = false; set_drop_gate(&h, true); press_start(&h);
    CHECK(h.out.blocked == FSM_BLOCK_FAULT, "Start Over while drop gate not closed -> refused");
    set_drop_gate(&h, false); advance(&h, 10);
    CHECK(h.out.start_over_enabled && !h.out.confirm_enabled && !h.out.drop_enabled, "FAULT cleared: only Start Over enabled");
    press_start(&h);
    CHECK(h.out.state == FSM_RESET_OPENING && h.out.error_text == NULL, "T26 FAULT -Start Over-> RESET_OPENING");
    reset_cycle(&h);
    CHECK(h.out.state == FSM_IDLE && h.out.total == 0, "after fault recovery: IDLE [0,0,0]");

    /* ---------- fault during VALIDATING cancels the request ---------- */
    reach(&h, FSM_VALIDATING);
    uint32_t fv = h.out.pending_request_id;
    h.in.motion_fault = true; advance(&h, 10);
    CHECK(h.out.pending_request_id == 0, "fault cancels pending validation");
    result(&h, fv, FSM_VAL_VALID);
    CHECK(h.out.blocked == FSM_BLOCK_STALE_RESULT && h.out.state == FSM_FAULT, "result arriving after fault -> ignored");

    /* ---------- T25: box moves during a gate cycle ---------- */
    fsm_state_t gate_states[] = { FSM_DROP_OPENING, FSM_DROP_HOLDING, FSM_DROP_CLOSING,
                                  FSM_RESET_OPENING, FSM_RESET_HOLDING, FSM_RESET_CLOSING };
    int t25_ok = 0;
    for (int i = 0; i < 6; i++) {
        reach(&h, gate_states[i]);
        h.in.motion_moving = true; advance(&h, 10);
        if (h.out.state == FSM_FAULT && h.out.stop_motor) t25_ok++;
        else printf("  T25 failed from %s\n", fsm_state_name(gate_states[i]));
    }
    CHECK(t25_ok == 6, "T25 every gate state -box moving-> FAULT");

    /* ---------- T4, T7, T11, T20, T23 timeouts ---------- */
    reach(&h, FSM_MOVING);
    h.in.now_ms += FSM_MOVE_TIMEOUT_MS - 20; step(&h);
    CHECK(h.out.state == FSM_MOVING, "still moving just before move timeout");
    advance(&h, 20);
    CHECK(h.out.state == FSM_FAULT && h.out.stop_motor, "T4 MOVING -timeout-> FAULT");

    reach(&h, FSM_DROP_OPENING);   /* gate never reports opened */
    advance(&h, SERVO_MOVE_TIMEOUT_MS);
    CHECK(h.out.state == FSM_FAULT && !h.out.drop_gate_open && h.out.counts[0] == 0, "T7 DROP_OPENING -timeout-> FAULT");
    reach(&h, FSM_DROP_CLOSING);   /* gate stays "opened" */
    advance(&h, SERVO_MOVE_TIMEOUT_MS);
    CHECK(h.out.state == FSM_FAULT && h.out.counts[0] == 0, "T11 DROP_CLOSING -timeout-> FAULT, not counted");
    reach(&h, FSM_RESET_OPENING);
    advance(&h, SERVO_MOVE_TIMEOUT_MS);
    CHECK(h.out.state == FSM_FAULT, "T20 RESET_OPENING -timeout-> FAULT");
    reach(&h, FSM_RESET_CLOSING);
    advance(&h, SERVO_MOVE_TIMEOUT_MS);
    CHECK(h.out.state == FSM_FAULT && h.out.total == 9, "T23 RESET_CLOSING -timeout-> FAULT, counters kept");

    /* ---------- two buttons in the same loop ---------- */
    reach(&h, FSM_READY);
    h.in.drop_pressed = true; h.in.col_pressed[1] = true; step(&h);
    CHECK(h.out.state == FSM_DROP_OPENING && h.out.move_to_column == 0 && h.out.blocked == FSM_BLOCK_DROP_ACTIVE,
          "Drop + Column 2 together: drop starts, column refused, no movement");

    /* ---------- 32-bit millisecond counter wrap (after ~49.7 days) ---------- */
    h_init(&h, 0xFFFFFF00u);
    go_to(&h, 1); press_drop(&h); set_drop_gate(&h, true); advance(&h, 10);
    uint32_t w0 = h.in.now_ms;
    h.in.now_ms = w0 + DROP_HOLD_MS - 1; step(&h);
    CHECK(h.out.state == FSM_DROP_HOLDING && h.in.now_ms < w0, "hold across ms wrap: still holding");
    h.in.now_ms = w0 + DROP_HOLD_MS; step(&h);
    CHECK(h.out.state == FSM_DROP_CLOSING, "hold across ms wrap: closes on time");

    /* ---------- names ---------- */
    CHECK(strcmp(fsm_state_name(FSM_FAULT), "FAULT") == 0 && strcmp(fsm_state_name((fsm_state_t)99), "?") == 0,
          "state names");

    CHECK(consistency_errors == 0, "enable flags match actual button behaviour in every step tested");

    printf("\n%d checks passed, %d failed -> %s\n", passes, fails, fails ? "TEST FAILED" : "ALL TESTS PASSED");
    return fails ? 1 : 0;
}
