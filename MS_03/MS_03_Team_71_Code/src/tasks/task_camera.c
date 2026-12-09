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

#if __has_include("wifi_secrets.h")
#include "wifi_secrets.h"
#endif
#ifndef TEAM71_WIFI_SSID
#define TEAM71_WIFI_SSID ""
#endif
#ifndef TEAM71_WIFI_PASSWORD
#define TEAM71_WIFI_PASSWORD ""
#endif
#ifndef TEAM71_LAPTOP_IP
#define TEAM71_LAPTOP_IP ""
#endif
#ifndef TEAM71_LAPTOP_PORT
#define TEAM71_LAPTOP_PORT 5005
#endif
/* Read through volatile pointers on purpose: the check happens at run time, so the full cyw43/lwIP
 * path is always compiled AND linked, and a build without secrets has the real image size/RAM. */
static const char *volatile s_ssid = TEAM71_WIFI_SSID;
static const char *volatile s_laptop_ip = TEAM71_LAPTOP_IP;
#define WIFI_CONFIGURED (s_ssid[0] != '\0' && s_laptop_ip[0] != '\0')

#define CAM_SLICE_MS          ((uint32_t)PERIOD_CAMERA_MS)  /* longest single wait; also the request pick-up latency */
#define CAM_WIFI_CHECK_MS   1000u    /* how often an established link re-checks the Wi-Fi state */

static camlink_t       s_link;
static proto_lineacc_t s_acc;
static int             s_sock = -1;
static char            s_tx[160];
static char            s_rx[128];

const camlink_t *camera_link_snapshot(void) { return &s_link; }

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
        if (spent >= ms) return;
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
    if (cyw43_arch_wifi_connect_async(s_ssid, TEAM71_WIFI_PASSWORD, CYW43_AUTH_WPA2_AES_PSK) != 0) {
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
    a.sin_port = lwip_htons((uint16_t)TEAM71_LAPTOP_PORT);
    if (!inet_aton(s_laptop_ip, &a.sin_addr)) { set_state(CAMLINK_TCP_FAILED, -2); return false; }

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

void task_camera(void *arg)
{
    (void)arg;
    camlink_init(&s_link);
    xEventGroupClearBits(egStatus, STATUS_WIFI_UP | STATUS_LINK_UP);

    if (!WIFI_CONFIGURED) {
        set_state(CAMLINK_NOT_CONFIGURED, 0);
        for (;;) wait_without_link(1000, "wifi not configured");
    }
    /* cyw43_arch_init() must run inside a task with the scheduler started (sys_freertos mode). */
    int rc = cyw43_arch_init();
    if (rc != 0) {
        set_state(CAMLINK_INIT_FAILED, rc);
        for (;;) wait_without_link(1000, "wifi chip init failed");
    }
    cyw43_arch_enable_sta_mode();

    for (;;) {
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
        wait_without_link(camlink_backoff_next(&s_link), why);
    }
}
