# Team 71 MS3: FreeRTOS architecture of `team71_final` (Pico W / RP2040)

> The motor-task priority and queue ownership below remain applicable. Historical two-switch and SERVO_CR descriptions are superseded for MD10C by [CURRENT_HARDWARE_RUNBOOK.md](CURRENT_HARDWARE_RUNBOOK.md) and `src/logic/sonar_motion.c`.

Kernel: FreeRTOS-Kernel **V11.3.3** (official, git submodule `third_party/FreeRTOS-Kernel`, commit `89592801`), RP2040
port, **single core** (`configNUMBER_OF_CORES 1`), preemptive, 1 ms tick, `configMAX_PRIORITIES 8`, heap_4 (64 KiB).
All application tasks, queues and event groups are **statically allocated**. Wi-Fi: `pico_cyw43_arch_lwip_sys_freertos`
(lwIP with `NO_SYS=0`, its own tcpip thread).

During USB-only startup, `heap_4` may still be uninitialized because none of those static objects calls
`pvPortMalloc`. A zero/zero heap counter pair is therefore not an exhaustion measurement. The `rtos`
and `selftest` commands now distinguish this from an initialized exhausted heap; see
[HEAP_DIAGNOSTICS.md](HEAP_DIAGNOSTICS.md).

> **No hardware was available while this was written.** Every number below marked *initial* is a design value. The
> *measured* column stays empty until a team member runs `docs/BENCH_CHECKLIST.md` and pastes the `rtos` output.

## 1. Task table

| # | Task | Prio | Period / trigger | Stack (words) initial | Stack measured (high-water) | Wake latency measured | HB max age |
|---|---|---|---|---|---|---|---|
| 1 | MotorSafetyMotion | 6 | 5 ms `vTaskDelayUntil` (also runs calibration mode and every flash write, motor off) | 1024 (768 before R1) | PENDING-HARDWARE | PENDING-HARDWARE | 50 ms |
| 2 | Ultrasonic | 5 | 70 ms ping; waits ≤ 60 ms for the echo notification | 768 | PENDING-HARDWARE | PENDING-HARDWARE | 300 ms |
| 3 | SupervisorFSM | 4 | 10 ms | 1024 | PENDING-HARDWARE | PENDING-HARDWARE | 100 ms |
| 4 | Buttons | 3 | 10 ms | 512 | PENDING-HARDWARE | PENDING-HARDWARE | 100 ms |
| 5 | Actuators | 3 | 10 ms | 768 | PENDING-HARDWARE | PENDING-HARDWARE | 100 ms |
| 6 | CameraWiFi | 2 | event-driven; every wait ≤ 50 ms | 2048 | PENDING-HARDWARE | n/a (event-driven) | 3500 ms |
| 7 | Diagnostics | 1 | 250 ms | 2048 (raised after 1536-byte compiler frame finding) | PENDING-HARDWARE | PENDING-HARDWARE | 1000 ms |
| – | cyw43 async context (SDK) | **2** (`CYW43_TASK_PRIORITY`, SDK default would be 4) | event | 1024 | PENDING-HARDWARE | – | – |
| – | lwIP tcpip thread (SDK) | **2** (`TCPIP_THREAD_PRIO`) | event | 2048 B (from heap) | PENDING-HARDWARE | – | – |
| – | FreeRTOS timer service | 2 | – | 512 | – | – | – |
| – | Idle | 0 | – | 256 | – | – | – |

The application stacks total 8192 words (32,768 B). Stack depths are given in **words**, as `xTaskCreateStatic`
expects. The `rtos` console command prints, for every task:
- the observed last and worst wake lateness (from `time_us_64()` at each periodic wake);
- the stack high-water mark;
- the state;
- the number of dropped messages.

It also prints:
- queue free/length;
- free and minimum-ever-free heap;
- the fault bits;
- the raw GP18/GP20 levels;
- the latest sonar value, its age and its sequence number;
- the motor's measured limit-edge → PWM-0 stop latency;
- the camera link counters (per channel: USB / Wi-Fi), and the calibration state.

Console commands (all parsed by `src/logic/console.c`, printed only by Diagnostics):

| Command | Does | Moves anything? |
|---|---|---|
| `help`, `rtos`, `selftest` | lists commands / task table / R4 PASS-FAIL-NOT VERIFIED report | no |
| `b` | buzzer test (simulated while the buzzer gate is OFF) | buzzer only |
| `cal help`, `cal status` | calibration help / state, draft and saved values | no |
| `cal start`, `cal jog left|right`, `cal findends`, `cal mark home|c1|c2|c3`, `cal tol X`, `cal note T`, `cal save`, `cal clear`, `cal abort` | calibration mode (docs/CALIBRATION_RUNBOOK.md). **Jog and findends are the only motion allowed without a valid calibration: fenced** (dead-man 250 ms per jog, 2 s cap, limits and sonar checked every tick, both-limit and stale-sonar stops) | jog / findends only |
| `wifi help`, `wifi show`, `wifi set ssid|pass|host|port ...`, `wifi save`, `wifi clear`, `wifi test` | Wi-Fi provisioning (docs/WIFI_SETUP.md). The password is never printed or logged | no |
| `link`, `link usb|wifi|both` | camera link channel(s) (docs/CAMERA_LINK_DECISION.md), stored in flash | no |
| a line starting with `{` | protocol line from the laptop on USB (`validation_result`) | no |

Rules:
- Only periodic tasks use `vTaskDelayUntil`.
- Every delay goes through `pdMS_TO_TICKS`.
- No safety task waits with `portMAX_DELAY`. `tools/ownership_audit.py` enforces this.

## 2. Ownership diagram

```
                   GP2..GP7                                         GP18/GP20 (raw, every tick)
                      │                                                   │   GP16 (MG996R pulse | MD10C PWM) / GP17 (unused | DIR)
                ┌─────▼─────┐ qButtons(16)  ┌──────────────┐ qMotionCmd(4) ┌▼──────────────────┐
                │ Buttons 3 ├──────────────►│ Supervisor 4 ├──────────────►│ MotorSafety 6     │
                └───────────┘               │  fsm.c owns  │ STOP: task    │ sole motor owner  │
                                            │  counters &  │ notification ►│ clears egFaults   │
     GP26 echo ISR (raw shared GPIO IRQ)    │  game rules  │◄──────────────┤ (only on approved │
       │ notify-give                        │              │ qMotionEvt(8) │  CLEAR_FAULT)     │
 ┌─────▼──────┐ qSonarLatest(1, overwrite)  │              │               └──▲────────┬───────┘
 │Ultrasonic 5├─────────────────────────────┼──────────────┼──────────────────┘ peek    │
 │GP27 trigger│                             │              │ qActuatorCmd(8) ┌─────────▼────────┐
 └────────────┘                             │              ├────────────────►│ Actuators 3      │
                                            │              │◄────────────────┤ GP14/GP15 slice7 │
                                            │              │ qActuatorEvt(8) │ GP19 (gated OFF) │
                                            │              │ qCameraReq(2)   └──────────────────┘
                                            │              ├────────────────►┌──────────────────┐
                                            │              │◄────────────────┤ CameraWiFi 2     │
                                            └──┬───────────┘ qCameraResult(4)│ cyw43 + TCP      │
                         qSupStatus(1,overwr.) │  ▲ qDiagCmd(4)              └──────────────────┘
                                            ┌──▼──┴──────┐◄── qMotorStatus(1, overwrite) ── Motor
                         every task ─qLog──►│Diagnostics1│◄── peek qSonarLatest
                            (16, lossy)     │ only stdout│── feeds the watchdog
                                            └────────────┘
```

| Object | Writer(s) | Reader(s) | Notes |
|---|---|---|---|
| qButtons (16) | Buttons | Supervisor | press/release events, non-blocking send |
| qMotionCmd (4) | Supervisor | Motor | MOVE / CLEAR_FAULT. STOP never goes through a queue |
| STOP notification | Supervisor (`xTaskNotify eSetBits`) | Motor | cannot be lost to a full queue |
| qMotionEvt (8) | Motor | Supervisor | a failed send latches `FAULT_QUEUE_FULL` |
| qSonarLatest (1) | Ultrasonic (`xQueueOverwrite`) | Motor, Diagnostics (peek) | latest sample + sequence + timestamp |
| qActuatorCmd (8) / qActuatorEvt (8) | Supervisor / Actuators | Actuators / Supervisor | gate ops (closes first), tones |
| qCameraReq (2) / qCameraResult (4) | Supervisor / CameraWiFi | CameraWiFi / Supervisor | session- and request-id checked on both sides |
| qLog (16) | every task (`app_log`, never blocks) | Diagnostics | lossy by design. A fault is never reported ONLY through here |
| qDiagCmd (4) | Diagnostics | Supervisor | `b` / `buzz test` tone test |
| qRservoCmd (2) | Diagnostics | Actuators | `rservo closed\|open <us>` / `rservo test`: RESET gate (GP14) RAM trims + test (docs/RESET_SERVO_MG996R.md); GP15 never touched |
| qRservoStatus (1) | Actuators (overwrite) | Diagnostics (peek) | live reset trims, GP14 pulse, test phase, last result (printed on change) |
| qSupStatus (1) / qMotorStatus (1) | Supervisor / Motor (overwrite) | Diagnostics (peek) | snapshots for `state` JSON and `rtos` |
| egFaults | **set**: Motor, Actuators, Supervisor. **clear**: Motor only | Motor, Supervisor, Diagnostics | latched until an explicit, safety-checked CLEAR_FAULT |
| egStatus | Actuators (`GATES_CLOSED`), CameraWiFi (`WIFI_UP`, `LINK_UP`), Diagnostics (`USB_UP`) | Motor, CameraWiFi, Diagnostics | |
| qCalCmd (4) / qCalReply (8) / qCalStatus (1, overwrite) | Diagnostics / Motor / Motor | Motor / Diagnostics / Diagnostics | `cal ...` commands, replies, calibration snapshot (R1) |
| qStoreReq (1) / qStoreRes (2) | Diagnostics / Motor | Motor / Diagnostics | Wi-Fi + link record writes: done by the Motor task, only with the motor off (R2) |
| qCamCtl (2) / qWifiTest (8) | Diagnostics / CameraWiFi | CameraWiFi / Diagnostics | reload config, `wifi test` stage reports (R2) |
| qUsbTx (2) / qUsbRx (4) | CameraWiFi / Diagnostics | Diagnostics / CameraWiFi | USB camera channel: request lines to print, parsed answers (R3). Diagnostics stays the only stdout writer |
| Flash records (last 2 sectors) | Motor task only (`hal_store_write/erase`, audit R2) | everyone reads the XIP view at boot | last sector: calibration "T7CL"; second-to-last: Wi-Fi + link mode "T7NT". CRC, version, read-back |
| egHeartbeat | every task sets its bit | Diagnostics clears + checks | watchdog feed decision |

Pins: every output pin is written only by its HAL file, and every HAL write function is called only by its owner
task (`tools/ownership_audit.py`, rules R1–R3). Pins GP23/24/25/29 belong to CYW43 and our code never names them.
GP19 (buzzer) is never touched while `TEAM71_BUZZER_ENABLED=0`.

## 3. Motor safety state machine (`src/logic/motion_safety.c`, host-tested)

```
 boot ─► CAL_REQUIRED (no valid flash calibration record and no compiled fallback: every game move refused, PWM 0;
         only fenced calibration-mode jog/findends may drive the motor, R1)
 boot ─► HOMING ──N fresh plausible samples──► IDLE
 IDLE ──MOVE(col), gates closed, homed, sonar fresh──► [DEADTIME if DIR changes] ─► ACCELERATE ─► CRUISE
 CRUISE ─near target─► DECEL_ALIGN ─inside stop band / overshoot─► STOPPING ─settle─► VERIFY
 VERIFY ─3 consecutive FRESH in-tolerance samples, PWM 0─► IDLE (+ MEVT_ALIGNED)
 VERIFY ─out of tolerance─► correction (≤ 2) via DEADTIME/ACCELERATE, else FAULT_NOT_ALIGNED
 any moving state ── STOP notify ──► STOPPING
 any state ── limit INTO travel (raw, same tick) / wrong end / both limits / stuck / stale|invalid|jump sonar /
              move timeout / gate not closed / external fault bit ──► FAULT_LATCHED (PWM 0 on that tick)
 FAULT_LATCHED ── CLEAR_FAULT, only if NOT both limits pressed and ≥ 350 ms dead-time since the stop and
                  since the fault ──► HOMING (position forgotten: fresh sonar needed again; moves still need closed gates)
```
- PWM is written **before** anything else in the tick, and a DIR change while powered is refused by the HAL
  itself.
- A DIR change always passes through DEADTIME: PWM stays at 0 for `MOTOR_REVERSE_DEADTIME_MS` = 350 ms.
- Limits are NC switches with pull-ups, so HIGH means pressed, open or disconnected. A wire that falls off
  therefore stops the motor.

### 3b. Carriage motor driver: MD10C (default, confirmed hardware) or MG996R continuous-rotation servo (optional build, docs/MOTOR_MG996R.md)

- **Compile-time selection:** `TEAM71_MOTOR_DRIVER` = `MD10C` (default; confirmed 2026-12-10: the carriage is the DC motor on
  the MD10C) or `SERVO_CR` (optional, non-default; CMake prints a warning). What the MG996R work changed for MD10C:
  docs/MD10C_DEFAULT_AUDIT.md. Both drivers implement the same
  `hal_motor_*` interface, so motion_safety, cal_ctl, motor_ctl and the task are driver-agnostic.
- **What "PWM 0" means for the servo:** the **neutral pulse**, still running at 50 Hz. A duty % maps to neutral ± offset
  (`servo_cr.c`, host-tested). The direction level becomes the sign of the offset. Every pulse is clamped to 1300..1700 us.
  All of these numbers are ASSUMED.
- **New fault bit:** `FAULT_STALL` (bit 15, `FAULT_ALL_MASK` 0xFFFF, still inside the 24 event-group bits), **compiled only in
  the `SERVO_CR` build** (team decision 2026-12-10; the default MD10C build never raises it). Rule: a powered
  move without ≥ 1 cm of fresh sonar progress in 1.5 s latches it. The 10 s / 11 s move timeouts are unchanged.
- **Unchanged:** task priorities, periods, stack sizes, the set of queues and their depths, and every ownership rule.
  GP16/GP17 are still written only by the MotorSafetyMotion task. Audit R1/R2/R11 adds `hal_motor_set_servo_trim` (motor task
  only) and "GP17 is a pulled-down input in the servo build".
- **Changed:**
  - Two snapshot item types grew. `motor_status_t` gains the driver name pointer, pulse, neutral and deadband.
    `cal_status_t` grows with the 4-byte servo trim in each of its two `cal_values_t`.
  - The calibration record is version 2 (64-byte payload).
  - New console commands `servo ...`: status/help are printed by Diagnostics; neutral/deadband/test go through qCalCmd
    like `cal ...`.
- **5 ms motor tick, still bounded:**
  - one extra constant-time call per tick, `hal_motor_set_servo_trim` (a compare, plus a register write only when the
    trim changed while stopped);
  - the mapping in `servo_cr_drive_level` is a few integer operations;
  - the `servo test` sequence is a 5-entry table stepped by time;
  - no loops over data, no printing, no blocking.

## 4. Worst-case latency (analysis; **measurement PENDING-HARDWARE**)

J = release jitter of the motor task. It is the longest stretch during which an ISR or a critical section keeps
the priority-6 task from running. On a Cortex-M0+, a critical section masks **all** interrupts. Our code
contains only one critical section: the halt path. The kernel, cyw43 and lwIP have their own short ones. J must
be measured: it shows up as `worst_late` for MotorSafetyMotion in `rtos`.

| Event | Path | Worst case (design) | How it is measured |
|---|---|---|---|
| Limit pressed in the travel direction | raw level sampled each 5 ms tick → PWM 0 on the same tick | ≤ 5 ms + J | `stop_latency_last/worst_us` (limit IRQ timestamps the edge; motor task timestamps PWM 0) + scope on GP16 (test C/D) |
| Supervisor STOP (fault, gate issue) | notification → next motor tick | ≤ 5 ms + J | scope on GP16 vs a debug log |
| Fault bit set by Actuators/Supervisor | `egFaults` read each tick | ≤ 5 ms + J | same |
| Sonar goes silent | last fresh sample t0 → age > `SONAR_STALE_MS` 250 ms → next tick | ≤ t0 + 250 ms + 5 ms + J | test D (disconnect Echo while moving, scope GP16) |
| Sonar invalid / impossible jump | sample published → next tick | ≤ 70 ms ping period + 60 ms echo wait + 5 ms + J | test D |
| Any task hangs | heartbeat older than its limit → feed withheld → reset | ≤ HB max age + 250 ms + `WATCHDOG_TIMEOUT_MS` 1000 ms | test J |
| Reset / boot | GP16 floats (input) during reset until `hal_motor_init()` sets PWM level 0 (MD10C) or the neutral pulse (MG996R) *before* muxing | until the first instructions of `main()` | **hardware note (MD10C):** fit an external pull-down (e.g. 10 kΩ) on the MD10C PWM input. It is NOT known to exist. **MG996R:** with no pulses its behaviour is UNKNOWN: BENCH_CHECKLIST S4 |
| Stall (`SERVO_CR` build only; MD10C: the move timeout is the backstop) | no ≥ 1 cm fresh sonar progress within `STALL_WINDOW_MS` 1500 ms → `FAULT_STALL` → neutral / PWM 0 | ≤ 1500 ms + one sonar period + 5 ms + J | BENCH S6 |

A camera, Wi-Fi or logging burst cannot add to these figures. All of that work runs at priority ≤ 2, and Diagnostics
(the only printer) runs at priority 1. USB stdout writes time out after 20 ms (`PICO_STDIO_USB_STDOUT_TIMEOUT_US`).

## 5. Memory budget (measured from the ELF, clean build of the R5 commit)

> **MG996R step (2026-12-10), clean build, `SERVO_CR`:**
> - static RAM 0x20000000 to the end of .bss = **165,060 of 270,336 B (61.1 %)**, of which `.data` 7,188 and `.bss` 157,644;
> - `text` 473,964 B;
> - UF2 940,032 B;
> - `MD10C` build: UF2 937,984 B.
>
> The detailed table below is from R5 and is historical. For the USB recovery build, `arm-none-eabi-size`
> reports `.bss=166604` bytes and no `.data`; 103732 bytes remain below RP2040's 270336-byte RAM
> ceiling before linker-reserved stacks/heap bookkeeping. Diagnostics now has 8192 bytes of stack.

`arm-none-eabi-size -A build/team71_final.elf` and `arm-none-eabi-nm -S`. Static figures only; the heap use at run
time is still PENDING-HARDWARE (`selftest` / `rtos` print min-ever-free).

| RAM item | Bytes | Source |
|---|---|---|
| `.data` | 7,188 | size -A |
| `.bss` total | 157,564 | size -A |
| ↳ FreeRTOS heap_4 `ucHeap` | 65,536 | nm. Dynamic users: lwIP tcpip thread stack, mboxes and semaphores, cyw43/lwIP objects |
| ↳ lwIP `PBUF_POOL` / `ram_heap` | 24,515 / 8,019 | nm |
| ↳ app task stacks (7) | 26,624 | 6656 words |
| ↳ cyw43 async-context task stack | 4,096 | nm |
| ↳ selftest report (static, Diagnostics) | 4,536 | nm `rep.0` |
| **Static RAM total (.data + .bss)** | **164,752 of 270,336 (60.9 %)** | headroom 105,584 B = 39.1 % (≥ 25 % required). Was 150,600 B before R1–R4 |
| newlib heap + main/IRQ stacks | the rest | `.heap` 2,048, `.stack_dummy`/`.stack1_dummy` 2,048 each |

Flash: image end (`__flash_binary_end`) at offset **463,020 B** = `.boot2` 256 + `.text` 193,048 + `.rodata` 262,496
(the CYW43 firmware blob is 225,240 of it) + `.binary_info` 32 + `.data` 7,188. That is 22.1 % of the 2 MiB flash.
The last **8 KiB (2 sectors, from offset 2,088,960)** are reserved for the calibration and network records;
the free gap between the image and the records is 1,625,940 B (checked by `tools/build_and_test.sh` on every build).
UF2: `build/team71_final.uf2`, 926,208 B (a UF2 is about twice the binary size).

Flash writes: an erase + program of one record sector blocks the CPU (both cores' XIP) for a time that is
PENDING-HARDWARE (`cal status` / `[WIFI] OK save done (CPU blocked N us)` print it). They are only done by the
Motor task with the motor off, so no stop path is delayed while the motor turns; the watchdog margin is 1000 ms.

## 6. Decisions and why

1. **Single core.** The RP2040 port can run SMP, but with one core the priority analysis above holds as written,
   and Cortex-M0+ critical sections stay simple. Core 1 is unused.
2. **Static allocation** for everything we create. A creation failure is caught, the motor stays off, and
   `team71_safe_halt` prints the object index. heap_4 exists only for the SDK, the cyw43 driver and lwIP.
3. **Echo capture by GPIO IRQ timestamps** (raw shared handler, because CYW43 also uses the GPIO IRQ), followed by
   a task notification. The trigger pulse is ended by a hardware alarm, so there is no busy-wait. The PIO
   alternative is not implemented.
4. **Homing by absolute sonar position.** The carriage never makes a blind move to a limit at boot.
5. **The radio stack sits below every control task.** CYW43 and lwIP are pinned to priority 2, while the SDK
   default for cyw43 is priority 4.
6. **Watchdog** (1 s): Diagnostics feeds it only while every task's heartbeat is fresh. The halt path records its
   reason in watchdog scratch registers 4–6, and the next boot prints it.

## 7. Known-traps checklist (section 11). Evidence is static: no hardware was available

| Item | Result | Evidence |
|---|---|---|
| Stack depths in words | PASS | `rtos_config.h` comments + `xTaskCreateStatic` uses `StackType_t` arrays of `STACK_*` |
| Priorities 6 > 5 > 4 > 3 = 3 > 2 > 1, radio below motor/sonar | PASS | `test_rtos_config`. `CYW43_TASK_PRIORITY=2`, `TCPIP_THREAD_PRIO 2` |
| No busy-wait / unbounded sleep in tasks 1/2 | PASS | ownership audit R5/R6 |
| `vTaskDelayUntil` for periodic tasks | PASS | code review: Motor/Supervisor/Buttons/Actuators/Diag |
| `pdMS_TO_TICKS` everywhere | PASS | grep |
| No printf in ISR / tasks 1–6 | PASS | ownership audit R4 |
| ISR uses FromISR APIs and yields | PASS | `task_sonar.c` `vTaskNotifyGiveFromISR` + `portYIELD_FROM_ISR`. The limit ISR only timestamps |
| Critical sections short and measured | PARTIAL | only one in our code (halt). Kernel/SDK ones are bounded by design. J must be measured (test I) |
| Echo IRQ coexists with CYW43 IRQ | IMPLEMENTED, PENDING-HARDWARE | raw shared handlers with masks. Test E |
| Slice 7 initialised once | PASS (host) / PENDING-HARDWARE | `hal_servo_init` guard + `servo_slice7_inits` counter in `rtos` |
| GP19 untouched while gated | PASS | ownership audit R7. Test G |
| GP23/24/25/29 unused | PASS | `pins.h` static asserts + audit R9 |
| stdio does not block safety tasks | PASS (design) | only Diagnostics prints. 20 ms USB timeout |
| Wi-Fi credentials gitignored | PASS | `.gitignore` `config/wifi_secrets.h`. Only the `.example` is committed |
| Single far-end NC GP18 monitored; no HOME switch | PASS (host) / PENDING-HARDWARE | `test_sonar_motion` and motor safety; disconnected HIGH is a fault. Independent end protection is still required. |
| Motor off on creation failure / overflow / malloc fail / watchdog reset | PASS (code) / PENDING-HARDWARE | `safe_halt.c` hooks. `hal_motor_init` first in `main`. Test J |
| Counter increments once per drop | PASS (host) | `test_fsm`, `test_e2e` |
| Stale/foreign camera results ignored | PASS (host) | `test_e2e`, `test_proto` |
| Reversal dead-time real | PASS (host) | `test_motion_safety` (≥ 350 ms between PWM-0 and drive in the other direction); `test_servo_motion` (≥ 350 ms of neutral between opposite pulse signs) |
| MG996R: neutral on boot/fault/halt/invalid calibration, never "no pulses" while running | PASS (host + code) / PENDING-HARDWARE | `test_servo_motion`; `hal_motor_init` first in `main`; `safe_halt` → `hal_motor_off` = neutral. Reset gap: BENCH S4 |
| MG996R: GP17 never driven (shares slice 0) | PASS (static) | audit R11; `pins.h` static assert; `test_pinout` slice checks |
| Stall fault distinct from the move timeout | PASS (host) | `test_motion_safety_servocr` (stall latches within the window; slow progressing move does not); `test_motion_safety` (MD10C: never `FAULT_STALL`) |
| Invalid calibration ⇒ no game move (R1) | PASS (host) | `test_cal_ctl` "game move with invalid calibration: motor never moves" + property test; any flash error leaves calibration INVALID |
| Flash writes only by the Motor task, motor off (R1/R2) | PASS (static + host) | audit R2 (`hal_store_write/erase` only in `task_motor.c`); `do_store_req` runs only when the motor is quiet |
| Wi-Fi unconfigured ⇒ CAMERA_ERROR, never WIN (R2/R3) | PASS (host) | `test_link` routing ("selected channel down -> none", "no channel -> immediate CAMERA_ERROR"), `test_netcfg`, `link_e2e` |
| Only Diagnostics writes stdout, also for the USB camera channel (R3) | PASS | audit R4; request lines reach USB through qUsbTx |
| `selftest` sends no command (R4) | PASS (code review) | `run_selftest` in `task_diag.c` only reads snapshots, `hal_buttons_raw_pressed()` and event-group bits |

## Web controls (2026-12-12)

Diagnostics parses only compact `control` JSON lines and enqueues `qWebCmd`. SupervisorFSM alone
consumes the queue, rejects stale boot IDs, duplicate or busy commands, and injects an accepted command
through `sup_on_button`, the same pathway as GP2–GP7. `qWebAck` returns the post-FSM result to
Diagnostics for USB output. Both queues are statically allocated; the queue registry now holds all 25
queues. MotorSafety remains the sole MD10C output owner. An ACK says the FSM accepted a request;
the normal state stream reports actual alignment, completed drops, and faults. No web request bypasses
the sonar, limit-switch, calibration or gate interlocks.
