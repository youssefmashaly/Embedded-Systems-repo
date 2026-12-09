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
team71_host_test(test_sonar      test_sonar.c      sonar_logic.c)
team71_host_test(test_motion_safety test_motion_safety.c motion_safety.c rtos_msgs.c)
