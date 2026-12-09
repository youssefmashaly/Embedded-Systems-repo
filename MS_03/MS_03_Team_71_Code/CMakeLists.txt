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
set(T71_LOGIC
    ${T71}/src/logic/debounce.c
    ${T71}/src/logic/counters.c
    ${T71}/src/logic/fsm.c
    ${T71}/src/logic/actuator_logic.c)
set(T71_HAL
    ${T71}/src/hal/hal_motor_limits.c
    ${T71}/src/hal/hal_io.c
    ${T71}/src/hal/hal_echo.c)

# ---------------- STAGE A: plain integrated super-loop (no RTOS) ----------------
add_executable(team71_final ${T71}/src/stage_a_main.c ${T71_LOGIC} ${T71_HAL})
target_include_directories(team71_final PRIVATE ${T71}/config ${T71}/src/logic ${T71}/src/hal)
target_link_libraries(team71_final pico_stdlib hardware_pwm hardware_clocks hardware_irq
                      pico_cyw43_arch_none)
# Our own sources are warning-free (-Werror); SDK sources keep the SDK's flags.
set_source_files_properties(${T71}/src/stage_a_main.c ${T71_LOGIC} ${T71_HAL}
    PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
pico_enable_stdio_usb(team71_final 1)
pico_enable_stdio_uart(team71_final 0)
pico_add_extra_outputs(team71_final)

# ---------------- P1: FreeRTOS smoke test (not the game) ----------------
add_executable(team71_rtos_smoke ${T71}/src/rtos_smoke_main.c ${T71}/src/tasks/safe_halt.c
               ${T71}/src/hal/hal_motor_limits.c)
target_include_directories(team71_rtos_smoke PRIVATE ${T71}/config ${T71}/src/hal ${T71}/src/tasks)
target_link_libraries(team71_rtos_smoke pico_stdlib hardware_pwm hardware_clocks
                      FreeRTOS-Kernel FreeRTOS-Kernel-Heap4)
set_source_files_properties(${T71}/src/rtos_smoke_main.c ${T71}/src/tasks/safe_halt.c
    PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
pico_enable_stdio_usb(team71_rtos_smoke 1)
pico_enable_stdio_uart(team71_rtos_smoke 0)
pico_add_extra_outputs(team71_rtos_smoke)
