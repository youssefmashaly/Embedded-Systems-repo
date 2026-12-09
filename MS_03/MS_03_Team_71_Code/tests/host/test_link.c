/* Host test (R3): one logical camera result stream over TWO channels (USB serial + Wi-Fi/TCP).
 * Answer lines are written exactly as the laptop sends them: Pair C's USB bridge sends
 * {"type":"validation_result","request_id":R,"result":X}; the TCP listener (backend/pico_listener.py)
 * also echoes session_id and boot_id. Session = boot id on this firmware. */
#include "tiny_test.h"
#include "proto.h"
#include "console.h"

#define SESSION 4242u

static char L[256];
static const char *usb_ans(uint32_t req, const char *res)
{ snprintf(L, sizeof L, "{\"type\":\"validation_result\",\"request_id\":%lu,\"result\":\"%s\"}", (unsigned long)req, res); return L; }
static const char *tcp_ans(uint32_t req, uint32_t sess, const char *res)
{ snprintf(L, sizeof L, "{\"type\":\"validation_result\",\"request_id\":%lu,\"session_id\":%lu,\"boot_id\":%lu,\"result\":\"%s\",\"reason\":\"x\"}",
           (unsigned long)req, (unsigned long)sess, (unsigned long)sess, res); return L; }

static bool feed(camlink_t *c, uint8_t ch, const char *line, cam_result_t *out)
{
    proto_result_t r;
    proto_status_t st = proto_parse_validation_result(line, &r);
    return camlink_accept(c, ch, st, &r, SESSION, out);
}

static void start(camlink_t *c, uint32_t req, uint8_t mask, uint32_t now)
{
    cam_req_t rq = { req, SESSION };
    cam_result_t e;
    camlink_start(c, &rq, now, mask, &e);
}

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    camlink_t c; cam_result_t out;

    /* ---- routing ---- */
    CHECK(camlink_route(LINK_MODE_BOTH, true, true) == CH_ALL, "both: both up -> both");
    CHECK(camlink_route(LINK_MODE_BOTH, true, false) == CH_USB, "both: wifi down -> USB");
    CHECK(camlink_route(LINK_MODE_BOTH, false, true) == CH_WIFI, "both: USB closed -> wifi");
    CHECK(camlink_route(LINK_MODE_USB, true, true) == CH_USB && camlink_route(LINK_MODE_WIFI, true, true) == CH_WIFI, "usb / wifi only");
    CHECK(camlink_route(LINK_MODE_USB, false, true) == 0 && camlink_route(LINK_MODE_WIFI, true, false) == 0, "selected channel down -> none");
    CHECK(camlink_route(LINK_MODE_BOTH, false, false) == 0, "nothing up -> none");
    camlink_init(&c);
    { cam_req_t rq = { 5, SESSION }; cam_result_t e;
      CHECK(camlink_start(&c, &rq, 0, 0, &e) && e.result == CAM_ERROR && e.request_id == 5 && !c.pending,
            "no channel -> immediate CAMERA_ERROR, never pending, never WIN"); }

    const char *res_name[] = { "valid", "invalid", "error" };
    const uint8_t res_kind[] = { CAM_VALID, CAM_INVALID, CAM_ERROR };
    const uint8_t chans[] = { CH_USB, CH_WIFI };
    for (int ci = 0; ci < 2; ci++) {
        uint8_t ch = chans[ci];
        for (int k = 0; k < 3; k++) {
            camlink_init(&c); start(&c, 10 + (uint32_t)k, CH_ALL, 0);
            const char *line = ch == CH_USB ? usb_ans(10 + (uint32_t)k, res_name[k]) : tcp_ans(10 + (uint32_t)k, SESSION, res_name[k]);
            char msg[80]; snprintf(msg, sizeof msg, "%s answer '%s' accepted", ch == CH_USB ? "USB" : "Wi-Fi", res_name[k]);
            CHECK(feed(&c, ch, line, &out) && out.result == res_kind[k] && out.request_id == 10u + (uint32_t)k && out.session_id == SESSION, msg);
            CHECK(c.last_answer_ch == ch && !c.pending, "answer channel recorded, nothing pending");
        }
    }

    /* ---- first valid answer wins, duplicate on the other channel ignored + counted ---- */
    camlink_init(&c); start(&c, 20, CH_ALL, 0);
    CHECK(feed(&c, CH_WIFI, tcp_ans(20, SESSION, "invalid"), &out) && out.result == CAM_INVALID, "Wi-Fi answers first");
    CHECK(!feed(&c, CH_USB, usb_ans(20, "valid"), &out), "later USB answer for the same request ignored");
    CHECK(c.duplicates == 1 && c.stale == 1 && c.ch_ignored[0] == 1, "counted as duplicate (and ignored)");
    CHECK(!feed(&c, CH_WIFI, tcp_ans(20, SESSION, "valid"), &out) && c.duplicates == 2, "same-channel repeat = duplicate too");

    /* ---- stale id, other session, channel not used ---- */
    camlink_init(&c); start(&c, 30, CH_ALL, 0);
    CHECK(!feed(&c, CH_USB, usb_ans(29, "valid"), &out) && c.stale == 1 && c.pending, "stale request id ignored, still pending");
    CHECK(!feed(&c, CH_WIFI, tcp_ans(30, SESSION + 1, "valid"), &out) && c.pending, "previous-session answer ignored");
    { snprintf(L, sizeof L, "{\"type\":\"validation_result\",\"request_id\":30,\"boot_id\":1,\"result\":\"valid\"}");
      CHECK(!feed(&c, CH_USB, L, &out) && c.pending, "boot_id echo from another boot ignored"); }
    CHECK(c.duplicates == 0 && c.stale == 3, "none of these counted as duplicates");
    camlink_init(&c); start(&c, 31, CH_WIFI, 0);
    CHECK(!feed(&c, CH_USB, usb_ans(31, "valid"), &out) && c.pending, "answer on a channel the request was not sent on: ignored");
    CHECK(feed(&c, CH_WIFI, tcp_ans(31, SESSION, "valid"), &out), "...the right channel still works");

    /* ---- garbage on both channels ---- */
    camlink_init(&c); start(&c, 40, CH_ALL, 0);
    const char *junk[] = { "{\"type\":\"validation_result\",\"request_id\":40,\"result\":\"valid\"",   /* unterminated */
                           "{\"type\":\"validation_result\",\"request_id\":\"40\",\"result\":\"valid\"}", /* string id */
                           "{\"type\":\"validation_result\",\"result\":\"valid\"}",                     /* no id */
                           "{\"type\":\"validation_result\",\"request_id\":40,\"result\":\"valid\"}xx",  /* trailing */
                           "{{{{", "{\"\x01\":1}" };
    for (unsigned i = 0; i < sizeof junk / sizeof junk[0]; i++) {
        CHECK(!feed(&c, CH_USB, junk[i], &out) && !feed(&c, CH_WIFI, junk[i], &out), "garbage never accepted");
    }
    CHECK(c.garbage == 12 && c.ch_garbage[0] == 6 && c.ch_garbage[1] == 6 && c.pending, "garbage counted per channel, still pending");
    CHECK(!feed(&c, CH_USB, "[S] IDLE cnt=[0,0,0]", &out) && !feed(&c, CH_USB, "{\"type\":\"state\",\"phase\":\"IDLE\"}", &out) &&
          c.garbage == 12, "debug lines / other types ignored, not counted as garbage");
    { snprintf(L, sizeof L, "{\"type\":\"validation_result\",\"request_id\":40,\"result\":\"VALID\"}");
      CHECK(feed(&c, CH_USB, L, &out) && out.result == CAM_ERROR, "unknown result word -> CAM_ERROR, never WIN"); }

    /* ---- timeout, then a late answer ---- */
    camlink_init(&c); start(&c, 50, CH_ALL, 1000);
    CHECK(!camlink_check_timeout(&c, 1000 + VALIDATION_TIMEOUT_MS - 1, &out), "no timeout early");
    CHECK(camlink_check_timeout(&c, 1000 + VALIDATION_TIMEOUT_MS, &out) && out.result == CAM_TIMEOUT && out.request_id == 50,
          "timeout -> CAM_TIMEOUT (never WIN)");
    CHECK(!feed(&c, CH_USB, usb_ans(50, "valid"), &out) && c.stale == 1, "late answer after timeout ignored");

    /* ---- channel loss ---- */
    camlink_init(&c); start(&c, 60, CH_ALL, 0);
    CHECK(!camlink_channel_lost(&c, CH_WIFI, "wifi lost", &out) && c.pending, "Wi-Fi lost: USB can still answer");
    CHECK(feed(&c, CH_USB, usb_ans(60, "valid"), &out) && out.result == CAM_VALID, "USB answers after Wi-Fi loss");
    camlink_init(&c); start(&c, 61, CH_ALL, 0);
    camlink_channel_lost(&c, CH_USB, "usb closed", &out);
    CHECK(camlink_channel_lost(&c, CH_WIFI, "wifi lost", &out) && out.result == CAM_ERROR && !c.pending, "both lost -> CAM_ERROR");
    camlink_init(&c); start(&c, 62, CH_USB, 0);
    CHECK(!camlink_channel_lost(&c, CH_WIFI, "wifi lost", &out) && c.pending, "loss of an unused channel changes nothing");
    CHECK(camlink_channel_lost(&c, CH_USB, "usb closed", &out) && out.result == CAM_ERROR, "only channel lost -> CAM_ERROR");

    /* ---- USB receive path: bounded line assembly survives partial / garbage / oversize input ---- */
    con_line_t ln; memset(&ln, 0, sizeof ln); bool ov; int lines = 0, accepted = 0;
    camlink_init(&c); start(&c, 70, CH_USB, 0);
    const char *stream = "\x01\xff{\"type\":\"valid\r\n{\"type\":\"validation_res";     /* partial, then more below */
    for (const char *p = stream; *p; p++) if (console_feed(&ln, (unsigned char)*p, &ov)) {
        lines++; if (feed(&c, CH_USB, ln.buf, &out)) accepted++; }
    for (int i = 0; i < 400; i++) console_feed(&ln, 'z', &ov);                           /* oversize tail */
    console_feed(&ln, '\n', &ov);
    CHECK(ov, "oversize line reported and dropped");
    const char *good = usb_ans(70, "valid");
    for (const char *p = good; *p; p++) if (console_feed(&ln, *p, &ov)) { lines++; if (feed(&c, CH_USB, ln.buf, &out)) accepted++; }
    if (console_feed(&ln, '\n', &ov)) { lines++; if (feed(&c, CH_USB, ln.buf, &out)) accepted++; }
    CHECK(accepted == 1 && out.result == CAM_VALID && out.request_id == 70, "after junk + partial + oversize, the next good line is accepted");

    /* ---- the request line we print/send is the Pair C event format ---- */
    char buf[160];
    int n = proto_format_request(buf, sizeof buf, 7, SESSION, SESSION);
    CHECK(n > 0 && strstr(buf, "\"type\":\"event\"") && strstr(buf, "\"name\":\"validation_requested\"") &&
          strstr(buf, "\"request_id\":7") && strstr(buf, "\"boot_id\":4242") && strstr(buf, "\"session_id\":4242") &&
          buf[n - 1] == '\n', "validation_requested line uses Pair C's field names (+ session_id)");
    TT_END("test_link");
}
