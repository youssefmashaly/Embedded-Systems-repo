#include "supervisor_logic.h"
#include "actuator_logic.h"
#include "tuning.h"
#include <string.h>

void sup_init(sup_t *s, uint32_t now_ms, uint32_t session_id)
{
    memset(s, 0, sizeof *s);
    fsm_init(&s->f, now_ms);
    s->session_id = session_id;
    s->in.now_ms = now_ms;
    s->in.drop_gate_closed = s->in.reset_gate_closed = true;   /* main() commanded both closed */
}

void sup_on_button(sup_t *s, const btn_event_t *e)
{
    if (e->kind != BTN_EV_PRESS) return;                       /* the FSM acts on presses only */
    s->btn_events++;
    s->last_blocked = FSM_BLOCK_NONE;
    switch (e->id) {
    case BTN_COL1: case BTN_COL2: case BTN_COL3: s->in.col_pressed[e->id - BTN_COL1] = true; break;
    case BTN_DROP:       s->in.drop_pressed = true; break;
    case BTN_CONFIRM:    s->in.confirm_pressed = true; break;
    case BTN_START_OVER: s->in.start_over_pressed = true; break;
    default: break;
    }
}

void sup_on_motion_evt(sup_t *s, const motion_evt_t *e)
{
    switch (e->kind) {
    case MEVT_MOVING:   s->in.motion_moving = true;  s->in.aligned_column = 0; break;
    case MEVT_ALIGNED:  s->in.motion_moving = false; s->in.aligned_column = e->column; break;
    case MEVT_HOMED:    s->in.motion_homed = true;   break;
    case MEVT_HOME_ESTIMATED: s->in.motion_homed = true; s->in.motion_moving = false;
                              s->in.aligned_column = 0; break;
    case MEVT_CALIBRATING:
    case MEVT_FAULT_CLEARED: s->in.motion_homed = false; s->in.aligned_column = 0; s->in.motion_moving = false; break;
    case MEVT_STOPPED: case MEVT_LIMIT_HIT: case MEVT_ABORTED: case MEVT_STALE_SONAR: case MEVT_FAULT:
        s->in.motion_moving = false; s->in.aligned_column = 0; break;
    case MEVT_REFUSED:  s->in.motion_moving = false; break;    /* FSM times out -> FAULT if it was waiting */
    default: break;
    }
}

void sup_on_act_evt(sup_t *s, const act_evt_t *e)
{
    if (e->kind != AEVT_DONE) return;                          /* faults arrive via egFaults */
    switch (e->op) {
    case ACT_OP_OPEN_DROP:   s->in.drop_gate_opened = true;  s->in.drop_gate_closed = false; break;
    case ACT_OP_CLOSE_DROP:  s->in.drop_gate_opened = false; s->in.drop_gate_closed = true;  break;
    case ACT_OP_OPEN_RESET:  s->in.reset_gate_opened = true; s->in.reset_gate_closed = false; break;
    case ACT_OP_CLOSE_RESET: s->in.reset_gate_opened = false; s->in.reset_gate_closed = true; break;
    default: break;
    }
}

bool sup_on_cam_result(sup_t *s, const cam_result_t *r)
{
    if (r->session_id != s->session_id) { s->stale_results_ignored++; return false; }
    s->in.val_has_result = true;
    s->in.val_request_id = r->request_id;
    switch (r->result) {
    case CAM_VALID:   s->in.val_result = FSM_VAL_VALID; break;
    case CAM_INVALID: s->in.val_result = FSM_VAL_INVALID; break;
    default:          s->in.val_result = FSM_VAL_ERROR; break;   /* ERROR, TIMEOUT, garbage: never a win */
    }
    s->last_cam_result = r->result;
    return true;
}

void sup_act_sent(sup_t *s, uint8_t op)
{
    switch (op) {
    case ACT_OP_OPEN_DROP:   s->drop_cmd_open = true;   s->in.drop_gate_closed = false; s->in.drop_gate_opened = false; break;
    case ACT_OP_CLOSE_DROP:  s->drop_cmd_open = false;  s->in.drop_gate_opened = false; s->in.drop_gate_closed = false;
                             s->drop_close_ms = s->in.now_ms; break;
    case ACT_OP_OPEN_RESET:  s->reset_cmd_open = true;  s->in.reset_gate_closed = false; s->in.reset_gate_opened = false; break;
    case ACT_OP_CLOSE_RESET: s->reset_cmd_open = false; s->in.reset_gate_opened = false; s->in.reset_gate_closed = false;
                             s->reset_close_ms = s->in.now_ms; break;
    default: break;
    }
}

void sup_request_tone(sup_cmds_t *c, uint8_t tone_kind)
{
    if (c->n_act >= SUP_MAX_ACT) return;
    c->act[c->n_act].op = ACT_OP_TONE;
    c->act[c->n_act].tone = tone_kind;
    c->n_act++;
}

static void push_act(sup_cmds_t *c, uint8_t op)
{
    if (c->n_act >= SUP_MAX_ACT) return;
    c->act[c->n_act].op = op;
    c->act[c->n_act].tone = 0;
    c->n_act++;
}

void sup_step(sup_t *s, uint32_t now_ms, uint32_t fault_bits, sup_cmds_t *c)
{
    memset(c, 0, sizeof *c);
    fsm_state_t before = s->f.state;
    uint8_t total_before = counters_total(&s->f.counters);
    s->in.now_ms = now_ms;
    s->in.motion_fault = fault_bits != 0;

    fsm_step(&s->f, &s->in, &s->out);
    if (s->out.blocked != FSM_BLOCK_NONE) s->last_blocked = s->out.blocked;
    if (s->out.message) s->last_message = s->out.message;

    /* clear one-shot inputs */
    memset(s->in.col_pressed, 0, sizeof s->in.col_pressed);
    s->in.drop_pressed = s->in.confirm_pressed = s->in.start_over_pressed = false;
    s->in.val_has_result = false;

    /* motion */
    if (s->out.stop_motor) c->stop_now = true;
    if (s->out.move_to_column && s->out.motion_allowed) {
        c->has_motion_cmd = true;
        c->motion_cmd.kind = MCMD_MOVE_COLUMN;
        c->motion_cmd.column = (uint8_t)s->out.move_to_column;
        s->in.aligned_column = 0;          /* READY only after a FRESH ALIGNED event */
    } else if (s->out.request_fault_clear) {
        c->has_motion_cmd = true;
        c->motion_cmd.kind = MCMD_CLEAR_FAULT;
        c->motion_cmd.column = 0;
    }

    /* camera */
    if (s->out.validation_request_id) {
        c->has_cam_req = true;
        c->cam_req.request_id = s->out.validation_request_id;
        c->cam_req.session_id = s->session_id;
    }

    /* gates: (re)send until queued; closes before opens */
    if (!s->out.drop_gate_open && s->drop_cmd_open)   push_act(c, ACT_OP_CLOSE_DROP);
    if (!s->out.reset_gate_open && s->reset_cmd_open) push_act(c, ACT_OP_CLOSE_RESET);
    if (s->out.drop_gate_open && !s->drop_cmd_open)   push_act(c, ACT_OP_OPEN_DROP);
    if (s->out.reset_gate_open && !s->reset_cmd_open) push_act(c, ACT_OP_OPEN_RESET);
    /* F1: in FAULT, a gate last commanded CLOSED that never reported closed (lost AEVT_DONE) gets CLOSE again,
     * at most once per SERVO_MOVE_TIMEOUT_MS. Closing is always safe; an already-closed gate answers DONE (NOOP).
     * Never OPEN. Without this, start_over_guard() (gates closed) could never pass and FAULT never be left. */
    if (s->f.state == FSM_FAULT) {
        if (!s->drop_cmd_open && !s->in.drop_gate_closed && now_ms - s->drop_close_ms >= SERVO_MOVE_TIMEOUT_MS)
            push_act(c, ACT_OP_CLOSE_DROP);
        if (!s->reset_cmd_open && !s->in.reset_gate_closed && now_ms - s->reset_close_ms >= SERVO_MOVE_TIMEOUT_MS)
            push_act(c, ACT_OP_CLOSE_RESET);
    }

    /* tone */
    if (s->out.tone != FSM_TONE_NONE) {
        uint8_t k = s->out.tone == FSM_TONE_WIN ? TONE_WIN : s->out.tone == FSM_TONE_LOSE ? TONE_LOSE :
                    s->out.tone == FSM_TONE_CAMERA ? TONE_CAMERA : TONE_FAULT;
        sup_request_tone(c, k);
    }

    if (s->f.state != before || s->out.message || s->out.blocked != FSM_BLOCK_NONE ||
        counters_total(&s->f.counters) != total_before)
        s->change_seq++;
}
