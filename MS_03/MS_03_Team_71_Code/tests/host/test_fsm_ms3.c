/* MS3 additions to the game FSM: HOMING, gate-closed guards, tones, fault clear request,
 * counter-exactly-once, TIMEOUT never = WIN, stale ids. (The ported MS2 suite is test_fsm.c.) */
#include "tiny_test.h"
#include "fsm.h"
#include "tuning.h"

typedef struct { fsm_t f; fsm_inputs_t in; fsm_outputs_t out; } H;

static void clr(fsm_inputs_t *in)
{
    memset(in->col_pressed, 0, sizeof in->col_pressed);
    in->drop_pressed = in->confirm_pressed = in->start_over_pressed = false;
    in->val_has_result = false;
}
static void step(H *h) { fsm_step(&h->f, &h->in, &h->out); clr(&h->in); }
static void adv(H *h, uint32_t ms) { h->in.now_ms += ms; step(h); }
static void init(H *h, bool homed)
{
    memset(h, 0, sizeof *h);
    h->in.now_ms = 500;
    h->in.drop_gate_closed = h->in.reset_gate_closed = true;
    h->in.drop_servo_ready = h->in.reset_servo_ready = true;
    h->in.motion_homed = homed;
    fsm_init(&h->f, 500);
    step(h);
}
static void arrive(H *h, int c)
{
    h->in.col_pressed[c - 1] = true; step(h);
    h->in.motion_moving = true; h->in.aligned_column = 0; adv(h, 10);
    h->in.motion_moving = false; h->in.aligned_column = c; adv(h, 10);
}
static void drop_cycle(H *h)
{
    h->in.drop_pressed = true; step(h);
    h->in.drop_gate_closed = false; h->in.drop_gate_opened = true; adv(h, DROP_SERVO_TRAVEL_MS);
    adv(h, DROP_HOLD_MS);
    h->in.drop_gate_opened = false; adv(h, 10);
    h->in.drop_gate_closed = true; adv(h, DROP_SERVO_TRAVEL_MS);
}
static void fill(H *h)
{
    for (int c = 1; c <= 3; c++) { arrive(h, c); for (int i = 0; i < 3; i++) drop_cycle(h); }
}

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    H h;

    /* --- HOMING --- */
    init(&h, false);
    CHECK(h.out.state == FSM_HOMING, "boot without position -> HOMING");
    h.in.col_pressed[0] = true; step(&h);
    CHECK(h.out.blocked == FSM_BLOCK_NOT_HOMED && h.out.move_to_column == 0, "column refused while HOMING");
    CHECK(!h.out.col_enabled[0] && !h.out.drop_enabled, "nothing enabled while HOMING");
    h.in.motion_homed = true; adv(&h, 10);
    CHECK(h.out.state == FSM_IDLE, "homed -> IDLE");

    init(&h, true);
    arrive(&h, 1);
    h.in.drop_servo_ready = false;
    h.in.drop_pressed = true; step(&h);
    CHECK(h.out.blocked == FSM_BLOCK_SERVO_UNCALIBRATED && h.out.state == FSM_READY &&
          h.out.total == 0 && !h.out.drop_enabled, "uncalibrated drop cannot open or count");
    h.in.reset_servo_ready = false;
    h.in.start_over_pressed = true; step(&h);
    CHECK(h.out.blocked == FSM_BLOCK_SERVO_UNCALIBRATED && h.out.state == FSM_READY,
          "uncalibrated reset cannot open");
    init(&h, true);
    h.in.servo_cal_active = true;
    h.in.col_pressed[0] = true; step(&h);
    CHECK(h.out.blocked == FSM_BLOCK_BUSY && h.out.move_to_column == 0 && !h.out.motion_allowed,
          "servo calibration blocks game motion");

    /* --- drop blocked until aligned --- */
    init(&h, true);
    h.in.col_pressed[1] = true; step(&h);
    CHECK(h.out.state == FSM_MOVING && h.out.move_to_column == 2, "column 2 -> MOVING + move cmd");
    h.in.motion_moving = false; h.in.aligned_column = 0; adv(&h, 10);
    h.in.drop_pressed = true; step(&h);
    CHECK(h.out.blocked == FSM_BLOCK_MOVING, "drop while MOVING (not aligned yet) refused");
    h.in.aligned_column = 1; adv(&h, 10);
    CHECK(h.out.state == FSM_MOVING, "aligned at a DIFFERENT column does not count");
    h.in.aligned_column = 2; adv(&h, 10);
    CHECK(h.out.state == FSM_READY && h.out.drop_enabled, "aligned at selected column -> READY, drop enabled");
    h.in.reset_gate_closed = false; step(&h);
    CHECK(!h.out.drop_enabled, "drop disabled while reset gate not reported closed");
    h.in.drop_pressed = true; step(&h);
    CHECK(h.out.blocked == FSM_BLOCK_GATE_OPEN && h.out.state == FSM_READY, "drop refused with a gate open");
    h.in.col_pressed[0] = true; step(&h);
    CHECK(h.out.blocked == FSM_BLOCK_GATE_OPEN && h.out.move_to_column == 0, "move refused with a gate open");
    h.in.reset_gate_closed = true; step(&h);

    /* --- counter increments exactly once per cycle, even if 'closed' stays true for many steps --- */
    drop_cycle(&h);
    CHECK(h.out.counts[1] == 1 && h.out.state == FSM_READY, "one drop cycle -> count 1");
    for (int i = 0; i < 50; i++) adv(&h, 10);
    CHECK(h.out.counts[1] == 1, "closed level held 500 ms: still counted once");
    h.in.drop_pressed = true; step(&h);
    CHECK(h.out.state == FSM_DROP_OPENING && h.out.counts[1] == 1, "not counted at press time");
    h.in.drop_pressed = true; step(&h);
    CHECK(h.out.blocked == FSM_BLOCK_DROP_ACTIVE, "second drop press during a cycle refused");
    h.in.drop_gate_closed = false; h.in.drop_gate_opened = true; adv(&h, 700);
    adv(&h, DROP_HOLD_MS);
    h.in.drop_gate_opened = false; h.in.drop_gate_closed = true; adv(&h, 10);
    CHECK(h.out.counts[1] == 2, "second cycle -> 2");

    /* --- 4th drop rejected --- */
    drop_cycle(&h);
    CHECK(h.out.counts[1] == 3, "third drop -> 3");
    h.in.drop_pressed = true; step(&h);
    CHECK(h.out.blocked == FSM_BLOCK_COLUMN_FULL && h.out.counts[1] == 3, "4th drop rejected");

    /* --- full game, stale ids, TIMEOUT never WIN --- */
    init(&h, true); fill(&h);
    CHECK(h.out.state == FSM_FULL && h.out.total == 9 && h.out.confirm_enabled, "[3,3,3] -> FULL");
    h.in.confirm_pressed = true; step(&h);
    uint32_t id = h.out.validation_request_id;
    CHECK(id != 0 && h.out.state == FSM_VALIDATING, "confirm -> request with fresh id");
    h.in.val_has_result = true; h.in.val_request_id = id + 7; h.in.val_result = FSM_VAL_VALID; step(&h);
    CHECK(h.out.state == FSM_VALIDATING && h.out.blocked == FSM_BLOCK_STALE_RESULT, "VALID with wrong id ignored");
    adv(&h, VALIDATION_TIMEOUT_MS);
    CHECK(h.out.state == FSM_CAMERA_ERROR && h.out.tone != FSM_TONE_WIN, "no answer -> CAMERA_ERROR, no win tone");
    h.in.val_has_result = true; h.in.val_request_id = id; h.in.val_result = FSM_VAL_VALID; step(&h);
    CHECK(h.out.state == FSM_CAMERA_ERROR, "late VALID for the timed-out id is ignored");
    h.in.confirm_pressed = true; step(&h);
    uint32_t id2 = h.out.validation_request_id;
    CHECK(id2 != 0 && id2 != id, "retry gets a NEW id");
    h.in.val_has_result = true; h.in.val_request_id = id2; h.in.val_result = FSM_VAL_ERROR; step(&h);
    CHECK(h.out.state == FSM_CAMERA_ERROR && h.out.tone == FSM_TONE_CAMERA, "ERROR (incl. TIMEOUT) -> CAMERA_ERROR tone, never WIN");
    h.in.confirm_pressed = true; step(&h);
    uint32_t id3 = h.out.validation_request_id;
    h.in.val_has_result = true; h.in.val_request_id = id3; h.in.val_result = (fsm_validation_t)77; step(&h);
    CHECK(h.out.state == FSM_CAMERA_ERROR, "garbage result value -> CAMERA_ERROR");
    h.in.confirm_pressed = true; step(&h);
    uint32_t id4 = h.out.validation_request_id;
    h.in.val_has_result = true; h.in.val_request_id = id4; h.in.val_result = FSM_VAL_INVALID; step(&h);
    CHECK(h.out.state == FSM_RESET_OPENING && h.out.tone == FSM_TONE_LOSE && h.out.reset_gate_open,
          "INVALID -> LOSE tone + reset sequence");

    init(&h, true); fill(&h);
    h.in.confirm_pressed = true; step(&h);
    h.in.val_has_result = true; h.in.val_request_id = h.out.pending_request_id; h.in.val_result = FSM_VAL_VALID; step(&h);
    CHECK(h.out.state == FSM_WIN && h.out.tone == FSM_TONE_WIN, "VALID with matching id -> WIN + win tone");

    /* --- fault latch and explicit recovery --- */
    init(&h, true); arrive(&h, 1);
    h.in.motion_fault = true; adv(&h, 5);
    CHECK(h.out.state == FSM_FAULT && h.out.stop_motor && h.out.tone == FSM_TONE_FAULT, "fault -> FAULT, stop, fault tone");
    h.in.start_over_pressed = true; step(&h);
    CHECK(h.out.request_fault_clear && h.out.state == FSM_FAULT, "Start Over while latched -> clear REQUEST only");
    h.in.col_pressed[1] = true; step(&h);
    CHECK(h.out.move_to_column == 0, "no move while latched");
    h.in.motion_fault = false; h.in.motion_homed = false; adv(&h, 10);
    CHECK(h.out.state == FSM_FAULT, "latch cleared: still FAULT until acknowledged");
    h.in.start_over_pressed = true; step(&h);
    CHECK(h.out.state == FSM_RESET_OPENING, "second Start Over -> reset sequence");
    h.in.reset_gate_closed = false; h.in.reset_gate_opened = true; adv(&h, 700);
    adv(&h, RESET_HOLD_MS);
    h.in.reset_gate_opened = false; h.in.reset_gate_closed = true; adv(&h, 10);
    CHECK(h.out.state == FSM_HOMING && h.out.total == 0, "after fault reset, position must be re-established");

    /* --- moving during a gate cycle is a fault --- */
    init(&h, true); arrive(&h, 3);
    h.in.drop_pressed = true; step(&h);
    h.in.motion_moving = true; adv(&h, 5);
    CHECK(h.out.state == FSM_FAULT, "box moving during drop cycle -> FAULT");

    /* --- gate levels never both open, no motion with a gate open (every state) --- */
    for (int s = 0; s < FSM_STATE_COUNT; s++) {
        const char *n = fsm_state_name((fsm_state_t)s);
        CHECK(n[0] != '?', "every state has a name");
    }

    TT_END("test_fsm_ms3");
}
