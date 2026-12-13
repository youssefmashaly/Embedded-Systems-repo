/* Host tests for the camera-link protocol: line framing, parser robustness, camlink stale/timeout rules. */
#include "tiny_test.h"
#include "proto.h"

static int feed(proto_lineacc_t *a, const char *s, char lines[][CAMERA_LINE_MAX + 1], int max)
{
    int n = 0;
    for (; *s; s++)
        if (proto_lineacc_push(a, *s) && n < max) { strcpy(lines[n], a->buf); n++; }
    return n;
}

static proto_status_t P(const char *s, proto_result_t *r) { return proto_parse_validation_result(s, r); }

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    static char lines[8][CAMERA_LINE_MAX + 1];
    proto_lineacc_t a;
    proto_result_t r;

    /* ---- framing ---- */
    proto_lineacc_init(&a);
    CHECK(feed(&a, "{\"a\":1", lines, 8) == 0, "partial line: nothing yet");
    CHECK(feed(&a, "}\r\n", lines, 8) == 1 && strcmp(lines[0], "{\"a\":1}") == 0, "line completed across reads, CRLF stripped");
    CHECK(feed(&a, "\n\n\r\n", lines, 8) == 0, "empty lines ignored");
    CHECK(feed(&a, "x\ny\nz", lines, 8) == 2 && strcmp(lines[1], "y") == 0, "two lines in one read, third still partial");
    proto_lineacc_init(&a);
    static char big[CAMERA_LINE_MAX + 50];
    memset(big, 'A', sizeof big - 2); big[sizeof big - 2] = '\n'; big[sizeof big - 1] = '\0';
    CHECK(feed(&a, big, lines, 8) == 0 && a.overflows == 1, "oversize line dropped and counted");
    CHECK(feed(&a, "ok\n", lines, 8) == 1 && strcmp(lines[0], "ok") == 0, "framing recovers after an oversize line");
    proto_lineacc_init(&a);
    memset(big, 'B', CAMERA_LINE_MAX); big[CAMERA_LINE_MAX] = '\n'; big[CAMERA_LINE_MAX + 1] = '\0';
    CHECK(feed(&a, big, lines, 8) == 1 && strlen(lines[0]) == CAMERA_LINE_MAX, "exactly CAMERA_LINE_MAX bytes accepted");

    /* ---- parser: good lines ---- */
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":42,\"result\":\"valid\"}", &r) == PROTO_OK
          && r.request_id == 42 && r.result == CAM_VALID && !r.has_session, "Pair C v0.1 line parses (no session)");
    CHECK(P(" { \"result\" : \"invalid\" , \"request_id\" : 7 , \"session_id\" : 99 , \"type\" : \"validation_result\" ,"
            " \"reason\":\"cell 4 empty\", \"wrong_cells\":[4,7], \"extra\":{\"x\":[1,{\"y\":null}]} } ", &r) == PROTO_OK
          && r.result == CAM_INVALID && r.session_id == 99 && r.has_session && r.n_wrong_cells == 2
          && strcmp(r.reason, "cell 4 empty") == 0, "any order, whitespace, unknown nested fields");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":3,\"result\":\"error\",\"reason\":\"no frame\"}", &r) == PROTO_OK
          && r.result == CAM_ERROR, "error result");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":3,\"reason\":\"a\\\"b\\\\c\\u00e9\"}", &r) == PROTO_OK
          && strcmp(r.reason, "a\"b\\c?") == 0 && r.result == CAM_ERROR, "escapes decoded; missing result -> ERROR");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":3,\"result\":\"VALID\"}", &r) == PROTO_OK && r.result == CAM_ERROR,
          "wrong case 'VALID' -> ERROR (never a win)");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":3,\"result\":\"valid \"}", &r) == PROTO_OK && r.result == CAM_ERROR,
          "'valid ' with a space -> ERROR");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":3,\"result\":true}", &r) == PROTO_OK && r.result == CAM_ERROR,
          "boolean result -> ERROR");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":3,\"reason\":\"the \\\"result\\\":\\\"valid\\\" trick\"}", &r) == PROTO_OK
          && r.result == CAM_ERROR, "a 'result:valid' inside a string value is not a result");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":3,\"result\":\"valid\",\"result\":\"invalid\"}", &r) == PROTO_OK
          && r.result == CAM_INVALID, "duplicate key: last one wins");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":4294967295,\"result\":\"valid\"}", &r) == PROTO_OK
          && r.request_id == 4294967295u, "max uint32 request id");
    char longreason[200];
    snprintf(longreason, sizeof longreason, "{\"type\":\"validation_result\",\"request_id\":1,\"reason\":\"%s\"}",
             "0123456789012345678901234567890123456789012345678901234567890123456789");
    CHECK(P(longreason, &r) == PROTO_OK && strlen(r.reason) == sizeof r.reason - 1, "long reason truncated, not rejected");

    /* ---- parser: bad lines ---- */
    CHECK(P("[  1.234] debug log line", &r) == PROTO_NOT_JSON, "debug line -> NOT_JSON");
    CHECK(P("", &r) == PROTO_NOT_JSON, "empty -> NOT_JSON");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":42,\"result\":\"valid\"", &r) == PROTO_BAD_JSON, "missing brace");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":42,\"result\":\"valid\"}}", &r) == PROTO_BAD_JSON, "trailing junk");
    CHECK(P("{\"type\":\"validation_result\" \"request_id\":42}", &r) == PROTO_BAD_JSON, "missing comma");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":42,}", &r) == PROTO_BAD_JSON, "trailing comma");
    CHECK(P("{type:\"validation_result\"}", &r) == PROTO_BAD_JSON, "unquoted key");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":042}", &r) == PROTO_BAD_JSON, "leading zero");
    CHECK(P("{\"type\":\"validation_result\",\"reason\":\"unterminated}", &r) == PROTO_BAD_JSON, "unterminated string");
    CHECK(P("{\"type\":\"validation_result\",\"reason\":\"bad\\q\"}", &r) == PROTO_BAD_JSON, "bad escape");
    CHECK(P("{\"x\":[[[[[[[[[[1]]]]]]]]]]}", &r) == PROTO_BAD_JSON, "nesting deeper than the limit rejected");
    CHECK(P("{\"type\":\"state\",\"request_id\":1}", &r) == PROTO_OTHER_TYPE, "other message type");
    CHECK(P("{}", &r) == PROTO_OTHER_TYPE, "empty object");
    CHECK(P("{\"type\":\"validation_result\",\"result\":\"valid\"}", &r) == PROTO_NO_REQUEST_ID, "no request id");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":0,\"result\":\"valid\"}", &r) == PROTO_NO_REQUEST_ID, "id 0");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":-5,\"result\":\"valid\"}", &r) == PROTO_NO_REQUEST_ID, "negative id");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":4.5,\"result\":\"valid\"}", &r) == PROTO_NO_REQUEST_ID, "fractional id");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":4294967296,\"result\":\"valid\"}", &r) == PROTO_NO_REQUEST_ID, "id > uint32");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":\"42\",\"result\":\"valid\"}", &r) == PROTO_NO_REQUEST_ID, "string id");

    /* ---- formatter ---- */
    char buf[160];
    int n = proto_format_request(buf, sizeof buf, 42, 48213, 48213);
    CHECK(n > 0 && buf[n - 1] == '\n' && strstr(buf, "\"name\":\"validation_requested\"") && strstr(buf, "\"request_id\":42")
          && strstr(buf, "\"session_id\":48213") && strstr(buf, "\"boot_id\":48213"), "request line has all fields + newline");
    n = proto_format_hello(buf, sizeof buf, 7);
    CHECK(n > 0 && strstr(buf, "\"type\":\"hello\"") && strstr(buf, "\"board\":\"pico_w\"") &&
          strstr(buf, "\"bench_proto\":2") && strstr(buf, "\"link\":\"wifi\""),
          "Wi-Fi hello advertises the real dashboard protocol");
    CHECK(proto_format_request(buf, 20, 1, 2, 3) == -1, "formatter reports truncation");

    /* ---- camlink ---- */
    camlink_t c; cam_result_t out; cam_req_t req = { 5, 1000 };
    camlink_init(&c);
    CHECK(!camlink_on_line(&c, "{\"type\":\"validation_result\",\"request_id\":5,\"result\":\"valid\"}", 1000, &out) && c.stale == 1,
          "answer with nothing pending is stale");
    camlink_on_request(&c, &req, 100);
    CHECK(!camlink_on_line(&c, "{\"type\":\"validation_result\",\"request_id\":4,\"result\":\"valid\"}", 1000, &out), "old request id ignored");
    CHECK(!camlink_on_line(&c, "{\"type\":\"validation_result\",\"request_id\":5,\"session_id\":999,\"result\":\"valid\"}", 1000, &out),
          "foreign session ignored");
    CHECK(!camlink_on_line(&c, "garbage {", 1000, &out) && !camlink_on_line(&c, "{\"type\":", 1000, &out) && c.garbage == 1,
          "garbage ignored (debug text not counted as garbage)");
    CHECK(!camlink_check_timeout(&c, 100 + VALIDATION_TIMEOUT_MS - 1, &out), "no timeout before the limit");
    CHECK(camlink_on_line(&c, "{\"type\":\"validation_result\",\"request_id\":5,\"session_id\":1000,\"result\":\"invalid\",\"reason\":\"r\"}",
                          1000, &out) && out.result == CAM_INVALID && out.request_id == 5 && out.session_id == 1000,
          "matching answer forwarded");
    CHECK(!camlink_on_line(&c, "{\"type\":\"validation_result\",\"request_id\":5,\"result\":\"valid\"}", 1000, &out) && c.stale == 4,
          "duplicate answer after the first is stale (no second result)");
    req.request_id = 6; camlink_on_request(&c, &req, 200);
    CHECK(camlink_check_timeout(&c, 200 + VALIDATION_TIMEOUT_MS, &out) && out.result == CAM_TIMEOUT && out.request_id == 6,
          "no answer -> TIMEOUT once");
    CHECK(!camlink_check_timeout(&c, 200 + 2 * VALIDATION_TIMEOUT_MS, &out), "timeout reported only once");
    CHECK(!camlink_on_line(&c, "{\"type\":\"validation_result\",\"request_id\":6,\"result\":\"valid\"}", 1000, &out),
          "late VALID after the timeout is ignored (never a WIN)");
    req.request_id = 7; camlink_on_request(&c, &req, 300);
    CHECK(camlink_fail_pending(&c, "connection reset", &out) && out.result == CAM_ERROR && strcmp(out.reason, "connection reset") == 0,
          "link loss -> ERROR for the pending request");
    CHECK(!camlink_fail_pending(&c, "again", &out), "nothing pending -> no result");
    req.request_id = 8; camlink_on_request(&c, &req, 400);
    req.request_id = 9; camlink_on_request(&c, &req, 450);
    CHECK(!camlink_on_line(&c, "{\"type\":\"validation_result\",\"request_id\":8,\"result\":\"valid\"}", 1000, &out)
          && camlink_on_line(&c, "{\"type\":\"validation_result\",\"request_id\":9,\"result\":\"valid\"}", 1000, &out)
          && out.result == CAM_VALID, "a newer request replaces the older one");

    uint32_t d1 = camlink_backoff_next(&c), d2 = camlink_backoff_next(&c);
    uint32_t last = 0; for (int i = 0; i < 20; i++) last = camlink_backoff_next(&c);
    CHECK(d1 == WIFI_BACKOFF_MIN_MS && d2 == 2 * WIFI_BACKOFF_MIN_MS && last == WIFI_BACKOFF_MAX_MS, "backoff doubles up to the max");
    camlink_backoff_reset(&c);
    CHECK(camlink_backoff_next(&c) == WIFI_BACKOFF_MIN_MS, "backoff reset after a good connection");
    TT_END("test_proto");
}
