#include "tiny_test.h"
#include "web_control.h"
#include <string.h>

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    const char *names[] = {"column_1", "column_2", "column_3", "drop", "confirm", "start_over"};
    for (unsigned i = 0; i < BTN_COUNT; ++i) {
        char line[160];
        snprintf(line, sizeof line, "{\"type\":\"control\",\"boot_id\":42,\"command_id\":123456789,\"action\":\"%s\"}", names[i]);
        web_cmd_t c = {0};
        CHECK(web_control_parse(line, &c), "parse action");
        CHECK(c.boot_id == 42, "boot id");
        CHECK(c.command_id == 123456789, "command id");
        CHECK(c.button == i, "button mapping");
        CHECK(strcmp(web_action_name(c.button), names[i]) == 0, "action name");
    }
    web_cmd_t c = {0};
    CHECK(!web_control_parse("{\"type\":\"control\",\"boot_id\":42,\"command_id\":0,\"action\":\"drop\"}", &c), "zero id rejected");
    CHECK(!web_control_parse("{\"type\":\"control\",\"boot_id\":42,\"command_id\":18446744073709551615,\"action\":\"drop\"}", &c), "huge id rejected");
    CHECK(!web_control_parse("{\"type\":\"control\",\"boot_id\":42,\"command_id\":1,\"action\":\"motor_on\"}", &c), "unknown action rejected");
    CHECK(!web_control_parse("{\"type\":\"control\",\"boot_id\":42,\"command_id\":1,\"action\":\"drop\"}junk", &c), "trailing text rejected");
    CHECK(!web_control_parse("{\"type\":\"validation_result\",\"request_id\":1,\"result\":\"valid\"}", &c), "camera line separate");
    uint64_t last = 0;
    c = (web_cmd_t){ 10, 42, BTN_DROP };
    CHECK(web_control_admit(&c, 42, &last, false) == WEB_ACK_FSM && last == 10, "first request admitted");
    CHECK(web_control_admit(&c, 42, &last, false) == WEB_ACK_DUPLICATE, "duplicate blocked");
    c.command_id = 11; c.boot_id = 41;
    CHECK(web_control_admit(&c, 42, &last, false) == WEB_ACK_STALE_BOOT && last == 10, "old boot blocked");
    c.boot_id = 42;
    CHECK(web_control_admit(&c, 42, &last, true) == WEB_ACK_BUSY && last == 11, "busy consumed");
    CHECK(web_control_admit(&c, 42, &last, false) == WEB_ACK_DUPLICATE, "busy retry cannot fire later");
    TT_END("web_control");
}
