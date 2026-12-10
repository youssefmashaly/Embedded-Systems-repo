/* Host test: console line assembler and command parser (console.c). */
#include "tiny_test.h"
#include "console.h"

static con_cmd_t P(const char *s) { con_cmd_t c; console_parse(s, &c); return c; }

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    con_cmd_t c;
    CHECK(P("").kind == CON_EMPTY && P("   ").kind == CON_EMPTY, "empty line");
    CHECK(P("rtos").kind == CON_RTOS && P("RTOS").kind == CON_RTOS && P("  rtos  ").kind == CON_RTOS, "rtos (any case)");
    CHECK(P("b").kind == CON_BUZZER && P("help").kind == CON_HELP, "b / help");
    c = P("launch missiles"); CHECK(c.kind == CON_UNKNOWN && strstr(c.err, "launch"), "unknown command echoed");
    CHECK(P("cal").kind == CON_CAL_HELP && P("cal help").kind == CON_CAL_HELP, "cal help");
    CHECK(P("cal status").kind == CON_CAL_STATUS, "cal status");
    c = P("CAL START"); CHECK(c.kind == CON_CAL_CMD && c.cal.kind == CCMD_START, "cal start");
    c = P("cal jog left"); CHECK(c.kind == CON_CAL_CMD && c.cal.kind == CCMD_JOG_LEFT, "cal jog left");
    c = P("cal jog R"); CHECK(c.kind == CON_CAL_CMD && c.cal.kind == CCMD_JOG_RIGHT, "cal jog r");
    CHECK(P("cal jog up").kind == CON_BAD_ARGS && P("cal jog").kind == CON_BAD_ARGS, "cal jog bad direction");
    CHECK(P("cal jog left now").kind == CON_BAD_ARGS, "cal jog extra argument");
    c = P("cal mark C2"); CHECK(c.kind == CON_CAL_CMD && c.cal.kind == CCMD_MARK && c.cal.arg == CAL_MARK_C2, "cal mark c2");
    c = P("cal mark home"); CHECK(c.cal.arg == CAL_MARK_HOME, "cal mark home");
    CHECK(P("cal mark c4").kind == CON_BAD_ARGS && P("cal mark").kind == CON_BAD_ARGS, "cal mark bad");
    CHECK(P("cal findends").cal.kind == CCMD_FINDENDS && P("cal save").cal.kind == CCMD_SAVE &&
          P("cal clear").cal.kind == CCMD_CLEAR && P("cal abort").cal.kind == CCMD_ABORT, "findends/save/clear/abort");
    c = P("cal tol 0.75"); CHECK(c.kind == CON_CAL_CMD && c.cal.kind == CCMD_TOL && c.cal.value > 0.74f && c.cal.value < 0.76f, "cal tol");
    CHECK(P("cal tol abc").kind == CON_BAD_ARGS && P("cal tol").kind == CON_BAD_ARGS && P("cal tol 1x").kind == CON_BAD_ARGS &&
          P("cal tol nan").kind == CON_BAD_ARGS, "cal tol bad");
    c = P("cal note Zeyad+Adam 2026-12-10 \"x\""); CHECK(c.kind == CON_CAL_CMD && c.cal.kind == CCMD_NOTE, "cal note");
    CHECK(strncmp(c.cal.text, "Zeyad+Adam 2026-12-10 _", 23) == 0 && strlen(c.cal.text) == CAL_NOTE_LEN - 1, "note keeps case, truncated, quotes sanitised");
    CHECK(P("cal frobnicate").kind == CON_BAD_ARGS, "cal unknown sub-command");

    /* wifi */
    CHECK(P("wifi").kind == CON_WIFI_HELP && P("wifi show").kind == CON_WIFI_SHOW && P("WIFI SAVE").kind == CON_WIFI_SAVE &&
          P("wifi clear").kind == CON_WIFI_CLEAR && P("wifi test").kind == CON_WIFI_TEST, "wifi help/show/save/clear/test");
    c = P("wifi set ssid Team 71 Hotspot"); CHECK(c.kind == CON_WIFI_SET_SSID && strcmp(c.text, "Team 71 Hotspot") == 0, "ssid keeps case and spaces");
    CHECK(P("wifi set ssid 0123456789012345678901234567890123").kind == CON_BAD_ARGS, "ssid > 32 rejected");
    CHECK(P("wifi set ssid").kind == CON_BAD_ARGS, "empty ssid rejected");
    c = P("wifi set pass FAKE_Pa ss word"); CHECK(c.kind == CON_WIFI_SET_PASS && strcmp(c.text, "FAKE_Pa ss word") == 0, "password verbatim");
    c = P("wifi set pass short"); CHECK(c.kind == CON_BAD_ARGS && c.text[0] == 0 && !strstr(c.err, "short"), "short password rejected, not echoed");
    { char l[100] = "wifi set pass "; memset(l + 14, 'x', 64); l[78] = 0;
      c = P(l); CHECK(c.kind == CON_BAD_ARGS && c.text[0] == 0, "64-char password rejected"); }
    c = P("wifi set host 192.168.43.20"); CHECK(c.kind == CON_WIFI_SET_HOST && strcmp(c.text, "192.168.43.20") == 0, "host");
    CHECK(P("wifi set host laptop.local").kind == CON_BAD_ARGS && P("wifi set host 300.1.1.1").kind == CON_BAD_ARGS &&
          P("wifi set host 1.2.3").kind == CON_BAD_ARGS && P("wifi set host 01.2.3.4").kind == CON_BAD_ARGS, "bad hosts");
    c = P("wifi set port 5005"); CHECK(c.kind == CON_WIFI_SET_PORT && c.num == 5005, "port");
    CHECK(P("wifi set port 0").kind == CON_BAD_ARGS && P("wifi set port 70000").kind == CON_BAD_ARGS &&
          P("wifi set port 50a").kind == CON_BAD_ARGS, "bad ports");
    CHECK(P("wifi set mtu 1500").kind == CON_BAD_ARGS && P("wifi frob").kind == CON_BAD_ARGS, "bad wifi sub-commands");

    /* link mode + protocol lines */
    CHECK(P("link").kind == CON_LINK_SHOW, "link (show)");
    /* MG996R servo commands */
    c = P("servo neutral 1497"); CHECK(c.kind == CON_CAL_CMD && c.cal.kind == CCMD_SERVO_NEUTRAL && c.cal.value == 1497.0f, "servo neutral <us>");
    c = P("SERVO Deadband 12");  CHECK(c.kind == CON_CAL_CMD && c.cal.kind == CCMD_SERVO_DEADBAND && c.cal.value == 12.0f, "servo deadband <us>");
    c = P("servo test");         CHECK(c.kind == CON_CAL_CMD && c.cal.kind == CCMD_SERVO_TEST, "servo test");
    CHECK(P("servo status").kind == CON_SERVO_STATUS, "servo status");
    CHECK(P("servo").kind == CON_SERVO_HELP && P("servo help").kind == CON_SERVO_HELP, "servo help");
    CHECK(P("servo neutral").kind == CON_BAD_ARGS && P("servo neutral 1500.5").kind == CON_BAD_ARGS &&
          P("servo neutral abc").kind == CON_BAD_ARGS && P("servo neutral -1500").kind == CON_BAD_ARGS &&
          P("servo neutral 1500 x").kind == CON_BAD_ARGS && P("servo neutral 99999999").kind == CON_BAD_ARGS,
          "servo neutral: whole microseconds only (window checked by the motor task)");
    CHECK(P("servo test now").kind == CON_BAD_ARGS && P("servo spin").kind == CON_BAD_ARGS, "servo: junk refused");
    /* MG996R RESET servo (GP14) commands: parsed here, window/game/fault checked by the Actuators task */
    CHECK(P("rservo").kind == CON_RSERVO_HELP && P("rservo help").kind == CON_RSERVO_HELP, "rservo help");
    CHECK(P("rservo status").kind == CON_RSERVO_STATUS && P("RSERVO Status").kind == CON_RSERVO_STATUS, "rservo status");
    c = P("rservo closed 1480"); CHECK(c.kind == CON_RSERVO_CMD && c.num == RSV_CMD_CLOSED && c.us == 1480, "rservo closed <us>");
    c = P("rservo OPEN 1900");   CHECK(c.kind == CON_RSERVO_CMD && c.num == RSV_CMD_OPEN && c.us == 1900, "rservo open <us>");
    c = P("rservo test");        CHECK(c.kind == CON_RSERVO_CMD && c.num == RSV_CMD_TEST, "rservo test");
    CHECK(P("rservo closed").kind == CON_BAD_ARGS && P("rservo closed 1500.5").kind == CON_BAD_ARGS &&
          P("rservo open abc").kind == CON_BAD_ARGS && P("rservo open -1500").kind == CON_BAD_ARGS &&
          P("rservo open +1500").kind == CON_BAD_ARGS && P("rservo closed 1500 x").kind == CON_BAD_ARGS &&
          P("rservo closed 99999999").kind == CON_BAD_ARGS, "rservo closed/open: whole microseconds only");
    CHECK(P("rservo test now").kind == CON_BAD_ARGS && P("rservo spin").kind == CON_BAD_ARGS &&
          P("rservo status x").kind == CON_BAD_ARGS, "rservo: junk refused");
    /* buzzer test: "buzz test" = "b" (same DCMD_TONE_TEST path) */
    CHECK(P("buzz test").kind == CON_BUZZER && P("BUZZ TEST").kind == CON_BUZZER, "buzz test");
    CHECK(P("buzz").kind == CON_BAD_ARGS && P("buzz loud").kind == CON_BAD_ARGS && P("buzz test 5").kind == CON_BAD_ARGS,
          "buzz: only 'buzz test'");
    CHECK(P("selftest").kind == CON_SELFTEST && P("SELFTEST").kind == CON_SELFTEST, "selftest");
    CHECK(P("selftest now").kind == CON_SELFTEST || P("selftest now").kind == CON_UNKNOWN || P("selftest now").kind == CON_BAD_ARGS, "selftest + junk never becomes another command");
    c = P("LINK usb"); CHECK(c.kind == CON_LINK_SET && c.num == LINK_MODE_USB, "link usb");
    c = P("link both"); CHECK(c.kind == CON_LINK_SET && c.num == LINK_MODE_BOTH, "link both");
    c = P("link wifi"); CHECK(c.kind == CON_LINK_SET && c.num == LINK_MODE_WIFI, "link wifi");
    CHECK(P("link bluetooth").kind == CON_BAD_ARGS, "link bad mode");
    CHECK(P("{\"type\":\"validation_result\",\"request_id\":1,\"result\":\"valid\"}").kind == CON_PROTO_LINE &&
          P("  {garbage").kind == CON_PROTO_LINE, "lines starting with '{' are protocol lines");

    /* line assembler */
    con_line_t l; memset(&l, 0, sizeof l); bool ov; int got = 0;
    const char *in = "rtos\r\n\ncal  status\n";
    for (const char *p = in; *p; p++) if (console_feed(&l, *p, &ov)) {
        got++;
        if (got == 1) CHECK(strcmp(l.buf, "rtos") == 0, "line 1");
        if (got == 2) CHECK(strcmp(l.buf, "cal  status") == 0, "line 2 (CRLF + blank line ignored)");
    }
    CHECK(got == 2, "two complete lines");
    bool saw_ov = false; got = 0;
    for (int i = 0; i < 1000; i++) console_feed(&l, 'x', &ov);   /* > CONSOLE_LINE_MAX */
    if (console_feed(&l, '\n', &ov)) got++;
    saw_ov = ov;
    CHECK(got == 0 && saw_ov, "1000-char line discarded whole, overflow reported");
    for (const char *p = "rtos\n"; *p; p++) if (console_feed(&l, *p, &ov)) got++;
    CHECK(got == 1 && strcmp(l.buf, "rtos") == 0, "next line after an overflow is fine");
    const unsigned char junk[] = { 0x00, 0x1B, 0xFF, 0x80, 'b', 0x07, '\n' };
    got = 0;
    for (unsigned i = 0; i < sizeof junk; i++) if (console_feed(&l, junk[i], &ov)) got++;
    CHECK(got == 1 && strcmp(l.buf, "b") == 0, "control / non-ASCII bytes ignored");
    for (const char *p = "rtoz\bs\n"; *p; p++) if (console_feed(&l, *p, &ov)) CHECK(strcmp(l.buf, "rtos") == 0, "backspace");
    TT_END("test_console");
}
