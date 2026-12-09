/*
 * task_camera.c - CameraWiFi task (priority 2): the Pico's only network code.
 *
 * Owns: the cyw43 radio (via pico_cyw43_arch_lwip_sys_freertos), one TCP client socket to the laptop,
 *       egStatus STATUS_WIFI_UP / STATUS_LINK_UP, qCameraReq (consumer), qCameraResult (producer).
 * Never touches the motor, servos, limits or the sonar, and never prints (Diagnostics prints).
 *
 * Bounding rules (prompt section 6.6 / 7): every wait is bounded and at most CAM_SLICE_MS long, and the
 * task heartbeats between slices, so a dead laptop/AP can never freeze it unnoticed (the watchdog sees a
 * stale heartbeat). It runs below every control task, so even a CPU-hungry network burst cannot delay
 * Motor (6) or Sonar (5); cyw43 and lwIP's own tasks are pinned to priority 2 too (CMakeLists.txt).
 *
 * Configuration (R2): loaded at start and on CAMCTL_RELOAD from the flash record / wifi_secrets.h via
 * net_select_now() (netcfg.c, host-tested). Not configured -> every request answers CAM_ERROR at once.
 * "wifi test" (CAMCTL_TEST) reports each stage to Diagnostics through qWifiTest (never the password).
 *
 * Results: only an answer to the pending request of THIS boot's session is forwarded (camlink, host-
 * tested); the Supervisor/FSM check request and session ids again. Link down, laptop silent, connection
 * reset, garbage: the pending request ends as CAM_ERROR / CAM_TIMEOUT, never as a WIN.
 */
#include "rtos_app.h"
#include "proto.h"
#include "tuning.h"
#include <errno.h>
#include <string.h>
#include "pico/cyw43_arch.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"

/* The configuration is chosen at RUN time (flash record > wifi_secrets.h > none), so the full
 * cyw43/lwIP path is always compiled and linked, whatever the build had. */
static netcfg_sel_t s_cfg;
static bool s_radio_tried, s_radio_ok;
static int  s_radio_rc;
static volatile bool s_reload, s_test;
#define WIFI_CONFIGURED (s_cfg.wifi_ok)

#define CAM_SLICE_MS          ((uint32_t)PERIOD_CAMERA_MS)  /* longest single wait; also the request pick-up latency */
#define CAM_WIFI_CHECK_MS   1000u    /* how often an established link re-checks the Wi-Fi state */

static camlink_t       s_link;
static proto_lineacc_t s_acc;
static int             s_sock = -1;
static char            s_tx[160];
static char            s_rx[128];

const camlink_t *camera_link_snapshot(void) { return &s_link; }

/* Control requests from Diagnostics: only set flags; the loops below act on them at a safe point. */
static void poll_ctl(void)
{
    cam_ctl_t c;
    while (xQueueReceive(qCamCtl, &c, 0) == pdPASS) {
        if (c.kind == CAMCTL_RELOAD) s_reload = true;
        else if (c.kind == CAMCTL_TEST) s_test = true;
    }
}
static bool ctl_pending(void) { poll_ctl(); return s_reload || s_test; }

static uint32_t now_ms(void) { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS); }

static void set_state(camlink_state_t st, int32_t detail)
{
    if (g_stats[TASK_CAMERA].state != (uint32_t)st) app_log(TASK_CAMERA, LOG_WIFI, (int16_t)st, detail);
    g_stats[TASK_CAMERA].state = (uint32_t)st;
    if (st == CAMLINK_UP) xEventGroupSetBits(egStatus, STATUS_LINK_UP);
    else                  xEventGroupClearBits(egStatus, STATUS_LINK_UP);
}

static void post(const cam_result_t *r)
{
    if (xQueueSend(qCameraResult, r, 0) != pdPASS) {
        g_stats[TASK_CAMERA].q_drops++;     /* the FSM's own validation timeout still ends it as CAMERA_ERROR */
        app_log(TASK_CAMERA, LOG_QFULL, 0, (int32_t)r->request_id);
        return;
    }
    app_log(TASK_CAMERA, LOG_CAM, r->result, (int32_t)r->request_id);
}

/* Fail every request that arrives while there is no link, so the player sees CAMERA_ERROR at once
 * instead of waiting VALIDATION_TIMEOUT_MS. Waits at most `ms` in CAM_SLICE_MS slices. */
static void wait_without_link(uint32_t ms, const char *why)
{
    uint32_t start = now_ms();
    for (;;) {
        app_heartbeat(TASK_CAMERA);
        uint32_t spent = now_ms() - start;
        if (spent >= ms || ctl_pending()) return;
        uint32_t slice = ms - spent < CAM_SLICE_MS ? ms - spent : CAM_SLICE_MS;
        cam_req_t rq;
        if (xQueueReceive(qCameraReq, &rq, pdMS_TO_TICKS(slice)) == pdPASS) {
            cam_result_t r;
            camlink_on_request(&s_link, &rq, now_ms());
            if (camlink_fail_pending(&s_link, why, &r)) post(&r);
        }
    }
}

static bool wifi_is_up(void)
{
    cyw43_arch_lwip_begin();
    int st = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
    cyw43_arch_lwip_end();
    return st == CYW43_LINK_UP;
}

/* Starts an async join and polls its status in slices (requests meanwhile are failed). */
static bool wifi_connect(void)
{
    set_state(CAMLINK_WIFI_CONNECTING, 0);
    if (cyw43_arch_wifi_connect_async(s_cfg.cfg.ssid, s_cfg.cfg.pass, CYW43_AUTH_WPA2_AES_PSK) != 0) {
        set_state(CAMLINK_WIFI_FAILED, -100);
        return false;
    }
    uint32_t start = now_ms();
    while (now_ms() - start < WIFI_CONNECT_TIMEOUT_MS) {
        cyw43_arch_lwip_begin();
        int st = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
        cyw43_arch_lwip_end();
        if (st == CYW43_LINK_UP) {
            xEventGroupSetBits(egStatus, STATUS_WIFI_UP);
            return true;
        }
        if (st == CYW43_LINK_FAIL || st == CYW43_LINK_NONET || st == CYW43_LINK_BADAUTH) {
            set_state(CAMLINK_WIFI_FAILED, st);
            return false;
        }
        wait_without_link(CAM_SLICE_MS * 4, "wifi connecting");
    }
    set_state(CAMLINK_WIFI_FAILED, -1);    /* -1 = join timeout */
    return false;
}

static void close_socket(void)
{
    if (s_sock >= 0) lwip_close(s_sock);
    s_sock = -1;
}

/* Non-blocking connect, completion polled with select() in CAM_SLICE_MS slices. */
static bool tcp_connect(void)
{
    set_state(CAMLINK_TCP_CONNECTING, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = lwip_htons(s_cfg.cfg.port);
    if (!inet_aton(s_cfg.cfg.host, &a.sin_addr)) { set_state(CAMLINK_TCP_FAILED, -2); return false; }

    s_sock = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s_sock < 0) { set_state(CAMLINK_TCP_FAILED, -3); return false; }
    int fl = lwip_fcntl(s_sock, F_GETFL, 0);
    lwip_fcntl(s_sock, F_SETFL, fl | O_NONBLOCK);
    int on = 1;
    lwip_setsockopt(s_sock, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);

    if (lwip_connect(s_sock, (struct sockaddr *)&a, sizeof a) == 0) return true;
    if (errno != EINPROGRESS) { set_state(CAMLINK_TCP_FAILED, errno); close_socket(); return false; }

    uint32_t start = now_ms();
    while (now_ms() - start < CAMERA_TCP_CONNECT_TIMEOUT_MS) {
        app_heartbeat(TASK_CAMERA);
        cam_req_t rq; cam_result_t r;
        if (xQueueReceive(qCameraReq, &rq, 0) == pdPASS) {           /* nobody to ask yet */
            camlink_on_request(&s_link, &rq, now_ms());
            if (camlink_fail_pending(&s_link, "laptop not connected", &r)) post(&r);
        }
        fd_set w; FD_ZERO(&w); FD_SET(s_sock, &w);
        struct timeval tv = { 0, (long)CAM_SLICE_MS * 1000 };
        int n = lwip_select(s_sock + 1, NULL, &w, NULL, &tv);
        if (n < 0) break;
        if (n > 0) {
            int err = 0; socklen_t len = sizeof err;
            lwip_getsockopt(s_sock, SOL_SOCKET, SO_ERROR, &err, &len);
            if (err == 0) return true;
            set_state(CAMLINK_TCP_FAILED, err);
            close_socket();
            return false;
        }
    }
    set_state(CAMLINK_TCP_FAILED, -1);    /* -1 = connect timeout */
    close_socket();
    return false;
}

/* Sends the whole buffer within CAMERA_SEND_TIMEOUT_MS. */
static bool send_all(const char *buf, int len)
{
    uint32_t start = now_ms();
    int off = 0;
    while (off < len) {
        if (now_ms() - start >= CAMERA_SEND_TIMEOUT_MS) return false;
        int n = lwip_send(s_sock, buf + off, (size_t)(len - off), 0);
        if (n > 0) { off += n; continue; }
        if (n < 0 && errno != EWOULDBLOCK && errno != EAGAIN) return false;
        app_heartbeat(TASK_CAMERA);
        fd_set w; FD_ZERO(&w); FD_SET(s_sock, &w);
        struct timeval tv = { 0, (long)CAM_SLICE_MS * 1000 };
        if (lwip_select(s_sock + 1, NULL, &w, NULL, &tv) < 0) return false;
    }
    return true;
}

/* One connected session. Returns (with the socket closed) when the link is lost; `why` says why. */
static const char *run_session(void)
{
    int n = proto_format_hello(s_tx, sizeof s_tx, g_boot_id);
    if (n < 0 || !send_all(s_tx, n)) return "send hello failed";
    proto_lineacc_init(&s_acc);
    set_state(CAMLINK_UP, 0);
    uint32_t last_wifi_check = now_ms();

    for (;;) {
        app_heartbeat(TASK_CAMERA);
        cam_req_t rq; cam_result_t r;
        if (ctl_pending()) return s_reload ? "configuration reloaded" : "wifi test requested";

        while (xQueueReceive(qCameraReq, &rq, 0) == pdPASS) {
            camlink_on_request(&s_link, &rq, now_ms());
            n = proto_format_request(s_tx, sizeof s_tx, rq.request_id, rq.session_id, g_boot_id);
            if (n < 0 || !send_all(s_tx, n)) return "send request failed";
        }
        if (camlink_check_timeout(&s_link, now_ms(), &r)) {
            post(&r);
            return "laptop silent (validation timeout)";   /* half-open connection suspected: reconnect */
        }
        if (now_ms() - last_wifi_check >= CAM_WIFI_CHECK_MS) {
            last_wifi_check = now_ms();
            if (!wifi_is_up()) { xEventGroupClearBits(egStatus, STATUS_WIFI_UP); return "wifi lost"; }
        }

        fd_set rd; FD_ZERO(&rd); FD_SET(s_sock, &rd);
        struct timeval tv = { 0, (long)CAM_SLICE_MS * 1000 };
        int sel = lwip_select(s_sock + 1, &rd, NULL, NULL, &tv);
        if (sel < 0) return "select error";
        if (sel == 0) continue;
        int got = lwip_recv(s_sock, s_rx, sizeof s_rx, 0);
        if (got == 0) return "laptop closed the connection";
        if (got < 0) {
            if (errno == EWOULDBLOCK || errno == EAGAIN) continue;
            return "connection reset";
        }
        for (int i = 0; i < got; i++) {
            if (proto_lineacc_push(&s_acc, s_rx[i]) && camlink_on_line(&s_link, s_acc.buf, g_boot_id, &r))
                post(&r);
        }
    }
}

static void load_config(void)
{
    net_select_now(&s_cfg);           /* reads the flash record through XIP; never logs the password */
    app_log(TASK_CAMERA, LOG_WIFI_CFG, (int16_t)s_cfg.wifi_source, s_cfg.wifi_ok);
}

static bool radio_init(void)
{
    if (!s_radio_tried) {
        s_radio_tried = true;
        /* cyw43_arch_init() must run inside a task with the scheduler started (sys_freertos mode). */
        s_radio_rc = cyw43_arch_init();
        s_radio_ok = s_radio_rc == 0;
        if (s_radio_ok) cyw43_arch_enable_sta_mode();
    }
    return s_radio_ok;
}

static void wifi_leave(void)
{
    close_socket();
    if (s_radio_ok) {
        cyw43_arch_lwip_begin();
        cyw43_wifi_leave(&cyw43_state, CYW43_ITF_STA);
        cyw43_arch_lwip_end();
    }
    xEventGroupClearBits(egStatus, STATUS_WIFI_UP | STATUS_LINK_UP);
}

/* ---------------- "wifi test": radio init, SSID found, joined, got IP, TCP connect ---------------- */
static void wt_report(wt_stage_t st, wt_result_t res, int32_t detail)
{
    wifi_test_step_t w = { (uint8_t)st, (uint8_t)res, detail };
    if (xQueueSend(qWifiTest, &w, 0) != pdPASS) g_stats[TASK_CAMERA].q_drops++;
}

static volatile bool s_scan_found;
static volatile int16_t s_scan_rssi;
static volatile uint32_t s_scan_count;

static int scan_cb(void *env, const cyw43_ev_scan_result_t *r)      /* runs in the cyw43 context */
{
    (void)env;
    s_scan_count++;
    size_t n = strnlen(s_cfg.cfg.ssid, NET_SSID_MAX);
    if (r && r->ssid_len == n && memcmp(r->ssid, s_cfg.cfg.ssid, n) == 0) {
        if (!s_scan_found || r->rssi > s_scan_rssi) s_scan_rssi = r->rssi;
        s_scan_found = true;
    }
    return 0;
}

static void wait_slices(uint32_t ms)  /* bounded wait that keeps the heartbeat and fails requests */
{
    uint32_t start = now_ms();
    while (now_ms() - start < ms) {
        app_heartbeat(TASK_CAMERA);
        cam_req_t rq; cam_result_t r;
        if (xQueueReceive(qCameraReq, &rq, pdMS_TO_TICKS(CAM_SLICE_MS)) == pdPASS) {
            camlink_on_request(&s_link, &rq, now_ms());
            if (camlink_fail_pending(&s_link, "wifi test running", &r)) post(&r);
        }
    }
}

static void run_wifi_test(void)
{
    wifi_leave();
    load_config();
    wt_report(WT_CONFIG, s_cfg.wifi_ok ? WT_PASS : WT_FAIL, s_cfg.wifi_source);
    s_radio_tried = s_radio_ok ? true : false;          /* a failed init is retried by the test */
    bool radio = radio_init();
    wt_report(WT_RADIO_INIT, radio ? WT_PASS : WT_FAIL, s_radio_rc);
    if (!radio || !s_cfg.wifi_ok) {
        for (int st = WT_SSID_FOUND; st <= WT_TCP_CONNECT; st++) wt_report((wt_stage_t)st, WT_SKIP, 0);
        wt_report(WT_DONE, WT_FAIL, 0);
        return;
    }
    /* SSID visible? (passive information: a hidden SSID can still join) */
    s_scan_found = false; s_scan_rssi = -127; s_scan_count = 0;
    cyw43_wifi_scan_options_t opts;
    memset(&opts, 0, sizeof opts);
    cyw43_arch_lwip_begin();
    int src = cyw43_wifi_scan(&cyw43_state, &opts, NULL, scan_cb);
    cyw43_arch_lwip_end();
    uint32_t start = now_ms();
    for (;;) {
        cyw43_arch_lwip_begin();
        bool active = cyw43_wifi_scan_active(&cyw43_state);
        cyw43_arch_lwip_end();
        if (src != 0 || !active || now_ms() - start > WIFI_SCAN_TIMEOUT_MS) break;
        wait_slices(CAM_SLICE_MS * 2);
    }
    wt_report(WT_SSID_FOUND, s_scan_found ? WT_PASS : WT_FAIL, s_scan_found ? s_scan_rssi : (src ? src : (int32_t)s_scan_count));
    /* join + DHCP */
    bool joined = false, got_ip = false;
    int last = 0;
    if (cyw43_arch_wifi_connect_async(s_cfg.cfg.ssid, s_cfg.cfg.pass, CYW43_AUTH_WPA2_AES_PSK) == 0) {
        start = now_ms();
        while (now_ms() - start < WIFI_CONNECT_TIMEOUT_MS) {
            cyw43_arch_lwip_begin();
            int ws = cyw43_wifi_link_status(&cyw43_state, CYW43_ITF_STA);
            int ts = cyw43_tcpip_link_status(&cyw43_state, CYW43_ITF_STA);
            cyw43_arch_lwip_end();
            last = ts;
            if (ws == CYW43_LINK_JOIN || ts == CYW43_LINK_NOIP || ts == CYW43_LINK_UP) joined = true;
            if (ts == CYW43_LINK_UP) { got_ip = true; break; }
            if (ts == CYW43_LINK_FAIL || ts == CYW43_LINK_NONET || ts == CYW43_LINK_BADAUTH) break;
            wait_slices(CAM_SLICE_MS * 2);
        }
    } else {
        last = -100;
    }
    wt_report(WT_JOINED, joined ? WT_PASS : WT_FAIL, last);
    uint32_t ip = 0;
    if (got_ip) {
        cyw43_arch_lwip_begin();
        ip = cyw43_state.netif[CYW43_ITF_STA].ip_addr.addr;     /* network byte order */
        cyw43_arch_lwip_end();
        xEventGroupSetBits(egStatus, STATUS_WIFI_UP);
    }
    wt_report(WT_GOT_IP, got_ip ? WT_PASS : (joined ? WT_FAIL : WT_SKIP), (int32_t)ip);
    bool tcp = false;
    if (got_ip) {
        tcp = tcp_connect();
        close_socket();
        wt_report(WT_TCP_CONNECT, tcp ? WT_PASS : WT_FAIL, tcp ? (int32_t)s_cfg.cfg.port : -1);
    } else {
        wt_report(WT_TCP_CONNECT, WT_SKIP, 0);
    }
    wt_report(WT_DONE, tcp ? WT_PASS : WT_FAIL, 0);
}

void task_camera(void *arg)
{
    (void)arg;
    camlink_init(&s_link);
    xEventGroupClearBits(egStatus, STATUS_WIFI_UP | STATUS_LINK_UP);
    load_config();

    for (;;) {
        poll_ctl();
        if (s_reload) {
            s_reload = false;
            wifi_leave();
            load_config();
            camlink_backoff_reset(&s_link);
        }
        if (s_test) {
            s_test = false;
            cam_result_t r;
            if (camlink_fail_pending(&s_link, "wifi test running", &r)) post(&r);
            run_wifi_test();
            set_state(CAMLINK_LOST, 0);
            continue;
        }
        if (!WIFI_CONFIGURED) {
            set_state(CAMLINK_NOT_CONFIGURED, 0);
            wait_without_link(1000, "wifi not configured");
            continue;
        }
        if (!radio_init()) {
            set_state(CAMLINK_INIT_FAILED, s_radio_rc);
            wait_without_link(1000, "wifi chip init failed");
            continue;
        }
        if (!wifi_is_up()) {
            xEventGroupClearBits(egStatus, STATUS_WIFI_UP);
            if (!wifi_connect()) { wait_without_link(camlink_backoff_next(&s_link), "wifi down"); continue; }
        }
        if (!tcp_connect()) { wait_without_link(camlink_backoff_next(&s_link), "laptop unreachable"); continue; }
        camlink_backoff_reset(&s_link);
        const char *why = run_session();
        cam_result_t r;
        if (camlink_fail_pending(&s_link, why, &r)) post(&r);
        close_socket();
        set_state(CAMLINK_LOST, 0);
        app_log(TASK_CAMERA, LOG_WIFI, CAMLINK_LOST, s_link.link_errors);
        if (!ctl_pending()) wait_without_link(camlink_backoff_next(&s_link), why);
    }
}
