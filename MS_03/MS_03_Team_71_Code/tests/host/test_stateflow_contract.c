/* test_stateflow_contract.c - Ahmed's V4 Stateflow contract, points a/b/c, checked against the REAL
 * supervisor layer (supervisor_logic.c -> fsm.c), i.e. the code task_supervisor.c runs every 10 ms.
 * Queue traffic is simulated by calling the same sup_* functions the task calls. No hardware.
 *
 *   a) CAMERA_INVALID -> reset sequence (reset_request) + LOSE tone 2 (reset_is_loss);
 *      ERROR, TIMEOUT, stale id, other session -> never reset, never lose tone, never win.
 *   b) counter +1 exactly once, only after the drop gate reports CLOSED; FULL ("puzzle_completed")
 *      only after the 9th counted drop; a 4th drop in a column is rejected.
 *   c) boot = HOMING, no motion until the motor reports HOMED; invalid calibration = no HOMED = no
 *      motion ever; position lost mid-game (calibration cleared) -> column/drop refused (NOT_HOMED).
 *      Fault recovery: Start Over = clear request, then Start Over = reset sequence, then HOMING.
 */
#include "tiny_test.h"
#include "supervisor_logic.h"
#include "actuator_logic.h"
#include "tuning.h"

#define SESSION 4242u

typedef struct {
    sup_t s;
    sup_cmds_t c;
    uint32_t now, faults;
    /* what the last step sent */
    bool open_drop, close_drop, open_reset, close_reset, move, clear_fault, stop;
    uint8_t tone;
    uint8_t move_col;
    uint32_t cam_id;
} H;

static void step(H *h, uint32_t ms)
{
    h->now += ms;
    sup_step(&h->s, h->now, h->faults, &h->c);
    h->open_drop = h->close_drop = h->open_reset = h->close_reset = false;
    h->tone = 0;
    for (uint8_t i = 0; i < h->c.n_act; i++) {
        uint8_t op = h->c.act[i].op;
        if (op == ACT_OP_TONE) { h->tone = h->c.act[i].tone; continue; }
        if (op == ACT_OP_OPEN_DROP) h->open_drop = true;
        if (op == ACT_OP_CLOSE_DROP) h->close_drop = true;
        if (op == ACT_OP_OPEN_RESET) h->open_reset = true;
        if (op == ACT_OP_CLOSE_RESET) h->close_reset = true;
        sup_act_sent(&h->s, op);                 /* the task does this when the queue accepted it */
    }
    h->move = h->c.has_motion_cmd && h->c.motion_cmd.kind == MCMD_MOVE_COLUMN;
    h->move_col = h->move ? h->c.motion_cmd.column : 0;
    h->clear_fault = h->c.has_motion_cmd && h->c.motion_cmd.kind == MCMD_CLEAR_FAULT;
    h->stop = h->c.stop_now;
    h->cam_id = h->c.has_cam_req ? h->c.cam_req.request_id : 0;
}
static void press(H *h, btn_id_t b) { btn_event_t e = { (uint8_t)b, BTN_EV_PRESS, 0 }; sup_on_button(&h->s, &e); }
static void mevt(H *h, uint8_t kind, uint8_t col) { motion_evt_t e = { kind, col, 0, 0, 0, 0.0f }; sup_on_motion_evt(&h->s, &e); }
static void done(H *h, uint8_t op) { act_evt_t e = { AEVT_DONE, op, 0 }; sup_on_act_evt(&h->s, &e); }
static bool cam(H *h, uint32_t session, uint32_t id, uint8_t result)
{
    cam_result_t r; memset(&r, 0, sizeof r);
    r.session_id = session; r.request_id = id; r.result = result;
    return sup_on_cam_result(&h->s, &r);
}
static fsm_state_t st(const H *h) { return h->s.out.state; }

static void boot(H *h, bool homed)
{
    memset(h, 0, sizeof *h);
    h->now = 1000;
    sup_init(&h->s, h->now, SESSION);
    h->s.in.drop_servo_ready = h->s.in.reset_servo_ready = true;
    step(h, 10);
    if (homed) { mevt(h, MEVT_HOMED, 0); step(h, 10); }
}
static void go_col(H *h, int col)
{
    press(h, (btn_id_t)(BTN_COL1 + col - 1)); step(h, 10);
    mevt(h, MEVT_MOVING, 0); step(h, 10);
    mevt(h, MEVT_ALIGNED, (uint8_t)col); step(h, 10);
}
/* one full drop cycle; returns the count of the column seen just BEFORE the close is reported done */
static uint8_t drop(H *h, int col)
{
    press(h, BTN_DROP); step(h, 10);                       /* -> DROP_OPENING, open sent */
    done(h, ACT_OP_OPEN_DROP); step(h, DROP_SERVO_TRAVEL_MS);  /* -> DROP_HOLDING */
    step(h, DROP_HOLD_MS);                                 /* -> DROP_CLOSING, close sent */
    step(h, 10);
    uint8_t before = h->s.out.counts[col - 1];
    done(h, ACT_OP_CLOSE_DROP); step(h, 10);               /* closed reported -> counted */
    return before;
}
static void fill(H *h)
{
    for (int c = 1; c <= 3; c++) { go_col(h, c); for (int i = 0; i < 3; i++) drop(h, c); }
}
static uint32_t to_validating(H *h)
{
    boot(h, true); fill(h);
    press(h, BTN_CONFIRM); step(h, 10);
    return h->cam_id;
}

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    static H h;

    /* ---------- numeric agreement with V4 buzzer_pattern (0 quiet, 1 win, 2 lose, 3 error/fault) ---------- */
    CHECK(TONE_NONE == 0 && TONE_WIN == 1 && TONE_LOSE == 2 && TONE_FAULT == 3, "actuator tone ids = V4 buzzer_pattern 0..3");
    CHECK(FSM_TONE_NONE == 0 && FSM_TONE_WIN == 1 && FSM_TONE_LOSE == 2 && FSM_TONE_FAULT == 3, "FSM tone ids = V4 buzzer_pattern 0..3");

    /* ================= a) camera results ================= */
    uint32_t id = to_validating(&h);
    CHECK(id != 0 && st(&h) == FSM_VALIDATING, "a: Confirm at [3,3,3] -> VALIDATING with a request id (camera_request)");
    CHECK(cam(&h, SESSION, id, CAM_INVALID), "a: matching INVALID accepted");
    step(&h, 10);
    CHECK(st(&h) == FSM_RESET_OPENING && h.open_reset, "a: INVALID -> reset sequence starts (reset_request=1)");
    CHECK(h.tone == TONE_LOSE && h.tone == 2, "a: INVALID -> LOSE tone, pattern 2 (reset_is_loss=1)");
    CHECK(h.s.out.counts[0] == 3 && h.s.out.total == 9, "a: counters not cleared before the reset gate closed");

    id = to_validating(&h);
    cam(&h, SESSION, id, CAM_ERROR); step(&h, 10);
    CHECK(st(&h) == FSM_CAMERA_ERROR && !h.open_reset && h.tone == TONE_CAMERA && h.s.out.total == 9,
          "a: ERROR -> CAMERA_ERROR tone, no reset, counts kept");
    press(&h, BTN_CONFIRM); step(&h, 10);
    uint32_t id2 = h.cam_id;
    CHECK(id2 != 0 && id2 != id && st(&h) == FSM_VALIDATING, "a: Confirm in CAMERA_ERROR retries with a NEW id");
    cam(&h, SESSION, id2, CAM_TIMEOUT); step(&h, 10);
    CHECK(st(&h) == FSM_CAMERA_ERROR && !h.open_reset && h.tone == TONE_CAMERA,
          "a: link TIMEOUT -> CAMERA_ERROR tone, no reset");

    id = to_validating(&h);
    step(&h, VALIDATION_TIMEOUT_MS);
    CHECK(st(&h) == FSM_CAMERA_ERROR && !h.open_reset && h.tone == TONE_CAMERA,
          "a: FSM's own 15 s timeout -> CAMERA_ERROR tone, no reset");
    cam(&h, SESSION, id, CAM_INVALID); step(&h, 10);
    CHECK(st(&h) == FSM_CAMERA_ERROR && !h.open_reset && h.tone == 0, "a: late INVALID after the timeout ignored (no reset, no lose)");

    id = to_validating(&h);
    cam(&h, SESSION, id + 1, CAM_INVALID); step(&h, 10);
    CHECK(st(&h) == FSM_VALIDATING && !h.open_reset && h.tone == 0, "a: INVALID with a stale/unknown request id ignored");
    CHECK(h.s.out.blocked == FSM_BLOCK_STALE_RESULT, "a: stale id reported as STALE_RESULT");
    uint32_t ign = h.s.stale_results_ignored;
    CHECK(!cam(&h, SESSION + 1, id, CAM_INVALID), "a: INVALID from another session rejected by the supervisor");
    step(&h, 10);
    CHECK(st(&h) == FSM_VALIDATING && !h.open_reset && h.tone == 0 && h.s.stale_results_ignored == ign + 1,
          "a: other-session INVALID: no reset, no tone, counted");
    CHECK(!cam(&h, SESSION + 1, id, CAM_VALID), "a: VALID from another session rejected");
    step(&h, 10);
    CHECK(st(&h) == FSM_VALIDATING, "a: ... and is not a WIN");
    cam(&h, SESSION, id, CAM_VALID); step(&h, 10);
    CHECK(st(&h) == FSM_WIN && h.tone == TONE_WIN && !h.open_reset, "a: matching VALID -> WIN, tone 1, no reset");
    cam(&h, SESSION, id, CAM_INVALID); step(&h, 10);
    CHECK(st(&h) == FSM_WIN && !h.open_reset && h.tone == 0, "a: a second answer for the same id after WIN is ignored");
    press(&h, BTN_START_OVER); step(&h, 10);
    CHECK(st(&h) == FSM_RESET_OPENING && h.open_reset && h.tone == 0, "a: Start Over after WIN -> reset, NOT a loss (no lose tone)");

    /* ================= b) counters and puzzle_completed ================= */
    boot(&h, true); go_col(&h, 2);
    press(&h, BTN_DROP); step(&h, 10);
    CHECK(st(&h) == FSM_DROP_OPENING && h.open_drop && h.s.out.counts[1] == 0, "b: Drop press opens the gate, count unchanged");
    done(&h, ACT_OP_OPEN_DROP); step(&h, 10);
    CHECK(st(&h) == FSM_DROP_HOLDING && h.s.out.counts[1] == 0, "b: gate open (holding), count unchanged");
    done(&h, ACT_OP_CLOSE_DROP); step(&h, 10);       /* spurious 'closed' while still holding */
    step(&h, DROP_HOLD_MS);
    CHECK(st(&h) == FSM_DROP_CLOSING && h.close_drop && h.s.out.counts[1] == 0, "b: hold over -> close sent, count unchanged");
    for (int i = 0; i < 20; i++) step(&h, 10);
    CHECK(st(&h) == FSM_DROP_CLOSING && h.s.out.counts[1] == 0,
          "b: a stale 'closed' from before the close command does NOT count (cleared when close is sent)");
    done(&h, ACT_OP_CLOSE_DROP); step(&h, 10);
    CHECK(st(&h) == FSM_READY && h.s.out.counts[1] == 1, "b: counted once, only after the close is reported done");
    done(&h, ACT_OP_CLOSE_DROP); for (int i = 0; i < 50; i++) step(&h, 10);
    CHECK(h.s.out.counts[1] == 1, "b: duplicate 'closed' events never count again");
    CHECK(drop(&h, 2) == 1 && h.s.out.counts[1] == 2, "b: 2nd cycle: 1 until closed, then 2");
    CHECK(drop(&h, 2) == 2 && h.s.out.counts[1] == 3, "b: 3rd cycle: 2 until closed, then 3");
    press(&h, BTN_DROP); step(&h, 10);
    CHECK(h.s.out.blocked == FSM_BLOCK_COLUMN_FULL && !h.open_drop && h.s.out.counts[1] == 3 && st(&h) == FSM_READY,
          "b: 4th drop in a column rejected (no gate open, count stays 3)");
    CHECK(!h.s.out.drop_enabled && !h.s.out.col_enabled[1], "b: drop and the full column are disabled");
    press(&h, BTN_COL2); step(&h, 10);
    CHECK(!h.move && h.s.out.blocked == FSM_BLOCK_COLUMN_FULL, "b: full column cannot be selected again");

    boot(&h, true);
    go_col(&h, 1); for (int i = 0; i < 3; i++) drop(&h, 1);
    go_col(&h, 2); for (int i = 0; i < 3; i++) drop(&h, 2);
    go_col(&h, 3); drop(&h, 3); drop(&h, 3);
    CHECK(h.s.out.total == 8 && st(&h) == FSM_READY, "b: 8 counted -> still READY");
    press(&h, BTN_DROP); step(&h, 10);
    CHECK(st(&h) != FSM_FULL && h.s.out.total == 8, "b: 9th Drop PRESS does not complete the puzzle");
    done(&h, ACT_OP_OPEN_DROP); step(&h, 10); step(&h, DROP_HOLD_MS); step(&h, 10);
    CHECK(st(&h) == FSM_DROP_CLOSING && h.s.out.total == 8 && !h.s.out.confirm_enabled, "b: gate closing: not complete, Confirm disabled");
    done(&h, ACT_OP_CLOSE_DROP); step(&h, 10);
    CHECK(st(&h) == FSM_FULL && h.s.out.total == 9 && h.s.out.confirm_enabled,
          "b: FULL (puzzle_completed) on the same step the 9th close is counted");

    /* ================= c) boot / homing / calibration ================= */
    boot(&h, false);
    CHECK(st(&h) == FSM_HOMING, "c: boot state is HOMING");
    press(&h, BTN_COL1); step(&h, 10);
    CHECK(!h.move && h.s.out.blocked == FSM_BLOCK_NOT_HOMED, "c: column press refused while HOMING (no move command)");
    CHECK(!h.s.out.col_enabled[0] && !h.s.out.drop_enabled && !h.s.out.motion_allowed, "c: nothing enabled while HOMING");
    for (int i = 0; i < 600; i++) step(&h, 100);    /* invalid calibration: motor never reports HOMED */
    CHECK(st(&h) == FSM_HOMING && !h.s.out.col_enabled[0], "c: invalid calibration (no HOMED for 60 s) -> stays HOMING, no motion");
    press(&h, BTN_START_OVER); step(&h, 10);
    CHECK(st(&h) == FSM_HOMING && !h.open_reset, "c: Start Over refused while HOMING");
    mevt(&h, MEVT_HOMED, 0); step(&h, 10);
    CHECK(st(&h) == FSM_IDLE && h.s.out.col_enabled[0] && h.s.out.motion_allowed, "c: HOMED -> IDLE, columns enabled");

    /* position lost mid-game (e.g. `cal clear` while parked in READY): no motion may be offered */
    go_col(&h, 1); drop(&h, 1);
    CHECK(st(&h) == FSM_READY && h.s.out.counts[0] == 1, "c: game in progress, READY at column 1");
    mevt(&h, MEVT_CALIBRATING, 0); step(&h, 10);
    CHECK(!h.s.out.col_enabled[0] && !h.s.out.col_enabled[1] && !h.s.out.drop_enabled && !h.s.out.motion_allowed,
          "c: position lost -> no column, no drop, motion not allowed");
    press(&h, BTN_COL2); step(&h, 10);
    CHECK(!h.move && h.s.out.blocked == FSM_BLOCK_NOT_HOMED, "c: column press refused NOT_HOMED (no move sent)");
    press(&h, BTN_DROP); step(&h, 10);
    CHECK(!h.open_drop && st(&h) == FSM_READY, "c: drop refused, gate stays closed");
    for (int i = 0; i < 100; i++) step(&h, 100);
    CHECK(st(&h) != FSM_FAULT && h.s.out.counts[0] == 1, "c: no spurious FAULT, counts kept");
    mevt(&h, MEVT_HOMED, 0); step(&h, 10);
    press(&h, BTN_COL2); step(&h, 10);
    CHECK(h.move && h.move_col == 2 && st(&h) == FSM_MOVING, "c: re-homed -> column accepted again");

    /* fault recovery */
    boot(&h, true); go_col(&h, 1);
    h.faults = FAULT_SONAR_STALE; step(&h, 5);
    CHECK(st(&h) == FSM_FAULT && h.stop && h.tone == TONE_FAULT, "c: safety fault -> FAULT, STOP notify, tone 3");
    press(&h, BTN_START_OVER); step(&h, 10);
    CHECK(h.clear_fault && st(&h) == FSM_FAULT && !h.open_reset, "c: Start Over in FAULT -> CLEAR_FAULT request only");
    h.faults = 0; mevt(&h, MEVT_FAULT_CLEARED, 0); step(&h, 10);
    CHECK(st(&h) == FSM_FAULT, "c: fault cleared: still FAULT until acknowledged");
    press(&h, BTN_START_OVER); step(&h, 10);
    CHECK(st(&h) == FSM_RESET_OPENING && h.open_reset, "c: second Start Over -> reset sequence");
    done(&h, ACT_OP_OPEN_RESET); step(&h, 10); step(&h, RESET_HOLD_MS);
    CHECK(st(&h) == FSM_RESET_CLOSING && h.close_reset, "c: reset hold over -> reset gate close sent");
    step(&h, 10);
    done(&h, ACT_OP_CLOSE_RESET); step(&h, 10);
    CHECK(st(&h) == FSM_HOMING && h.s.out.total == 0, "c: reset done after fault -> counters 0, HOMING (position re-established first)");

    /* F1 (docs/STATEFLOW_V5_AUDIT.md): the drop gate's CLOSE "done" event is LOST (e.g. qActuatorEvt overflow).
     * DROP_CLOSING times out to FAULT; the supervisor must re-send CLOSE (never OPEN) so the actuator can confirm
     * "closed" again and the two-step Start Over recovery can finish. */
    boot(&h, true); go_col(&h, 1);
    press(&h, BTN_DROP); step(&h, 10);
    done(&h, ACT_OP_OPEN_DROP); step(&h, 10);
    step(&h, DROP_HOLD_MS);
    CHECK(st(&h) == FSM_DROP_CLOSING && h.close_drop, "F1: hold over -> CLOSE_DROP sent");
    bool resent_early = false;                      /* CLOSE "done" never arrives */
    for (int i = 0; i < (int)(SERVO_MOVE_TIMEOUT_MS / 10u) + 5 && st(&h) != FSM_FAULT; i++) {
        step(&h, 10); resent_early |= h.close_drop && st(&h) != FSM_FAULT;
    }
    CHECK(st(&h) == FSM_FAULT && h.tone == TONE_FAULT && h.s.out.counts[0] == 0, "F1: lost CLOSE done -> FAULT, nothing counted");
    CHECK(!resent_early, "F1: no extra CLOSE before FAULT (normal closing path unchanged)");
    h.faults = FAULT_SUPERVISOR;                    /* task_supervisor.c latches FSM-level faults on target */
    press(&h, BTN_START_OVER); step(&h, 10);
    CHECK(h.clear_fault && st(&h) == FSM_FAULT && !h.open_reset, "F1: Start Over #1 -> CLEAR_FAULT request only");
    h.faults = 0; mevt(&h, MEVT_FAULT_CLEARED, 0); step(&h, 10);
    bool resent = false, opened = false;
    for (int i = 0; i < (int)(SERVO_MOVE_TIMEOUT_MS / 10u) + 5; i++) {
        step(&h, 10); resent |= h.close_drop; opened |= h.open_drop || h.open_reset;
    }
    CHECK(resent, "F1: in FAULT with the drop gate not reported closed, CLOSE_DROP is re-sent");
    CHECK(!opened && !h.s.out.drop_gate_open && !h.s.out.reset_gate_open, "F1: no gate is ever commanded OPEN in FAULT");
    done(&h, ACT_OP_CLOSE_DROP); step(&h, 10);      /* actuator: already CLOSED -> NOOP -> DONE */
    bool resent_after = false;
    for (int i = 0; i < 300; i++) { step(&h, 10); resent_after |= h.close_drop; }
    CHECK(!resent_after, "F1: once reported closed, no more CLOSE re-sends");
    press(&h, BTN_START_OVER); step(&h, 10);
    CHECK(st(&h) == FSM_RESET_OPENING && h.open_reset, "F1: Start Over #2 -> reset sequence (recovery completes)");

    /* F1, reset gate: CLOSE_RESET "done" lost during RESET_CLOSING */
    done(&h, ACT_OP_OPEN_RESET); step(&h, 10); step(&h, RESET_HOLD_MS);
    CHECK(st(&h) == FSM_RESET_CLOSING && h.close_reset, "F1r: reset hold over -> CLOSE_RESET sent");
    for (int i = 0; i < (int)(SERVO_MOVE_TIMEOUT_MS / 10u) + 5 && st(&h) != FSM_FAULT; i++) step(&h, 10);
    CHECK(st(&h) == FSM_FAULT, "F1r: lost CLOSE_RESET done -> FAULT");
    h.faults = FAULT_SUPERVISOR; press(&h, BTN_START_OVER); step(&h, 10);
    CHECK(h.clear_fault && !h.open_reset, "F1r: Start Over #1 -> CLEAR_FAULT request only");
    h.faults = 0; mevt(&h, MEVT_FAULT_CLEARED, 0); step(&h, 10);
    resent = false; opened = false;
    for (int i = 0; i < (int)(SERVO_MOVE_TIMEOUT_MS / 10u) + 5; i++) {
        step(&h, 10); resent |= h.close_reset; opened |= h.open_drop || h.open_reset;
    }
    CHECK(resent && !opened, "F1r: CLOSE_RESET re-sent in FAULT, never an OPEN");
    done(&h, ACT_OP_CLOSE_RESET); step(&h, 10);
    press(&h, BTN_START_OVER); step(&h, 10);
    CHECK(st(&h) == FSM_RESET_OPENING, "F1r: Start Over #2 -> reset sequence");

    TT_END("test_stateflow_contract");
}
