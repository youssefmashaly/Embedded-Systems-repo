#include "web_control.h"
#include <stdio.h>
#include <string.h>

static const char *const actions[BTN_COUNT] = {
    "column_1", "column_2", "column_3", "drop", "confirm", "start_over"
};

bool web_control_parse(const char *line, web_cmd_t *out)
{
    if (!line || !out) return false;
    unsigned long boot = 0;
    unsigned long long id = 0;
    char action[16] = {0};
    int end = 0;
    if (sscanf(line, "{\"type\":\"control\",\"boot_id\":%lu,\"command_id\":%llu,\"action\":\"%15[a-z_0-9]\"}%n",
               &boot, &id, action, &end) != 3 || !end || line[end] != '\0' ||
        !id || id > 9007199254740991ULL || boot > UINT32_MAX)
        return false;
    for (uint8_t i = 0; i < BTN_COUNT; ++i) {
        if (strcmp(action, actions[i]) == 0) {
            out->boot_id = (uint32_t)boot;
            out->command_id = (uint64_t)id;
            out->button = i;
            return true;
        }
    }
    return false;
}

uint8_t web_control_admit(const web_cmd_t *cmd, uint32_t boot_id, uint64_t *last_id, bool busy)
{
    if (!cmd || !last_id) return WEB_ACK_INVALID;
    if (cmd->boot_id != boot_id) return WEB_ACK_STALE_BOOT;
    if (cmd->command_id <= *last_id) return WEB_ACK_DUPLICATE;
    *last_id = cmd->command_id; /* consume even a rejected command; delayed retry cannot fire later */
    if (cmd->button >= BTN_COUNT) return WEB_ACK_INVALID;
    if (busy) return WEB_ACK_BUSY;
    return WEB_ACK_FSM;
}

const char *web_action_name(uint8_t button)
{
    return button < BTN_COUNT ? actions[button] : "invalid";
}

const char *web_ack_reason(uint8_t reason)
{
    static const char *const names[] = {
        "NONE", "STALE_BOOT", "DUPLICATE", "BUSY", "INVALID", "QUEUE_FULL"
    };
    return reason < sizeof names / sizeof names[0] ? names[reason] : "INVALID";
}
