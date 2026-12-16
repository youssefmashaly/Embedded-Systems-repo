/* hal_echo.c - HC-SR04 trigger + echo edge timestamps.
 *
 * CAPTURE METHOD (TEAM71_ECHO_CAPTURE = ECHO_CAPTURE_GPIO_IRQ, the only one implemented):
 * a minimal GPIO edge ISR records time_us_64() on the rising and the falling edge and then calls
 * the registered notify function (RTOS build: vTaskNotifyGiveFromISR + portYIELD_FROM_ISR).
 * PIO capture would be more jitter-immune, but the IRQ route is the documented baseline, is far
 * simpler to review, and its error is bounded by IRQ latency (see docs/RTOS_ARCHITECTURE.md).
 *
 * PICO W TRAP: the CYW43 driver already owns a GPIO IRQ handler (raw handler on its host-wake pin,
 * pico_cyw43_driver/cyw43_driver.c). gpio_set_irq_enabled_with_callback() would install the single
 * "default" callback; we instead add our own RAW handler for the echo pin mask only, so both
 * handlers coexist on IO_IRQ_BANK0.
 *
 * The trigger pulse is ended by a one-shot hardware alarm callback (no busy-wait in the task).
 */
#include "hal.h"
#include "pins.h"
#include "tuning.h"

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "pico/time.h"

#define ECHO_CAPTURE_GPIO_IRQ 1
#define ECHO_CAPTURE_PIO      2
#ifndef TEAM71_ECHO_CAPTURE
#define TEAM71_ECHO_CAPTURE ECHO_CAPTURE_GPIO_IRQ
#endif
#if TEAM71_ECHO_CAPTURE != ECHO_CAPTURE_GPIO_IRQ
#error "Only ECHO_CAPTURE_GPIO_IRQ is implemented"
#endif

/* Written by the ISR, read by the Ultrasonic task only after the ISR disarmed itself (falling
 * edge) or after hal_echo_disarm() (which masks the edge IRQ first). Single writer at a time. */
static volatile bool     s_armed, s_got_rise, s_got_fall;
static volatile uint64_t s_rise_us, s_fall_us;
static volatile uint32_t s_isr_count, s_isr_max_us;
static hal_echo_notify_fn s_notify;

static void __not_in_flash_func(echo_isr)(void)
{
    uint32_t ev = gpio_get_irq_event_mask(PIN_US_ECHO) & (GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL);
    if (!ev) return;                              /* not ours (raw handler is shared) */
    uint64_t t = time_us_64();
    gpio_acknowledge_irq(PIN_US_ECHO, ev);
    s_isr_count++;
    if (s_armed) {
        if ((ev & GPIO_IRQ_EDGE_RISE) && !s_got_rise) { s_rise_us = t; s_got_rise = true; }
        if ((ev & GPIO_IRQ_EDGE_FALL) && s_got_rise) {
            s_fall_us = t; s_got_fall = true; s_armed = false;
            if (s_notify) s_notify();
        }
    }
    uint32_t body = (uint32_t)(time_us_64() - t);
    if (body > s_isr_max_us) s_isr_max_us = body;
}

void hal_echo_init(hal_echo_notify_fn on_echo_done)
{
    s_notify = on_echo_done;
    gpio_init(PIN_US_TRIG);
    gpio_put(PIN_US_TRIG, 0);
    gpio_set_dir(PIN_US_TRIG, GPIO_OUT);
    gpio_init(PIN_US_ECHO);
    gpio_set_dir(PIN_US_ECHO, GPIO_IN);
    gpio_disable_pulls(PIN_US_ECHO);              /* external divider defines the level */
    s_armed = false;
    gpio_add_raw_irq_handler_masked(1u << PIN_US_ECHO, echo_isr);
    gpio_set_irq_enabled(PIN_US_ECHO, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, true);
    irq_set_enabled(IO_IRQ_BANK0, true);
}

bool hal_echo_line_high(void) { return gpio_get(PIN_US_ECHO) != 0; }

static int64_t trig_off_cb(alarm_id_t id, void *user)
{
    (void)id; (void)user;
    gpio_put(PIN_US_TRIG, 0);
    return 0;                                     /* one-shot */
}

bool hal_echo_arm_and_trigger(void)
{
    /* A late edge from the previous ping must never become the rise of this ping.
     * The task also checks ECHO, but it can change between that check and arming. */
    if (gpio_get(PIN_US_ECHO)) return false;
    gpio_acknowledge_irq(PIN_US_ECHO, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL);
    s_got_rise = false;
    s_got_fall = false;
    s_armed = true;
    gpio_put(PIN_US_TRIG, 1);
    alarm_id_t a = add_alarm_in_us(US_TRIGGER_US, trig_off_cb, NULL, true);
    if (a < 0) {                                  /* no alarm slot: abort this ping safely */
        gpio_put(PIN_US_TRIG, 0);
        s_armed = false;
        return false;
    }
    return true;
}

void hal_echo_disarm(void)
{
    gpio_set_irq_enabled(PIN_US_ECHO, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, false);
    s_armed = false;
    gpio_acknowledge_irq(PIN_US_ECHO, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL);
    gpio_set_irq_enabled(PIN_US_ECHO, GPIO_IRQ_EDGE_RISE | GPIO_IRQ_EDGE_FALL, true);
    gpio_put(PIN_US_TRIG, 0);
}

void hal_echo_read(hal_echo_capture_t *c)
{
    c->got_rise = s_got_rise;
    c->got_fall = s_got_fall;
    c->rise_us  = s_rise_us;
    c->fall_us  = s_fall_us;
}

uint32_t hal_echo_isr_count(void)  { return s_isr_count; }
uint32_t hal_echo_isr_max_us(void) { return s_isr_max_us; }
