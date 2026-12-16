#include "actuator_logic.h"
#include "tuning.h"
#include <stddef.h>

static const uint32_t k_travel_ms[ACT_GATE_COUNT] = { RESET_SERVO_TRAVEL_MS, DROP_SERVO_TRAVEL_MS };

uint16_t act_drop_kick_pulse_us(uint16_t open_us, uint16_t closed_us, uint32_t hold_ms)
{
    for (uint32_t k = 0; k < DROP_KICK_COUNT; ++k) {
        uint32_t at = DROP_KICK_FIRST_MS + k * DROP_KICK_PERIOD_MS;
        if (hold_ms >= at && hold_ms < at + DROP_KICK_BACK_MS) {
            uint32_t span = closed_us > open_us ? (uint32_t)(closed_us - open_us) : (uint32_t)(open_us - closed_us);
            uint32_t d = DROP_KICK_BACK_US < span ? DROP_KICK_BACK_US : span / 2u;
            return closed_us > open_us ? (uint16_t)(open_us + d) : (uint16_t)(open_us - d);
        }
    }
    return open_us;
}

uint16_t act_drop_close_push_us(uint16_t open_us, uint16_t closed_us, uint32_t since_close_ms)
{
    for (uint32_t k = 0; k < DROP_CLOSE_PUSHES; ++k) {
        uint32_t at = DROP_CLOSE_PUSH_FIRST_MS + k * DROP_CLOSE_PUSH_PERIOD_MS;
        if (since_close_ms >= at && since_close_ms < at + DROP_CLOSE_PUSH_MS)
            return closed_us > open_us ? (uint16_t)(closed_us + DROP_CLOSE_PUSH_US)
                                       : (uint16_t)(closed_us - DROP_CLOSE_PUSH_US);
    }
    return closed_us;
}

void act_logic_init(act_logic_t *a, uint32_t now_ms)
{
    for (int i = 0; i < ACT_GATE_COUNT; i++) { a->g[i].pos = GATE_CLOSED; a->g[i].since_ms = now_ms; }
    a->reset_closed_us = RESET_SERVO_CLOSED_US;
    a->reset_open_us   = RESET_SERVO_OPEN_US;
    a->drop_closed_us = DROP_SERVO_CLOSED_US;
    a->drop_open_us = DROP_SERVO_OPEN_US;
    a->calibrated[ACT_GATE_RESET] = RESET_SERVO_ENDPOINTS_VERIFIED != 0;
    a->calibrated[ACT_GATE_DROP] = DROP_SERVO_ENDPOINTS_VERIFIED != 0;
}

static bool in_reset_window(uint16_t us) { return us >= RESET_SERVO_MIN_SAFE_US && us <= RESET_SERVO_MAX_SAFE_US; }

bool act_logic_set_reset_pulses(act_logic_t *a, uint16_t closed_us, uint16_t open_us)
{
    if (!in_reset_window(closed_us) || !in_reset_window(open_us)) return false;
    a->reset_closed_us = closed_us;
    a->reset_open_us   = open_us;
    return true;
}

uint16_t act_logic_reset_closed_us(const act_logic_t *a) { return a->reset_closed_us; }
uint16_t act_logic_reset_open_us(const act_logic_t *a)   { return a->reset_open_us; }
uint16_t act_logic_drop_closed_us(const act_logic_t *a) { return a->drop_closed_us; }
uint16_t act_logic_drop_open_us(const act_logic_t *a) { return a->drop_open_us; }
bool act_logic_gate_calibrated(const act_logic_t *a, act_gate_t gate)
{ return gate < ACT_GATE_COUNT && a->calibrated[gate]; }

bool act_logic_calibrate_gate(act_logic_t *a, act_gate_t gate, uint16_t closed_us, uint16_t open_us)
{
    if (gate >= ACT_GATE_COUNT || closed_us == open_us) return false;
    uint16_t low = gate == ACT_GATE_DROP ? DROP_SERVO_MIN_SAFE_US : RESET_SERVO_MIN_SAFE_US;
    uint16_t high = gate == ACT_GATE_DROP ? DROP_SERVO_MAX_SAFE_US : RESET_SERVO_MAX_SAFE_US;
    if (closed_us < low || closed_us > high || open_us < low || open_us > high) return false;
    if (gate == ACT_GATE_DROP) { a->drop_closed_us = closed_us; a->drop_open_us = open_us; }
    else { a->reset_closed_us = closed_us; a->reset_open_us = open_us; }
    a->calibrated[gate] = true;
    return true;
}

act_cmd_result_t act_logic_command(act_logic_t *a, act_op_t op, uint32_t now_ms, act_pulse_t *pulse)
{
    pulse->set = false;
    act_gate_t g;
    bool open;
    switch (op) {
    case ACT_OP_OPEN_DROP:   g = ACT_GATE_DROP;  open = true;  break;
    case ACT_OP_CLOSE_DROP:  g = ACT_GATE_DROP;  open = false; break;
    case ACT_OP_OPEN_RESET:  g = ACT_GATE_RESET; open = true;  break;
    case ACT_OP_CLOSE_RESET: g = ACT_GATE_RESET; open = false; break;
    default: return ACT_REFUSED_BAD_OP;
    }
    act_gate_state_t *s = &a->g[g];
    act_gate_t other = (g == ACT_GATE_DROP) ? ACT_GATE_RESET : ACT_GATE_DROP;
    if (open) {
        if (s->pos == GATE_OPEN || s->pos == GATE_OPENING) return ACT_NOOP;
        if (a->g[other].pos != GATE_CLOSED) return ACT_REFUSED_INTERLOCK;   /* never both open */
        if (!a->calibrated[g]) return ACT_REFUSED_UNCALIBRATED;
        s->pos = GATE_OPENING;
    } else {
        if (s->pos == GATE_CLOSED || s->pos == GATE_CLOSING) return ACT_NOOP;
        s->pos = GATE_CLOSING;   /* closing is always allowed (safe direction) */
    }
    s->since_ms = now_ms;
    pulse->set = true;
    pulse->gate = g;
    if (g == ACT_GATE_DROP) pulse->pulse_us = open ? a->drop_open_us : a->drop_closed_us;
    else                    pulse->pulse_us = open ? a->reset_open_us : a->reset_closed_us;
    return ACT_ACCEPTED;
}

void act_logic_update(act_logic_t *a, uint32_t now_ms, act_events_t *ev)
{
    for (int i = 0; i < ACT_GATE_COUNT; i++) {
        ev->opened[i] = ev->closed[i] = false;
        act_gate_state_t *s = &a->g[i];
        if ((uint32_t)(now_ms - s->since_ms) < k_travel_ms[i]) continue;
        if (s->pos == GATE_OPENING) { s->pos = GATE_OPEN;   ev->opened[i] = true; }
        else if (s->pos == GATE_CLOSING) { s->pos = GATE_CLOSED; ev->closed[i] = true; }
    }
}

bool act_logic_both_closed(const act_logic_t *a)
{
    return a->g[ACT_GATE_DROP].pos == GATE_CLOSED && a->g[ACT_GATE_RESET].pos == GATE_CLOSED;
}

gate_pos_t act_logic_pos(const act_logic_t *a, act_gate_t g) { return a->g[g].pos; }

const char *act_op_name(act_op_t op)
{
    static const char *const k[ACT_OP_COUNT] = {
        "NONE", "OPEN_DROP", "CLOSE_DROP", "OPEN_RESET", "CLOSE_RESET", "TONE"
    };
    return (unsigned)op < ACT_OP_COUNT ? k[op] : "?";
}

const char *gate_pos_name(gate_pos_t p)
{
    static const char *const k[] = { "CLOSED", "OPENING", "OPEN", "CLOSING" };
    return (unsigned)p < 4 ? k[p] : "?";
}

/* ---------------- tone sequencer ---------------- */
static const tone_step_t k_win[]   = { { TONE_WIN_F1_HZ, TONE_WIN_T1_MS }, { 0, TONE_WIN_GAP_MS },
                                       { TONE_WIN_F2_HZ, TONE_WIN_T2_MS } };
static const tone_step_t k_lose[]  = { { TONE_LOSE_F1_HZ, TONE_LOSE_T1_MS }, { 0, TONE_LOSE_GAP_MS },
                                       { TONE_LOSE_F2_HZ, TONE_LOSE_T2_MS } };
static const tone_step_t k_fault[] = { { TONE_FAULT_HZ, TONE_FAULT_MS } };
static const tone_step_t k_test[]  = { { TONE_TEST_HZ, TONE_TEST_MS } };
static const tone_step_t k_camera[] = { { TONE_CAMERA_HZ, TONE_CAMERA_MS }, { 0, TONE_CAMERA_GAP_MS },
                                        { TONE_CAMERA_HZ, TONE_CAMERA_MS } };

void tone_seq_init(tone_seq_t *t)
{
    t->steps = NULL; t->n = t->idx = 0; t->step_start_ms = 0; t->active = false; t->kind = TONE_NONE;
}

void tone_seq_start(tone_seq_t *t, tone_kind_t kind, uint32_t now_ms)
{
    switch (kind) {
    case TONE_WIN:   t->steps = k_win;   t->n = 3; break;
    case TONE_LOSE:  t->steps = k_lose;  t->n = 3; break;
    case TONE_FAULT: t->steps = k_fault; t->n = 1; break;
    case TONE_TEST:  t->steps = k_test;  t->n = 1; break;
    case TONE_CAMERA: t->steps = k_camera; t->n = 3; break;
    default: tone_seq_init(t); return;
    }
    t->kind = kind;
    t->step_start_ms = now_ms;
    t->active = true;
    t->idx = 0xFF;   /* marker: first update emits step 0 */
}

bool tone_seq_update(tone_seq_t *t, uint32_t now_ms, uint32_t *hz)
{
    if (!t->active) return false;
    if (t->idx == 0xFF) { t->idx = 0; *hz = t->steps[0].hz; return true; }
    if ((uint32_t)(now_ms - t->step_start_ms) < t->steps[t->idx].ms) return false;
    t->step_start_ms += t->steps[t->idx].ms;
    t->idx++;
    if (t->idx >= t->n) { t->active = false; t->kind = TONE_NONE; *hz = 0; return true; }
    *hz = t->steps[t->idx].hz;
    return true;
}

const char *tone_kind_name(tone_kind_t k)
{
    static const char *const n[TONE_KIND_COUNT] = { "NONE", "WIN", "LOSE", "FAULT", "TEST", "CAMERA" };
    return (unsigned)k < TONE_KIND_COUNT ? n[k] : "?";
}
