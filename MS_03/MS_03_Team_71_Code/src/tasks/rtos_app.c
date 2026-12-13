/* rtos_app.c - creates every RTOS object STATICALLY before the scheduler starts and checks
 * every return value. Any failure -> motor off + safe halt with the object index. */
#include "rtos_app.h"
#include "safe_halt.h"

QueueHandle_t qButtons, qMotionCmd, qMotionEvt, qSonarLatest, qActuatorCmd, qActuatorEvt,
              qCameraReq, qCameraResult, qLog, qDiagCmd, qSupStatus, qMotorStatus,
              qCalCmd, qCalReply, qCalStatus, qStoreReq, qStoreRes, qCamCtl, qWifiTest,
              qUsbTx, qUsbRx, qRservoCmd, qRservoStatus;
QueueHandle_t qWebCmd, qWebAck, qMotorBenchReply;
QueueHandle_t qWifiCmd, qWifiTx;
EventGroupHandle_t egFaults, egStatus, egHeartbeat;
TaskHandle_t g_task[TASK_COUNT];
uint32_t g_boot_id;
cal_boot_t g_cal_boot;
task_stats_t g_stats[TASK_COUNT];

const task_info_t g_task_info[TASK_COUNT] = {
    [TASK_MOTOR]      = { "MotorSafety", PRIO_MOTOR,      PERIOD_MOTOR_MS,      STACK_MOTOR,      HB_MAX_AGE_MOTOR_MS },
    [TASK_SONAR]      = { "Ultrasonic",  PRIO_SONAR,      PERIOD_SONAR_MS,      STACK_SONAR,      HB_MAX_AGE_SONAR_MS },
    [TASK_SUPERVISOR] = { "SupervisorFSM", PRIO_SUPERVISOR, PERIOD_SUPERVISOR_MS, STACK_SUPERVISOR, HB_MAX_AGE_SUPERVISOR_MS },
    [TASK_BUTTONS]    = { "Buttons",     PRIO_BUTTONS,    PERIOD_BUTTONS_MS,    STACK_BUTTONS,    HB_MAX_AGE_BUTTONS_MS },
    [TASK_ACTUATORS]  = { "Actuators",   PRIO_ACTUATORS,  PERIOD_ACTUATORS_MS,  STACK_ACTUATORS,  HB_MAX_AGE_ACTUATORS_MS },
    [TASK_CAMERA]     = { "CameraWiFi",  PRIO_CAMERA,     PERIOD_CAMERA_MS,     STACK_CAMERA,     HB_MAX_AGE_CAMERA_MS },
    [TASK_DIAG]       = { "Diagnostics", PRIO_DIAG,       PERIOD_DIAG_MS,       STACK_DIAG,       HB_MAX_AGE_DIAG_MS },
};

/* ---------- static storage ---------- */
#define QSTORE(name, len, type) \
    static uint8_t name##_buf[(len) * sizeof(type)]; static StaticQueue_t name##_cb;
QSTORE(qButtons,      QLEN_BUTTONS,       btn_event_t)
QSTORE(qWebCmd,       QLEN_WEB_CMD,       web_cmd_t)
QSTORE(qWebAck,       QLEN_WEB_ACK,       web_ack_t)
QSTORE(qMotorBenchReply, 8, bench_report_t)
QSTORE(qMotionCmd,    QLEN_MOTION_CMD,    motion_cmd_t)
QSTORE(qMotionEvt,    QLEN_MOTION_EVT,    motion_evt_t)
QSTORE(qSonarLatest,  QLEN_SONAR_LATEST,  sonar_sample_t)
QSTORE(qActuatorCmd,  QLEN_ACTUATOR_CMD,  act_cmd_t)
QSTORE(qActuatorEvt,  QLEN_ACTUATOR_EVT,  act_evt_t)
QSTORE(qCameraReq,    QLEN_CAMERA_REQ,    cam_req_t)
QSTORE(qCameraResult, QLEN_CAMERA_RESULT, cam_result_t)
QSTORE(qLog,          QLEN_LOG,           log_msg_t)
QSTORE(qDiagCmd,      QLEN_DIAG_CMD,      diag_cmd_t)
QSTORE(qSupStatus,    1,                  sup_status_t)
QSTORE(qMotorStatus,  1,                  motor_status_t)
QSTORE(qCalCmd,       QLEN_CAL_CMD,       cal_cmd_t)
QSTORE(qCalReply,     QLEN_CAL_REPLY,     cc_reply_t)
QSTORE(qCalStatus,    1,                  cal_status_t)
QSTORE(qStoreReq,     QLEN_STORE_REQ,     store_req_t)
QSTORE(qStoreRes,     QLEN_STORE_RES,     store_res_t)
QSTORE(qCamCtl,       QLEN_CAM_CTL,       cam_ctl_t)
QSTORE(qWifiTest,     QLEN_WIFI_TEST,     wifi_test_step_t)
QSTORE(qUsbTx,        QLEN_USB_TX,        usb_line_t)
QSTORE(qUsbRx,        QLEN_USB_RX,        usb_rx_t)
QSTORE(qWifiCmd,       QLEN_WIFI_CMD,      wifi_cmd_line_t)
QSTORE(qWifiTx,        QLEN_WIFI_TX,       wifi_tx_line_t)
QSTORE(qRservoCmd,    QLEN_RSERVO_CMD,    rservo_cmd_t)
QSTORE(qRservoStatus, 1,                  rservo_status_t)
static StaticEventGroup_t egFaults_cb, egStatus_cb, egHeartbeat_cb;

static StackType_t stk_motor[STACK_MOTOR], stk_sonar[STACK_SONAR], stk_sup[STACK_SUPERVISOR],
                   stk_btn[STACK_BUTTONS], stk_act[STACK_ACTUATORS], stk_cam[STACK_CAMERA],
                   stk_diag[STACK_DIAG];
static StaticTask_t tcb[TASK_COUNT];

#define MKQ(name, len, type, idx) do { \
    name = xQueueCreateStatic((len), sizeof(type), name##_buf, &name##_cb); \
    if (name == NULL) team71_safe_halt(HALT_OBJECT_CREATE, (idx)); \
    vQueueAddToRegistry(name, #name); } while (0)

void rtos_app_create(void)
{
    MKQ(qButtons,      QLEN_BUTTONS,       btn_event_t,    101);
    MKQ(qWebCmd,       QLEN_WEB_CMD,       web_cmd_t,      124);
    MKQ(qWebAck,       QLEN_WEB_ACK,       web_ack_t,      125);
    MKQ(qMotorBenchReply, 8, bench_report_t, 126);
    MKQ(qMotionCmd,    QLEN_MOTION_CMD,    motion_cmd_t,   102);
    MKQ(qMotionEvt,    QLEN_MOTION_EVT,    motion_evt_t,   103);
    MKQ(qSonarLatest,  QLEN_SONAR_LATEST,  sonar_sample_t, 104);
    MKQ(qActuatorCmd,  QLEN_ACTUATOR_CMD,  act_cmd_t,      105);
    MKQ(qActuatorEvt,  QLEN_ACTUATOR_EVT,  act_evt_t,      106);
    MKQ(qCameraReq,    QLEN_CAMERA_REQ,    cam_req_t,      107);
    MKQ(qCameraResult, QLEN_CAMERA_RESULT, cam_result_t,   108);
    MKQ(qLog,          QLEN_LOG,           log_msg_t,      109);
    MKQ(qDiagCmd,      QLEN_DIAG_CMD,      diag_cmd_t,     110);
    MKQ(qSupStatus,    1,                  sup_status_t,   111);
    MKQ(qMotorStatus,  1,                  motor_status_t, 112);
    MKQ(qCalCmd,       QLEN_CAL_CMD,       cal_cmd_t,      113);
    MKQ(qCalReply,     QLEN_CAL_REPLY,     cc_reply_t,     114);
    MKQ(qCalStatus,    1,                  cal_status_t,   115);
    MKQ(qStoreReq,     QLEN_STORE_REQ,     store_req_t,    116);
    MKQ(qStoreRes,     QLEN_STORE_RES,     store_res_t,    117);
    MKQ(qCamCtl,       QLEN_CAM_CTL,       cam_ctl_t,      118);
    MKQ(qWifiTest,     QLEN_WIFI_TEST,     wifi_test_step_t, 119);
    MKQ(qUsbTx,        QLEN_USB_TX,        usb_line_t,     120);
    MKQ(qUsbRx,        QLEN_USB_RX,        usb_rx_t,       121);
    MKQ(qWifiCmd,       QLEN_WIFI_CMD,      wifi_cmd_line_t, 127);
    MKQ(qWifiTx,        QLEN_WIFI_TX,       wifi_tx_line_t, 128);
    MKQ(qRservoCmd,    QLEN_RSERVO_CMD,    rservo_cmd_t,   122);
    MKQ(qRservoStatus, 1,                  rservo_status_t, 123);

    egFaults    = xEventGroupCreateStatic(&egFaults_cb);
    egStatus    = xEventGroupCreateStatic(&egStatus_cb);
    egHeartbeat = xEventGroupCreateStatic(&egHeartbeat_cb);
    if (!egFaults)    team71_safe_halt(HALT_OBJECT_CREATE, 201);
    if (!egStatus)    team71_safe_halt(HALT_OBJECT_CREATE, 202);
    if (!egHeartbeat) team71_safe_halt(HALT_OBJECT_CREATE, 203);

    static const struct { TaskFunction_t fn; StackType_t *stk; } k[TASK_COUNT] = {
        [TASK_MOTOR] = { task_motor, stk_motor },       [TASK_SONAR] = { task_sonar, stk_sonar },
        [TASK_SUPERVISOR] = { task_supervisor, stk_sup }, [TASK_BUTTONS] = { task_buttons, stk_btn },
        [TASK_ACTUATORS] = { task_actuators, stk_act }, [TASK_CAMERA] = { task_camera, stk_cam },
        [TASK_DIAG] = { task_diag, stk_diag },
    };
    for (int i = 0; i < TASK_COUNT; i++) {
        g_task[i] = xTaskCreateStatic(k[i].fn, g_task_info[i].name, g_task_info[i].stack_words,
                                      NULL, g_task_info[i].prio, k[i].stk, &tcb[i]);
#ifdef TEAM71_INJECT_CREATE_FAIL_TASK   /* bench test J only: -DTEAM71_INJECT_CREATE_FAIL_TASK=<0..6> */
        if (i == TEAM71_INJECT_CREATE_FAIL_TASK) g_task[i] = NULL;   /* pretend creation failed (never scheduled) */
#endif
        if (g_task[i] == NULL) team71_safe_halt(HALT_OBJECT_CREATE, 300u + (uint32_t)i);
    }
}

void app_log(task_id_t src, uint8_t code, int16_t a, int32_t b)
{
    log_msg_t m = { (uint8_t)src, code, a, b, (uint32_t)(time_us_64() / 1000u) };
    if (xQueueSend(qLog, &m, 0) != pdPASS) g_stats[src].log_drops++;
}
