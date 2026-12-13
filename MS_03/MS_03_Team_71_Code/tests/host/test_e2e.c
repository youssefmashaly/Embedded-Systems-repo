/*
 * End-to-end event-flow test with FAKE QUEUES (no FreeRTOS on this host):
 * Buttons -> Supervisor (supervisor_logic + fsm) -> Motor (motion_safety) / Actuators (actuator_logic)
 * -> events back -> Supervisor -> fake camera. A simulated carriage moves when the motor duty > 0
 * and a simulated HC-SR04 publishes its position every 70 ms. Queue semantics mirror the firmware:
 * non-blocking sends that fail when full, a latest-only sonar slot, and a STOP notification flag.
 * This tests LOGIC and message flow only; it says nothing about real timing or hardware.
 */
#include "tiny_test.h"
#include "supervisor_logic.h"
#include "motion_safety.h"
#include "actuator_logic.h"
#include "rtos_config.h"
#include "tuning.h"
#include <math.h>

/* ---------------- fake queue ---------------- */
typedef struct { uint8_t buf[16][64]; unsigned cap, esz, head, n; uint32_t drops; bool jammed; } fq_t;
static void fq_init(fq_t *q, unsigned cap, unsigned esz) { memset(q, 0, sizeof *q); q->cap = cap; q->esz = esz; }
static bool fq_send(fq_t *q, const void *m)
{
    if (q->jammed || q->n >= q->cap) { q->drops++; return false; }
    memcpy(q->buf[(q->head + q->n) % q->cap], m, q->esz); q->n++; return true;
}
static bool fq_recv(fq_t *q, void *m)
{
    if (!q->n) return false;
    memcpy(m, q->buf[q->head], q->esz); q->head = (q->head + 1) % q->cap; q->n--; return true;
}

/* ---------------- the simulated system ---------------- */
typedef struct {
    uint32_t now;
    fq_t qButtons, qMotionCmd, qMotionEvt, qActCmd, qActEvt, qCamReq, qCamRes;
    uint32_t egFaults; bool gates_closed; bool stop_notify;
    sup_t sup; motion_safety_t ms; act_logic_t act; tone_seq_t tone;
    float x; sonar_sample_t sonar; bool sonar_present; uint32_t seq;
    bool raw_left, raw_right;
    uint32_t tones[TONE_KIND_COUNT];
    cam_req_t last_req; bool have_req;
    uint32_t max_duty_while_gate_open;
} sys_t;

static void sys_init(sys_t *s, float x0)
{
    memset(s, 0, sizeof *s);
    s->now = 1000;
    fq_init(&s->qButtons, QLEN_BUTTONS, sizeof(btn_event_t));
    fq_init(&s->qMotionCmd, QLEN_MOTION_CMD, sizeof(motion_cmd_t));
    fq_init(&s->qMotionEvt, QLEN_MOTION_EVT, sizeof(motion_evt_t));
    fq_init(&s->qActCmd, QLEN_ACTUATOR_CMD, sizeof(act_cmd_t));
    fq_init(&s->qActEvt, QLEN_ACTUATOR_EVT, sizeof(act_evt_t));
    fq_init(&s->qCamReq, QLEN_CAMERA_REQ, sizeof(cam_req_t));
    fq_init(&s->qCamRes, QLEN_CAMERA_RESULT, sizeof(cam_result_t));
    sup_init(&s->sup, s->now, 4242);
    ms_init(&s->ms, s->now, true);         /* test assumes calibration values were measured */
    act_logic_init(&s->act, s->now);
    (void)act_logic_calibrate_gate(&s->act, ACT_GATE_DROP, 1500, 1450);
    (void)act_logic_calibrate_gate(&s->act, ACT_GATE_RESET, 1500, 1550);
    s->sup.in.drop_servo_ready = s->sup.in.reset_servo_ready = true;
    tone_seq_init(&s->tone);
    s->gates_closed = true;
    s->x = x0;
}

static void motor_tick(sys_t *s)
{
    ms_inputs_t in = { 0 };
    in.now_ms = s->now; in.raw_left = s->raw_left; in.raw_right = s->raw_right;
    in.sonar_present = s->sonar_present; in.sonar_valid = s->sonar.valid; in.sonar_status = s->sonar.status;
    in.sonar_cm = s->sonar.cm; in.sonar_seq = s->sonar.sequence;
    in.sonar_age_ms = s->now - (uint32_t)(s->sonar.timestamp_us / 1000u);
    in.gates_closed = s->gates_closed; in.stop_now = s->stop_notify; s->stop_notify = false;
    in.ext_faults = s->egFaults;
    in.has_cmd = fq_recv(&s->qMotionCmd, &in.cmd);
    ms_outputs_t out; ms_step(&s->ms, &in, &out);
    s->egFaults |= out.new_faults;
    if (out.clear_faults) s->egFaults = 0;
    for (int i = 0; i < out.n_evt; i++) if (!fq_send(&s->qMotionEvt, &out.evt[i])) s->egFaults |= FAULT_QUEUE_FULL;
    /* carriage physics: 12 cm/s at cruise, proportional to duty */
    if (out.duty) s->x += (out.dir > 0 ? 1.0f : -1.0f) * 12.0f * ((float)out.duty / MOTOR_CRUISE_DUTY_PCT) * 0.005f;
    if (!s->gates_closed && out.duty > s->max_duty_while_gate_open) s->max_duty_while_gate_open = out.duty;
}

static void sonar_tick(sys_t *s)
{
    s->sonar.cm = s->x + US_HOME_RAW_CM; s->sonar.valid = 1; s->sonar.status = US_ST_OK;
    s->sonar.sequence = ++s->seq; s->sonar.timestamp_us = (uint64_t)s->now * 1000u; s->sonar_present = true;
}

static void act_tick(sys_t *s)
{
    act_cmd_t c; act_pulse_t p; act_events_t ev;
    while (fq_recv(&s->qActCmd, &c)) {
        if (c.op == ACT_OP_TONE) { s->tones[c.tone]++; tone_seq_start(&s->tone, (tone_kind_t)c.tone, s->now); continue; }
        act_cmd_result_t r = act_logic_command(&s->act, (act_op_t)c.op, s->now, &p);
        if (r == ACT_REFUSED_INTERLOCK || r == ACT_REFUSED_BAD_OP) s->egFaults |= FAULT_ACTUATOR;
    }
    act_logic_update(&s->act, s->now, &ev);
    act_evt_t e = { AEVT_DONE, 0, 0 };
    if (ev.opened[ACT_GATE_DROP])  { e.op = ACT_OP_OPEN_DROP;   fq_send(&s->qActEvt, &e); }
    if (ev.closed[ACT_GATE_DROP])  { e.op = ACT_OP_CLOSE_DROP;  fq_send(&s->qActEvt, &e); }
    if (ev.opened[ACT_GATE_RESET]) { e.op = ACT_OP_OPEN_RESET;  fq_send(&s->qActEvt, &e); }
    if (ev.closed[ACT_GATE_RESET]) { e.op = ACT_OP_CLOSE_RESET; fq_send(&s->qActEvt, &e); }
    s->gates_closed = act_logic_both_closed(&s->act);
}

static void sup_tick(sys_t *s)
{
    btn_event_t b; motion_evt_t me; act_evt_t ae; cam_result_t cr; sup_cmds_t c;
    while (fq_recv(&s->qButtons, &b)) sup_on_button(&s->sup, &b);
    while (fq_recv(&s->qMotionEvt, &me)) sup_on_motion_evt(&s->sup, &me);
    while (fq_recv(&s->qActEvt, &ae)) sup_on_act_evt(&s->sup, &ae);
    while (fq_recv(&s->qCamRes, &cr)) if (sup_on_cam_result(&s->sup, &cr)) break;
    sup_step(&s->sup, s->now, s->egFaults, &c);
    if (c.stop_now) s->stop_notify = true;
    if (c.stop_now && s->sup.out.state == FSM_FAULT && s->egFaults == 0) s->egFaults |= FAULT_SUPERVISOR;
    if (c.has_motion_cmd) fq_send(&s->qMotionCmd, &c.motion_cmd);
    if (c.has_cam_req && fq_send(&s->qCamReq, &c.cam_req)) { s->have_req = true; }
    cam_req_t rq; while (fq_recv(&s->qCamReq, &rq)) s->last_req = rq;      /* the fake camera task takes it */
    for (int i = 0; i < c.n_act; i++) { if (fq_send(&s->qActCmd, &c.act[i])) sup_act_sent(&s->sup, c.act[i].op); else break; }
}

/* one 5 ms system tick, tasks in priority order */
static void sys_tick(sys_t *s)
{
    s->now += 5;
    motor_tick(s);
    if (s->now % PERIOD_SONAR_MS == 0) sonar_tick(s);
    if (s->now % PERIOD_SUPERVISOR_MS == 0) sup_tick(s);
    if (s->now % PERIOD_ACTUATORS_MS == 0) act_tick(s);
}
static void run(sys_t *s, uint32_t ms) { for (uint32_t t = 0; t < ms; t += 5) sys_tick(s); }
static void press(sys_t *s, uint8_t id)
{
    btn_event_t e = { id, BTN_EV_PRESS, s->now }; fq_send(&s->qButtons, &e);
    btn_event_t r = { id, BTN_EV_RELEASE, s->now }; fq_send(&s->qButtons, &r);
    run(s, 20);
}
static fsm_state_t st(const sys_t *s) { return s->sup.f.state; }
static bool wait_state(sys_t *s, fsm_state_t want, uint32_t max_ms)
{
    for (uint32_t t = 0; t < max_ms; t += 5) { if (st(s) == want) return true; sys_tick(s); }
    return st(s) == want;
}
static void reply(sys_t *s, uint32_t req, uint32_t session, uint8_t result)
{
    cam_result_t r = { req, session, result, "test" }; fq_send(&s->qCamRes, &r); run(s, 20);
}

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    sys_t s;

    /* ===== A: full game to WIN ===== */
    sys_init(&s, 0.0f);
    CHECK(wait_state(&s, FSM_IDLE, 1000), "boot: HOMING -> IDLE once the sonar gives a position");
    press(&s, BTN_DROP);
    CHECK(s.sup.last_blocked == FSM_BLOCK_NO_COLUMN, "Drop before choosing a column refused");
    for (int col = 1; col <= 3; col++) {
        press(&s, (uint8_t)(BTN_COL1 + col - 1));
        CHECK(st(&s) == FSM_MOVING, "column press -> MOVING");
        press(&s, BTN_DROP);
        CHECK(s.sup.last_blocked == FSM_BLOCK_MOVING || s.sup.last_blocked == FSM_BLOCK_NOT_ALIGNED,
              "Drop while moving / not yet aligned refused");
        CHECK(wait_state(&s, FSM_READY, 8000), "carriage aligned (motor verified) -> READY");
        CHECK(fabsf(s.x - ms_column_target_cm(col)) <= MOTION_ALIGN_TOLERANCE_CM, "simulated carriage within tolerance");
        for (int k = 0; k < 3; k++) {
            uint8_t before = s.sup.out.counts[col - 1];
            press(&s, BTN_DROP);
            CHECK(st(&s) == FSM_DROP_OPENING && s.sup.out.counts[col - 1] == before, "drop accepted, not yet counted");
            fsm_state_t want = (col == 3 && k == 2) ? FSM_FULL : FSM_READY;
            CHECK(wait_state(&s, want, DROP_SERVO_TRAVEL_MS * 2 + DROP_HOLD_MS + 500), "drop cycle completes");
            CHECK(s.sup.out.counts[col - 1] == before + 1, "counted exactly once after the gate closed");
        }
        if (col == 1) {
            press(&s, BTN_DROP);
            CHECK(s.sup.last_blocked == FSM_BLOCK_COLUMN_FULL && s.sup.out.counts[0] == 3, "4th drop rejected");
        }
    }
    CHECK(s.max_duty_while_gate_open == 0, "motor never powered while a gate was not closed");
    CHECK(s.sup.out.total == 9 && st(&s) == FSM_FULL, "[3,3,3] -> FULL");
    press(&s, BTN_CONFIRM);
    CHECK(st(&s) == FSM_VALIDATING && s.have_req && s.last_req.session_id == 4242, "confirm -> request with session id");
    reply(&s, s.last_req.request_id, 999, CAM_VALID);
    CHECK(st(&s) == FSM_VALIDATING && s.sup.stale_results_ignored == 1, "VALID from another session ignored");
    reply(&s, s.last_req.request_id + 1, 4242, CAM_VALID);
    CHECK(st(&s) == FSM_VALIDATING, "VALID with a stale request id ignored");
    reply(&s, s.last_req.request_id, 4242, CAM_VALID);
    CHECK(st(&s) == FSM_WIN && s.tones[TONE_WIN] == 1, "matching VALID -> WIN + win tone command");

    /* ===== B: TIMEOUT / ERROR never WIN; INVALID -> lose + reset ===== */
    s.sup.f.state = FSM_FULL;   /* reuse the full board */
    uint32_t tones_before = 0;
    for (int k = 0; k < TONE_KIND_COUNT; k++) tones_before += s.tones[k];
    press(&s, BTN_CONFIRM);
    reply(&s, s.last_req.request_id, 4242, CAM_TIMEOUT);
    CHECK(st(&s) == FSM_CAMERA_ERROR && s.tones[TONE_WIN] == 1, "camera TIMEOUT -> CAMERA_ERROR, no win");
    press(&s, BTN_CONFIRM);
    reply(&s, s.last_req.request_id, 4242, CAM_ERROR);
    CHECK(st(&s) == FSM_CAMERA_ERROR, "camera ERROR -> CAMERA_ERROR");
    press(&s, BTN_CONFIRM);
    run(&s, VALIDATION_TIMEOUT_MS + 50);
    CHECK(st(&s) == FSM_CAMERA_ERROR, "no answer at all -> CAMERA_ERROR after the validation timeout");
    {
        uint32_t tones_after = 0;
        for (int k = 0; k < TONE_KIND_COUNT; k++) tones_after += s.tones[k];
        CHECK(tones_after == tones_before + 3 && s.tones[TONE_CAMERA] == 3,
              "camera TIMEOUT / ERROR / no answer: three camera-error tones");
    }
    press(&s, BTN_CONFIRM);
    reply(&s, s.last_req.request_id, 4242, CAM_INVALID);
    CHECK(st(&s) == FSM_RESET_OPENING && s.tones[TONE_LOSE] == 1, "INVALID -> lose tone + reset gate opens");
    CHECK(wait_state(&s, FSM_IDLE, RESET_SERVO_TRAVEL_MS * 2 + RESET_HOLD_MS + 500) && s.sup.out.total == 0,
          "reset: open, hold, close -> counters [0,0,0], new game");

    /* ===== C: full command queue never causes motion ===== */
    sys_init(&s, 0.0f);
    wait_state(&s, FSM_IDLE, 1000);
    s.qMotionCmd.jammed = true;              /* every send fails, as if the queue stayed full */
    press(&s, BTN_COL2);
    float x0 = s.x;
    run(&s, 1000);
    CHECK(fabsf(s.x - x0) < 0.01f, "move command dropped by a full queue: carriage never moves");
    CHECK(s.qMotionCmd.drops >= 1, "the move command really was dropped");
    CHECK(wait_state(&s, FSM_FAULT, FSM_MOVE_TIMEOUT_MS + 100) && s.ms.duty == 0,
          "FSM never sees MOVING/ALIGNED -> move timeout -> FAULT, motor still off");

    /* ===== D: limit hit mid-move -> FAULT, explicit 2-step recovery ===== */
    sys_init(&s, 0.0f);
    wait_state(&s, FSM_IDLE, 1000);
    press(&s, BTN_COL3);
    run(&s, 200);
    s.raw_right = true; run(&s, 20); s.raw_right = false;
    CHECK(st(&s) == FSM_FAULT && (s.egFaults & FAULT_LIMIT_RIGHT) && s.ms.duty == 0, "right limit mid-move -> FAULT, PWM 0");
    press(&s, BTN_COL1);
    CHECK(s.ms.duty == 0 && s.ms.st == MS_FAULT_LATCHED, "no motion while latched");
    run(&s, MOTOR_REVERSE_DEADTIME_MS + 50);
    press(&s, BTN_START_OVER);
    run(&s, 30);
    CHECK(s.egFaults == 0 && st(&s) == FSM_FAULT, "first Start Over: motor approves clear, FSM still FAULT (acknowledge)");
    press(&s, BTN_START_OVER);
    CHECK(st(&s) == FSM_RESET_OPENING, "second Start Over -> reset sequence");
    CHECK(wait_state(&s, FSM_IDLE, 6000), "after reset + re-homing -> IDLE");

    /* ===== E: gate fault (interlock) is latched system-wide ===== */
    sys_init(&s, 0.0f);
    wait_state(&s, FSM_IDLE, 1000);
    act_cmd_t o1 = { ACT_OP_OPEN_DROP, 0 }, o2 = { ACT_OP_OPEN_RESET, 0 };
    fq_send(&s.qActCmd, &o1); fq_send(&s.qActCmd, &o2); run(&s, 30);
    CHECK((s.egFaults & FAULT_ACTUATOR) && st(&s) == FSM_FAULT, "both-gates-open attempt -> ACTUATOR fault, FSM FAULT");
    CHECK(act_logic_pos(&s.act, ACT_GATE_RESET) == GATE_CLOSED, "the second gate never opened");
    TT_END("test_e2e");
}
