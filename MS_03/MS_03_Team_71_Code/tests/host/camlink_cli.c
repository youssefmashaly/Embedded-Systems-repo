/* camlink_cli - the firmware's pure camera-link logic (proto.c camlink) behind a line interface, so
 * tools/link_e2e.py can drive it against the REAL laptop backend (Pair C) over both channels with no
 * hardware. Not a unit test by itself. Commands (stdin, one per line); every reply block ends with ".":
 *   HELLO                    -> "HELLO <hello json>"
 *   REQ <id> <mask>          -> camlink_start; "USB <line>" / "TCP <line>" per channel, or "RESULT ..."
 *   RX USB|TCP <line>        -> camlink_accept: "RESULT <id> <kind> <reason>" or "IGNORED"
 *   NOW <ms>                 -> set the clock, check the timeout: maybe "RESULT <id> TIMEOUT ..."
 *   LOST USB|TCP             -> channel lost: maybe "RESULT <id> ERROR ..."
 *   STATS                    -> "STATS answered=.. ignored=.. duplicates=.. garbage=.. timeouts=.. usb=.. wifi=.." */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "proto.h"

#define BOOT 4242u

static const char *kind(uint8_t k)
{
    return k == CAM_VALID ? "VALID" : k == CAM_INVALID ? "INVALID" : k == CAM_TIMEOUT ? "TIMEOUT" : "ERROR";
}
static void result(const cam_result_t *r) { printf("RESULT %lu %s %s\n", (unsigned long)r->request_id, kind(r->result), r->reason); }
static void strip(char *s) { size_t n = strlen(s); while (n && (s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = 0; }

int main(void)
{
    static char line[2048], buf[256];
    camlink_t c; camlink_init(&c);
    uint32_t now = 1000;
    cam_result_t r;
    while (fgets(line, sizeof line, stdin)) {
        strip(line);
        if (!strncmp(line, "HELLO", 5)) {
            proto_format_hello(buf, sizeof buf, BOOT); strip(buf); printf("HELLO %s\n", buf);
        } else if (!strncmp(line, "REQ ", 4)) {
            unsigned long id = 0, mask = 0;
            sscanf(line + 4, "%lu %lu", &id, &mask);
            cam_req_t rq = { (uint32_t)id, BOOT };
            if (camlink_start(&c, &rq, now, (uint8_t)mask, &r)) result(&r);
            else {
                proto_format_request(buf, sizeof buf, rq.request_id, BOOT, BOOT); strip(buf);
                if (mask & CH_USB) printf("USB %s\n", buf);
                if (mask & CH_WIFI) printf("TCP %s\n", buf);
            }
        } else if (!strncmp(line, "RX ", 3)) {
            uint8_t ch = !strncmp(line + 3, "USB ", 4) ? CH_USB : CH_WIFI;
            proto_result_t pr;
            proto_status_t st = proto_parse_validation_result(line + 7, &pr);
            if (camlink_accept(&c, ch, st, &pr, BOOT, &r)) result(&r); else printf("IGNORED\n");
        } else if (!strncmp(line, "NOW ", 4)) {
            now = (uint32_t)strtoul(line + 4, NULL, 10);
            if (camlink_check_timeout(&c, now, &r)) result(&r);
        } else if (!strncmp(line, "LOST ", 5)) {
            if (camlink_channel_lost(&c, !strcmp(line + 5, "USB") ? CH_USB : CH_WIFI, "channel lost", &r)) result(&r);
        } else if (!strcmp(line, "STATS")) {
            printf("STATS answered=%lu ignored=%lu duplicates=%lu garbage=%lu timeouts=%lu usb=%lu wifi=%lu\n",
                   (unsigned long)c.answered, (unsigned long)c.stale, (unsigned long)c.duplicates, (unsigned long)c.garbage,
                   (unsigned long)c.timeouts, (unsigned long)c.ch_answered[0], (unsigned long)c.ch_answered[1]);
        }
        printf(".\n");
        fflush(stdout);
    }
    return 0;
}
