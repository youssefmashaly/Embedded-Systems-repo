# FreeRTOS heap report during USB-only startup

The team observed `rtos: heap free=0 min_ever_free=0 total=65536` while all seven tasks, USB, sonar and GP18 diagnostics were working. Wi-Fi had not been configured or tested, and external 12 V motor power was OFF.

## Cause

The final target links FreeRTOS `heap_4.c` with `configTOTAL_HEAP_SIZE=65536` and `configAPPLICATION_ALLOCATED_HEAP=0`. The ELF contains a 65536-byte `ucHeap` array. In this exact `heap_4` version, `xFreeBytesRemaining` and `xMinimumEverFreeBytesRemaining` start at zero; `prvHeapInit()` runs **only on the first `pvPortMalloc()`**. `xPortGetFreeHeapSize()` and `xPortGetMinimumEverFreeHeapSize()` merely return those counters and do not initialize the heap. Thus the prior zeros were not a valid free-space measurement.

All seven application tasks, their queues and event groups use static FreeRTOS creation APIs; the kernel supplies static idle/timer buffers. In the USB-only path `task_camera` sees `WIFI_CONFIGURED=0` and does not call `cyw43_arch_init()`, so the Wi-Fi/lwIP dynamic setup is skipped. This explains why a stable scheduler can coexist with untouched heap counters. The FreeRTOS heap is also distinct from any newlib heap; neither counter measures all remaining RP2040 RAM.

## Correction

`rtos` and `selftest` now read `vPortGetHeapStats()`, including its successful-allocation count. When both free bytes and allocation count are zero, they report **UNINITIALIZED** / **NOT VERIFIED**. When the heap has initialized, the actual free, minimum-ever-free, largest free block, allocation and free counts are displayed. An initialized heap with zero free remains **FAIL** in `selftest`. No dummy allocation, heap-size change, disabled check or motor action was added.

The malloc-failed hook still calls `team71_safe_halt(HALT_MALLOC_FAILED, ...)`, which forces motor PWM OFF. Stack-overflow and watchdog protections are unchanged. `arm-none-eabi-size` reports `.bss=166612` bytes, including the reserved 64 KiB FreeRTOS heap and application stacks. The ELF linker symbols give `__bss_end__=0x20029edc`, `__HeapLimit=0x20040000`, and `__StackTop=0x20042000`: 90404 bytes lie between the static image and the reserved 8 KiB top stacks. This is potential newlib/runtime headroom, not the FreeRTOS heap's free count. Actual runtime stack and heap use still needs on-board measurement, especially after Wi-Fi is configured.

## Verification

- Host tests: `ctest --test-dir hb --output-on-failure` — **27/27 PASS**. `test_selftest` now checks lazy zero/zero, initialized free, and initialized exhausted cases.
- Pico W MD10C target: `cmake --build b --target team71_final -j 4` — **PASS**; UF2 is `b/team71_final.uf2`.
- Physical post-fix `rtos`/`selftest` output — **NOT TESTED** here. During the current USB-only setup it should read `heap_4 UNINITIALIZED` and `selftest` should mark heap `NOT VERIFIED`; the other task and sensor checks should retain their own results. Later, after a real dynamic allocation such as Wi-Fi initialization, numbers should appear and the 25% minimum-free policy will be evaluated.
