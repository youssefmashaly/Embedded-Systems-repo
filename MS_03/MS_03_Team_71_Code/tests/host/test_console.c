/* Host test: console line assembler and command parser (console.c). */
#include "tiny_test.h"
#include "console.h"
#include "rtos_msgs.h"

static con_cmd_t P(const char *s) { con_cmd_t c; console_parse(s, &c); return c; }

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    con_cmd_t c;
    CHECK(P("").kind == CON_EMPTY && P("   ").kind == CON_EMPTY, "empty line");
    CHECK(P("rtos").kind == CON_RTOS && P("RTOS").kind == CON_RTOS && P("  rtos  ").kind == CON_RTOS, "rtos (any case)");
    CHECK(P("b").kind == CON_BUZZER && P("help").kind == CON_HELP, "b / help");
    CHECK(P("console quiet").kind == CON_CONSOLE_QUIET &&
          P("CONSOLE VERBOSE").kind == CON_CONSOLE_VERBOSE &&
          P("console status").kind == CON_CONSOLE_STATUS, "human console modes");
    CHECK(P("telemetry on").kind == CON_TELEMETRY_ON &&
          P("telemetry off").kind == CON_TELEMETRY_OFF &&
          P("telemetry status").kind == CON_TELEMETRY_STATUS, "machine telemetry subscription");
    CHECK(P("console quiet now").kind == CON_BAD_ARGS &&
          P("console").kind == CON_BAD_ARGS && P("telemetry bogus").kind == CON_BAD_ARGS,
          "invalid output-mode commands refused");
    c = P("demo on"); CHECK(c.kind == CON_MANUAL_DEMO && c.num == SERVO_CMD_DEMO_ON, "manual sonar demo on");
    CHECK(SERVO_CMD_DEMO_ON == 108 && SERVO_CMD_DEMO_OFF == 109 &&
          SERVO_CMD_DEMO_SELECT == 110 && SERVO_CMD_DEMO_DROP == 111 &&
          SERVO_CMD_DEMO_STATUS == 112, "USB bench command result IDs stable");
    c = P("rservo demo start"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_RESET_TEST_START,
                                       "guarded reset bench start parsed");
    c = P("rservo demo stop"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_RESET_TEST_STOP,
                                      "reset bench STOP parsed");
    CHECK(P("rservo demo now").kind == CON_BAD_ARGS && P("rservo demo start 600").kind == CON_BAD_ARGS,
          "no arbitrary reset bench pulse argument");
    c = P("demo column 2"); CHECK(c.kind == CON_MANUAL_DEMO && c.num == SERVO_CMD_DEMO_SELECT && c.us == 2, "manual C2");
    c = P("demo column 3"); CHECK(c.kind == CON_MANUAL_DEMO && c.num == SERVO_CMD_DEMO_SELECT && c.us == 3, "manual C3");
    c = P("demo drop"); CHECK(c.kind == CON_MANUAL_DEMO && c.num == SERVO_CMD_DEMO_DROP, "manual drop");
    c = P("demo off"); CHECK(c.kind == CON_MANUAL_DEMO && c.num == SERVO_CMD_DEMO_OFF, "manual demo off");
    c = P("demo column 1"); CHECK(c.kind == CON_MANUAL_DEMO && c.num == SERVO_CMD_DEMO_SELECT && c.us == 1, "manual C1");
    CHECK(P("demo column 4").kind == CON_BAD_ARGS && P("demo drop now").kind == CON_BAD_ARGS,
          "manual demo only allows fixed C1/C2/C3 and no extra args");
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
    c = P("wifi set host 172.20.10.2"); CHECK(c.kind == CON_WIFI_SET_HOST && strcmp(c.text, "172.20.10.2") == 0, "iPhone hotspot host");
    c = P("wifi set host 172.20.10.2 "); CHECK(c.kind == CON_WIFI_SET_HOST && strcmp(c.text, "172.20.10.2") == 0, "host: trailing space trimmed");
    c = P("wifi set host 172.20.10.2	"); CHECK(c.kind == CON_WIFI_SET_HOST && strcmp(c.text, "172.20.10.2") == 0, "host: trailing tab trimmed");
    c = P("WIFI SET HOST  172.20.10.2  "); CHECK(c.kind == CON_WIFI_SET_HOST && strcmp(c.text, "172.20.10.2") == 0, "host: case and extra spaces");
    CHECK(P("wifi set host 172.20.10.2 5005").kind == CON_BAD_ARGS, "host: one address only");
    c = P("wifi set ssid Team71 Hotspot  "); CHECK(c.kind == CON_WIFI_SET_SSID && strcmp(c.text, "Team71 Hotspot") == 0, "ssid: trailing spaces dropped, inner kept");
    c = P("wifi set pass abc def12 "); CHECK(c.kind == CON_WIFI_SET_PASS && strcmp(c.text, "abc def12 ") == 0, "password stays verbatim");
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
    console_parse("dservo test", &c);
    CHECK(c.kind == CON_RSERVO_CMD && c.num == 100, "drop servo bench command is separate from the reset servo");
    CHECK(P("dservo status").kind == CON_DSERVO_STATUS && P("dservo help").kind == CON_DSERVO_HELP,
          "drop status and help");
    c = P("dservo cal start"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_CAL_START && c.gate == ACT_GATE_DROP,
                                   "drop calibration start");
    c = P("dservo step -50"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_STEP && c.step == -50,
                                   "drop negative step");
    c = P("dservo step +50"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_STEP && c.step == 50,
                                   "drop positive step");
    c = P("rservo mark open"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_MARK_OPEN && c.gate == ACT_GATE_RESET,
                                    "reset mark open");
    c = P("rservo cal start 1475"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_CAL_START && c.us == 1475,
                                          "reset first pulse must be explicit");
    c = P("rservo cal start 1150"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_CAL_START && c.us == 1150,
                                          "verified closed reference can be an explicit first pulse");
    c = P("rservo step -50"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_STEP && c.step == -50 &&
                                       c.gate == ACT_GATE_RESET, "reset 50 us DOWN step parsed");
    c = P("rservo step +50"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_STEP && c.step == 50 &&
                                       c.gate == ACT_GATE_RESET, "reset 50 us UP step parsed");
    CHECK(P("dservo step -25").kind == CON_BAD_ARGS && P("dservo step +25").kind == CON_BAD_ARGS,
          "fine steps are RESET-only; DROP command set unchanged");
    CHECK(P("rservo step -25").kind == CON_BAD_ARGS && P("rservo step +25").kind == CON_BAD_ARGS,
          "experimental RESET command path refuses 25 us steps");
    CHECK(P("rservo cal start").kind == CON_BAD_ARGS && P("rservo cal start 1500 junk").kind == CON_BAD_ARGS,
          "reset calibration cannot default to 1500 us or accept trailing words");
    c = P("rservo off"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_RESET_OFF,
                                  "reset PWM off command");
    c = P("rservo cal finish"); CHECK(c.kind == CON_RSERVO_CMD && c.num == SERVO_CMD_CAL_FINISH,
                                     "reset calibration finish");
    CHECK(P("dservo step +500").kind == CON_BAD_ARGS && P("rservo step -500").kind == CON_BAD_ARGS &&
          P("dservo mark left").kind == CON_BAD_ARGS, "unsafe or unknown calibration requests refused");
    CHECK(P("motion aligned").kind == CON_BAD_ARGS, "no console alignment bypass");
    CHECK(P("motion status").kind == CON_MOTION_STATUS, "read-only motion status");
    c = P("motion observe"); CHECK(c.kind == CON_MOTION_CMD && c.num == MCMD_SENSOR_OBSERVE, "sensor witness start");
    c = P("motion mark 1"); CHECK(c.kind == CON_MOTION_CMD && c.num == MCMD_MARK_COLUMN && c.us == 1, "manual C1 mark");
    c = P("motion mark 2"); CHECK(c.kind == CON_MOTION_CMD && c.num == MCMD_MARK_COLUMN && c.us == 2, "manual C2 mark");
    c = P("motion mark 3"); CHECK(c.kind == CON_MOTION_CMD && c.num == MCMD_MARK_COLUMN && c.us == 3, "manual C3 mark");
    CHECK(P("motion mark 4").kind == CON_BAD_ARGS, "invalid manual column refused");
    c = P("motion sign +"); CHECK(c.kind == CON_MOTION_CMD && c.num == MCMD_SET_SONAR_SIGN && c.us == 1, "positive sonar sign");
    c = P("motion sign -"); CHECK(c.kind == CON_MOTION_CMD && c.num == MCMD_SET_SONAR_SIGN && c.us == 2, "negative sonar sign");
    c = P("motor bench arm unloaded"); CHECK(c.kind == CON_MOTOR_BENCH && c.num == 1, "explicit unloaded arm");
    CHECK(c.us == 1, "default bench level 1");
    c = P("motor bench arm unloaded 2"); CHECK(c.kind == CON_MOTOR_BENCH && c.num == 1 && c.us == 2, "bench level 2");
    c = P("motor bench arm unloaded 3"); CHECK(c.kind == CON_MOTOR_BENCH && c.num == 1 && c.us == 3, "bench level 3");
    c = P("motor bench arm unloaded 4"); CHECK(c.kind == CON_BAD_ARGS, "reject bench level 4");
    c = P("motor bench a"); CHECK(c.kind == CON_MOTOR_BENCH && c.num == 2, "DIR0 test");
    c = P("motor bench b"); CHECK(c.kind == CON_MOTOR_BENCH && c.num == 3, "DIR1 test");
    c = P("motor bench stop"); CHECK(c.kind == CON_MOTOR_BENCH && c.num == 4, "motor stop");
    c = P("motor bench status"); CHECK(c.kind == CON_MOTOR_BENCH && c.num == 5, "motor bench status");
    c = P("motor bench arm"); CHECK(c.kind == CON_BAD_ARGS, "arm requires unloaded declaration");
    c = P("rail arm"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_ARM, "independent rail arm");
    c = P("rail c1"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_C1, "rail C1");
    c = P("rail c2"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_C2, "rail C2");
    c = P("rail c3"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_C3, "rail C3");
    c = P("rail sequence"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_SEQUENCE, "C2 C3 C2 sequence");
    c = P("rail reference"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_HOME_REF, "non-moving HOME witness");
    c = P("rail manualhome"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_MANUAL_HOME, "operator manual HOME confirmation");
    c = P("rail manualc1"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_MANUAL_C1, "operator manual C1 confirmation");
    c = P("rail manualc2"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_MANUAL_C2, "operator manual C2 confirmation");
    c = P("rail manualc3"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_MANUAL_C3, "operator manual C3 confirmation");
    c = P("rail home"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_HOME, "guarded HOME return");
    c = P("rail reversec2 confirmed"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_REVERSE_C2, "guarded equal-time C2 reverse");
    CHECK(P("rail reversec2").kind == CON_BAD_ARGS, "reverse requires explicit operator confirmation");
    c = P("rail full"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_FULL_SEQUENCE, "full rail sequence");
    c = P("rail retreat"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_RETREAT, "left-only far fault recovery");
    c = P("rail seek"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_LIMIT_SEEK, "LEFT RETREAT limit seek");
    c = P("rail gamestart"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_GAME_START, "game start");
    c = P("rail gamedrop"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_GAME_DROP, "game drop");
    c = P("rail gameend"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_GAME_END, "game end");
    CHECK(P("rail gamedrop now").kind == CON_BAD_ARGS, "game drop takes no argument");
    c = P("rail calapproach"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_CAL_APPROACH, "capture measured approach jog");
    c = P("rail calcruise"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_CAL_CRUISE, "capture measured cruise jog");
    c = P("rail calibrate"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_CAL_GUIDE, "arm guided measured jog capture");
    c = P("rail calsave"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_AUTO_CAL_SAVE, "persist reviewed measured speed");
    c = P("jog a 20"); CHECK(c.kind == CON_JOG && c.num == MCMD_JOG_A && c.us == 20, "leased jog A");
    c = P("jog b 40"); CHECK(c.kind == CON_JOG && c.num == MCMD_JOG_B && c.us == 40, "leased jog B");
    c = P("jog stop"); CHECK(c.kind == CON_JOG && c.num == MCMD_STOP, "jog priority stop");
    c = P("jog release"); CHECK(c.kind == CON_JOG && c.num == MCMD_JOG_RELEASE, "button release is scoped to jog");
    CHECK(P("jog a 100").kind == CON_BAD_ARGS && P("jog a 23").kind == CON_BAD_ARGS &&
          P("jog a 20 extra").kind == CON_BAD_ARGS, "jog bounds and trailing words");
    c = P("rail stop"); CHECK(c.kind == CON_AUTO_RAIL && c.num == MCMD_STOP, "rail priority STOP");
    c = P("rail status"); CHECK(c.kind == CON_AUTO_RAIL && c.num == 0, "read-only rail status");
    c = P("sub arm"); CHECK(c.kind == CON_AUTO_SUB && c.num == MCMD_AUTO_ARM, "integrated arm");
    c = P("sub c1"); CHECK(c.kind == CON_AUTO_SUB && c.num == MCMD_SUB_C1, "integrated C1 and DROP");
    c = P("sub c2"); CHECK(c.kind == CON_AUTO_SUB && c.num == MCMD_SUB_C2, "integrated C2 and DROP");
    c = P("sub c3"); CHECK(c.kind == CON_AUTO_SUB && c.num == MCMD_SUB_C3, "integrated C3 and DROP");
    c = P("sub sequence"); CHECK(c.kind == CON_AUTO_SUB && c.num == MCMD_SUB_SEQUENCE, "integrated C2 C3 C2");
    c = P("sub full"); CHECK(c.kind == CON_AUTO_SUB && c.num == MCMD_SUB_FULL, "integrated full route");
    c = P("sub stop"); CHECK(c.kind == CON_AUTO_SUB && c.num == MCMD_STOP, "integrated STOP");
    CHECK(P("rail c4").kind == CON_BAD_ARGS && P("rail c2 40").kind == CON_BAD_ARGS,
          "rail parser refuses unknown or variable PWM commands");
    CHECK(P("motion sign x").kind == CON_BAD_ARGS, "invalid sonar sign refused");
    CHECK(P("buzz test").kind == CON_BUZZER && P("BUZZ TEST").kind == CON_BUZZER, "buzz test");
    CHECK(P("buzz").kind == CON_BAD_ARGS && P("buzz loud").kind == CON_BAD_ARGS && P("buzz test 5").kind == CON_BAD_ARGS,
          "buzz: only 'buzz test'");
    CHECK(P("buzz test").num == 0u && P("buzz win").kind == CON_BUZZER && P("buzz win").num == 1u &&
          P("buzz lose").kind == CON_BUZZER && P("buzz lose").num == 2u && P("b").num == 0u &&
          P("buzz win 2").kind == CON_BAD_ARGS, "buzz win / lose puzzle-result tones");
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
