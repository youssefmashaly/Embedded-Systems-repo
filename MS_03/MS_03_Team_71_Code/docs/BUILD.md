# Building and testing `team71_final` (Windows, PowerShell)

Current short-path commands from the **repository root** (tested 2026-12-12):

```powershell
$P = "$env:USERPROFILE\.pico-sdk"
& "$P\cmake\v4.3.4\bin\cmake.exe" -S MS_03/MS_03_Team_71_Code -B b -G Ninja -DCMAKE_MAKE_PROGRAM="$P\ninja\v1.13.2\ninja.exe" -DPICO_TOOLCHAIN_PATH="$P\toolchain\15_2_Rel1" -Dpicotool_DIR="$P\picotool\2.3.1\picotool" -Dpioasm_DIR="$P\tools\2.3.1\pioasm" -DTEAM71_MOTOR_DRIVER=MD10C -DPICO_BOARD=pico_w
& "$P\cmake\v4.3.4\bin\cmake.exe" --build b --target team71_final -j 4
```

UF2 for the latest clean Pico W / MD10C build: `b_stopclean\team71_final.uf2`. The installed mode uses GP18 only and never reads GP20. It permits supervised LEFT-only C1/C2 attempts after a fresh HOME witness; C3, automatic DROP, and RIGHT return remain blocked by the independent protection and stopping-verification flags. `rail reference` evaluates a non-moving nine-echo HOME window and requires five narrow-band inliers. The controller also accepts `rail arm|c1|c2|c3|home|sequence|full|retreat|stop|status`; physical-verification flags remain 0 in the supplied build. Motor time is a watchdog, never position. See [AUTO_RAIL_COMMISSIONING.md](AUTO_RAIL_COMMISSIONING.md) and [CURRENT_HARDWARE_RUNBOOK.md](CURRENT_HARDWARE_RUNBOOK.md). Earlier `build` commands below are historical and may invoke a missing native `pioasm` build.

GP15 DROP boots at the physically observed CLOSED pulse of 2000 us; its OPEN pulse is 1000 us (LEFT). GP14 RESET boots SIO LOW with PWM OFF. The attached reset
servo's guarded probe is enabled in this build, while automatic reset remains disabled. See
[RESET_SERVO_ATTACHED_SAFETY.md](RESET_SERVO_ATTACHED_SAFETY.md) before applying servo 5 V.
Do not treat a successful build as a measured 90-degree travel.

**Experimental bench image:** `RESET_SERVO_EXPERIMENTAL_600US_ENABLED=1` is a legacy flag name.
It allows GP14 manual 50 us steps from a guarded first pulse of 1150 us down to 550 us.
The 550..999 us range is **outside verified specifications for the attached servo**; the team
observed DOWN travel at 550 us, while the complete smooth return still needs observation.
The supervised `rservo demo start` test uses 5 us updates, slower near endpoints, holds
550 us for 5 seconds, then returns to 1150 us. Commands above 1150 us are blocked. This
UF2 is for supervised testing only; set that flag back to 0 and rebuild for normal use.
GP15 and MD10C limits are unchanged.

USB CDC startup and the enlarged Diagnostics stack are documented in [USB_CDC_RECOVERY.md](USB_CDC_RECOVERY.md). After flashing, reconnect without BOOTSEL; `RPI-RP2` is only the bootloader drive, while the running firmware should appear as a COM port.

These are the exact tools and paths used for MS3 on the development PC. The Pico SDK came from the VS Code
"Raspberry Pi Pico" extension, which installs everything under `%USERPROFILE%\.pico-sdk`.

| Item | Version | Path |
|---|---|---|
| Pico SDK | 2.3.1 | `%USERPROFILE%\.pico-sdk\sdk\2.3.1` (CMakeLists.txt uses this when `PICO_SDK_PATH` is not set) |
| ARM GCC | 15.2.Rel1 (15.2.1) | `%USERPROFILE%\.pico-sdk\toolchain\15_2_Rel1\bin` |
| CMake | 4.3.4 | `%USERPROFILE%\.pico-sdk\cmake\v4.3.4\bin` |
| Ninja | 1.13.2 | `%USERPROFILE%\.pico-sdk\ninja\v1.13.2` |
| picotool | 2.3.1 | `%USERPROFILE%\.pico-sdk\picotool\2.3.1\picotool` |
| FreeRTOS-Kernel | V11.3.3 (`89592801`) | git submodule `third_party\FreeRTOS-Kernel` |
| Host C compiler (tests) | MSYS2 UCRT64 gcc 13.2.0 | `C:\msys64\ucrt64\bin` |
| Python (audit, stub) | 3.14 | standard library only |

## 1. One-time setup

```powershell
cd <repo>\MS_03\MS_03_Team_71_Code
git submodule update --init third_party/FreeRTOS-Kernel
# Wi-Fi (optional): copy the template and fill it in. The real file is gitignored; never commit it.
Copy-Item config\wifi_secrets.h.example config\wifi_secrets.h
notepad config\wifi_secrets.h
```
Without `config\wifi_secrets.h` the firmware still builds and runs. The camera link reports `NOT_CONFIGURED`, and
every validation ends as CAMERA_ERROR.

## 2. Firmware (PowerShell)

```powershell
$P = "$env:USERPROFILE\.pico-sdk"
$env:PATH = "$P\toolchain\15_2_Rel1\bin;$P\cmake\v4.3.4\bin;$P\ninja\v1.13.2;$env:PATH"
$env:PICO_TOOLCHAIN_PATH = "$P\toolchain\15_2_Rel1"
cmake -S . -B build -G Ninja -DPICO_SDK_PATH="$P\sdk\2.3.1" -Dpicotool_DIR="$P\picotool\2.3.1\picotool"
cmake --build build
arm-none-eabi-size build\team71_final.elf
```
Outputs:
- `build\team71_final.uf2`: the FreeRTOS game firmware (Stage B).
- `build\team71_stage_a.uf2`: the Stage A non-RTOS integration, kept for regression.
- `build\team71_rtos_smoke.uf2`: the P1 kernel smoke test.

Pass `-Dpicotool_DIR` on a fresh build folder. Without it, CMake builds picotool from source, and that build
crashed once on this PC.

Flash: hold BOOTSEL, plug in USB, copy `team71_final.uf2` to the `RPI-RP2` drive. Alternatively run
`picotool load -x build\team71_final.uf2` while the board is in BOOTSEL mode.

Options (pass with `-D` at configure time; all off by default except the motor driver):
| Option | Effect |
|---|---|
| `TEAM71_MOTOR_DRIVER=SERVO_CR\|MD10C` | carriage motor driver, compile time only. **Default `MD10C`** (DC motor on the Cytron MD10C: GP16 PWM + GP17 DIR, confirmed hardware 2026-12-10). `SERVO_CR` = optional MG996R continuous-rotation build (GP16 pulse, GP17 unused), CMake prints a warning. Use a fresh build folder when switching, and switch the wiring too (docs/MOTOR_MG996R.md) |
| `TEAM71_INJECT_CREATE_FAIL_TASK=<0..6>` | **bench test J only**: pretends that task N failed to be created, so the board must halt with the motor off |
| edit `TEAM71_CALIBRATION_MEASURED` / column values in `config/tuning.h` | the motor stays in CAL_REQUIRED until measured values are entered |
| edit `TEAM71_BUZZER_ENABLED` in `config/tuning.h` | 0 (default) = GP19 never touched. Set 1 only after the buzzer type is confirmed |

## 3. Host tests, audit and stub self-test (PowerShell)

```powershell
$env:PATH = "C:\msys64\ucrt64\bin;$env:PATH"      # host gcc
cmake -S tests\host -B tests\host\build -G Ninja -DCMAKE_C_COMPILER=gcc
cmake --build tests\host\build
ctest --test-dir tests\host\build --output-on-failure
python -I tools\ownership_audit.py
python -I tools\laptop_camera_stub.py --self-test
```

## 4. Everything in one go (Git Bash)

```bash
bash tools/build_and_test.sh
```
This runs the host tests, the ownership audit, the stub self-test, the firmware build and the size report, in that
order, and stops at the first failure.

## 5. Laptop stub for the camera link

```powershell
python tools\laptop_camera_stub.py --port 5005 --mode valid
```
Allow Python through the Windows firewall on a private network. Put the laptop's IP in
`config\wifi_secrets.h`. **The stub validates nothing**; see `docs/WIFI_CAMERA_PROTOCOL.md`.
