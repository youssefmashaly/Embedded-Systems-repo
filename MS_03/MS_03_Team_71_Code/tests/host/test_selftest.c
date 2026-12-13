/* test_selftest.c - R4 selftest verdicts (pure logic; the command itself is read-only in task_diag.c). */
#include "tiny_test.h"
#include "selftest.h"

static const char *k_tasks[ST_TASKS] = { "Motor", "Sonar", "Supervisor", "Buttons", "Actuators", "CameraWiFi", "Diag" };
static const char *k_btn[ST_BUTTONS] = { "COL1", "COL2", "COL3", "DROP", "CONFIRM", "START_OVER" };

static void healthy(st_input_t *in)
{
    memset(in, 0, sizeof *in);
    for (int i = 0; i < ST_TASKS; i++) {
        in->task_name[i] = k_tasks[i]; in->task_exists[i] = true;
        in->hb_age_ms[i] = 10; in->hb_max_age_ms[i] = 100;
        in->stack_words[i] = 1000; in->stack_free_words[i] = 500;
    }
    in->heap_initialized = true;
    in->heap_total = 65536; in->heap_free = 40000; in->heap_min_ever_free = 30000;
    in->have_motor = true;
    in->have_sonar = true; in->sonar_age_ms = 50; in->sonar_stale_ms = 250; in->sonar_valid = true;
    in->sonar_status = "OK"; in->sonar_cm = 12.5f;
    for (int i = 0; i < ST_BUTTONS; i++) in->button_name[i] = k_btn[i];
    in->have_cal = true; in->cal_valid = true; in->cal_reason = "ok";
    in->link_mode = "both"; in->wifi_used = in->usb_used = true;
    in->wifi_configured = true; in->wifi_reason = "flash record";
    in->wifi_joined = in->tcp_up = true; in->camlink_state = "UP"; in->usb_open = true;
    in->watchdog_fed_last_cycle = true; in->gates_closed = true;
}

static const st_row_t *find(const st_report_t *r, const char *item)
{
    for (unsigned i = 0; i < r->n; i++) if (!strcmp(r->row[i].item, item)) return &r->row[i];
    return NULL;
}
static int v(const st_report_t *r, const char *item) { const st_row_t *w = find(r, item); return w ? w->verdict : -1; }

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    static st_input_t in;
    static st_report_t r;

    healthy(&in);
    st_evaluate(&in, &r);
    CHECK(r.n == 32 && r.n <= ST_MAX_ROWS, "32 rows, fits the table");
    CHECK(r.fail == 0, "healthy snapshot: no FAIL");
    CHECK(r.not_verified == 6, "healthy snapshot: only the 6 buttons are NOT VERIFIED (need a press)");
    CHECK(r.pass + r.fail + r.not_verified == r.n, "counts add up");
    CHECK(v(&r, "task Motor") == ST_PASS && v(&r, "stack Diag") == ST_PASS && v(&r, "heap") == ST_PASS, "tasks/stack/heap pass");
    CHECK(v(&r, "limit GP18 (right)") == ST_PASS, "single far limit LOW = healthy");
    CHECK(v(&r, "sonar") == ST_PASS && strstr(find(&r, "sonar")->detail, "12.5 cm"), "sonar value shown");
    CHECK(v(&r, "faults") == ST_PASS && v(&r, "watchdog") == ST_PASS && v(&r, "gates") == ST_PASS, "faults/wd/gates");
    CHECK(v(&r, "buzzer gate") == ST_PASS && strstr(find(&r, "buzzer gate")->detail, "GATED OFF"), "buzzer gate state shown");

    /* tasks */
    healthy(&in); in.hb_age_ms[2] = 101; st_evaluate(&in, &r);
    CHECK(v(&r, "task Supervisor") == ST_FAIL && r.fail == 1, "stale heartbeat -> FAIL");
    healthy(&in); in.hb_age_ms[2] = 100; st_evaluate(&in, &r);
    CHECK(v(&r, "task Supervisor") == ST_PASS, "age == limit still PASS");
    healthy(&in); in.task_exists[5] = false; st_evaluate(&in, &r);
    CHECK(v(&r, "task CameraWiFi") == ST_FAIL, "missing task -> FAIL");

    /* stack / heap: 25 % budget from BENCH_CHECKLIST I */
    healthy(&in); in.stack_free_words[0] = 250; st_evaluate(&in, &r);
    CHECK(v(&r, "stack Motor") == ST_PASS, "exactly 25 % -> PASS");
    healthy(&in); in.stack_free_words[0] = 249; st_evaluate(&in, &r);
    CHECK(v(&r, "stack Motor") == ST_FAIL, "below 25 % -> FAIL");
    healthy(&in); in.stack_words[0] = 0; in.stack_free_words[0] = 0; st_evaluate(&in, &r);
    CHECK(v(&r, "stack Motor") == ST_FAIL, "unknown stack size -> FAIL, no divide by zero");
    healthy(&in); in.heap_min_ever_free = 16383; st_evaluate(&in, &r);
    CHECK(v(&r, "heap") == ST_FAIL, "heap min-ever-free below 25 % -> FAIL");
    healthy(&in); in.heap_min_ever_free = 16384; st_evaluate(&in, &r);
    CHECK(v(&r, "heap") == ST_PASS, "heap exactly 25 % -> PASS");
    healthy(&in); in.heap_initialized = false; in.heap_free = in.heap_min_ever_free = 0; st_evaluate(&in, &r);
    CHECK(v(&r, "heap") == ST_NOT_VERIFIED && strstr(find(&r, "heap")->detail, "not initialized"),
          "lazy heap_4 zero counters are NOT VERIFIED, not exhaustion");
    healthy(&in); in.heap_free = in.heap_min_ever_free = 0; st_evaluate(&in, &r);
    CHECK(v(&r, "heap") == ST_FAIL, "initialized but exhausted heap remains FAIL");
    CHECK(!st_heap_initialized(0, 0) && st_heap_initialized(65520, 0) && st_heap_initialized(0, 1),
          "heap_4 lazy state differs from true exhaustion");

    /* limits */
    healthy(&in); in.limit_right_high = true; st_evaluate(&in, &r);
    CHECK(v(&r, "limit GP18 (right)") == ST_FAIL, "GP18 HIGH -> FAIL (open/pressed/disconnected)");
    CHECK(strstr(find(&r, "limit GP18 (right)")->detail, "open") != NULL, "HIGH explains open/disconnected");
    healthy(&in); in.limit_left_high = in.limit_right_high = true; st_evaluate(&in, &r);
    CHECK(v(&r, "limit GP18 (right)") == ST_FAIL, "legacy GP20 field cannot create a second limit result");
    healthy(&in); in.have_motor = false; in.limit_right_high = true; st_evaluate(&in, &r);
    CHECK(v(&r, "limit GP18 (right)") == ST_NOT_VERIFIED, "no motor snapshot -> NOT VERIFIED, not PASS");

    /* sonar */
    healthy(&in); in.have_sonar = false; st_evaluate(&in, &r);
    CHECK(v(&r, "sonar") == ST_FAIL, "no sample -> FAIL");
    healthy(&in); in.sonar_age_ms = 251; st_evaluate(&in, &r);
    CHECK(v(&r, "sonar") == ST_FAIL, "stale sample -> FAIL");
    healthy(&in); in.sonar_valid = false; in.sonar_status = "NO_ECHO"; st_evaluate(&in, &r);
    CHECK(v(&r, "sonar") == ST_FAIL && strstr(find(&r, "sonar")->detail, "NO_ECHO"), "invalid sample -> FAIL with status");

    /* buttons */
    healthy(&in); in.buttons_pressed = 1u << 4; st_evaluate(&in, &r);
    CHECK(v(&r, "button CONFIRM") == ST_FAIL && v(&r, "button COL1") == ST_NOT_VERIFIED, "pressed at rest -> FAIL; released -> NOT VERIFIED");

    /* calibration */
    healthy(&in); in.cal_valid = false; in.cal_reason = "no record"; st_evaluate(&in, &r);
    CHECK(v(&r, "calibration") == ST_FAIL && strstr(find(&r, "calibration")->detail, "no record"), "INVALID -> FAIL with reason");
    healthy(&in); in.cal_mode_active = true; st_evaluate(&in, &r);
    CHECK(v(&r, "calibration") == ST_FAIL, "calibration mode on -> FAIL");
    healthy(&in); in.have_cal = false; st_evaluate(&in, &r);
    CHECK(v(&r, "calibration") == ST_NOT_VERIFIED, "no cal status -> NOT VERIFIED");

    /* network */
    healthy(&in); in.wifi_configured = false; in.wifi_joined = in.tcp_up = false; st_evaluate(&in, &r);
    CHECK(v(&r, "wifi configured") == ST_FAIL && v(&r, "wifi joined") == ST_NOT_VERIFIED && v(&r, "tcp to laptop") == ST_NOT_VERIFIED,
          "unconfigured Wi-Fi -> FAIL, join/tcp NOT VERIFIED");
    healthy(&in); in.tcp_up = false; st_evaluate(&in, &r);
    CHECK(v(&r, "wifi joined") == ST_PASS && v(&r, "tcp to laptop") == ST_FAIL, "joined but no TCP -> FAIL");
    healthy(&in); in.wifi_used = false; in.wifi_configured = false; in.link_mode = "usb"; st_evaluate(&in, &r);
    CHECK(v(&r, "wifi configured") == ST_NOT_VERIFIED && r.fail == 0, "link usb: Wi-Fi rows NOT VERIFIED, not FAIL");
    healthy(&in); in.usb_open = false; st_evaluate(&in, &r);
    CHECK(v(&r, "usb link") == ST_FAIL, "USB used but port closed -> FAIL");
    healthy(&in); in.usb_open = false; in.usb_used = false; st_evaluate(&in, &r);
    CHECK(v(&r, "usb link") == ST_NOT_VERIFIED, "link wifi: USB row NOT VERIFIED");

    /* watchdog, gates, faults */
    healthy(&in); in.watchdog_fed_last_cycle = false; in.watchdog_withheld = 3; st_evaluate(&in, &r);
    CHECK(v(&r, "watchdog") == ST_FAIL, "watchdog withheld -> FAIL");
    healthy(&in); in.gates_closed = false; st_evaluate(&in, &r);
    CHECK(v(&r, "gates") == ST_FAIL, "gates not closed -> FAIL");
    healthy(&in); in.fault_bits = 0x21; in.fault_text = "LIMIT_RIGHT SONAR_STALE "; st_evaluate(&in, &r);
    CHECK(v(&r, "faults") == ST_FAIL && strstr(find(&r, "faults")->detail, "SONAR_STALE"), "fault bits -> FAIL with names");
    healthy(&in); in.buzzer_hw_enabled = true; st_evaluate(&in, &r);
    CHECK(strstr(find(&r, "buzzer gate")->detail, "ENABLED") != NULL, "buzzer ENABLED shown");

    /* NULL strings never crash */
    healthy(&in); in.sonar_status = NULL; in.sonar_valid = false; in.cal_reason = NULL; in.cal_valid = false;
    in.task_name[0] = NULL; in.fault_bits = 1; in.fault_text = NULL; st_evaluate(&in, &r);
    CHECK(v(&r, "task ?") == ST_PASS && v(&r, "faults") == ST_FAIL, "NULL names handled");
    TT_END("test_selftest");
}
