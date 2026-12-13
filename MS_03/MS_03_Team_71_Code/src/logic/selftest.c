/* selftest.c - R4 self-test verdicts (pure; see selftest.h). Reads an input snapshot, writes rows. */
#include "selftest.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

bool st_heap_initialized(size_t free_bytes, size_t successful_allocations)
{
    /* heap_4 leaves both at zero until its first pvPortMalloc call. Once it
     * initializes, free is positive or a successful allocation was recorded. */
    return free_bytes != 0 || successful_allocations != 0;
}

const char *st_verdict_name(int v)
{
    switch (v) {
    case ST_PASS: return "PASS";
    case ST_FAIL: return "FAIL";
    case ST_NOT_VERIFIED: return "NOT VERIFIED";
    default: return "?";
    }
}

static const char *nz(const char *s) { return s ? s : "?"; }

static void row(st_report_t *r, const char *item, st_verdict_t v, const char *fmt, ...)
{
    if (r->n >= ST_MAX_ROWS) return;
    st_row_t *w = &r->row[r->n++];
    snprintf(w->item, sizeof w->item, "%s", item);
    w->verdict = (uint8_t)v;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(w->detail, sizeof w->detail, fmt, ap);
    va_end(ap);
    if (v == ST_PASS) r->pass++;
    else if (v == ST_FAIL) r->fail++;
    else r->not_verified++;
}

static bool within_budget(uint32_t part, uint32_t whole)
{
    return whole > 0 && (uint64_t)part * 100u >= (uint64_t)whole * ST_BUDGET_PERCENT;
}

static void limit_row(st_report_t *r, const st_input_t *in, const char *item, bool high)
{
    if (!in->have_motor) { row(r, item, ST_NOT_VERIFIED, "no motor status yet"); return; }
    if (!high) row(r, item, ST_PASS, "LOW: switch closed to GND (healthy at rest)");
    else       row(r, item, ST_FAIL, "HIGH: pressed, open or disconnected (fine only if the carriage sits on it)");
}

void st_evaluate(const st_input_t *in, st_report_t *out)
{
    memset(out, 0, sizeof *out);
    char item[24];

    for (int i = 0; i < ST_TASKS; i++) {
        snprintf(item, sizeof item, "task %s", nz(in->task_name[i]));
        if (!in->task_exists[i]) row(out, item, ST_FAIL, "task missing or deleted");
        else if (in->hb_age_ms[i] > in->hb_max_age_ms[i])
            row(out, item, ST_FAIL, "heartbeat %lu ms old (max %lu ms)", (unsigned long)in->hb_age_ms[i],
                (unsigned long)in->hb_max_age_ms[i]);
        else
            row(out, item, ST_PASS, "alive, heartbeat %lu ms old (max %lu ms)", (unsigned long)in->hb_age_ms[i],
                (unsigned long)in->hb_max_age_ms[i]);
    }
    for (int i = 0; i < ST_TASKS; i++) {
        snprintf(item, sizeof item, "stack %s", nz(in->task_name[i]));
        uint32_t f = in->stack_free_words[i], t = in->stack_words[i];
        unsigned pct = t ? (unsigned)((uint64_t)f * 100u / t) : 0u;
        row(out, item, within_budget(f, t) ? ST_PASS : ST_FAIL, "min free %lu of %lu words (%u %%, need >= %u %%)",
            (unsigned long)f, (unsigned long)t, pct, ST_BUDGET_PERCENT);
    }
    if (!in->heap_initialized) {
        row(out, "heap", ST_NOT_VERIFIED, "heap_4 not initialized; no dynamic allocation yet (%lu B reserved)",
            (unsigned long)in->heap_total);
    } else {
        unsigned pct = in->heap_total ? (unsigned)((uint64_t)in->heap_min_ever_free * 100u / in->heap_total) : 0u;
        row(out, "heap", within_budget(in->heap_min_ever_free, in->heap_total) ? ST_PASS : ST_FAIL,
            "free %lu, min ever free %lu of %lu B (%u %%, need >= %u %%)", (unsigned long)in->heap_free,
            (unsigned long)in->heap_min_ever_free, (unsigned long)in->heap_total, pct, ST_BUDGET_PERCENT);
    }

    limit_row(out, in, "limit GP18 (right)", in->limit_right_high);

    if (!in->have_sonar) row(out, "sonar", ST_FAIL, "no sample yet (echo wiring, 5 V supply, divider)");
    else if (in->sonar_age_ms > in->sonar_stale_ms)
        row(out, "sonar", ST_FAIL, "last sample %lu ms old (stale after %lu ms), status %s",
            (unsigned long)in->sonar_age_ms, (unsigned long)in->sonar_stale_ms, nz(in->sonar_status));
    else if (!in->sonar_valid)
        row(out, "sonar", ST_FAIL, "invalid: %s (age %lu ms)", nz(in->sonar_status), (unsigned long)in->sonar_age_ms);
    else
        row(out, "sonar", ST_PASS, "%.1f cm, age %lu ms (distance correctness: check with a ruler)",
            (double)in->sonar_cm, (unsigned long)in->sonar_age_ms);

    for (int i = 0; i < ST_BUTTONS; i++) {
        snprintf(item, sizeof item, "button %s", nz(in->button_name[i]));
        if (in->buttons_pressed & (1u << i))
            row(out, item, ST_FAIL, "reads PRESSED (LOW): stuck, shorted, or someone is pressing it");
        else
            row(out, item, ST_NOT_VERIFIED, "reads released (HIGH); press it and watch `rtos` / [S] lines");
    }

    if (!in->have_cal) row(out, "calibration", ST_NOT_VERIFIED, "no status from the motor task yet");
    else if (in->cal_mode_active) row(out, "calibration", ST_FAIL, "calibration mode ON: finish with `cal save` or `cal abort`");
    else if (in->cal_valid) row(out, "calibration", ST_PASS, "VALID (%s)", nz(in->cal_reason));
    else row(out, "calibration", ST_FAIL, "INVALID(%s): the motor will not move; see CALIBRATION_RUNBOOK",
             nz(in->cal_reason));

    if (!in->wifi_used) {
        row(out, "wifi configured", ST_NOT_VERIFIED, "not used (link %s)", nz(in->link_mode));
        row(out, "wifi joined", ST_NOT_VERIFIED, "not used (link %s)", nz(in->link_mode));
        row(out, "tcp to laptop", ST_NOT_VERIFIED, "not used (link %s)", nz(in->link_mode));
    } else {
        if (in->wifi_configured) row(out, "wifi configured", ST_PASS, "yes (%s)", nz(in->wifi_reason));
        else row(out, "wifi configured", ST_FAIL, "NOT CONFIGURED (%s): see WIFI_SETUP", nz(in->wifi_reason));
        if (!in->wifi_configured) {
            row(out, "wifi joined", ST_NOT_VERIFIED, "Wi-Fi not configured");
            row(out, "tcp to laptop", ST_NOT_VERIFIED, "Wi-Fi not configured");
        } else {
            if (in->wifi_joined) row(out, "wifi joined", ST_PASS, "joined (%s)", nz(in->camlink_state));
            else row(out, "wifi joined", ST_FAIL, "not joined (%s); retry in 30 s or run `wifi test`", nz(in->camlink_state));
            if (in->tcp_up) row(out, "tcp to laptop", ST_PASS, "connected (%s)", nz(in->camlink_state));
            else row(out, "tcp to laptop", ST_FAIL, "not connected (%s): laptop listener, IP, port, firewall",
                     nz(in->camlink_state));
        }
    }
    if (in->usb_open) row(out, "usb link", ST_PASS, "port open by a host (link %s)", nz(in->link_mode));
    else if (in->usb_used) row(out, "usb link", ST_FAIL, "port not open: start the backend with --port COMx");
    else row(out, "usb link", ST_NOT_VERIFIED, "not used (link %s)", nz(in->link_mode));

    if (in->watchdog_fed_last_cycle)
        row(out, "watchdog", ST_PASS, "fed this cycle; withheld %lu cycles since boot", (unsigned long)in->watchdog_withheld);
    else
        row(out, "watchdog", ST_FAIL, "NOT fed this cycle (stale heartbeat); withheld %lu cycles",
            (unsigned long)in->watchdog_withheld);

    if (in->gates_closed) row(out, "gates", ST_PASS, "reported CLOSED (commanded state; servos have no feedback: look)");
    else row(out, "gates", ST_FAIL, "NOT reported closed: motion is refused until they are");

    row(out, "buzzer gate", ST_PASS, in->buzzer_hw_enabled ? "ENABLED: GP19 PWM (sound: run `b` and listen)"
                                                           : "GATED OFF: GP19 untouched (build option)");

    if (!in->fault_bits) row(out, "faults", ST_PASS, "none latched");
    else row(out, "faults", ST_FAIL, "0x%lx %s", (unsigned long)in->fault_bits, nz(in->fault_text));
}
