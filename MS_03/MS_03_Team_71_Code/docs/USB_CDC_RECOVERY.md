# USB CDC recovery for `team71_final`

The Pico W BOOTSEL `RPI-RP2` drive is the ROM bootloader, not the firmware's CDC port. The team observed that `RPI-RP2` appears only with BOOTSEL held; normal startup of the earlier final UF2 showed no COM port. B18 used the same board and cable.

## Software finding and fix

The target already had `pico_enable_stdio_usb(team71_final 1)`, UART disabled, and `stdio_init_all()` in `main`. The final ELF contained `stdio_usb_init`, `tud_task_ext`, and CDC code. `arm-none-eabi-objdump` showed `stdio_init_all()` calling `stdio_usb_init()`. The CMake cache's global `PICO_STDIO_USB=OFF` is the SDK default; the target-level override is active, so changing that cache option is not the fix.

The diagnostics task started immediately after the scheduler with a **512-word (2048-byte) stack**. GCC `-fstack-usage` measured its own `task_diag()` frame at **1536 bytes**, before Pico stdio's `vprintf` (168 bytes), formatter (176 bytes), float conversion and USB callbacks. The boot `hello` and status prints occur at task startup. The original stack did not have a safe call-depth margin and could overrun while Windows enumerated CDC. The stack overflow path turns the motor off and disables interrupts in `team71_safe_halt()`, which also stops USB. This is a concrete firmware defect consistent with the disappearing or absent COM port; hardware confirmation requires running the rebuilt UF2.

`STACK_DIAG` is now 2048 **words** (8192 bytes). The total seven application stacks are 8192 words (32768 bytes). `arm-none-eabi-size` after the change reports `.bss=166604` bytes, leaving 103732 bytes below the RP2040 RAM ceiling for linker-reserved stacks and other use. The motor task, motor safety interlocks, GPIO assignments and watchdog rules were not relaxed. USB initialization now starts immediately after the motor is forced off, before other peripheral initialization. The CMake build emits `.su` files for future stack review.

## Verification and next board check

- Host C tests: `ctest --test-dir hb --output-on-failure` — **27/27 PASS**.
- Pico W MD10C target: `cmake --build b --target team71_final -j 4` — **PASS**.
- ELF check: `arm-none-eabi-nm b/team71_final.elf` contains `stdio_usb_init` and `tud_task_ext` — **PASS**.
- Physical COM enumeration and `rtos` stack high-water reading — **NOT TESTED** here.

Keep motor and servo supplies disconnected. Copy the rebuilt `b/team71_final.uf2` while BOOTSEL presents `RPI-RP2`, let the drive eject, then reconnect **without BOOTSEL**. Windows should show a Pico USB Serial Device COM port. Open it at any nominal baud and look for one `hello`; periodic `state` and `[S]` lines are quiet by default. Send `rtos` and `console status`; use `console verbose` only when repeated human status is wanted. The web backend subscribes to JSON state automatically. Keep the motor interlocks at their default zero values until physical direction and independent end protection are verified.

If COM still does not enumerate, record the exact Device Manager entry and hardware ID after normal reconnection, and whether it appears briefly. An existing `team71_rtos_smoke` target can isolate USB/FreeRTOS from the game tasks without introducing another project. A software build cannot prove USB enumeration on the physical board.
