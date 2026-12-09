# RTOS Step 0 report (inspect before writing)

Date: 2026-12-09. Written by Claude Code from files it actually read and commands it actually ran.
No hardware was connected. Nothing here is hardware verified.

## a) Repo map

### Git repo `embedded-systems-project/`
| Path | What it is |
|---|---|
| `CSEN701_Team71_B13_Full_Team_Bench/` | **Empty folder** in the git repo (git does not track it). |
| `pair-c-web-vision-main/` | Pair C laptop side (Python dashboard + camera). Not firmware. Read-only for this work. Only `docs/COMMUNICATION_PROTOCOL.md` was used (field names). |
| `pair-c-web-vision-main/docs/Team71_MS3_RTOS_ClaudeCode_Prompt.txt` | The master prompt (this work). |
| `pair-c-web-vision-main/docs/FINAL_FIRMWARE_PROMPT.txt` | Earlier "complete final firmware" brief. RTOS prompt wins on RTOS/safety conflicts. |
| `pair-c-web-vision-main/docs/Team71_MS3_Claude_RTOS_Integration_Prompt.txt` | Ahmed's short RTOS handoff (design spec). |
| `MS_03/MS_03_Team_71_Code/` | **New** (this work). |

### Baseline firmware actually used
The real baseline was found outside the repo, in the session's second working directory:
`C:\Users\youss\Downloads\Team71_MS2_baseline_source\CSEN701_Team71_B13_Full_Team_Bench\`.

| File | Owns / does |
|---|---|
| `config/pins.h` | GPIO map (comment says "Pico 2"). |
| `config/tuning.h` | Debounce 50 ms, servo pulses/travel/hold, servo timeout 2000 ms, align tolerance 0.5 cm, move timeout 10 s, validation timeout 15 s, `FSM_START_OVER_ONLY_WHEN_FULL=1`. |
| `config/pico_w_pinout.h` | GPIO -> physical header pin (pure, host-tested). |
| `drivers/debounce.c/.h` | Pure "stable for N ms" debouncer. Host-tested. |
| `drivers/buttons.c/.h` | GP2..GP7 pull-ups + debounce; `sleep_ms(5)` in init. |
| `drivers/counters.c/.h` | Pure 3-column counters (max 3). Host-tested. |
| `drivers/fsm.c/.h` | Pure 14-state game FSM (IDLE..FAULT). Host-tested (90 checks + 89 start-over variant). |
| `drivers/fsm_motion.c/.h`, `motion_interface.h` | Glue FSM <-> motion API (proposed to Pair A, never confirmed). |
| `drivers/motion_mock.c/.h` | MOCK motion. Must NOT be in the final target. |
| `drivers/motor.c/.h` | MD10C, 20 kHz PWM on GP16, DIR GP17, 60 % duty cap; drops PWM to 0 before DIR flip but **no real dead-time**. |
| `drivers/motor_md10c.c/.h` | B8 timed-pulse test driver (second, duplicate motor driver). |
| `drivers/limit_switches.c/.h` | NC limits GP18/GP20 with pull-ups, HIGH = triggered. No conditioning. |
| `drivers/ultrasonic_async.c/.h` | Fast-POLLED HC-SR04 state machine (12 us trigger, 70 ms ping, 30 ms rise timeout, 25 ms echo max, 2..400 cm). Needs to be polled every loop. |
| `drivers/servo_drop.c/.h` | GP15, inits slice 7 at 50 Hz (1 us/count). `printf` inside. Travel = time estimate. |
| `drivers/servo_reset.c/.h` | GP14, does NOT re-init slice 7 (correct). `printf` inside. |
| `tests/b1..b14*.c` | Bench mains (super-loops). B14 has limit auto-reverse shuttle: dead-time 350 ms, release max 1500 ms, 25 % PWM. |
| `tests/host/*` | Host tests + `run_all.sh` (gcc). |
| `CMakeLists.txt` | `PICO_BOARD pico2`, SDK 2.3.1 VS Code header, one target per bench test, no final target, no FreeRTOS, no Wi-Fi. |

Baseline host tests, run by Claude on this PC (MSYS2 gcc 13.2.0) before any change:
```
=== test_pinout ===           21 checks passed, 0 failed -> ALL TESTS PASSED
=== test_counters ===         ALL TESTS PASSED (0 failures)
=== test_fsm ===              90 checks passed, 0 failed -> ALL TESTS PASSED
=== test_fsm_startover_anytime === 89 checks passed, 0 failed -> ALL TESTS PASSED
=== test_fsm_mock ===         32 checks passed, 0 failed -> ALL TESTS PASSED
HOST TESTS: ALL PASSED
```

### Documents asked for but NOT found
- `Team71_MS3_RTOS_Scheduling_Design.pdf` and `Team71_MS3_RTOS_Scheduling_Quick_Reference.md` (Ahmed): **not in
  `pair-c-web-vision-main/docs/` nor anywhere in the repo or the baseline folder.** The task table is therefore taken
  from the master prompt section 4 and Ahmed's `Team71_MS3_Claude_RTOS_Integration_Prompt.txt`, which agree.
- MS3 brief PDF (pages 3-5): not in the repo. Not read.
- Project 4 PDF (game rules): not in the repo (the baseline already flags this).

## b) Differences between the baseline and the RTOS contract
| # | Difference | Consequence / decision |
|---|---|---|
| D1 | Board is `pico2` in CMake, comments say Pico 2. Contract: `pico_w`. | New project uses `PICO_BOARD=pico_w`. |
| D2 | Pins: pins.h GP2-7 buttons, GP14 reset, GP15 drop, GP16 PWM, GP17 DIR, GP18 right limit, GP19 buzzer, GP20 left limit, GP26 echo, GP27 trig, GP12 LED reserved. | **Identical to section 3.** No pin conflict. GP23/24/25/29 not used. (pins.h comments "originally GP19/GP18 - MOVE WIRE" kept as history only.) |
| D3 | HARDWARE.md (2026-11-15) still lists old servo pins GP16/GP17 and LED GP14. | Out of date vs pins.h; pins.h is the source of truth (rule 2.4). Reported, not "fixed". |
| D4 | Ultrasonic is fast-polled; at 70 ms task cadence it would miss echoes. | Replaced by edge-timestamp GPIO ISR (raw shared handler). |
| D5 | Blocking calls: `buttons_init` `sleep_ms(5)`; bench mains use `sleep_ms`; motor has no dead-time. | Init-time only sleeps happen before the scheduler; dead-time becomes a state in the motor state machine. |
| D6 | `printf` inside servo drivers (`servo_drop_apply`, `servo_reset_apply`) and everywhere in bench mains. | Servo HAL rewritten without printf; only Diagnostics prints. |
| D7 | Module-level globals written by one super-loop (`s_press_pending`, `s_latest`, `current_percent`...). | Each becomes private to its owning task; cross-task data only via queues / event groups / notifications. |
| D8 | Two motor drivers (`motor.c`, `motor_md10c.c`). | One MD10C HAL owned by the motor task. |
| D9 | Limits read raw, no conditioning; left limit known to false-trigger. | Press acted on at once; release needs a bounded stable time; raw values exposed. |
| D10 | No final target, no FreeRTOS, no Wi-Fi, no buzzer tone driver, no homing/calibration model, no camera link. | All new. |
| D11 | Motion interface "aligned" came from a mock; real alignment never existed. | Motor task computes alignment from N fresh sonar samples with motor stopped. |
| D12 | B14 comment says GP19 is an **ACTIVE** buzzer behind a transistor; contract says **passive** buzzer, electrically unverified. | Conflict noted. Tone driver (PWM) is implemented but compile-time gated OFF (`TEAM71_BUZZER_ENABLED=0`); GP19 untouched. Team must say which buzzer it really is. |
| D13 | Pair C protocol uses USB serial JSON lines, board `pico2`, "Wi-Fi NOT planned". | Contract (MS3) requires Wi-Fi camera link. USB `hello`/`state` stream kept from Diagnostics; camera request/result moves to Wi-Fi TCP using Pair C's field names. Pair C's backend does not yet listen on TCP (not modified here). |

## c) Toolchain found (commands run on this PC)
| Item | Found |
|---|---|
| Pico SDK | `C:\Users\youss\.pico-sdk\sdk\2.3.1` (version file says 2.3.1); `PICO_SDK_PATH` env var **not set** (VS Code extension layout). Submodules `cyw43-driver`, `lwip`, `btstack`, `mbedtls`, `tinyusb` present. |
| ARM GCC | `~/.pico-sdk/toolchain/15_2_Rel1`: `arm-none-eabi-gcc (Arm GNU Toolchain 15.2.Rel1 (Build arm-15.86)) 15.2.1 20251203` |
| CMake | `~/.pico-sdk/cmake/v4.3.4/bin/cmake.exe` = cmake version 4.3.4 (ctest alongside) |
| Ninja | `~/.pico-sdk/ninja/v1.13.2/ninja.exe` = 1.13.2 |
| picotool | `~/.pico-sdk/picotool/2.3.1` |
| Host gcc | MSYS2 `gcc.exe (Rev3, Built by MSYS2 project) 13.2.0`, x86_64-w64-mingw32 |
| Python | 3.14.0 |
| FreeRTOS-Kernel | **Not installed anywhere.** Cloned by Claude: `MS_03/MS_03_Team_71_Code/third_party/FreeRTOS-Kernel` as a git submodule of the official `https://github.com/FreeRTOS/FreeRTOS-Kernel.git`, tag **V11.3.3**, commit **89592801dd8b73329a7583719b7e3567b50910e5**. RP2040 port present at `portable/ThirdParty/GCC/RP2040` (with `FreeRTOS_Kernel_import.cmake`). |
| SDK RTOS Wi-Fi library | `pico_cyw43_arch_lwip_sys_freertos` exists in `src/rp2_common/pico_cyw43_arch/CMakeLists.txt` (links `pico_lwip_freertos` + `pico_async_context_freertos`). |
| CYW43 GPIO IRQ | `pico_cyw43_driver/cyw43_driver.c:67` uses `gpio_add_raw_irq_handler_with_order_priority(CYW43_PIN_WL_HOST_WAKE, ...)`, so the echo ISR must use the shared raw handler API too. |
| Async-context defaults | `ASYNC_CONTEXT_DEFAULT_FREERTOS_TASK_PRIORITY = tskIDLE_PRIORITY + 4` -> must be overridden (`CYW43_TASK_PRIORITY`) to stay below motor/sonar. Async context uses FreeRTOS software timers -> timer daemon priority must also be set below motor/sonar. |
| Renode | Not installed. Emulation (8.5) skipped. |
| FreeRTOS POSIX simulator | Kernel has `portable/ThirdParty/GCC/Posix`, but it needs POSIX signals/pthreads; the host compiler here is MinGW (Windows). Not attempted; host tests use fake queues instead. |

## d) Section 3 items that already exist in the baseline
| Item | Exists? |
|---|---|
| pins.h with the exact pin map | yes (identical) |
| 50 ms debounce, one event per press | yes (`debounce.c`, host-tested) |
| Slice 7 shared, initialised once | yes (drop inits, reset does not) |
| Servo pulse/travel/hold constants | yes (tuning.h) |
| MD10C PWM/DIR, PWM 0 at init | yes (no dead-time) |
| NC limits HIGH = triggered | yes (no conditioning) |
| HC-SR04 non-blocking | polled only (not RTOS-safe) |
| Buzzer tone driver | no |
| Wi-Fi / camera client | no |
| FreeRTOS, tasks, queues, rtos_config.h | no |
| Watchdog, stack/malloc hooks | no |
| FSM with guards, counters exactly once, stale-id rejection, timeout -> error | yes (pure, host-tested) |

## e) Assumptions that must NOT be made silently (open list)
1. Motor driver is the MD10C. (If it is an L298N: STOP.) Assumed MD10C per pins.h and both briefs.
2. Which DIR level moves the carriage RIGHT, and whether the sonar distance grows to the right: **unknown** -> tuning.h
   flags, default values are placeholders, calibration required.
3. Column target distances, home distance, rail range: **unknown** -> `TEAM71_CALIBRATION_MEASURED=0` keeps the motor
   task in CALIBRATION_REQUIRED (moves refused) until the team enters measured values.
4. Buzzer type (active vs passive) and its electrical safety: unknown -> gated off.
5. Game rule on INVALID: the baseline FSM runs the reset sequence (gate opens, counters clear). Brief: "play failure
   feedback and perform the specified reset sequence". Kept as is; Project 4 PDF not provided to confirm.
6. Start Over restriction (`FSM_START_OVER_ONLY_WHEN_FULL=1`): kept (contract: "keep existing reset restrictions").
7. Wi-Fi SSID/password/laptop IP: none in source; gitignored `config/wifi_secrets.h`.
8. Pair C's laptop backend has no TCP listener yet; the Wi-Fi protocol is therefore **UNCONFIRMED** until Pair C adds it.
9. Stale-sonar threshold 250 ms, stop dead-time 350 ms (from B14), release max 1500 ms (from B14): starting values.
10. Ultrasonic mounting gives horizontal position (distance to a fixed end plate): not verified.
