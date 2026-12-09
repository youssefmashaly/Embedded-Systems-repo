/*
 * supervisor_logic.h - the SupervisorFSM task's logic without the RTOS (host-testable with fake queues).
 * It turns queue messages into fsm_inputs_t, runs fsm_step(), and turns fsm_outputs_t into commands.
 * The SupervisorFSM task is the ONLY writer of the fsm_t, the counters and the game rules.
 *
 * Mirrors kept here (from events only):
 *   motion: moving / aligned column / homed   (MEVT_MOVING, ALIGNED, STOPPED, HOMED, FAULT...)
 *   gates : opened / closed per gate          (AEVT_DONE; "in transit" after a command is sent)
 * Camera results are accepted only for THIS boot's session id; request-id matching is in fsm.c.
 */
#ifndef SUPERVISOR_LOGIC_H
#define SUPERVISOR_LOGIC_H
#include <stdbool.h>
#include <stdint.h>
#include "fsm.h"
#include "rtos_msgs.h"

typedef struct {
    fsm_t         f;
    fsm_inputs_t  in;
    fsm_outputs_t out;
    uint32_t      session_id;
    bool          drop_cmd_open, reset_cmd_open;   /* last gate command actually SENT */
    uint32_t      drop_close_ms, reset_close_ms;   /* when the last CLOSE was SENT (FAULT re-send pacing) */
    uint32_t      stale_results_ignored;
    uint32_t      change_seq;
    uint8_t       last_cam_result;
    uint32_t      btn_events;
    fsm_block_t   last_blocked;
    const char   *last_message;    /* sticky: last FSM message (string literal), for the 250 ms status stream */    /* sticky: last refused press, kept until the next press (status/UI) */
} sup_t;

#define SUP_MAX_ACT 3
typedef struct {
    bool         stop_now;                 /* xTaskNotify STOP to the motor task          */
    bool         has_motion_cmd;
    motion_cmd_t motion_cmd;               /* MOVE / CLEAR_FAULT (STOP goes as notify)    */
    bool         has_cam_req;
    cam_req_t    cam_req;
    uint8_t      n_act;
    act_cmd_t    act[SUP_MAX_ACT];         /* gate ops (closes first) + optional tone     */
} sup_cmds_t;

void sup_init(sup_t *s, uint32_t now_ms, uint32_t session_id);
void sup_on_button(sup_t *s, const btn_event_t *e);
void sup_on_motion_evt(sup_t *s, const motion_evt_t *e);
void sup_on_act_evt(sup_t *s, const act_evt_t *e);
/* Returns false (and counts it) if the result belongs to another session; only one result per step. */
bool sup_on_cam_result(sup_t *s, const cam_result_t *r);
void sup_step(sup_t *s, uint32_t now_ms, uint32_t fault_bits, sup_cmds_t *c);
/* The task reports which gate command was really queued (a full queue -> retried next step). */
void sup_act_sent(sup_t *s, uint8_t op);
/* A tone request (Diagnostics "b" test) to be forwarded to the Actuators task. */
void sup_request_tone(sup_cmds_t *c, uint8_t tone_kind);

#endif
