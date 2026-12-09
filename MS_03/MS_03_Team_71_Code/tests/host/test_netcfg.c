/* Host test: Wi-Fi/link record (netcfg.c): encode/decode, validation, password masking, source
 * priority, and the "not configured" camera path (CAM_ERROR, never a WIN).
 * All credentials below are FAKE_ fixtures (tools/ownership_audit.py rejects real-looking ones). */
#include "tiny_test.h"
#include "netcfg.h"
#include "proto.h"

static void fill(netcfg_t *c, const char *ssid, const char *pass, const char *host)
{
    netcfg_init(c);
    c->wifi_set = true;
    snprintf(c->ssid, sizeof c->ssid, "%s", ssid);
    snprintf(c->pass, sizeof c->pass, "%s", pass);
    snprintf(c->host, sizeof c->host, "%s", host);
}

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    netcfg_t a, b, comp;
    uint8_t buf[NET_REC_SIZE];
    char why[64], show[200];

    /* ---- record ---- */
    CHECK(NET_REC_SIZE <= 256, "record fits one flash page");
    fill(&a, "FAKE_ssid net", "FAKE_password_1", "192.168.43.20");
    a.port = 6001; a.link_mode = LINK_MODE_USB;
    size_t n = netcfg_encode(&a, 1, buf, sizeof buf);
    CHECK(n == NET_REC_SIZE, "encode size");
    CHECK(netcfg_decode(buf, n, &b) == REC_OK, "decode OK");
    CHECK(b.wifi_set && !strcmp(b.ssid, a.ssid) && !strcmp(b.pass, a.pass) && !strcmp(b.host, a.host) &&
          b.port == 6001 && b.link_mode == LINK_MODE_USB, "round trip");
    { uint8_t t[NET_REC_SIZE]; memcpy(t, buf, n); t[40] ^= 1; CHECK(netcfg_decode(t, n, &b) == REC_BAD_CRC, "bad CRC"); }
    { uint8_t t[NET_REC_SIZE]; memcpy(t, buf, n); le_put_u16(t + 4, 2); CHECK(netcfg_decode(t, n, &b) == REC_BAD_VERSION, "wrong version"); }
    { uint8_t t[NET_REC_SIZE]; memset(t, 0xFF, sizeof t); CHECK(netcfg_decode(t, n, &b) == REC_EMPTY, "erased"); }
    { uint8_t t[NET_REC_SIZE]; memcpy(t, buf, n); memset(t + 60, 0xFF, n - 60); CHECK(netcfg_decode(t, n, &b) != REC_OK, "torn write"); }
    { /* unterminated strings in a CRC-valid record are clamped */
      netcfg_t big; fill(&big, "FAKE_s", "FAKE_password_2", "10.0.0.2");
      memset(big.ssid, 'S', sizeof big.ssid); /* no NUL */
      n = netcfg_encode(&big, 1, buf, sizeof buf);
      CHECK(netcfg_decode(buf, n, &b) == REC_OK && strlen(b.ssid) == NET_SSID_MAX, "unterminated field clamped to 32"); }

    /* ---- validation ---- */
    fill(&a, "FAKE_ssid", "FAKE_password_1", "192.168.1.5");
    CHECK(netcfg_wifi_valid(&a, why, sizeof why), "valid config");
    netcfg_t t = a; t.wifi_set = false; CHECK(!netcfg_wifi_valid(&t, why, sizeof why), "not set");
    t = a; t.ssid[0] = 0;              CHECK(!netcfg_wifi_valid(&t, why, sizeof why) && strstr(why, "ssid"), "no ssid");
    t = a; strcpy(t.pass, "FAKE_12");  CHECK(!netcfg_wifi_valid(&t, why, sizeof why) && strstr(why, "password"), "7-char password");
    t = a; strcpy(t.pass, "FAKE_\x01pw"); CHECK(!netcfg_wifi_valid(&t, why, sizeof why), "control char in password");
    t = a; strcpy(t.host, "");          CHECK(!netcfg_wifi_valid(&t, why, sizeof why) && strstr(why, "IPv4"), "no host");
    t = a; t.port = 0;                  CHECK(!netcfg_wifi_valid(&t, why, sizeof why) && strstr(why, "port"), "port 0");
    CHECK(!strstr(why, a.pass), "validation messages never contain the password");
    CHECK(netcfg_host_ok("10.0.0.1") && netcfg_host_ok("255.255.255.254") && netcfg_host_ok("0.0.0.1"), "good IPv4");
    CHECK(!netcfg_host_ok("0.0.0.0") && !netcfg_host_ok("255.255.255.255") && !netcfg_host_ok("1.2.3.4.5") &&
          !netcfg_host_ok("1..2.3") && !netcfg_host_ok("1.2.3.256") && !netcfg_host_ok("a.b.c.d") &&
          !netcfg_host_ok("1.2.3.4 ") && !netcfg_host_ok("001.2.3.4"), "bad IPv4");

    /* ---- masking ---- */
    fill(&a, "FAKE_ssid", "FAKE_secret_pw_9", "192.168.1.5");
    netcfg_format_show(&a, "flash record", show, sizeof show);
    CHECK(strstr(show, "FAKE_secret_pw_9") == NULL, "show never prints the password");
    CHECK(strstr(show, "secret") == NULL && strstr(show, "_pw_") == NULL, "no password fragment either");
    CHECK(strstr(show, "len 16") && strstr(show, "********") && strstr(show, "FAKE_ssid") && strstr(show, "192.168.1.5:") == NULL,
          "show = ssid, host, length, mask");
    a.pass[0] = 0; netcfg_format_show(&a, "none", show, sizeof show);
    CHECK(strstr(show, "(none)") && strstr(show, "len 0"), "no password -> (none)");

    /* ---- priority: runtime record > compiled header > none ---- */
    netcfg_sel_t s;
    uint8_t er[NET_REC_SIZE]; memset(er, 0xFF, sizeof er);
    fill(&comp, "FAKE_compiled", "FAKE_password_c", "10.0.0.9");
    fill(&a, "FAKE_runtime", "FAKE_password_r", "10.0.0.7");
    n = netcfg_encode(&a, 1, buf, sizeof buf);
    netcfg_select(buf, n, &comp, true, &s);
    CHECK(s.wifi_ok && s.wifi_source == NET_SRC_RUNTIME && !strcmp(s.cfg.ssid, "FAKE_runtime"), "runtime record wins");
    netcfg_select(er, sizeof er, &comp, true, &s);
    CHECK(s.wifi_ok && s.wifi_source == NET_SRC_COMPILED && !strcmp(s.cfg.ssid, "FAKE_compiled"), "no record -> compiled header");
    netcfg_select(er, sizeof er, &comp, false, &s);
    CHECK(!s.wifi_ok && s.wifi_source == NET_SRC_NONE && strstr(s.reason, "not configured"), "neither -> not configured");
    { uint8_t c2[NET_REC_SIZE]; memcpy(c2, buf, n); c2[50] ^= 2;
      netcfg_select(c2, n, &comp, true, &s);
      CHECK(s.wifi_ok && s.wifi_source == NET_SRC_COMPILED && strstr(s.reason, "wifi_secrets"), "corrupt record -> compiled header");
      netcfg_select(c2, n, &comp, false, &s);
      CHECK(!s.wifi_ok && strstr(s.reason, "BAD_CRC"), "corrupt record, no header -> not configured (reason)"); }
    { netcfg_t lo; netcfg_init(&lo); lo.link_mode = LINK_MODE_WIFI;     /* record with only a link mode */
      n = netcfg_encode(&lo, 1, buf, sizeof buf);
      netcfg_select(buf, n, &comp, true, &s);
      CHECK(s.wifi_source == NET_SRC_COMPILED && s.link_mode == LINK_MODE_WIFI && s.cfg.link_mode == LINK_MODE_WIFI,
            "link mode from the record, Wi-Fi from the header");
      netcfg_select(buf, n, NULL, false, &s);
      CHECK(!s.wifi_ok && s.link_mode == LINK_MODE_WIFI, "link-only record, no Wi-Fi"); }
    { netcfg_t bad = comp; bad.pass[3] = 0;
      netcfg_select(er, sizeof er, &bad, true, &s);
      CHECK(!s.wifi_ok, "an invalid compiled header is not used"); }
    netcfg_select(er, sizeof er, NULL, false, &s);
    CHECK(s.link_mode == LINK_MODE_BOTH, "default link mode = both");

    /* ---- not configured: a validation request ends as CAM_ERROR, never VALID ---- */
    camlink_t cl; camlink_init(&cl);
    cam_req_t rq = { 77, 1234 };
    cam_result_t r;
    camlink_on_request(&cl, &rq, 1000);
    CHECK(camlink_fail_pending(&cl, "wifi not configured", &r), "pending request failed at once");
    CHECK(r.result == CAM_ERROR && r.request_id == 77 && r.session_id == 1234, "result = CAM_ERROR for that request");
    CHECK(r.result != CAM_VALID, "never a WIN without configuration");

    CHECK(link_mode_parse("usb") == LINK_MODE_USB && link_mode_parse("both") == LINK_MODE_BOTH &&
          link_mode_parse("x") == -1 && !strcmp(link_mode_name(LINK_MODE_WIFI), "wifi"), "link mode names");
    TT_END("test_netcfg");
}
