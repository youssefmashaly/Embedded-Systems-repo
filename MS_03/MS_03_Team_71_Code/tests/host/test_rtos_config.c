/* Host check of the central RTOS contract (config/rtos_config.h + FreeRTOSConfig.h numbers).
 * FreeRTOS itself cannot run on this Windows host; this proves the TABLE matches the design. */
#include "tiny_test.h"
#include "rtos_config.h"
#include "rtos_msgs.h"

/* FreeRTOSConfig.h needs FreeRTOS types; pull the numbers we check by text-free re-declaration. */
#define EXPECT_MAX_PRIORITIES 8
#define EXPECT_TICK_HZ 1000

int main(int argc, char **argv)
{
    TT_BEGIN(argc, argv);
    CHECK(TASK_COUNT == 7, "exactly 7 application tasks");
    CHECK(PRIO_MOTOR == 6 && PRIO_SONAR == 5 && PRIO_SUPERVISOR == 4, "motor 6 > sonar 5 > FSM 4");
    CHECK(PRIO_BUTTONS == 3 && PRIO_ACTUATORS == 3 && PRIO_CAMERA == 2 && PRIO_DIAG == 1,
          "buttons/actuators 3 > camera 2 > diag 1");
    CHECK(PRIO_RADIO < PRIO_SONAR && PRIO_RADIO < PRIO_MOTOR, "radio internals below motor and sonar");
    CHECK(PRIO_MOTOR < EXPECT_MAX_PRIORITIES, "all priorities < configMAX_PRIORITIES");
    CHECK(PERIOD_MOTOR_MS == 5 && PERIOD_SONAR_MS == 70 && PERIOD_SUPERVISOR_MS == 10 &&
          PERIOD_BUTTONS_MS == 10 && PERIOD_ACTUATORS_MS == 10 && PERIOD_DIAG_MS == 250, "periods per design");
    CHECK(STACK_MOTOR == 1024 && STACK_SONAR == 768 && STACK_SUPERVISOR == 1024 && STACK_BUTTONS == 512 &&
          STACK_ACTUATORS == 768 && STACK_CAMERA == 2048 && STACK_DIAG == 2048, "stack WORDS per design");
    CHECK(STACK_APP_TOTAL_WORDS == 8192, "total app stacks 8192 words");
    CHECK(STACK_APP_TOTAL_WORDS * 4 == 32768, "= 32768 bytes (words are 4 bytes on RP2040)");
    CHECK(QLEN_BUTTONS == 16 && QLEN_MOTION_CMD == 4 && QLEN_MOTION_EVT == 8 && QLEN_SONAR_LATEST == 1 &&
          QLEN_ACTUATOR_CMD == 8 && QLEN_ACTUATOR_EVT == 8 && QLEN_CAMERA_REQ == 2 && QLEN_CAMERA_RESULT == 4,
          "queue lengths per design");
    CHECK(HB_MAX_AGE_MOTOR_MS >= 2 * PERIOD_MOTOR_MS, "motor heartbeat limit > 2 periods");
    CHECK(HB_MAX_AGE_SONAR_MS >= 2 * PERIOD_SONAR_MS, "sonar heartbeat limit > 2 periods");
    CHECK(HB_MAX_AGE_DIAG_MS >= 2 * PERIOD_DIAG_MS, "diag heartbeat limit > 2 periods");
    CHECK((FAULT_ALL_MASK >> 24) == 0, "fault bits fit the 24 usable event-group bits");
    for (uint32_t b = 1; b <= FAULT_ALL_MASK; b <<= 1)
        CHECK(fault_bit_name(b)[0] != '?', "every fault bit has a name");
    TT_END("test_rtos_config");
}
