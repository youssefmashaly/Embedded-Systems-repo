# Host (PC) unit tests for the pure logic. No Pico SDK, no FreeRTOS.
# Configure + run (see docs/BUILD.md):
#   cmake -S tests/host -B tests/host/build -G Ninja -DCMAKE_C_COMPILER=gcc
#   cmake --build tests/host/build && ctest --test-dir tests/host/build --output-on-failure
cmake_minimum_required(VERSION 3.13)
project(team71_host_tests C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
enable_testing()

set(ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)
set(LOGIC ${ROOT}/src/logic)
add_compile_options(-Wall -Wextra -Wpedantic -Werror)
include_directories(${ROOT}/config ${LOGIC} ${CMAKE_CURRENT_LIST_DIR})

# team71_host_test(<name> <test.c> [logic sources...] [DEFS <compile defs...>])
function(team71_host_test name src)
    cmake_parse_arguments(T "" "" "DEFS" ${ARGN})
    set(srcs "")
    foreach(s ${T_UNPARSED_ARGUMENTS})
        list(APPEND srcs ${LOGIC}/${s})
    endforeach()
    if("motion_safety.c" IN_LIST T_UNPARSED_ARGUMENTS)
        list(APPEND srcs ${LOGIC}/sonar_motion.c)
    endif()
    add_executable(${name} ${CMAKE_CURRENT_LIST_DIR}/${src} ${srcs})
    if(T_DEFS)
        target_compile_definitions(${name} PRIVATE ${T_DEFS})
    endif()
    add_test(NAME ${name} COMMAND ${name})
endfunction()

team71_host_test(test_debounce   test_debounce.c   debounce.c)
team71_host_test(test_pinout     test_pinout.c)
team71_host_test(test_counters   test_counters.c   counters.c)
team71_host_test(test_fsm        test_fsm.c        fsm.c counters.c)
team71_host_test(test_fsm_startover_anytime test_fsm.c fsm.c counters.c DEFS FSM_START_OVER_ONLY_WHEN_FULL=0)
team71_host_test(test_fsm_ms3    test_fsm_ms3.c    fsm.c counters.c)
team71_host_test(test_rtos_config test_rtos_config.c rtos_msgs.c)
team71_host_test(test_actuators  test_actuators.c  actuator_logic.c)
team71_host_test(test_servo_cal test_servo_cal.c servo_cal.c actuator_logic.c)
add_executable(test_reset_hal test_reset_hal.c ${ROOT}/src/hal/hal_io.c)
target_include_directories(test_reset_hal BEFORE PRIVATE ${CMAKE_CURRENT_LIST_DIR}/mock_pico ${ROOT}/src/hal)
add_test(NAME test_reset_hal COMMAND test_reset_hal)
team71_host_test(test_rservo    test_rservo.c    rservo_logic.c actuator_logic.c)
team71_host_test(test_sonar      test_sonar.c      sonar_logic.c)
team71_host_test(test_motion_safety test_motion_safety.c motion_safety.c rtos_msgs.c calib.c store_rec.c
                 DEFS TEAM71_MOTOR_DRIVER=MOTOR_DRV_SERVO_CR)
# FAULT_STALL is compiled only in the SERVO_CR build: these two run the same suites with that macro, so the stall
# checks still run in the default (MD10C) host build. Do not configure the whole tree with -DTEAM71_MOTOR_DRIVER=...MD10C
# in CMAKE_C_FLAGS (it would clash with these per-target defines); the default IS MD10C.
team71_host_test(test_motion_safety_servocr test_motion_safety.c motion_safety.c rtos_msgs.c calib.c store_rec.c
                 DEFS TEAM71_MOTOR_DRIVER=MOTOR_DRV_SERVO_CR)
team71_host_test(test_sonar_motion test_sonar_motion.c motion_safety.c rtos_msgs.c calib.c store_rec.c
                 DEFS MOTOR_DIRECTION_VERIFIED=1 MOTOR_END_PROTECTION_VERIFIED=1 MOTOR_HOME_LIMIT_INSTALLED=1 MOTOR_SONAR_TARGETS_VERIFIED=1 MOTOR_SONAR_NEAR_TARGETS_VERIFIED=1)
team71_host_test(test_sonar_motion_reverse_sensor test_sonar_motion.c motion_safety.c rtos_msgs.c calib.c store_rec.c
                 DEFS MOTOR_DIRECTION_VERIFIED=1 MOTOR_END_PROTECTION_VERIFIED=1 MOTOR_HOME_LIMIT_INSTALLED=1 MOTOR_SONAR_TARGETS_VERIFIED=1 MOTOR_SONAR_NEAR_TARGETS_VERIFIED=1
                      TEST_SONAR_SIGN=-1 HOME_SONAR_CM=30.0f COLUMN1_SONAR_CM=29.4f
                      COLUMN2_SONAR_CM=22.4f COLUMN3_SONAR_CM=15.4f)
team71_host_test(test_sonar_motion_unconfigured test_sonar_motion.c motion_safety.c rtos_msgs.c calib.c store_rec.c)
team71_host_test(test_sonar_motion_missing_end test_sonar_motion.c motion_safety.c rtos_msgs.c calib.c store_rec.c
                 DEFS MOTOR_DIRECTION_VERIFIED=1)
team71_host_test(test_sonar_motion_targets_unverified test_sonar_motion.c motion_safety.c rtos_msgs.c calib.c store_rec.c
                 DEFS MOTOR_DIRECTION_VERIFIED=1 MOTOR_END_PROTECTION_VERIFIED=1 MOTOR_HOME_LIMIT_INSTALLED=1)
team71_host_test(test_sonar_targets test_sonar_targets.c motion_safety.c rtos_msgs.c calib.c store_rec.c)
team71_host_test(test_e2e       test_e2e.c       fsm.c counters.c supervisor_logic.c motion_safety.c actuator_logic.c rtos_msgs.c calib.c store_rec.c
                 DEFS TEAM71_MOTOR_DRIVER=MOTOR_DRV_SERVO_CR)
team71_host_test(test_calib     test_calib.c     calib.c store_rec.c)
team71_host_test(test_cal_ctl   test_cal_ctl.c   cal_ctl.c motor_ctl.c motion_safety.c rtos_msgs.c calib.c store_rec.c servo_cr.c
                 DEFS TEAM71_MOTOR_DRIVER=MOTOR_DRV_SERVO_CR)
team71_host_test(test_console   test_console.c   console.c calib.c store_rec.c netcfg.c)
team71_host_test(test_motor_bench test_motor_bench.c motor_bench.c)
team71_host_test(test_manual_demo test_manual_demo.c manual_demo.c)
team71_host_test(test_reset_test test_reset_test.c reset_test.c servo_cal.c)
team71_host_test(test_auto_rail test_auto_rail.c auto_rail.c)
team71_host_test(test_rail_cal_store test_rail_cal_store.c auto_rail.c rail_cal_store.c store_rec.c)
team71_host_test(test_manual_jog test_manual_jog.c manual_jog.c)
team71_host_test(test_reset_test_verified test_reset_test.c reset_test.c servo_cal.c
                 DEFS RESET_SERVO_TEST_CYCLE_VERIFIED=1 RESET_SERVO_POSITIONAL_VERIFIED=1 RESET_SERVO_DOWN_TRAVEL_VERIFIED=1)
team71_host_test(test_diag_output test_diag_output.c diag_output.c)
team71_host_test(test_web_control test_web_control.c web_control.c)
team71_host_test(test_netcfg    test_netcfg.c    netcfg.c store_rec.c proto.c rtos_msgs.c)
team71_host_test(test_link      test_link.c      proto.c rtos_msgs.c console.c netcfg.c calib.c store_rec.c)
team71_host_test(test_proto     test_proto.c     proto.c rtos_msgs.c)
team71_host_test(test_selftest  test_selftest.c  selftest.c)
team71_host_test(test_servo_cr   test_servo_cr.c   servo_cr.c)
team71_host_test(test_servo_motion test_servo_motion.c motion_safety.c servo_cr.c rtos_msgs.c calib.c store_rec.c
                 DEFS TEAM71_MOTOR_DRIVER=MOTOR_DRV_SERVO_CR)
team71_host_test(test_servo_motion_servocr test_servo_motion.c motion_safety.c servo_cr.c rtos_msgs.c calib.c store_rec.c
                 DEFS TEAM71_MOTOR_DRIVER=MOTOR_DRV_SERVO_CR)
team71_host_test(test_stateflow_contract test_stateflow_contract.c supervisor_logic.c fsm.c counters.c actuator_logic.c rtos_msgs.c)

# Not a test: the firmware camlink logic behind a line interface for tools/link_e2e.py (R3.5, Pair C backend).
add_executable(camlink_cli ${CMAKE_CURRENT_LIST_DIR}/camlink_cli.c ${LOGIC}/proto.c ${LOGIC}/rtos_msgs.c ${LOGIC}/netcfg.c ${LOGIC}/store_rec.c)
