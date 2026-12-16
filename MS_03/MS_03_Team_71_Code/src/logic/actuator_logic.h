/*
 * actuator_logic.h - PURE logic for the two gates and the tone sequencer (host-tested).
 *
 * Gates: CLOSED -> OPENING -(travel estimate)-> OPEN -> CLOSING -(travel estimate)-> CLOSED.
 * "OPEN"/"CLOSED" are TIME ESTIMATES (SG90 has no position feedback), never measured positions.
 * Interlock: a gate may only start opening while the OTHER gate is CLOSED (never both open).
 * The hold time (5 s drop / 3 s reset) is a game rule and lives in the FSM, not here.
 */
#ifndef ACTUATOR_LOGIC_H
#define ACTUATOR_LOGIC_H

#include <stdbool.h>
#include <stdint.h>

typedef enum { ACT_GATE_RESET = 0, ACT_GATE_DROP = 1, ACT_GATE_COUNT } act_gate_t;
typedef enum { GATE_CLOSED = 0, GATE_OPENING, GATE_OPEN, GATE_CLOSING } gate_pos_t;

typedef enum {
    ACT_OP_NONE = 0,
    ACT_OP_OPEN_DROP, ACT_OP_CLOSE_DROP, ACT_OP_OPEN_RESET, ACT_OP_CLOSE_RESET,
    ACT_OP_TONE,
    ACT_OP_COUNT
} act_op_t;

typedef enum { ACT_ACCEPTED = 0, ACT_NOOP, ACT_REFUSED_INTERLOCK, ACT_REFUSED_BAD_OP,
               ACT_REFUSED_UNCALIBRATED } act_cmd_result_t;

typedef struct { gate_pos_t pos; uint32_t since_ms; } act_gate_state_t;
typedef struct {
    act_gate_state_t g[ACT_GATE_COUNT];
    uint16_t reset_closed_us, reset_open_us;
    uint16_t drop_closed_us, drop_open_us;
    bool calibrated[ACT_GATE_COUNT];           /* operator marks both endpoints before game opening */
} act_logic_t;

typedef struct { bool set; act_gate_t gate; uint16_t pulse_us; } act_pulse_t;
typedef struct { bool opened[ACT_GATE_COUNT]; bool closed[ACT_GATE_COUNT]; } act_events_t;

void act_logic_init(act_logic_t *a, uint32_t now_ms);   /* logical gates CLOSED; GP14 PWM remains OFF */
act_cmd_result_t act_logic_command(act_logic_t *a, act_op_t op, uint32_t now_ms, act_pulse_t *pulse);
void act_logic_update(act_logic_t *a, uint32_t now_ms, act_events_t *ev);
bool act_logic_both_closed(const act_logic_t *a);
gate_pos_t act_logic_pos(const act_logic_t *a, act_gate_t g);
/* RESET gate (GP14) pulses only; the DROP gate always uses DROP_SERVO_*_US. Both values must lie inside
 * RESET_SERVO_MIN_SAFE_US..RESET_SERVO_MAX_SAFE_US, else false and nothing changes. RAM only (never in flash).
 * The new value is used by the NEXT gate command (no pulse is emitted here). */
bool act_logic_set_reset_pulses(act_logic_t *a, uint16_t closed_us, uint16_t open_us);
uint16_t act_logic_reset_closed_us(const act_logic_t *a);
uint16_t act_logic_reset_open_us(const act_logic_t *a);
uint16_t act_logic_drop_closed_us(const act_logic_t *a);
uint16_t act_logic_drop_open_us(const act_logic_t *a);
/* Drop pulse to output `hold_ms` into the open hold: OPEN, or a short back-off toward CLOSED
 * during each re-open kick (DROP_KICK_* in tuning.h). Always between open_us and closed_us. */
uint16_t act_drop_kick_pulse_us(uint16_t open_us, uint16_t closed_us, uint32_t hold_ms);
/* Drop pulse `since_close_ms` after a CLOSE command: CLOSED, or CLOSED pushed DROP_CLOSE_PUSH_US
 * further away from OPEN during each close push (DROP_CLOSE_PUSH_* in tuning.h). */
uint16_t act_drop_close_push_us(uint16_t open_us, uint16_t closed_us, uint32_t since_close_ms);
bool act_logic_calibrate_gate(act_logic_t *a, act_gate_t gate, uint16_t closed_us, uint16_t open_us);
bool act_logic_gate_calibrated(const act_logic_t *a, act_gate_t gate);
const char *act_op_name(act_op_t op);
const char *gate_pos_name(gate_pos_t p);

/* ---- Tone sequencer (non-blocking; frequency applied by the Actuators task if the gate is on) ---- */
typedef enum { TONE_NONE = 0, TONE_WIN, TONE_LOSE, TONE_FAULT, TONE_TEST, TONE_CAMERA, TONE_KIND_COUNT } tone_kind_t;
typedef struct { uint16_t hz; uint16_t ms; } tone_step_t;
typedef struct {
    const tone_step_t *steps;
    uint8_t  n, idx;
    uint32_t step_start_ms;
    bool     active;
    tone_kind_t kind;
} tone_seq_t;

void tone_seq_init(tone_seq_t *t);
void tone_seq_start(tone_seq_t *t, tone_kind_t kind, uint32_t now_ms);   /* replaces any running one */
/* Returns true when the output must change; *hz = new frequency (0 = silent). */
bool tone_seq_update(tone_seq_t *t, uint32_t now_ms, uint32_t *hz);
const char *tone_kind_name(tone_kind_t k);

#endif /* ACTUATOR_LOGIC_H */
