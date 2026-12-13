#ifndef WEB_CONTROL_H
#define WEB_CONTROL_H
#include <stdbool.h>
#include "rtos_msgs.h"

/* Fixed JSON-line wire format; returns false for every other protocol line. */
bool web_control_parse(const char *line, web_cmd_t *out);
uint8_t web_control_admit(const web_cmd_t *cmd, uint32_t boot_id, uint64_t *last_id, bool busy);
const char *web_action_name(uint8_t button);
const char *web_ack_reason(uint8_t reason);
#endif
