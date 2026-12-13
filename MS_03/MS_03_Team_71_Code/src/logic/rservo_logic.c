#include "rservo_logic.h"
#include "tuning.h"
#include <stddef.h>

void rservo_init(rservo_t *r) { r->phase = RSV_PH_IDLE; r->phase_ms = 0; r->aborted = false; }

static rsv_result_t ctx_refusal(const rsv_ctx_t *c)
{
    if (c->fault)      return RSV_R_REFUSED_FAULT;
    if (!c->game_idle) return RSV_R_REFUSED_GAME;
    if (c->motor_busy) return RSV_R_REFUSED_MOTOR;
    return RSV_R_NONE;
}

static bool in_window(uint16_t us) { return us >= RESET_SERVO_MIN_SAFE_US && us <= RESET_SERVO_MAX_SAFE_US; }

/* Command CLOSE_RESET through act_logic (always allowed: safe direction). */
static void close_gate(act_logic_t *a, uint32_t now_ms, act_pulse_t *pulse)
{
    act_pulse_t p;
    if (act_logic_command(a, ACT_OP_CLOSE_RESET, now_ms, &p) == ACT_ACCEPTED && p.set) *pulse = p;
}

rsv_result_t rservo_command(rservo_t *r, act_logic_t *a, const rsv_ctx_t *ctx, uint8_t kind, uint16_t us,
                            uint32_t now_ms, act_pulse_t *pulse)
{
    pulse->set = false;
    if (kind == RSV_CMD_NONE || kind >= RSV_CMD_COUNT) return RSV_R_BAD_CMD;
    if (r->phase != RSV_PH_IDLE) return RSV_R_REFUSED_BUSY;
    rsv_result_t why = ctx_refusal(ctx);
    if (why != RSV_R_NONE) return why;

    switch (kind) {
    case RSV_CMD_CLOSED:
        if (!in_window(us)) return RSV_R_REFUSED_RANGE;
        (void)act_logic_set_reset_pulses(a, us, act_logic_reset_open_us(a));
        if (act_logic_pos(a, ACT_GATE_RESET) == GATE_CLOSED) {
            pulse->set = true; pulse->gate = ACT_GATE_RESET; pulse->pulse_us = us;
        }
        return RSV_R_OK;
    case RSV_CMD_OPEN:
        if (!in_window(us)) return RSV_R_REFUSED_RANGE;
        (void)act_logic_set_reset_pulses(a, act_logic_reset_closed_us(a), us);
        return RSV_R_OK;
    default: /* RSV_CMD_TEST */
        if (!act_logic_both_closed(a)) return RSV_R_REFUSED_GATES;
        if (act_logic_command(a, ACT_OP_OPEN_RESET, now_ms, pulse) != ACT_ACCEPTED) return RSV_R_REFUSED_GATES;
        r->phase = RSV_PH_OPENING; r->phase_ms = now_ms; r->aborted = false;
        return RSV_R_TEST_STARTED;
    }
}

rsv_result_t rservo_update(rservo_t *r, act_logic_t *a, const rsv_ctx_t *ctx, const act_events_t *ev,
                           uint32_t now_ms, act_pulse_t *pulse)
{
    pulse->set = false;
    if (r->phase == RSV_PH_IDLE) return RSV_R_NONE;

    if (r->phase != RSV_PH_CLOSING && ctx_refusal(ctx) != RSV_R_NONE) {   /* game / fault / motor: close now */
        close_gate(a, now_ms, pulse);
        r->phase = RSV_PH_CLOSING; r->phase_ms = now_ms; r->aborted = true;
        return RSV_R_NONE;   /* the CLOSED event ends it on a later tick */
    }
    switch (r->phase) {
    case RSV_PH_OPENING:
        if (ev->opened[ACT_GATE_RESET]) { r->phase = RSV_PH_HOLD; r->phase_ms = now_ms; }
        return RSV_R_NONE;
    case RSV_PH_HOLD:
        if ((uint32_t)(now_ms - r->phase_ms) >= RSERVO_TEST_HOLD_MS) {
            close_gate(a, now_ms, pulse);
            r->phase = RSV_PH_CLOSING; r->phase_ms = now_ms;
        }
        return RSV_R_NONE;
    default: /* CLOSING */
        if (!ev->closed[ACT_GATE_RESET] && act_logic_pos(a, ACT_GATE_RESET) != GATE_CLOSED) return RSV_R_NONE;
        r->phase = RSV_PH_IDLE;
        return r->aborted ? RSV_R_TEST_ABORTED : RSV_R_TEST_DONE;
    }
}

rsv_result_t rservo_preempt(rservo_t *r, act_logic_t *a, uint32_t now_ms, act_pulse_t *pulse)
{
    pulse->set = false;
    if (r->phase == RSV_PH_IDLE) return RSV_R_NONE;
    if (r->phase != RSV_PH_CLOSING) close_gate(a, now_ms, pulse);
    r->phase = RSV_PH_IDLE;   /* from here the Supervisor owns the reset gate again (it sees the CLOSED event) */
    return RSV_R_TEST_ABORTED;
}

bool rservo_owns_reset(const rservo_t *r) { return r->phase != RSV_PH_IDLE; }

const char *rsv_result_text(rsv_result_t res)
{
    static const char *const k[RSV_R_COUNT] = {
        "-", "ok", "test started", "test done (OPEN -> hold -> CLOSED by travel-time estimate, not measured)",
        "test ABORTED, reset gate commanded CLOSED",
        "refused: game in progress (needs FSM IDLE or HOMING with no piece placed)",
        "refused: a fault is latched (see 'faults')",
        "refused: motor moving or calibration mode active",
        "refused: outside the configured RESET pulse command window",
        "refused: rservo test running",
        "refused: a gate is not CLOSED",
        "refused: unknown command",
        "refused: servo endpoints not calibrated; use cal start/step/mark/finish",
        "refused: direct endpoint write disabled; use guarded calibration steps",
        "refused: attached reset servo automatic movement disabled until type and travel verified",
    };
    return (unsigned)res < RSV_R_COUNT ? k[res] : "?";
}

const char *rsv_phase_name(rsv_phase_t p)
{
    static const char *const k[RSV_PH_COUNT] = { "IDLE", "OPENING", "HOLD", "CLOSING" };
    return (unsigned)p < RSV_PH_COUNT ? k[p] : "?";
}

const char *rsv_cmd_name(uint8_t kind)
{
    if (kind == 100) return "DROP_TEST"; /* Actuators-owned SG90 bench command */
    static const char *const k[RSV_CMD_COUNT] = { "-", "closed", "open", "test" };
    return kind < RSV_CMD_COUNT ? k[kind] : "?";
}
