/*
 * stage_a_main.c - STAGE A (non-RTOS) integrated firmware for the Pico W.
 * Purpose: prove that every module and pin compiles and initialises together on pico_w
 * before the FreeRTOS conversion (Stage B). It is a cooperative 1 ms super-loop.
 *
 * Honest limits of Stage A: the motor-positioning controller is NOT integrated yet, so the motor
 * stays OFF and the FSM stays in HOMING (position never established) - no column move can start.
 * No mock alignment is used. Buttons, gates (via FSM), sonar and limits are real and printed.
 */
#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/cyw43_arch.h"

#include "pins.h"
#include "tuning.h"
#include "hal.h"
#include "debounce.h"
#include "fsm.h"
#include "actuator_logic.h"

static volatile bool s_echo_done;
static void on_echo(void) { s_echo_done = true; }

int main(void)
{
    hal_motor_init();                 /* FIRST: PWM 0 before anything else */
    hal_limits_init();
    hal_servo_init();                 /* both gates commanded CLOSED */
    hal_buzzer_init();                /* gated: GP19 untouched unless enabled */
    hal_buttons_init();
    stdio_init_all();
    hal_echo_init(on_echo);
    int wifi_rc = cyw43_arch_init();  /* radio bring-up only (no connection in Stage A) */

    uint32_t now = to_ms_since_boot(get_absolute_time());
    debounce_t deb[6];
    uint8_t raw = hal_buttons_raw_pressed();
    for (int i = 0; i < 6; i++) debounce_init(&deb[i], (raw >> i) & 1u, now);

    fsm_t f; fsm_inputs_t in = {0}; fsm_outputs_t out = {0};
    fsm_init(&f, now);
    act_logic_t act; act_logic_init(&act, now);
    in.drop_gate_closed = in.reset_gate_closed = true;
    bool prev_drop_open = false, prev_reset_open = false;

    uint32_t next_ping = now, ping_started = 0, next_print = now + 1000;
    bool ping_active = false;
    float last_cm = -1.0f;
    const char *sonar = "WAITING";

    for (;;) {
        now = to_ms_since_boot(get_absolute_time());

        /* buttons -> events */
        raw = hal_buttons_raw_pressed();
        for (int i = 0; i < 6; i++) {
            if (debounce_update(&deb[i], (raw >> i) & 1u, now, BUTTON_DEBOUNCE_MS) == DEBOUNCE_PRESSED) {
                if (i < 3) in.col_pressed[i] = true;
                else if (i == 3) in.drop_pressed = true;
                else if (i == 4) in.confirm_pressed = true;
                else in.start_over_pressed = true;
            }
        }

        /* sonar (IRQ timestamps, polled completion) */
        if (!ping_active && (int32_t)(now - next_ping) >= 0 && !hal_echo_line_high()) {
            s_echo_done = false;
            ping_active = hal_echo_arm_and_trigger();
            ping_started = now;
            next_ping = now + US_PING_PERIOD_MS;
        } else if (ping_active && (s_echo_done || now - ping_started >= US_ECHO_WAIT_MS)) {
            if (!s_echo_done) hal_echo_disarm();
            hal_echo_capture_t c; hal_echo_read(&c);
            ping_active = false;
            if (c.got_rise && c.got_fall) {
                float cm = (float)(c.fall_us - c.rise_us) * US_SOUND_CM_PER_US / 2.0f;
                sonar = (cm >= US_MIN_CM && cm <= US_MAX_CM) ? "OK" : "OUT_OF_RANGE";
                last_cm = cm;
            } else {
                sonar = c.got_rise ? "TIMEOUT" : "NO_ECHO";
            }
        }

        /* motion: NOT integrated in Stage A -> motor off, never homed */
        hal_motor_off();
        in.motion_moving = false; in.aligned_column = 0; in.motion_fault = false; in.motion_homed = false;

        /* gates */
        act_events_t ev; act_logic_update(&act, now, &ev);
        if (ev.opened[ACT_GATE_DROP])  { in.drop_gate_opened = true; }
        if (ev.closed[ACT_GATE_DROP])  { in.drop_gate_closed = true; }
        if (ev.opened[ACT_GATE_RESET]) { in.reset_gate_opened = true; }
        if (ev.closed[ACT_GATE_RESET]) { in.reset_gate_closed = true; }

        in.now_ms = now;
        fsm_step(&f, &in, &out);
        in.col_pressed[0] = in.col_pressed[1] = in.col_pressed[2] = false;
        in.drop_pressed = in.confirm_pressed = in.start_over_pressed = false;

        if (out.drop_gate_open != prev_drop_open || out.reset_gate_open != prev_reset_open) {
            act_pulse_t p;
            act_op_t ops[2] = {
                out.drop_gate_open  ? ACT_OP_OPEN_DROP  : ACT_OP_CLOSE_DROP,
                out.reset_gate_open ? ACT_OP_OPEN_RESET : ACT_OP_CLOSE_RESET };
            for (int k = 0; k < 2; k++) {        /* closes are applied before opens by logic order */
                if (act_logic_command(&act, ops[k], now, &p) == ACT_ACCEPTED && p.set)
                    hal_servo_set_us(p.gate == ACT_GATE_DROP ? HAL_GATE_DROP : HAL_GATE_RESET, p.pulse_us);
            }
            in.drop_gate_opened  = act_logic_pos(&act, ACT_GATE_DROP)  == GATE_OPEN;
            in.drop_gate_closed  = act_logic_pos(&act, ACT_GATE_DROP)  == GATE_CLOSED;
            in.reset_gate_opened = act_logic_pos(&act, ACT_GATE_RESET) == GATE_OPEN;
            in.reset_gate_closed = act_logic_pos(&act, ACT_GATE_RESET) == GATE_CLOSED;
            prev_drop_open = out.drop_gate_open; prev_reset_open = out.reset_gate_open;
        }

        if (out.message) printf("[FSM] %s (%s)\n", out.message, fsm_state_name(out.state));
        if ((int32_t)(now - next_print) >= 0) {
            next_print += 1000;
            printf("[STAGE-A] state=%s counts=[%u,%u,%u] sonar=%s %.1fcm limR=%d limL=%d wifi_init=%d "
                   "servo_inits=%lu (motion NOT integrated: motor OFF)\n",
                   fsm_state_name(out.state), out.counts[0], out.counts[1], out.counts[2], sonar,
                   (double)last_cm, hal_limit_right_raw(), hal_limit_left_raw(), wifi_rc,
                   (unsigned long)hal_servo_init_count());
        }
        sleep_ms(1);
    }
}
