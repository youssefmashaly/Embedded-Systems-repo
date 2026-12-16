# CSEN701 Team 71 - MS3 final integrated firmware for the Raspberry Pi Pico W (RP2040).
# Target: team71_final -> build/team71_final.uf2. Host tests: tests/host/CMakeLists.txt (separate).
# Exact build commands: docs/BUILD.md.
cmake_minimum_required(VERSION 3.13)

# SDK location: the VS Code Pico extension layout (~/.pico-sdk) unless PICO_SDK_PATH is given.
if(NOT DEFINED PICO_SDK_PATH AND NOT DEFINED ENV{PICO_SDK_PATH})
    if(WIN32)
        set(USERHOME $ENV{USERPROFILE})
    else()
        set(USERHOME $ENV{HOME})
    endif()
    set(PICO_SDK_PATH ${USERHOME}/.pico-sdk/sdk/2.3.1)
endif()

set(PICO_BOARD pico_w CACHE STRING "Board type")

include(pico_sdk_import.cmake)

project(team71_ms3 C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

pico_sdk_init()

# FreeRTOS-Kernel V11.3.3 (official), git submodule in third_party/. Import AFTER pico_sdk_init
# (allowed since SDK 1.3.1), so only targets that link FreeRTOS-Kernel use it.
set(FREERTOS_KERNEL_PATH ${CMAKE_CURRENT_LIST_DIR}/third_party/FreeRTOS-Kernel)
include(FreeRTOS_Kernel_import.cmake)

set(T71 ${CMAKE_CURRENT_LIST_DIR})

# Carriage motor driver, compile time only (docs/MOTOR_MG996R.md):
#   MD10C (default)    = Cytron MD10C + DC motor (GP16 PWM, GP17 DIR): the CONFIRMED carriage hardware
#   SERVO_CR           = MG996R continuous-rotation servo on GP16, GP17 unused: optional, NOT the team's hardware
# A build folder configured while SERVO_CR was the default keeps it in its cache: pass -DTEAM71_MOTOR_DRIVER=MD10C
# once, or use a fresh folder. The line below always prints the driver that is really built.
set(TEAM71_MOTOR_DRIVER MD10C CACHE STRING "Carriage motor driver: MD10C (default) or SERVO_CR")
set_property(CACHE TEAM71_MOTOR_DRIVER PROPERTY STRINGS MD10C SERVO_CR)
if(NOT TEAM71_MOTOR_DRIVER STREQUAL "SERVO_CR" AND NOT TEAM71_MOTOR_DRIVER STREQUAL "MD10C")
    message(FATAL_ERROR "TEAM71_MOTOR_DRIVER must be SERVO_CR or MD10C (got '${TEAM71_MOTOR_DRIVER}')")
endif()
if(TEAM71_MOTOR_DRIVER STREQUAL "SERVO_CR")
    message(WARNING "TEAM71_MOTOR_DRIVER=SERVO_CR: carriage = MG996R servo. This is NOT the team's confirmed hardware "
                    "(DC motor + MD10C). Use -DTEAM71_MOTOR_DRIVER=MD10C for the real machine.")
else()
    message(STATUS "Team 71 motor driver: ${TEAM71_MOTOR_DRIVER}")
endif()
add_compile_definitions(TEAM71_MOTOR_DRIVER=MOTOR_DRV_${TEAM71_MOTOR_DRIVER})
set(T71_LOGIC
    ${T71}/src/logic/debounce.c
    ${T71}/src/logic/counters.c
    ${T71}/src/logic/fsm.c
    ${T71}/src/logic/actuator_logic.c)
list(APPEND T71_LOGIC ${T71}/src/logic/servo_cal.c)
set(T71_HAL
    ${T71}/src/hal/hal_motor_limits.c
    ${T71}/src/hal/hal_motor_servo_cr.c
    ${T71}/src/logic/servo_cr.c
    ${T71}/src/hal/hal_io.c
    ${T71}/src/hal/hal_echo.c)

set(T71_RTOS_LOGIC ${T71_LOGIC}
    ${T71}/src/logic/rtos_msgs.c
    ${T71}/src/logic/motion_safety.c
    ${T71}/src/logic/sonar_motion.c
    ${T71}/src/logic/sonar_logic.c
    ${T71}/src/logic/supervisor_logic.c
    ${T71}/src/logic/proto.c
    ${T71}/src/logic/store_rec.c
    ${T71}/src/logic/calib.c
    ${T71}/src/logic/cal_ctl.c
    ${T71}/src/logic/motor_ctl.c
    ${T71}/src/logic/motor_bench.c
    ${T71}/src/logic/manual_demo.c
    ${T71}/src/logic/reset_test.c
    ${T71}/src/logic/auto_rail.c
    ${T71}/src/logic/rail_cal_store.c
    ${T71}/src/logic/manual_jog.c
    ${T71}/src/logic/console.c
    ${T71}/src/logic/diag_output.c
    ${T71}/src/logic/web_control.c
    ${T71}/src/logic/netcfg.c
    ${T71}/src/logic/selftest.c
    ${T71}/src/logic/rservo_logic.c)
set(T71_HAL_FLASH ${T71}/src/hal/hal_flash_store.c)   # record sectors (team71_final only)
set(T71_TASKS
    ${T71}/src/tasks/rtos_app.c
    ${T71}/src/tasks/safe_halt.c
    ${T71}/src/tasks/task_motor.c
    ${T71}/src/tasks/task_sonar.c
    ${T71}/src/tasks/task_supervisor.c
    ${T71}/src/tasks/task_buttons.c
    ${T71}/src/tasks/task_actuators.c
    ${T71}/src/tasks/task_camera.c
    ${T71}/src/tasks/task_diag.c
    ${T71}/src/tasks/net_defaults.c)
# Our own sources are warning-free (-Werror); SDK sources keep the SDK's flags.
set_source_files_properties(${T71}/src/main.c ${T71}/src/stage_a_main.c ${T71_RTOS_LOGIC} ${T71_HAL} ${T71_HAL_FLASH} ${T71_TASKS}
    PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")

# ================= team71_final: the FreeRTOS game firmware (STAGE B) =================
add_executable(team71_final ${T71}/src/main.c ${T71_RTOS_LOGIC} ${T71_HAL} ${T71_HAL_FLASH} ${T71_TASKS})
# Emit .su files: the Diagnostics boot printf path previously exceeded its 512-word task stack.
target_compile_options(team71_final PRIVATE -fstack-usage)
target_include_directories(team71_final PRIVATE ${T71}/config ${T71}/src/logic ${T71}/src/hal ${T71}/src/tasks)
target_link_libraries(team71_final pico_stdlib pico_rand hardware_pwm hardware_clocks hardware_irq
                      hardware_watchdog hardware_flash pico_flash FreeRTOS-Kernel FreeRTOS-Kernel-Heap4
                      pico_cyw43_arch_lwip_sys_freertos)   # RTOS-mode lwIP (NO_SYS=0); config/lwipopts.h
target_compile_definitions(team71_final PRIVATE
    PICO_STDIO_USB_STDOUT_TIMEOUT_US=20000    # a stalled USB host cannot block Diagnostics for 0.5 s
    CYW43_TASK_PRIORITY=2                     # SDK default is tskIDLE+4 = above Buttons/Actuators: pin it to the camera level
    CYW43_TASK_STACK_SIZE=1024                # words (SDK default configMINIMAL_STACK_SIZE is too small for the driver)
    PICO_FLASH_ASSUME_CORE1_SAFE=1)           # core 1 is never started: flash_safe_execute = IRQs off on core 0
# Wi-Fi credentials are OPTIONAL at build time (R2). config/wifi_secrets.h is gitignored; without it the
# image has no compile-time credentials and Wi-Fi works only after "wifi set ... / wifi save" on the console.
if(EXISTS ${T71}/config/wifi_secrets.h)
    target_compile_definitions(team71_final PRIVATE TEAM71_HAVE_WIFI_SECRETS=1)
else()
    target_compile_definitions(team71_final PRIVATE TEAM71_HAVE_WIFI_SECRETS=0)
    message(WARNING "config/wifi_secrets.h not found: building with WIFI_CONFIGURED=0 (no compile-time Wi-Fi "
                    "credentials). Provision at run time with 'wifi set ssid|pass|host|port' + 'wifi save', "
                    "see docs/WIFI_SETUP.md. Until then camera requests over Wi-Fi answer ERROR, never WIN.")
endif()
# Bench test J only (never for a game build): cmake -DTEAM71_INJECT_CREATE_FAIL_TASK=3 ...
if(DEFINED TEAM71_INJECT_CREATE_FAIL_TASK)
    message(WARNING "TEAM71_INJECT_CREATE_FAIL_TASK=${TEAM71_INJECT_CREATE_FAIL_TASK}: fault-injection build, not for play")
    target_compile_definitions(team71_final PRIVATE TEAM71_INJECT_CREATE_FAIL_TASK=${TEAM71_INJECT_CREATE_FAIL_TASK})
endif()
pico_enable_stdio_usb(team71_final 1)
pico_enable_stdio_uart(team71_final 0)
pico_add_extra_outputs(team71_final)

# ---------------- STAGE A (kept for regression): plain integrated super-loop, no RTOS ----------------
add_executable(team71_stage_a ${T71}/src/stage_a_main.c ${T71_LOGIC} ${T71_HAL})
target_include_directories(team71_stage_a PRIVATE ${T71}/config ${T71}/src/logic ${T71}/src/hal)
target_link_libraries(team71_stage_a pico_stdlib hardware_pwm hardware_clocks hardware_irq
                      pico_cyw43_arch_none)
pico_enable_stdio_usb(team71_stage_a 1)
pico_enable_stdio_uart(team71_stage_a 0)
pico_add_extra_outputs(team71_stage_a)

# ---------------- P1: FreeRTOS smoke test (not the game) ----------------
add_executable(team71_rtos_smoke ${T71}/src/rtos_smoke_main.c ${T71}/src/tasks/safe_halt.c
               ${T71}/src/hal/hal_motor_limits.c ${T71}/src/hal/hal_motor_servo_cr.c ${T71}/src/logic/servo_cr.c)
target_include_directories(team71_rtos_smoke PRIVATE ${T71}/config ${T71}/src/hal ${T71}/src/tasks ${T71}/src/logic)
target_link_libraries(team71_rtos_smoke pico_stdlib hardware_pwm hardware_clocks
                      FreeRTOS-Kernel FreeRTOS-Kernel-Heap4)
set_source_files_properties(${T71}/src/rtos_smoke_main.c ${T71}/src/tasks/safe_halt.c
    PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
pico_enable_stdio_usb(team71_rtos_smoke 1)
pico_enable_stdio_uart(team71_rtos_smoke 0)
pico_add_extra_outputs(team71_rtos_smoke)
