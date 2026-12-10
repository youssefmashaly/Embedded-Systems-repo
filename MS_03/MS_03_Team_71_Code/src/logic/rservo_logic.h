/*
 * rservo_logic.h - PURE logic for the `rservo ...` console commands (MG996R RESET servo on GP14).
 * Host-tested (tests/host/test_rservo.c). Runs inside the Actuators task, the only owner of GP14/GP15.
 *
 * The MG996R variant (positional / continuous rotation) is UNKNOWN: nothing here assumes an angle.
 *   rservo closed <us>  store the RESET gate CLOSED pulse (RAM only) and, if the gate is CLOSED, send it to GP14
 *                       at once: with the servo UNCOUPLED from the gate this is the identification sweep.
 *   rservo open <us>    store the RESET gate OPEN pulse (RAM only); nothing moves until `rservo test`.
 *   rservo test         OPEN (act_logic travel estimate) -> hold RSERVO_TEST_HOLD_MS -> CLOSE.
 * All three are refused during a game (FSM not IDLE/HOMING, or a piece placed), with any fault latched, while the motor is
 * busy, outside RESET_SERVO_MIN/MAX_SAFE_US, or while a test runs. The DROP gate (GP15) is never touched.
 * While a test owns the reset gate its gate events are NOT forwarded to the Supervisor (it never commanded them);
 * a Supervisor gate command or a lost precondition aborts the test and closes the gate (closing is always safe).
 */
#ifndef RSERVO_LOGIC_H
#define RSERVO_LOGIC_H

#include <stdbool.h>
#include <stdint.h>
#include "actuator_logic.h"

typedef enum { RSV_CMD_NONE = 0, RSV_CMD_CLOSED, RSV_CMD_OPEN, RSV_CMD_TEST, RSV_CMD_COUNT } rsv_cmd_kind_t;
typedef enum { RSV_PH_IDLE = 0, RSV_PH_OPENING, RSV_PH_HOLD, RSV_PH_CLOSING, RSV_PH_COUNT } rsv_phase_t;
typedef enum {
    RSV_R_NONE = 0,          /* nothing to report this tick */
    RSV_R_OK,                /* trim stored (closed: also sent to GP14 if the gate is CLOSED) */
    RSV_R_TEST_STARTED,
    RSV_R_TEST_DONE,         /* OPEN -> hold -> CLOSED by the travel-time estimate (not a measured position) */
    RSV_R_TEST_ABORTED,      /* game / fault / motor / Supervisor gate command during the test: gate closed */
    RSV_R_REFUSED_GAME,
    RSV_R_REFUSED_FAULT,
    RSV_R_REFUSED_MOTOR,
    RSV_R_REFUSED_RANGE,
    RSV_R_REFUSED_BUSY,
    RSV_R_REFUSED_GATES,     /* a gate is not CLOSED (interlock: never both open) */
    RSV_R_BAD_CMD,
    RSV_R_COUNT
} rsv_result_t;

typedef struct {
    bool game_idle;          /* Supervisor: FSM_IDLE or FSM_HOMING (passive) and no piece placed (cal_ctl's rule) */
    bool fault;              /* any bit in egFaults */
    bool motor_busy;         /* motor moving or calibration mode active */
} rsv_ctx_t;

typedef struct {
    rsv_phase_t phase;
    uint32_t    phase_ms;
    bool        aborted;
} rservo_t;

void rservo_init(rservo_t *r);
/* One console command. May set *pulse (RESET gate only) for the caller to write to GP14. */
rsv_result_t rservo_command(rservo_t *r, act_logic_t *a, const rsv_ctx_t *ctx, uint8_t kind, uint16_t us,
                            uint32_t now_ms, act_pulse_t *pulse);
/* Every tick, AFTER act_logic_update(). Returns RSV_R_NONE, RSV_R_TEST_DONE or RSV_R_TEST_ABORTED. */
rsv_result_t rservo_update(rservo_t *r, act_logic_t *a, const rsv_ctx_t *ctx, const act_events_t *ev,
                           uint32_t now_ms, act_pulse_t *pulse);
/* A Supervisor gate command arrived: end the test first (closes the reset gate if needed). RSV_R_NONE if idle. */
rsv_result_t rservo_preempt(rservo_t *r, act_logic_t *a, uint32_t now_ms, act_pulse_t *pulse);
/* true while the test owns the reset gate: its AEVT_DONE events must not reach the Supervisor. */
bool rservo_owns_reset(const rservo_t *r);

const char *rsv_result_text(rsv_result_t res);
const char *rsv_phase_name(rsv_phase_t p);
const char *rsv_cmd_name(uint8_t kind);

#endif /* RSERVO_LOGIC_H */
